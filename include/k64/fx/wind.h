// kestrel64-sdk — fx kit: wind.
//
// One wind state (direction, speed, gusts) drives three effects:
//   * wind lines: thin translucent ribbons (alpha blend: additive overflows over a bright sky)
//     near the ground in a box around the eye, travelling with the wind, some
//     of them curling once into a loop (the stylised "breeze" streaks). Paths are analytic (no
//     history): each line is a moving window over a curve, rebuilt on the CPU every frame and
//     drawn as camera-facing quads with alpha fading towards the tail and at both ends of life.
//   * bending: k64_wind_push gives the lean at a point (gusts travel along the wind as a wave),
//     k64_wind_bend applies it to a vertex copy (grass, bushes, sails, masts): offset grows with
//     the square of the height above the root.
//   * flags: k64_wind_flag ripples a cloth strip (local x = distance from the pole, ripple in z)
//     and refreshes its normals.
//
//   k64_wind_t wind;
//   k64_wind_init(&wind, 256.f, 24, seed);              // unit, max lines
//   wind.dir = (k64_vec3_t){ 1, 0, 0 }; wind.speed = 6.f;
//   ...per frame, after k64_kgfx_wait: k64_wind_update(&wind, dt, eye);
//   k64_wind_bend(grass_now, grass, nv, k64_wind_push(&wind, root), 0, h_units);
//   ...in the list, world matrix loaded (metres x unit): k64_wind_draw(&l, &wind);
#pragma once
#include "../hw.h"
#include "../fmath.h"
#include "../kgfx.h"
#include "../mat.h"
#include "toon.h"   // k64_kgfx_unpack_normal

typedef struct {
  k64_vec3_t o;               // start of the path (metres)
  float age, life;            // seconds
  float len;                  // trail length in seconds of travel
  float curl_at, curl_r;      // loop: path time where it starts (< 0: none), radius (m)
  float spd;                  // m/s along the path (speed at spawn)
  float wob;                  // phase of the side wobble
} k64_wind_line_t;

typedef struct {
  k64_vec3_t dir;             // horizontal, unit (set by the game; normalised by update)
  float speed;                // m/s
  float gust_amp;             // 0..1: how much gusts add (default 0.5)
  float gust;                 // current gust factor (1 = mean), read-only
  float t;
  u32 rng;
  // lines
  float unit, box;            // box: half size around the eye (m, default 18)
  float alpha;                // line brightness 0..1 (default 0.55; 0 = no lines)
  u32 cap;
  k64_wind_line_t *line;
  k64_vtx_t *vtx;
  u32 nq;
  k64_mat_t mat;
} k64_wind_t;

// Defaults: dir +X, speed 4 m/s, gust_amp 0.5, box 18 m, alpha 0.55. unit: model units per metre;
// max_lines is capped at 128 (memory from K64_ZONE_HEAP / K64_ZONE_TEX); seed 0 picks a default.
void k64_wind_init(k64_wind_t *w, float unit, u32 max_lines, u32 seed);
// Advances gusts and lines, builds the line quads facing `eye` (metres).
void k64_wind_update(k64_wind_t *w, float dt, k64_vec3_t eye);
// Wind lines (current matrix: world, metres x unit). Binds its own material.
void k64_wind_draw(k64_kgfx_list_t *l, const k64_wind_t *w);
// Lean at world point `p` (metres): horizontal offset per unit of height (0 .. ~0.6).
k64_vec3_t k64_wind_push(const k64_wind_t *w, k64_vec3_t p);
// Copies `nv` vertices bending them by `push` (k64_wind_push, in the vertices' frame): a vertex
// at height h above `root_y` moves by push * h^2 / height (units), and drops to keep its length
// roughly. Write `dst` back before drawing.
void k64_wind_bend(k64_vtx_t *dst, const k64_vtx_t *src, u32 nv, k64_vec3_t push, s16 root_y, float height);
// Copies a flag strip: local x >= 0 from the pole (`len` units long), ripple along z of up to
// `amp` units at the free end, scaled by the wind speed; normals follow the ripple.
void k64_wind_flag(k64_vtx_t *dst, const k64_vtx_t *src, u32 nv, const k64_wind_t *w, float len, float amp,
                   float phase);
