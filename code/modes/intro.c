/* The intro: a flight at dawn over rows of the game's line landscape, timed
 * to the sunrise music (Also sprach Zarathustra, bars 1-21).
 *
 * Each row is a line like the game's terrain with a black curtain under it;
 * the depth buffer makes every row hide what lies behind it. A row's shape
 * is the game's own terrain (terrain_generate: its hills and the flat
 * player platforms), sections that run into each other over a few rows,
 * walls at the sides, and the music in the middle:
 * the fine AFV (assets/intro/sunrise.afv, 128 bands, tools/afv_fine.c) at
 * the moment the camera passes over that row, low notes at the sides, high
 * ones in the middle, mirrored.
 *
 * The camera starts close to the ground and weaves along the low ground
 * between the heights, banking into each sideways move. Each crescendo
 * lifts it as much as the music rises, and it comes down again after; on the strongest (bar 19, full organ) it climbs, flying on
 * at the same speed, until the
 * land lies below the horizon and the sun is in full view. The last chord
 * turns the picture white.
 *
 * Distance is a haze, linear from the camera to near the horizon, whose
 * colour runs from night to dawn and is lit by the sun's glow: rows and
 * ground take it in their vertex colours (a row lies at one depth), so the
 * far land melts into the bright sky around the sun. The camera's height
 * follows a damped spring, and its nose pitches with the climb. The sun
 * itself is added up in the secondary accumulation buffer (S) in a small
 * box, then put on the picture where the depth test lets it (the sky, not
 * the land); while the camera lifts its disc clear of the land, it flares
 * and burns into the far ridges. TR runs in presort mode while the intro
 * runs, so the S steps keep their order and their own depth tests. */
#include <dc/pvr.h>
#include <dc/video.h>
#include <enDjinn/enj_enDjinn.h>
#include <mortarlity/game/terrain.h>
#include <mortarlity/modes/intro.h>
#include <mortarlity/sfx/sounds.h>

#include <aicaflow/bank.h>
#include <aicaflow/dsp.h>
#include <aicaflow/host.h>
#include <sh4zam/shz_sh4zam.h>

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
#ifdef INTRO_SWAP_MS
/* The song in two parts: bank A (slot 1) up to INTRO_SWAP_MS, bank B (slot 2)
 * after it, in the same AICA RAM. B streams in by DMA from here. */
alignas(32) static const uint8_t music_a_afb[] = {
#embed "../../build/intro/sunrise.a.afb"
};
alignas(32) static const uint8_t music_b_afb[] = {
#embed "../../build/intro/sunrise.b.afb"
};
#endif
alignas(32) static const uint8_t music_afx[] = {
#embed "../../build/intro/sunrise.afx"
};
static const uint8_t music_afv[] = {
#embed "../../build/intro/sunrise.afv"
};
/* The reverb: the music folder's own hall program when it brings one
 * (hall.h, copied to build/intro; its ring is 32K words), else a preset. */
#ifdef INTRO_DSP_HALL
#include "hall.h"
#define INTRO_DSP_RBL 2
#endif
#ifndef INTRO_DSP
#define INTRO_DSP "room_large"
/* The flow's speed, 256 = as written: AICAflow plays the notes sooner (the
 * samples, pitch and reverb are unchanged), and the intro's clock (music
 * time) runs this much faster than the wall clock. */
#ifndef INTRO_TEMPO_Q8
#define INTRO_TEMPO_Q8 256 /* as written: the song keeps a 1973 recording's pacing */
#endif
#define INTRO_TEMPO ((float)INTRO_TEMPO_Q8 * (1.0f / 256.0f))
#endif

/* ---------------------------------------------------------------- timeline
 * Bar starts in seconds (sunrise.py's MARKS: the pacing of the Berliner
 * Philharmoniker under Karajan, 1973). */
#define T_CALL1 15.9f   /* bar 5: first trumpet call */
#define T_CALL2 35.75f  /* bar 9 */
#define T_CALL3 55.45f  /* bar 13 */
#define T_BROAD 75.15f  /* bar 17: immer breiter */
#define T_TUTTI 87.85f  /* bar 19: C major, full organ */
#define T_FINAL 99.45f  /* bar 21: the last C */
/* A share of the way from bar 19 to bar 21. */
#define T_LATE(u) (T_TUTTI + (u) * (T_FINAL - T_TUTTI))
#define T_WHITE0 (T_FINAL - 0.3f)
#define T_DISC_GONE T_LATE(0.21f) /* the corona hides the disc from here (draw_tr_body) */
#define T_WHITE1 (T_FINAL + 1.3f)
#ifdef INTRO_STOP_AT /* test runs: stop early */
#define T_END ((float)INTRO_STOP_AT)
#else
#define T_END (T_FINAL + 7.3f) /* the last words are gone by T_FINAL + 7 */
#endif

#ifdef APDS_INTRO_SHOTS
/* pc-enDjinn only: APDS_SHOTS=DIR writes every APDS_SHOT_STEP-th frame
 * (default 1) from second APDS_SHOT_FROM to APDS_SHOT_TO (wall seconds) as
 * DIR/NNNNN.ppm, the clock stepping 1/60 s a frame whatever the host's
 * speed, for videos and side-by-side tuning. */
#include <pc_endjinn/capture.h>
static const char *shot_dir;
static int shot_frame, shot_from, shot_to = 1 << 30, shot_step = 1;
static void shots_setup(void) {
  shot_dir = getenv("APDS_SHOTS");
  const char *e;
  if ((e = getenv("APDS_SHOT_FROM"))) shot_from = (int)(atof(e) * 60.0f + 0.5f);
  if ((e = getenv("APDS_SHOT_TO"))) shot_to = (int)(atof(e) * 60.0f + 0.5f);
  if ((e = getenv("APDS_SHOT_STEP"))) shot_step = atoi(e) > 0 ? atoi(e) : 1;
}
static void shot_take(void) {
  if (!shot_dir) return;
  if (shot_frame >= shot_from && shot_frame <= shot_to && (shot_frame - shot_from) % shot_step == 0) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%05d.ppm", shot_dir, shot_frame);
    enj_pc_capture_next_frame(path);
  }
  if (shot_frame > shot_to) enj_state_flag_shutdown(NULL);
  shot_frame++;
}
#endif

/* CPU time by part, summed over a second, for the console log. */
enum { P_SKY, P_GROUND, P_ROWS, P_ROWCALC, P_ROWSEND, P_TR, P_ROWMAKE, P_CAMERA, P_PARTS };
static uint64_t prof_sum[P_PARTS], prof_frame, prof_worst;
static int prof_frames;
static uint64_t prof_t; /* draw_op's running mark */
static const char *const prof_name[P_PARTS] __attribute__((unused)) = {"sky", "ground", "rows", "rowcalc", "rowsend", "tr", "rowmake", "camera"};
static inline uint64_t prof_now(void) { return timer_ns_gettime64(); }
static inline void prof_add(int part, uint64_t *t) {
  uint64_t now = prof_now(), d = now - *t;
  prof_sum[part] += d;
  prof_frame += d;
  *t = now;
}
/* A part of a part already counted: the sum only. */
static inline void prof_sub(int part, uint64_t *t) {
  uint64_t now = prof_now();
  prof_sum[part] += now - *t;
  *t = now;
}

typedef struct {
  float t;
  uint32_t rgb;
} ckey_t;

/* The haze the far rows fade into, and the sky at the horizon. */
static const ckey_t fog_keys[] = {
    {0.0f, 0x000000},    {T_CALL1, 0x03040f}, {T_CALL2, 0x140b2c}, {T_CALL3, 0x3c1842},
    {T_BROAD, 0x8a3448}, {T_TUTTI, 0xd86c48}, {T_FINAL, 0xffc890},
};
/* The top of the sky. */
static const ckey_t sky_keys[] = {
    {0.0f, 0x000000},    {T_CALL2, 0x02020e}, {T_CALL3, 0x080a26},
    {T_BROAD, 0x1c1848}, {T_TUTTI, 0x3a3678}, {T_FINAL, 0x8c88b8},
};

typedef struct {
  float t, v;
} fkey_t;

/* The sun's centre below (+) or above (-) the horizon, in pixels. */
/* The sun's centre below the horizon line, pixels: it creeps up through the
 * dawn and stops at bar 17. From there only the camera's climb shows it:
 * the far edge of the ground sinks as the camera rises, and the whole disc
 * stands clear of it from a height of about 8. */
static const fkey_t sun_keys[] = {
    {0.0f, 60.0f}, {T_CALL2, 40.0f}, {T_CALL3, 26.0f}, {T_BROAD, 12.0f},
};
/* The dawn glow around the sun (sky and ridge tops). */
static const fkey_t glow_keys[] = {
    {0.0f, 0.0f},    {12.0f, 0.0f},     {T_CALL1, 0.15f}, {T_CALL2, 0.3f},
    {T_CALL3, 0.5f}, {T_BROAD, 0.75f},  {T_TUTTI, 1.0f},  {T_LATE(0.64f), 1.3f},
    {T_FINAL, 1.9f}, {T_WHITE1, 3.0f},
};
/* The sun's own brightness in S. */
static const fkey_t sun_bright_keys[] = {
    {0.0f, 0.0f}, {12.0f, 0.0f}, {T_CALL2, 0.5f}, {T_BROAD, 0.9f}, {T_TUTTI, 1.2f},
    {T_FINAL, 1.8f},
};
/* What the land is made of, by the time the camera passes a row: how
 * high the game's terrain stands, and the walls at the sides. */
static const fkey_t land_keys[] = {
    {0.0f, 1.7f}, {T_CALL1, 2.1f}, {T_CALL2, 2.6f}, {T_CALL3, 3.1f}, {T_BROAD, 3.5f},
};
static const fkey_t wall_keys[] = {
    {0.0f, 0.6f}, {T_CALL2, 1.4f}, {T_CALL3, 2.2f}, {T_BROAD, 2.6f},
};

#define KEYS(k) (k), (int)(sizeof(k) / sizeof((k)[0]))

static float fkey(const fkey_t *k, int n, float t) {
  if (t <= k[0].t) return k[0].v;
  for (int i = 1; i < n; i++) {
    if (t < k[i].t) {
      float u = shz_divf(t - k[i - 1].t, k[i].t - k[i - 1].t);
      return shz_lerpf(k[i - 1].v, k[i].v, u);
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
        u = shz_divf(t - k[i - 1].t, k[i].t - k[i - 1].t);
        break;
      }
    }
  }
  rgb_t c;
  const float i255 = 1.0f / 255.0f;
  c.r = shz_lerpf((float)((a >> 16) & 255), (float)((b >> 16) & 255), u) * i255;
  c.g = shz_lerpf((float)((a >> 8) & 255), (float)((b >> 8) & 255), u) * i255;
  c.b = shz_lerpf((float)(a & 255), (float)(b & 255), u) * i255;
  return c;
}

static inline float clamp01(float x) { return shz_saturatef(x); }
static inline float smooth01(float u) { return shz_smoothstepf(u, 0.0f, 1.0f); }

/* The frame's fade: out of black at the start, into white at the end. */
static float fade_dark, fade_white;

static float fade_mul = 1.0f, fade_add; /* from fade_dark and fade_white */

static inline uint32_t chan(float x) { return (uint32_t)(int)shz_fmaf(clamp01(shz_fmaf(x, fade_mul, fade_add)), 255.0f, 0.5f); }

static inline uint32_t argb(float a, rgb_t c) {
  return ((uint32_t)(int)shz_fmaf(clamp01(a), 255.0f, 0.5f) << 24) | (chan(c.r) << 16) | (chan(c.g) << 8) | chan(c.b);
}

/* ---------------------------------------------------------------- music */
/* AFV: 12-byte header, then frames of `bands` bytes at `rate` a second. The
 * per-frame tables below hold AFV_MAX frames: 136 s at 60 a second. */
#define AFV_MAX 8192
static int afv_bands, afv_rate, afv_frames;
static const uint8_t *afv_data;

static void afv_open(void) {
  afv_bands = music_afv[5];
  afv_rate = music_afv[6];
  afv_frames = (int)(music_afv[8] | (music_afv[9] << 8) | (music_afv[10] << 16) |
                     ((uint32_t)music_afv[11] << 24));
  afv_data = music_afv + 12;
}

/* The music's level envelope: each frame's loudest band, held with a decay
 * of half in 3 s forwards and backwards. music_at divides by it, so quiet
 * passages move the land as much as loud ones. */
static float env[AFV_MAX];

static void env_setup(void) {
  int n = afv_frames < AFV_MAX ? afv_frames : AFV_MAX;
  const float decay = 0.99615f; /* 0.5 per 180 frames */
  float run = 0.0f;
  for (int f = 0; f < n; f++) {
    const uint8_t *v = afv_data + f * afv_bands;
    float top = 0.0f;
    for (int b = 0; b < afv_bands; b++)
      if ((float)v[b] > top) top = (float)v[b];
    run = shz_fmaxf(run * decay, top);
    env[f] = run;
  }
  run = 0.0f;
  for (int f = n - 1; f >= 0; f--) {
    run = shz_fmaxf(run * decay, env[f]);
    env[f] = shz_fmaxf(run, 30.0f) * (1.0f / 255.0f);
  }
}

/* The music around time t (the loudest frame of each band over a row's
 * time), smoothed over neighbouring bands, over the envelope, 0..1. */
static void music_at(float t, float dt, float *out) {
  static float raw[256];
  int f0 = (int)((t - dt * 0.5f) * (float)afv_rate), f1 = (int)((t + dt * 0.5f) * (float)afv_rate);
  if (f0 < 0) f0 = 0;
  if (f1 >= afv_frames) f1 = afv_frames - 1;
  for (int b = 0; b < afv_bands; b++) raw[b] = 0.0f;
  for (int f = f0; f <= f1; f++) {
    const uint8_t *v = afv_data + f * afv_bands;
    for (int b = 0; b < afv_bands; b++)
      raw[b] = shz_fmaxf(raw[b], (float)v[b]);
  }
  static const float kernel[5] = {0.11f, 0.24f, 0.30f, 0.24f, 0.11f};
  for (int b = 0; b < afv_bands; b++) {
    float s = 0.0f;
    for (int k = -2; k <= 2; k++) {
      int i = b + k;
      if (i < 0) i = 0;
      if (i >= afv_bands) i = afv_bands - 1;
      s = shz_fmaf(raw[i], kernel[k + 2], s);
    }
    out[b] = s * (1.0f / 255.0f);
  }
  int fc = (int)(t * (float)afv_rate);
  fc = fc < 0 ? 0 : fc >= afv_frames || fc >= AFV_MAX ? (afv_frames < AFV_MAX ? afv_frames : AFV_MAX) - 1 : fc;
  const float inv_env = shz_invf_fsrra(env[fc]);
  for (int b = 0; b < afv_bands; b++) out[b] = clamp01(out[b] * inv_env);
}

/* ---------------------------------------------------------------- climb
 * The camera's height: a lift for each crescendo, as big as the music's
 * rise into it, found in the AFV's loudness (RMS over the bands, smoothed
 * over a second), that swoops down again after it. The first from bar 19
 * on is the sunrise: a long climb to H_TOP, which stays. */
#define H_START 0.6f
#define CLIMB_GAIN 4.0f /* lift per unit of crescendo strength */
#define HOLD 0.6f       /* seconds at the top of a lift */
#define FALL 2.2f       /* seconds back down */
/* The camera's speed follows the music's loudness: SPEED_LO..SPEED_HI times
 * V0 from silence to the loudest, smoothed over SPEED_SMOOTH frames either
 * way, never below V0 from bar 19 on (no slowing at the end). */
#define SPEED_LO 0.7f
#define SPEED_HI 1.7f
#define SPEED_SMOOTH 90
#define H_TOP 11.0f
#define RISE_S 11.0f    /* the sunrise climb's length */
#define RISE_LEAD 5.0f  /* it starts this long before its crescendo's top */
#define MAX_STEPS 24

static struct {
  float t0, t1, h;
} steps[MAX_STEPS];
static int step_count, sunrise = -1;

static void speed_setup(const float *loud, int n, float top);

static void climb_setup(void) {
  static float loud[AFV_MAX];
  int n = afv_frames < AFV_MAX ? afv_frames : AFV_MAX;
  float top = 0.0f;
  for (int f = 0; f < n; f++) {
    const uint8_t *v = afv_data + f * afv_bands;
    float e = 0.0f;
    for (int b = 0; b < afv_bands; b++) e = shz_fmaf((float)v[b], (float)v[b], e);
    loud[f] = shz_sqrtf(shz_divf(e, (float)afv_bands));
  }
  /* Running mean over +-30 frames. */
  static float sm[AFV_MAX];
  float sum = 0.0f;
  int lo = 0, hi = -1;
  for (int f = 0; f < n; f++) {
    while (hi < f + 30 && hi + 1 < n) sum += loud[++hi];
    while (lo < f - 30) sum -= loud[lo++];
    sm[f] = shz_divf(sum, (float)(hi - lo + 1));
    if (sm[f] > top) top = sm[f];
  }
  speed_setup(sm, n, top);
  /* Peaks: the highest point within 2 s either way, above a fifth of the
   * loudest. A lift rises from the quietest point since the last peak. */
  float strength[MAX_STEPS];
  int last = 0;
  step_count = 0;
  sunrise = -1;
  for (int f = 1; f < n - 1 && step_count < MAX_STEPS; f++) {
    if (sm[f] < 0.2f * top) continue;
    bool peak = true;
    for (int g = f - 120; g <= f + 120 && peak; g++)
      if (g >= 0 && g < n && g != f && (sm[g] > sm[f] || (sm[g] == sm[f] && g < f))) peak = false;
    if (!peak) continue;
    int low = last;
    for (int g = last; g < f; g++)
      if (sm[g] < sm[low]) low = g;
    const float inv_rate = shz_invf_fsrra((float)afv_rate);
    steps[step_count].t0 = (float)low * inv_rate;
    steps[step_count].t1 = (float)f * inv_rate;
    strength[step_count] = shz_divf(sm[f] - sm[low], top);
    /* The sunrise: the first peak from bar 19 (C major, full organ) on,
     * before the last chord (which turns the picture white). It is not the
     * loudest: the 1973 balance holds the final tutti under the organ, so
     * the climb into bar 17 peaks higher. */
    const float at = (float)f * inv_rate;
    if (sunrise < 0 && at >= T_TUTTI - 1.0f && at < T_FINAL - 2.0f) sunrise = step_count;
    step_count++;
    last = f;
  }
  for (int i = 0; i < step_count; i++) {
    if (i == sunrise) {
      steps[i].t0 = steps[i].t1 - RISE_LEAD;
      steps[i].t1 = steps[i].t0 + RISE_S;
      steps[i].h = H_TOP;
    } else {
      steps[i].h = i < sunrise ? CLIMB_GAIN * strength[i] : 0.0f;
    }
    printf("intro: crescendo %d %d..%d ms strength %d%% lift %d mm%s\n", i,
           (int)(steps[i].t0 * 1000.0f), (int)(steps[i].t1 * 1000.0f),
           (int)(strength[i] * 100.0f), (int)(steps[i].h * 1000.0f), i == sunrise ? " (sunrise)" : "");
  }
}

static float climb(float t) {
  float h = H_START;
  for (int i = 0; i < step_count; i++) {
    if (i == sunrise || steps[i].h <= 0.0f) continue;
    float up = shz_smoothstepf(t, steps[i].t0, steps[i].t1);
    float down = shz_smoothstepf(t, steps[i].t1 + HOLD, steps[i].t1 + HOLD + FALL);
    h = shz_fmaf(steps[i].h, up * (1.0f - down), h);
  }
  if (sunrise >= 0) {
    float u = shz_smoothstepf(t, steps[sunrise].t0, steps[sunrise].t1);
    h = shz_lerpf(h, H_TOP, u);
  }
  return h;
}

/* ---------------------------------------------------------------- camera
 * Rows are ROW_D apart in z. The camera flies about V0 rows a second, faster
 * as the music swells (speed_setup): z by AFV frame in zt. */
#define V0 6.0f
static float zt[AFV_MAX + 1], zt_v; /* z at each AFV frame; the last speed */
static int zt_n;

static void speed_setup(const float *loud, int n, float top) {
  static float v[AFV_MAX];
  const float inv_top = top > 0.0f ? 1.0f / top : 0.0f;
  for (int f = 0; f < n; f++)
    v[f] = V0 * shz_lerpf(SPEED_LO, SPEED_HI, clamp01(loud[f] * inv_top));
  /* Smoothed by a running mean, so the speed never jolts. */
  static float sv[AFV_MAX];
  float sum = 0.0f;
  int lo = 0, hi = -1;
  for (int f = 0; f < n; f++) {
    while (hi < f + SPEED_SMOOTH && hi + 1 < n) sum += v[++hi];
    while (lo < f - SPEED_SMOOTH) sum -= v[lo++];
    sv[f] = shz_divf(sum, (float)(hi - lo + 1));
  }
  const float inv_rate = 1.0f / (float)afv_rate;
  zt[0] = 0.0f;
  zt_v = V0;
  for (int f = 0; f < n; f++) {
    zt_v = (float)f * inv_rate >= T_TUTTI ? shz_fmaxf(sv[f], V0) : sv[f];
    zt[f + 1] = shz_fmaf(zt_v, inv_rate, zt[f]);
  }
  zt_n = n;
}

static float cam_z(float t) {
  if (t <= 0.0f || !zt_n) return V0 * t;
  const float x = t * (float)afv_rate;
  if (x >= (float)zt_n) return shz_fmaf(zt_v, t - (float)zt_n / (float)afv_rate, zt[zt_n]);
  const int i = (int)x;
  return shz_lerpf(zt[i], zt[i + 1], x - (float)i);
}

/* The time the camera is at z (cam_z rises). */
static float cam_time(float z) {
  float lo = 0.0f, hi = 200.0f;
  if (z <= 0.0f) return z * (1.0f / V0);
  for (int i = 0; i < 30; i++) {
    float mid = (lo + hi) * 0.5f;
    if (cam_z(mid) < z) lo = mid;
    else hi = mid;
  }
  return (lo + hi) * 0.5f;
}

/* ---------------------------------------------------------------- land */
#define FOCAL 320.0f      /* pixels per unit at depth 1 */
#define HORIZON_Y 200.0f  /* the horizon's screen row */
#define H_MAX 5.0f        /* the highest peak */
#define ROW_D 1.0f
#define ROWS 48           /* rows alive at once */
#define Z_DROP 0.35f      /* a row this close is dropped */
/* New rows come in at the far end lying flat, inside the haze, and rise
 * over RISE_ROWS as they come out of it: from RISE_FAR to RISE_FAR - RISE_ROWS. */
#define RISE_ROWS 7.0f
/* The planet's radius in rows: the land at distance z lies z^2 / (2 R)
 * below the camera's level plane, so far ridges come up over the horizon
 * as the camera nears them; with 150 the sun rises behind the land as it
 * did over flat land (with the SUN_RIDGE_D shift). 0: flat. */
#ifndef CURVE_R
#define CURVE_R 150.0f
#endif
#ifndef SUN_RIDGE_D
#define SUN_RIDGE_D 35.0f
#endif
static inline float curve_drop(float z) { return CURVE_R > 0.0f ? z * z * (0.5f / CURVE_R) : 0.0f; }
#define RISE_FAR (Z_DROP + (float)ROWS - 1.5f)
#define Z_NOW 2.0f        /* the row this far ahead sounds now */
#define ROLL_K 0.11f     /* roll in radians per unit a second sideways */
#define ROLL_MAX 0.40f   /* about 23 degrees */
#define CLEARANCE 0.35f   /* the camera's least height over the land ahead */
#define LOOK_Z 5.0f       /* rows this far ahead count for the clearance, */
#define LOOK_T 1.0f       /* or as far as the camera flies in this long */
/* The height follows its target as a critically damped spring (angular
 * frequency, per second): quicker up than down, never a kink. It lags a
 * ramp by 2 / w, so it aims at the climb that far ahead. */
#define H_W_UP 2.4f
#define H_W_DOWN 1.9f
#define H_LEAD (2.0f / H_W_UP)
#define H_W_LAND 4.0f
/* Sideways the camera aims at the path Z_AIM rows ahead, read between the
 * rows so it moves on as the camera does, and follows it as a critically
 * damped spring too (X_W per second): no kinks as rows come and go. */
#define Z_AIM 3.0f
#define X_W 6.0f
/* Below FLOOR over the land right under it, the camera is pushed up by a
 * stiff spring; NEAR_MIN under that it is set on it (should not happen). */
#define FLOOR 0.25f
#define NEAR_MIN 0.1f
#define FLOOR_W 10.0f
/* Pitch: the nose follows the climb, a fraction of the flight path's angle
 * (vertical speed over V0), at most PITCH_MAX radians. */
#define PITCH_K 0.9f
#define PITCH_MAX 0.16f
#define LINE_RGB ((rgb_t){0.06f, 0.82f, 0.25f})
/* Depths (1/w): the PVR clears to 0.0001 (KOS's zclip); the sky lies just
 * in front of that, the sun (Z_SUN) between the sky and the farthest land. */
#define Z_SKY 0.0002f
/* The most a row's samples lie apart near the camera, pixels: their count
 * is most of the rows' CPU time. */
#define GAP_PX 12.5f

/* A row's height profile over x in [-XMAX, XMAX], DX apart. */
#define NP 2049
#define DX 0.05f
#define XMAX (DX * (float)(NP / 2))
#define XM_DATA 10.0f   /* the music spans |x| <= XM_DATA */
#define A_MUSIC 2.4f
#define FLIGHT_X_MAX 14.0f  /* the camera's path keeps |x| below this */

typedef struct {
  int index;    /* row number: world z = index * ROW_D */
  float path_x; /* where the camera passes this row */
  float h[NP];
} row_t;

static row_t rows[ROWS];
static int next_row;      /* the next row number to make */
static float last_path_x; /* path_x of the newest row */

/* The land is made of the game's own terrain (terrain_generate, as a scene
 * gets it): SETS cross sections, each TILES terrains side by side, chained
 * by their end heights like the game's scenes, SLICE_W units each. Rows run
 * from one set to the next over SET_ROWS rows. 0..1 over the game's
 * min_y..max_y. */
#define SETS 16
#define TILES 6
#define SLICE_W 20.0f
#define SET_ROWS 5
static float sets[SETS][NP];

static void sets_make(void) {
  for (int k = 0; k < SETS; k++) {
    float prev_y = 0.0f;
    for (int tile = 0; tile < TILES; tile++) {
      /* The game's roughness: 5 * (0.3 .. 1.3). */
      terrain_t *tr = terrain_generate(8, 5.0f * ((float)(rand() % 1000) * (1.0f / 1000.0f) + 0.3f), prev_y);
      if (!tr) continue;
      const float x0 = -0.5f * SLICE_W * (float)TILES + SLICE_W * (float)tile;
      const float w = (float)vid_mode->width, inv_range = shz_invf_fsrra(tr->max_y - tr->min_y);
      const size_t nv = tr->num_verts;
      for (int i = 0; i < NP; i++) {
        float x = -XMAX + DX * (float)i;
        if (x < x0 || x >= x0 + SLICE_W) continue;
        float sx = (x - x0) * (w / SLICE_W);
        size_t j = 0;
        while (j + 2 < nv && tr->verts[j + 1].x <= sx) j++;
        float xa = tr->verts[j].x, xb = tr->verts[j + 1].x;
        float u = xb > xa ? shz_divf(sx - xa, xb - xa) : 0.0f;
        float y = shz_lerpf(tr->verts[j].y, tr->verts[j + 1].y, clamp01(u));
        sets[k][i] = clamp01((y - tr->min_y) * inv_range);
      }
      prev_y = tr->verts[nv - 1].y;
      free(tr);
    }
  }
}

/* Which set the rows from block n on start from. */
static int set_of(int n) { return (int)(((uint32_t)n * 2654435761u) >> 20) % SETS; }
/* And how high that block stands: 0.5 .. 1.6. */
static float set_scale(int n) {
  return shz_fmaf(1.1f / 1023.0f, (float)((((uint32_t)n * 2246822519u + 374761393u) >> 12) & 1023u), 0.5f);
}

/* A row is made in stages into a spare, one stage a frame (row_step), so
 * no frame pays for a whole row: the camera passes a row every 6 frames or
 * more. Stage 0 reads the music, 1-2 lay the terrain, 3-4 put the music on
 * it, 5 finds the path. */
#define MAKE_STAGES 6
static struct {
  row_t row;
  int stage; /* the next stage; MAKE_STAGES: ready */
  bool sound;
  float scale, wall, bands[256];
} mk;

static void row_stage(int stage) {
  row_t *row = &mk.row;
  const int index = row->index;
  if (stage == 0) {
    const float t = cam_time((float)index * ROW_D - Z_NOW);
    const float tc = t < 0.0f ? 0.0f : t;
    mk.scale = fkey(KEYS(land_keys), tc);
    mk.wall = fkey(KEYS(wall_keys), tc);
    float dt = cam_time((float)index * ROW_D - Z_NOW + ROW_D * 0.5f) -
               cam_time((float)index * ROW_D - Z_NOW - ROW_D * 0.5f);
    mk.sound = t >= 0.0f && afv_bands > 1;
    if (mk.sound) music_at(t, dt, mk.bands);
  } else if (stage <= 2) {
    /* The game's terrain, from one set to the next. */
    const int i0 = stage == 1 ? 0 : NP / 2, i1 = stage == 1 ? NP / 2 : NP;
    const int block = index / SET_ROWS;
    const float *a = sets[set_of(block)], *b = sets[set_of(block + 1)];
    const float u = smooth01((float)(index - block * SET_ROWS) * (1.0f / (float)SET_ROWS));
    const float bs = mk.scale * shz_lerpf(set_scale(block), set_scale(block + 1), u);
    for (int i = i0; i < i1; i++) {
      float x = -XMAX + DX * (float)i, ax = shz_fabsf(x);
      float v = shz_lerpf(a[i], b[i], u);
      float h = shz_fmaf(bs * 1.3f, v * shz_sqrtf(v), 0.12f);
      /* Walls far out at the sides. */
      if (ax > 16.0f) {
        float w = (ax - 16.0f) * (1.0f / 26.0f);
        h = shz_fmaf(mk.wall, w > 1.0f ? 1.0f : w * w, h);
      }
      row->h[i] = h;
    }
  } else if (stage <= 4) {
    const int i0 = stage == 3 ? 0 : NP / 2, i1 = stage == 3 ? NP / 2 : NP;
    const float *bands = mk.bands;
    for (int i = i0; i < i1; i++) {
      float ax = shz_fabsf(-XMAX + DX * (float)i), h = row->h[i];
      if (mk.sound) {
        /* Low bands at |x| = 0.85 XM_DATA, high in the middle; past the low
         * end the lowest band tapers out. */
        float u = ax * (1.0f / (0.85f * XM_DATA)), m;
        if (u <= 1.0f) {
          float pos = (1.0f - u) * (float)(afv_bands - 1);
          int b = (int)pos;
          float fr = pos - (float)b;
          m = b + 1 < afv_bands ? shz_lerpf(bands[b], bands[b + 1], fr) : bands[b];
        } else {
          float taper = 1.0f - (u - 1.0f) * (1.0f / 0.47f);
          m = taper > 0.0f ? bands[0] * taper * taper : 0.0f;
        }
        const float r = shz_sqrtf(m); /* m^0.75 */
        h = shz_fmaf(A_MUSIC, r * shz_sqrtf(r), h);
      }
      row->h[i] = shz_fminf(h, H_MAX);
    }
  } else {
    /* The path: the lowest ground within reach of the last row's path. */
    const int reach = (int)(0.5f / DX), half = (int)(0.4f / DX);
    int c = (int)shz_fmaf(last_path_x + XMAX, 1.0f / DX, 0.5f), best = c;
    float best_cost = 1e9f;
    for (int i = c - reach; i <= c + reach; i += 2) {
      if (i - half < 0 || i + half >= NP) continue;
      float x = -XMAX + DX * (float)i;
      if (shz_fabsf(x) > FLIGHT_X_MAX) continue;
      float hi = 0.0f;
      for (int j = i - half; j <= i + half; j += 2)
        if (row->h[j] > hi) hi = row->h[j];
      float cost = shz_fmaf(0.03f, shz_fabsf(x - last_path_x), shz_fmaf(0.01f, shz_fabsf(x), hi));
      if (cost < best_cost) {
        best_cost = cost;
        best = i;
      }
    }
    row->path_x = last_path_x = -XMAX + DX * (float)best;
  }
}

/* Start the spare on row number index. */
static void row_begin(int index) {
  mk.row.index = index;
  mk.stage = 0;
}

/* One stage of the spare, if it is not ready. */
static void row_step(void) {
  if (mk.stage < MAKE_STAGES) row_stage(mk.stage++);
}

/* The spare, finished now, into *row; the next row number starts. */
static void row_take(row_t *row) {
  while (mk.stage < MAKE_STAGES) row_step();
  *row = mk.row;
  row_begin(next_row++);
}

static float row_height_at(const row_t *row, float x) {
  float f = (x + XMAX) * (1.0f / DX);
  int i = (int)f;
  if (i < 0) return row->h[0];
  if (i >= NP - 1) return row->h[NP - 1];
  float u = f - (float)i;
  return shz_lerpf(row->h[i], row->h[i + 1], u);
}

/* ---------------------------------------------------------------- PVR */
static float xs; /* ENJ_XSCALE as a float */

static void hdr_ctx(pvr_poly_cxt_t *cxt, pvr_list_t list, bool fog, int src, int dst, bool ssel, bool dsel,
                    int depthcmp, bool zwrite) {
  cxt->gen.culling = PVR_CULLING_NONE;
  cxt->gen.shading = PVR_SHADE_GOURAUD;
  cxt->gen.fog_type = fog ? PVR_FOG_TABLE : PVR_FOG_DISABLE;
  if (list != PVR_LIST_OP_POLY) {
    cxt->gen.alpha = PVR_ALPHA_ENABLE;
    cxt->blend.src = src;
    cxt->blend.dst = dst;
    cxt->blend.src_enable = ssel ? PVR_BLEND_ENABLE : PVR_BLEND_DISABLE;
    cxt->blend.dst_enable = dsel ? PVR_BLEND_ENABLE : PVR_BLEND_DISABLE;
  }
  cxt->depth.comparison = depthcmp;
  cxt->depth.write = zwrite ? PVR_DEPTHWRITE_ENABLE : PVR_DEPTHWRITE_DISABLE;
  pvr_poly_hdr_t *hdr = (pvr_poly_hdr_t *)pvr_dr_target();
  pvr_poly_compile(hdr, cxt);
  pvr_dr_commit(hdr);
}

static void hdr_col(pvr_list_t list, bool fog, int src, int dst, bool ssel, bool dsel, int depthcmp,
                    bool zwrite) {
  pvr_poly_cxt_t cxt;
  pvr_poly_cxt_col(&cxt, list);
  hdr_ctx(&cxt, list, fog, src, dst, ssel, dsel, depthcmp, zwrite);
}

static void hdr_txr(pvr_ptr_t tex, int src, int dst, bool ssel, bool dsel, int depthcmp) {
  pvr_poly_cxt_t cxt;
  pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED, 64, 64, tex,
                   PVR_FILTER_BILINEAR);
  /* The texture has no alpha: the vertex alpha goes through, into S. */
  cxt.txr.env = PVR_TXRENV_MODULATEALPHA;
  cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
  hdr_ctx(&cxt, PVR_LIST_TR_POLY, false, src, dst, ssel, dsel, depthcmp, false);
}

/* The camera's roll as a turn of the picture about (roll_cx, HORIZON_Y),
 * then FSAA's x scale: one XMTRX for every vertex of a list, loaded by
 * xmtrx_screen() before that list's vertices. */
static float roll_c = 1.0f, roll_s, roll_cx;
/* The pitch as the picture's shift down, pixels (FOCAL * tan, small). */
static float pitch_dy;

static void xmtrx_turn(float c, float sn, float dy) {
  const float cx = roll_cx, hy = HORIZON_Y;
  static shz_mat4x4_t m;
  m.col[0] = (shz_vec4_t){.x = xs * c, .y = sn, .z = 0.0f, .w = 0.0f};
  m.col[1] = (shz_vec4_t){.x = -xs * sn, .y = c, .z = 0.0f, .w = 0.0f};
  m.col[2] = (shz_vec4_t){.x = 0.0f, .y = 0.0f, .z = 1.0f, .w = 0.0f};
  m.col[3] = (shz_vec4_t){.x = xs * (cx - cx * c + hy * sn), .y = hy - cx * sn - hy * c + dy, .z = 0.0f, .w = 1.0f};
  shz_xmtrx_load_4x4(&m);
}

static void xmtrx_screen(void) { xmtrx_turn(roll_c, roll_s, pitch_dy); }

static inline void vtx_uv(float x, float y, float z, float u, float v, uint32_t c, bool eol) {
  pvr_vertex_t *p = (pvr_vertex_t *)pvr_dr_target();
  const shz_vec4_t o = shz_xmtrx_transform_vec4((shz_vec4_t){.x = x, .y = y, .z = z, .w = 1.0f});
  p->flags = eol ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
  p->x = o.x;
  p->y = o.y;
  p->z = z;
  p->u = u;
  p->v = v;
  p->argb = c;
  p->oargb = 0;
  pvr_dr_commit(p);
}

static inline void vtx(float x, float y, float z, uint32_t c, bool eol) { vtx_uv(x, y, z, 0.0f, 0.0f, c, eol); }

static void quad(float x0, float y0, float x1, float y1, float z, uint32_t c) {
  vtx_uv(x0, y0, z, 0.0f, 0.0f, c, false);
  vtx_uv(x1, y0, z, 1.0f, 0.0f, c, false);
  vtx_uv(x0, y1, z, 0.0f, 1.0f, c, false);
  vtx_uv(x1, y1, z, 1.0f, 1.0f, c, true);
}

/* An octagon around (cx, cy) with inradius r, as one strip, its texture
 * the square of side 2r: the corona's dark corners cost no fill. */
static void octagon(float cx, float cy, float r, float z, uint32_t c) {
  static const int8_t order[8] = {0, 1, 7, 2, 6, 3, 5, 4};
  const float a = r * 0.41421356f; /* r tan(22.5) */
  const float px[8] = {-a, a, r, r, a, -a, -r, -r};
  const float py[8] = {-r, -r, -a, a, r, r, a, -a};
  const float half = shz_divf(0.5f, r);
  for (int i = 0; i < 8; i++) {
    const int k = order[i];
    vtx_uv(cx + px[k], cy + py[k], z, shz_fmaf(px[k], half, 0.5f), shz_fmaf(py[k], half, 0.5f), c, i == 7);
  }
}

/* The octagon as a fan: its centre at depth zc, its rim at zr (1/w is
 * linear on the screen in between). */
static void octagon_fan(float cx, float cy, float r, float zc, float zr, uint32_t c) {
  const float a = r * 0.41421356f; /* r tan(22.5) */
  const float px[9] = {-a, a, r, r, a, -a, -r, -r, -a};
  const float py[9] = {-r, -r, -a, a, r, r, a, -a, -r};
  const float half = shz_divf(0.5f, r);
  for (int k = 0; k < 8; k++) {
    vtx_uv(cx, cy, zc, 0.5f, 0.5f, c, false);
    vtx_uv(cx + px[k], cy + py[k], zr, shz_fmaf(px[k], half, 0.5f), shz_fmaf(py[k], half, 0.5f), c, false);
    vtx_uv(cx + px[k + 1], cy + py[k + 1], zr, shz_fmaf(px[k + 1], half, 0.5f), shz_fmaf(py[k + 1], half, 0.5f), c, true);
  }
}

/* The part of octagon_fan above (lower false) or below y = ys. */
static void octagon_fan_part(float cx, float cy, float r, float zc, float zr, float ys, bool lower, uint32_t c) {
  const float a = r * 0.41421356f;
  const float px[9] = {-a, a, r, r, a, -a, -r, -r, -a};
  const float py[9] = {-r, -r, -a, a, r, r, a, -a, -r};
  const float half = shz_divf(0.5f, r);
  for (int k = 0; k < 8; k++) {
    /* x, y, z per corner; u, v follow from x, y. */
    float tx[3] = {cx, cx + px[k], cx + px[k + 1]}, ty[3] = {cy, cy + py[k], cy + py[k + 1]}, tz[3] = {zc, zr, zr};
    float ox[4], oy[4], oz[4];
    int n = 0;
    for (int i = 0; i < 3; i++) {
      const int j = i == 2 ? 0 : i + 1;
      const bool in_i = lower ? ty[i] >= ys : ty[i] < ys, in_j = lower ? ty[j] >= ys : ty[j] < ys;
      if (in_i) {
        ox[n] = tx[i]; oy[n] = ty[i]; oz[n] = tz[i]; n++;
      }
      if (in_i != in_j) {
        const float u = shz_divf(ys - ty[i], ty[j] - ty[i]);
        ox[n] = shz_lerpf(tx[i], tx[j], u); oy[n] = ys; oz[n] = shz_lerpf(tz[i], tz[j], u); n++;
      }
    }
    if (n < 3) continue;
    /* A convex 3- or 4-gon as a strip: 0 1 2, or 0 1 3 2. */
    static const int8_t s3[3] = {0, 1, 2}, s4[4] = {0, 1, 3, 2};
    const int8_t *ord = n == 3 ? s3 : s4;
    for (int i = 0; i < n; i++) {
      const int q = ord[i];
      vtx_uv(ox[q], oy[q], oz[q], shz_fmaf(ox[q] - cx, half, 0.5f), shz_fmaf(oy[q] - cy, half, 0.5f), c, i == n - 1);
    }
  }
}

/* The haze: linear in distance, from FOG_NEAR rows ahead (none) to
 * FOG_FAR (all), just short of the horizon. The rows take it per vertex
 * (each row lies at one depth), into a haze lit by the sun's glow, so the
 * sun shines through it, and so does the ground (a grid). The PVR's fog
 * table cannot do this: it fades to one colour. */
#define FOG_NEAR 1.0f
#define FOG_FAR 44.0f
#define FOG_GLOW 1.0f /* the glow in the haze, as in the sky at the horizon */
static inline float haze_at(float zc) { return clamp01((zc - FOG_NEAR) * (1.0f / (FOG_FAR - FOG_NEAR))); }

/* Radial 64x64 RGB565 greys, dithered: a soft-edged disc and a corona. */
static pvr_ptr_t tex_disc, tex_corona;

static pvr_ptr_t make_tex(bool disc) {
  static uint16_t px[64 * 64];
  static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
  for (int y = 0; y < 64; y++) {
    for (int x = 0; x < 64; x++) {
      float dx = ((float)x + 0.5f) * (1.0f / 32.0f) - 1.0f, dy = ((float)y + 0.5f) * (1.0f / 32.0f) - 1.0f;
      float r = shz_sqrtf(shz_fmaf(dx, dx, dy * dy)), v;
      if (disc) {
        v = 1.0f - shz_smoothstepf(r, 0.7f, 0.97f);
      } else {
        float u = clamp01(1.0f - r);
        v = u * u * u * 0.85f + u * 0.15f;
      }
      float d = ((float)bayer[y & 3][x & 3] + 0.5f) * (1.0f / 16.0f);
      int r5 = (int)shz_fmaf(v, 31.0f, d), g6 = (int)shz_fmaf(v, 63.0f, d);
      r5 = r5 > 31 ? 31 : r5;
      g6 = g6 > 63 ? 63 : g6;
      px[y * 64 + x] = (uint16_t)((r5 << 11) | (g6 << 5) | r5);
    }
  }
  pvr_ptr_t p = pvr_mem_malloc(sizeof(px));
  if (p) pvr_txr_load(px, p, sizeof(px));
  return p;
}

/* ---------------------------------------------------------------- state */
static struct {
  bool started, done;
  enj_mode_t *after;
  afx_bank_t bank;
#ifdef INTRO_SWAP_MS
  afx_bank_t bank_a, bank_b;
  afx_asset_t b_stream;      /* bank B while it streams in */
  uint32_t b_done, b_queued; /* bytes of B in AICA RAM, and in the DMA */
  int swap;                  /* 0 before, 1 streaming, 2 bound, -1 failed */
  float swap_t0, swap_t1;    /* song seconds the swap began and ended */
  uint32_t a_addr, b_addr;   /* where A and B sat in AICA RAM */
#endif
  afx_asset_t flow;
  afx_instance_t instance;
  uint32_t start_tick;
  bool music_ok;
  uint64_t clock0_ms;
  float t;              /* music time, seconds */
  float cam_x, cam_h;   /* camera: sideways and height */
  float cam_vh;         /* its height's speed, units a second */
  float cam_vx;         /* its sideways speed */
  float near;           /* the land right below, smoothed over a few frames */
  float roll;           /* the picture's turn, radians */
  float glare;          /* how much of the sun's disc stands clear, smoothed */
  float pitch;          /* the nose up (+), radians */
  int frames, late_frames;
  float worst_build_ms, worst_render_ms, worst_draw_ms, draw_ms;
  int print_second;
} s;

static int music_start(void) {
  afx_dsp_program_t program;
  afx_mem_stats_t ms;
  if (!afx_mem_stats(&ms))
    printf("intro: sound RAM base %u limit %u free %u largest %u, bank file %u\n", (unsigned)ms.dynamic_base,
           (unsigned)ms.asset_limit, (unsigned)ms.free_bytes, (unsigned)ms.largest_free_block,
           (unsigned)sizeof(music_afb));
  int r = 0;
  /* The reverb's ring first: allocated after the banks it would sit right
   * after A and leave B (bigger than A) no room at the swap. */
#ifdef INTRO_DSP_HALL
  if (!r) r = sunrise_hall_program(&program);
  if (!r) r = afx_dsp_scene_program_ring(&program, sizeof(program), INTRO_DSP_RBL);
#else
  if (!r) r = afx_dsp_program_preset(&program, INTRO_DSP);
  if (!r) r = afx_dsp_scene_program(&program, sizeof(program));
#endif
  if (!r) r = afx_bank_load_memory(&s.bank, music_afb, sizeof(music_afb));
#ifdef INTRO_SWAP_MS
  /* A loads and binds after the flow, so it is last in AICA RAM: its room
   * and the free space after it take the bigger B. */
  const afx_bank_t *banks[3] = {&s.bank, NULL, NULL};
  if (!r) r = afx_flow_upload(banks, 3, music_afx, sizeof(music_afx), &s.flow);
  if (!r) r = afx_bank_load_memory(&s.bank_a, music_a_afb, sizeof(music_a_afb));
  if (!r) r = afx_flow_bank_bind(s.flow, 1, &s.bank_a);
  if (!r) s.a_addr = afx_asset_addr(s.bank_a.asset);
#else
  if (!r) r = afx_bank_flow_upload(&s.bank, music_afx, sizeof(music_afx), &s.flow);
#endif
  if (!r) r = afx_instance_activate(s.flow, &s.instance);
  if (!r) r = afx_instance_gain(s.instance, 255);
  if (!r) r = afx_instance_tempo(s.instance, INTRO_TEMPO_Q8);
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

#ifdef INTRO_SWAP_MS
static uint32_t rd32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
#define SWAP_CHUNK (128u * 1024u)
/* sunrise.swp is right at tempo 1.0: A's last release is over by then, and
 * B's first note comes 0.4 s later (the sunrise player's SWAP_GAP), which
 * covers streaming B in. A faster tempo stretches A's releases (they run in
 * wall time) past the mark: swap a little later. */
#if INTRO_TEMPO_Q8 > 256
#define SWAP_AT_MS (INTRO_SWAP_MS + 100)
#else
#define SWAP_AT_MS INTRO_SWAP_MS
#endif
/* Once a frame: at INTRO_SWAP_MS empty slot 1 and free A, then stream B into
 * its room a DMA chunk a frame (afx_bank_load_memory would hold the CPU
 * ~134 ms), and fill slot 2 with it. */
static void music_swap_step(void) {
  if (!s.music_ok || s.swap < 0 || s.swap == 2) return;
  const uint8_t *b = music_b_afb;
  const uint32_t data_at = rd32(b + 16), bytes = rd32(b + 20);
  int r = 0;
  if (s.swap == 0) {
    if (s.t * 1000.0f < (float)SWAP_AT_MS) return;
    s.swap_t0 = s.t;
    r = afx_flow_bank_unbind(s.flow, 1);
    if (!r) r = afx_bank_release(&s.bank_a);
    if (!r) r = afx_sample_bank_stream_begin(bytes, &s.b_stream);
    s.b_done = s.b_queued = 0;
    s.swap = 1;
  }
  if (!r && s.b_queued) {
    bool complete = false;
    r = afx_sample_bank_stream_dma_poll(s.b_stream, &complete);
    if (!r && !complete) return;
    s.b_done += s.b_queued;
    s.b_queued = 0;
  }
  if (!r && s.b_done < bytes) {
    const uint32_t n = bytes - s.b_done < SWAP_CHUNK ? bytes - s.b_done : SWAP_CHUNK;
    r = afx_sample_bank_stream_dma_begin(s.b_stream, s.b_done, b + data_at + s.b_done, n);
    if (!r) s.b_queued = n;
  } else if (!r) {
    r = afx_sample_bank_stream_finish(s.b_stream);
    if (!r) {
      s.bank_b = (afx_bank_t){.asset = s.b_stream, .id = {rd32(b + 8), rd32(b + 12)}, .bytes = bytes};
      s.b_stream = 0;
      s.b_addr = afx_asset_addr(s.bank_b.asset);
      r = afx_flow_bank_bind(s.flow, 2, &s.bank_b);
    }
    if (!r) {
      s.swap = 2;
      s.swap_t1 = s.t;
    }
  }
  if (r) {
    s.swap = -1;
    s.swap_t1 = s.t;
    printf("intro: bank swap failed (%d)\n", r);
  }
}
#endif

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
#ifdef INTRO_SWAP_MS
  if (s.b_stream) afx_asset_free(s.b_stream); /* cancels an unfinished stream */
  s.b_stream = 0;
  afx_bank_release(&s.bank_a);
  afx_bank_release(&s.bank_b);
#endif
  s.flow = 0;
  s.instance = 0;
}

static void intro_start(void) {
  xs = (float)ENJ_XSCALE;
  afv_open();
  env_setup();
  climb_setup();
  srand(1896);
  next_row = 0;
  last_path_x = 0.0f;
  sets_make();
  row_begin(next_row++);
  for (int i = 0; i < ROWS; i++) row_take(&rows[i]);
  s.cam_x = rows[0].path_x;
  s.cam_h = H_START;
  tex_disc = make_tex(true);
  tex_corona = make_tex(false);
  int r = music_start();
  s.music_ok = r == 0;
  s.clock0_ms = timer_ms_gettime64();
  printf("intro: music %s (%d), AFV %d bands x %d frames\n", r ? "FAILED" : "started", r,
         afv_bands, afv_frames);
  s.started = true;
}

/* The camera follows the path a little ahead, and keeps above the land in
 * front of it. */
static void camera_update(void) {
  const float camz = cam_z(s.t);
  float ground = 0.0f, near = 0.0f, aim_a = s.cam_x, aim_b = s.cam_x, aim_u = 0.0f;
  int aim_index = -1;
  for (int r = 0; r < ROWS; r++) {
    float zc = (float)rows[r].index * ROW_D - camz;
    if (zc >= Z_AIM - ROW_D && zc < Z_AIM) {
      aim_index = rows[r].index;
      aim_a = rows[r].path_x;
      aim_u = (Z_AIM - zc) * (1.0f / ROW_D);
    }
  }
  const float look = shz_fmaxf(LOOK_Z, cam_z(s.t + LOOK_T) - camz);
  for (int r = 0; r < ROWS; r++) {
    float zc = (float)rows[r].index * ROW_D - camz;
    if (rows[r].index == aim_index + 1) aim_b = rows[r].path_x;
    if (zc >= Z_DROP && zc < look) {
      /* Rows come into the look ahead and leave it gradually. */
      const float wgt = clamp01(shz_fminf((look - zc) * (1.0f / ROW_D), (zc - Z_DROP) * (1.0f / 0.5f)));
      const float wnear = clamp01((2.5f - zc) * (1.0f / ROW_D)); /* from 2.5 to 1.5 rows */
      /* Where the camera will be over that row: on its way to the path. */
      const float xr = shz_lerpf(s.cam_x, rows[r].path_x, clamp01(zc * (1.0f / (2.0f * Z_AIM))));
      for (float dx = -0.3f; dx <= 0.31f; dx += 0.15f) {
        float h = row_height_at(&rows[r], (zc < 2.5f ? s.cam_x : xr) + dx);
        ground = shz_fmaxf(ground, h * wgt);
        near = shz_fmaxf(near, h * wnear);
      }
    }
  }
  const float dt = 1.0f / 60.0f;
  const float target_x = shz_lerpf(aim_a, aim_b, aim_u);
  s.cam_vx += dt * shz_fmaf(X_W * X_W, target_x - s.cam_x, -2.0f * X_W * s.cam_vx);
  s.cam_x = shz_fmaf(dt, s.cam_vx, s.cam_x);
  /* Bank into the sideways moves, like a plane in a turn. */
  float want_roll = -ROLL_K * s.cam_vx;
  want_roll = shz_clampf(want_roll, -ROLL_MAX, ROLL_MAX);
  s.roll = shz_lerpf(s.roll, want_roll, 0.07f);
  const float music = climb(s.t + H_LEAD), land = ground + CLEARANCE;
  const float want = shz_fmaxf(music, land);
  /* Up quicker as the land ahead comes above the camera's clearance:
   * it is near (gradually, so the push has no kink). */
  const float w = want > s.cam_h ? shz_lerpf(H_W_UP, H_W_LAND, clamp01((land - s.cam_h) * 2.0f)) : H_W_DOWN;
  float acc = shz_fmaf(w * w, want - s.cam_h, -2.0f * w * s.cam_vh);
  s.near = shz_lerpf(s.near, near, 0.25f);
  if (s.cam_h < s.near + FLOOR) { /* the land right below: push up */
    const float a_floor = shz_fmaf(FLOOR_W * FLOOR_W, s.near + FLOOR - s.cam_h, -2.0f * FLOOR_W * shz_fminf(s.cam_vh, 0.0f));
    acc = shz_fmaxf(acc, a_floor);
  }
  s.cam_vh += dt * acc;
  s.cam_h = shz_fmaf(dt, s.cam_vh, s.cam_h);
  if (s.cam_h < near + NEAR_MIN) { /* never into it */
    s.cam_h = near + NEAR_MIN;
    s.cam_vh = shz_fmaxf(s.cam_vh, 0.0f);
  }
  /* Soft limit: PITCH_MAX * u / sqrt(1 + u^2). */
  const float u = PITCH_K * s.cam_vh * (1.0f / (V0 * PITCH_MAX));
  const float want_pitch = PITCH_MAX * u * shz_inv_sqrtf(shz_fmaf(u, u, 1.0f));
  s.pitch = shz_lerpf(s.pitch, want_pitch, 0.08f);
}

/* ---------------------------------------------------------------- drawing */
#define Z_SUN 0.001f
#define SUN_R 30.0f
/* The burn: S reaches into the land from BURN_FAR (behind it all: the sky
 * only) to BURN_NEAR units, from bar 17 to the white, and is added twice
 * as it grows. */
#define BURN_FAR 1000.0f /* = 1 / Z_SUN */
#define BURN_NEAR 4.0f
/* The burn reaches nearer at the corona's centre than at its rim (by these
 * factors on the distance): a ridge coming nearer leaves the glare from
 * the rim in, not all at once. */
#define BURN_IN 1.6f
#define BURN_OUT 2.5f

static float sun_x, sun_y, glow;
/* The disc is laid on the picture in SUN_SLICES equal parts at depths over
 * the far band where new rows rise out of the haze: a row hides the parts
 * behind it, so a ridge hides the disc bit by bit as it rises, not all at
 * once as it comes in; a row that has risen hides it all. */
#define SUN_SLICES 8
#define SLICE_FAR RISE_FAR
#define SLICE_NEAR (RISE_FAR - RISE_ROWS)
static inline float slice_d(int k) {
  return SLICE_FAR - ((float)k + 0.5f) * ((SLICE_FAR - SLICE_NEAR) / (float)SUN_SLICES);
}
/* The land's top (least screen y) in SUN_BINS columns across the sun's
 * disc, per slice (the rows in front of it), as the last frame drew it:
 * what hides the disc. */
#define SUN_BINS 8
static float sun_land[SUN_SLICES][SUN_BINS];
/* The glare: while the disc stands clear of the land (the camera lifts it
 * out), the glow swells, the corona grows and burns, and its pane reaches
 * into the far ridges, before the timed burn of bar 17 takes over. */
#define GLARE_GAIN 2.5f   /* glare = visible share of the disc * this */
#define GLARE_GLOW 0.7f   /* glow * (1 + this) with the disc all clear */
#define GLARE_CORONA 0.3f /* the corona's radius * (1 + this) */
#define GLARE_ALPHA 0.6f  /* the second corona pass (burn's alpha) */
#define GLARE_DEPTH 0.62f /* the pane's reach (as burn): about 30 rows */

/* The corona's size and how deep it burns, this frame. */
static float corona_r(void) {
  const float grow = shz_smoothstepf(s.t, T_TUTTI, T_FINAL);
  return SUN_R * shz_lerpf(3.4f, 5.0f, grow) * shz_fmaf(GLARE_CORONA, s.glare * (1.0f - grow), 1.0f);
}
/* Where the burn reaches into the land it is laid on in three layers, each
 * a third of it, at distances spread BURN_SPREAD either way: a ridge coming
 * nearer leaves the glare in small steps. The third layer covers only the
 * corona below the land's top (corona_top); above it there is only sky. */
#define BURN_SPREAD 1.8f
static float corona_top;

/* The dawn glow at a screen point. */
static inline rgb_t glow_at(float x, float y) {
  float dx = x - sun_x, dy = y - sun_y, d2 = dx * dx + dy * dy;
  float a = glow * 0.55f * shz_invf_fsrra(shz_fmaf(d2, 1.0f / (70.0f * 70.0f), 1.0f));
  float b = glow * 0.45f * shz_invf_fsrra(shz_fmaf(d2, 1.0f / (230.0f * 230.0f), 1.0f));
  return (rgb_t){a + b, shz_fmaf(a, 0.8f, b * 0.45f), shz_fmaf(a, 0.55f, b * 0.3f)};
}

/* Opaque ARGB from channels the fade is already in. */
static inline uint32_t pack_rgb(float r, float g, float b) {
  return 0xff000000u | ((uint32_t)(int)shz_fmaf(clamp01(r), 255.0f, 0.5f) << 16) |
         ((uint32_t)(int)shz_fmaf(clamp01(g), 255.0f, 0.5f) << 8) | (uint32_t)(int)shz_fmaf(clamp01(b), 255.0f, 0.5f);
}

/* The ground in the haze: dark land lit a little by the glow g, hazed
 * by hz into the fog lit by it. */
#define GROUND_LIT 0.22f
static inline rgb_t lit_ground(rgb_t g, rgb_t fog, float hz) {
  return (rgb_t){shz_lerpf(g.r * GROUND_LIT, shz_fmaf(g.r, FOG_GLOW, fog.r), hz),
                 shz_lerpf(g.g * GROUND_LIT, shz_fmaf(g.g, FOG_GLOW, fog.g), hz),
                 shz_lerpf(g.b * GROUND_LIT, shz_fmaf(g.b, FOG_GLOW, fog.b), hz)};
}

static void draw_op_body(void);
static void draw_op(void *data) {
  (void)data;
  uint64_t t0 = timer_ns_gettime64();
  draw_op_body();
  prof_add(P_ROWS, &prof_t);
  s.draw_ms = (float)(timer_ns_gettime64() - t0) * 1e-6f;
  if (s.frames > 2 && s.draw_ms > s.worst_draw_ms) s.worst_draw_ms = s.draw_ms;
}

static void draw_op_body(void) {
  prof_t = prof_now();
  const float t = s.t, W = (float)vid_mode->width, H = (float)vid_mode->height, CX = W * 0.5f;
  rgb_t fog = key_rgb(KEYS(fog_keys), t), top = key_rgb(KEYS(sky_keys), t);
  xmtrx_screen();
  const float ch = s.cam_h, cx = s.cam_x;

  /* Sky, behind everything, no fog: the gradient plus the glow, as a grid. */
  hdr_col(PVR_LIST_OP_POLY, false, 0, 0, false, false, PVR_DEPTHCMP_GEQUAL, true);
  /* GY bands down to the horizon, one more from there to the bottom. */
  enum { GX = 28, GY = 12 };
  const float SKY_PAD = 200.0f; /* the turned picture needs more than the screen */
  for (int j = 0; j <= GY; j++) {
    for (int i = 0; i <= GX; i++) {
      float x = shz_fmaf((W + 2.0f * SKY_PAD) * (1.0f / (float)GX), (float)i, -SKY_PAD);
      for (int e = 0; e < 2; e++) {
        int row = j + e;
        float y = row <= GY ? shz_fmaf((HORIZON_Y + SKY_PAD) * (1.0f / (float)GY), (float)row, -SKY_PAD) : H + SKY_PAD;
        float m = shz_smoothstepf(y, 0.0f, HORIZON_Y * 0.85f);
        rgb_t g = glow_at(x, y);
        rgb_t c = {shz_lerpf(top.r, fog.r, m) + g.r, shz_lerpf(top.g, fog.g, m) + g.g,
                   shz_lerpf(top.b, fog.b, m) + g.b};
        vtx(x, y, Z_SKY, argb(1.0f, c), i == GX && e);
      }
    }
  }

  prof_add(P_SKY, &prof_t);
  /* Ground: a grid out to where the haze is whole (past it the rows are
   * the sky's colour, and the sky shows between them), its haze and the
   * glow's light in its colours like the rows'. Bands even on screen, so
   * the depth (1/w) is exact and the haze, linear in distance, close to it. */
  hdr_col(PVR_LIST_OP_POLY, false, 0, 0, false, false, PVR_DEPTHCMP_GEQUAL, true);
  {
    enum { GGX = 16, GGY = 8 };
    /* Out to the haze's end, or to the horizon if the planet's curve
     * hides the ground short of it. */
    float zf = FOG_FAR;
    if (CURVE_R > 0.0f) zf = shz_fminf(zf, shz_sqrtf(2.0f * CURVE_R * ch));
    /* Wide enough for the roll, and cut at the screen's bottom (+ roll). */
    const float zn = shz_fmaxf(ch * (FOCAL / (H + 200.0f - HORIZON_Y)), 0.3f);
    const float iwf = shz_invf(zf), iwn = shz_invf(zn);
    for (int j = 0; j < GGY; j++) {
      for (int i = 0; i <= GGX; i++) {
        const float x = shz_fmaf((W + 600.0f) * (1.0f / (float)GGX), (float)i, -300.0f);
        for (int e = 0; e < 2; e++) {
          const float iw = shz_lerpf(iwf, iwn, (float)(j + e) * (1.0f / (float)GGY)), z = shz_invf(iw);
          const float y = shz_fmaf(FOCAL * iw, ch + curve_drop(z), HORIZON_Y), hz = haze_at(z);
          vtx(x, y, iw, argb(1.0f, lit_ground(glow_at(x, y), fog, hz)), i == GGX && e);
        }
      }
    }
  }

  /* Rows' curtains and lines: their haze is in their colours. */
  hdr_col(PVR_LIST_OP_POLY, false, 0, 0, false, false, PVR_DEPTHCMP_GEQUAL, true);
  prof_add(P_GROUND, &prof_t);
  const float camz = cam_z(t);
  /* The pitch moves the picture: rows that far below the screen show. */
  const float bottom = H + shz_fabsf(pitch_dy);
  /* Half the width the rows must cover: the screen turned by the roll
   * (about the horizon's middle; the bottom is H - HORIZON_Y below it). */
  const float span_px = CX * roll_c + (H - HORIZON_Y) * shz_fabsf(roll_s) + 16.0f;
  static float px[NP], py[NP];
  static uint32_t ctop[NP], cline[NP], cbot[NP];
  for (int k = 0; k < SUN_SLICES; k++)
    for (int b = 0; b < SUN_BINS; b++) sun_land[k][b] = 1e9f;
  const float cor_r = corona_r();
  corona_top = 1e9f;
  for (int r = 0; r < ROWS; r++) {
    const row_t *row = &rows[r];
    const float zc = (float)row->index * ROW_D - camz;
    if (zc < Z_DROP) continue;
    const float iw = shz_invf_fsrra(zc), k = FOCAL * iw;
    /* The disc's slices this row stands in front of. */
    int hides = 0;
    while (hides < SUN_SLICES && slice_d(hides) > zc) hides++;
    /* The curtain need only reach down to where the next row out meets the
     * ground: everything farther lies above that. A curtain to this row's
     * own ground line would cover far more tiles (TA time). */
    const float ground = shz_fminf(shz_fmaf(FOCAL * shz_invf_fsrra(zc + ROW_D), ch + curve_drop(zc + ROW_D), HORIZON_Y), bottom + 8.0f);
    const float drop = ch + curve_drop(zc);
    /* Samples on a power-of-two grid of the profile, around the camera:
     * GAP_PX / 2..GAP_PX pixels apart near the camera, up to twice that in
     * the haze. */
    const float gap = shz_fmaf(0.25f, zc, GAP_PX);
    int step = 1;
    while (step < 512 && DX * (float)(step * 2) * k <= gap) step <<= 1;
    const float span = span_px * (zc * (1.0f / FOCAL));
    int c = (int)shz_fmaf(cx + XMAX, 1.0f / DX, 0.5f);
    c = (c / step) * step;
    int m = (int)shz_divf(span, DX * (float)step) + 1;
    int j0 = -m, j1 = m;
    if (c + j0 * step < 0) j0 = -(c / step);
    if (c + j1 * step > NP - 1) j1 = (NP - 1 - c) / step;
    /* New rows come in at the far end lying flat, inside the haze, and
     * rise as they come out of it. */
    const float flat = smooth01((RISE_FAR - zc) * (1.0f / RISE_ROWS));
    /* The row's haze hz is one for all its samples: each colour is
     * g * k + f with the haze and the frame's fade folded into k and f.
     * Unfogged, a curtain's top is 0.45 g, its line LINE_RGB + 0.6 g, its
     * foot GROUND_LIT g; all go to fog + FOG_GLOW g in the haze. */
    const float hz = haze_at(zc), nh = 1.0f - hz, gh = FOG_GLOW * hz;
    const float kt = shz_fmaf(0.45f, nh, gh) * fade_mul, kl = shz_fmaf(0.6f, nh, gh) * fade_mul,
                kb = shz_fmaf(GROUND_LIT, nh, gh) * fade_mul;
    const rgb_t fb = {shz_fmaf(fog.r * hz, fade_mul, fade_add), shz_fmaf(fog.g * hz, fade_mul, fade_add),
                      shz_fmaf(fog.b * hz, fade_mul, fade_add)};
    const rgb_t fl = {shz_fmaf(shz_fmaf(LINE_RGB.r, nh, fog.r * hz), fade_mul, fade_add),
                      shz_fmaf(shz_fmaf(LINE_RGB.g, nh, fog.g * hz), fade_mul, fade_add),
                      shz_fmaf(shz_fmaf(LINE_RGB.b, nh, fog.b * hz), fade_mul, fade_add)};
    int n = 0;
    float ymin = 1e9f;
    uint64_t rt = prof_now();
    for (int j = j0; j <= j1; j++) {
      int i = c + j * step;
      /* Samples are cache lines apart: fetch a few ahead. */
      SHZ_PREFETCH(&row->h[i + 4 * step]);
      float x = -XMAX + DX * (float)i;
      px[n] = shz_fmaf(k, x - cx, CX);
      py[n] = shz_fmaf(k, shz_fmaf(-row->h[i], flat, drop), HORIZON_Y);
      ymin = shz_fminf(ymin, py[n]);
      if (shz_fabsf(px[n] - sun_x) < cor_r) corona_top = shz_fminf(corona_top, py[n]);
      if (hides && n > 0 && px[n] > sun_x - SUN_R && px[n - 1] < sun_x + SUN_R) {
        /* The line from the last sample to this one, at the bins' middles. */
        const float x0 = px[n - 1], inv = shz_invf(shz_fmaxf(px[n] - x0, 0.01f));
        for (int b = 0; b < SUN_BINS; b++) {
          const float bx = shz_fmaf((float)b + 0.5f, 2.0f * SUN_R / (float)SUN_BINS, sun_x - SUN_R);
          if (bx < x0 || bx > px[n]) continue;
          const float y = shz_lerpf(py[n - 1], py[n], (bx - x0) * inv);
          for (int q = 0; q < hides; q++) sun_land[q][b] = shz_fminf(sun_land[q][b], y);
        }
      }
      const rgb_t g = glow_at(px[n], py[n]);
      ctop[n] = pack_rgb(shz_fmaf(g.r, kt, fb.r), shz_fmaf(g.g, kt, fb.g), shz_fmaf(g.b, kt, fb.b));
      cline[n] = pack_rgb(shz_fmaf(g.r, kl, fl.r), shz_fmaf(g.g, kl, fl.g), shz_fmaf(g.b, kl, fl.b));
      cbot[n] = pack_rgb(shz_fmaf(g.r, kb, fb.r), shz_fmaf(g.g, kb, fb.g), shz_fmaf(g.b, kb, fb.b));
      n++;
    }
    prof_sub(P_ROWCALC, &rt);
    if (n < 2 || ymin > bottom + 4.0f) continue;
    /* Curtain: from the line down to the ground. */
    for (int j = 0; j < n; j++) {
      vtx(px[j], py[j], iw, ctop[j], false);
      vtx(px[j], py[j] > ground ? py[j] : ground, iw, cbot[j], j == n - 1);
    }
    /* Line, a little nearer than its curtain. */
    const float hw = shz_fmaf(1.2f, iw, 0.55f), lz = iw * 1.004f;
    for (int j = 0; j < n; j++) {
      int a = j > 0 ? j - 1 : j, b = j < n - 1 ? j + 1 : j;
      float dx = px[b] - px[a], dy = py[b] - py[a];
      float inv = hw * shz_inv_sqrtf_fsrra(shz_fmaf(dx, dx, shz_fmaf(dy, dy, 1e-6f)));
      float nx = -dy * inv, ny = dx * inv;
      vtx(px[j] + nx, py[j] + ny, lz, cline[j], false);
      vtx(px[j] - nx, py[j] - ny, lz, cline[j], j == n - 1);
    }
    prof_sub(P_ROWSEND, &rt);
  }
}

/* ---------------------------------------------------------------- words
 * Four lines typed out a letter at a time, like a terminal, with a block
 * cursor: the first three after the trumpet calls (gone before each
 * crescendo's top), the last dark on the white at the end. The letters are
 * an angular stroke font on a 4 x 8 grid (x-height 2..6, ascenders from 0,
 * descenders to 8), each stroke a thin quad with a faint wide glow under
 * it, upright on the screen (no roll). A glyph is strokes of points split
 * by '|', each point two hex digits: x and y in half units. */
static const char *const glyph_strokes[128] = {
    ['a'] = "04 84 8c 0c 08 88",
    ['b'] = "00 0c 8c 84 04",
    ['d'] = "80 8c 0c 04 84",
    ['e'] = "08 88 84 04 0c 8c",
    ['f'] = "80 40 22 2c|04 64",
    ['g'] = "8c 0c 04 84 8g 0g",
    ['h'] = "00 0c|04 84 8c",
    ['i'] = "44 4c|40 41",
    ['l'] = "40 4c",
    ['m'] = "0c 04 84 8c|44 4c",
    ['n'] = "0c 04 84 8c",
    ['o'] = "04 84 8c 0c 04",
    ['r'] = "0c 04 84 86",
    ['s'] = "84 04 08 88 8c 0c",
    ['t'] = "20 2c 6c|04 64",
    ['u'] = "04 0c 8c 84",
    ['v'] = "04 4c 84",
    ['w'] = "04 2c 46 6c 84",
    ['\''] = "40 43",
    [','] = "4c 4d 3f",
};

#define WORD_U 2.5f               /* pixels per grid unit */
#define WORD_ADV (6.0f * WORD_U)  /* letter advance */
#define WORD_CPS 12.0f            /* letters a second */
#define WORD_COMMA 0.45f          /* the typist's pause after a comma */
#define WORD_FADE 1.0f
#define Z_WORDS 1.0f

static const struct {
  float t0, t1; /* typing starts at t0; fades out from t1 */
  float y;      /* baseline */
  rgb_t c;
  float glow;
  const char *text;
} words[] = {
    {T_CALL1 + 1.0f, T_CALL1 + 7.2f, 120.0f, {0.45f, 1.0f, 0.55f}, 0.22f, "what should not, was done"},
    {T_CALL2 + 1.0f, T_CALL2 + 7.2f, 120.0f, {0.45f, 1.0f, 0.55f}, 0.22f, "what should, was not"},
    {T_CALL3 + 1.0f, T_CALL3 + 7.2f, 120.0f, {0.45f, 1.0f, 0.55f}, 0.22f, "thus the new, begins"},
    {T_WHITE1 - 0.2f, T_FINAL + 6.0f, 246.0f, {0.03f, 0.20f, 0.09f}, 0.0f, "this time, must be different"},
};

static inline int hexv(char c) { return c <= '9' ? c - '0' : c - 'a' + 10; }

static inline uint32_t plain_argb(float a, rgb_t c) {
  return ((uint32_t)(int)shz_fmaf(clamp01(a), 255.0f, 0.5f) << 24) |
         ((uint32_t)(int)shz_fmaf(clamp01(c.r), 255.0f, 0.5f) << 16) |
         ((uint32_t)(int)shz_fmaf(clamp01(c.g), 255.0f, 0.5f) << 8) | (uint32_t)(int)shz_fmaf(clamp01(c.b), 255.0f, 0.5f);
}

/* A stroke from (x0, y0) to (x1, y1), hw wide either side, its ends
 * carried hw past the points so the joins close. */
static void stroke(float x0, float y0, float x1, float y1, float hw, uint32_t c) {
  const float dx = x1 - x0, dy = y1 - y0, l2 = shz_fmaf(dx, dx, dy * dy);
  float ux = 0.0f, uy = 1.0f;
  if (l2 > 1e-6f) {
    const float il = shz_inv_sqrtf_fsrra(l2);
    ux = dx * il;
    uy = dy * il;
  }
  const float ex = ux * hw, ey = uy * hw, nx = -ey, ny = ex;
  vtx(x0 - ex + nx, y0 - ey + ny, Z_WORDS, c, false);
  vtx(x0 - ex - nx, y0 - ey - ny, Z_WORDS, c, false);
  vtx(x1 + ex + nx, y1 + ey + ny, Z_WORDS, c, false);
  vtx(x1 + ex - nx, y1 + ey - ny, Z_WORDS, c, true);
}

static void glyph(char ch, float ox, float oy, float hw, uint32_t c) {
  const char *p = glyph_strokes[(unsigned char)ch & 127];
  if (!p) return;
  float lx = 0.0f, ly = 0.0f;
  bool have = false;
  while (*p) {
    if (*p == '|') have = false;
    if (*p == '|' || *p == ' ') {
      p++;
      continue;
    }
    const float x = shz_fmaf((float)hexv(p[0]), 0.5f * WORD_U, ox), y = shz_fmaf((float)hexv(p[1]), 0.5f * WORD_U, oy);
    p += 2;
    if (have) stroke(lx, ly, x, y, hw, c);
    lx = x;
    ly = y;
    have = true;
  }
}

static void draw_words(void) {
  const float t = s.t, W = (float)vid_mode->width;
  bool header = false;
  for (size_t w = 0; w < sizeof(words) / sizeof(words[0]); w++) {
    if (t < words[w].t0 || t > words[w].t1 + WORD_FADE) continue;
    const int len = (int)strlen(words[w].text);
    /* Letters typed by now: one each 1 / WORD_CPS, and a pause after commas. */
    int shown = 0;
    for (float due = 1.0f / WORD_CPS; shown < len && due <= t - words[w].t0; shown++)
      due += 1.0f / WORD_CPS + (words[w].text[shown] == ',' ? WORD_COMMA : 0.0f);
    const float a = 1.0f - clamp01((t - words[w].t1) * (1.0f / WORD_FADE));
    if (!header) {
      xmtrx_turn(1.0f, 0.0f, 0.0f);
      hdr_col(PVR_LIST_TR_POLY, false, PVR_BLEND_SRCALPHA, PVR_BLEND_INVSRCALPHA, false, false,
              PVR_DEPTHCMP_ALWAYS, false);
      header = true;
    }
    const float x0 = (W - ((float)len * WORD_ADV - 2.0f * WORD_U)) * 0.5f, y0 = words[w].y - 6.0f * WORD_U;
    /* Glow first, then the core over it. */
    for (int pass = words[w].glow > 0.0f ? 0 : 1; pass < 2; pass++) {
      const float hw = pass ? 0.8f : 2.6f;
      const uint32_t c = plain_argb(pass ? a : a * words[w].glow, words[w].c);
      for (int i = 0; i < shown; i++) glyph(words[w].text[i], shz_fmaf((float)i, WORD_ADV, x0), y0, hw, c);
    }
    /* The cursor: on while typing, then blinking. */
    if (shown < len || shz_fractf(t * 2.5f) < 0.5f) {
      const float cx = shz_fmaf((float)shown, WORD_ADV, x0);
      quad(cx, y0 + WORD_U, cx + 4.0f * WORD_U, y0 + 6.0f * WORD_U, Z_WORDS, plain_argb(a * 0.85f, words[w].c));
    }
  }
}

static void draw_tr_body(void);
static void draw_tr(void *data) {
  (void)data;
  uint64_t t = prof_now();
  draw_tr_body();
  draw_words();
  prof_add(P_TR, &t);
  if (prof_frame > prof_worst) prof_worst = prof_frame;
  prof_frame = 0;
  prof_frames++;
}

static void draw_tr_body(void) {
  const float H = (float)vid_mode->height;
  const float bright = fkey(KEYS(sun_bright_keys), s.t);
  if (bright <= 0.0f || !tex_disc || !tex_corona || fade_white >= 1.0f) return;
  /* At the climax the corona grows, and S burns into the land: the
   * composite's depth limit comes in from the sky to BURN_NEAR, so the
   * farthest ridges wash out in the glare first, then nearer ones. */
  const float timed = shz_sqrtf(shz_smoothstepf(s.t, T_BROAD, T_WHITE0));
  const float burn = shz_fmaxf(timed, GLARE_ALPHA * s.glare);
  const float reach = shz_fmaxf(timed, GLARE_DEPTH * s.glare);
  const float cr = corona_r(), dr = SUN_R / 0.97f;
  const float d_comp = BURN_FAR * shz_powf(BURN_NEAR / BURN_FAR, reach);
  const float z_mid = BURN_IN / d_comp, z_rim = shz_fmaxf(1.0f / (d_comp * BURN_OUT), 1.0f / BURN_FAR);
  if (sun_y - cr > H) return;
  xmtrx_screen();

  /* 1. S = corona over its octagon (it covers it, so no clear), its alpha
   *    the burn,
   * 2. P += S where nothing nearer than the fan is (z_mid at the centre,
   *    z_rim at the rim): the sky, and at the
   *    climax the land beyond the burn's reach,
   * 3. while burning, P += S * burn (S's alpha) once more,
   * 4. S = disc over its square (the texture's corners are black), its
   *    alpha a slice's share,
   * 5. P += S * alpha once a slice, each where nothing nearer than its
   *    depth is: the land hides the disc as it comes out of the haze, the
   *    burn only lays the corona's glare on it. */
  const rgb_t disc = {1.0f * bright * 1.3f, 0.9f * bright * 1.3f, 0.7f * bright * 1.3f};
  const rgb_t corona = {1.0f * bright, 0.62f * bright, 0.36f * bright};
  /* Layers only where the burn reaches the land, and over the land. */
  const float ys = corona_top - 2.0f;
  const bool layered = BURN_IN * BURN_SPREAD / d_comp > 1.0f / (RISE_FAR + 2.0f) && ys < sun_y + cr;
  if (!layered) {
    hdr_txr(tex_corona, PVR_BLEND_ONE, PVR_BLEND_ZERO, false, true, PVR_DEPTHCMP_ALWAYS);
    octagon(sun_x, sun_y, cr, Z_SUN, argb(burn, corona));
    hdr_col(PVR_LIST_TR_POLY, false, PVR_BLEND_ONE, PVR_BLEND_ONE, true, false, PVR_DEPTHCMP_GEQUAL, false);
    octagon_fan(sun_x, sun_y, cr, z_mid, z_rim, 0xffffffffu);
    if (burn > 0.0f) {
      hdr_col(PVR_LIST_TR_POLY, false, PVR_BLEND_SRCALPHA, PVR_BLEND_ONE, true, false, PVR_DEPTHCMP_GEQUAL, false);
      octagon_fan(sun_x, sun_y, cr, z_mid, z_rim, 0xffffffffu);
    }
  } else {
    /* S: above ys the corona, alpha burn: the two full layers add S and
     * S * burn there, as above. Below it a third of S * (1 + burn), alpha
     * one: each of the three layers adds that. */
    const float third = (1.0f + burn) * (1.0f / 3.0f);
    const rgb_t low = {clamp01(corona.r) * third, clamp01(corona.g) * third, clamp01(corona.b) * third};
    const float m0 = shz_powf(BURN_SPREAD, 2.0f / 3.0f), m2 = 1.0f / m0;
    hdr_txr(tex_corona, PVR_BLEND_ONE, PVR_BLEND_ZERO, false, true, PVR_DEPTHCMP_ALWAYS);
    octagon_fan_part(sun_x, sun_y, cr, Z_SUN, Z_SUN, ys, false, argb(burn, corona));
    octagon_fan_part(sun_x, sun_y, cr, Z_SUN, Z_SUN, ys, true, argb(1.0f, low));
    hdr_col(PVR_LIST_TR_POLY, false, PVR_BLEND_ONE, PVR_BLEND_ONE, true, false, PVR_DEPTHCMP_GEQUAL, false);
    octagon_fan(sun_x, sun_y, cr, z_mid * m2, shz_fmaxf(z_rim * m2, 1.0f / BURN_FAR), 0xffffffffu);
    octagon_fan_part(sun_x, sun_y, cr, z_mid * m0, shz_fmaxf(z_rim * m0, 1.0f / BURN_FAR), ys, true, 0xffffffffu);
    hdr_col(PVR_LIST_TR_POLY, false, PVR_BLEND_SRCALPHA, PVR_BLEND_ONE, true, false, PVR_DEPTHCMP_GEQUAL, false);
    octagon_fan(sun_x, sun_y, cr, z_mid, z_rim, 0xffffffffu);
  }
  /* By now the corona has burnt the disc's square white (pc-enDjinn: no
   * pixel changes from 74.7 s on): the disc's two passes add nothing. */
  if (s.t >= T_DISC_GONE) return;
  hdr_txr(tex_disc, PVR_BLEND_ONE, PVR_BLEND_ZERO, false, true, PVR_DEPTHCMP_ALWAYS);
  quad(sun_x - dr, sun_y - dr, sun_x + dr, sun_y + dr, Z_SUN, argb(1.0f / (float)SUN_SLICES, disc));
  hdr_col(PVR_LIST_TR_POLY, false, PVR_BLEND_SRCALPHA, PVR_BLEND_ONE, true, false, PVR_DEPTHCMP_GEQUAL, false);
  for (int k = 0; k < SUN_SLICES; k++)
    quad(sun_x - dr, sun_y - dr, sun_x + dr, sun_y + dr, 1.0f / slice_d(k), 0xffffffffu);
}

/* ---------------------------------------------------------------- mode */
static void intro_finish(void) {
  pvr_stats_t st;
  pvr_get_stats(&st);
  printf("intro: done at %d ms, %d frames, %d late, worst build %d us, worst draw %d us, worst render %d us, "
         "vertex buffer max %u\n",
         (int)(s.t * 1000.0f), s.frames, s.late_frames, (int)(s.worst_build_ms * 1000.0f),
         (int)(s.worst_draw_ms * 1000.0f),
         (int)(s.worst_render_ms * 1000.0f), (unsigned)st.vtx_buffer_used_max);
#ifdef INTRO_SWAP_MS
  printf("intro: bank swap %s, %d..%d ms song time, A at 0x%06x, B at 0x%06x\n",
         s.swap == 2 ? "done" : s.swap < 0 ? "FAILED" : "not finished", (int)(s.swap_t0 * 1000.0f),
         (int)(s.swap_t1 * 1000.0f), (unsigned)s.a_addr, (unsigned)s.b_addr);
#endif
  music_end();
  pvr_set_presort_mode(false);
  if (tex_disc) pvr_mem_free(tex_disc);
  if (tex_corona) pvr_mem_free(tex_corona);
  tex_disc = tex_corona = NULL;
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

  if (s.music_ok) s.t = (float)(int32_t)(afx_status_timer_ticks() - s.start_tick) * (INTRO_TEMPO / 1000.0f);
  else s.t = (float)(int32_t)(timer_ms_gettime64() - s.clock0_ms) * (INTRO_TEMPO / 1000.0f);
#ifdef INTRO_SWAP_MS
  music_swap_step();
#endif
  s.t = shz_fmaxf(s.t, 0.0f);

  enj_ctrlr_state_t **ctrl = enj_ctrl_get_states();
  bool skip = ctrl[0] && ctrl[0]->button.START == ENJ_BUTTON_DOWN_THIS_FRAME;
#ifdef APDS_INTRO_SHOTS
  if (s.frames == 0) shots_setup();
  if (shot_dir) {
    s.t = (float)shot_frame * (INTRO_TEMPO / 60.0f);
    skip = false;
  }
#endif
  if (skip || s.t >= T_END) {
    intro_finish();
    return;
  }

  uint64_t pt = prof_now();
  /* Rows behind the camera make room for new ones at the far end. */
  const float camz = cam_z(s.t);
  for (int r = 0; r < ROWS; r++) {
    if ((float)rows[r].index * ROW_D - camz < Z_DROP) row_take(&rows[r]);
  }
  row_step();
  prof_add(P_ROWMAKE, &pt);
  camera_update();
  prof_add(P_CAMERA, &pt);
  fade_dark = 1.0f - clamp01(s.t * (1.0f / 5.0f));
  fade_white = shz_smoothstepf(s.t, T_WHITE0, T_WHITE1);
  fade_mul = (1.0f - fade_dark) * (1.0f - fade_white);
  fade_add = fade_white;
  {
    /* Last frame's land against this frame's sun; quick to flare, slow to
     * fade. */
    /* The disc's area above the land, bin by bin (a bin's half height at
     * its middle is sqrt(r^2 - dx^2)). */
    float seen = 0.0f, all = 0.0f;
    for (int b = 0; b < SUN_BINS; b++) {
      const float dx = shz_fmaf((float)b + 0.5f, 2.0f / (float)SUN_BINS, -1.0f) * SUN_R;
      const float hb = shz_sqrtf(SUN_R * SUN_R - dx * dx);
      for (int q = 0; q < SUN_SLICES; q++)
        seen = shz_fmaf(hb, clamp01(shz_divf(sun_land[q][b] - (sun_y - hb), 2.0f * hb)), seen);
      all += hb * (float)SUN_SLICES;
    }
    /* Half the disc in sight is already a full sun. */
    seen = clamp01(shz_divf(seen, all) * GLARE_GAIN);
    s.glare = shz_lerpf(s.glare, seen, seen > s.glare ? 0.08f : 0.03f);
  }
  glow = fkey(KEYS(glow_keys), s.t) * shz_fmaf(GLARE_GLOW, s.glare, 1.0f);
  sun_x = (float)vid_mode->width * 0.5f;
  roll_cx = sun_x;
  const shz_sincos_t sc = shz_sincosf(s.roll);
  roll_c = sc.cos;
  roll_s = sc.sin;
  pitch_dy = FOCAL * s.pitch;
  sun_y = HORIZON_Y + fkey(KEYS(sun_keys), s.t);
  /* The keys were set over flat land: the curve lowers the far ridges the
   * sun rises behind (about SUN_RIDGE_D rows out) by as much. */
  sun_y += FOCAL * curve_drop(SUN_RIDGE_D) * (1.0f / SUN_RIDGE_D);

  pvr_set_presort_mode(true);
  enj_render_list_add(PVR_LIST_OP_POLY, draw_op, NULL);
  enj_render_list_add(PVR_LIST_TR_POLY, draw_tr, NULL);
#ifdef APDS_INTRO_SHOTS
  if (shot_dir)
    fprintf(stderr, "cam %d %.4f %.4f %.4f %.4f %.4f %.4f %.4f\n", shot_frame, s.t, s.cam_h, s.cam_vh, s.pitch, s.roll, s.glare, s.cam_x);
  shot_take();
#endif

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
#if (defined(APDS_INTRO_EXIT) || defined(APDS_INTRO_LOG)) && !defined(APDS_INTRO_QUIET)
  /* Test builds only (APDS_INTRO_QUIET for a capture): the print itself
   * makes its frame late. */
  if ((int)s.t != s.print_second) {
    s.print_second = (int)s.t;
    printf("intro: t=%d fps=%d build=%d us draw=%d us render=%d us frame=%d us vtx=%u late=%d cam x=%d h=%d mm roll=%d mrad\n",
           s.print_second, (int)(st.frame_rate + 0.5f), (int)(build * 1000.0f), (int)(s.draw_ms * 1000.0f), (int)(st.rnd_last_time / 1000u),
           (int)(st.frame_last_time / 1000u), (unsigned)st.vtx_buffer_used, s.late_frames,
           (int)(s.cam_x * 1000.0f), (int)(s.cam_h * 1000.0f), (int)(s.roll * 1000.0f));
    if (prof_frames) {
      printf("intro: cpu us/frame:");
      for (int i = 0; i < P_PARTS; i++) {
        printf(" %s=%d", prof_name[i], (int)(prof_sum[i] / 1000u / (uint64_t)prof_frames));
        prof_sum[i] = 0;
      }
      printf(" worst=%d\n", (int)(prof_worst / 1000u));
      prof_worst = 0;
      prof_frames = 0;
    }
  }
#endif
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
