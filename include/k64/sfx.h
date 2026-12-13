// kestrel64-sdk — procedural sound effects: looping samples built at boot on the CPU, for the
// voice mixer (k64/audio.h). No sample data in the ROM.
//
// Engine: one loop holds `fires` (even) firing events of a combustion engine. Each firing is a
// decaying resonance (the exhaust pipe) of `res` cycles per firing interval, with a little
// jitter in time and strength per event so the loop does not sound like a pure tone; the sum
// is low-passed (`tone` 0..1: dark .. bright) and has no DC. Play it with
// k64_sfx_engine_step(firing Hz, ...): the firing rate is rpm / 60 * cylinders / 2 for a
// four-stroke engine, rpm / 60 * cylinders for a two-stroke.
//
// Noise: low-passed white noise (`tone` 0..1), for wind, water, tyres, rain.
//
// The output carries the mixer's guard sample (out[n] = out[0]) and is written back from D$.
#pragma once
#include "hw.h"

#define K64_SFX_MAX 4096   // longest loop (samples)

typedef struct {
  u32 fires;          // firing events in the loop (8..32: more = less repetitive)
  float res;          // exhaust resonance, cycles per firing interval (1.5 .. 4)
  float decay;        // resonance decay per firing interval (0.2 = short thump, 0.8 = ringing)
  float rough;        // jitter of strength / timing (0 = clean, 0.3 = rough idle)
  float tone;         // low-pass, 0 = muffled, 1 = open
  float sub;          // weight of the crank-turn rumble under the firings (0 .. 1)
  u32 seed;
  s16 amp;            // peak level
} k64_sfx_engine_t;

// Fills out[0..n] (n samples + the guard). n >= 8 * fires is a good size (n = 32 * fires keeps
// the resonance smooth); out must hold n + 1 samples, 16-byte aligned in KSEG0.
void k64_sfx_engine(s16 *out, u32 n, const k64_sfx_engine_t *p);
// Mixer step (16.16) that plays a loop of n samples holding `fires` firings at `fire_hz`.
K64_INLINE u32 k64_sfx_engine_step(float fire_hz, u32 n, u32 fires, u32 rate) {
  return (u32)(fire_hz * (float)n / ((float)fires * (float)rate) * 65536.f);
}
// Low-passed white noise, loops without a click (n + 1 samples, guard included).
void k64_sfx_noise(s16 *out, u32 n, float tone, s16 amp, u32 seed);
