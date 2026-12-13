// kestrel64-sdk — 2D impulse rigid-body physics: circles and convex polygons (<= 8 vertices),
// static ground, friction, restitution, warm-started sequential impulses, sleeping islands.
//
// Convention: x right, y UP, units = metres (gravity -9.81), angles in radians, counter-clockwise
// positive. Draw with screen_y = origin - y * scale. Float only, no allocation: the caller owns the
// memory of the world (bodies, contacts, sweep list), see k64_b2_init. A body is addressed by its
// index (0..max_bodies-1, returned by the add functions); indices stay valid until removed.
//
// Model: one step = broadphase (sort and sweep on x, insertion sort, near O(n) as bodies move
// little), narrowphase (circle-circle, circle-polygon, polygon-polygon SAT + clipping, up to two
// contact points per pair), semi-implicit Euler, N solver iterations with accumulated impulses
// (friction first, then normal), Baumgarte position correction with slop, restitution above a
// speed threshold. Contacts are matched to last step's by (pair, feature id) to warm start.
// A resting island (bodies linked by contacts) falls asleep after `sleep_time` below the speed
// limits and wakes when an awake body touches it, or on k64_b2_wake.
//
// Limits: no continuous collision (a body moving more than its own size in one step can tunnel;
// `max_speed` clamps it, keep thin statics >= 0.3 m); no joints; one global gravity; a pile
// taller than ~10 boxes needs more iterations; polygons must be convex.
#pragma once
#include "../fmath.h"

#define K64_B2_MAX_VERTS 8

typedef struct { float x, y; } k64_b2v_t;

enum {
  K64_B2_CIRCLE = 0,
  K64_B2_POLY,
};

typedef struct {
  u8 shape;                      // K64_B2_*
  u8 active;                     // slot in use
  u8 asleep;                     // sleeping (velocity zero, not simulated)
  u8 n;                          // polygon vertex count
  float x, y, angle;             // centre of mass, rotation
  float vx, vy, w;               // linear and angular velocity (w rad/s)
  float fx, fy;                  // force accumulator (N), cleared every step
  float inv_m, inv_i;            // inverse mass / inertia, 0 = static
  float friction, restitution;   // surface material (pair: sqrt(fa*fb), max(ea, eb))
  float radius;                  // circle radius
  u16 layers;                    // bodies collide when (a.layers & b.layers) != 0; default 0xFFFF
  u16 uf;                        // island scratch
  float sleep_t, isl_t;          // seconds spent below the sleep limits (own / island minimum)
  float cs, sn;                  // cos / sin of angle
  float minx, miny, maxx, maxy;  // world AABB
  void *user;                    // free for the game
  k64_b2v_t lv[K64_B2_MAX_VERTS], ln[K64_B2_MAX_VERTS];   // local vertices (CCW, around the centre), edge normals
  k64_b2v_t wv[K64_B2_MAX_VERTS], wn[K64_B2_MAX_VERTS];   // world vertices / outward edge normals
} k64_b2body_t;

typedef struct {
  float x, y;                    // world point
  float depth;                   // penetration (> 0)
  float jn, jt;                  // accumulated normal / friction impulse (last solve)
  float rax, ray, rbx, rby;      // point relative to the two centres
  float mn, mt, bias;            // solver scratch
  u16 id;                        // feature id (warm start matching)
} k64_b2cpt_t;

typedef struct {
  u16 a, b;                      // body indices, a < b
  u8 n;                          // points (1 or 2)
  u8 is_new;                     // not present in the previous step
  float nx, ny;                  // unit normal pointing from a to b
  float friction, restitution;
  k64_b2cpt_t p[2];
} k64_b2contact_t;

struct k64_b2world;
// Called once per contact manifold at the end of a step (jn of the points = how hard the hit was).
typedef void (*k64_b2_contact_fn)(struct k64_b2world *w, const k64_b2contact_t *c, void *ctx);

typedef struct k64_b2world {
  float gx, gy;                  // gravity (default 0, -9.81)
  float lin_damp, ang_damp;      // velocity damping per second (default 0)
  float max_speed;               // linear speed clamp, m/s (default 40)
  float baumgarte, slop;         // position correction factor (0.2) and allowed overlap (0.005 m)
  float rest_threshold;          // approach speed above which restitution applies (1 m/s)
  float sleep_lin, sleep_ang;    // speed limits for sleeping (0.1 m/s, 0.1 rad/s)
  float sleep_time;              // seconds below the limits before sleeping (0.5); huge = never
  int iterations;                // solver iterations (default 8)
  k64_b2body_t *bodies;
  u16 max_bodies, nbodies;       // capacity; slots in use (high-water mark)
  u16 *sweep;                    // max_bodies entries: bodies sorted by minx
  u16 nsweep;
  k64_b2contact_t *contacts;     // contacts of this step: ncontacts entries
  k64_b2contact_t *prev;         // last step's (internal)
  u16 max_contacts, ncontacts, nprev;
  u16 hash[256];                 // internal: prev contact lookup
  k64_b2_contact_fn on_contact;
  void *on_contact_ctx;
} k64_b2world_t;

typedef struct {
  float t;                       // fraction along the segment, 0..1
  float x, y, nx, ny;            // hit point and surface normal (facing the ray)
  int body;                      // body index
} k64_b2hit_t;

// Sets up a world on caller memory: `bodies` (max_bodies), `sweep` (max_bodies u16) and `contacts`
// (2 * max_contacts entries: current and previous step). Fills in the default parameters above.
void k64_b2_init(k64_b2world_t *w, k64_b2body_t *bodies, u16 max_bodies, u16 *sweep, k64_b2contact_t *contacts,
                 u16 max_contacts);
// Removes every body and contact (parameters are kept).
void k64_b2_clear(k64_b2world_t *w);

// Add a circle (density 0 = static). Returns the body index or -1 when the world is full.
int k64_b2_add_circle(k64_b2world_t *w, float x, float y, float radius, float density);
// Add a box of half extents (hw, hh) rotated by `angle` (density 0 = static).
int k64_b2_add_box(k64_b2world_t *w, float x, float y, float hw, float hh, float angle, float density);
// Add a convex polygon from `n` (3..8) world-oriented vertices given relative to (x, y), rotated by
// `angle`. Either winding is accepted; the body is recentred on its centroid (density 0 = static).
int k64_b2_add_poly(k64_b2world_t *w, float x, float y, float angle, const k64_b2v_t *v, int n, float density);
// Add a static thick segment (a thin box from (x0, y0) to (x1, y1)), e.g. a ramp or a floor.
int k64_b2_add_segment(k64_b2world_t *w, float x0, float y0, float x1, float y1, float thickness);
// Removes a body (wakes everything, since supports may vanish).
void k64_b2_remove(k64_b2world_t *w, int body);
// Wakes a body (call after changing its pose, velocity or forces by hand).
void k64_b2_wake(k64_b2world_t *w, int body);
// Moves a body to a pose and recomputes its cached geometry (wakes it).
void k64_b2_set_pose(k64_b2world_t *w, int body, float x, float y, float angle);
// Pointer to a body (for velocity, material, user data...); NULL for a bad index.
K64_INLINE k64_b2body_t *k64_b2_body(k64_b2world_t *w, int i) { return &w->bodies[i]; }
// Sets the surface material of a body.
K64_INLINE void k64_b2_set_material(k64_b2world_t *w, int i, float friction, float restitution) {
  w->bodies[i].friction = friction;
  w->bodies[i].restitution = restitution;
}
// Adds a force (N, through the centre) for the next step only; wakes the body.
void k64_b2_apply_force(k64_b2world_t *w, int body, float fx, float fy);
// Adds an impulse at a world point (vx += J / m ...); wakes the body.
void k64_b2_apply_impulse(k64_b2world_t *w, int body, float jx, float jy, float px, float py);

// Advances the world by dt seconds (use a fixed dt, e.g. 1/60; larger steps tunnel).
void k64_b2_step(k64_b2world_t *w, float dt);

// Segment (x0, y0) -> (x1, y1) against every body: nearest hit.
bool k64_b2_raycast(const k64_b2world_t *w, float x0, float y0, float x1, float y1, k64_b2hit_t *hit);
// Bodies containing the point: fills `out` (up to max), returns the count.
int k64_b2_query_point(const k64_b2world_t *w, float x, float y, u16 *out, int max);
// Bodies whose AABB overlaps the box: fills `out` (up to max), returns the count.
int k64_b2_query_aabb(const k64_b2world_t *w, float x0, float y0, float x1, float y1, u16 *out, int max);
