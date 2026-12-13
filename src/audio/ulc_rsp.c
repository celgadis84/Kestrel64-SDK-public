// kestrel64-sdk — ULC DCT-IV on the RSP: tables, the CPU halves, and the C model of the ucode
// (ulc_rsp.h). The model follows src/rsp/kulc.S operation for operation: every product is
//   32-bit value (hi, lo) x Q15 twiddle, two of them summed, doubled in the 48-bit accumulator
//   (the 4 multiply-accumulates run twice), the middle 32 bits taken: (2 (a c + b s)) >> 16
// and every sum is a 32-bit add (vaddc / vadd). The input is scaled so the sum of |x| stays
// under 2^30: no stage can overflow, so no stage scales.
#include "ulc_rsp.h"
#include "ulc_dec.h"

#define ROW 32                          // s16 per data row
#define TROW 16                         // s16 per table row

static int bitrev(int j, int m) {
  int r = 0;
  for (int b = 1; b < m; b <<= 1) { r = r << 1 | (j & 1); j >>= 1; }
  return r;
}

static int16_t q15(int32_t v) {         // Q31 -> Q15, |x| <= 32767
  int64_t x = ((int64_t)v + 0x8000) >> 16;
  return (int16_t)(x > 32767 ? 32767 : x < -32767 ? -32767 : x);
}

// Table row: cos, sin of angle k * pi / 8192 per lane (the transform takes c - i s).
static void trow(int16_t *t, const int *k) {
  for (int l = 0; l < 8; l++) { t[l] = q15(ulcd_cos(k[l])); t[8 + l] = q15(ulcd_sin(k[l])); }
}

uint32_t ulcr_bytes(int maxn) {
  uint32_t b = 3 * (uint32_t)(maxn / 16) * ROW * 2 + 64;
  for (int s = 0; s < ULCR_NSZ && (maxn >> s) >= ULCR_MINN; s++) b += 3 * (uint32_t)(maxn >> s) / 16 * TROW * 2;
  return b;
}

void ulcr_init(ulcr_t *r, int maxn, void *mem) {
  int16_t *p = mem;
  r->maxn = maxn;
  r->in = p; p += maxn / 16 * ROW;
  r->mid = p; p += maxn / 16 * ROW;
  r->out = p; p += maxn / 16 * ROW;
  r->stage = p; p += 32;
  for (int j = 0; j < 16; j++) { r->stage[j] = q15(ulcd_cos(j * 512)); r->stage[16 + j] = q15(ulcd_sin(j * 512)); }
  for (int s = 0; s < ULCR_NSZ; s++) {
    int n = maxn >> s, m = n / 2;
    r->pre[s] = r->inter[s] = r->post[s] = 0;
    if (n < ULCR_MINN) continue;
    int m1 = ulcr_m1(n), m2 = m / m1, k[8];
    r->pre[s] = p; p += m / 8 * TROW;
    r->inter[s] = p; p += m / 8 * TROW;
    r->post[s] = p; p += m / 8 * TROW;
    for (int g = 0; g < m2 / 8; g++)
      for (int i = 0; i < m1; i++) {                    // i: n1 for pre, the slot for inter
        for (int l = 0; l < 8; l++) k[l] = (4 * (m2 * i + 8 * g + l) + 1) * (1024 / m);   // pi (4h+1) / 4n
        trow(r->pre[s] + (g * m1 + i) * TROW, k);
        for (int l = 0; l < 8; l++)                       // 2 pi n2 k1 / m
          k[l] = (8 * g + l) * bitrev(i, m1) % m * (16384 / m);
        trow(r->inter[s] + (g * m1 + i) * TROW, k);
      }
    for (int kb = 0; kb < m1 / 8; kb++)
      for (int j = 0; j < m2; j++) {
        for (int l = 0; l < 8; l++) k[l] = (8 * kb + l + m1 * bitrev(j, m2)) * (4096 / m);  // pi k / n
        trow(r->post[s] + (kb * m2 + j) * TROW, k);
      }
  }
}

// ---- CPU halves ----------------------------------------------------------------------------------

static inline void put(int16_t *row, int lane, int plane, int32_t v) {
  row[plane * 16 + lane] = (int16_t)(v >> 16);
  row[plane * 16 + 8 + lane] = (int16_t)(uint16_t)v;
}

static inline int32_t get(const int16_t *row, int lane, int plane) {
  return (int32_t)((uint32_t)(uint16_t)row[plane * 16 + lane] << 16 | (uint16_t)row[plane * 16 + 8 + lane]);
}

// Rows as 32-bit words: lanes 2p, 2p + 1 of one plane per word; the even lane is the high half
// on the console (big endian), the low half on a little-endian host.
typedef uint32_t __attribute__((may_alias)) ulcr_w;
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define PK(ev, od) ((uint32_t)(ev) << 16 | ((uint32_t)(od) & 0xFFFF))
#define EV(w) ((w) >> 16)
#define OD(w) ((w) & 0xFFFF)
#else
#define PK(ev, od) ((uint32_t)(od) << 16 | ((uint32_t)(ev) & 0xFFFF))
#define EV(w) ((w) & 0xFFFF)
#define OD(w) ((w) >> 16)
#endif

int ulcr_exp(const int32_t *x, int n) {
  uint64_t l1 = 0;
  for (int i = 0; i < n; i++) l1 += (uint32_t)(x[i] < 0 ? -x[i] : x[i]);
  return ulcr_exp_l1(l1);
}

int ulcr_exp_l1(uint64_t l1) {
  if (!l1) return ULCR_ZERO;
  int e = 0;
  while (l1 >= (1u << 30)) { l1 >>= 1; e--; }
  while (l1 < (1u << 29) && e < 24) { l1 <<= 1; e++; }
  return e;
}

int ulcr_prep(ulcr_t *r, const int32_t *x, int n) {
  int e = ulcr_exp(x, n);
  if (e == ULCR_ZERO) return e;
  // v << e, or (v + rnd) >> -e, as one expression: ((v << sl) + rnd) >> sr
  int sl = e > 0 ? e : 0, sr = e < 0 ? -e : 0;
  int32_t rnd = sr ? 1 << (sr - 1) : 0;
  const int32_t *xa = x, *xb = x + n - 1;
  ulcr_w *w = (ulcr_w *)r->in;
  for (int g = 0; g < n / 16; g++, w += ROW / 2, xa += 16, xb -= 16)
    for (int p = 0; p < 4; p++) {                      // lanes 2p, 2p + 1
      int32_t a0 = (int32_t)(((uint32_t)xa[4 * p] << sl) + rnd) >> sr;
      int32_t a1 = (int32_t)(((uint32_t)xa[4 * p + 2] << sl) + rnd) >> sr;
      int32_t b0 = (int32_t)(((uint32_t)xb[-4 * p] << sl) + rnd) >> sr;
      int32_t b1 = (int32_t)(((uint32_t)xb[-4 * p - 2] << sl) + rnd) >> sr;
      w[p] = PK((uint32_t)a0 >> 16, (uint32_t)a1 >> 16);                 // re hi
      w[4 + p] = PK(a0, a1);                                             // re lo
      w[8 + p] = PK((uint32_t)b0 >> 16, (uint32_t)b1 >> 16);             // im hi
      w[12 + p] = PK(b0, b1);                                            // im lo
    }
  return e;
}

void ulcr_fetch(const ulcr_t *r, int32_t *y, int n, int e) {
  if (e == ULCR_ZERO) { for (int i = 0; i < n; i++) y[i] = 0; return; }
  int m = n / 2, m1 = ulcr_m1(n), m2 = m / m1;
  int sl = e < 0 ? -e : 0, sr = e > 0 ? e : 0;
  int32_t rnd = sr ? 1 << (sr - 1) : 0;
  for (int j = 0; j < m2; j++) {
    int jr = m1 * bitrev(j, m2);
    for (int kb = 0; kb < m1 / 8; kb++) {
      const ulcr_w *w = (const ulcr_w *)(r->out + (kb * m2 + j) * ROW);
      int32_t *ya = y + 2 * (8 * kb + jr), *yb = y + n - 1 - 2 * (8 * kb + jr);
      for (int p = 0; p < 4; p++) {
        uint32_t ah = w[p], al = w[4 + p], bh = w[8 + p], bl = w[12 + p];
        uint32_t a0 = EV(ah) << 16 | EV(al), a1 = OD(ah) << 16 | OD(al);
        uint32_t b0 = EV(bh) << 16 | EV(bl), b1 = OD(bh) << 16 | OD(bl);
        ya[4 * p] = (int32_t)((a0 << sl) + rnd) >> sr;
        ya[4 * p + 2] = (int32_t)((a1 << sl) + rnd) >> sr;
        yb[-4 * p] = (int32_t)((b0 << sl) + rnd) >> sr;
        yb[-4 * p - 2] = (int32_t)((b1 << sl) + rnd) >> sr;
      }
    }
  }
}

// ---- the ucode in C ------------------------------------------------------------------------------

// (2 (a c + b s)) >> 16: the accumulator's middle and high words after the doubled MACs
static inline int32_t mac2(int32_t a, int c, int32_t b, int s) {
  int64_t acc = 2 * ((int64_t)a * c + (int64_t)b * s);
  return (int32_t)(acc >> 16);
}

// (re + i im) (c - i s)
static inline void cmul(int32_t *re, int32_t *im, int c, int s) {
  int32_t r = mac2(*re, c, *im, s), i = mac2(*im, c, *re, -s);
  *re = r; *im = i;
}

// Radix-2 decimation in frequency over z[0 .. len) (natural in, bit reversed out), twiddle
// W_len^j = stage[j * 32 / len]; j = 0 has no multiply.
static void dif(int32_t *zr, int32_t *zi, int len, const int16_t *stage) {
  for (int L = len; L >= 2; L >>= 1) {
    int half = L / 2, st = 32 / L;
    for (int b = 0; b < len; b += L)
      for (int j = 0; j < half; j++) {
        int p = b + j, q = p + half;
        int32_t dr = (int32_t)((uint32_t)zr[p] - (uint32_t)zr[q]), di = (int32_t)((uint32_t)zi[p] - (uint32_t)zi[q]);
        zr[p] = (int32_t)((uint32_t)zr[p] + (uint32_t)zr[q]);
        zi[p] = (int32_t)((uint32_t)zi[p] + (uint32_t)zi[q]);
        if (j) cmul(&dr, &di, stage[j * st], stage[16 + j * st]);
        zr[q] = dr; zi[q] = di;
      }
  }
}

void ulcr_model(ulcr_t *r, int n) {
  int m = n / 2, m1 = ulcr_m1(n), m2 = m / m1, s = 0;
  while ((r->maxn >> s) != n) s++;
  const int16_t *pre = r->pre[s], *inter = r->inter[s], *post = r->post[s];
  int32_t zr[32], zi[32];
  // step A: per group of 8 columns n2, per lane: M1-point FFT over n1
  for (int g = 0; g < m2 / 8; g++)
    for (int l = 0; l < 8; l++) {
      for (int n1 = 0; n1 < m1; n1++) {
        const int16_t *row = r->in + (n1 * (m2 / 8) + g) * ROW, *t = pre + (g * m1 + n1) * TROW;
        zr[n1] = get(row, l, 0); zi[n1] = get(row, l, 1);
        cmul(&zr[n1], &zi[n1], t[l], t[8 + l]);
      }
      dif(zr, zi, m1, r->stage);
      for (int j = 0; j < m1; j++) {
        const int16_t *t = inter + (g * m1 + j) * TROW;
        cmul(&zr[j], &zi[j], t[l], t[8 + l]);
        int k1 = bitrev(j, m1);
        int16_t *row = r->mid + ((k1 >> 3) * m2 + 8 * g + l) * ROW;
        put(row, k1 & 7, 0, zr[j]);
        put(row, k1 & 7, 1, zi[j]);
      }
    }
  // step B: per block of 8 rows k1, per lane: M2-point FFT over n2, post-twiddle
  for (int kb = 0; kb < m1 / 8; kb++)
    for (int l = 0; l < 8; l++) {
      for (int n2 = 0; n2 < m2; n2++) {
        const int16_t *row = r->mid + (kb * m2 + n2) * ROW;
        zr[n2] = get(row, l, 0); zi[n2] = get(row, l, 1);
      }
      dif(zr, zi, m2, r->stage);
      for (int j = 0; j < m2; j++) {
        const int16_t *t = post + (kb * m2 + j) * TROW;
        int c = t[l], sn = t[8 + l];
        int32_t ye = mac2(zr[j], c, zi[j], sn), yo = mac2(zr[j], sn, zi[j], -c);
        int16_t *row = r->out + (kb * m2 + j) * ROW;
        put(row, l, 0, ye);
        put(row, l, 1, yo);
      }
    }
}
