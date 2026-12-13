// kestrel64-sdk — ULC decoder core (ulc_dec.h). Fixed point: coefficients and samples Q24
// (1.0 = 1 << 24, full-scale PCM16 at 1.0), twiddles and windows Q31.
//
// Per channel and [sub]block: unpack the nybbles into coefficients, DCT-IV (N/2-point complex
// FFT between a pre- and a post-twiddle), then undo the lapping against the previous
// [sub]block with a sine window over the overlap. Subblocks of a split block go through a
// delay line in the lap buffer so the block's output stays N samples per channel. Stereo is
// coded M/S: L = M + S, R = M - S.
#include "ulc_dec.h"

static const int32_t sin_q31[4097] = {
#include "ulc_sin.inc"
};

// sin / cos of k * pi / 8192, k = 0 .. 8192
static inline int32_t sn(int k) { return sin_q31[k <= 4096 ? k : 8192 - k]; }
static inline int32_t cs(int k) { return k <= 4096 ? sin_q31[4096 - k] : -sin_q31[k - 4096]; }

int32_t ulcd_cos(int k) { k &= 16383; return k <= 8192 ? cs(k) : cs(16384 - k); }
int32_t ulcd_sin(int k) { k &= 16383; return k <= 8192 ? sn(k) : -sn(16384 - k); }

// a * b, b Q31: the high word of the product, doubled (mult + mfhi + sll on the VR4300)
static inline int32_t mulq(int32_t a, int32_t b) {
  return (int32_t)(((int64_t)a * b) >> 32) * 2 + 1;      // +1: centres the truncation
}

// m * 2^e, rounded (m small: |m| <= 256, e <= 21)
static inline int32_t scl(int32_t m, int e) {
  if (e >= 0) return m * (1 << e);
  if (e < -30) return 0;
  int32_t a = m < 0 ? -m : m;
  a = (a + (1 << (-e - 1))) >> -e;
  return m < 0 ? -a : a;
}

// ---- bit stream ----------------------------------------------------------------------------------

typedef struct { const uint8_t *p; uint32_t bits; } rd_t;

// Nybbles low first: the low nybble of a byte, then its high nybble.
static inline int nyb(rd_t *r) {
  int x = *r->p;
  r->bits += 4;
  if (!(r->bits & 7)) { x >>= 4; r->p++; }
  return x & 15;
}

#define Q_STOP  (-1)                    // Fh,Eh,Fh: rest zero
#define Q_NOISE (-2)                    // Fh,Fh,Z,Y,X: rest decaying noise

// After an Fh (or at a channel's start): quantizer index 0 .. 28, or a stop code.
static int quant(rd_t *r) {
  int q = nyb(r);
  if (q == 15) return Q_NOISE;
  if (q == 14) q += nyb(r);
  return q == 14 + 15 ? Q_STOP : q;
}


// The coefficients of one [sub]block of n. Coefficient = v * |v| * 2^-(5 + q): Q24 = v|v| << 19 - q.
// Also sums their magnitudes into d->l1 (d->l1_c = c, d->l1_n = n): what a transform hook would
// otherwise read the coefficients again for (ulc_rsp.h's exponent).
// Hot loop: nybbles from a one-byte buffer, coefficient values from a table per quantizer (built
// once), byte-aligned runs of plain coefficient pairs one byte per step (pair_sq), the noise
// generator in a register, the l1 sum in 32 bits per quantizer run.
#define SPECIAL(v) ((0x8103u >> (v)) & 1)       // 0, 1: zero runs, 8: noise, 15: escape
#define NYB() (cnt ? (cnt = 0, (int)(buf >> 4)) : (buf = *p++, cnt = 1, (int)(buf & 15)))

// Per quantizer q (0 .. 28), built once: the coefficient of each nybble (0 for the codes) and
// what its magnitude adds to the l1 sum: v^2 for q <= 19 (the coefficient is v|v| << 19 - q
// exactly: the sum is shifted once, l1_sh), else the rounded magnitude itself (l1_sh 0).
#define NQ 29
static int32_t q_tab[NQ][16];
static uint16_t q_sq[NQ][16];
static uint8_t q_inited;
// Both nybbles of a byte plain coefficients: the sum of their v^2, else 0 (a code among them).
static uint8_t pair_sq[256];

static void q_tabs(void) {
  if (q_inited) return;
  for (int q = 0; q < NQ; q++)
    for (int v = 0; v < 16; v++) {
      int s = (v ^ 8) - 8;
      int32_t x = SPECIAL(v) ? 0 : scl(s < 0 ? -s * s : s * s, 19 - q);
      q_tab[q][v] = x;
      q_sq[q][v] = (uint16_t)(SPECIAL(v) ? 0 : q <= 19 ? s * s : (x < 0 ? -x : x));
    }
  for (int b = 0; b < 256; b++) {
    int v0 = b & 15, v1 = b >> 4, s0 = (v0 ^ 8) - 8, s1 = (v1 ^ 8) - 8;
    pair_sq[b] = (uint8_t)(SPECIAL(v0) | SPECIAL(v1) ? 0 : s0 * s0 + s1 * s1);
  }
  q_inited = 1;
}

static int coefs(ulcd_t *d, int32_t *c, int n, rd_t *r) {
  d->l1_c = 0; d->l1_n = n; d->l1 = 0;
  int q = quant(r);
  if (q == Q_STOP) { for (int i = 0; i < n; i++) c[i] = 0; d->l1_c = c; return 1; }
  if (q < 0) return 0;                                   // a stop with noise needs a quantizer
  const int32_t *tab = q_tab[q];
  const uint16_t *sqt = q_sq[q];
  int sh = q <= 19 ? 19 - q : 0;
  const uint8_t *p = r->p, *p0 = r->p;
  unsigned buf = 0, cnt = 0, odd = (r->bits & 4) != 0;
  if (odd) { buf = *p++; cnt = 1; }                      // the high nybble of this byte is next
  uint64_t l1 = 0;
  uint32_t sq = 0;                                       // this quantizer's run of the l1 sum
  uint32_t seed = d->seed;
  int32_t *cp = c, *ce = c + n;
  for (;;) {
    if (!cnt && q <= 19) {                               // byte aligned: plain coefficient pairs
      while (cp + 2 <= ce) {
        unsigned b = *p, ps = pair_sq[b];
        if (!ps) break;
        p++;
        cp[0] = tab[b & 15]; cp[1] = tab[b >> 4];
        cp += 2;
        sq += ps;
      }
      if (cp == ce) break;
    }
    int v = NYB();
    if (!SPECIAL(v)) {                                   // -7..-2, 2..7: a coefficient
      *cp++ = tab[v];
      sq += sqt[v];
      if (cp == ce) break;
      continue;
    }
    if (v <= 1) {                                        // zero runs: 1..16, 33..288
      int run;
      if (v == 0) run = NYB() + 1;
      else { run = NYB() << 4; run = (run | NYB()) + 33; }
      if (run > ce - cp) return 0;
      int32_t *e = cp + run;
      if (run & 1) *cp++ = 0;
      while (cp < e) { cp[0] = 0; cp[1] = 0; cp += 2; }
      if (cp == ce) break;
      continue;
    }
    if (v == 8) {                                        // noise fill: 16..527 of +-level
      int run = NYB() << 4;
      run |= NYB();
      int x = NYB();
      run = (run << 1 | (x & 1)) + 16;
      int lv = (x >> 1) + 1;
      if (run > ce - cp) return 0;
      int32_t pv = scl(lv * lv, 17 - q);                 // level^2 * quantizer / 4
      l1 += (uint64_t)(uint32_t)run * (uint32_t)(pv < 0 ? -pv : pv);
      int32_t *e = cp + run;
      do {                                               // one generator step: 32 signs
        seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
        uint32_t w = seed;
        int32_t *e2 = e - cp > 32 ? cp + 32 : e;
        while (cp + 4 <= e2) {
          int32_t m0 = (int32_t)w >> 31, m1 = (int32_t)(w << 1) >> 31;
          int32_t m2 = (int32_t)(w << 2) >> 31, m3 = (int32_t)(w << 3) >> 31;
          cp[0] = (pv ^ m0) - m0; cp[1] = (pv ^ m1) - m1;
          cp[2] = (pv ^ m2) - m2; cp[3] = (pv ^ m3) - m3;
          w <<= 4; cp += 4;
        }
        while (cp < e2) { int32_t m = (int32_t)w >> 31; w <<= 1; *cp++ = (pv ^ m) - m; }
      } while (cp < e);
      if (cp == ce) break;
      continue;
    }
    // Fh: quantizer change or stop (quant() over the local reader)
    int nq = NYB();
    if (nq == 14) { nq += NYB(); if (nq == 14 + 15) nq = Q_STOP; }
    else if (nq == 15) nq = Q_NOISE;
    if (nq >= 0) {
      l1 += (uint64_t)sq << sh;
      sq = 0;
      q = nq; tab = q_tab[q]; sqt = q_sq[q]; sh = q <= 19 ? 19 - q : 0;
      continue;
    }
    if (nq == Q_NOISE) {                                 // exponentially decaying noise to the end
      int lv = NYB() + 1;
      int m = NYB() << 4;
      m |= NYB();
      int32_t pv = scl(lv * lv, 21 - q);                 // Q30: level^2 * quantizer / 16
      int32_t dec = 0x7FFFFFFF - m * m * (1 << 12);      // Q31: 1 - m^2 * 2^-19
      // The magnitude decays on its own (mulq is sign symmetric: the magnitudes the sign-folded
      // chain had), the signs come 32 per generator step: no serial chain through the sign.
      int32_t av = pv;
      while (cp < ce) {                                  // |x| < 2^23: 32 of them sum in 32 bits
        seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
        uint32_t w = seed, a = 0;
        int32_t *e = ce - cp > 32 ? cp + 32 : ce;
        while (cp + 2 <= e) {
          int32_t x0 = (av + 32) >> 6;
          av = mulq(av, dec);
          int32_t x1 = (av + 32) >> 6;
          av = mulq(av, dec);
          int32_t m0 = (int32_t)w >> 31, m1 = (int32_t)(w << 1) >> 31;
          cp[0] = (x0 ^ m0) - m0; cp[1] = (x1 ^ m1) - m1;
          a += (uint32_t)(x0 + x1);
          w <<= 2; cp += 2;
        }
        if (cp < e) {
          int32_t x0 = (av + 32) >> 6, m0 = (int32_t)w >> 31;
          av = mulq(av, dec);
          *cp++ = (x0 ^ m0) - m0;
          a += (uint32_t)x0;
        }
        l1 += a;
      }
      break;
    }
    while (cp < ce) *cp++ = 0;                           // Q_STOP
    break;
  }
  l1 += (uint64_t)sq << sh;
  d->seed = seed;
  // back to the stream reader: nybbles taken = loaded - left in buf
  uint32_t used = 2 * (uint32_t)(p - p0) - odd - cnt;
  r->bits += 4 * used;
  r->p = cnt ? p - 1 : p;
  d->l1 = l1; d->l1_c = c;
  return 1;
}
#undef NYB

// ---- transform -----------------------------------------------------------------------------------

// d->tw: FFT twiddles of the largest FFT (ULCD_MAXN / 2 points), cos and sin of
// 2 pi j / (MAXN / 2) interleaved, j < MAXN / 4; a stage of len points takes every
// (MAXN / 2 / len)th. d->pre_t, post_t, win_t: cos, sin pairs of the full-size block
// (n = ov = ULCD_MAXN, angle unit pi / 8192): pre-twiddle 4h + 1, post-twiddle 4h,
// window 2j + 1. All filled by ulcd_init.

#define CHUNK 256

// One radix-2 stage of len points over cnt points of z (complex, interleaved). len 4 also does
// the len 2 stage; neither needs a multiply (twiddles 1 and -i).
static void fft_stage(const int32_t *tw, int32_t *z, int cnt, int len) {
  if (len == 4) {
    for (int i = 0; i < cnt; i += 4) {
      int32_t *a = &z[2 * i];
      int32_t ar = a[0] + a[2], ai = a[1] + a[3], br = a[0] - a[2], bi = a[1] - a[3];
      int32_t cr = a[4] + a[6], ci = a[5] + a[7], dr = a[4] - a[6], di = a[5] - a[7];
      a[0] = ar + cr; a[1] = ai + ci; a[4] = ar - cr; a[5] = ai - ci;
      a[2] = br + di; a[3] = bi - dr; a[6] = br - di; a[7] = bi + dr;
    }
    return;
  }
  int half = len / 2, step = 2 * (ULCD_MAXN / 2 / len);
  for (int i = 0; i < cnt; i += len) {
    int32_t *p = &z[2 * i], *q = p + 2 * half;
    int32_t tr = q[0], ti = q[1];                       // j = 0: twiddle 1
    q[0] = p[0] - tr; q[1] = p[1] - ti;
    p[0] += tr; p[1] += ti;
    const int32_t *w = tw + step;
    for (int j = 1; j < half; j++, w += step) {
      p += 2; q += 2;
      int32_t c = w[0], s = w[1];                       // e^(-2 pi i j / len) = c - i s
      tr = mulq(q[0], c) + mulq(q[1], s);
      ti = mulq(q[1], c) - mulq(q[0], s);
      q[0] = p[0] - tr; q[1] = p[1] - ti;
      p[0] += tr; p[1] += ti;
    }
  }
}

// Butterfly p, q with twiddle w (cos, sin; 0 = twiddle 1, no multiply).
static inline void bfly(int32_t *p, int32_t *q, const int32_t *w) {
  int32_t tr = q[0], ti = q[1];
  if (w) {
    tr = mulq(q[0], w[0]) + mulq(q[1], w[1]);
    ti = mulq(q[1], w[0]) - mulq(q[0], w[1]);
  }
  q[0] = p[0] - tr; q[1] = p[1] - ti;
  p[0] += tr; p[1] += ti;
}

// The radix-2 stages of len / 2 and len points in one pass (the same butterflies, so the same
// result as two fft_stage calls): each quarter-apart quad is loaded and stored once.
static inline void quad(int32_t *a, int32_t *b, int32_t *c, int32_t *e, const int32_t *w2,
                        const int32_t *w1, const int32_t *w3) {
  bfly(a, b, w2); bfly(c, e, w2);
  bfly(a, c, w1); bfly(b, e, w3);
}

static void fft_stage2(const int32_t *tw, int32_t *z, int cnt, int len) {
  int q4 = len / 4, s1 = 2 * (ULCD_MAXN / 2 / len), s2 = 2 * s1;
  for (int i = 0; i < cnt; i += len) {
    int32_t *a = &z[2 * i], *b = a + 2 * q4, *c = b + 2 * q4, *e = c + 2 * q4;
    quad(a, b, c, e, 0, 0, tw + q4 * s1);               // j = 0: twiddle 1 but for b, e
    const int32_t *w2 = tw, *w1 = tw, *w3 = tw + q4 * s1;
    for (int j = 1; j < q4; j++) {
      a += 2; b += 2; c += 2; e += 2;
      w2 += s2; w1 += s1; w3 += s1;
      quad(a, b, c, e, w2, w1, w3);
    }
  }
}

// DCT-IV of n coefficients (unscaled): y[k] = sum x[i] cos(pi / n (i + 1/2)(k + 1/2)).
// v[h] = (x[2h] + i x[n-1-2h]) e^(-i pi (4h+1) / 4n); V = FFT(v); u[h] = V[h] e^(-i pi h / n);
// y[2h] = Re u[h], y[n-1-2h] = -Im u[h].
// dct4_fft: everything up to the post-twiddle (V in d->fft); dct4: all of it.
static void dct4_fft(ulcd_t *d, const int32_t *x, int n) {
  int m = n / 2, u = 2048 / n;                          // angle unit: pi / 8192
  int32_t *z = d->fft;
  const int32_t *pt = n == ULCD_MAXN ? d->pre_t : 0;
  for (int h = 0, j = 0; h < m; h++) {
    int32_t a = x[2 * h], b = x[n - 1 - 2 * h], c, s;
    if (pt) { c = pt[2 * h]; s = pt[2 * h + 1]; }
    else { int k = (4 * h + 1) * u; c = cs(k); s = sn(k); }
    z[2 * j] = mulq(a, c) + mulq(b, s);
    z[2 * j + 1] = mulq(b, c) - mulq(a, s);
    // j = bit reverse of h + 1 (log2 m bits)
    int bit = m >> 1;
    while (j & bit) { j ^= bit; bit >>= 1; }
    j |= bit;
  }
  // The stages up to CHUNK points run chunk by chunk (2 KB, stays in the 8 KB data cache), the
  // larger ones as whole passes, two stages per pass where they can.
  int ch = m < CHUNK ? m : CHUNK;
  for (int b = 0; b < m; b += ch) {
    fft_stage(d->tw, z + 2 * b, ch, 4);
    for (int len = 8; len <= ch; len <<= 1) {
      if (len * 2 <= ch) fft_stage2(d->tw, z + 2 * b, ch, len <<= 1);
      else fft_stage(d->tw, z + 2 * b, ch, len);
    }
  }
  for (int len = ch * 2; len <= m; len <<= 1) {
    if (len * 2 <= m) fft_stage2(d->tw, z, m, len <<= 1);
    else fft_stage(d->tw, z, m, len);
  }
}

static void dct4_cpu(ulcd_t *d, const int32_t *x, int32_t *y, int n) {
  int m = n / 2, u = 2048 / n;
  const int32_t *z = d->fft, *pt = n == ULCD_MAXN ? d->post_t : 0;
  dct4_fft(d, x, n);
  for (int h = 0; h < m; h++) {
    int32_t c, s, re = z[2 * h], im = z[2 * h + 1];
    if (pt) { c = pt[2 * h]; s = pt[2 * h + 1]; }
    else { int k = 4 * h * u; c = cs(k); s = sn(k); }
    y[2 * h] = mulq(re, c) + mulq(im, s);
    y[n - 1 - 2 * h] = mulq(re, s) - mulq(im, c);
  }
}

static inline int16_t pcm(int32_t x) {
  x = (x + 256) >> 9;                                   // Q24 -> Q15
  return (int16_t)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
}

// dct_end of handle h: where the transform is (y, or the hook's own memory)
static const int32_t *dct_wait(ulcd_t *d, int32_t *y, int n, int h) {
  d->dct_out = y;
  d->dct_end(d->dct_ctx, y, n, h);
  return d->dct_out;
}

static void dct4(ulcd_t *d, const int32_t *x, int32_t *y, int n) {
  if (d->dct_start) {
    int h = d->dct_start(d->dct_ctx, x, n);
    if (h != ULCD_DCT_CPU) {
      const int32_t *t = dct_wait(d, y, n, h);
      if (t != y) for (int i = 0; i < n; i++) y[i] = t[i];
      return;
    }
  }
  dct4_cpu(d, x, y, n);
}

// n samples to `out` from the lap of the last [sub]block (lap[0 .. n/2), kept reversed) and
// this one's transform t, a sine window over `ov` samples of overlap; the lap becomes the
// first half of t.
// With l (ms_lapwin): out is the mid channel's samples and the result is the side channel,
// mixed straight into l = pcm(mid + side), r = pcm(mid - side) instead of being stored.
#define EMIT(i, v)                                                     \
  do {                                                                 \
    int32_t v_ = (v);                                                  \
    if (l) { l[i] = pcm(out[i] + v_); r[i] = pcm(out[i] - v_); }       \
    else out[i] = v_;                                                  \
  } while (0)

static inline __attribute__((always_inline)) void lapwin_x(ulcd_t *d, int32_t *out, const int32_t *t,
                                                           int32_t *lap, int n, int ov, int16_t *l, int16_t *r) {
  int flat = (n - ov) / 2, i = 0;
  for (; i < flat; i++) {
    EMIT(i, lap[n / 2 - 1 - i]);
    EMIT(n - 1 - i, t[n / 2 + i]);
  }
  if (ov) {
    int u = 2048 / ov;
    const int32_t *wt = ov == ULCD_MAXN ? d->win_t : 0;
    for (int j = 0; i < n / 2; i++, j++) {             // window angle (j + 1/2) / ov * pi / 2
      int32_t c, s, a = lap[n / 2 - 1 - i], b = t[n / 2 + i];
      if (wt) { c = wt[2 * j]; s = wt[2 * j + 1]; }
      else { int k = (2 * j + 1) * u; c = cs(k); s = sn(k); }
      EMIT(i, mulq(a, c) - mulq(b, s));
      EMIT(n - 1 - i, mulq(a, s) + mulq(b, c));
    }
  }
  for (i = 0; i < n / 2; i++) lap[i] = t[i];
}
#undef EMIT

static void lapwin(ulcd_t *d, int32_t *out, const int32_t *t, int32_t *lap, int n, int ov) {
  lapwin_x(d, out, t, lap, n, ov, 0, 0);
}

static void ms_lapwin(ulcd_t *d, const int32_t *mid, const int32_t *t, int32_t *lap, int n, int ov,
                      int16_t *l, int16_t *r) {
  lapwin_x(d, (int32_t *)mid, t, lap, n, ov, l, r);
}

// One [sub]block of n: its transform, then lapwin.
static void imdct(ulcd_t *d, int32_t *out, const int32_t *x, int32_t *lap, int n, int ov) {
  dct4(d, x, d->dct, n);
  lapwin(d, out, d->dct, lap, n, ov);
}

// Subblocks per window code (high nybble): 4 bits each, low first: bits 0..2 = shift of the
// size (n >> shift), bit 3 = the transient subblock (gets the overlap scaling).
static const uint16_t pattern[16] = {
  0x0000, 0x0008, 0x0019, 0x0091, 0x012A, 0x01A2, 0x02A1, 0x0A21,
  0x123B, 0x12B3, 0x13B2, 0x1B32, 0x23B1, 0x2B31, 0x3B21, 0xB321,
};

int ulcd_init(ulcd_t *d, int n, int nch) {
  if (n < 256 || n > ULCD_MAXN || (n & (n - 1)) || nch < 1 || nch > ULCD_MAXCH) return 0;
  q_tabs();
  d->n = n; d->nch = nch; d->last_sub = 0; d->seed = 1234567;   // dct_start/end: the caller's
  for (int j = 0, u = 16384 / (ULCD_MAXN / 2); j < ULCD_MAXN / 4; j++) {
    d->tw[2 * j] = cs(j * u);
    d->tw[2 * j + 1] = sn(j * u);
  }
  for (int h = 0, u = 2048 / ULCD_MAXN; h < ULCD_MAXN / 2; h++) {
    d->pre_t[2 * h] = cs((4 * h + 1) * u); d->pre_t[2 * h + 1] = sn((4 * h + 1) * u);
    d->post_t[2 * h] = cs(4 * h * u); d->post_t[2 * h + 1] = sn(4 * h * u);
    d->win_t[2 * h] = cs((2 * h + 1) * u); d->win_t[2 * h + 1] = sn((2 * h + 1) * u);
  }
  for (int c = 0; c < ULCD_MAXCH; c++)
    for (int i = 0; i < ULCD_MAXN / 2; i++) d->lap[c][i] = 0;
  return 1;
}

static int block_begin(ulcd_t *d, const uint8_t *src);
int ulcd_block_begin(ulcd_t *d, const uint8_t *src) { return block_begin(d, src); }

const int32_t *ulcd_win(ulcd_t *d, int ov, int32_t *buf) {
  if (ov == ULCD_MAXN) return d->win_t;
  for (int j = 0, u = 2048 / ov; j < ov / 2; j++) {
    int k = (2 * j + 1) * u;
    buf[2 * j] = cs(k); buf[2 * j + 1] = sn(k);
  }
  return buf;
}

int ulcd_block_split(const uint8_t *src) {
  rd_t rd = { src, 0 };
  int w = nyb(&rd);
  w |= (w & 8) ? nyb(&rd) << 4 : 1 << 4;
  return (pattern[w >> 4] & 7) != 0;
}

static int sub_blocks(ulcd_t *d, rd_t *rd, int w, int bn, int defer);
static int32_t *sub_win(ulcd_t *d, int32_t *dst, int32_t *dec, int32_t *lap, int bn, int sub, int ov);
static void mixout(const ulcd_t *d, int16_t *l, int16_t *r, int bn);

static int block_begin(ulcd_t *d, const uint8_t *src) {
  rd_t rd = { src, 0 };
  int bn = d->n;
  int w = nyb(&rd);
  w |= (w & 8) ? nyb(&rd) << 4 : 1 << 4;
  if (d->nch != 2 || !d->dct_start) return -1;
  if (pattern[w >> 4] & 7) {
    int r0 = sub_blocks(d, &rd, w, bn, 1);
    if (r0 < 0) { d->a_sub = 1 << 20; return 0; }
    d->last_sub = r0;
    return (int)((rd.bits + 7) / 8);
  }
  d->a_sub = 0;
  int ov = pattern[w >> 4] ? bn >> (w & 7) : bn;
  if (ov > d->last_sub) ov = d->last_sub;
  d->a_ov = ov;
  d->a_h0 = d->a_h1 = ULCD_DCT_CPU;
  d->last_sub = bn;
  if (!coefs(d, d->coef, bn, &rd)) return 0;
  d->a_h0 = d->dct_start(d->dct_ctx, d->coef, bn);
  if (!coefs(d, d->fft, bn, &rd)) {          // the first transform is in flight: settle it before failing
    (void)dct_wait(d, d->dct, bn, d->a_h0);
    return 0;
  }
  d->a_h1 = d->dct_start(d->dct_ctx, d->fft, bn);
  return (int)((rd.bits + 7) / 8);
}

void ulcd_block_end(ulcd_t *d, int16_t *l, int16_t *r) {
  int bn = d->n;
  if (d->a_sub) {
    int psub = d->a_sub & 0xffff, pch = d->a_sub >> 17 & 1;
    if (psub) {
      int32_t *px = d->a_sub >> 16 & 1 ? d->fft : d->coef;
      const int32_t *t = dct_wait(d, d->dct, psub, d->a_h0);
      if (t != d->dct) for (int i = 0; i < psub; i++) d->dct[i] = t[i];
      sub_win(d, d->out[pch] + bn - psub, px, d->lap[pch], bn, psub, d->a_ov);
    }
    mixout(d, l, r, bn);
    return;
  }
  const int32_t *t = dct_wait(d, d->coef, bn, d->a_h0);
  lapwin(d, d->out[0], t, d->lap[0], bn, d->a_ov);
  t = dct_wait(d, d->fft, bn, d->a_h1);
  ms_lapwin(d, d->out[0], t, d->lap[1], bn, d->a_ov, l, r);
}

// Windows a subblock whose transform is in d->dct: the output comes from the delay line in
// lap[bn/2 - sub .. bn/2) (reversed), which is refilled; dec (its spent coefficients) is scratch.
static int32_t *sub_win(ulcd_t *d, int32_t *dst, int32_t *dec, int32_t *lap, int bn, int sub, int ov) {
  lapwin(d, dec, d->dct, lap, sub, ov);
  int avail = (bn - sub) / 2, k;
  int32_t *ld = lap + bn / 2;
  const int32_t *ls = ld;
  if (sub <= avail) {
    for (k = 0; k < sub; k++) *dst++ = *--ls;
    for (; k < avail; k++) *--ld = *--ls;
    for (k = 0; k < sub; k++) *--ld = *dec++;
  } else {
    for (k = 0; k < avail; k++) *dst++ = *--ls;
    for (; k < sub; k++) *dst++ = *dec++;
    for (k = 0; k < avail; k++) *--ld = *dec++;
  }
  return dst;
}

// A block of subblocks with a transform hook: subblock i's coefficients are unpacked while
// subblock i - 1's transform runs (coef / fft in turn), then i - 1 is windowed and i started.
// Same results as the loop in ulcd_block. Returns the last subblock size, -1 on a bad block.
static int sub_blocks(ulcd_t *d, rd_t *rd, int w, int bn, int defer) {
  int32_t *buf[2] = { d->coef, d->fft }, *dst[2] = { d->out[0], d->out[1] };
  int32_t *px = 0;                                     // the transform in flight: its input,
  int pch = 0, psub = 0, pov = 0, ph = 0, cur = 0, last = 0, bad = 0;   // channel, size, ...
  for (int ch = 0; ch < d->nch && !bad; ch++) {
    unsigned pat = pattern[w >> 4];
    last = d->last_sub;
    do {
      int sub = bn >> (pat & 7), ov = sub;
      if (pat & 8) ov >>= w & 7;
      if (ov > last) ov = last;
      last = sub;
      int32_t *x = buf[cur];
      if (!coefs(d, x, sub, rd)) { bad = 1; break; }
      if (px) {                                        // finish the one in flight
        const int32_t *t = dct_wait(d, d->dct, psub, ph);
        if (t != d->dct) for (int i = 0; i < psub; i++) d->dct[i] = t[i];
        dst[pch] = sub_win(d, dst[pch], px, d->lap[pch], bn, psub, pov);
        px = 0;
      }
      int h = d->dct_start(d->dct_ctx, x, sub);
      if (h == ULCD_DCT_CPU) {                         // dct4_cpu uses fft: x not there
        if (x != d->coef) { for (int i = 0; i < sub; i++) d->coef[i] = x[i]; x = d->coef; }
        dct4_cpu(d, x, d->dct, sub);
        dst[ch] = sub_win(d, dst[ch], x, d->lap[ch], bn, sub, ov);
        cur = 0;
      } else {
        px = x; pch = ch; psub = sub; pov = ov; ph = h;
        cur ^= 1;
      }
    } while (pat >>= 4);
  }
  d->a_sub = 1 << 20;
  if (px) {
    if (defer && !bad) {                               // left to ulcd_block_end
      d->a_sub |= pch << 17 | (px == d->fft) << 16 | psub;
      d->a_h0 = ph; d->a_ov = pov;
      return last;
    }
    const int32_t *t = dct_wait(d, d->dct, psub, ph);
    if (t != d->dct) for (int i = 0; i < psub; i++) d->dct[i] = t[i];
    if (!bad) sub_win(d, dst[pch], px, d->lap[pch], bn, psub, pov);
  }
  return bad ? -1 : last;
}

static void mixout(const ulcd_t *d, int16_t *l, int16_t *r, int bn) {
  const int32_t *a = d->out[0], *b = d->out[1];
  if (d->nch == 2) {
    for (int i = 0; i < bn; i++) { l[i] = pcm(a[i] + b[i]); r[i] = pcm(a[i] - b[i]); }
  } else {
    for (int i = 0; i < bn; i++) l[i] = pcm(a[i]);
  }
}

int ulcd_block(ulcd_t *d, const uint8_t *src, int16_t *l, int16_t *r) {
  rd_t rd = { src, 0 };
  int bn = d->n, last = d->last_sub;
  int w = nyb(&rd);
  w |= (w & 8) ? nyb(&rd) << 4 : 1 << 4;
  if (d->nch == 2 && !(pattern[w >> 4] & ~8u) && d->dct_start) {
    // Two whole blocks, transforms elsewhere: channel 0's runs while the CPU unpacks channel 1,
    // channel 1's while it windows channel 0. Same order of work on the data as below.
    int ov = pattern[w >> 4] ? bn >> (w & 7) : bn, h0, h1;
    if (ov > last) ov = last;
    if (!coefs(d, d->coef, bn, &rd)) return 0;
    h0 = d->dct_start(d->dct_ctx, d->coef, bn);
    if (h0 != ULCD_DCT_CPU) {
      // channel 1's coefficients in fft (unused here): the hook may read x until dct_end
      int ok = coefs(d, d->fft, bn, &rd);
      const int32_t *t = dct_wait(d, d->dct, bn, h0);
      if (!ok) return 0;
      h1 = d->dct_start(d->dct_ctx, d->fft, bn);
      lapwin(d, d->out[0], t, d->lap[0], bn, ov);
      if (h1 != ULCD_DCT_CPU) t = dct_wait(d, d->dct, bn, h1);
      else {                                            // (not with a hook that takes h0's size)
        for (int i = 0; i < bn; i++) d->coef[i] = d->fft[i];
        dct4_cpu(d, d->coef, d->dct, bn);
        t = d->dct;
      }
      ms_lapwin(d, d->out[0], t, d->lap[1], bn, ov, l, r);
      d->last_sub = bn;
      return (int)((rd.bits + 7) / 8);
    } else {                                            // the hook declined this size
      dct4_cpu(d, d->coef, d->dct, bn);
      lapwin(d, d->out[0], d->dct, d->lap[0], bn, ov);
      if (!coefs(d, d->coef, bn, &rd)) return 0;
      imdct(d, d->out[1], d->coef, d->lap[1], bn, ov);
    }
    last = bn;
    goto mix;
  }
  if (d->dct_start && (pattern[w >> 4] & 7)) {
    int r0 = sub_blocks(d, &rd, w, bn, 0);
    if (r0 < 0) return 0;
    last = r0;
    goto mix;
  }
  for (int ch = 0; ch < d->nch; ch++) {
    int32_t *dst = d->out[ch], *lap = d->lap[ch];
    unsigned pat = pattern[w >> 4];
    last = d->last_sub;
    do {
      int sub = bn >> (pat & 7);
      if (!coefs(d, d->coef, sub, &rd)) return 0;
      int ov = sub;
      if (pat & 8) ov >>= w & 7;
      if (ov > last) ov = last;
      last = sub;
      if (sub == bn) {                                  // whole block
        if (ch == 1) {                                  // side channel: mixed as it is windowed
          dct4(d, d->coef, d->dct, bn);
          ms_lapwin(d, d->out[0], d->dct, lap, bn, ov, l, r);
          d->last_sub = last;
          return (int)((rd.bits + 7) / 8);
        }
        imdct(d, dst, d->coef, lap, sub, ov);
        break;
      }
      // a subblock: output from the delay line in lap[sub/2 .. bn/2) (reversed), refill it
      int32_t *dec = d->coef;                          // the coefficients are spent once transformed
      imdct(d, dec, d->coef, lap, sub, ov);
      int avail = (bn - sub) / 2, k;
      int32_t *ld = lap + bn / 2;
      const int32_t *ls = ld;
      if (sub <= avail) {
        for (k = 0; k < sub; k++) *dst++ = *--ls;
        for (; k < avail; k++) *--ld = *--ls;
        for (k = 0; k < sub; k++) *--ld = *dec++;
      } else {
        for (k = 0; k < avail; k++) *dst++ = *--ls;
        for (; k < sub; k++) *dst++ = *dec++;
        for (k = 0; k < avail; k++) *--ld = *dec++;
      }
    } while (pat >>= 4);
  }
mix:
  d->last_sub = last;
  mixout(d, l, r, bn);
  return (int)((rd.bits + 7) / 8);
}
