// kestrel64-sdk — ULC decoder core (docs/AUDIO.md, "ULC music"): one block of nybble-coded
// MDCT coefficients -> PCM16, fixed point (coefficients and samples Q24, twiddles Q31).
//
// Format: github.com/Aikku93/ulc-codec FormatSpecs.md (public domain). Plain C over <stdint.h>
// only, so the host test (tools/test/ulc_host.c) builds the same file.
#pragma once
#include <stdint.h>

#define ULCD_MAXN  2048                 // largest block size (coefficients per channel)
#define ULCD_MAXCH 2
#define ULCD_DCT_CPU (-1000)            // dct_start: declined, the CPU does this transform

// The VR4300 data cache is 8 KB, direct mapped: arrays of 8 KB back to back would sit on the
// same lines, and the passes that walk two of them in step would miss on every access. Each
// array is followed by ULCD_PAD words so they start 1.5 KB apart in the cache.
#define ULCD_PAD   384

typedef struct {
  int32_t coef[ULCD_MAXN + ULCD_PAD];   // decoded coefficients of one [sub]block
  int32_t fft[ULCD_MAXN + ULCD_PAD];    // N/2 complex values (re, im) of the DCT-IV
  int32_t dct[ULCD_MAXN + ULCD_PAD];    // DCT-IV output of one [sub]block
  int32_t out[ULCD_MAXCH][ULCD_MAXN + ULCD_PAD];   // one block per channel, before M/S
  // cos, sin pairs, read in order (ulc_dec.c): pre-twiddle, post-twiddle and window of the
  // whole block, FFT twiddles. Here rather than static so their cache lines keep clear of
  // the arrays walked beside them.
  int32_t pre_t[ULCD_MAXN + ULCD_PAD], post_t[ULCD_MAXN + ULCD_PAD], win_t[ULCD_MAXN + ULCD_PAD];
  int32_t tw[ULCD_MAXN / 2 + ULCD_PAD];
  int32_t lap[ULCD_MAXCH][ULCD_MAXN / 2];   // per channel: second half of the last transform
  uint32_t seed;                        // noise fill sign generator
  int n, nch, last_sub;
  // Optional DCT-IV of n coefficients somewhere else (the RSP, ulc_rsp.h), in two halves so the
  // CPU works meanwhile: dct_start takes x and gives a handle, or
  // ULCD_DCT_CPU to leave this size to the CPU path (it may decline only by n); dct_end with
  // that handle writes y, or leaves the result in its own memory and points dct_out at it
  // (the decoder sets dct_out = y before each dct_end), which may be x itself: the decoder does
  // not touch x until dct_end returns, nor read it as coefficients after.
  // At most one transform in flight. Kept by ulcd_init.
  int (*dct_start)(void *ctx, const int32_t *x, int n);
  void (*dct_end)(void *ctx, int32_t *y, int n, int h);
  void *dct_ctx;
  const int32_t *dct_out;
  // sum of |coefficient| of the last [sub]block decoded (into l1_c, l1_n of them): a hook's
  // dct_start with that x may take it instead of summing x again
  uint64_t l1;
  const int32_t *l1_c;
  int l1_n;
  int a_h0, a_h1, a_ov;                 // ulcd_block_begin's handles and overlap
  int a_sub;                            // 0 whole; else a subblock one: 1 << 20 | pending
                                        // channel << 17 | fft << 16 | size (0: none pending)
} ulcd_t;

// cos / sin of k * pi / 8192 (any k, period 16384), Q31.
int32_t ulcd_cos(int k);
int32_t ulcd_sin(int k);

// n: block size (power of two, 256 .. ULCD_MAXN), nch 1 or 2 (2 = M/S stereo). 0 if invalid.
int ulcd_init(ulcd_t *d, int n, int nch);
// Decodes the block at `src` (byte aligned) into n samples per channel (l; r when stereo).
// Returns the bytes it used, 0 if the block is corrupt. Reads at most the block's bytes.
int ulcd_block(ulcd_t *d, const uint8_t *src, int16_t *l, int16_t *r);
// The same in two halves around the transforms (stereo blocks of two whole transforms, with a
// dct_start that takes n): begin unpacks both channels and starts both transforms (channel 0
// into coef, 1 into fft, in place for the hook) and returns the bytes used, -1 if the block is
// not of that kind (nothing read: ulcd_block it), 0 if corrupt; end waits for them and windows
// them into l, r. Nothing else on d between the two.
// Blocks of subblocks go through begin / end too: begin leaves only the last transform
// running (the hook not in place: its dct_end y is where it says).
int ulcd_block_begin(ulcd_t *d, const uint8_t *src);
// 1 if the block at src is split into subblocks (begin's transforms are not two whole ones).
int ulcd_block_split(const uint8_t *src);
// The (cos, sin) pairs lapwin windows an overlap of ov (64 .. ULCD_MAXN) with: d->win_t for
// ULCD_MAXN, else filled into buf (ov words).
const int32_t *ulcd_win(ulcd_t *d, int ov, int32_t *buf);
void ulcd_block_end(ulcd_t *d, int16_t *l, int16_t *r);
