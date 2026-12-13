// kestrel64-sdk — collision kits, shared part: shapes and the primitive tests every kit is
// built from. Each kit (k64/col/tile2d.h, mesh.h, ...) is its own module for one gameplay
// style; include only the ones a game uses (k64/collision.h pulls in all of them).
//
// Conventions: 3D right-handed, y up, world units ~1 m. Segments are (from, to) with hit
// fractions t in 0..1. Float, CPU only, no allocation.
#pragma once
#include "../fmath.h"

typedef struct { k64_vec3_t lo, hi; } k64_aabb_t;

typedef struct {
  float t;                       // fraction along the segment / sweep, 0..1
  k64_vec3_t pos, normal;        // contact point, surface normal (unit, facing the mover)
  u32 id;                        // kit specific: triangle, box, tile index
} k64_col_hit_t;

// True when the boxes overlap or touch (inclusive on every axis).
K64_INLINE bool k64_aabb_overlap(const k64_aabb_t *a, const k64_aabb_t *b) {
  return a->lo.x <= b->hi.x && a->hi.x >= b->lo.x && a->lo.y <= b->hi.y && a->hi.y >= b->lo.y &&
         a->lo.z <= b->hi.z && a->hi.z >= b->lo.z;
}
// True when p is inside the box or on its surface.
K64_INLINE bool k64_aabb_contains(const k64_aabb_t *a, k64_vec3_t p) {
  return p.x >= a->lo.x && p.x <= a->hi.x && p.y >= a->lo.y && p.y <= a->hi.y && p.z >= a->lo.z && p.z <= a->hi.z;
}
// Smallest box holding a and b.
k64_aabb_t k64_aabb_union(const k64_aabb_t *a, const k64_aabb_t *b);
// Box of a triangle, grown by r on every side.
k64_aabb_t k64_aabb_tri(k64_vec3_t a, k64_vec3_t b, k64_vec3_t c, float r);

// Segment from -> to against a box: entry fraction and face normal. Starting inside is no hit.
bool k64_col_seg_aabb(k64_vec3_t from, k64_vec3_t to, const k64_aabb_t *b, float *t, k64_vec3_t *normal);
// Segment against a triangle (both sides): fraction; Moller-Trumbore.
bool k64_col_seg_tri(k64_vec3_t from, k64_vec3_t to, k64_vec3_t a, k64_vec3_t b, k64_vec3_t c, float *t);
// Segment against a sphere: entry fraction. Starting inside is no hit.
bool k64_col_seg_sphere(k64_vec3_t from, k64_vec3_t to, k64_vec3_t center, float r, float *t);
// Closest point to p on triangle abc (Ericson, Real-Time Collision Detection 5.1.5).
k64_vec3_t k64_col_closest_tri(k64_vec3_t p, k64_vec3_t a, k64_vec3_t b, k64_vec3_t c);
// Closest point to p on box b (p itself when inside).
k64_vec3_t k64_col_closest_aabb(k64_vec3_t p, const k64_aabb_t *b);
// Sphere against sphere / box: on overlap, *push moves the first sphere out (along the
// separation, length = penetration).
bool k64_col_sphere_sphere(k64_vec3_t c0, float r0, k64_vec3_t c1, float r1, k64_vec3_t *push);
bool k64_col_sphere_aabb(k64_vec3_t c, float r, const k64_aabb_t *b, k64_vec3_t *push);
// Removes the part of v going into a surface with normal n (slide along it).
K64_INLINE k64_vec3_t k64_col_slide(k64_vec3_t v, k64_vec3_t n) {
  float d = k64_vec3_dot(v, n);
  return d < 0.f ? k64_vec3_sub(v, k64_vec3_scale(n, d)) : v;
}
