// kestrel64-sdk — post-processing (docs/POST.md): the kpost RSP microcode filters a finished
// RGBA5551 frame into another buffer, row by row, as a separate RSP task between kgfx tasks.
// Steps, applied in this order when enabled:
//   BLUR    plus-shaped blur mixed in by a weight from |Z - focus| (depth of field) or constant
//   BRIGHT  bloom bright pass: max(c - threshold, 0) x gain
//   GLOW    adds a same-size glow image (saturating)
//   GRADE   colour grading: 3 x 4 colour matrix (3 x 3 + offset: saturation, tint, contrast...)
//   CURVE   per-channel cubic tone curve (gamma, S-curve, lifted shadows, split toning)
//   EDGE    darkens pixels where Z jumps (outlines from the depth buffer)
//   MIX     blends towards the previous output frame (motion trails)
// k64_post_cpu is the bit-exact CPU reference. Bloom = k64_post_down4 (RDP) + kpost
// BLUR | BRIGHT on the small image + kpost BLUR + k64_post_up4 (RDP) + kpost GLOW.
#pragma once
#include "rdp.h"

enum {
  K64_POST_BLUR   = 1,
  K64_POST_BRIGHT = 2,
  K64_POST_GLOW   = 4,
  K64_POST_GRADE  = 8,
  K64_POST_EDGE   = 16,
  K64_POST_MIX    = 32,
  K64_POST_CURVE  = 64,    // runs after GRADE, before EDGE
};

typedef struct {
  u32 ops;                 // K64_POST_* bits; 0 = plain copy
  const u16 *src;          // w x h RGBA5551, 8-byte aligned
  u16 *dst;                // same size; must differ from src with BLUR
  const u16 *z;            // Z buffer (EDGE, depth-dependent BLUR), else NULL
  const u16 *prev;         // MIX: previous output
  const u16 *glow;         // GLOW: image added to the frame
  u16 w, h;                // w multiple of 8
  // BLUR weight = clamp(blur_base + |z' - focus| x blur_k, 0, 32767) (Q15; 32767 = blurred),
  // z' = raw Z value >> 1 (0..32767, the RDP's compressed depth).
  s16 focus, blur_k, blur_base;
  s16 edge_thr, edge_k;    // EDGE darkness = clamp((max |dz'| right/down - edge_thr) x edge_k) Q15
  s16 mix;                 // MIX weight of prev, Q15
  u8  bright_thr;          // BRIGHT threshold, 0..255 per channel
  u16 bright_gain;         // BRIGHT gain, 256 = 1.0 (max 8.0)
  float grade[3][4];       // GRADE: out_c = sum_k grade[c][k] in_k + grade[c][3]; |m| < 2, offset 0..1
  float curve[3][3];       // CURVE: out_c = a1 x + a2 x^2 + a3 x^3, curve[c] = {a1, a2, a3}, |a| < 8
} k64_post_t;

// Fills grade[][] with saturation (0 = grey, 1 = unchanged), contrast around mid grey (1 = unchanged),
// brightness offset (0..1) and a tint multiplier (0xRRGGBBxx, 0xFFFFFFxx = none).
void k64_post_grade_set(k64_post_t *p, float saturation, float contrast, float brightness, u32 tint);
// Sets curve[] of the channels in mask (1 = R, 2 = G, 4 = B) to the cubic through (0, 0),
// (1/3, y1), (2/3, y2), (1, y3). Identity: 1/3, 2/3, 1; S-curve: 0.25, 0.75, 1; gamma 0.5:
// 0.577, 0.816, 1. Intermediate sums saturate at +-1: keep the curve within 0..1.
void k64_post_curve_set(k64_post_t *p, u32 mask, float y1, float y2, float y3);

// Starts kpost on rows [y0, y1) (loads the microcode if another one is resident). Asynchronous:
// k64_post_wait() before reading dst or starting another RSP task.
void k64_post_run(const k64_post_t *p, u32 y0, u32 y1);
void k64_post_wait(void);
// The same rows on the CPU, bit-exact.
void k64_post_cpu(const k64_post_t *p, u32 y0, u32 y1);

// RDP helpers for bloom (emitted to the RDP stream; k64_rdp_wait_idle before the RSP reads the
// result; both attach their target, re-attach yours after):
//   down4: dst (w/4 x h/4) = src (w x h) averaged on its 2 x 2 middle texels per 4 x 4 block
//   up4:   dst (4w x 4h) = src (w x h) bilinear
void k64_post_down4(u16 *dst, const u16 *src, u32 w, u32 h);
void k64_post_up4(u16 *dst, const u16 *src, u32 w, u32 h);
