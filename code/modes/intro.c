/* The intro: a flight at dawn over rows of the game's line landscape, timed
 * to the sunrise music (Also sprach Zarathustra, bars 1-21).
 *
 * Each row is a line like the game's terrain with a black curtain under it,
 * so nearer rows hide farther ones (hidden lines through the depth buffer).
 * A row's shape is midpoint-displaced noise plus the music: the fine AFV
 * (assets/intro/sunrise.afv, 128 bands, made by tools/afv_fine.c) at the
 * moment the camera passes over that row, so the music under the camera is
 * the music you hear and the horizon shows what comes. Low notes lie at the
 * sides, high ones in the middle, mirrored.
 *
 * Distance comes from the PVR's fog table: rows fade into a haze whose
 * colour runs from night to dawn. The sun is built in the secondary
 * accumulation buffer (S): halos are added into S, S is put on the sky where
 * the depth test lets it (behind the ridges), then a share of S is put over
 * the whole picture (bloom), which grows until the picture is white on the
 * last chord. TR runs in presort mode while the intro runs, so the S steps
 * keep their order and their own depth tests. */
#include <dc/pvr.h>
#include <dc/video.h>
#include <enDjinn/enj_enDjinn.h>
#include <mortarlity/modes/intro.h>
#include <mortarlity/sfx/sounds.h>

#include <aicaflow/bank.h>
#include <aicaflow/dsp.h>
#include <aicaflow/host.h>

#include <math.h>
#include <stdalign.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The music, as the AICAflow sunrise player plays it (local.cfg.mk copies
 * the files to build/intro), and its fine visualisation. */
alignas(32) static const uint8_t music_afb[] = {
#embed "../../build/intro/sunrise.afb"
};
alignas(32) static const uint8_t music_afx[] = {
#embed "../../build/intro/sunrise.afx"
};
static const uint8_t music_afv[] = {
#embed "../../assets/intro/sunrise.afv"
};
#ifndef INTRO_DSP
#define INTRO_DSP "room_large"
#endif

/* ---------------------------------------------------------------- timeline
 * Bar starts in seconds (sunrise.py: 60 bpm, broadening from bar 17). */
#define T_CALL1 16.0f   /* bar 5: first trumpet call */
#define T_CALL2 32.0f   /* bar 9 */
#define T_CALL3 48.0f   /* bar 13 */
#define T_BROAD 64.0f   /* bar 17: immer breiter */
#define T_TUTTI 73.31f  /* bar 19: C major, full organ */
#define T_FINAL 83.74f  /* bar 21: the last C */
#define T_WHITE0 (T_FINAL - 0.8f)
#define T_WHITE1 (T_FINAL + 0.9f)
#define T_END (T_FINAL + 4.5f)

typedef struct {
  float t;
  uint32_t rgb;
} ckey_t;

/* The haze the far rows fade into, and the sky at the horizon. */
static const ckey_t fog_keys[] = {
    {0.0f, 0x000000},     {T_CALL1, 0x02030e},  {T_CALL2, 0x120a2a},
    {T_CALL3, 0x3a1640},  {T_BROAD, 0x8a3448},  {T_TUTTI, 0xe07848},
    {T_FINAL, 0xffd8a8},  {T_WHITE1, 0xffffff},
};
/* The top of the sky. */
static const ckey_t sky_keys[] = {
    {0.0f, 0x000000},     {T_CALL2, 0x02020e},  {T_CALL3, 0x080a26},
    {T_BROAD, 0x1c1848},  {T_TUTTI, 0x3c3878},  {T_FINAL, 0xa098c0},
    {T_WHITE1, 0xffffff},
};

typedef struct {
  float t, v;
} fkey_t;

/* The sun's centre below (+) or above (-) the horizon, in pixels. */
static const fkey_t sun_keys[] = {
    {0.0f, 90.0f},  {T_CALL1, 80.0f}, {T_CALL3, 44.0f}, {T_BROAD, 8.0f},
    {T_TUTTI, -40.0f}, {T_FINAL, -92.0f}, {T_END, -110.0f},
};
/* Halo strength (above 1 the halo cores saturate). */
static const fkey_t glow_keys[] = {
    {0.0f, 0.0f},  {T_CALL1 - 4.0f, 0.0f}, {T_CALL1, 0.18f}, {T_CALL2, 0.35f},
    {T_CALL3, 0.6f}, {T_BROAD, 0.9f}, {T_TUTTI, 1.25f}, {T_FINAL, 2.4f},
    {T_WHITE1, 4.0f},
};
/* Share of S put over the whole picture (bloom over the land). */
static const fkey_t bloom_keys[] = {
    {0.0f, 0.0f},  {T_BROAD - 4.0f, 0.0f}, {T_TUTTI, 0.22f},
    {T_FINAL, 0.6f}, {T_WHITE1, 1.0f},
};
/* How far the halos reach, as a factor on their radii. */
static const fkey_t reach_keys[] = {
    {0.0f, 1.0f}, {T_TUTTI, 1.15f}, {T_FINAL, 1.6f}, {T_WHITE1, 3.0f},
};

#define KEYS(k) (k), (int)(sizeof(k) / sizeof((k)[0]))

static float fkey(const fkey_t *k, int n, float t) {
  if (t <= k[0].t) return k[0].v;
  for (int i = 1; i < n; i++) {
    if (t < k[i].t) {
      float u = (t - k[i - 1].t) / (k[i].t - k[i - 1].t);
      return k[i - 1].v + (k[i].v - k[i - 1].v) * u;
    }
  }
  return k[n - 1].v;
}

typedef struct {
  float r, g, b;
} rgb_t;

static rgb_t key_rgb(const ckey_t *k, int n, float t) {
  uint32_t a = k[n - 1].rgb, b = a;
  float u = 0.0f;
  if (t <= k[0].t) {
    a = b = k[0].rgb;
  } else {
    for (int i = 1; i < n; i++) {
      if (t < k[i].t) {
        a = k[i - 1].rgb;
        b = k[i].rgb;
        u = (t - k[i - 1].t) / (k[i].t - k[i - 1].t);
        break;
      }
    }
  }
  rgb_t c;
  c.r = ((float)((a >> 16) & 255) * (1.0f - u) + (float)((b >> 16) & 255) * u) / 255.0f;
  c.g = ((float)((a >> 8) & 255) * (1.0f - u) + (float)((b >> 8) & 255) * u) / 255.0f;
  c.b = ((float)(a & 255) * (1.0f - u) + (float)(b & 255) * u) / 255.0f;
  return c;
}

static uint32_t argb(float a, rgb_t c) {
  float v[4] = {a, c.r, c.g, c.b};
  uint32_t out = 0;
  for (int i = 0; i < 4; i++) {
    float x = v[i] < 0.0f ? 0.0f : v[i] > 1.0f ? 1.0f : v[i];
    out = (out << 8) | (uint32_t)(x * 255.0f + 0.5f);
  }
  return out;
}

/* ---------------------------------------------------------------- camera
 * Rows are ROW_D apart in z. The camera flies at V0 rows a second and slows
 * to V1 over the broadening bars. */
#define V0 6.0f
#define V1 1.4f
#define T_SLOW0 T_BROAD
#define T_SLOW1 (T_FINAL - 2.0f)

static float cam_z(float t) {
  if (t < T_SLOW0) return V0 * t;
  const float z0 = V0 * T_SLOW0, span = T_SLOW1 - T_SLOW0;
  if (t < T_SLOW1) {
    float u = t - T_SLOW0;
    return z0 + V0 * u + (V1 - V0) * u * u / (2.0f * span);
  }
  return z0 + (V0 + V1) * 0.5f * span + V1 * (t - T_SLOW1);
}

/* The time the camera is at z (cam_z rises). */
static float cam_time(float z) {
  float lo = 0.0f, hi = 200.0f;
  if (z <= 0.0f) return z / V0;
  for (int i = 0; i < 30; i++) {
    float mid = (lo + hi) * 0.5f;
    if (cam_z(mid) < z) lo = mid;
    else hi = mid;
  }
  return (lo + hi) * 0.5f;
}

/* ---------------------------------------------------------------- view */
#define FOCAL 320.0f      /* pixels per unit at depth 1 */
#define HORIZON_Y 176.0f  /* the horizon's screen row */
#define CAM_H 2.8f        /* the camera's height above the ground */
#define H_MAX 1.9f        /* the highest peak, below the camera */
#define ROW_D 1.0f
#define ROWS 48           /* rows alive at once */
#define Z_DROP 0.9f       /* a row this close is below the screen: dropped */
#define Z_NOW 3.0f        /* the row this far ahead sounds now */
#define LINE_ARGB 0xff10d040u
/* Depths (1/w): the PVR clears to 0.0001 (KOS's zclip); the sky lies just
 * in front of that, the sun between the sky and the farthest land. */
#define Z_SKY 0.0002f

/* A row's height profile over x in [-XMAX, XMAX], DX apart. */
#define NP 1025
#define DX 0.1f
#define XMAX (DX * (float)(NP / 2))
#define XM_DATA 12.0f   /* the music spans |x| <= XM_DATA */
#define A_NOISE 0.32f
#define A_MUSIC 1.5f

typedef struct {
  int index; /* row number: world z = index * ROW_D */
  float h[NP];
} row_t;

static row_t rows[ROWS];
static float noise[NP], fresh[NP];
static int next_row;    /* the next row number to make */

static float frand(void) { return (float)rand() / (float)RAND_MAX * 2.0f - 1.0f; }

static void displace(float *p, int l, int r, float rough) {
  if (l + 1 >= r) return;
  int m = (l + r) >> 1;
  p[m] = (p[l] + p[r]) * 0.5f + frand() * rough;
  displace(p, l, m, rough * 0.55f);
  displace(p, m, r, rough * 0.55f);
}

/* AFV: 12-byte header, then frames of `bands` bytes at `rate` a second. */
static int afv_bands, afv_rate, afv_frames;
static const uint8_t *afv_data;

static void afv_open(void) {
  afv_bands = music_afv[5];
  afv_rate = music_afv[6];
  afv_frames = (int)(music_afv[8] | (music_afv[9] << 8) | (music_afv[10] << 16) |
                     ((uint32_t)music_afv[11] << 24));
  afv_data = music_afv + 12;
}

/* The music around time t (the loudest frame of each band over a row's
 * time), smoothed over neighbouring bands, 0..1. */
static void music_at(float t, float dt, float *out) {
  static float raw[256];
  int f0 = (int)((t - dt * 0.5f) * (float)afv_rate), f1 = (int)((t + dt * 0.5f) * (float)afv_rate);
  if (f0 < 0) f0 = 0;
  if (f1 >= afv_frames) f1 = afv_frames - 1;
  for (int b = 0; b < afv_bands; b++) raw[b] = 0.0f;
  for (int f = f0; f <= f1; f++) {
    const uint8_t *v = afv_data + f * afv_bands;
    for (int b = 0; b < afv_bands; b++)
      if ((float)v[b] > raw[b]) raw[b] = (float)v[b];
  }
  static const float kernel[5] = {0.11f, 0.24f, 0.30f, 0.24f, 0.11f};
  for (int b = 0; b < afv_bands; b++) {
    float s = 0.0f;
    for (int k = -2; k <= 2; k++) {
      int i = b + k;
      if (i < 0) i = 0;
      if (i >= afv_bands) i = afv_bands - 1;
      s += raw[i] * kernel[k + 2];
    }
    out[b] = s / 255.0f;
  }
}

static void row_make(row_t *row, int index) {
  static float bands[256];
  row->index = index;
  /* Noise that runs on from the row before (AR(1)), so ridges continue. */
  fresh[0] = frand();
  fresh[NP - 1] = frand();
  displace(fresh, 0, NP - 1, 0.9f);
  for (int i = 0; i < NP; i++) noise[i] = noise[i] * 0.8f + fresh[i] * 0.6f;

  float t = cam_time((float)index * ROW_D - Z_NOW);
  float dt = cam_time((float)index * ROW_D - Z_NOW + ROW_D * 0.5f) -
             cam_time((float)index * ROW_D - Z_NOW - ROW_D * 0.5f);
  bool sound = t >= 0.0f && afv_bands > 1;
  if (sound) music_at(t, dt, bands);

  for (int i = 0; i < NP; i++) {
    float x = -XMAX + DX * (float)i, ax = fabsf(x);
    float h = 0.24f + A_NOISE * noise[i];
    if (h < 0.02f) h = 0.02f;
    if (sound) {
      /* Low bands at |x| = 0.85 XM_DATA, high in the middle; past the low
       * end the lowest band tapers out over 0.4 XM_DATA. */
      float u = ax / (0.85f * XM_DATA), m;
      if (u <= 1.0f) {
        float pos = (1.0f - u) * (float)(afv_bands - 1);
        int b = (int)pos;
        float fr = pos - (float)b;
        m = b + 1 < afv_bands ? bands[b] * (1.0f - fr) + bands[b + 1] * fr : bands[b];
      } else {
        float taper = 1.0f - (u - 1.0f) / 0.47f;
        m = taper > 0.0f ? bands[0] * taper * taper : 0.0f;
      }
      h += A_MUSIC * m * sqrtf(m);
    }
    row->h[i] = h > H_MAX ? H_MAX : h;
  }
}

/* ---------------------------------------------------------------- PVR */
static float xs; /* ENJ_XSCALE as a float */

static void hdr_col(pvr_list_t list, bool fog, int src, int dst, bool ssel, bool dsel,
                    int depthcmp, bool zwrite) {
  pvr_poly_cxt_t cxt;
  pvr_poly_cxt_col(&cxt, list);
  cxt.gen.culling = PVR_CULLING_NONE;
  cxt.gen.shading = PVR_SHADE_GOURAUD;
  cxt.gen.fog_type = fog ? PVR_FOG_TABLE : PVR_FOG_DISABLE;
  if (list != PVR_LIST_OP_POLY) {
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.blend.src = src;
    cxt.blend.dst = dst;
    cxt.blend.src_enable = ssel;
    cxt.blend.dst_enable = dsel;
  }
  cxt.depth.comparison = depthcmp;
  cxt.depth.write = zwrite;
  pvr_poly_hdr_t *hdr = (pvr_poly_hdr_t *)pvr_dr_target();
  pvr_poly_compile(hdr, &cxt);
  pvr_dr_commit(hdr);
}

static inline void vtx(float x, float y, float z, uint32_t c, bool eol) {
  pvr_vertex_t *v = (pvr_vertex_t *)pvr_dr_target();
  v->flags = eol ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
  v->x = x * xs;
  v->y = y;
  v->z = z;
  v->u = v->v = 0.0f;
  v->argb = c;
  v->oargb = 0;
  pvr_dr_commit(v);
}

/* Screen corners as x0,y0 .. x1,y1, one colour per edge (top, bottom). */
static void quad(float x0, float y0, float x1, float y1, float z, uint32_t top, uint32_t bottom) {
  vtx(x0, y0, z, top, false);
  vtx(x1, y0, z, top, false);
  vtx(x0, y1, z, bottom, false);
  vtx(x1, y1, z, bottom, true);
}

/* The fog table: entry k starts at 1/w * FOG_D = 2^(k/16) (1 + k%16 / 16),
 * the far end first. */
#define FOG_D 50.0f
static void fog_setup(void) {
  float table[129];
  for (int k = 0; k <= 128; k++) {
    float zs = k == 128 ? 256.0f : ldexpf(1.0f + (float)(k & 15) / 16.0f, k >> 4);
    float dist = FOG_D / zs;
    float u = (dist - 7.0f) / (FOG_D - 4.0f - 7.0f);
    u = u < 0.0f ? 0.0f : u > 1.0f ? 1.0f : u;
    table[k] = u * u * (3.0f - 2.0f * u);
  }
  pvr_fog_table_color(1.0f, 0.0f, 0.0f, 0.0f);
  pvr_fog_far_depth(FOG_D);
  pvr_fog_table_custom(table);
}

/* ---------------------------------------------------------------- state */
static struct {
  bool started, done;
  enj_mode_t *after;
  afx_bank_t bank;
  afx_asset_t flow;
  afx_instance_t instance;
  uint32_t start_tick;
  bool music_ok;
  uint64_t clock0_ms;
  float t; /* music time, seconds */
  int frames, late_frames;
  uint64_t last_frame_ns;
  float worst_build_ms, worst_render_ms;
  int print_second;
} s;

static float cos_tab[33], sin_tab[33];

static int music_start(void) {
  afx_dsp_program_t program;
  int r = afx_bank_load_memory(&s.bank, music_afb, sizeof(music_afb));
  if (!r) r = afx_bank_flow_upload(&s.bank, music_afx, sizeof(music_afx), &s.flow);
  if (!r && !afx_dsp_program_preset(&program, INTRO_DSP)) r = afx_dsp_scene_program(&program, sizeof(program));
  if (!r) r = afx_instance_activate(s.flow, &s.instance);
  if (!r) r = afx_instance_gain(s.instance, 255);
  for (int i = 0; !r && i < 2000; i++) {
    afx_instance_status_t st;
    int q = afx_instance_status(s.instance, &st);
    if (!q && st.state == AFX_RUNNING) break;
    if (!q && (st.state == AFX_ERROR || st.state == AFX_DONE)) r = -1;
    thd_sleep(1);
  }
  if (!r) r = afx_dsp_scene_returns(true);
  s.start_tick = afx_instance_start_tick(s.instance);
  return r;
}

static void music_end(void) {
  if (s.instance) {
    afx_instance_status_t st;
    if (afx_instance_status(s.instance, &st) == 0 && st.state != AFX_DONE) {
      afx_instance_stop(s.instance);
      for (int i = 0; i < 500; i++) {
        int q = afx_instance_status(s.instance, &st);
        if (q || st.state == AFX_DONE || st.state == AFX_FREE) break;
        thd_sleep(1);
      }
    }
  }
  afx_dsp_scene_disable();
  if (s.flow) afx_asset_free(s.flow);
  afx_bank_release(&s.bank);
  s.flow = 0;
  s.instance = 0;
}

static void intro_start(void) {
  xs = (float)ENJ_XSCALE;
  for (int i = 0; i <= 32; i++) {
    float a = (float)i * (6.2831853f / 32.0f);
    cos_tab[i] = cosf(a);
    sin_tab[i] = sinf(a);
  }
  afv_open();
  srand(1896);
  for (int i = 0; i < NP; i++) noise[i] = 0.0f;
  next_row = 0;
  for (int i = 0; i < ROWS; i++) row_make(&rows[i], next_row++);
  fog_setup();
  int r = music_start();
  s.music_ok = r == 0;
  s.clock0_ms = timer_ms_gettime64();
  printf("intro: music %s (%d), AFV %d bands x %d frames\n", r ? "FAILED" : "started", r,
         afv_bands, afv_frames);
  s.started = true;
}

/* ---------------------------------------------------------------- drawing */
static void draw_op(void *data) {
  (void)data;
  const float t = s.t, W = (float)vid_mode->width, H = (float)vid_mode->height, CX = W * 0.5f;
  if (t >= T_WHITE1) {
    hdr_col(PVR_LIST_OP_POLY, false, 0, 0, false, false, PVR_DEPTHCMP_ALWAYS, true);
    quad(0.0f, 0.0f, W, H, Z_SKY, 0xffffffffu, 0xffffffffu);
    return;
  }
  rgb_t fog = key_rgb(KEYS(fog_keys), t), top = key_rgb(KEYS(sky_keys), t);
  pvr_fog_table_color(1.0f, fog.r, fog.g, fog.b);

  /* Sky, behind everything, no fog. */
  hdr_col(PVR_LIST_OP_POLY, false, 0, 0, false, false, PVR_DEPTHCMP_GEQUAL, true);
  quad(0.0f, 0.0f, W, HORIZON_Y, Z_SKY, argb(1.0f, top), argb(1.0f, fog));
  quad(0.0f, HORIZON_Y, W, H, Z_SKY, argb(1.0f, fog), argb(1.0f, fog));

  /* Ground, rows' curtains and lines: one header, fog from the table. */
  hdr_col(PVR_LIST_OP_POLY, true, 0, 0, false, false, PVR_DEPTHCMP_GEQUAL, true);
  {
    const float zn = 0.8f, zf = FOG_D + 10.0f, sn = FOCAL / zn, sf = FOCAL / zf;
    const float xn = (CX + 8.0f) / sn, xf = (CX + 8.0f) / sf;
    vtx(CX - xf * sf, HORIZON_Y + CAM_H * sf, 1.0f / zf, 0xff000000u, false);
    vtx(CX + xf * sf, HORIZON_Y + CAM_H * sf, 1.0f / zf, 0xff000000u, false);
    vtx(CX - xn * sn, HORIZON_Y + CAM_H * sn, 1.0f / zn, 0xff000000u, false);
    vtx(CX + xn * sn, HORIZON_Y + CAM_H * sn, 1.0f / zn, 0xff000000u, true);
  }

  const float camz = cam_z(t);
  static float px[NP], py[NP];
  for (int r = 0; r < ROWS; r++) {
    const row_t *row = &rows[r];
    const float zc = (float)row->index * ROW_D - camz;
    if (zc < Z_DROP) continue;
    const float k = FOCAL / zc, iw = 1.0f / zc;
    const float ground = HORIZON_Y + CAM_H * k;
    if (HORIZON_Y + (CAM_H - H_MAX) * k > H + 4.0f) continue;
    /* Samples about 8 pixels apart on a power-of-two grid of the profile. */
    int step = 1;
    while (step < 256 && DX * (float)(step * 2) * k <= 10.0f) step <<= 1;
    const float span = (CX + 12.0f) / k;
    int m = (int)(span / (DX * (float)step)) + 1;
    const int c = NP / 2;
    if (m * step > c) m = c / step;
    int n = 0;
    for (int j = -m; j <= m; j++) {
      int i = c + j * step;
      px[n] = CX + k * (DX * (float)(j * step));
      py[n] = HORIZON_Y + k * (CAM_H - row->h[i]);
      n++;
    }
    if (n < 2) continue;
    /* Curtain: black from the line down to the ground. */
    for (int j = 0; j < n; j++) {
      vtx(px[j], py[j], iw, 0xff000000u, false);
      vtx(px[j], ground, iw, 0xff000000u, j == n - 1);
    }
    /* Line, a little nearer than its curtain. */
    const float hw = 0.55f + 1.4f / zc, lz = iw * 1.004f;
    for (int j = 0; j < n; j++) {
      int a = j > 0 ? j - 1 : j, b = j < n - 1 ? j + 1 : j;
      float dx = px[b] - px[a], dy = py[b] - py[a];
      float inv = 1.0f / sqrtf(dx * dx + dy * dy + 1e-6f);
      float nx = -dy * inv * hw, ny = dx * inv * hw;
      vtx(px[j] + nx, py[j] + ny, lz, LINE_ARGB, false);
      vtx(px[j] - nx, py[j] - ny, lz, LINE_ARGB, j == n - 1);
    }
  }
}

/* A disc of radius r around (x, y): centre colour c, rim colour e, as a
 * strip through the centre. */
static void disc(float x, float y, float r, float z, uint32_t c, uint32_t e) {
  for (int i = 0; i <= 32; i++) {
    vtx(x, y, z, c, false);
    vtx(x + r * cos_tab[i], y + r * sin_tab[i], z, e, i == 32);
  }
}

#define Z_SUN 0.001f
#define SUN_R 34.0f

static void draw_tr(void *data) {
  (void)data;
  const float t = s.t, W = (float)vid_mode->width, H = (float)vid_mode->height;
  if (t >= T_WHITE1) return;
  const float glow = fkey(KEYS(glow_keys), t);
  if (glow > 0.0f) {
    const float sx = W * 0.5f, sy = HORIZON_Y + fkey(KEYS(sun_keys), t);
    const float reach = fkey(KEYS(reach_keys), t), bloom = fkey(KEYS(bloom_keys), t);
    static const struct {
      float radius, r, g, b, a;
    } halos[] = {
        {13.0f, 0.75f, 0.30f, 0.20f, 0.30f}, {6.5f, 0.85f, 0.45f, 0.22f, 0.40f},
        {3.2f, 0.95f, 0.65f, 0.35f, 0.55f},  {1.7f, 1.0f, 0.85f, 0.60f, 0.75f},
    };
    const float big = SUN_R * halos[0].radius * reach;
    float x0 = sx - big, x1 = sx + big, y0 = sy - big, y1 = sy + big;
    x0 = x0 < 0.0f ? 0.0f : x0;
    y0 = y0 < 0.0f ? 0.0f : y0;
    x1 = x1 > W ? W : x1;
    y1 = y1 > H ? H : y1;

    /* 1. S = 0 over the halos' box. */
    hdr_col(PVR_LIST_TR_POLY, false, PVR_BLEND_ONE, PVR_BLEND_ZERO, false, true,
            PVR_DEPTHCMP_ALWAYS, false);
    quad(x0, y0, x1, y1, Z_SUN, 0x00000000u, 0x00000000u);
    /* 2. S += halos and the disc. Alpha carries the bloom share. */
    hdr_col(PVR_LIST_TR_POLY, false, PVR_BLEND_ONE, PVR_BLEND_ONE, false, true,
            PVR_DEPTHCMP_ALWAYS, false);
    for (unsigned i = 0; i < sizeof(halos) / sizeof(halos[0]); i++) {
      rgb_t c = {halos[i].r * glow, halos[i].g * glow, halos[i].b * glow};
      disc(sx, sy, SUN_R * halos[i].radius * reach, Z_SUN, argb(halos[i].a * bloom * glow, c),
           0x00000000u);
    }
    rgb_t core = {1.0f * glow * 1.6f, 0.95f * glow * 1.6f, 0.80f * glow * 1.6f};
    uint32_t cc = argb(bloom, core);
    disc(sx, sy, SUN_R, Z_SUN, cc, cc);
    /* 3. P += S where the sky shows (the land is nearer: depth test). */
    hdr_col(PVR_LIST_TR_POLY, false, PVR_BLEND_ONE, PVR_BLEND_ONE, true, false,
            PVR_DEPTHCMP_GEQUAL, false);
    quad(x0, y0, x1, y1, Z_SUN, 0xffffffffu, 0xffffffffu);
    /* 4. P += S * S.alpha everywhere: the bloom over the land. */
    if (bloom > 0.0f) {
      hdr_col(PVR_LIST_TR_POLY, false, PVR_BLEND_SRCALPHA, PVR_BLEND_ONE, true, false,
              PVR_DEPTHCMP_ALWAYS, false);
      quad(x0, y0, x1, y1, 10.0f, 0xffffffffu, 0xffffffffu);
    }
  }
  /* Out of black at the start, into white at the end. */
  float black = t < 5.0f ? 1.0f - t / 5.0f : 0.0f;
  float white = t > T_WHITE0 ? (t - T_WHITE0) / (T_WHITE1 - T_WHITE0) : 0.0f;
  if (black > 0.0f || white > 0.0f) {
    hdr_col(PVR_LIST_TR_POLY, false, PVR_BLEND_SRCALPHA, PVR_BLEND_INVSRCALPHA, false, false,
            PVR_DEPTHCMP_ALWAYS, false);
    if (black > 0.0f) quad(0.0f, 0.0f, W, H, 20.0f, argb(black, (rgb_t){0, 0, 0}), argb(black, (rgb_t){0, 0, 0}));
    if (white > 0.0f) quad(0.0f, 0.0f, W, H, 20.0f, argb(white, (rgb_t){1, 1, 1}), argb(white, (rgb_t){1, 1, 1}));
  }
}

/* ---------------------------------------------------------------- mode */
static void intro_finish(void) {
  pvr_stats_t st;
  pvr_get_stats(&st);
  printf("intro: done at %d ms, %d frames, %d late, worst build %d us, worst render %d us, "
         "vertex buffer max %u\n",
         (int)(s.t * 1000.0f), s.frames, s.late_frames, (int)(s.worst_build_ms * 1000.0f),
         (int)(s.worst_render_ms * 1000.0f), (unsigned)st.vtx_buffer_used_max);
  music_end();
  pvr_set_presort_mode(false);
  sfx_init();
  s.done = true;
#ifdef APDS_INTRO_EXIT
  enj_state_flag_shutdown(NULL);
#else
  enj_mode_set(s.after);
#endif
}

static void intro_updater(void *data) {
  (void)data;
  if (s.done) return;
  if (!s.started) intro_start();
  uint64_t t0 = timer_ns_gettime64();

  if (s.music_ok) s.t = (float)(int32_t)(afx_status_timer_ticks() - s.start_tick) / 1000.0f;
  else s.t = (float)(timer_ms_gettime64() - s.clock0_ms) / 1000.0f;
  if (s.t < 0.0f) s.t = 0.0f;

  enj_ctrlr_state_t **ctrl = enj_ctrl_get_states();
  bool skip = ctrl[0] && ctrl[0]->button.START == ENJ_BUTTON_DOWN_THIS_FRAME;
  if (skip || s.t >= T_END) {
    intro_finish();
    return;
  }

  /* Rows behind the camera make room for new ones at the far end. */
  const float camz = cam_z(s.t);
  for (int r = 0; r < ROWS; r++) {
    if ((float)rows[r].index * ROW_D - camz < Z_DROP) row_make(&rows[r], next_row++);
  }

  pvr_set_presort_mode(true);
  enj_render_list_add(PVR_LIST_OP_POLY, draw_op, NULL);
  enj_render_list_add(PVR_LIST_TR_POLY, draw_tr, NULL);

  /* Numbers for the console log, once a second. */
  pvr_stats_t st;
  pvr_get_stats(&st);
  float build = (float)(timer_ns_gettime64() - t0) * 1e-6f, render = (float)st.rnd_last_time * 1e-6f;
  if (s.frames > 2) {
    if (st.frame_last_time > 17500000u) s.late_frames++;
    if (build > s.worst_build_ms) s.worst_build_ms = build;
    if (render > s.worst_render_ms) s.worst_render_ms = render;
  }
  s.frames++;
  if ((int)s.t != s.print_second) {
    s.print_second = (int)s.t;
    printf("intro: t=%d fps=%d render=%d us frame=%d us vtx=%u late=%d\n", s.print_second,
           (int)(st.frame_rate + 0.5f), (int)(st.rnd_last_time / 1000u),
           (int)(st.frame_last_time / 1000u), (unsigned)st.vtx_buffer_used, s.late_frames);
  }
}

static enj_mode_t intro_mode = {
    .name = "Intro",
    .mode_updater = intro_updater,
    .on_activation_fn = NULL,
    .data = NULL,
    .no_soft_reset = 1,
};

enj_mode_t *intro_mode_get(enj_mode_t *after) {
  s.after = after;
  return &intro_mode;
}
