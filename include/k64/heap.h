// kestrel64-sdk — general-purpose heap (malloc/free) and a minimal libc, k64_-prefixed.
//
// The zone planner (mem.h) hands memory out once and never takes it back. This heap sits on
// top of one block of it (or any RDRAM range) and adds free / realloc.
//
// Design: boundary tags with a 16-byte header, so every payload starts on a D$ line and no
// header shares a line with a payload (a payload can be invalidated for an RCP write without
// touching allocator state). Free blocks are coalesced with both neighbours on free and kept
// in 32 segregated lists (exact 16-byte classes up to 272 bytes, powers of two above) with a
// bitmap of the non-empty ones: malloc and free are O(1) for the common sizes. Overhead is
// 16 bytes per allocation, minimum block 32 bytes. A k64_heap_t is not thread-safe: wrap calls in a
// k64_irq_disable pair or a mutex if several threads / IRQ handlers allocate. The default heap
// (k64_malloc / k64_free / ...) already does that internally (IRQs off for the call).
#pragma once
#include "hw.h"

typedef struct k64_blk k64_blk_t;     // internal block header
typedef struct {
  u8 *base, *end;                     // 16-byte aligned region, last 16 bytes are the end sentinel
  u32 bitmap;                         // bit i set: bin[i] is non-empty
  k64_blk_t *bin[32];
} k64_heap_t;

typedef struct {
  u32 total;                          // bytes managed (including headers)
  u32 used, free;                     // block bytes in use / free (headers included)
  u32 largest_free;                   // biggest payload malloc can still return
  u32 used_blocks, free_blocks;       // free_blocks is a fragmentation hint
} k64_heap_stats_t;

// Manages [base, base + size). base / size are trimmed to 16 bytes. Region must be at least
// 64 bytes. The memory is not cleared.
void  k64_heap_init(k64_heap_t *h, void *base, u32 size);
// All return NULL when no free block is large enough (they never panic). Payloads are
// 16-byte aligned; memalign accepts any power of two. free(NULL) is a no-op; freeing a
// pointer that is not a live allocation of this heap panics (double free is detected).
void *k64_heap_malloc(k64_heap_t *h, u32 size);
void *k64_heap_calloc(k64_heap_t *h, u32 n, u32 size);
void *k64_heap_memalign(k64_heap_t *h, u32 align, u32 size);
// Like memalign, but carved from the end of the highest free block that fits: big buffers
// that live long (caches, pools) sit at the top and leave the low part of the heap in one
// piece for the short-lived allocations. Walks every block, so meant for few calls. An
// alignment tail of up to 4 KiB above the buffer stays in it (k64_heap_usable_size shows it).
void *k64_heap_memalign_top(k64_heap_t *h, u32 align, u32 size);
void *k64_heap_realloc(k64_heap_t *h, void *p, u32 size);   // grows in place when the next block is free
void  k64_heap_free(k64_heap_t *h, void *p);
u32   k64_heap_usable_size(const void *p);                  // payload bytes of a live allocation
// Walks every block: O(blocks).
void  k64_heap_stats(const k64_heap_t *h, k64_heap_stats_t *st);
// Debug consistency check (block chain, prev links, no two adjacent free blocks, free lists
// and bitmap vs. the chain). Returns 0 when healthy, else a nonzero code (see heap.c).
int   k64_heap_check(const k64_heap_t *h);
// Calls fn for every block in address order: payload pointer, payload bytes, used or free.
// For fragmentation maps (what sits between the free holes); fn must not touch the heap.
void  k64_heap_walk(const k64_heap_t *h, void (*fn)(void *p, u32 size, bool used, void *ctx), void *ctx);

// ---- default heap -------------------------------------------------------------------------
// Built over RDRAM the planner has left in K64_ZONE_HEAP. k64_heap_init_default carves `size`
// bytes out of the largest free chunk with k64_mem_alloc (size 0 = half of that chunk, so
// k64_mem_alloc(K64_ZONE_HEAP, ...) keeps working); the first k64_malloc does it for you
// with size 0. After k64_mem_init the default heap is gone: call k64_heap_init_default again.
void  k64_heap_init_default(u32 size);
// Adds another RDRAM range to the default heap (up to 3, e.g. what a colour-buffer zone leaves
// free): k64_malloc & co. try the main region first, then these in order; k64_free and
// k64_realloc find the owner by address. Returns false when all slots are taken.
bool  k64_heap_add_default(void *base, u32 size);
k64_heap_t *k64_heap_default(void);                         // initialises on first use; main region
// Region i of the default heap: 0 = main, 1.. = the ranges added with k64_heap_add_default, NULL past the
// last one. For census / fragmentation walks over the whole default heap (k64_heap_walk per region).
k64_heap_t *k64_heap_default_region(u32 i);
void *k64_malloc(u32 size);
void *k64_calloc(u32 n, u32 size);
void *k64_memalign(u32 align, u32 size);
void *k64_memalign_top(u32 align, u32 size);               // k64_heap_memalign_top, main region first
void *k64_realloc(void *p, u32 size);
void  k64_free(void *p);                                    // also accepts k64_malloc_uncached pointers
void  k64_heap_default_stats(k64_heap_stats_t *st);         // all regions summed, largest_free = max

// Out-of-memory hook of the default heap: when k64_malloc / k64_calloc / k64_memalign(_top) /
// k64_realloc find no room for `size` bytes, fn may give memory back (free caches, shrink a
// pool that grew from the heap, e.g. k64_vm_data_shrink) and return true: the allocation is
// tried again, and fn asked again while it keeps returning true. false = the allocation
// fails (NULL). fn is never re-entered: allocations it makes itself fail plainly. NULL removes it.
typedef bool (*k64_heap_oom_t)(u32 size);
void  k64_heap_set_oom(k64_heap_oom_t fn);

// Uncached block for RCP / DMA buffers: a 16-byte aligned allocation returned through its KSEG1
// alias. The D$ lines are written back + invalidated first, so no stale or dirty line can
// overwrite what the RCP writes later; CPU access then needs no k64_dcache_* calls. Slower per
// access than cached memory (every load/store goes to RDRAM): use it for small mailboxes and
// status words, and keep big buffers cached with k64_dcache_writeback / _invalidate.
// Release with k64_free (it maps the alias back).
void *k64_malloc_uncached(u32 size);

// ---- minimal libc (standard names belong to compat/libc, so these carry the prefix) --------
K64_INLINE int  k64_abs(int x)   { return x < 0 ? -x : x; }
K64_INLINE long k64_labs(long x) { return x < 0 ? -x : x; }
char  *k64_strcpy(char *dst, const char *src);
char  *k64_strncpy(char *dst, const char *src, u32 n);     // pads with NULs like strncpy
char  *k64_strcat(char *dst, const char *src);
u32    k64_strnlen(const char *s, u32 max);
char  *k64_strchr(const char *s, int c);
char  *k64_strrchr(const char *s, int c);
char  *k64_strstr(const char *hay, const char *needle);
void  *k64_memchr(const void *s, int c, u32 n);
char  *k64_strdup(const char *s);                          // from the default heap
// strtol/strtoul: optional blanks, sign, base 0 (0x / 0 prefixes) or 2..36; saturate on overflow.
long          k64_strtol(const char *s, char **end, int base);
unsigned long k64_strtoul(const char *s, char **end, int base);
int    k64_atoi(const char *s);
// In place, no allocation. Introsort-style: median-of-3 quicksort, insertion sort for short
// runs, heapsort when the recursion gets too deep, so the worst case stays O(n log n).
void   k64_qsort(void *base, u32 n, u32 size, int (*cmp)(const void *, const void *));
// mem* / strlen / strcmp / strncmp / memcmp / memmove and k64_snprintf / k64_vsnprintf (debug.h:
// %d %i %u %x %X %p %c %s[.prec] %f, flags - 0, width, .prec, l ll z) already exist.
