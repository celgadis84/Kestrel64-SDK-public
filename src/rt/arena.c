// kestrel64-sdk — fixed-budget allocation by lifetime (k64/arena.h).
#include <k64/arena.h>

bool k64_arena_init_zone(k64_arena_t *a, k64_zone_t zone, u32 size) {
  size = (size + 15) & ~15u;
  void *p = k64_mem_alloc(zone, size, 16);
  if (!p) return false;
  k64_arena_init(a, p, size);
  return true;
}

void *k64_arena_calloc(k64_arena_t *a, u32 size, u32 align) {
  void *p = k64_arena_alloc(a, size, align);
  if (p) __builtin_memset(p, 0, size);
  return p;
}

void k64_frame_arena_init(k64_frame_arena_t *f, void *mem, u32 size) {
  u32 h = (size / 2) & ~15u;
  k64_arena_init(&f->half[0], mem, h);
  k64_arena_init(&f->half[1], (u8 *)mem + h, size - h);
  f->cur = 0;
}

void k64_frame_arena_flip(k64_frame_arena_t *f) {
  f->cur ^= 1;
  k64_arena_reset(&f->half[f->cur]);
}

bool k64_pool_init(k64_pool_t *p, k64_arena_t *a, u32 slot, u32 count) {
  slot = (slot < sizeof(void *) ? (u32)sizeof(void *) : slot + 7) & ~7u;
  u8 *b = (u8 *)k64_arena_alloc(a, slot * count, 8);
  if (!b) return false;
  p->base = b, p->slot = slot, p->count = count;
  p->used = p->peak = p->fails = 0;
  p->free_list = 0;
  for (u32 i = count; i-- > 0;) {   // slot 0 goes out first
    *(void **)(b + i * slot) = p->free_list;
    p->free_list = b + i * slot;
  }
  return true;
}

void *k64_pool_alloc(k64_pool_t *p) {
  void *s = p->free_list;
  if (!s) {
    p->fails++;
    return 0;
  }
  p->free_list = *(void **)s;
  if (++p->used > p->peak) p->peak = p->used;
  return s;
}

void k64_pool_free(k64_pool_t *p, void *s) {
  *(void **)s = p->free_list;
  p->free_list = s;
  p->used--;
}
