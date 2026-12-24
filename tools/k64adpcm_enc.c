// kestrel64-sdk — VADPCM frame encoder kernel for tools/k64adpcm.py (optional, loaded through
// ctypes; built on demand by k64adpcm.py with the host C compiler). Same choices, bit for bit,
// as k64adpcm.encode_frame (integer decoder simulation; the residual guess rounds half to even
// like Python's round). Build: cc -O2 -shared -fPIC -ffp-contract=off.
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

#define MAX_SCALE 12

static int64_t clamp16(int64_t x) { return x > 32767 ? 32767 : x < -32768 ? -32768 : x; }

// x: nframes * 16 samples; book: npred x (p0[8], p1[8]); ctl: nframes; nib: nframes * 16;
// states: nframes * 8, the decoder state before each frame (frame 0 starts from zero).
#ifdef _WIN32
__declspec(dllexport)
#endif
void k64adpcm_encode(const int32_t *x, int nframes, const int32_t *book, int npred,
                     uint8_t *ctl, int8_t *nib, int32_t *states) {
  int64_t st[8] = {0};
  for (int f = 0; f < nframes; f++) {
    const int32_t *xf = x + f * 16;
    for (int i = 0; i < 8; i++) states[f * 8 + i] = (int32_t)st[i];
    int64_t best_e = -1;
    int best_ctl = 0;
    int8_t best_nib[16];
    int64_t best_dec[16];
    for (int pi = 0; pi < npred; pi++) {
      const int32_t *p0 = book + pi * 16, *p1 = p0 + 8;
      // open-loop residual size picks the scale range
      int64_t s6 = st[6], s7 = st[7], peak = 0;
      for (int h = 0; h < 2; h++) {
        for (int j = 0; j < 8; j++) {
          int64_t pred = clamp16((p0[j] * s6 + p1[j] * s7) >> 11);
          int64_t d = xf[h * 8 + j] - pred;
          if (d < 0) d = -d;
          if (d > peak) peak = d;
        }
        s6 = xf[h * 8 + 6]; s7 = xf[h * 8 + 7];
      }
      int sc0 = 0;
      while (sc0 < MAX_SCALE && ((int64_t)7 << sc0) < peak) sc0++;
      int lo = sc0 - 1 < 0 ? 0 : sc0 - 1, hi = sc0 + 1 > MAX_SCALE ? MAX_SCALE : sc0 + 1;
      for (int sc = lo; sc <= hi; sc++) {
        int64_t e = 0, dec[16];
        int8_t nb[16];
        s6 = st[6]; s7 = st[7];
        for (int h = 0; h < 2; h++) {
          int64_t r[8];
          for (int j = 0; j < 8; j++) {
            int64_t acc = p0[j] * s6 + p1[j] * s7;
            for (int k = 0; k < j; k++) acc += r[k] * p1[j - k - 1];
            int64_t want = xf[h * 8 + j];
            double q = (double)(want * 2048 - acc) / (2048.0 * (double)(1 << sc));
            int64_t n = (int64_t)nearbyint(q);
            int64_t bd = -1, bc = 0, by = 0;
            for (int t = -1; t <= 1; t++) {
              int64_t c = n + t;
              c = c < -8 ? -8 : c > 7 ? 7 : c;
              int64_t y = clamp16((acc + clamp16(c * ((int64_t)1 << sc)) * 2048) >> 11);
              int64_t d = (y - want) * (y - want);
              if (bd < 0 || d < bd || (d == bd && (c < bc || (c == bc && y < by)))) {
                bd = d; bc = c; by = y;
              }
            }
            e += bd;
            nb[h * 8 + j] = (int8_t)bc;
            r[j] = clamp16(bc * ((int64_t)1 << sc));
            dec[h * 8 + j] = by;
          }
          s6 = dec[h * 8 + 6]; s7 = dec[h * 8 + 7];
        }
        if (best_e < 0 || e < best_e) {
          best_e = e;
          best_ctl = sc << 4 | pi;
          for (int i = 0; i < 16; i++) { best_nib[i] = nb[i]; best_dec[i] = dec[i]; }
        }
      }
    }
    ctl[f] = (uint8_t)best_ctl;
    for (int i = 0; i < 16; i++) nib[f * 16 + i] = best_nib[i];
    for (int i = 0; i < 8; i++) st[i] = best_dec[8 + i];
  }
}

// ---- predictor design (k64adpcm.design_book / design_book_np, same numbers bit for bit) ----
// The sums of a frame are integers below 2^53, so the doubles are exact in any order; only the
// open-loop error depends on the order of the additions: sequential (np_order 0, the Python
// loop) or numpy's pairwise sum of 16 (np_order 1, what long inputs used).
typedef struct { double s[5], e; } frame_t;       // r11 r12 r22 c1 c2, energy

static void lpc2_sums(const double *s, double *a1, double *a2) {
    double r11 = s[0], r12 = s[1], r22 = s[2], c1 = s[3], c2 = s[4];
    double det = r11 * r22 - r12 * r12, x1, x2;
    if (det <= 1e-9 * (r11 * r22 + 1e-9)) {
        x1 = r11 > 0 ? c1 / r11 : 0.0; x2 = 0.0;
    } else {
        x1 = (c1 * r22 - c2 * r12) / det;
        x2 = (r11 * c2 - r12 * c1) / det;
    }
    if (x2 > 0.97) x2 = 0.97;
    if (x2 < -0.97) x2 = -0.97;
    double lim = (1 - x2) * 0.995;
    if (x1 > lim) x1 = lim;
    if (x1 < -lim) x1 = -lim;
    *a1 = x1; *a2 = x2;
}

static const frame_t *sort_fr;
static int by_energy(const void *a, const void *b) {
    int i = *(const int *)a, j = *(const int *)b;
    if (sort_fr[i].e != sort_fr[j].e) return sort_fr[i].e > sort_fr[j].e ? -1 : 1;
    return i - j;
}

// x: nframes * 16 samples; out: npred x (a1, a2). npred <= 8. Returns 0, or -1 without memory.
#ifdef _WIN32
__declspec(dllexport)
#endif
int k64adpcm_design(const int32_t *x, int nframes, int npred, int iters, int np_order, double *out) {
    frame_t *fr = malloc(sizeof *fr * (size_t)(nframes ? nframes : 1));
    int *order = malloc(sizeof *order * (size_t)(nframes ? nframes : 1));
    if (!fr || !order) { free(fr); free(order); return -1; }
    for (int f = 0; f < nframes; f++) {
        frame_t *t = &fr[f];
        for (int i = 0; i < 5; i++) t->s[i] = 0;
        t->e = 0;
        for (int j = 0; j < 16; j++) {
            int n = f * 16 + j;
            double x0 = x[n], m1 = n >= 1 ? x[n - 1] : 0, m2 = n >= 2 ? x[n - 2] : 0;
            t->s[0] += m1 * m1; t->s[1] += m1 * m2; t->s[2] += m2 * m2;
            t->s[3] += m1 * x0; t->s[4] += m2 * x0;
            t->e += x0 * x0;
        }
        order[f] = f;
    }
    sort_fr = fr;
    qsort(order, (size_t)nframes, sizeof *order, by_energy);
    int n = 0;
    for (int i = 0; i < nframes && n < npred; i++) {
        double a1, a2;
        lpc2_sums(fr[order[i]].s, &a1, &a2);
        int distinct = 1;
        for (int q = 0; q < n; q++)
            if (!(fabs(a1 - out[2 * q]) + fabs(a2 - out[2 * q + 1]) > 0.05)) distinct = 0;
        if (distinct) { out[2 * n] = a1; out[2 * n + 1] = a2; n++; }
    }
    for (; n < npred; n++) out[2 * n] = out[2 * n + 1] = 0.0;
    for (int it = 0; it < iters; it++) {
        double sum[8][5] = {{0}};
        int used[8] = {0};
        for (int f = 0; f < nframes; f++) {
            int best = 0;
            double be = 0;
            for (int q = 0; q < npred; q++) {
                double a1 = out[2 * q], a2 = out[2 * q + 1], d[16], e;
                for (int j = 0; j < 16; j++) {
                    int s = f * 16 + j;
                    double x0 = x[s], m1 = s >= 1 ? x[s - 1] : 0, m2 = s >= 2 ? x[s - 2] : 0;
                    double v = x0 - a1 * m1 - a2 * m2;
                    d[j] = v * v;
                }
                if (np_order) {
                    double r[8];
                    for (int j = 0; j < 8; j++) r[j] = d[j] + d[8 + j];
                    e = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
                } else {
                    e = 0;
                    for (int j = 0; j < 16; j++) e += d[j];
                }
                if (q == 0 || e < be) { be = e; best = q; }
            }
            for (int i = 0; i < 5; i++) sum[best][i] += fr[f].s[i];
            used[best] = 1;
        }
        for (int q = 0; q < npred; q++)
            if (used[q]) lpc2_sums(sum[q], &out[2 * q], &out[2 * q + 1]);
    }
    free(fr);
    free(order);
    return 0;
}

// Beam-search variant (k64adpcm.encode_all(beam=W), same as k64adpcm.encode_frame_beam): per
// predictor and scale sc0-2 .. sc0+1, the W lowest-error partial nibble sequences are kept
// sample by sample (each extended by the 3 residuals around the rounded guess, ascending,
// duplicates dropped; stable order by error). Lowest final error wins, earlier predictor /
// lower scale on ties. +3..5 dB SNR on tonal sounds over the greedy pick, ~50x the time.
#define BEAM_MAX 64
typedef struct { int64_t e; int64_t dec[16]; int8_t nib[16]; } beam_t;

static void beam_sort(beam_t *b, int n) {      // stable insertion sort by e
  for (int i = 1; i < n; i++) {
    beam_t t = b[i];
    int j = i - 1;
    while (j >= 0 && b[j].e > t.e) { b[j + 1] = b[j]; j--; }
    b[j + 1] = t;
  }
}

#ifdef _WIN32
__declspec(dllexport)
#endif
void k64adpcm_encode_beam(const int32_t *x, int nframes, const int32_t *book, int npred, int width,
                          uint8_t *ctl, int8_t *nib, int32_t *states) {
  static beam_t cur[BEAM_MAX], nxt[BEAM_MAX * 3];
  int64_t st[8] = {0};
  if (width < 1) width = 1;
  if (width > BEAM_MAX) width = BEAM_MAX;
  for (int f = 0; f < nframes; f++) {
    const int32_t *xf = x + f * 16;
    for (int i = 0; i < 8; i++) states[f * 8 + i] = (int32_t)st[i];
    int64_t best_e = -1;
    int best_ctl = 0;
    beam_t best;
    for (int pi = 0; pi < npred; pi++) {
      const int32_t *p0 = book + pi * 16, *p1 = p0 + 8;
      int64_t s6 = st[6], s7 = st[7], peak = 0;
      for (int h = 0; h < 2; h++) {
        for (int j = 0; j < 8; j++) {
          int64_t pred = clamp16((p0[j] * s6 + p1[j] * s7) >> 11);
          int64_t d = xf[h * 8 + j] - pred;
          if (d < 0) d = -d;
          if (d > peak) peak = d;
        }
        s6 = xf[h * 8 + 6]; s7 = xf[h * 8 + 7];
      }
      int sc0 = 0;
      while (sc0 < MAX_SCALE && ((int64_t)7 << sc0) < peak) sc0++;
      int lo = sc0 - 2 < 0 ? 0 : sc0 - 2, hi = sc0 + 1 > MAX_SCALE ? MAX_SCALE : sc0 + 1;
      for (int sc = lo; sc <= hi; sc++) {
        int nb = 1;
        cur[0].e = 0;
        for (int h = 0; h < 2; h++) {
          for (int j = 0; j < 8; j++) {
            int nn = 0, i = h * 8 + j;
            int64_t want = xf[i];
            for (int b = 0; b < nb; b++) {
              const beam_t *p = &cur[b];
              int64_t a6 = h ? p->dec[6] : st[6], a7 = h ? p->dec[7] : st[7];
              int64_t acc = p0[j] * a6 + p1[j] * a7;
              for (int k = 0; k < j; k++)
                acc += clamp16(p->nib[h * 8 + k] * ((int64_t)1 << sc)) * p1[j - k - 1];
              double q = (double)(want * 2048 - acc) / (2048.0 * (double)(1 << sc));
              int64_t n = (int64_t)nearbyint(q), last = 99;
              for (int t = -1; t <= 1; t++) {
                int64_t c = n + t;
                c = c < -8 ? -8 : c > 7 ? 7 : c;
                if (c == last) continue;
                last = c;
                int64_t y = clamp16((acc + clamp16(c * ((int64_t)1 << sc)) * 2048) >> 11);
                beam_t *o = &nxt[nn++];
                *o = *p;
                o->e = p->e + (y - want) * (y - want);
                o->nib[i] = (int8_t)c;
                o->dec[i] = y;
              }
            }
            beam_sort(nxt, nn);
            nb = nn < width ? nn : width;
            for (int b = 0; b < nb; b++) cur[b] = nxt[b];
          }
        }
        if (best_e < 0 || cur[0].e < best_e) {
          best_e = cur[0].e;
          best_ctl = sc << 4 | pi;
          best = cur[0];
        }
      }
    }
    ctl[f] = (uint8_t)best_ctl;
    for (int i = 0; i < 16; i++) nib[f * 16 + i] = best.nib[i];
    for (int i = 0; i < 8; i++) st[i] = best.dec[8 + i];
  }
}

// libdragon VADPCM (order 2) stream -> int16 PCM, as k64c_audioconv.read_wav64 decodes it.
// data: the sample stream, nbytes long, ending in 4 zero bytes; book: ch x npred x (p0[8], p1[8]);
// tabs: 3 x 256 Huffman tables (symbol << 4 | code length) or NULL (Huffman only wraps 4-bit
// residuals); out: nfr * 16 * ch samples, interleaved. Stream layout: block 0 = frames
// interleaved by channel (wav64 v6); block B > 0 = block-planar (wav64 v10: per block of B
// frames, all of channel 0, then channel 1...), nfile frames per channel stored (>= nfr, the
// extra ones are padding). rbits: residual width (4, 3 or 2; frame = 1 + 2 * rbits bytes).
// Returns the bits read, or -1 on a truncated stream or a bad predictor.
#ifdef _WIN32
__declspec(dllexport)
#endif
int64_t k64vadpcm_decode(const uint8_t *data, int64_t nbytes, int nfr, int nfile, int ch, int npred,
                         const int32_t *book, const uint8_t *tabs, int rbits, int block, int16_t *out) {
  int64_t st[16][2] = {{0}};
  int64_t bit = 0;
  if (ch > 16 || rbits < 2 || rbits > 4 || (tabs && rbits != 4)) return -1;
  if (block <= 0 || ch == 1) block = 0;
  int fbytes = 1 + 2 * rbits;
  for (int64_t i = 0; i < (int64_t)nfile * ch; i++) {
    int f, c;
    if (!block) {
      f = (int)(i / ch); c = (int)(i % ch);
    } else {
      int64_t b = i / ((int64_t)block * ch), r = i % ((int64_t)block * ch);
      int bs = nfile - (int)b * block < block ? nfile - (int)b * block : block;
      c = (int)(r / bs); f = (int)b * block + (int)(r % bs);
    }
    int nib[18];
    if (tabs) {
      for (int k = 0; k < 18; k++) {
        int64_t j = bit >> 3;
        if (j + 1 >= nbytes) return -1;
        uint8_t v = tabs[(k < 2 ? k : 2) * 256 + (((data[j] << 8 | data[j + 1]) >> (8 - (bit & 7))) & 0xFF)];
        nib[k] = v >> 4;
        bit += v & 15;
      }
    } else {
      int64_t j = bit >> 3;
      if (j + fbytes > nbytes) return -1;
      nib[0] = data[j] >> 4; nib[1] = data[j] & 15;
      // residual k: bits [k * rbits, k * rbits + rbits) of the payload, MSB first
      for (int k = 0; k < 16; k++) {
        int v = 0;
        for (int q = 0; q < rbits; q++) {
          int p = k * rbits + q;
          v = v << 1 | ((data[j + 1 + (p >> 3)] >> (7 - (p & 7))) & 1);
        }
        nib[2 + k] = v;
      }
      bit += 8 * fbytes;
    }
    if (f >= nfr) continue;
    int scale = nib[0], p = nib[1];
    if (p >= npred) return -1;
    const int32_t *p0 = book + (c * npred + p) * 16, *p1 = p0 + 8;
    int64_t r[16];
    int sh = 1 << (rbits - 1);
    for (int j = 0; j < 16; j++) r[j] = clamp16((int64_t)((nib[2 + j] ^ sh) - sh) * ((int64_t)1 << scale));
    for (int h = 0; h < 2; h++) {
      int64_t s6 = st[c][0], s7 = st[c][1], o[8];
      for (int j = 0; j < 8; j++) {
        int64_t acc = p0[j] * s6 + p1[j] * s7 + 2048 * r[8 * h + j];
        for (int k = 0; k < j; k++) acc += p1[j - k - 1] * r[8 * h + k];
        o[j] = clamp16(acc >> 11);
        out[((int64_t)f * 16 + 8 * h + j) * ch + c] = (int16_t)o[j];
      }
      st[c][0] = o[6]; st[c][1] = o[7];
    }
  }
  return bit;
}

// ---- k64vhuf.encode_block: Huffman record of nf 9-byte frames (MSB first, padded to 16 bits) ----
#ifdef _WIN32
__declspec(dllexport)
#endif
int k64vhuf_block(const unsigned char *f, int nf, const unsigned short *hc, const unsigned char *hl,
                  const unsigned short *pc, const unsigned char *pl, unsigned char *out) {
    unsigned long long acc = 0;
    int n = 0, p = 0;
    for (int i = 0; i < nf * 9; i++) {
        int h = i % 9 == 0, s = f[i], l = h ? hl[s] : pl[s];
        acc = acc << l | (h ? hc[s] : pc[s]);
        n += l;
        while (n >= 8) { n -= 8; out[p++] = (unsigned char)(acc >> n); }
    }
    if (n) out[p++] = (unsigned char)(acc << (8 - n));
    if (p & 1) out[p++] = 0;
    return p;
}
