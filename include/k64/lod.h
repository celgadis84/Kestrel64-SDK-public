// kestrel64-sdk — level of detail selection by projected size.
//
//   static const k64_lod_t car_lod = { 4, { 40.f, 16.f, 6.f }, 0.15f, 1.f };
//   float px = k64_lod_px(&viewproj, centre, radius, H);   // radius of the sphere on screen, pixels
//   obj->lod = k64_lod_pick(&car_lod, obj->lod, px);        // keep the level per object
//
// The level is chosen by the size the object covers on screen, not by its distance, so the same
// table works for any field of view, resolution and object size. Level i is used while the
// projected radius stays at or above px[i]; below the last threshold the coarsest level (n - 1)
// is used. `hyst` is a dead band (fraction of the threshold) that an object must cross before
// switching again, so objects sitting at a threshold do not flicker between two levels. `scale`
// multiplies every projected size: below 1 trades detail for speed globally (e.g. when the frame
// time goes over budget), above 1 the other way.
//
// Meshes for the levels come from the baker for models (`k64bake.py model --lods`, drawn with
// k64_model_draw_lod) or are built by the game for procedural geometry.
#pragma once
#include "hw.h"
#include "fmath.h"

#define K64_LOD_MAX 8

typedef struct {
  u32 n;                          // levels, 1..K64_LOD_MAX (0 = full detail only)
  float px[K64_LOD_MAX - 1];      // per level 0..n-2: smallest projected radius it is kept for
  float hyst;                     // dead band, fraction of the threshold (0.1-0.2 is typical)
  float scale;                    // global detail factor (1 = as tabled, 0 is taken as 1)
} k64_lod_t;

// Projected radius in pixels of the sphere (centre c, radius r) in the space `vp` maps from
// (column-major view-projection, or view-projection x model), for a viewport `screen_h` pixels
// high. Assumes no scale in the view part; a sphere reaching the eye plane returns a huge value.
K64_INLINE float k64_lod_px(const k64_mat4_t *vp, k64_vec3_t c, float r, float screen_h) {
  float w = vp->m[0][3] * c.x + vp->m[1][3] * c.y + vp->m[2][3] * c.z + vp->m[3][3];
  float sy = k64_sqrtf(vp->m[0][1] * vp->m[0][1] + vp->m[1][1] * vp->m[1][1] + vp->m[2][1] * vp->m[2][1]);
  if (w <= r) return 1e9f;
  return r * sy * 0.5f * screen_h / w;
}

// Level for projected radius `px`, given the level `cur` the object had last frame (any value
// for a new object: out-of-range levels are clamped). Returns 0..n-1.
K64_INLINE u32 k64_lod_pick(const k64_lod_t *t, u32 cur, float px) {
  if (t->n <= 1) return 0;
  if (t->scale > 0.f) px *= t->scale;
  u32 last = t->n - 1, lvl = 0;
  while (lvl < last && px < t->px[lvl]) lvl++;
  if (cur > last) return lvl;
  if (lvl > cur)        // coarser: only once clearly below the threshold
    while (lvl > cur && px >= t->px[lvl - 1] * (1.f - t->hyst)) lvl--;
  else if (lvl < cur)   // finer: only once clearly above it
    while (lvl < cur && px < t->px[lvl] * (1.f + t->hyst)) lvl++;
  return lvl;
}
