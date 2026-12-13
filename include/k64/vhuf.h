// kestrel64-sdk — decoder of the lossless pass over VADPCM frames (.k64s format 2, tools/k64vhuf.py).
//
// Static canonical Huffman: one table for the frame header byte, one for the 8 payload bytes of a
// 9-byte frame, per stream. A symbol is one lookup in a 2^bits table (codes up to `bits` long); the
// rare longer ones (up to 15) walk the canonical code ranges. Blocks of K64_VHUF_BLOCK frames are
// coded independently (stream.c keeps a block index for seeks and loops).
#pragma once
#include "hw.h"

#define K64_VHUF_BLOCK     128          // frames per block (1152 bytes of VADPCM)
#define K64_VHUF_HDR_BITS  9
#define K64_VHUF_PAY_BITS  10
#define K64_VHUF_MAX_REC   1408         // longest record the stream's staging buffer takes

typedef struct {
  u32 first[16];                        // first canonical code of each length
  u16 count[16], off[16];               // codes per length, index of the first in sym[]
  u8 sym[256];                          // symbols by (length, value)
} k64_vhuf_slow_t;

typedef struct {
  u16 hdr[1 << K64_VHUF_HDR_BITS];      // len << 8 | symbol; 0: longer than the table bits
  u16 pay[1 << K64_VHUF_PAY_BITS];
  k64_vhuf_slow_t hs, ps;
} k64_vhuf_t;

// Builds the tables from the 2 x 128 bytes of packed code lengths (a nibble per symbol, 0 unused).
void k64_vhuf_build(k64_vhuf_t *t, const u8 *hdr_lens, const u8 *pay_lens);
// Decodes `nframes` frames of the bitstream `src` (2-byte aligned, readable 4 bytes past its end)
// into `dst` (9 bytes per frame).
void k64_vhuf_decode(const k64_vhuf_t *t, const u8 *src, u32 nframes, u8 *dst);
