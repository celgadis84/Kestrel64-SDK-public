// kestrel64-sdk — fixed-budget allocation by lifetime: arenas + pools.
//
// The zone planner (mem.h) carves RDRAM once; the heap (heap.h) adds free() for host objects
// whose lifetime is unknown. Game data has known lifetimes, so it goes in linear arenas
// (k64_arena_t, mem.h) with a fixed budget each, instead of the heap:
//   permanent: carved once at boot (k64_arena_init_zone), never reset;
//   level:     filled while a level / track loads, released in one go when it is left
//              (k64_arena_mark at level start, k64_arena_release on exit);
//   frame:     two halves flipped every frame, each reset before reuse (display lists,
//              temporary geometry the RCP of frame N reads while the CPU builds N+1).
// An allocation past the budget returns NULL and is counted (fails); nothing grows into other
// memory, there are no per-block headers and no fragmentation. Size budgets from peak.
//
// Pools hand out fixed-size slots carved from an arena (N cars, N particles): O(1) alloc /
// free through an intrusive free list; the slot count is the budget, and k64_pool_index
// turns a slot into an 8/16-bit handle instead of a 32-bit pointer.
// Neither is thread-safe; guard them like the heap if several threads allocate.
#pragma once
#include "mem.h"

// Carves size bytes (16-aligned) from zone and manages them; false if the zone has no room.
bool k64_arena_init_zone(k64_arena_t *a, k64_zone_t zone, u32 size);
// Like k64_arena_alloc, and clears the bytes.
void *k64_arena_calloc(k64_arena_t *a, u32 size, u32 align);

// Double-buffered frame arena.
typedef struct {
  k64_arena_t half[2];
  u32 cur;
} k64_frame_arena_t;
// Splits [mem, mem + size) in two halves.
void k64_frame_arena_init(k64_frame_arena_t *f, void *mem, u32 size);
// Starts a frame: switches to the other half and resets it (the RCP must be done with it).
void k64_frame_arena_flip(k64_frame_arena_t *f);
// Allocation from the current half (NULL when it is spent).
K64_INLINE void *k64_frame_alloc(k64_frame_arena_t *f, u32 size, u32 align) {
  return k64_arena_alloc(&f->half[f->cur], size, align);
}

typedef struct {
  u8 *base;
  u32 slot, count;        // slot size (pointer-sized at least, 8-aligned), number of slots
  void *free_list;
  u32 used, peak, fails;
} k64_pool_t;
// count slots of slot bytes each, carved from arena a (permanent or level). False if no room.
bool k64_pool_init(k64_pool_t *p, k64_arena_t *a, u32 slot, u32 count);
// A free slot (contents undefined), NULL if all are in use (counted in fails).
void *k64_pool_alloc(k64_pool_t *p);
// Gives slot s back (must come from this pool).
void k64_pool_free(k64_pool_t *p, void *s);
// Index of slot s.
K64_INLINE u32 k64_pool_index(const k64_pool_t *p, const void *s) {
  return (u32)((const u8 *)s - p->base) / p->slot;
}
// Slot of index i.
K64_INLINE void *k64_pool_at(const k64_pool_t *p, u32 i) { return p->base + i * p->slot; }
