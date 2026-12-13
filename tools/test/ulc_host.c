// kestrel64-sdk — host test of the ULC decoder core (src/audio/ulc_dec.c). Decodes the reference
// encoder's .ulc (container 'ULC2', little endian) or a baked .k64u ('K6U1', big endian,
// tools/k64ulc.py) to a 16-bit WAV, to compare against the reference decoder's output; for a
// .k64u it also prints the hash of the sample rings as k64_ulc_play leaves them (demo 77 checks
// the console against it).
// --rsp: the DCT-IV of [sub]blocks of 256 or more runs through ulcr_model (src/audio/ulc_rsp.c,
// the kulc ucode's arithmetic in C), as k64_ulc_rsp does on the console. --pipe: the same
// through ulcd_block_begin / ulcd_block_end for the blocks of subblocks (k64_ulc_rsp's pipeline;
// the model holds one transform, so whole stereo blocks, two in flight, stay on ulcd_block).
//   cc -O2 -I src/audio tools/test/ulc_host.c src/audio/ulc_dec.c src/audio/ulc_rsp.c -o ulc_host
//   ulc_host in.ulc|in.k64u out.wav [--rsp|--pipe]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ulc_dec.h"
#include "ulc_rsp.h"

static int model_start(void *ctx, const int32_t *x, int n) {
  ulcr_t *r = ctx;
  if (n < ULCR_MINN || n > r->maxn) return ULCD_DCT_CPU;
  int e = ulcr_prep(r, x, n);
  if (e != ULCR_ZERO) ulcr_model(r, n);
  return e;
}

static void model_end(void *ctx, int32_t *y, int n, int e) { ulcr_fetch(ctx, y, n, e); }

#define RING 8192                       // K64_ULC_RING

static unsigned le16(const uint8_t *p) { return p[0] | p[1] << 8; }
static unsigned le32(const uint8_t *p) { return le16(p) | (unsigned)le16(p + 2) << 16; }
static unsigned be32(const uint8_t *p) { return (unsigned)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static void put32(FILE *f, unsigned v) { uint8_t b[4] = { v, v >> 8, v >> 16, v >> 24 }; fwrite(b, 1, 4, f); }
static void put16(FILE *f, unsigned v) { uint8_t b[2] = { v, v >> 8 }; fwrite(b, 1, 2, f); }

static ulcd_t dec;
static int16_t ring[2][RING];

int main(int argc, char **argv) {
  if (argc < 3) { fprintf(stderr, "usage: ulc_host in.ulc|in.k64u out.wav\n"); return 2; }
  FILE *f = fopen(argv[1], "rb");
  if (!f) { perror(argv[1]); return 1; }
  fseek(f, 0, SEEK_END);
  long sz = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t *buf = calloc(1, sz + 64);
  fread(buf, 1, sz, f);
  fclose(f);
  int n, maxb, nb, rate, nch, offs, skip = 0;
  int k6u = !memcmp(buf, "K6U1", 4);
  if (k6u) {
    rate = be32(buf + 4); n = be32(buf + 8) >> 16; nch = be32(buf + 8) & 0xFFFF;
    nb = be32(buf + 12); maxb = be32(buf + 16); skip = be32(buf + 24); offs = be32(buf + 36);
  } else if (!memcmp(buf, "ULC2", 4)) {
    n = le16(buf + 4); maxb = le16(buf + 6); nb = le32(buf + 8); rate = le32(buf + 12);
    nch = le16(buf + 16); offs = le32(buf + 20);
  } else { fprintf(stderr, "not ULC2 / K6U1\n"); return 1; }
  printf("n=%d maxblock=%d blocks=%d rate=%d ch=%d offs=%d\n", n, maxb, nb, rate, nch, offs);
  if (!ulcd_init(&dec, n, nch)) { fprintf(stderr, "bad params\n"); return 1; }
  static ulcr_t rsp;
  int pipe = argc > 3 && !strcmp(argv[3], "--pipe");
  if (argc > 3 && (pipe || !strcmp(argv[3], "--rsp")) && n >= ULCR_MINN) {
    static uint8_t mem[65536] __attribute__((aligned(16)));   // ulcr_bytes(2048) = 47680
    ulcr_init(&rsp, n, mem);
    dec.dct_start = model_start; dec.dct_end = model_end; dec.dct_ctx = &rsp;
    printf("DCT-IV: RSP model\n");
  }
  FILE *o = fopen(argv[2], "wb");
  unsigned data = (unsigned)nb * n * nch * 2;
  fwrite("RIFF", 1, 4, o); put32(o, 36 + data); fwrite("WAVEfmt ", 1, 8, o);
  put32(o, 16); put16(o, 1); put16(o, nch); put32(o, rate); put32(o, rate * nch * 2);
  put16(o, nch * 2); put16(o, 16); fwrite("data", 1, 4, o); put32(o, data);
  int16_t l[ULCD_MAXN], r[ULCD_MAXN], il[ULCD_MAXN * 2];
  long pos = offs;
  // k64_ulc_play's fill: rd = skip, blocks while wr - rd + n <= RING - 16
  int fill = 0;
  while (fill * n - skip + n <= RING - 16) fill++;
  uint32_t sh = 2166136261u;            // demo 77's stream hash: the 96 blocks after the fill
  for (int b = 0; b < nb; b++) {
    int used = pipe && dec.dct_start && ulcd_block_split(buf + pos) ? ulcd_block_begin(&dec, buf + pos) : -1;
    if (used > 0) ulcd_block_end(&dec, l, r);
    else if (used < 0) used = ulcd_block(&dec, buf + pos, l, r);
    if (!used || used > maxb) { fprintf(stderr, "block %d: corrupt (%d)\n", b, used); return 1; }
    pos += used;
    for (int i = 0; i < n; i++) {
      if (nch == 2) { il[2 * i] = l[i]; il[2 * i + 1] = r[i]; } else il[i] = l[i];
    }
    if (b < fill) {
      memcpy(&ring[0][b * n % RING], l, n * 2);
      if (nch == 2) memcpy(&ring[1][b * n % RING], r, n * 2);
    }
    fwrite(il, 2, (size_t)n * nch, o);
    if (b >= fill && b < fill + 96)
      for (int c = 0; c < nch; c++)
        for (int i = 0; i < n; i++) { sh ^= (uint16_t)(c ? r : l)[i]; sh *= 16777619u; }
  }
  fclose(o);
  printf("ok: %ld of %ld bytes\n", pos, sz);
  if (k6u) {
    uint32_t h = 2166136261u;
    for (int c = 0; c < nch; c++)
      for (int i = 0; i < RING; i++) { h ^= (uint16_t)ring[c][i]; h *= 16777619u; }
    printf("ring hash after play: %08x (%d blocks)\n", h, fill);
    printf("stream hash: %08x (blocks %d .. %d)\n", sh, fill, fill + 95);
  }
  return 0;
}
