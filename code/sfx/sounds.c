#include <dc/video.h>
#include <enDjinn/enj_enDjinn.h>
#include <mortarlity/sfx/sounds.h>

#include <aicaflow/bank.h>
#include <aicaflow/codec.h>
#include <aicaflow/host.h>

#include <malloc.h>
#include <stdalign.h>
#include <stdbool.h>
#include <string.h>
#include <sys/param.h>

/* AICAflow's ARM7 firmware, from the AICAflow submodule. */
alignas(32) static const unsigned char firmware[] = {
#embed "../../AICAflow/firmware/aicaflow.drv"
};

/* The effects as 16-bit mono WAV, made from assets/aicaflow by local.cfg.mk,
 * which also sets each one's sample rate. */
static const unsigned char launch_wav[] = {
#embed "../../build/sfx/launch.wav"
};
static const unsigned char thudd_wav[] = {
#embed "../../build/sfx/thudd.wav"
};
static const unsigned char children_yay_wav[] = {
#embed "../../build/sfx/children_yay.wav"
};
static const unsigned char yay_subdued_wav[] = {
#embed "../../build/sfx/yay_subdued.wav"
};
static const unsigned char sarcastic_wav[] = {
#embed "../../build/sfx/sarcastic.wav"
};

static const struct {
  const unsigned char *data;
  uint32_t size;
} wavs[SFX_COUNT] = {
    [SFX_LAUNCH] = {launch_wav, sizeof(launch_wav)},
    [SFX_THUD] = {thudd_wav, sizeof(thudd_wav)},
    [SFX_YAY_ENTHUSIASTIC] = {children_yay_wav, sizeof(children_yay_wav)},
    [SFX_YAY_SUBDUED] = {yay_subdued_wav, sizeof(yay_subdued_wav)},
    [SFX_SARCASTIC] = {sarcastic_wav, sizeof(sarcastic_wav)},
};

typedef struct {
  const uint8_t *samples;
  uint32_t frames;
  uint32_t rate;
} pcm_t;

enum {
  BANK_ID_LOW = 0x53445041u, /* "APDS" */
  /* Zeros after each sample, for the AICA's interpolation past the end. */
  GUARD_BYTES = 32,
  /* A flow file: header, one relocation, then the image (setup and stream). */
  FLOW_RELOCATION = AFX_FILE_HEADER_BYTES,
  FLOW_IMAGE = 96,
  FLOW_STREAM_MAX = 32,
};

static afx_bank_t bank;
static afx_asset_t flows[SFX_COUNT];

/* A canonical RIFF WAVE: PCM, mono, 16 bits. */
static int wav_parse(const uint8_t *p, uint32_t size, pcm_t *out) {
  bool have_format = false;
  if (size < 12 || memcmp(p, "RIFF", 4) || memcmp(p + 8, "WAVE", 4)) {
    return -1;
  }
  for (uint32_t pos = 12; pos + 8 <= size;) {
    const uint8_t *chunk = p + pos;
    const uint32_t bytes = afx_read32(chunk + 4);
    pos += 8;
    if (bytes > size - pos) {
      return -1;
    }
    if (!memcmp(chunk, "fmt ", 4)) {
      if (bytes < 16 || afx_read16(p + pos) != 1 || afx_read16(p + pos + 2) != 1 ||
          afx_read16(p + pos + 14) != 16) {
        return -1;
      }
      out->rate = afx_read32(p + pos + 4);
      have_format = true;
    } else if (!memcmp(chunk, "data", 4)) {
      if (!have_format) {
        return -1;
      }
      out->samples = p + pos;
      out->frames = bytes / 2;
      /* The loop end register is 16 bits. */
      return out->frames && out->frames <= UINT16_MAX ? 0 : -1;
    }
    pos += bytes + (bytes & 1);
  }
  return -1;
}

/* The AICA plays a sample at 44100 * 2^OCT * (1 + FNS / 1024) Hz: OCT is
 * signed, in bits 11-14, FNS in bits 0-9. */
static uint16_t pitch_word(uint32_t rate) {
  int oct = 0;
  uint32_t base = 44100;
  while (rate < base) {
    base >>= 1;
    --oct;
  }
  while (rate >= base * 2) {
    base <<= 1;
    ++oct;
  }
  uint32_t fns = ((rate - base) * 1024u + base / 2) / base;
  return (uint16_t)(((uint32_t)(oct & 0xf) << 11) | MIN(fns, 1023u));
}

/* Pan 0 (left) .. 31 (right) in the AICA's encoding: bit 4 picks the left
 * side, the low bits attenuate the other; 0x10 and 0x00 are both centre. */
static uint8_t direct_pan(uint8_t pan) {
  return pan < 16 ? (uint8_t)(0x10u | (15u - pan)) : (uint8_t)(pan - 16u);
}

/* All samples in one bank, each at a 32-byte boundary. */
static int load_bank(const pcm_t pcm[SFX_COUNT], uint32_t offsets[SFX_COUNT]) {
  uint32_t payload = 0;
  for (int i = 0; i < SFX_COUNT; i++) {
    offsets[i] = payload;
    payload = (payload + pcm[i].frames * 2u + GUARD_BYTES + 31u) & ~31u;
  }
  const uint32_t total = AFX_BANK_HEADER_BYTES + payload;
  uint8_t *file = memalign(32, total);
  if (!file) {
    return -1;
  }
  memset(file, 0, total);
  afx_write32(file, AFX_BANK_MAGIC);
  afx_write32(file + 4, AFX_BANK_VERSION);
  afx_write32(file + 8, BANK_ID_LOW);
  afx_write32(file + 12, 0);
  afx_write32(file + 16, AFX_BANK_HEADER_BYTES);
  afx_write32(file + 20, payload);
  afx_write32(file + 24, total);
  for (int i = 0; i < SFX_COUNT; i++) {
    memcpy(file + AFX_BANK_HEADER_BYTES + offsets[i], pcm[i].samples, pcm[i].frames * 2u);
  }
  const int result = afx_bank_load_memory(&bank, file, total);
  free(file); /* the bank is in sound RAM now */
  return result;
}

static int append_event(uint8_t *stream, uint32_t *written, const afx_event_t *event,
                        const uint16_t *values) {
  uint32_t bytes;
  if (afx_encode_event(stream + *written, FLOW_STREAM_MAX - *written, event, values, &bytes)) {
    return -1;
  }
  *written += bytes;
  return 0;
}

/* One voice plays the sample once: NOTE, wait out its length, KEYOFF, END.
 * The instance ends there and AICAflow recycles it. */
static int make_flow(const pcm_t *pcm, uint32_t bank_offset, afx_asset_t *out_flow) {
  uint8_t file[FLOW_IMAGE + AFX_SETUP_BYTES + FLOW_STREAM_MAX] = {0};
  uint8_t *setup = file + FLOW_IMAGE;
  uint8_t *stream = setup + AFX_SETUP_BYTES;
  uint16_t fields[AFX_FIELD_COUNT] = {0};

  fields[AFX_FIELD_CONTROL] = (uint16_t)(bank_offset >> 16); /* 16-bit PCM, no loop */
  fields[AFX_FIELD_SAMPLE_LOW] = (uint16_t)bank_offset;
  fields[AFX_FIELD_LOOP_END] = (uint16_t)(pcm->frames - 1u);
  fields[AFX_FIELD_ENV_AD] = 0x001f; /* full level at once, held */
  fields[AFX_FIELD_ENV_DR] = 0x001f; /* fast release at KEYOFF */
  fields[AFX_FIELD_PITCH] = pitch_word(pcm->rate);
  fields[AFX_FIELD_DIRECT] = (uint16_t)(0x0f00u | direct_pan(16)); /* sfx_play pans it */
  fields[AFX_FIELD_MIX] = 0x0024; /* no attenuation, filter off */
  for (unsigned f = AFX_FIELD_FILTER_LEVEL0; f <= AFX_FIELD_FILTER_LEVEL4; ++f) {
    fields[f] = 0x1fff;
  }
  fields[AFX_FIELD_FILTER_AD] = fields[AFX_FIELD_FILTER_DR] = 0x1f1f;
  for (unsigned f = 0; f < AFX_FIELD_COUNT; ++f) {
    afx_write16(setup + f * 2u, fields[f]);
  }

  /* Ticks are milliseconds; round the length up. */
  const uint32_t ticks = (pcm->frames * 1000u + pcm->rate - 1u) / pcm->rate;
  const uint16_t note[] = {fields[AFX_FIELD_PITCH], fields[AFX_FIELD_MIX]};
  uint32_t written = 0;
  if (append_event(stream, &written,
                   &(afx_event_t){.opcode = AFX_OP_NOTE_PL, .channel = 0, .setup = 0,
                                  .mask = AFX_NOTE_PL_MASK},
                   note) ||
      append_event(stream, &written, &(afx_event_t){.opcode = AFX_OP_WAIT16, .wait = ticks},
                   NULL) ||
      append_event(stream, &written, &(afx_event_t){.opcode = AFX_OP_KEYOFF, .channel = 0},
                   NULL) ||
      written >= FLOW_STREAM_MAX) {
    return -1;
  }
  stream[written++] = AFX_OP_END;

  const uint32_t image_bytes = AFX_SETUP_BYTES + written;
  const uint32_t total = FLOW_IMAGE + image_bytes;
  afx_file_header_t header = {
      .magic = AFX_FILE_MAGIC,
      .abi = AFX_FILE_VERSION,
      .total_size = total,
      .image_offset = FLOW_IMAGE,
      .image_size = image_bytes,
      .stream_offset = AFX_SETUP_BYTES,
      .stream_size = written,
      .control_id = afx_control_id(setup, image_bytes),
      .setup_count = 1,
      .bank_id_low = bank.id.low,
      .bank_id_high = bank.id.high,
      .relocations_offset = FLOW_RELOCATION,
      .relocation_count = 1,
      .required_channels = 1,
      .tick_rate_num = 1000,
      .tick_rate_den = 1,
  };
  /* The setup's sample address, bank-relative. */
  afx_write32(file + FLOW_RELOCATION, 0);
  afx_write32(file + FLOW_RELOCATION + 4, bank_offset);
  afx_write32(file + FLOW_RELOCATION + 8, pcm->frames * 2u);
  afx_encode_header(file, &header);

  /* A library built without AFX_VALIDATE_ASSETS trusts the header's work
   * profile and refuses a file without one. */
  afx_file_header_t checked;
  afx_validation_profile_t profile;
  if (afx_file_validate_profile(file, total, &checked, &profile)) {
    return -1;
  }
  header.work_profile = AFX_WORK_PROFILE(profile.peak_commands, profile.peak_register_writes);
  afx_encode_header(file, &header);
  return afx_bank_flow_upload(&bank, file, total, out_flow);
}

static bool driver_ready;

int sfx_driver_init() {
  if (driver_ready) {
    return 0;
  }
  int result = afx_init(firmware, sizeof(firmware));
  if (result) {
    ENJ_DEBUG_PRINT("afx_init failed: %d\n", result);
    return result;
  }
  driver_ready = true;
  return 0;
}

void sfx_init() {
  pcm_t pcm[SFX_COUNT];
  uint32_t offsets[SFX_COUNT];
  int result = sfx_driver_init();
  if (result) {
    return;
  }
  for (int i = 0; i < SFX_COUNT; i++) {
    if (wav_parse(wavs[i].data, wavs[i].size, &pcm[i])) {
      ENJ_DEBUG_PRINT("SFX %d: not a mono 16-bit WAV of at most 65535 frames\n", i);
      return;
    }
  }
  result = load_bank(pcm, offsets);
  if (result) {
    ENJ_DEBUG_PRINT("SFX bank failed: %d\n", result);
    return;
  }
  for (int i = 0; i < SFX_COUNT; i++) {
    result = make_flow(&pcm[i], offsets[i], &flows[i]);
    if (result) {
      ENJ_DEBUG_PRINT("SFX %d: flow failed: %d\n", i, result);
      flows[i] = 0;
    }
  }
}

void sfx_shutdown() {
  afx_shutdown();
  driver_ready = false;
}

/* volume and pan 0..255 as before; pan 128 is centre. */
int sfx_play(sfx_ref_t sfx, int volume, int pan) {
  afx_instance_t instance;
  if (sfx >= SFX_COUNT || !flows[sfx]) {
    return -1;
  }
  /* No free voice or slot: the sound is dropped. */
  if (afx_instance_activate(flows[sfx], &instance)) {
    return -1;
  }
  /* Both are queued behind the activation; the patch holds for its NOTE. */
  const uint16_t direct =
      (uint16_t)(0x0f00u | direct_pan((uint8_t)((MIN(MAX(pan, 0), 255) * 31 + 127) / 255)));
  (void)afx_instance_patch(instance, 0, 1u << AFX_FIELD_DIRECT, &direct);
  (void)afx_instance_gain(instance, (uint8_t)MIN(MAX(volume, 0), 255));
  return 0;
}

int sfx_pos2pan(float xpos) {
  float pan_ratio = (xpos / (float)vid_mode->width);
  return (int)(pan_ratio * 255.0f);
}
