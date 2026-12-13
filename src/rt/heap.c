// kestrel64-sdk — general-purpose heap: boundary tags, 16-byte headers, segregated free lists.
//
// Block layout (all sizes multiples of 16, blocks start 16-aligned, payload = block + 16):
//   +0  prev   size of the physically previous block (0 for the first one)
//   +4  sz     this block's size in bytes | 1 when in use
//   +8  next   free-list links, only meaningful while the block is free
//   +12 pfree
// The header is a whole D$ line of its own, so a payload can be invalidated without touching
// allocator state. The last 16 bytes of the region are a used, zero-sized sentinel: coalescing
// never walks off the end.
//
// Bins: 0..15 hold exactly 32, 48, ... 272 bytes; 16..31 hold [2^k, 2^(k+1)) 16-byte units.
#include <k64/heap.h>
#include <k64/mem.h>
#include <k64/cpu.h>
#include <k64/debug.h>

struct k64_blk { u32 prev, sz; k64_blk_t *next, *pfree; };

#define HDR      16u
#define MINBLK   32u
#define SZ(b)    ((b)->sz & ~1u)
#define USED(b)  ((b)->sz & 1u)
#define NEXTB(b) ((k64_blk_t*)((u8*)(b) + SZ(b)))

extern void *memcpy(void *restrict, const void *restrict, size_t);
extern void *memset(void *, int, size_t);

static u32 ilog2(u32 x) {                    // floor(log2(x)), x != 0
  u32 r = 0;
  if (x >> 16) { r += 16; x >>= 16; }
  if (x >> 8)  { r += 8;  x >>= 8; }
  if (x >> 4)  { r += 4;  x >>= 4; }
  if (x >> 2)  { r += 2;  x >>= 2; }
  return r + (x >> 1);
}

static u32 bin_of(u32 size) {
  u32 u = size >> 4;                         // size >= 32 so u >= 2
  if (u < 18) return u - 2;
  u32 b = 16 + ilog2(u) - 4;
  return b > 31 ? 31 : b;
}

static void list_insert(k64_heap_t *h, k64_blk_t *b) {
  u32 i = bin_of(SZ(b));
  b->pfree = 0; b->next = h->bin[i];
  if (b->next) b->next->pfree = b;
  h->bin[i] = b; h->bitmap |= 1u << i;
}

static void list_remove(k64_heap_t *h, k64_blk_t *b) {
  u32 i = bin_of(SZ(b));
  if (b->pfree) b->pfree->next = b->next; else h->bin[i] = b->next;
  if (b->next) b->next->pfree = b->pfree;
  if (!h->bin[i]) h->bitmap &= ~(1u << i);
}

// Frees region [b, b + S): merges with a free successor and predecessor, files the result.
// b->prev must be right; b itself is not on any list.
static void release(k64_heap_t *h, k64_blk_t *b, u32 S) {
  k64_blk_t *n = (k64_blk_t*)((u8*)b + S);
  if (!USED(n)) { list_remove(h, n); S += n->sz; n = (k64_blk_t*)((u8*)b + S); }
  if (b->prev) {
    k64_blk_t *p = (k64_blk_t*)((u8*)b - b->prev);
    if (!USED(p)) { list_remove(h, p); S += p->sz; b = p; }
  }
  b->sz = S; n->prev = S;
  list_insert(h, b);
}

// Used block b keeps its first N bytes; the rest (if a block fits) goes back to the heap.
static void trim(k64_heap_t *h, k64_blk_t *b, u32 N) {
  u32 S = SZ(b);
  if (S - N < MINBLK) return;
  b->sz = N | 1;
  k64_blk_t *r = (k64_blk_t*)((u8*)b + N);
  r->prev = N;
  release(h, r, S - N);
}

// Removes a free block of at least N bytes from the lists (not yet marked used), or NULL.
static k64_blk_t *take(k64_heap_t *h, u32 N) {
  u32 b = bin_of(N);
  k64_blk_t *r = h->bin[b];
  if (N >> 4 >= 18) {                        // power-of-two bin: sizes vary, first fit in it
    while (r && SZ(r) < N) r = r->next;
  }                                          // exact bin: any entry is exactly N
  if (!r) {
    u32 m = h->bitmap & ~((2u << b) - 1);    // bins above b only; all their blocks are big enough
    if (!m) return 0;
    r = h->bin[ilog2(m & -m)];
  }
  list_remove(h, r);
  return r;
}

static u32 need(u32 size) {
  u32 n = ((size + 15) & ~15u) + HDR;
  return n < MINBLK ? MINBLK : n;
}

void k64_heap_init(k64_heap_t *h, void *base, u32 size) {
  u32 lo = ((u32)base + 15) & ~15u, hi = ((u32)base + size) & ~15u;
  if (hi < lo || hi - lo < 4 * HDR) k64_panic("k64_heap_init: region too small (%u bytes)", size);
  h->base = (u8*)lo; h->end = (u8*)hi; h->bitmap = 0;
  for (int i = 0; i < 32; i++) h->bin[i] = 0;
  k64_blk_t *f = (k64_blk_t*)lo, *s = (k64_blk_t*)(hi - HDR);
  u32 S = hi - lo - HDR;
  f->prev = 0; f->sz = S;
  s->prev = S; s->sz = 1;                    // sentinel: used, zero size
  list_insert(h, f);
}

void *k64_heap_malloc(k64_heap_t *h, u32 size) {
  if (size > 0x7FFFFFF0u) return 0;
  u32 N = need(size);
  k64_blk_t *b = take(h, N);
  if (!b) return 0;
  b->sz |= 1;
  trim(h, b, N);
  return (u8*)b + HDR;
}

void *k64_heap_calloc(k64_heap_t *h, u32 n, u32 size) {
  u64 t = (u64)n * size;
  if (t > 0x7FFFFFF0u) return 0;
  void *p = k64_heap_malloc(h, (u32)t);
  if (p) memset(p, 0, (u32)t);
  return p;
}

void *k64_heap_memalign(k64_heap_t *h, u32 align, u32 size) {
  if (!align || (align & (align - 1))) return 0;
  if (align <= 16) return k64_heap_malloc(h, size);
  if (size > 0x7FFFFFF0u || align > 0x100000u) return 0;
  u32 N = need(size);
  // Worst case the payload moves up by < align + 32 bytes (a leading free block must be >= 32).
  k64_blk_t *b = take(h, N + align + MINBLK);
  if (!b) return 0;
  u32 S = SZ(b), p0 = (u32)b + HDR, p = (p0 + align - 1) & ~(align - 1);
  if (p != p0 && p - p0 < MINBLK) p += align;
  u32 gap = p - p0;
  b->sz = S | 1;
  if (gap) {
    k64_blk_t *m = (k64_blk_t*)(p - HDR);
    m->prev = gap; m->sz = (S - gap) | 1;
    NEXTB(m)->prev = S - gap;
    release(h, b, gap);                      // m is used: the front piece only merges backwards
    trim(h, m, N);
    return (void*)p;
  }
  trim(h, b, N);
  return (u8*)b + HDR;
}

void *k64_heap_memalign_top(k64_heap_t *h, u32 align, u32 size) {
  if (!align || (align & (align - 1))) return 0;
  if (align < 16) align = 16;
  if (size > 0x7FFFFFF0u || align > 0x100000u) return 0;
  u32 N = need(size);
  // Highest free block whose end can hold the allocation (walk: O(blocks), meant for few,
  // big, long-lived buffers).
  k64_blk_t *s = (k64_blk_t*)(h->end - HDR), *best = 0;
  u32 bestM = 0;
  for (k64_blk_t *b = (k64_blk_t*)h->base; b < s; b = NEXTB(b)) {
    if (USED(b) || SZ(b) < N) continue;
    u32 B = (u32)b, E = B + SZ(b);
    u32 M = ((E - N + HDR) & ~(align - 1)) - HDR;
    while (M > B && M - B < MINBLK) {        // a front piece must be a whole block
      if (M < B + align) { M = 0; break; }
      M -= align;
    }
    if (M < B) continue;                     // 0 also means no fit (addresses are KSEG0)
    best = b; bestM = M;
  }
  if (!best) return 0;
  u32 B = (u32)best, E = B + SZ(best), M = bestM;
  list_remove(h, best);
  k64_blk_t *m = (k64_blk_t*)M;
  if (M != B) {
    m->prev = M - B;
    best->sz = (M - B) | 1;                    // used for a moment: release only merges backwards
  }
  m->sz = (E - M) | 1;
  NEXTB(m)->prev = E - M;
  if (M != B) release(h, best, M - B);
  // The alignment leaves a tail above the buffer. Freed, a small one would pull short-lived
  // allocations up between the long-lived ones, so up to 4 KiB of it stays in the block.
  if (E - M - N > 4096) trim(h, m, N);
  return (u8*)m + HDR;
}

static k64_blk_t *hdr_of(const k64_heap_t *h, const void *p) {
  u32 a = (u32)p;
  if ((a & 15) || (u8*)p < h->base + HDR || (u8*)p >= h->end - HDR)
    k64_panic("k64_heap: bad pointer %08x", (unsigned)a);
  // A pointer inside a block reads garbage as its header: size must be sane and the next block
  // must record exactly this size as its predecessor (P3-9).
  k64_blk_t *b = (k64_blk_t*)(a - HDR);
  u32 s = SZ(b);
  if (s < MINBLK || (s & 15) || (u8*)b + s > h->end - HDR || NEXTB(b)->prev != s)
    k64_panic("k64_heap: %08x is not the start of a block", (unsigned)a);
  return b;
}

void k64_heap_free(k64_heap_t *h, void *p) {
  if (!p) return;
  k64_blk_t *b = hdr_of(h, p);
  if (!USED(b)) k64_panic("k64_heap: double free %08x", (unsigned)(u32)p);
  release(h, b, SZ(b));
}

u32 k64_heap_usable_size(const void *p) { return SZ((const k64_blk_t*)((const u8*)p - HDR)) - HDR; }

void *k64_heap_realloc(k64_heap_t *h, void *p, u32 size) {
  if (!p) return k64_heap_malloc(h, size);
  if (!size) { k64_heap_free(h, p); return 0; }
  if (size > 0x7FFFFFF0u) return 0;
  k64_blk_t *b = hdr_of(h, p);
  if (!USED(b)) k64_panic("k64_heap: realloc of freed block %08x", (unsigned)(u32)p);
  u32 N = need(size), S = SZ(b);
  if (N <= S) { trim(h, b, N); return p; }
  k64_blk_t *n = NEXTB(b);
  if (!USED(n) && S + n->sz >= N) {          // absorb the free successor
    list_remove(h, n);
    S += n->sz;
    b->sz = S | 1;
    NEXTB(b)->prev = S;
    trim(h, b, N);
    return p;
  }
  void *q = k64_heap_malloc(h, size);
  if (!q) return 0;
  memcpy(q, p, S - HDR);
  release(h, b, S);
  return q;
}

void k64_heap_stats(const k64_heap_t *h, k64_heap_stats_t *st) {
  st->total = (u32)(h->end - h->base);
  st->used = st->free = st->largest_free = st->used_blocks = st->free_blocks = 0;
  k64_blk_t *s = (k64_blk_t*)(h->end - HDR);
  for (k64_blk_t *b = (k64_blk_t*)h->base; b < s; b = NEXTB(b)) {
    u32 S = SZ(b);
    if (USED(b)) { st->used += S; st->used_blocks++; }
    else { st->free += S; st->free_blocks++; if (S - HDR > st->largest_free) st->largest_free = S - HDR; }
  }
}

int k64_heap_check(const k64_heap_t *h) {
  k64_blk_t *s = (k64_blk_t*)(h->end - HDR);
  if (s->sz != 1) return 1;
  u32 nfree = 0, prevsz = 0; bool prevfree = false;
  for (k64_blk_t *b = (k64_blk_t*)h->base; b < s; b = NEXTB(b)) {
    u32 S = SZ(b);
    if (S < MINBLK || (S & 15) || (u8*)b + S > (u8*)s) return 2;
    if (b->prev != prevsz) return 3;
    if (!USED(b)) { if (prevfree) return 4; nfree++; }
    prevfree = !USED(b); prevsz = S;
  }
  if (s->prev != prevsz) return 3;
  u32 inlists = 0;
  for (u32 i = 0; i < 32; i++) {
    if (((h->bitmap >> i) & 1) != (h->bin[i] != 0)) return 5;
    k64_blk_t *last = 0;
    for (k64_blk_t *b = h->bin[i]; b; last = b, b = b->next) {
      if ((u8*)b < h->base || (u8*)b >= (u8*)s || ((u32)b & 15)) return 6;
      if (USED(b) || bin_of(SZ(b)) != i || b->pfree != last) return 7;
      if (++inlists > nfree) return 8;       // more entries than free blocks: duplicate or cycle
    }
  }
  return inlists == nfree ? 0 : 9;
}

void k64_heap_walk(const k64_heap_t *h, void (*fn)(void *p, u32 size, bool used, void *ctx), void *ctx) {
  k64_blk_t *s = (k64_blk_t*)(h->end - HDR);
  for (k64_blk_t *b = (k64_blk_t*)h->base; b < s; b = NEXTB(b))
    fn((u8*)b + HDR, SZ(b) - HDR, USED(b), ctx);
}

// ---- default heap -------------------------------------------------------------------------
static k64_heap_t g_heap;
static bool g_heap_ok;

#define NEXTRA 4
static k64_heap_t g_extra[NEXTRA];
static u32 g_nextra;

void k64_heap_init_default(u32 size) {
  u32 avail = k64_mem_largest_free(K64_ZONE_HEAP);
  if (!size) size = (avail / 2) & ~15u;
  if (size > avail) size = avail;
  k64_heap_init(&g_heap, k64_mem_alloc(K64_ZONE_HEAP, size, 16), size);
  g_heap_ok = true;
  g_nextra = 0;
}

bool k64_heap_add_default(void *base, u32 size) {
  if (g_nextra == NEXTRA) return false;
  k64_heap_init(&g_extra[g_nextra++], base, size);
  return true;
}

k64_heap_t *k64_heap_default(void) {
  if (K64_UNLIKELY(!g_heap_ok)) k64_heap_init_default(0);
  return &g_heap;
}

k64_heap_t *k64_heap_default_region(u32 i) {
  if (!i) return k64_heap_default();
  return i <= g_nextra ? &g_extra[i - 1] : 0;
}

// Region of the default heap holding p (main one when p is in none of the extras).
static k64_heap_t *owner(const void *p) {
  for (u32 i = 0; i < g_nextra; i++)
    if ((const u8*)p >= g_extra[i].base && (const u8*)p < g_extra[i].end) return &g_extra[i];
  return k64_heap_default();
}

static k64_heap_oom_t g_oom;
static bool g_in_oom;

void k64_heap_set_oom(k64_heap_oom_t fn) { g_oom = fn; }

// Out of room: asks the OOM hook for memory once per call (never re-entered: an allocation the
// hook makes that fails just fails). True = something came back, try again.
static bool oom_retry(u32 size) {
  if (!g_oom || g_in_oom) return false;
  g_in_oom = true;
  bool r = g_oom(size);
  g_in_oom = false;
  return r;
}

// Exclusion for the default heap (P3-1): the lists are only touched with IRQs off, so a thread
// switch or an event hook cannot interleave with an allocation. The OOM hook runs outside the
// section (it may be slow or allocate itself).
static void *malloc_any(u32 size) {
  u32 ie = k64_irq_disable();
  void *p = k64_heap_malloc(k64_heap_default(), size);
  for (u32 i = 0; !p && i < g_nextra; i++) p = k64_heap_malloc(&g_extra[i], size);
  k64_irq_restore(ie);
  return p;
}

void *k64_malloc(u32 size) {
  void *p = malloc_any(size);
  while (!p && oom_retry(size)) p = malloc_any(size);
  return p;
}
void *k64_calloc(u32 n, u32 size) {
  u64 t = (u64)n * size;
  if (t > 0x7FFFFFF0u) return 0;
  void *p = k64_malloc((u32)t);
  if (p) memset(p, 0, (u32)t);
  return p;
}
static void *memalign_any(u32 align, u32 size, bool top) {
  u32 ie = k64_irq_disable();
  void *p = top ? k64_heap_memalign_top(k64_heap_default(), align, size)
                : k64_heap_memalign(k64_heap_default(), align, size);
  for (u32 i = 0; !p && i < g_nextra; i++)
    p = top ? k64_heap_memalign_top(&g_extra[i], align, size) : k64_heap_memalign(&g_extra[i], align, size);
  k64_irq_restore(ie);
  return p;
}
void *k64_memalign(u32 align, u32 size) {
  void *p = memalign_any(align, size, false);
  while (!p && oom_retry(size + align)) p = memalign_any(align, size, false);
  return p;
}
void *k64_memalign_top(u32 align, u32 size) {
  void *p = memalign_any(align, size, true);
  while (!p && oom_retry(size + align)) p = memalign_any(align, size, true);
  return p;
}
void *k64_realloc(void *p, u32 size) {
  if (!p) return k64_malloc(size);
  u32 ie = k64_irq_disable();
  k64_heap_t *h = owner(p);
  void *q = k64_heap_realloc(h, p, size);
  k64_irq_restore(ie);
  if (q || !size || (!g_nextra && !g_oom)) return q;
  q = k64_malloc(size);                      // no room in its own region: move across
  if (!q) return 0;
  u32 old = k64_heap_usable_size(p);
  memcpy(q, p, old < size ? old : size);
  ie = k64_irq_disable();
  k64_heap_free(h, p);
  k64_irq_restore(ie);
  return q;
}
void k64_heap_default_stats(k64_heap_stats_t *st) {
  u32 ie = k64_irq_disable();
  k64_heap_stats(k64_heap_default(), st);
  for (u32 i = 0; i < g_nextra; i++) {
    k64_heap_stats_t e;
    k64_heap_stats(&g_extra[i], &e);
    st->total += e.total, st->used += e.used, st->free += e.free;
    st->used_blocks += e.used_blocks, st->free_blocks += e.free_blocks;
    if (e.largest_free > st->largest_free) st->largest_free = e.largest_free;
  }
  k64_irq_restore(ie);
}

void k64_free(void *p) {
  u32 a = (u32)p;
  if ((a >> 29) == 5) p = (void*)((a & 0x1FFFFFFFu) | 0x80000000u);   // KSEG1 alias -> KSEG0
  if (!p) return;
  u32 ie = k64_irq_disable();
  k64_heap_free(owner(p), p);
  k64_irq_restore(ie);
}

void *k64_malloc_uncached(u32 size) {
  void *p = k64_malloc(size);
  if (!p) return 0;
  k64_dcache_writeback_invalidate(p, k64_heap_usable_size(p));
  return K64_KSEG1(p);
}
