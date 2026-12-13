// kestrel64-sdk — cache maintenance. Hit ops touch only lines in range; when the range is
// larger than the cache, index ops over the whole cache are cheaper.
#include <k64/cpu.h>

// Applies a hit cache op to every line overlapping [p, p + len). The start is rounded down to
// a line, so a partially covered first or last line is included.
#define LINE_LOOP(op, p, len, line)                                         \
  do {                                                                      \
    u32 a_ = (u32)(p) & ~((line) - 1);                                      \
    u32 e_ = (u32)(p) + (len);                                              \
    for (; a_ < e_; a_ += (line)) K64_CACHE_OP(op, a_);                     \
  } while (0)

// Four hit ops per pass (immediate offsets): one add and branch per four lines.
#define D_HIT4(op, a)                                                                \
  __asm__ volatile("cache %0, 0(%1)\n\tcache %0, 16(%1)\n\tcache %0, 32(%1)\n\t"     \
                   "cache %0, 48(%1)" :: "i"(op), "r"(a) : "memory")
#define LINE_LOOP4(op, p, len)                                                       \
  do {                                                                               \
    u32 a_ = (u32)(p) & ~(K64_DCACHE_LINE - 1);                                      \
    u32 e_ = (u32)(p) + (len);                                                       \
    for (; a_ + 4 * K64_DCACHE_LINE <= e_; a_ += 4 * K64_DCACHE_LINE) D_HIT4(op, a_); \
    for (; a_ < e_; a_ += K64_DCACHE_LINE) K64_CACHE_OP(op, a_);                     \
  } while (0)

void k64_dcache_writeback(const void *p, u32 len) {
  if (len >= K64_DCACHE_SIZE) { k64_dcache_writeback_all(); return; }
  LINE_LOOP4(K64_D_HIT_WRITEBACK, p, len);
}

// No whole-cache shortcut here: an index invalidate would also discard dirty lines outside
// the range, losing CPU writes that never reached RDRAM. The lines fully inside the range are
// discarded; a partial first / last line also holds bytes outside it (maybe dirty, live data of
// a neighbour), so those are written back first (writeback + invalidate).
void k64_dcache_invalidate(void *p, u32 len) {
  if (!len) return;
  u32 a = (u32)p, e = a + len, m = K64_DCACHE_LINE - 1;
  u32 first = a & ~m, last = e & ~m;                      // line of the start; line holding e (if partial)
  u32 s = (a + m) & ~m;                                   // first line fully inside the range
  if (a & m) K64_CACHE_OP(K64_D_HIT_WB_INV, first);
  if ((e & m) && !((a & m) && first == last)) K64_CACHE_OP(K64_D_HIT_WB_INV, last);   // once if both edges share a line
  for (u32 x = s; x + K64_DCACHE_LINE <= e; x += K64_DCACHE_LINE) K64_CACHE_OP(K64_D_HIT_INVALIDATE, x);
}

void k64_dcache_writeback_invalidate(const void *p, u32 len) {
  if (len >= K64_DCACHE_SIZE) { k64_dcache_writeback_all(); return; }
  LINE_LOOP4(K64_D_HIT_WB_INV, p, len);
}

// Index ops address the cache by line index; any KSEG0 address with the right index bits works,
// so walking 0x80000000 up to the cache size covers every line once.
// Eight lines per pass (immediate offsets): the loop overhead is one add and branch per 8 ops.
#define D_WB8(a)                                                                     \
  __asm__ volatile("cache %0, 0(%1)\n\tcache %0, 16(%1)\n\tcache %0, 32(%1)\n\t"     \
                   "cache %0, 48(%1)\n\tcache %0, 64(%1)\n\tcache %0, 80(%1)\n\t"    \
                   "cache %0, 96(%1)\n\tcache %0, 112(%1)"                           \
                   :: "i"(K64_D_INDEX_WB_INV), "r"(a) : "memory")
_Static_assert(K64_DCACHE_LINE == 16, "D_WB8 offsets assume 16-byte lines");
void k64_dcache_writeback_all(void) {
  for (u32 a = 0x80000000; a < 0x80000000 + K64_DCACHE_SIZE; a += 8 * K64_DCACHE_LINE) D_WB8(a);
}

void k64_icache_invalidate(const void *p, u32 len) {
  if (len >= K64_ICACHE_SIZE) { k64_icache_invalidate_all(); return; }
  LINE_LOOP(K64_I_HIT_INVALIDATE, p, len, K64_ICACHE_LINE);
}

void k64_icache_invalidate_all(void) {
  for (u32 a = 0x80000000; a < 0x80000000 + K64_ICACHE_SIZE; a += K64_ICACHE_LINE)
    K64_CACHE_OP(K64_I_INDEX_INVALIDATE, a);
}
