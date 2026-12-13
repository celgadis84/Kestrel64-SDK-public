// Demo 79 — writable demand-filled data region (k64/vm.h, k64_vm_data_init): a 64 MiB
// mapped range in kseg3 backed by a 256 KiB pool; only the 8 KiB units touched take a frame.
// Self-test: first touch by load and by store, fill callback, data kept across TLB
// thrashing (more units than TLB entries), unaligned accesses across a unit boundary,
// k64_vm_data_phys + PI-free check through kseg1, frame accounting.
#include <k64/k64.h>
#include <k64/vm.h>

static u32 fails;
#define CHECK(c, ...)                              \
  do {                                             \
    if (!(c)) {                                    \
      fails++;                                     \
      k64_printf("[79_vmdata] FAIL " __VA_ARGS__); \
      k64_printf("\n");                            \
    }                                              \
  } while (0)

#define BASE   0xE0000000u
#define SIZE   (64u << 20)
#define UNIT   0x2000u
#define POOL   (256u * 1024)

static u32 fills;
// Units with an odd index start with a pattern, the others zeroed.
static void fill(u32 va, void *dst, u32 len) {
  u32 *d = dst;
  u32 odd = ((va - BASE) / UNIT) & 1;
  for (u32 i = 0; i < len / 4; i++) d[i] = odd ? (va + i * 4) ^ 0x5A5A5A5Au : 0;
  fills++;
}

static u8 pool[POOL] K64_ALIGN(8192);

int main(void) {
  CHECK(k64_vm_data_init(BASE, SIZE, pool, sizeof pool, fill), "init");
  CHECK(!k64_vm_data_init(BASE, SIZE, pool, sizeof pool, fill), "second init must fail");

  // first touch by load: unit 1 (pattern), unit 0 (zero)
  volatile u32 *u1 = (volatile u32 *)(BASE + 1 * UNIT);
  volatile u32 *u0 = (volatile u32 *)(BASE + 0 * UNIT);
  CHECK(u1[5] == ((BASE + UNIT + 20) ^ 0x5A5A5A5Au), "pattern %08x", (unsigned)u1[5]);
  CHECK(u0[100] == 0, "zero unit");
  // first touch by store, far into the range
  volatile u32 *far = (volatile u32 *)(BASE + SIZE - UNIT);
  far[7] = 0xCAFEBABEu;
  CHECK(far[7] == 0xCAFEBABEu, "store first touch");

  // 24 units more, written then read back many times in a row: the TLB (32 entries) keeps
  // being refilled from the table
  for (u32 u = 2; u < 26; u++) {
    volatile u32 *p = (volatile u32 *)(BASE + u * 0x40000u);   // spread over the range
    for (u32 i = 0; i < UNIT / 4; i += 64) p[i] = u * 0x01010101u + i;
  }
  u32 bad = 0;
  for (u32 pass = 0; pass < 8; pass++)
    for (u32 u = 2; u < 26; u++) {
      volatile u32 *p = (volatile u32 *)(BASE + u * 0x40000u);
      for (u32 i = 0; i < UNIT / 4; i += 64) bad += p[i] != u * 0x01010101u + i;
    }
  CHECK(bad == 0, "%u words lost across refills", bad);

  // unaligned 32-bit store/load across the boundary of units 40/41 (lwl/lwr pairs)
  u8 *edge = (u8 *)(BASE + 41 * UNIT - 2);
  u32 v = 0x11223344u;
  __builtin_memcpy(edge, &v, 4);
  u32 r;
  __builtin_memcpy(&r, edge, 4);
  CHECK(r == 0x11223344u, "unaligned across units %08x", (unsigned)r);
  CHECK(edge[0] == 0x11 && edge[3] == 0x44, "bytes across units");

  // physical address: the same word through kseg1 after a writeback
  u32 ph = k64_vm_data_phys(BASE + SIZE - UNIT + 28);
  k64_dcache_writeback_all();
  CHECK(*(volatile u32 *)(0xA0000000u | ph) == 0xCAFEBABEu, "phys %08x", (unsigned)ph);

  k64_vm_data_stats_t st;
  k64_vm_data_stats(&st);
  // units touched: 0, 1, last, 24 spread, 40, 41
  CHECK(st.used == 29 && fills == 29, "used %u fills %u", (unsigned)st.used, (unsigned)fills);
  CHECK(st.units == SIZE / UNIT && st.frames == POOL / UNIT, "units %u frames %u",
        (unsigned)st.units, (unsigned)st.frames);

  // Swap: 400 compressible dirty units (even: zero filled) through the 32-frame pool. Their packed copies must
  // live in slab frames (the heap only pays for the units that did not pack, the earlier odd ones) and every unit must come back intact.
  CHECK(k64_vm_data_swap(), "swap on");
  k64_heap_stats_t h0, h1;
  k64_heap_default_stats(&h0);
  enum { FIRST = 1000, NSWAP = 400 };
  for (u32 u = 0; u < NSWAP; u++) {
    volatile u32 *p = (volatile u32 *)(BASE + (FIRST + u * 2) * UNIT);
    for (u32 i = 0; i < UNIT / 4; i += 16) p[i] = (u * 2 + 2) ^ (i >> 6);
  }
  k64_vm_data_stats(&st);
  CHECK(st.evicted >= NSWAP - st.frames && st.slabs > 0, "evicted %u slabs %u", (unsigned)st.evicted, (unsigned)st.slabs);
  k64_heap_default_stats(&h1);
  CHECK(h0.largest_free - h1.largest_free <= st.swap_raw * (UNIT + 32), "heap largest free %u -> %u",
        (unsigned)h0.largest_free, (unsigned)h1.largest_free);
  for (u32 pass = 0; pass < 2; pass++)
    for (u32 u = 0; u < NSWAP; u++) {
      volatile u32 *p = (volatile u32 *)(BASE + (FIRST + u * 2) * UNIT);
      for (u32 i = 0; i < UNIT / 4; i += 16)
        if (p[i] != ((u * 2 + 2) ^ (i >> 6))) { CHECK(0, "swap unit %u word %u", (unsigned)u, (unsigned)i); break; }
    }
  k64_vm_data_stats(&st);
  k64_printf("[79_vmdata] swap: evicted %u restored %u, %u slabs, %u KB packed\n", (unsigned)st.evicted,
             (unsigned)st.restored, (unsigned)st.slabs, (unsigned)(st.swap_bytes / 1024));

  k64_printf("[79_vmdata] self-test %s (%u failures)\n", fails ? "FAIL" : "PASS", fails);
  for (;;) {}
}
