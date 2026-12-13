// Music of the 1xx showcase demos (see showcase_music.h).
#include "showcase_music.h"
#include <k64/fmath.h>

#define TONE_RATE 14080            // a period of P samples plays 14080 / P Hz at the root key
#define DRUM_RATE 22050
#define LOOP_PERIODS 16

k64_music_t scm;
static k64_bank_t bank;
static k64_instrument_t inst[7], drum[5];
static u8 cur_level = 0xFF;

// tones: P = 32 (A4, root 69) for leads, 64 (A3, root 57) for the pad, 128 (A2, root 45) bass
static s16 w_square[32 * LOOP_PERIODS + 1] K64_ALIGN(16), w_saw[32 * LOOP_PERIODS + 1] K64_ALIGN(16),
    w_bass[128 * LOOP_PERIODS + 1] K64_ALIGN(16), w_pad[64 * LOOP_PERIODS + 1] K64_ALIGN(16),
    w_mallet[32 * LOOP_PERIODS + 1] K64_ALIGN(16), w_epiano[32 * LOOP_PERIODS + 1] K64_ALIGN(16);
#define KICK_N 4000
#define SNARE_N 5000
#define HAT_N 1600
#define OHAT_N 6000
#define CLAP_N 4000
static s16 d_kick[KICK_N + 1] K64_ALIGN(16), d_snare[SNARE_N + 1] K64_ALIGN(16), d_hat[HAT_N + 1] K64_ALIGN(16),
    d_ohat[OHAT_N + 1] K64_ALIGN(16), d_clap[CLAP_N + 1] K64_ALIGN(16);

static u32 seed = 0x5C0FFEE;
static float noise(void) {
  seed = seed * 1664525u + 1013904223u;
  return (float)(seed >> 8) * (1.f / 8388608.f) - 1.f;
}

static void finish(s16 *w, u32 n) {
  w[n] = w[0];
  k64_dcache_writeback(w, (n + 1) * sizeof(s16));
}

// One period of harmonics h[k] (amplitude of harmonic k + 1), repeated LOOP_PERIODS times.
static void tone(s16 *w, u32 period, const float *h, u32 nh, float amp) {
  float peak = 1e-6f;
  for (int pass = 0; pass < 2; pass++)
    for (u32 i = 0; i < period; i++) {
      float t = 2.f * K64_PI * (float)i / (float)period, v = 0.f;
      for (u32 k = 0; k < nh; k++)
        if ((k + 1) * 2 < period) v += h[k] * k64_sinf((float)(k + 1) * t);
      if (!pass && k64_fabsf(v) > peak) peak = k64_fabsf(v);
      else w[i] = (s16)(v * amp / peak);
    }
  for (u32 i = period; i < period * LOOP_PERIODS; i++) w[i] = w[i - period];
  finish(w, period * LOOP_PERIODS);
}

static void make_drums(void) {
  float ph = 0.f;
  for (u32 i = 0; i < KICK_N; i++) {                       // pitch-swept sine + click
    float f = 48.f + 120.f * k64_exp2f(-(float)i / 300.f);
    ph += 2.f * K64_PI * f / DRUM_RATE;
    float v = k64_sinf(ph) * k64_exp2f(-(float)i / 1100.f) + (i < 60 ? noise() * 0.3f : 0.f);
    d_kick[i] = (s16)(v * 28000.f);
  }
  finish(d_kick, KICK_N);
  ph = 0.f;
  float lp = 0.f;
  for (u32 i = 0; i < SNARE_N; i++) {                      // body tone + band of noise
    ph += 2.f * K64_PI * 185.f / DRUM_RATE;
    float n = noise();
    lp += (n - lp) * 0.55f;
    float v = 0.55f * lp * k64_exp2f(-(float)i / 900.f) + 0.45f * k64_sinf(ph) * k64_exp2f(-(float)i / 350.f);
    d_snare[i] = (s16)(v * 26000.f);
  }
  finish(d_snare, SNARE_N);
  float prev = 0.f;
  for (u32 i = 0; i < OHAT_N; i++) {                       // high-passed noise, short / long
    float n = noise(), hp = n - prev;
    prev = n;
    if (i < HAT_N) d_hat[i] = (s16)(hp * 9000.f * k64_exp2f(-(float)i / 220.f));
    d_ohat[i] = (s16)(hp * 7000.f * k64_exp2f(-(float)i / 1500.f));
  }
  finish(d_hat, HAT_N);
  finish(d_ohat, OHAT_N);
  lp = 0.f;
  for (u32 i = 0; i < CLAP_N; i++) {                       // three quick bursts, then a tail
    float n = noise();
    lp += (n - lp) * 0.4f;
    u32 b = i < 900 ? i % 300 : i - 900;
    float e = k64_exp2f(-(float)b / (i < 900 ? 60.f : 500.f));
    d_clap[i] = (s16)((n - lp) * e * 22000.f);
  }
  finish(d_clap, CLAP_N);
}

static k64_instrument_t pcm(const s16 *w, u32 len, bool loop, u32 rate, u8 root) {
  return (k64_instrument_t){ .pcm = w, .len = len, .loop_start = loop ? 0 : K64_NO_LOOP, .rate = rate,
                             .root = root, .volume = 100, .sustain = 127 };
}

void scm_init(k64_mixer_t *m, u32 first, u32 nvoices, u32 rate) {
  static const float h_square[] = { 1.f, 0, 0.33f, 0, 0.2f, 0, 0.14f, 0, 0.09f };
  static const float h_saw[] = { 1.f, 0.5f, 0.33f, 0.25f, 0.2f, 0.16f, 0.14f, 0.12f, 0.1f, 0.09f, 0.08f };
  static const float h_pad[] = { 1.f, 0.45f, 0.3f, 0.12f, 0.08f, 0.05f };
  static const float h_mallet[] = { 1.f, 0, 0, 0.28f, 0, 0.04f };
  static const float h_epiano[] = { 1.f, 0.32f, 0.1f, 0.04f, 0, 0, 0.03f };
  tone(w_square, 32, h_square, K64_ARRAY_LEN(h_square), 20000.f);
  tone(w_saw, 32, h_saw, 7, 20000.f);                  // leads reach E6: 7 harmonics stay under Nyquist
  tone(w_bass, 128, h_saw, K64_ARRAY_LEN(h_saw), 24000.f);
  tone(w_pad, 64, h_pad, K64_ARRAY_LEN(h_pad), 18000.f);
  tone(w_mallet, 32, h_mallet, K64_ARRAY_LEN(h_mallet), 22000.f);
  tone(w_epiano, 32, h_epiano, K64_ARRAY_LEN(h_epiano), 22000.f);
  make_drums();

  const u32 L32 = 32 * LOOP_PERIODS;
  inst[0] = pcm(w_square, L32, true, TONE_RATE, 69);
  inst[0].attack = 6, inst[0].decay = 300, inst[0].sustain = 90, inst[0].release = 120, inst[0].volume = 80;
  inst[1] = pcm(w_bass, 128 * LOOP_PERIODS, true, TONE_RATE, 45);
  inst[1].attack = 3, inst[1].decay = 250, inst[1].sustain = 85, inst[1].release = 60, inst[1].volume = 110;
  inst[2] = pcm(w_pad, 64 * LOOP_PERIODS, true, TONE_RATE, 57);
  inst[2].attack = 400, inst[2].release = 600, inst[2].volume = 60;
  inst[3] = pcm(w_mallet, L32, true, TONE_RATE, 69);
  inst[3].attack = 2, inst[3].decay = 450, inst[3].sustain = 0, inst[3].release = 200, inst[3].volume = 110;
  inst[4] = pcm(w_epiano, L32, true, TONE_RATE, 69);
  inst[4].attack = 3, inst[4].decay = 1200, inst[4].sustain = 30, inst[4].release = 250, inst[4].volume = 100;
  inst[5] = pcm(w_saw, L32, true, TONE_RATE, 69);
  inst[5].attack = 12, inst[5].decay = 500, inst[5].sustain = 95, inst[5].release = 180, inst[5].volume = 75;
  inst[6] = pcm(w_saw, L32, true, TONE_RATE, 69);
  inst[6].attack = 2, inst[6].decay = 160, inst[6].sustain = 0, inst[6].release = 80, inst[6].volume = 70;
  for (u32 i = 0; i < K64_ARRAY_LEN(inst); i++) bank.program[i] = &inst[i];

  drum[0] = pcm(d_kick, KICK_N, false, DRUM_RATE, 60);
  drum[0].volume = 127;
  drum[1] = pcm(d_snare, SNARE_N, false, DRUM_RATE, 60);
  drum[1].volume = 100, drum[1].pan = 6;
  drum[2] = pcm(d_hat, HAT_N, false, DRUM_RATE, 60);
  drum[2].volume = 70, drum[2].pan = -18;
  drum[3] = pcm(d_ohat, OHAT_N, false, DRUM_RATE, 60);
  drum[3].volume = 60, drum[3].pan = -18;
  drum[4] = pcm(d_clap, CLAP_N, false, DRUM_RATE, 60);
  drum[4].volume = 90, drum[4].pan = 10;
  for (u32 i = 0; i < K64_ARRAY_LEN(drum); i++) drum[i].release = 30;
  bank.drum[36] = &drum[0];
  bank.drum[38] = &drum[1];
  bank.drum[42] = &drum[2];
  bank.drum[46] = &drum[3];
  bank.drum[39] = &drum[4];

  k64_music_init(&scm, m, first, nvoices, NULL, &bank, rate);
  cur_level = 0xFF;
}

void scm_play(const void *song) { K64_ASSERT(k64_music_play(&scm, song)); }

u32 scm_build(k64_mixrec_t *recs, u32 cap, s16 *out, u32 frames, u8 level) {
  static const u8 vol[3] = { 0, 48, 90 };
  if (level > 2) level = 2;
  if (level != cur_level) {
    cur_level = level;
    k64_music_volume(&scm, vol[level]);
  }
  return k64_music_build(&scm, recs, cap, out, frames);
}
