// kestrel64-sdk — queue of PI reads (k64/piq.h).
#include <k64/piq.h>
#include <k64/cpu.h>
#include <k64/debug.h>

void k64_piq_init(k64_piq_t *q, k64_piq_req_t *req, u32 cap) {
  K64_ASSERT(req && cap);
  q->req = req;
  q->cap = cap;
  q->pushed = q->done = 0;
  q->active = false;
}

static void start(k64_piq_t *q) {
  const k64_piq_req_t *r = &q->req[q->done % q->cap];
  PI_DRAM_ADDR = K64_PHYS(r->dst);
  PI_CART_ADDR = K64_PHYS(r->rom);
  PI_WR_LEN = r->len - 1;
  q->active = true;
}

// The DMA landed: whatever the D$ fetched or kept for the destination while it ran is stale.
// Whole lines are dropped. A partial edge line also holds bytes of a neighbour that the CPU
// may have written meanwhile (dirty): merge the fresh DMA bytes into it, then write it back,
// so neither the neighbour's data nor the DMA's is lost.
static void complete(const k64_piq_req_t *r) {
  u32 a = (u32)r->dst, e = a + r->len, m = K64_DCACHE_LINE - 1;
  u32 first = a & ~m, last = e & ~m;
  u32 s = (a + m) & ~m;                       // first line fully inside the range
  for (u32 x = s; x + K64_DCACHE_LINE <= e; x += K64_DCACHE_LINE) K64_CACHE_OP(K64_D_HIT_INVALIDATE, x);
  for (int i = 0; i < 2; i++) {
    u32 line = i ? last : first;
    if (!(i ? (e & m) && !((a & m) && first == last) : (a & m))) continue;
    u32 lo = line < a ? a : line, hi = line + K64_DCACHE_LINE > e ? e : line + K64_DCACHE_LINE;
    u8 fresh[K64_DCACHE_LINE];
    const volatile u8 *src = K64_KSEG1(lo);   // RDRAM as the DMA left it
    for (u32 k = 0; k < hi - lo; k++) fresh[k] = src[k];
    u8 *dst = K64_KSEG0(lo);
    for (u32 k = 0; k < hi - lo; k++) dst[k] = fresh[k];
    K64_CACHE_OP(K64_D_HIT_WB_INV, line);
  }
}

u32 k64_piq_poll(k64_piq_t *q) {
  if (k64_pi_busy()) return q->done;          // ours or another user's transfer still running
  if (q->active) {
    PI_STATUS = PI_WR_CLR_INTR;
    q->active = false;
    complete(&q->req[q->done % q->cap]);
    q->done++;
  }
  if (q->done != q->pushed) start(q);
  return q->done;
}

u32 k64_piq_push(k64_piq_t *q, void *dst, u32 rom_addr, u32 len) {
  K64_ASSERT(((u32)dst & 7) == 0 && (rom_addr & 1) == 0 && len && (len & 1) == 0);
  k64_piq_poll(q);
  if (q->pushed - q->done >= q->cap) return K64_PIQ_FULL;
  // as k64_pi_read: a dirty line written back during the DMA would clobber fresh data
  // (the invalidate writes back the partial edge lines). It is repeated when the DMA completes.
  k64_dcache_invalidate(dst, len);
  q->req[q->pushed % q->cap] = (k64_piq_req_t){ dst, rom_addr, len };
  u32 t = q->pushed++;
  k64_piq_poll(q);
  return t;
}

void k64_piq_flush(k64_piq_t *q) {
  while (k64_piq_poll(q) != q->pushed) {}
}
