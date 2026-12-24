// kestrel64-sdk — 3D rigid-body "props" physics: spheres and oriented boxes against a static
// triangle mesh (k64/col/mesh.h, kinematic bodies included) and against each other; warm-started
// sequential impulses with friction, sleeping islands. Verlet ropes / cloth live in verlet.h.
//
// Convention: right-handed, y UP, metres (gravity -9.81), radians, quaternion orientation. Float
// only, no allocation: the caller owns the memory of the world (bodies, contacts, sweep list), see
// k64_b3_init. A body is addressed by its index (0..max_bodies-1, returned by the add functions);
// indices stay valid until removed. Use a fixed dt (1/60).
//
// Model: one step = kinematic wake-up -> broadphase (sort and sweep on x, insertion sort) ->
// narrowphase -> semi-implicit Euler for velocities -> N solver iterations (friction with two
// tangents on a circular cone first, then normal; accumulated impulses) -> pose integration ->
// sleeping islands -> callbacks.
//   - sphere / sphere, sphere / box (closest point on the box), box / box: SAT on the 15 axes
//     (face axes win over edge axes by a small bias) + Sutherland-Hodgman clipping of the incident
//     face against the reference face, reduced to the 4 best points; an edge / edge case gives one.
//   - sphere / mesh: closest point on each candidate triangle (one-sided, like col/mesh), contacts
//     of almost parallel normals merged (seams between coplanar triangles produce no ghost
//     bumps), at most 3 per sphere and surface.
//   - box / mesh: box corners against the triangle planes (inside the triangle prism, merged per
//     corner by normal), plus triangle vertices that poke inside the box (normal = the box face
//     of least penetration). Edge / edge (box edge x triangle edge, one contact each) only when
//     `mesh_edges` is on: without it a mesh edge that slices a box face without a vertex inside
//     it is not seen (keep ridges coarser than the boxes, or use a sphere).
//   - contacts are speculative up to `margin` (a gap closes at most gap/dt per step), position
//     error is fixed by Baumgarte with `slop` and a speed cap, restitution above `rest_threshold`.
//   - warm starting: contacts are matched with last step's by (pair, feature id); box / box
//     points are matched by position (within 5 cm).
//   - kinematic bodies (k64_colmesh_attach) are moving static geometry: their triangles are
//     gathered each step in world space and the contact carries the surface velocity (translation
//     + turn about y from the body's pos / prev_pos / yaw / prev_yaw, so call k64_colkin_set once
//     per tick before k64_b3_step). Sleeping props near a moving kinematic body are woken.
//
// Limits: no continuous collision (a body moving more than about its size per step can tunnel:
// `max_speed` clamps linear speed, keep radii / half extents >= 0.2 m and statics thick or
// one-sided); no joints (use verlet.h); no gyroscopic term (fast spinning thin boxes precess a
// little differently); a pile taller than ~6 boxes needs more `iterations`; at most 48 triangles
// per body and surface per step; contacts beyond `max_contacts` are dropped (512 are warm
// started at most); a body whose centre is behind a one-sided triangle ignores it.
#pragma once
#include "../fmath.h"
#include "../col/mesh.h"

#define K64_B3_STATIC 0xFFFFu          // contact side "a" for level / kinematic geometry

enum {
  K64_B3_SPHERE = 0,
  K64_B3_BOX,
  K64_B3_CAPSULE,                // segment along the body's local Y (half.y = half length of the segment) + radius
};

typedef struct {
  u8 shape;                      // K64_B3_*
  u8 active;                     // slot in use
  u8 asleep;                     // sleeping (velocity zero, not simulated)
  u8 quiet;                      // internal: pose within a few mm / ~0.6 deg of p_ref / q_ref (contacts are reused)
  u8 ccd;                        // continuous collision against the level mesh (see k64_b3_set_ccd)
  u8 nomesh;                     // no contacts with the level mesh (a driven proxy body, see k64_b3_set_nomesh)
  k64_vec3_t p;                  // centre of mass
  k64_quat_t q;                  // orientation (unit)
  k64_vec3_t v, w;               // linear (m/s) and angular (rad/s, world axes) velocity
  k64_vec3_t f, tq;              // force / torque accumulators (N, N*m), cleared every step
  float inv_m;                   // inverse mass, 0 = static
  k64_vec3_t inv_i;              // inverse inertia tensor, diagonal in body space
  float radius;                  // sphere / capsule radius
  k64_vec3_t half;               // box half extents
  float friction, restitution;   // surface material (pair: sqrt(fa*fb), max(ea, eb))
  u16 layers;                    // bodies collide when (a.layers & b.layers) != 0; default 0xFFFF
  u16 uf;                        // island scratch
  float sleep_t, isl_t;          // seconds spent below the sleep limits (own / island minimum)
  k64_vec3_t ax[3];              // world direction of the 3 body axes (columns of the rotation)
  float iw[6];                   // world inverse inertia xx xy xz yy yz zz
  k64_aabb_t box;                // world AABB (grown by the margin)
  k64_vec3_t p_ref;              // internal: pose the reused contacts were built at
  k64_quat_t q_ref;
  void *user;                    // free for the game
} k64_b3body_t;

typedef struct {
  u16 a, b;                      // body indices; a == K64_B3_STATIC: level geometry. Normal a -> b
  u16 next;                      // internal: hash chain
  u8 is_new;                     // not present in the previous step
  u8 pad;
  u32 id;                        // feature id (warm start matching)
  k64_vec3_t pos;                // world contact point
  k64_vec3_t n;                  // unit normal pointing from a to b
  float depth;                   // penetration (> 0); < 0 = speculative gap
  float friction, restitution;
  k64_vec3_t sv;                 // velocity of the (kinematic) surface on side a
  float jn, jt1, jt2, jtw;       // accumulated normal / friction / torsional (about the normal) impulses (last solve)
  float mw;                      // solver scratch: effective mass of the torsional row
  float bias, m[3], kn[2];       // solver scratch
  k64_vec3_t d[3];               // normal, tangent 1, tangent 2
  k64_vec3_t ra, rb;             // contact point relative to the two centres
  k64_vec3_t twa, twb;           // inverse inertia * normal (torsional row)
  k64_vec3_t wa[3], wb[3];       // inverse inertia * (r x d) per direction
} k64_b3contact_t;

struct k64_b3world;
// Called once per contact point at the end of a step (jn = how hard the hit was).
typedef void (*k64_b3_contact_fn)(struct k64_b3world *w, const k64_b3contact_t *c, void *ctx);

typedef struct k64_b3world {
  k64_vec3_t g;                  // gravity (default 0, -9.81, 0)
  float lin_damp, ang_damp;      // velocity damping per second (default 0.02, 0.2)
  float max_speed, max_ang;      // clamps: 20 m/s, 30 rad/s
  float baumgarte, slop;         // position correction factor (0.2) and allowed overlap (0.005 m)
  float margin;                  // speculative contact distance (0.02 m)
  float rest_threshold;          // approach speed above which restitution applies (1 m/s)
  float sleep_lin, sleep_ang;    // speed limits for sleeping (0.1 m/s, 0.15 rad/s)
  float torsion;                 // torsional friction: patch radius in m (limit = friction * jn * torsion), 0 = off (default 0.03)
  float sleep_time;              // seconds below the limits before sleeping (0.5); huge = never
  float mesh_friction, mesh_restitution;   // material of the level mesh (0.6, 0)
  int iterations;                // solver iterations (default 8)
  u8 mesh_edges;                 // box / mesh: also test box edges against triangle edges (default 0, ~+25% of the mesh query cost)
  k64_colmesh_t *mesh;           // level (NULL: none); its attached kinematic bodies count too
  k64_b3body_t *bodies;
  u16 max_bodies, nbodies;       // capacity; slots in use (high-water mark)
  u16 *sweep;                    // max_bodies entries: bodies sorted by AABB min x
  u16 nsweep;
  k64_b3contact_t *contacts;     // contacts of this step: ncontacts entries
  k64_b3contact_t *prev;         // last step's (internal)
  u16 max_contacts, ncontacts, nprev;
  u16 heads[512];                // internal: prev contact lookup
  float dt;                      // dt of the step in progress
  k64_b3body_t sbody;            // internal: the static side of mesh contacts
  k64_b3_contact_fn on_contact;
  void *on_contact_ctx;
} k64_b3world_t;

typedef struct {
  float t;                       // fraction along the segment, 0..1
  k64_vec3_t pos, normal;        // hit point and surface normal (facing the ray)
  int body;                      // body index, -1 = level mesh
} k64_b3hit_t;

// Sets up a world on caller memory: `bodies` (max_bodies), `sweep` (max_bodies u16) and `contacts`
// (2 * max_contacts entries: current and previous step, max_contacts <= 512). Fills in the default
// parameters above; no mesh yet (set w->mesh).
void k64_b3_init(k64_b3world_t *w, k64_b3body_t *bodies, u16 max_bodies, u16 *sweep, k64_b3contact_t *contacts,
                 u16 max_contacts);
// Removes every body and contact (parameters and mesh are kept).
void k64_b3_clear(k64_b3world_t *w);

// Add a sphere (density 0 = static). Returns the body index or -1 when the world is full.
int k64_b3_add_sphere(k64_b3world_t *w, k64_vec3_t pos, float radius, float density);
// Add a capsule: segment of half length `half_len` along the body's local Y (rotated by q) swept by `radius`
// (density 0 = static; mass = density * volume, inertia of a cylinder + caps approximated as one cylinder).
// Contacts: capsule / sphere and capsule / capsule use the closest points of the segments; capsule / box and
// capsule / level mesh use up to 4 spheres of the capsule's radius spread along the segment (spacing <= radius).
// Against the level mesh each triangle also gets one more sphere at the point of the segment closest to its edges, so a ridge
// thinner than the spacing is seen; capsule / box still misses a box edge that passes between two samples (keep radius >= 0.15 m).
int k64_b3_add_capsule(k64_b3world_t *w, k64_vec3_t pos, float radius, float half_len, k64_quat_t q, float density);
// Continuous collision with the level mesh: each step the body's core sphere (radius = sphere radius, capsule
// radius or the smallest half extent of a box) is swept from p to p + v dt over the mesh (k64_colmesh_sweep_sphere)
// and stopped at the first hit, so a fast body cannot cross a thin wall. Bodies against bodies stay discrete.
K64_INLINE void k64_b3_set_ccd(k64_b3world_t *w, int i, bool on) { w->bodies[i].ccd = on; }
// A body that ignores the level mesh (and its kinematic bodies): for a proxy of a character that is driven from outside.
K64_INLINE void k64_b3_set_nomesh(k64_b3world_t *w, int i, bool on) { w->bodies[i].nomesh = on; }
// Add a box of half extents `half` with orientation q (density 0 = static; kg/m^3).
int k64_b3_add_box(k64_b3world_t *w, k64_vec3_t pos, k64_vec3_t half, k64_quat_t q, float density);
// Removes a body (wakes everything, since supports may vanish).
void k64_b3_remove(k64_b3world_t *w, int body);
// Wakes a body (call after changing its pose, velocity or forces by hand).
void k64_b3_wake(k64_b3world_t *w, int body);
// Moves a body to a pose and recomputes its cached geometry (wakes it).
void k64_b3_set_pose(k64_b3world_t *w, int body, k64_vec3_t pos, k64_quat_t q);
// Recomputes the cached axes / inertia / AABB after the pose was edited in place (verlet.h does).
void k64_b3_refresh(k64_b3body_t *b, float margin);
// Pointer to a body (for velocity, material, user data...).
K64_INLINE k64_b3body_t *k64_b3_body(k64_b3world_t *w, int i) { return &w->bodies[i]; }
// Sets the surface material of a body.
K64_INLINE void k64_b3_set_material(k64_b3world_t *w, int i, float friction, float restitution) {
  w->bodies[i].friction = friction;
  w->bodies[i].restitution = restitution;
}
// Adds a force (N, through the centre) for the next step only; wakes the body.
void k64_b3_apply_force(k64_b3world_t *w, int body, k64_vec3_t f);
// Adds an impulse (N*s) at a world point (v += J / m, w += I^-1 (r x J)); wakes the body.
void k64_b3_apply_impulse(k64_b3world_t *w, int body, k64_vec3_t j, k64_vec3_t point);
// World position of a point given in body space.
k64_vec3_t k64_b3_local_to_world(const k64_b3body_t *b, k64_vec3_t local);

// Advances the world by dt seconds (fixed dt, e.g. 1/60; larger steps tunnel).
void k64_b3_step(k64_b3world_t *w, float dt);

// Segment from -> to against every body and the level mesh: nearest hit.
bool k64_b3_raycast(k64_b3world_t *w, k64_vec3_t from, k64_vec3_t to, k64_b3hit_t *hit);
// Bodies whose AABB overlaps the box: fills `out` (up to max), returns the count.
int k64_b3_query_aabb(const k64_b3world_t *w, const k64_aabb_t *box, u16 *out, int max);
