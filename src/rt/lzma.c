// kestrel64-sdk — LZMA decoder for load-time assets (see k64/pack.h). Own implementation of the public LZMA
// format (range coder, 12-state machine, rep matches, 6-bit position slots); the stream is a raw LZMA1 block
// as written by tools/k64lzma.py (xz/liblzma raw LZMA1 filter): first byte 0, then the range coder bytes.
// Fixed model: lc = 0, lp = 0, pb = 2 (binary game data gains nothing from more literal contexts, and the
// probability table then fits the 8 KiB D$: 2614 x u16 = 5.2 KiB).
#include <k64/pack.h>

#define LZ_NUM_STATES   12
#define LZ_LEN_LOW      8
#define LZ_LEN_MID      8
#define LZ_LEN_HIGH     256
#define LZ_PB_STATES    4          // 1 << pb

// layout of the probability array (u16)
#define P_ISMATCH       0                                         // [12][4 (pb states)] stored with stride 16 as in the format
#define P_ISREP         (P_ISMATCH + LZ_NUM_STATES * 16)
#define P_ISREPG0       (P_ISREP + LZ_NUM_STATES)
#define P_ISREPG1       (P_ISREPG0 + LZ_NUM_STATES)
#define P_ISREPG2       (P_ISREPG1 + LZ_NUM_STATES)
#define P_REP0LONG      (P_ISREPG2 + LZ_NUM_STATES)               // [12][16]
#define P_POSSLOT       (P_REP0LONG + LZ_NUM_STATES * 16)         // [4][64]
#define P_SPEC          (P_POSSLOT + 4 * 64)                      // 115
#define P_ALIGN         (P_SPEC + 115)                            // 16
#define P_LEN           (P_ALIGN + 16)                            // choice, choice2, low[16][8], mid[16][8], high[256]
#define LEN_SIZE        (2 + 16 * LZ_LEN_LOW + 16 * LZ_LEN_MID + LZ_LEN_HIGH)
#define P_REPLEN        (P_LEN + LEN_SIZE)
#define P_LIT           (P_REPLEN + LEN_SIZE)                     // 0x300 (lc = lp = 0)
#define P_TOTAL         (P_LIT + 0x300)

_Static_assert(P_TOTAL == K64_LZMA_PROBS, "k64_lzma_decode probability table size");

typedef struct {
  const u8 *p, *end;
  u32 range, code;
} rc_t;

static inline void rc_norm(rc_t *r) {
  if (r->range < (1u << 24)) {
    r->range <<= 8;
    r->code = (r->code << 8) | (r->p < r->end ? *r->p++ : 0);
  }
}

static inline u32 rc_bit(rc_t *r, u16 *prob) {
  rc_norm(r);
  u32 bound = (r->range >> 11) * *prob;
  if (r->code < bound) {
    r->range = bound;
    *prob += (2048 - *prob) >> 5;
    return 0;
  }
  r->range -= bound;
  r->code -= bound;
  *prob -= *prob >> 5;
  return 1;
}

static inline u32 rc_tree(rc_t *r, u16 *probs, u32 bits) {
  u32 m = 1;
  for (u32 i = 0; i < bits; i++) m = (m << 1) | rc_bit(r, probs + m);
  return m - (1u << bits);
}

static inline u32 rc_rtree(rc_t *r, u16 *probs, u32 bits) {
  u32 m = 1, sym = 0;
  for (u32 i = 0; i < bits; i++) {
    u32 b = rc_bit(r, probs + m);
    m = (m << 1) | b;
    sym |= b << i;
  }
  return sym;
}

static u32 rc_len(rc_t *r, u16 *lp, u32 pos_state) {
  if (!rc_bit(r, lp)) return rc_tree(r, lp + 2 + pos_state * LZ_LEN_LOW, 3);
  if (!rc_bit(r, lp + 1)) return 8 + rc_tree(r, lp + 2 + 16 * LZ_LEN_LOW + pos_state * LZ_LEN_MID, 3);
  return 16 + rc_tree(r, lp + 2 + 16 * LZ_LEN_LOW + 16 * LZ_LEN_MID, 8);
}

u32 k64_lzma_decode(void *dst, u32 raw_size, const void *src, u32 packed_size, u16 *probs) {
  k64_unpack_count++;
  u8 *out = (u8 *)dst;
  rc_t r = { (const u8 *)src, (const u8 *)src + packed_size, 0xFFFFFFFFu, 0 };
  for (u32 i = 0; i < P_TOTAL; i++) probs[i] = 1024;
  if (packed_size < 5 || r.p[0] != 0) return 0;
  r.p++;
  for (int i = 0; i < 4; i++) r.code = (r.code << 8) | *r.p++;
  u32 pos = 0, state = 0, rep0 = 0, rep1 = 0, rep2 = 0, rep3 = 0;
  while (pos < raw_size) {
    const u32 ps = pos & (LZ_PB_STATES - 1);
    if (!rc_bit(&r, probs + P_ISMATCH + state * 16 + ps)) {
      u16 *lit = probs + P_LIT;
      u32 sym = 1;
      if (state >= 7) {
        u32 mb = out[pos - rep0 - 1], offs = 0x100;
        do {
          mb <<= 1;
          u32 bit = mb & offs;
          u32 b = rc_bit(&r, lit + offs + bit + sym);
          sym = (sym << 1) | b;
          offs &= b ? bit : ~bit;
        } while (sym < 0x100);
      } else {
        do sym = (sym << 1) | rc_bit(&r, lit + sym); while (sym < 0x100);
      }
      out[pos++] = (u8)sym;
      state = state < 4 ? 0 : state < 10 ? state - 3 : state - 6;
      continue;
    }
    u32 len;
    if (rc_bit(&r, probs + P_ISREP + state)) {
      if (!rc_bit(&r, probs + P_ISREPG0 + state)) {
        if (!rc_bit(&r, probs + P_REP0LONG + state * 16 + ps)) {     // short rep: one byte
          if (pos <= rep0) return 0;
          out[pos] = out[pos - rep0 - 1];
          pos++;
          state = state < 7 ? 9 : 11;
          continue;
        }
      } else {
        u32 d;
        if (!rc_bit(&r, probs + P_ISREPG1 + state)) d = rep1;
        else {
          if (!rc_bit(&r, probs + P_ISREPG2 + state)) d = rep2;
          else { d = rep3; rep3 = rep2; }
          rep2 = rep1;
        }
        rep1 = rep0;
        rep0 = d;
      }
      len = rc_len(&r, probs + P_REPLEN, ps);
      state = state < 7 ? 8 : 11;
    } else {
      rep3 = rep2; rep2 = rep1; rep1 = rep0;
      len = rc_len(&r, probs + P_LEN, ps);
      state = state < 7 ? 7 : 10;
      u32 slot = rc_tree(&r, probs + P_POSSLOT + (len < 4 ? len : 3) * 64, 6);
      if (slot < 4) rep0 = slot;
      else {
        u32 nd = (slot >> 1) - 1;
        rep0 = (2 | (slot & 1)) << nd;
        if (slot < 14) rep0 += rc_rtree(&r, probs + P_SPEC + rep0 - slot - 1, nd);
        else {
          u32 d = 0;
          for (u32 i = 0; i < nd - 4; i++) {
            rc_norm(&r);
            r.range >>= 1;
            r.code -= r.range;
            u32 t = 0 - (r.code >> 31);
            r.code += r.range & t;
            d = (d << 1) + (t + 1);
          }
          rep0 += d << 4;
          rep0 += rc_rtree(&r, probs + P_ALIGN, 4);
          if (rep0 == 0xFFFFFFFFu) break;                           // end marker
        }
      }
    }
    len += 2;
    if (rep0 >= pos) return 0;                                      // corrupt: distance past the start
    if (len > raw_size - pos) len = raw_size - pos;
    const u8 *s = out + pos - rep0 - 1;
    u8 *d = out + pos;
    pos += len;
    while (len--) *d++ = *s++;
  }
  return pos;
}
