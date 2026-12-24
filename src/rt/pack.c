// kestrel64-sdk — LZ4 block decoder, RAM (C) and in place from ROM racing the PI DMA (see k64/pack.h).
//
// From ROM: the whole stream is one PI DMA into the top of dst, and the assembly decoder of
// libdragon (lz4_dec_fast.S, Unlicense; the pattern is that of its asset.c) runs behind it,
// reading only what has landed. In-place layout: dst[0 .. buf_size) with the stream at
// D = buf_size - align8(packed). buf_size keeps the output below the unread input
// (tools/k64pack.py: output + 32 <= input at every point) and the 8 bytes of overcopy inside dst.
#include <k64/pack.h>
#include <k64/pi.h>
#include <k64/cpu.h>
#include <k64/mem.h>
#include <k64/debug.h>

// 64-bit access that does not need 8-byte alignment: the fast paths run at any output offset.
typedef u64 u64_un __attribute__((aligned(1), may_alias));

typedef struct {
  const u8 *in, *end;           // next byte, stream end
} src_t;

#define NEED(s, n) K64_ASSERT((s)->in + (n) <= (s)->end)   // a valid stream never reads past its end

// Forward copy, exact (never reads or writes past n): dst may overlap src when dst < src
// (in-place literals) or src + 8 <= dst (matches with offset >= 8).
static inline void copy_fwd(u8 *d, const u8 *s, u32 n) {
  for (; n >= 8; n -= 8, d += 8, s += 8) *(u64_un *)d = *(const u64_un *)s;
  for (; n; n--) *d++ = *s++;
}

// LZ4 length extension: adds bytes until one is not 255.
static u32 ext_len(src_t *s, u32 len) {
  u32 b;
  do {
    NEED(s, 1);
    b = *s->in++;
    len += b;
  } while (b == 255);
  return len;
}

// Repeat step of a match with offset < 8: off * ceil(8 / off), the smallest multiple of off >= 8.
static const u8 period8[8] = { 0, 8, 8, 9, 8, 10, 12, 14 };

static inline void cpy8(u8 *d, const u8 *s) { *(u64_un *)d = *(const u64_un *)s; }

// out_lim = end - 24: from below it the fast paths may write up to 24 bytes past a
// sequence's end (a match ending at e <= out_lim + 16 may write 7 past e).
// In place that lands on stream bytes already read (k64pack keeps a 32-byte margin).
static void lz4(src_t *s, u8 *out, u8 *out_lim) {
  for (;;) {
    u32 t, lit;
    // Fast literal path: token below 0xF0 (literals under 15), input and output room for the copy.
    if (K64_LIKELY(s->in + 20 <= s->end && out <= out_lim) && (t = *s->in) < 0xF0) {
      // up to 14 literals: copy 16, keep lit
      lit = t >> 4;
      cpy8(out, s->in + 1);
      cpy8(out + 8, s->in + 9);
      s->in += 1 + lit;
      out += lit;
    } else {
      NEED(s, 1);
      t = *s->in++;
      lit = t >> 4;
      if (lit == 15) lit = ext_len(s, lit);
      NEED(s, lit);
      copy_fwd(out, s->in, lit);
      out += lit;
      s->in += lit;
    }
    // A sequence with literals only ends the block: no offset follows.
    if (s->in == s->end) return;
    NEED(s, 2);
    // Match offset, little-endian.
    u32 off = s->in[0] | s->in[1] << 8;
    s->in += 2;
    u32 ml = t & 15;
    if (ml == 15) ml = ext_len(s, ml);
    ml += 4;
    const u8 *m = out - off;
    u8 *e = out + ml;
    // Short match at offset >= 8: up to three 8-byte copies, each source already written.
    if (K64_LIKELY(off >= 8 && ml <= 24 && out <= out_lim)) {
      cpy8(out, m);
      cpy8(out + 8, m + 8);
      cpy8(out + 16, m + 16);
    } else if (K64_LIKELY(e <= out_lim + 16)) {
      // wide copy, up to 7 bytes past e. A period under 8 bytes: the first 8 one at a time,
      // then the pattern repeats every off * ceil(8 / off) >= 8 bytes.
      u8 *p = out;
      if (off < 8) {
        for (u32 i = 0; i < 8; i++) p[i] = m[i];
        p += 8;
        m = p - period8[off];
      }
      for (; p < e; p += 8, m += 8) cpy8(p, m);
    } else {
      // Near the end of the output: byte-exact copy, nothing written past e.
      for (u8 *p = out; p < e; ) *p++ = *m++;
    }
    out = e;
  }
}

u32 k64_unpack_count;

u32 k64_lz4_decode(void *dst, u32 raw_size, const void *src, u32 packed_size) {
  k64_unpack_count++;
  src_t s = {0};
  s.in = src;
  s.end = s.in + packed_size;
  // 24 bytes of slack at the end for the fast paths' overcopy.
  lz4(&s, dst, (u8 *)dst + raw_size - 24);
  return raw_size;
}

u32 k64_unpack(void *dst, const void *src) {
  const k64_pack_hdr_t *h = src;
  K64_ASSERT(h->fourcc == K64_PACK_FOURCC);
  return k64_lz4_decode(dst, h->raw_size, h + 1, h->packed_size);
}

k64_pack_hdr_t k64_pack_info(u32 rom_addr) {
  k64_pack_hdr_t h K64_ALIGN(16);
  k64_pi_read(&h, rom_addr, sizeof h);
  K64_ASSERT(h.fourcc == K64_PACK_FOURCC);
  return h;
}

u32 decompress_lz4_full_fast(const void *in, u32 in_size, void *out);   // lz4_dec_fast.S

// In-place decode of a ROM-resident stream: the stream sits at the top of dst while the output
// grows up from its bottom, and the DMA runs ahead of the decoder. An interrupt handler can
// only start its own PI DMA once this one is over, so the race stays safe.
static u32 unpack_rom(void *dst, u32 rom_addr, const k64_pack_hdr_t *h) {
  K64_ASSERT(((u32)dst & 15) == 0 && (u32)dst >> 29 == 4);   // KSEG0: the decoder compares with PI_DRAM_ADDR
  u32 padded = (h->packed_size + 7) & ~7u;
  u8 *d = (u8 *)dst + h->buf_size - padded;
  // The stream area must hold no dirty line a DMA could race with; the first line may
  // start below it (output area): the invalidate writes back its partial edge lines.
  k64_dcache_invalidate(d, padded);
  k64_unpack_count++;
  k64_pi_wait();
  k64_pi_read_async(d, rom_addr + sizeof *h, padded);
  u32 n = decompress_lz4_full_fast(d, h->packed_size, dst);
  k64_pi_wait();
  PI_STATUS = PI_WR_CLR_INTR;
  K64_ASSERT(n == h->raw_size);
  return n;
}

u32 k64_unpack_rom(void *dst, u32 rom_addr) {
  k64_pack_hdr_t h = k64_pack_info(rom_addr);
  return unpack_rom(dst, rom_addr, &h);
}

void *k64_unpack_rom_alloc(u32 rom_addr, u32 *size) {
  k64_pack_hdr_t h = k64_pack_info(rom_addr);
  void *p = k64_mem_alloc(K64_ZONE_HEAP, h.buf_size, 16);
  K64_ASSERT(p);
  u32 n = unpack_rom(p, rom_addr, &h);
  if (size) *size = n;
  return p;
}
