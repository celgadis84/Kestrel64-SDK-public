// kestrel64-sdk — open city / GTA-like worlds: static boxes (buildings, walls, kerbs, props)
// bucketed in a uniform x/z sector grid over a flat ground plane. Cheap enough for hundreds of
// buildings and many moving actors: a box test is a handful of compares, against a triangle mesh
// a building would be 10-12 triangles. Moving actors (cars, people) go in k64/col/hash.h.
//
// The grid is built at load time into a buffer the game provides; boxes stay referenced.
// Outside the grid only the ground plane exists.
#pragma once
#include "core.h"

typedef struct {
  const k64_aabb_t *boxes;
  u16 nbox;
  u16 gw, gd;                    // grid cells along x, z
  float cell, inv_cell;
  k64_aabb_t bounds;             // of all boxes (grid origin = bounds.lo)
  float ground_y;
  // in the build buffer
  u16 *cell_start;               // gw * gd + 1 offsets into cell_boxes
  u16 *cell_boxes;
  u16 *stamp;                    // per box, visit marks
  u16 tick;
} k64_city_t;

#define K64_CITY_GROUND 0xFFFFu  // hit id of the ground plane

// Bytes the build buffer needs.
u32 k64_city_mem_size(const k64_aabb_t *boxes, u16 nbox, float cell);
// False when mem is too small or there are more than 65535 box-cell references.
bool k64_city_build(k64_city_t *c, const k64_aabb_t *boxes, u16 nbox, float cell, float ground_y, void *mem,
                    u32 mem_size);
// Unique boxes overlapping box; returns the count (at most max).
u32 k64_city_query(k64_city_t *c, const k64_aabb_t *box, u16 *out, u32 max);
// Nearest box face or the ground along from -> to (grid walk). id = box or K64_CITY_GROUND.
bool k64_city_ray(k64_city_t *c, k64_vec3_t from, k64_vec3_t to, k64_col_hit_t *hit);
// Pushes a sphere out of the boxes (not the ground). *push = total displacement.
bool k64_city_sphere_push(void *city, k64_vec3_t center, float radius, k64_vec3_t *push);
// Adapters: camera kit (k64_cam_ray_fn) and vehicle kit (k64_veh_ray_fn), user = the city.
bool k64_city_cam_ray(void *city, k64_vec3_t from, k64_vec3_t to, float *t);
bool k64_city_hit_ray(void *city, k64_vec3_t from, k64_vec3_t to, k64_col_hit_t *hit);
