// kestrel64-sdk — decoder of the lossless pass over VADPCM frames (vhuf.h, tools/k64vhuf.py).
#include <k64/k64.h>
#include <k64/vhuf.h>

static void tbl_build(u16 *tab, u32 bits, k64_vhuf_slow_t *sl, const u8 *packed) {
  u32 cnt[17] = { 0 }, pos[17];
  for (u32 s = 0; s < 256; s++) {
    u32 l = (s & 1 ? packed[s >> 1] : packed[s >> 1] >> 4) & 15;
    if (l) cnt[l]++;
  }
  u32 off = 0, code = 0;
  for (u32 l = 1; l < 16; l++) {
    sl->count[l] = cnt[l]; sl->off[l] = off; sl->first[l] = code;
    pos[l] = off;
    off += cnt[l];
    code = (code + cnt[l]) << 1;
  }
  for (u32 s = 0; s < 256; s++) {
    u32 l = (s & 1 ? packed[s >> 1] : packed[s >> 1] >> 4) & 15;
    if (l) sl->sym[pos[l]++] = (u8)s;
  }
  for (u32 i = 0; i < (1u << bits); i++) tab[i] = 0;
  for (u32 l = 1; l <= bits && l < 16; l++)
    for (u32 i = 0; i < cnt[l]; i++) {
      u32 c = (sl->first[l] + i) << (bits - l), n = 1u << (bits - l);
      u16 e = (u16)(l << 8 | sl->sym[sl->off[l] + i]);
      for (u32 k = 0; k < n; k++) tab[c + k] = e;
    }
}

void k64_vhuf_build(k64_vhuf_t *t, const u8 *hdr_lens, const u8 *pay_lens) {
  tbl_build(t->hdr, K64_VHUF_HDR_BITS, &t->hs, hdr_lens);
  tbl_build(t->pay, K64_VHUF_PAY_BITS, &t->ps, pay_lens);
}

// Codes longer than the table: canonical walk. -> len << 8 | symbol.
static u32 slow(u64 acc, const k64_vhuf_slow_t *sl, u32 bits) {
  for (u32 l = bits + 1; l < 16; l++) {
    u32 d = (u32)(acc >> (64 - l)) - sl->first[l];
    if (d < sl->count[l]) return l << 8 | sl->sym[sl->off[l] + d];
  }
  return 1 << 8;                                        // corrupt data: consume a bit, never hang
}

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define SW16(v) ((u32)((v) >> 8 | ((v) & 255) << 8))
#define LOAD32() (SW16(q[0]) << 16 | SW16(q[1]))           // host test (little endian)
#else
#define LOAD32() ((u32)q[0] << 16 | q[1])                  // N64: two halfword loads
#endif
#define REFILL() \
  if (cnt <= 32) { acc |= (u64)LOAD32() << (32 - cnt); q += 2; cnt += 32; }
#define DEC(tab, bits, sl, o) { \
  u32 e = tab[acc >> (64 - bits)]; \
  if (!e) e = slow(acc, sl, bits); \
  acc <<= e >> 8; cnt -= e >> 8; (o) = (u8)e; }
#define DH(o) DEC(t->hdr, K64_VHUF_HDR_BITS, &t->hs, o)
#define DP(o) DEC(t->pay, K64_VHUF_PAY_BITS, &t->ps, o)

void k64_vhuf_decode(const k64_vhuf_t *t, const u8 *src, u32 nframes, u8 *d) {
  const u16 *q = (const u16 *)src;
  u64 acc = 0;
  u32 cnt = 0;
  for (; nframes; nframes--, d += 9) {
    REFILL(); DH(d[0]); DP(d[1]);
    REFILL(); DP(d[2]); DP(d[3]);
    REFILL(); DP(d[4]); DP(d[5]);
    REFILL(); DP(d[6]); DP(d[7]);
    REFILL(); DP(d[8]);
  }
}
