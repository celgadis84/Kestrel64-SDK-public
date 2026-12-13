// kestrel64-sdk — dynamic broad phase: a spatial hash of spheres (cars, people, pickups,
// bullets) on the x/z plane, rebuilt every frame. Each sphere goes into the bucket of its
// centre's cell; queries look at the 3x3 cells around, so radius must stay <= cell / 2.
// Shared by every kit that moves actors (city, mesh, vehicles). Caller memory, no allocation.
#pragma once
#include "core.h"

#define K64_HASH_NONE 0xFFFFu

typedef struct {
  float cell, inv_cell;
  u16 nbucket;                   // power of two
  u16 cap, n;
  u16 *head;                     // [nbucket]
  u16 *next, *id;                // [cap]
  k64_vec3_t *pos;               // [cap]
  float *rad;                    // [cap]
  u32 *key;                      // [cap] cell x | z << 16
} k64_hash_t;

// Bytes needed for nbucket buckets (power of two) and cap entries.
u32 k64_hash_mem_size(u16 nbucket, u16 cap);
void k64_hash_init(k64_hash_t *h, float cell, u16 nbucket, u16 cap, void *mem);
void k64_hash_clear(k64_hash_t *h);
// Adds a sphere tagged with the caller's id; false when full.
bool k64_hash_insert(k64_hash_t *h, u16 id, k64_vec3_t pos, float radius);
// Ids of the spheres overlapping (pos, radius) in x/z, at most max. Pass skip = an id to leave
// out (the asker), or K64_HASH_NONE.
u32 k64_hash_query(const k64_hash_t *h, k64_vec3_t pos, float radius, u16 skip, u16 *out, u32 max);
// Every overlapping pair once (x/z circles); returns the pair count.
typedef void (*k64_hash_pair_fn)(void *user, u16 a, u16 b);
u32 k64_hash_pairs(const k64_hash_t *h, k64_hash_pair_fn fn, void *user);
// Every overlapping (a, b) pair between two hashes (same cell size), x/z circles: fn(user, id in
// a, id in b). Like k64_hash_pairs but only across the two sets (bullets vs enemies, shots vs
// props), so same-set contacts cost nothing. Returns the pair count.
u32 k64_hash_cross(const k64_hash_t *a, const k64_hash_t *b, k64_hash_pair_fn fn, void *user);
