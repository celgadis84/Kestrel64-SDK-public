// kestrel64-sdk — fx kit: ribbons (docs/RIBBON.md).
//
// A ribbon is the recent path of a moving point (tail light, sword tip, missile, spark) drawn as
// a camera-facing strip that narrows and fades towards its old end: light streaks, sword
// swooshes, smoke trails. Each emitter keeps a short history of points (k64_ribbon_t); a batch
// turns any number of them into quads every frame, facing the eye, with the soft blob of
// k64/fx/decal.h across the width.
//
//   k64_ribbon_t tail;  k64_ribbon_batch_t rb;
//   k64_ribbon_init(&tail, 0.4f, 0.25f);                   // 0.4 s long, a point every 0.25 m
//   k64_ribbon_batch_init(&rb, 256, UNIT, true);           // additive
//   ...per frame: k64_ribbon_push(&tail, light_pos, dt);
//   k64_ribbon_batch_begin(&rb, eye);
//   k64_ribbon_batch_add(&rb, &tail, 0.15f, 0xFF2010C0);
//   ...in the list, world matrix loaded, fog off: k64_ribbon_batch_draw(&l, &rb);
#pragma once
#include "../hw.h"
#include "../fmath.h"
#include "../geo.h"
#include "../mat.h"

#define K64_RIBBON_N 24

typedef struct {
  k64_vec3_t p[K64_RIBBON_N];  // ring of points, p[head] newest
  float age[K64_RIBBON_N];
  u32 head, n;
  float life;                  // seconds a point lasts
  float step;                  // metres between kept points (the newest one follows the emitter)
} k64_ribbon_t;

typedef struct {
  k64_geo_t g;
  k64_mat_t mat;
  k64_vec3_t eye;
} k64_ribbon_batch_t;

// Empty ribbon: points last `life` seconds, a new one is kept every `step` metres.
void k64_ribbon_init(k64_ribbon_t *r, float life, float step);
// Drops every point (the ribbon disappears at once).
K64_INLINE void k64_ribbon_clear(k64_ribbon_t *r) { r->n = 0; }
// Ages the points (drops the expired ones) and moves the ribbon's tip to `p`, starting a new
// point once the tip is `step` from the last kept one.
void k64_ribbon_push(k64_ribbon_t *r, k64_vec3_t p, float dt);
// Ages without adding (the emitter stopped): the ribbon shrinks away.
void k64_ribbon_age(k64_ribbon_t *r, float dt);

// `cap` quads (<= 4096, vertices from K64_ZONE_HEAP), `add`: additive (lights) or alpha blended
// (smoke). Texture = the decal blob.
void k64_ribbon_batch_init(k64_ribbon_batch_t *b, u32 cap, float unit, bool add);
K64_INLINE void k64_ribbon_batch_begin(k64_ribbon_batch_t *b, k64_vec3_t eye) { b->g.nq = 0; b->g.full = false; b->eye = eye; }
// Appends a ribbon: full width `w` (metres) and colour at the tip, narrowing to 30 % and alpha 0
// at the old end.
void k64_ribbon_batch_add(k64_ribbon_batch_t *b, const k64_ribbon_t *r, float w, u32 rgba);
void k64_ribbon_batch_draw(k64_kgfx_list_t *l, k64_ribbon_batch_t *b);
