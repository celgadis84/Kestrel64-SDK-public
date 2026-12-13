// kestrel64-sdk — 3D character vs static mesh (FPS / TPS / 3D platformer).
//
// The level is a triangle soup (world units ~1 m, y up) bucketed in a uniform grid over x/z,
// built at load time into a buffer the game provides (k64bake can emit it offline later).
// Triangles are one-sided: their winding (counter-clockwise seen from the front) gives the
// solid side, and the back is ignored, so thin walls and floors are fine.
//
// The character is an upright capsule given by its feet position: spheres of `radius` stacked
// from the feet to `height`. A move is split in sub-steps of half the radius and each one pushes
// the spheres out of the triangles they touch:
//   - walkable contacts (normal.y >= slope_cos) lift the character straight up (no sliding down
//     slopes while standing);
//   - edges and near-vertical walls under `step` above the feet are climbed (stairs, kerbs);
//   - other walls push sideways only (steep slopes cannot be climbed), ceilings push down.
// When it was on the ground and the move does not go up, the feet are snapped down up to `snap`
// (walking down stairs and slopes without hopping).
//
// Kinematic bodies (moving / turning platforms, doors, lifts): small meshes built in their own
// local space, placed by the game every tick with a position + yaw, attached to the level mesh
// (k64_colmesh_attach). k64_colmesh_move carries a mover standing on one by the body's motion
// since the last tick (translation + turn about y), then moves it against the level and pushes it
// out of every body; k64_colmesh_ray sees them too. Crumbling / vanishing platforms: clear `on`.
// One-way floors need nothing: triangles are one-sided, so a capsule rises through a floor from
// below and lands on it from above.
#pragma once
#include "core.h"

struct k64_colmesh;

typedef struct {
  struct k64_colmesh *mesh;      // built in local space (no bodies of its own)
  k64_vec3_t pos;                // placement now: world = pos + rotate_y(yaw) * local
  float yaw;
  k64_vec3_t prev_pos;           // placement on the previous tick (k64_colkin_set keeps it)
  float prev_yaw;
  bool on;                       // collides (false: gone)
} k64_colkin_t;

typedef struct k64_colmesh {
  const k64_vec3_t *verts;
  const u16 *idx;                // 3 per triangle
  u16 ntri;
  u16 gw, gd;                    // grid cells along x, z
  float cell, inv_cell;
  k64_aabb_t bounds;
  // in the build buffer
  k64_vec3_t *normals;           // per triangle, unit (zero for degenerate triangles)
  u16 *cell_start;               // gw * gd + 1 offsets into cell_tris
  u16 *cell_tris;
  u16 *stamp;                    // per triangle, visit marks for queries
  // Per triangle bounds quantised to u16 over `bounds` (lo x y z, hi x y z; q = (v - bounds.lo) *
  // qscale, lo rounded down and hi up with a unit of margin): the cheap integer reject before a
  // triangle's vertices are touched. NULL when the build buffer had no room for them (slow path).
  const u16 *tbox;
  float qscale;
  u16 tick;
  k64_colkin_t *kin;             // attached kinematic bodies (k64_colmesh_attach)
  u16 nkin;
} k64_colmesh_t;

typedef struct {
  k64_vec3_t pos;                // feet
  float radius, height;
  float step;                    // highest ledge climbed without jumping
  float snap;                    // ground snap distance going down
  float slope_cos;               // cos of the steepest walkable slope
  s16 ride;                      // kinematic body stood on (index into the attached ones), -1 none
} k64_colmesh_mover_t;

typedef struct {
  bool ground, wall, ceiling;
  k64_vec3_t ground_n, wall_n;   // wall_n is horizontal, pointing away from the wall
  u16 contacts;                  // triangle pushes this move (debug / tuning)
  s16 ride;                      // body stood on after the move, -1 none (also in mover->ride)
  k64_vec3_t carry;              // displacement the ridden body gave this move
  float carry_yaw;               // its turn (add to the character's heading)
} k64_colmesh_result_t;

// Bytes the build buffer needs for this mesh with this cell size (16-byte aligned is fine).
u32 k64_colmesh_mem_size(const k64_vec3_t *verts, const u16 *idx, u16 ntri, float cell);
// Builds the grid into mem. verts / idx stay referenced. False when mem is too small or the
// mesh has more than 65535 triangle-cell references.
bool k64_colmesh_build(k64_colmesh_t *m, const k64_vec3_t *verts, const u16 *idx, u16 ntri, float cell, void *mem,
                       u32 mem_size);
// Attaches n kinematic bodies to the level mesh (array kept referenced; n = 0 detaches).
void k64_colmesh_attach(k64_colmesh_t *m, k64_colkin_t *kin, u16 n);
// A body from its local-space mesh, placed at pos / yaw (prev = the same).
void k64_colkin_init(k64_colkin_t *k, k64_colmesh_t *local, k64_vec3_t pos, float yaw);
// New placement for this tick (the old one becomes prev). Call once per tick, before moving.
void k64_colkin_set(k64_colkin_t *k, k64_vec3_t pos, float yaw);
// Local <-> world for a body's current placement.
k64_vec3_t k64_colkin_to_world(const k64_colkin_t *k, k64_vec3_t local);
k64_vec3_t k64_colkin_to_local(const k64_colkin_t *k, k64_vec3_t world);
// Unique triangles whose bounds overlap box; returns the count (at most max). Level mesh only.
u32 k64_colmesh_query(k64_colmesh_t *m, const k64_aabb_t *box, u16 *out, u32 max);
// Nearest front-facing triangle along from -> to (grid walk). hit->normal faces the ray.
bool k64_colmesh_ray(k64_colmesh_t *m, k64_vec3_t from, k64_vec3_t to, k64_col_hit_t *hit);
// Swept sphere (projectiles, camera booms, thick rays): the sphere of radius r moves its centre
// from -> to; returns the first front-facing contact over the level and the attached bodies (at
// their current placement). hit->t = fraction of the centre's travel (0 = already touching and
// moving into the surface), hit->pos = contact point on the surface, hit->normal = surface normal
// facing the sphere (centre at the hit = from + (to - from) * t), hit->id = triangle, plus
// (body + 1) << 16 for a kinematic body. Exact against faces, edges and corners (no tunnelling
// at any speed: it is a continuous test, not sub-steps); one-sided like the rest of the kit. Cost
// grows with the cells of the swept box, so keep sweeps to a few metres per call where possible.
bool k64_colmesh_sweep_sphere(k64_colmesh_t *m, k64_vec3_t from, k64_vec3_t to, float r, k64_col_hit_t *hit);
// Same, with the camera kit's ray callback signature (user = the k64_colmesh_t).
bool k64_colmesh_cam_ray(void *mesh, k64_vec3_t from, k64_vec3_t to, float *t);
// Same for a swept sphere (k64/cam/spring.h, k64_cam_sweep_fn): hit fraction of the centre travel.
bool k64_colmesh_cam_sweep(void *mesh, k64_vec3_t from, k64_vec3_t to, float radius, float *t);
// Vehicle kit callbacks (k64/veh/core.h), user = the k64_colmesh_t.
bool k64_colmesh_hit_ray(void *mesh, k64_vec3_t from, k64_vec3_t to, k64_col_hit_t *hit);
// Pushes a sphere out of the non walkable triangles (walls, kerb faces, ceilings; floors with
// normal.y > 0.7 are left to the wheels). *push = total displacement.
bool k64_colmesh_sphere_push(void *mesh, k64_vec3_t center, float radius, k64_vec3_t *push);

// Defaults: step 0.3, snap 0.35, 46 degree walkable slopes.
void k64_colmesh_mover_init(k64_colmesh_mover_t *mv, k64_vec3_t feet, float radius, float height);
// Moves the capsule by delta. was_ground: the previous result's ground (enables the snap).
void k64_colmesh_move(k64_colmesh_t *m, k64_colmesh_mover_t *mv, k64_vec3_t delta, bool was_ground,
                      k64_colmesh_result_t *res);
