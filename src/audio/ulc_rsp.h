// kestrel64-sdk — ULC DCT-IV on the RSP (ucode kulc, src/rsp/kulc.S; docs/AUDIO.md "ULC music").
//
// The CPU path (ulc_dec.c) does the DCT-IV of each [sub]block as an N/2-point complex FFT in
// Q31. Here the same transform runs on the RSP as a six-step FFT over 32-bit data (hi / lo
// halves in two planes) with Q15 twiddles; the CPU only scales the coefficients in, and reads
// the result back. Plain C over <stdint.h>: the host test builds this file too, and runs
// ulcr_model() (the RSP's exact arithmetic in C) where the console runs the ucode, so both give
// the same samples bit for bit.
//
// Data (RDRAM, 16-byte aligned): rows of 8 lanes, 64 bytes each, planar:
//   s16 re_hi[8], re_lo[8], im_hi[8], im_lo[8]      (value = hi << 16 | lo)
// m = n / 2 complex points, m = M1 * M2 (M1 = 32, or 16 when m = 128; M2 = m / M1).
//   in   row h / 8, lane h % 8:   re = x[2h] << e, im = x[n - 1 - 2h] << e
//   mid  row (k1 / 8) * M2 + n2, lane k1 % 8: after step A (the M1-point FFTs + inter twiddle)
//   out  row kb * M2 + j, lane l: k = 8 kb + l + M1 * bitrev(j):  re = y[2k], im = y[n - 1 - 2k]
// Tables (Q15, rows of c[8] then s[8]): pre [g][n1], inter [g][slot], post [kb][slot].
#pragma once
#include <stdint.h>

#define ULCR_MINN 256                   // smaller [sub]blocks stay on the CPU
#define ULCR_NSZ  4                     // sizes n = maxn >> s, s = 0 .. 3

typedef struct {
  int16_t *in, *mid, *out;              // maxn / 16 rows of 32 s16 each
  int16_t *pre[ULCR_NSZ], *inter[ULCR_NSZ], *post[ULCR_NSZ];   // n / 2 rows of 16 s16 per size
  int16_t *stage;                       // W_32^j, j < 16: c[16], s[16]
  int maxn;
} ulcr_t;

// Bytes ulcr_init needs at `mem` (16-byte aligned) for blocks up to maxn (256 .. 2048).
uint32_t ulcr_bytes(int maxn);
void ulcr_init(ulcr_t *r, int maxn, void *mem);

// Sizes of one transform: m = n / 2 = m1 * m2.
static inline int ulcr_m1(int n) { return n / 2 == 128 ? 16 : 32; }

// The CPU halves around one run: x (Q24, n coefficients) into r->in, scaled by 2^e (returned;
// ULCR_ZERO if x is all zero: nothing to run, y = 0); and r->out back into y (n words).
#define ULCR_ZERO 99
int ulcr_prep(ulcr_t *r, const int32_t *x, int n);
// Just the exponent ulcr_prep would return (kulc packs x itself when given P_X).
int ulcr_exp(const int32_t *x, int n);
// The same from the sum of |x| (uint32 each) already known.
int ulcr_exp_l1(uint64_t l1);
void ulcr_fetch(const ulcr_t *r, int32_t *y, int n, int e);

// The RSP's work in C, bit exact: r->in -> r->mid -> r->out.
void ulcr_model(ulcr_t *r, int n);
