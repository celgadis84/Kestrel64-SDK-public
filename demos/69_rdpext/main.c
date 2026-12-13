// Demo 69 — RDP commands from another producer (k64_rdp_ext_begin / k64_rdp_ext_end).
// Self-test: the CPU fills band 0 of a small image, then reserves room in the RDP ring and
// lets the RSP DMA engine write a SYNC_PIPE + fill colour + band 1 rectangle there from DMEM
// (as an RSP task would), then fills band 2 itself through the state helpers after
// k64_rdp_forget. Repeated with the reservation at every cursor position near the end of a
// ring block (so it also starts a new block) and with fewer words used than reserved.
#include <k64/k64.h>

static u32 fails;
#define CHECK(c, ...)                              \
  do {                                             \
    if (!(c)) {                                    \
      fails++;                                     \
      k64_printf("[69_rdpext] FAIL " __VA_ARGS__); \
      k64_printf("\n");                            \
    }                                              \
  } while (0)

#define W 32
#define H 32
#define BAND 8
static u16 img[W * H] K64_ALIGN(64);
static u64 ext[8] K64_ALIGN(16);      // the producer's words, staged in DMEM

static u32 band_bad(int band, u16 want) {
  u32 bad = 0;
  for (int y = band * BAND; y < (band + 1) * BAND; y++)
    for (int x = 0; x < W; x++) bad += img[y * W + x] != want;
  return bad;
}

// One round: `pad` NOP words first (moves the cursor in the block), `n` words reserved.
static void round_(u32 pad, u32 n, u32 k) {
  const u16 c0 = k64_rgba16(255, 0, 0, 255), c1 = k64_rgba16(0, 0, 255, 255);
  const u16 c2 = k64_rgba16(0, 255, (u8)(k * 8), 255);
  __builtin_memset(img, 0, sizeof img);
  k64_dcache_writeback_invalidate(img, sizeof img);
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, img, 0);
  k64_rdp_set_other_modes(K64_OM_FILL);
  k64_rdp_set_fill_color(c0 * 0x10001u);
  k64_rdp_fill_rect(0, 0, W, BAND);
  for (u32 i = 0; i < pad; i++) k64_rdp_put(0);          // RDP opcode 0: no-op

  u32 at = k64_rdp_ext_begin(n);
  CHECK((at & 7) == 0, "pad %u: ext address %08x not 8-byte aligned", pad, (unsigned)at);
  ext[0] = k64_rdpc_sync_pipe();
  ext[1] = k64_rdpc_fill_color(c1 * 0x10001u);
  ext[2] = k64_rdpc_fill_rect(0, BAND * 4, W * 4 - 4, 2 * BAND * 4 - 4);   // FILL: inclusive
  for (u32 i = 3; i < 8; i++) ext[i] = 0xFFFFFFFFFFFFFFFFull;   // past `used`: never read
  k64_rsp_dma_to(0, ext, sizeof ext);
  k64_rsp_dma_from((void *)K64_KSEG0(at), 0, n * 8);             // RDRAM written behind D$
  k64_rdp_ext_end(3);
  k64_rdp_forget();

  k64_rdp_set_other_modes(K64_OM_FILL);
  k64_rdp_set_fill_color(c2 * 0x10001u);
  k64_rdp_fill_rect(0, 2 * BAND, W, 3 * BAND);
  k64_rdp_wait_idle();
  k64_dcache_invalidate(img, sizeof img);
  u32 b0 = band_bad(0, c0), b1 = band_bad(1, c1), b2 = band_bad(2, c2), b3 = band_bad(3, 0);
  CHECK(!(b0 | b1 | b2 | b3), "pad %u n %u: wrong pixels per band %u %u %u %u", pad, n, b0, b1, b2, b3);
}

int main(void) {
  k64_rdp_init();
  u32 k = 0;
  for (u32 pad = 0; pad < 2048; pad += (pad < 2020 ? 101 : 1))
    for (u32 n = 3; n <= 8; n += 5) round_(pad, n, k++);
  k64_printf("[69_rdpext] %u rounds\n", k);
  k64_printf("[69_rdpext] self-test %s (%u failures)\n", fails ? "FAIL" : "PASS", fails);
  for (;;) {}
}
