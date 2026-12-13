// kestrel64-sdk — fx kit: particles drawn as glow sprites (docs/PART.md).
//
// A ring of point particles (the oldest is recycled when full) with two motions picked by
// sprite: K64_GLOW_STAR is ballistic (sparks, debris: gravity, no drag), any other sprite is
// smoke (dust, steam, puffs: velocity damped, slow rise, size grows with age). Each frame the
// live ones are appended to a glow batch (k64/fx/glow.h): stars keep their colour and fade
// their alpha with the remaining life; smoke is tinted by the scene light `lum` and fades
// from `smoke_a` (or `lit_a` for K64_PART_LIT: fire, muzzle flash, self-lit).
//
//   static k64_part_t buf[128];  k64_part_pool_t parts;
//   k64_part_init(&parts, buf, 128);
//   k64_part_add(&parts, pos, vel, 0.4f, 0.05f, 0xFFD080FF, K64_GLOW_STAR, 0);   // a spark
//   ...per frame: k64_part_update(&parts, dt);
//   k64_glow_batch_clear(&glows);
//   k64_part_glows(&parts, &glows, &glow, 0.3f + 0.7f * sky.day);
//   ...then the batch's other glows, then k64_glow_draw.
#pragma once
#include "glow.h"

enum {
  K64_PART_LIT = 1,     // self-lit: ignores lum, fades from lit_a
};

typedef struct {
  k64_vec3_t p, v;
  float age, life, size;
  u32 rgba;             // star: alpha is the start alpha; smoke: alpha unused
  u8 sprite, flags;
} k64_part_t;

typedef struct {
  k64_part_t *p;
  u32 cap, next;
  float gravity;        // stars, m/s2 down (9.8)
  float drag, rise;     // smoke: velocity damping per second (1.5), upward drift m/s2 (0.8)
  float grow;           // smoke: size x (1 + grow x age) (1.5)
  float smoke_a, lit_a; // smoke start alpha: lit by the scene (0.45), K64_PART_LIT (0.8)
} k64_part_pool_t;

// Uses `buf` (cap entries, caller owned) as the ring and sets the tuning defaults shown above;
// starts empty.
void k64_part_init(k64_part_pool_t *s, k64_part_t *buf, u32 cap);
// Kills every particle (age = life = 0); the tuning is kept.
K64_INLINE void k64_part_clear(k64_part_pool_t *s) {
  for (u32 i = 0; i < s->cap; i++) s->p[i].age = s->p[i].life = 0.f;
}
// Starts a particle in the next slot (overwrites the oldest when the ring is full).
k64_part_t *k64_part_add(k64_part_pool_t *s, k64_vec3_t p, k64_vec3_t v, float life, float size, u32 rgba, u32 sprite,
                         u32 flags);
void k64_part_update(k64_part_pool_t *s, float dt);
// Appends the live particles to the batch, in ring order. Returns how many.
u32 k64_part_glows(const k64_part_pool_t *s, k64_glow_batch_t *b, const k64_glow_t *g, float lum);
u32 k64_part_live(const k64_part_pool_t *s);
