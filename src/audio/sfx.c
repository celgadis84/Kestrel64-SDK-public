// kestrel64-sdk — procedural sound effects (k64/sfx.h).
#include "k64/sfx.h"
#include "k64/fmath.h"
#include "k64/cpu.h"

static float sfx_buf[K64_SFX_MAX];   // work buffer (generation is boot-time, one at a time)

static u32 sfx_rnd(u32 *s) { *s = *s * 1664525u + 1013904223u; return *s >> 8; }
static float sfx_rndf(u32 *s) { return (float)sfx_rnd(s) * (1.f / 16777216.f); }   // 0..1

// Circular one-pole low-pass, run twice round the loop so the start matches the end.
static void sfx_lowpass(float *x, u32 n, float a) {
  float y = 0.f;
  for (u32 pass = 0; pass < 2; pass++)
    for (u32 i = 0; i < n; i++) {
      y += (x[i] - y) * a;
      if (pass) x[i] = y;
    }
}

static void sfx_store(s16 *out, float *x, u32 n, s16 amp) {
  float mean = 0.f, peak = 1e-6f;
  for (u32 i = 0; i < n; i++) mean += x[i];
  mean /= (float)n;
  for (u32 i = 0; i < n; i++) {
    x[i] -= mean;
    if (k64_fabsf(x[i]) > peak) peak = k64_fabsf(x[i]);
  }
  float g = (float)amp / peak;
  for (u32 i = 0; i < n; i++) out[i] = (s16)k64_clampf(x[i] * g, -32767.f, 32767.f);
  out[n] = out[0];
  k64_dcache_writeback(out, (n + 1) * sizeof(s16));
}

void k64_sfx_engine(s16 *out, u32 n, const k64_sfx_engine_t *p) {
  float *x = sfx_buf;
  if (n > K64_SFX_MAX) n = K64_SFX_MAX;
  u32 s = p->seed | 1;
  float per = (float)n / (float)p->fires;          // samples per firing interval
  float w = 2.f * K64_PI * p->res / per;           // resonance, radians per sample
  float k = k64_exp2f(k64_log2f(p->decay > 0.01f ? p->decay : 0.01f) / per);   // decay per sample
  for (u32 i = 0; i < n; i++) x[i] = 0.f;
  for (u32 f = 0; f < p->fires; f++) {
    float t0 = ((float)f + (sfx_rndf(&s) - 0.5f) * 0.25f * p->rough) * per;
    float a = 1.f - p->rough * sfx_rndf(&s);
    // each firing rings over two intervals (wraps round the loop)
    float e = a;
    for (u32 j = 0; j < (u32)(2.f * per); j++) {
      s32 i = (s32)t0 + (s32)j;
      float ph = w * (float)j;
      x[(u32)(i + (s32)n) % n] += e * (k64_sinf(ph) + 0.35f * k64_sinf(2.f * ph + 0.7f));
      e *= k;
    }
  }
  // crank rumble: one soft wave per firing pair, phase-jittered with the loop
  if (p->sub > 0.f)
    for (u32 i = 0; i < n; i++)
      x[i] += p->sub * 0.6f * k64_sinf(2.f * K64_PI * (float)i * (float)p->fires * 0.5f / (float)n);
  // low-pass: tone 0 -> a few harmonics of the firing, 1 -> the full resonance
  float fc = (0.6f + 3.4f * p->tone) * p->res / per;   // cycles per sample
  float a = k64_clampf(1.f - k64_exp2f(-2.f * K64_PI * fc * 1.4427f), 0.02f, 1.f);
  sfx_lowpass(x, n, a);
  sfx_lowpass(x, n, a);
  // soft saturation for body
  for (u32 i = 0; i < n; i++) x[i] = x[i] / (1.f + k64_fabsf(x[i]) * 0.3f);
  sfx_store(out, x, n, p->amp);
}

void k64_sfx_noise(s16 *out, u32 n, float tone, s16 amp, u32 seed) {
  float *x = sfx_buf;
  if (n > K64_SFX_MAX) n = K64_SFX_MAX;
  u32 s = seed | 1;
  for (u32 i = 0; i < n; i++) x[i] = sfx_rndf(&s) * 2.f - 1.f;
  float a = 0.03f + 0.9f * tone * tone;
  sfx_lowpass(x, n, a);
  sfx_lowpass(x, n, a);
  sfx_store(out, x, n, amp);
}
