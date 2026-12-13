// kestrel64-sdk — effects bus (k64/reverb.h): low-pass, echo, reverb on the mixer's aux bus.
//
// Per frame, x = (aux L + aux R) / 2:
//   lp   += (x - lp) * lpc                       low-pass (lpc = 0: lp = x)
//   e     = echo[pos - delay]; ef += (e - ef) * edamp; echo[pos] = lp + ef * efb
//   comb k: y = c[k]; cf = y + (cf - y) * damp; c[k] = lp / 4 + cf * room
//   s = y0 + y1 + y2 + y3, t = y0 - y1 + y2 - y3, each through two all-passes
//   (o = b - v, line = v + b / 2): left from s, right from t
//   out L += sL * wet / 2 + e * ewet, out R += sR * wet / 2 + e * ewet
// All Q15, s16 lines (saturated writes).
#include <k64/k64.h>
#include <k64/reverb.h>

// Comb and all-pass lengths at 44.1 kHz (the common Schroeder / Moorer set); right chain +23.
static const u16 comb44[4] = { 1116, 1188, 1277, 1356 };
static const u16 ap44[4] = { 556, 441, 579, 464 };

static inline s32 sat16(s32 x) { return x > 32767 ? 32767 : x < -32768 ? -32768 : x; }
static inline s16 q15(float f) { return (s16)(f <= 0.f ? 0 : f >= 1.f ? 32767 : f * 32767.f + 0.5f); }

void k64_reverb_clear(k64_reverb_t *r) {
  for (u32 i = 0; i < K64_REVERB_COMB_MEM; i++) r->comb[i] = 0;
  for (u32 i = 0; i < K64_REVERB_AP_MEM; i++) r->ap[i] = 0;
  for (u32 k = 0; k < 4; k++) { r->cf[k] = 0; r->cpos[k] = 0; r->apos[k] = 0; }
  r->lp = 0;
  r->ef = 0;
  if (r->echo) for (u32 i = 0; i < r->echo_len; i++) r->echo[i] = 0;
  r->echo_pos = 0;
  // the RSP path reads the lines from RDRAM and its block uncached
  k64_dcache_writeback_invalidate(r->comb, sizeof r->comb + sizeof r->ap);
  if (r->echo) k64_dcache_writeback_invalidate(r->echo, r->echo_len * 2);
  k64_dcache_writeback_invalidate(r->rsp, sizeof r->rsp + sizeof r->rsp_rec);
  r->rsp_dirty = 7;
}

void k64_reverb_init(k64_reverb_t *r, u32 rate) {
  K64_ASSERT(rate <= K64_REVERB_MAXRATE);
  u32 co = 0, ao = 0;
  for (u32 k = 0; k < 4; k++) {
    // multiples of 4 samples: the RSP moves the lines in 8-byte DMA units
    r->clen[k] = (u16)(comb44[k] * rate / 44100 & ~3u);
    r->alen[k] = (u16)(ap44[k] * rate / 44100 & ~3u);
    r->coff[k] = (u16)co; co += r->clen[k];
    r->aoff[k] = (u16)ao; ao += r->alen[k];
  }
  K64_ASSERT(co <= K64_REVERB_COMB_MEM && ao <= K64_REVERB_AP_MEM);
  r->echo = NULL;
  r->echo_len = r->echo_delay = 0;
  r->ewet = r->efb = r->edamp = 0;
  r->lpc = 0;
  r->rate = rate;
  k64_reverb_room(r, 0.5f, 0.5f, 0.f);
  k64_reverb_clear(r);
}

void k64_reverb_room(k64_reverb_t *r, float size, float damp, float wet) {
  r->room = q15(0.70f + 0.28f * (size < 0.f ? 0.f : size > 1.f ? 1.f : size));
  r->damp = q15(damp * 0.6f);              // above ~0.6 the tail goes dull too fast
  r->wet = q15(wet);
  r->rsp_dirty |= 1;
}

void k64_reverb_lowpass(k64_reverb_t *r, u32 hz) {
  // one pole: c = w / (1 + w), w = 2 pi f / rate (close to 1 - exp(-w) below rate / 8)
  float w = 6.2831853f * (float)hz / (float)r->rate;
  r->lpc = hz ? q15(w / (1.f + w)) : 0;
  r->rsp_dirty |= 1;
}

void k64_reverb_echo(k64_reverb_t *r, s16 *mem, u32 len, u32 delay_ms, float feedback, float damp,
                     float wet) {
  // RSP path: line and delay in 4-sample units, delay >= one 64-frame chunk
  len &= ~3u;
  K64_ASSERT(!mem || (len >= 64 && len <= 32764 && ((u32)mem & 7) == 0));
  r->echo = mem;
  r->echo_len = mem ? len : 0;
  u32 d = (u32)((u64)delay_ms * r->rate / 1000) & ~3u;
  r->echo_delay = d < 64 ? 64 : d > len ? len : d;
  r->efb = q15(feedback > 0.95f ? 0.95f : feedback);
  r->edamp = q15(1.f - damp * 0.9f);       // filter coefficient: 1 = no damping
  r->ewet = q15(wet);
  r->ef = 0;
  r->echo_pos = 0;
  if (mem) {
    for (u32 i = 0; i < len; i++) mem[i] = 0;
    k64_dcache_writeback_invalidate(mem, len * 2);
  }
  r->rsp_dirty |= 5;
}

// One delay line walked by pointer: p advances one sample per frame and wraps at end.
#define LINE_INIT(k, buf, off, len, pos) s16 *b##k = (buf) + (off), *e##k = b##k + (len), *p##k = b##k + (pos)
#define LINE_NEXT(k) do { if (++p##k == e##k) p##k = b##k; } while (0)
// comb: y = line; cf = y + (cf - y) * damp; line = in + cf * room
#define COMB(k) do { s32 y = *p##k; f##k = y + (((f##k - y) * damp) >> 15); \
                     *p##k = (s16)sat16(in + ((f##k * room) >> 15)); LINE_NEXT(k); y##k = y; } while (0)
// all-pass: o = b - v; line = v + b / 2
#define ALLPASS(k, v) do { s32 b_ = *p##k; *p##k = (s16)sat16(v + (b_ >> 1)); v = b_ - v; LINE_NEXT(k); } while (0)

void k64_reverb_process(k64_reverb_t *r, const s16 *aux, s16 *out, u32 frames) {
  k64_dcache_invalidate((void *)aux, frames * 4);
  k64_dcache_invalidate(out, frames * 4);
  // all state in locals: the s16 line stores would otherwise force reloads of every field
  const s32 room = r->room, damp = r->damp, wet = r->wet, lpc = r->lpc;
  const s32 efb = r->efb, edamp = r->edamp, ewet = r->ewet;
  const bool rev = wet != 0, echo = r->echo && ewet;
  s32 lp = r->lp, ef = r->ef;
  s32 f0 = r->cf[0], f1 = r->cf[1], f2 = r->cf[2], f3 = r->cf[3];
  LINE_INIT(0, r->comb, r->coff[0], r->clen[0], r->cpos[0]);
  LINE_INIT(1, r->comb, r->coff[1], r->clen[1], r->cpos[1]);
  LINE_INIT(2, r->comb, r->coff[2], r->clen[2], r->cpos[2]);
  LINE_INIT(3, r->comb, r->coff[3], r->clen[3], r->cpos[3]);
  LINE_INIT(4, r->ap, r->aoff[0], r->alen[0], r->apos[0]);
  LINE_INIT(5, r->ap, r->aoff[1], r->alen[1], r->apos[1]);
  LINE_INIT(6, r->ap, r->aoff[2], r->alen[2], r->apos[2]);
  LINE_INIT(7, r->ap, r->aoff[3], r->alen[3], r->apos[3]);
  // echo: write pointer pw, read pointer pr = pw - delay (both wrap)
  s16 *eb = r->echo, *ee = eb + r->echo_len, *pw = eb + r->echo_pos, *pr = NULL;
  if (echo) pr = r->echo_pos >= r->echo_delay ? pw - r->echo_delay : pw + r->echo_len - r->echo_delay;
  for (u32 f = 0; f < frames; f++) {
    s32 x = (aux[f * 2] + aux[f * 2 + 1]) >> 1;
    if (lpc) { lp += ((x - lp) * lpc) >> 15; x = lp; }
    s32 ol = 0, or = 0;
    if (echo) {
      s32 e = *pr;
      ef += ((e - ef) * edamp) >> 15;
      *pw = (s16)sat16(x + ((ef * efb) >> 15));
      if (++pw == ee) pw = eb;
      if (++pr == ee) pr = eb;
      ol = or = (e * ewet) >> 15;
    }
    if (rev) {
      s32 in = x >> 2, y0, y1, y2, y3;
      COMB(0); COMB(1); COMB(2); COMB(3);
      s32 vl = y0 + y1 + y2 + y3, vr = y0 - y1 + y2 - y3;
      ALLPASS(4, vl); ALLPASS(5, vl);
      ALLPASS(6, vr); ALLPASS(7, vr);
      ol += (vl * wet) >> 16;
      or += (vr * wet) >> 16;
    }
    out[f * 2] = (s16)sat16(out[f * 2] + ol);
    out[f * 2 + 1] = (s16)sat16(out[f * 2 + 1] + or);
  }
  r->lp = lp; r->ef = ef;
  r->cf[0] = f0; r->cf[1] = f1; r->cf[2] = f2; r->cf[3] = f3;
  r->cpos[0] = (u16)(p0 - b0); r->cpos[1] = (u16)(p1 - b1); r->cpos[2] = (u16)(p2 - b2); r->cpos[3] = (u16)(p3 - b3);
  r->apos[0] = (u16)(p4 - b4); r->apos[1] = (u16)(p5 - b5); r->apos[2] = (u16)(p6 - b6); r->apos[3] = (u16)(p7 - b7);
  if (echo) r->echo_pos = (u32)(pw - eb);
  k64_dcache_writeback(out, frames * 4);
}

// ---- RSP path (kgfx fx overlay) ----------------------------------------------------------------
// Parameter block, read by the overlay (kgfx.S "effects bus"):
//   +0  fx overlay (length code << 24 | address)  +4 aux  +8 out  +12 u16 frames, u16 flags
//   +16 s16 room, efb, ewet, wet, 0x4000, 0; u32 address of the block
//   +32 s16 filter state: lp, ef, cf0..3 (the RSP writes back +32..+127)
//   +48 10 lines {u32 address, u16 length, u16 position} in bytes: comb 0-3, all-pass 0-3,
//       echo read, echo write
//   +128 / +272 / +416 matrices of the low-pass / echo / comb filter: 9 columns of 8 s16
u32 __k64_kgfx_fx_ovl(void);

#define W16(o, v) (*(volatile u16 *)(b + (o)) = (u16)(v))
#define W32(o, v) (*(volatile u32 *)(b + (o)) = (u32)(v))

static s16 q15m(float f) {
  f *= 32768.f;
  return (s16)(f >= 32767.f ? 32767 : f <= -32768.f ? -32768 : f < 0.f ? (s32)(f - 0.5f) : (s32)(f + 0.5f));
}

// s = a * s_prev + (1 - a) * u over 8 samples: column j (u_j) lane i = (1 - a) a^(i-j) for
// j < i, -a for j = i (the overlay adds u itself), 0 above; column 8 (s_prev) = a^(i+1)
static void matrix(u8 *b, u32 off, float a) {
  for (u32 j = 0; j < 9; j++)
    for (u32 i = 0; i < 8; i++) {
      float m = 0.f;
      if (j == 8) { m = a; for (u32 k = 0; k < i; k++) m *= a; }
      else if (j < i) { m = 1.f - a; for (u32 k = j; k < i; k++) m *= a; }
      else if (j == i) m = -a;
      W16(off + j * 16 + i * 2, q15m(m));
    }
}

static void line(u8 *b, u32 k, const s16 *base, u32 len, u32 pos) {
  W32(48 + k * 8, K64_PHYS(base));
  W16(48 + k * 8 + 4, len * 2);
  W16(48 + k * 8 + 6, pos * 2);
}

void k64_kgfx_reverb(k64_kgfx_list_t *l, k64_reverb_t *r, const s16 *aux, s16 *out, u32 frames) {
  K64_ASSERT(frames && !(frames & 7) && frames < 65536 && !((u32)aux & 7) && !((u32)out & 7));
  u8 *b = K64_KSEG1(r->rsp);
  bool echo = r->echo && r->ewet, rev = r->wet != 0;
  if (r->rsp_dirty & 1) {
    W16(16, r->room); W16(18, r->efb); W16(26, 0); W16(24, 0x4000);
    W32(28, K64_PHYS(r->rsp));
    matrix(b, 128, 1.f - r->lpc / 32768.f);
    matrix(b, 272, 1.f - r->edamp / 32768.f);
    matrix(b, 416, r->damp / 32768.f);
  }
  if (r->rsp_dirty & 2) {
    W16(32, sat16(r->lp));
    for (u32 k = 0; k < 4; k++) {
      W16(36 + k * 2, sat16(r->cf[k]));
      line(b, k, r->comb + r->coff[k], r->clen[k], r->cpos[k]);
      line(b, 4 + k, r->ap + r->aoff[k], r->alen[k], r->apos[k]);
    }
  }
  if (r->rsp_dirty & 6) {
    W16(34, sat16(r->ef));
    u32 len = r->echo_len, pw = r->echo_pos;
    line(b, 8, r->echo, len, len ? (pw + len - r->echo_delay) % len : 0);
    line(b, 9, r->echo, len, pw);
  }
  r->rsp_dirty = 0;
  W16(20, echo ? r->ewet : 0);
  W16(22, rev ? r->wet : 0);
  W32(0, __k64_kgfx_fx_ovl());
  W32(4, K64_PHYS(aux));
  W32(8, K64_PHYS(out));
  W16(12, frames);
  W16(14, (r->lpc ? 1 : 0) | (echo ? 2 : 0) | (rev ? 4 : 0));
  volatile u32 *rec = K64_KSEG1(r->rsp_rec);
  rec[0] = 2;                                 // FX record: the audio overlay loads the fx overlay
  rec[1] = K64_PHYS(r->rsp);
  k64_kgfx_cmd(l, (u32)K64_KGFX_OP_AUDIO << 24, K64_PHYS(r->rsp_rec));
}
