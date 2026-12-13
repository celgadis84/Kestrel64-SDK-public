// kestrel64-sdk — 3D rigid bodies, internal declarations shared by body3d.c, narrow3d.c, step3d.c.
#pragma once
#include <k64/phys/body3d.h>

#define K64_B3_POSFLAG 0x80000000u     // feature id: match by position instead of by id

// Appends a contact (a -> b, unit normal n) matched to last step's for warm starting; NULL when
// the contact array is full. sv = velocity of the surface on side a (or NULL).
k64_b3contact_t *k64_b3_emit(k64_b3world_t *w, u16 a, u16 b, k64_vec3_t n, k64_vec3_t pos, float depth, u32 id,
                             const k64_vec3_t *sv);
// Builds the lookup of last step's contacts (call once per step, after the swap).
void k64_b3_hash_prev(k64_b3world_t *w);
// Narrowphase of two bodies (ia < ib); appends contacts, returns how many.
int k64_b3_pair(k64_b3world_t *w, u16 ia, u16 ib);
// Contacts of one awake dynamic body with the level mesh and its kinematic bodies.
void k64_b3_mesh_contacts(k64_b3world_t *w, u16 ib);
