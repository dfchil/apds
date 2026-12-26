/* afv_fine: an AFV visualisation sidecar with more bands than AICAforge's 32.
 *
 *   afv_fine song.afx out.afv [bands]
 *
 * The same note-energy picture as AICAforge's afx_compile --visual (it
 * follows the AFX's own NOTE, PATCH and KEYOFF commands; level from total
 * level, a short decay with age, bands over the piece's pitch range on a log
 * scale, normalised to the loudest band), with `bands` bands (default 128,
 * at most 255) at 60 frames a second. The header is AFV version 1 with that
 * band count in its bands byte. */
#include <aicaflow/codec.h>
#include <aicaflow/format.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { RATE = 60, HEADER = 12 };

static uint32_t bands = 128;

static uint32_t band_of(double frequency, double low, double high) {
  if (high <= low) return bands / 2u;
  int band = (int)lround((log2(frequency) - log2(low)) * (bands - 1u) / (log2(high) - log2(low)));
  if (band < 0) return 0;
  return band >= (int)bands ? bands - 1u : (uint32_t)band;
}

static double frequency_of(uint16_t pitch_word) {
  int octave = pitch_word >> 11;
  if (octave & 8) octave -= 16;
  return 261.6256 * (1.0 + (pitch_word & 1023u) / 1024.0) * pow(2.0, octave);
}

static int bounds(const uint8_t *image, const afx_file_header_t *header, double *low, double *high) {
  uint32_t at = header->stream_offset, end = at + header->stream_size;
  int seen = 0;
  while (at < end) {
    afx_event_t event;
    uint16_t state[AFX_FIELD_COUNT];
    if (afx_decode_event(image + at, end - at, &event)) return -1;
    at += event.bytes;
    if (event.opcode != AFX_OP_NOTE) continue;
    if (event.setup >= header->setup_count ||
        afx_apply_setup_fields(state, image + event.setup * AFX_SETUP_BYTES, event.mask, event.values,
                               afx_field_value_bytes(event.mask)))
      return -1;
    double f = frequency_of(state[AFX_FIELD_PITCH]);
    if (!seen) { *low = *high = f; seen = 1; }
    else { if (f < *low) *low = f; if (f > *high) *high = f; }
  }
  return seen ? 0 : -1;
}

static int pass(const uint8_t *image, const afx_file_header_t *header, uint32_t frames, double low,
                double high, double *ceiling, uint8_t *out) {
  static uint16_t state[AFX_MAX_FLOW_CHANNELS][AFX_FIELD_COUNT];
  uint32_t started[AFX_MAX_FLOW_CHANNELS] = {0}, at = header->stream_offset;
  uint32_t end = at + header->stream_size, tick = 0;
  uint8_t active[AFX_MAX_FLOW_CHANNELS] = {0};
  double *levels = calloc(bands, sizeof(double));
  if (!levels) return -1;
  memset(state, 0, sizeof(state));
  for (uint32_t frame = 0; frame < frames; ++frame) {
    uint64_t target64 = (uint64_t)frame * header->tick_rate_num / ((uint64_t)RATE * header->tick_rate_den);
    uint32_t target = (uint32_t)target64;
    while (at < end) {
      afx_event_t event;
      if (afx_decode_event(image + at, end - at, &event)) goto failed;
      if (event.opcode >= AFX_OP_WAIT8 && event.opcode <= AFX_OP_WAIT32) {
        if (event.wait > UINT32_MAX - tick || tick + event.wait > target) break;
        tick += event.wait; at += event.bytes; continue;
      }
      at += event.bytes;
      if (event.opcode == AFX_OP_NOTE) {
        if (event.setup >= header->setup_count ||
            afx_apply_setup_fields(state[event.channel], image + event.setup * AFX_SETUP_BYTES, event.mask,
                                   event.values, afx_field_value_bytes(event.mask)))
          goto failed;
        active[event.channel] = 1; started[event.channel] = tick;
      } else if (event.opcode == AFX_OP_PATCH) {
        if (active[event.channel] &&
            afx_apply_fields(state[event.channel], NULL, event.mask, event.values, afx_field_value_bytes(event.mask)))
          goto failed;
      } else if (event.opcode == AFX_OP_KEYOFF) active[event.channel] = 0;
    }
    memset(levels, 0, bands * sizeof(double));
    for (uint32_t ch = 0; ch < AFX_MAX_FLOW_CHANNELS; ++ch) if (active[ch]) {
      uint32_t attenuation = state[ch][AFX_FIELD_TOTAL_LEVEL] >> 8;
      double age = ((uint64_t)(target - started[ch]) * header->tick_rate_den) / (double)header->tick_rate_num;
      double level = pow(10.0, -(double)attenuation / 25.0) * pow(2.0, -2.0 * age / 0.6);
      levels[band_of(frequency_of(state[ch][AFX_FIELD_PITCH]), low, high)] += level;
    }
    for (uint32_t b = 0; b < bands; ++b) {
      if (levels[b] > *ceiling) *ceiling = levels[b];
      if (out) out[(size_t)frame * bands + b] = (uint8_t)lround(255.0 * sqrt(levels[b] / *ceiling));
    }
  }
  free(levels);
  return 0;
failed:
  free(levels);
  return -1;
}

static uint8_t *slurp(const char *path, uint32_t *bytes) {
  FILE *f = fopen(path, "rb");
  if (!f) return NULL;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t *data = n > 0 ? malloc((size_t)n) : NULL;
  if (data && fread(data, 1, (size_t)n, f) != (size_t)n) { free(data); data = NULL; }
  fclose(f);
  *bytes = (uint32_t)n;
  return data;
}

int main(int argc, char **argv) {
  if (argc < 3 || argc > 4) {
    fprintf(stderr, "usage: %s song.afx out.afv [bands]\n", argv[0]);
    return 2;
  }
  if (argc == 4) bands = (uint32_t)strtoul(argv[3], NULL, 10);
  if (bands < 2 || bands > 255) { fprintf(stderr, "bands must be 2..255\n"); return 2; }
  uint32_t bytes = 0;
  uint8_t *afx = slurp(argv[1], &bytes);
  afx_file_header_t header;
  uint64_t duration;
  uint32_t rate_num, rate_den;
  double low, high, ceiling = 0;
  if (!afx || afx_file_validate(afx, bytes, &header) || !header.tick_rate_num || !header.tick_rate_den ||
      afx_flow_duration(afx, bytes, &duration, &rate_num, &rate_den)) {
    fprintf(stderr, "%s: not a valid AFX flow\n", argv[1]);
    return 1;
  }
  uint32_t frames = (uint32_t)((duration * RATE * header.tick_rate_den + header.tick_rate_num - 1u) / header.tick_rate_num);
  const uint8_t *image = afx + header.image_offset;
  size_t out_bytes = HEADER + (size_t)frames * bands;
  uint8_t *visual = calloc(1, out_bytes);
  if (!visual || bounds(image, &header, &low, &high) ||
      pass(image, &header, frames, low, high, &ceiling, NULL) || !ceiling ||
      pass(image, &header, frames, low, high, &ceiling, visual + HEADER)) {
    fprintf(stderr, "cannot make the visualisation\n");
    return 1;
  }
  memcpy(visual, "VIZ1", 4);
  visual[4] = 1; visual[5] = (uint8_t)bands; visual[6] = RATE; visual[7] = 0;
  visual[8] = frames & 0xff; visual[9] = (frames >> 8) & 0xff;
  visual[10] = (frames >> 16) & 0xff; visual[11] = frames >> 24;
  FILE *f = fopen(argv[2], "wb");
  if (!f || fwrite(visual, 1, out_bytes, f) != out_bytes || fclose(f)) {
    fprintf(stderr, "cannot write %s\n", argv[2]);
    return 1;
  }
  printf("%s: %u bands x %u frames (%.1f s), %.1f..%.1f Hz\n", argv[2], bands, frames,
         frames / (double)RATE, low, high);
  return 0;
}
