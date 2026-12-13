// kestrel64-sdk — Verlet particles with distance constraints: ropes, chains, cloth strips,
// ragdoll-lite skeletons. Position based dynamics: a step is "integrate (position Verlet), N
// relaxation sweeps over the links (alternating direction), collide the particles against the
// level mesh as small spheres".
//
// Convention: y up, metres, fixed dt, caller owned memory (like body3d.h). A particle is an index;
// inv_m == 0 pins it in place (move it by writing `p` / k64_vl_pin). Links are rigid (keep the
// distance) or rope (only pull back when stretched past the length: slack ropes fold, no push).
//
// Rigid bodies: k64_vl_attach ties a particle to a point of a k64_b3 body with a PBD joint
// (effective-mass weighted: heavy bodies hardly move, light ones follow). Call k64_vl_step AFTER
// k64_b3_step of the same tick: the joint corrects the body's pose in place and adds the matching
// velocity (correction / dt); attached bodies never sleep.
//
// Limits: particles do not collide with each other or with rigid bodies / kinematic bodies (only
// with the level mesh `mesh`); a rope under a load many times heavier than its particles stretches
// (raise `iterations` or give the end particle more mass); links are ordered by the caller (a chain
// is solved best when its links are in chain order, which k64_vl_chain / k64_vl_grid do).
#pragma once
#include "body3d.h"

enum {
  K64_VL_RIGID = 0,              // keeps the distance
  K64_VL_ROPE,                   // only shortens when longer than the length
};

typedef struct {
  k64_vec3_t p, prev;            // position now / last step (velocity = p - prev)
  float inv_m;                   // inverse mass, 0 = pinned
} k64_vparticle_t;

typedef struct {
  u16 a, b;                      // particle indices
  u8 type;                       // K64_VL_*
  u8 pad;
  float len;                     // rest length (m)
} k64_vlink_t;

typedef struct {
  u16 particle;
  u16 body;                      // k64_b3 body index
  k64_vec3_t local;              // attachment point in body space
} k64_vattach_t;

typedef struct {
  k64_vparticle_t *parts;
  u16 max_parts, nparts;
  k64_vlink_t *links;
  u16 max_links, nlinks;
  k64_vattach_t *att;
  u16 max_att, natt;
  k64_vec3_t g;                  // gravity (default 0, -9.81, 0)
  float damp;                    // velocity kept per step (default 0.995)
  int iterations;                // relaxation sweeps (default 10)
  float radius;                  // particle radius vs the mesh (default 0.03 m)
  float friction;                // 0..1 tangential speed lost on contact with the mesh (default 0.3)
  k64_colmesh_t *mesh;           // level to collide with (NULL: none)
  k64_b3world_t *rb;             // rigid world for k64_vl_attach (NULL: none)
} k64_vworld_t;

// Sets up a world on caller memory and fills in the defaults above.
void k64_vl_init(k64_vworld_t *w, k64_vparticle_t *parts, u16 max_parts, k64_vlink_t *links, u16 max_links,
                 k64_vattach_t *att, u16 max_att);
// Removes every particle, link and attachment.
void k64_vl_clear(k64_vworld_t *w);
// Adds a particle at pos (inv_m 0 = pinned). Returns its index or -1 when full.
int k64_vl_add(k64_vworld_t *w, k64_vec3_t pos, float inv_m);
// Links a and b. len <= 0 uses their current distance. Returns the link index or -1 when full.
int k64_vl_link(k64_vworld_t *w, int a, int b, float len, int type);
// Pins a particle at pos (inv_m = 0, velocity 0) / releases it with inverse mass inv_m.
void k64_vl_pin(k64_vworld_t *w, int i, k64_vec3_t pos);
void k64_vl_unpin(k64_vworld_t *w, int i, float inv_m);
// Chain of n+1 particles from a to b joined by n links of the length they start with; the first
// and last one keep inv_m_end (0 = pinned), the others inv_m. Returns the index of the first
// particle (the rest follow consecutively) or -1 when it does not fit.
int k64_vl_chain(k64_vworld_t *w, k64_vec3_t a, k64_vec3_t b, int n, float inv_m, float inv_m_end, int type);
// Grid of nu x nv particles (index = first + v * nu + u) spanning origin + u * du + v * dv, with
// structural and shear rigid links: a cloth strip. Returns the first index or -1 when it does not
// fit. Pin the corners afterwards with k64_vl_pin.
int k64_vl_grid(k64_vworld_t *w, k64_vec3_t origin, k64_vec3_t du, k64_vec3_t dv, int nu, int nv, float inv_m);
// Ties particle i to the point `local` (body space) of rigid body `body` of w->rb; the particle
// is moved onto the point. Returns false when the attachment table is full.
bool k64_vl_attach(k64_vworld_t *w, int i, int body, k64_vec3_t local);
// Advances the particles by dt (call after k64_b3_step with the same dt).
void k64_vl_step(k64_vworld_t *w, float dt);
// Sum of the lengths of the links of the chain starting at `first` (n links): to measure stretch.
float k64_vl_chain_length(const k64_vworld_t *w, int first, int n);

// ---- Fast step (optional) -----------------------------------------------------------------------------------------------------------
// Same integration, link order, sweeps, attachments and mesh collision as k64_vl_step, cheaper per link: a link is relaxed with the
// Jakobsen form (d2 - len^2) / (2 len^2) of (dist - len) / dist up to 10 % stretch (exact (d2 - len^2) / (d2 + len^2) beyond, so a big
// stretch does not overshoot): no sqrt and no division per link and sweep; the mass shares and 1 / (2 len^2) are folded per link
// (recomputed only when a particle's inv_m changes) and the particles are reached by byte offset. The level is queried once per group
// (a rope, a cloth: contiguous links and particles) and that triangle list is reused while the group stays inside the queried box.
// Use: fill the world as usual, then register each group (k64_vf_group, in link order) and call k64_vf_build; step with k64_vf_step
// instead of k64_vl_step. Link lengths / inv_m may change later (inv_m is noticed, a length needs k64_vf_build again).
#define K64_VF_GROUPS 12                 // groups per fast world
#define K64_VF_CTRIS 48                  // level triangles kept per group (more: per-particle queries)

typedef struct {
  u32 oa, ob;                    // byte offsets of the particles in w->parts (index * sizeof)
  float l2, hi;                  // len^2, (1.1 len)^2: up to there the cheap form
  float ka, kb;                  // inv_m share of a / b over 2 len^2 (0 / 0 when both are pinned)
} k64_vflink_t;

typedef struct {
  u16 l0, nl;                    // first link, link count (contiguous in w->links, all of one type)
  u16 p0, np;                    // first particle, particle count (the mesh query box)
  u8 rope;                       // K64_VL_ROPE links (only pull)
} k64_vfgroup_t;

typedef struct {
  k64_vflink_t *lk;              // w->max_links entries, caller memory
  float *im;                     // w->max_parts entries: inv_m the shares were computed with
  k64_vfgroup_t grp[K64_VF_GROUPS];
  u8 ngrp;
  struct {                       // level triangles near each group: one mesh query while it stays in `box`
    k64_aabb_t box;
    u16 nt;                      // 0xFFFF: no valid list
    u16 tri[K64_VF_CTRIS];
  } col[K64_VF_GROUPS];
} k64_vfast_t;

// Prepares vf on caller memory lk (w->max_links entries) and im (w->max_parts entries); no groups yet.
void k64_vf_init(k64_vfast_t *vf, k64_vflink_t *lk, float *im);
// Adds a group: links [l0, l0 + nl) of one type and particles [p0, p0 + np). Returns false when full.
bool k64_vf_group(k64_vfast_t *vf, int l0, int nl, int p0, int np, int type);
// (Re)computes the link table and mass shares from w (call after the links are final / a length changed).
void k64_vf_build(k64_vfast_t *vf, const k64_vworld_t *w);
// Advances the particles by dt (call after k64_b3_step with the same dt), like k64_vl_step.
void k64_vf_step(k64_vfast_t *vf, k64_vworld_t *w, float dt);
