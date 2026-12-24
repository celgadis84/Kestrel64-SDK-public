// kestrel64-sdk — 'K64L' (LZMA) files next to the 'K64Z' loader of pack.c. Kept out of pack.c on purpose: programs that never
// use LZMA link the same pack.o as before (no code growth, no layout change). Programs that read K64L files (k64fs.py --lzma)
// link this file and wrap the K64Z entry point: -Wl,--wrap=k64_unpack_rom_alloc -Wl,-u,k64_lzma_decode, so k64_romfs_load
// decodes both kinds; k64_unpack_rom_malloc works without the wrap.
#include <k64/pack.h>
#include <k64/pi.h>
#include <k64/mem.h>
#include <k64/heap.h>
#include <k64/debug.h>

void *__real_k64_unpack_rom_alloc(u32 rom_addr, u32 *size);

static u32 lzma_hdr_size(u32 rom_addr, k64_pack_hdr_t *h) {
  k64_pi_read(h, rom_addr, sizeof *h);
  return h->fourcc == K64_PACK_LZMA_FOURCC;
}

// Reads the stream with one PI read, decodes into a block from 'out' (freeable: k64_malloc heap, else K64_ZONE_HEAP).
static void *lzma_load(u32 rom_addr, const k64_pack_hdr_t *h, u32 *size, bool freeable) {
  u32 padded = (h->packed_size + 15) & ~15u, rawp = (h->raw_size + 15) & ~15u;
  u8 *z = k64_memalign(16, padded);
  u16 *probs = k64_memalign(16, K64_LZMA_PROBS * 2 + 16);
  void *p = freeable ? k64_memalign(16, rawp) : k64_mem_alloc(K64_ZONE_HEAP, rawp, 16);
  if (!z || !probs || !p) {
    k64_free(z); k64_free(probs);
    if (freeable) { k64_free(p); return NULL; }
  }
  K64_ASSERT(z && probs && p);
  k64_pi_read(z, rom_addr + sizeof *h, (h->packed_size + 1) & ~1u);
  u32 n = k64_lzma_decode(p, h->raw_size, z, h->packed_size, probs);
  K64_ASSERT(n == h->raw_size);
  k64_free(z);
  k64_free(probs);
  if (size) *size = n;
  return p;
}

void *__wrap_k64_unpack_rom_alloc(u32 rom_addr, u32 *size) {
  k64_pack_hdr_t h K64_ALIGN(16);
  if (lzma_hdr_size(rom_addr, &h)) return lzma_load(rom_addr, &h, size, false);
  return __real_k64_unpack_rom_alloc(rom_addr, size);
}

void *k64_unpack_rom_malloc(u32 rom_addr, u32 *size) {
  k64_pack_hdr_t h K64_ALIGN(16);
  if (lzma_hdr_size(rom_addr, &h)) return lzma_load(rom_addr, &h, size, true);
  h = k64_pack_info(rom_addr);
  void *p = k64_memalign(16, h.buf_size);
  if (!p) return NULL;
  u32 n = k64_unpack_rom(p, rom_addr);
  if (size) *size = n;
  return p;
}
