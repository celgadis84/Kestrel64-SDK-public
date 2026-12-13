// kestrel64-sdk — tracker module player (docs/TRACKER.md).
//
// Sequencer for Impulse Tracker modules baked to .k64t (tools/k64mod.py): runs once per
// module tick on the CPU and drives the voice mixer (the mixing is the mixer's, RSP or CPU).
#include <k64/k64.h>
#include <k64/tracker.h>

#define GAIN_MAX 32767.f

// ---- blob access (big-endian, byte reads: the same code runs on the host) -------------------------
static u32 be16(const u8 *p) { return (u32)p[0] << 8 | p[1]; }
static u32 be32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }

// sample record (40 bytes): data, len, loop begin (K64_NO_LOOP none), loop end, sustain begin,
// sustain copy length, c5 speed, flags (1 loop, 2 sustain, 4 pan), vol, gvl, pan, vib x4, copy
#define S_DATA(s) be32((s) + 0)
#define S_LEN(s)  be32((s) + 4)
#define S_LB(s)   be32((s) + 8)
#define S_SB(s)   be32((s) + 16)
#define S_ALEN(s) be32((s) + 20)
#define S_C5(s)   be32((s) + 24)
#define S_FLAGS(s) ((s)[28])
#define S_VOL(s)  ((s)[29])
#define S_GVL(s)  ((s)[30])
#define S_PAN(s)  ((s)[31])
#define S_ALT(s)  be32((s) + 36)
// instrument: nna dct dca gbv fadeout(2) dfp pps ppc rv rp | keyboard 120 x (note, sample) @16 |
// envelopes volume @256, pan @339, pitch @422 (83 bytes: flags num lpb lpe slb sle 0 0, 25 x (y, tick(2)))
#define I_KEY(i, n) ((i) + 16 + 2 * (n))
#define I_ENV_VOL 256
#define I_ENV_PAN 339
#define I_ENV_PIT 422

enum { F_STEREO = 1, F_INST = 2, F_LINEAR = 4, F_OLDFX = 8, F_COMPATG = 16 };

// 2^x, ~0.03 cents worst case (Taylor to x^5 on the fraction)
static float exp2_(float x) {
  int i = (int)x;
  if ((float)i > x) i--;
  float f = x - (float)i;
  float p = 1.f + f * (0.6931472f + f * (0.2402265f + f * (0.0555041f + f * (0.0096181f + f * 0.0013334f))));
  return i >= 0 ? p * (float)(1u << (i > 30 ? 30 : i)) : p / (float)(1u << (-i > 30 ? 30 : -i));
}

// vibrato / tremolo waveforms: pos 0..255 -> -1..1 (0 sine, 1 ramp down, 2 square, 3 pseudo-random)
static float wave(u32 type, u32 pos) {
  pos &= 255;
  switch (type & 3) {
  case 1: return 1.f - (float)pos * (2.f / 255.f);
  case 2: return pos < 128 ? 1.f : -1.f;
  case 3: return (float)(int)((pos * 2654435761u) >> 24) * (2.f / 255.f) - 1.f;
  }
  // sine by a parabola with the usual correction (error < 0.1%)
  float p = (float)pos * (1.f / 256.f);
  float s = p < 0.5f ? 1.f : -1.f;
  float q = p < 0.5f ? p : p - 0.5f;
  float y = 8.f * q * (1.f - 2.f * q);     // 0 .. 1 .. 0 over half a turn
  y = y * (0.775f + 0.225f * y);
  return s * y;
}

// ---- module access ------------------------------------------------------------------------------

static const u8 *get_sample(const k64_tracker_t *t, u32 n) {
  if (n == 0 || n > t->nsamples) return NULL;
  const u8 *s = t->mod + be32(t->mod + 32) + 40 * (n - 1);
  return S_DATA(s) ? s : NULL;
}

static const u8 *get_inst(const k64_tracker_t *t, u32 n) {
  if (n == 0 || n > t->ninst) return NULL;
  u32 o = be32(t->mod + be32(t->mod + 28) + 4 * (n - 1));
  return o ? t->mod + o : NULL;
}

static const u8 *pattern(const k64_tracker_t *t, u32 p) {
  return t->mod + be32(t->mod + be32(t->mod + 36) + 4 * p);
}

// rows of a pattern are `count` cells each: chan, mask, [note] [ins] [vol] [cmd par]
static const u8 *skip_row(const u8 *p) {
  u32 n = *p++;
  while (n--) {
    u32 m = p[1];
    p += 2 + (m & 1) + (m >> 1 & 1) + (m >> 2 & 1) + 2 * (m >> 3 & 1);
  }
  return p;
}

// ---- helpers --------------------------------------------------------------------------------------

static bool linear(const k64_tracker_t *t) { return t->flags & F_LINEAR; }

static void set_tick_frames(k64_tracker_t *t) {
  t->tick_frames = (float)t->rate * 2.5f / (float)(t->tempo ? t->tempo : 1);
  t->ramp = t->tick_frames < 64.f ? 64.f : t->tick_frames;
}

// pitch unit: linear = octaves relative to the sample's C-5 speed; Amiga = period
static float note_pitch(const k64_tracker_t *t, const u8 *s, int note) {
  float oct = (float)(note - 60) * (1.f / 12);
  if (linear(t)) return oct;
  return 14317056.f / ((float)S_C5(s) * exp2_(oct));
}

// Hz of a pitch (plus an offset in octaves, linear mode)
static float pitch_freq(const k64_tracker_t *t, const u8 *s, float pitch, float off) {
  if (linear(t)) return (float)S_C5(s) * exp2_(pitch + off);
  float per = pitch;
  if (off != 0.f) per /= exp2_(off);
  if (per < 1.f) per = 1.f;
  return 14317056.f / per;
}

// slide by `units` (E / F units: 1/192 octave, fine 1/768, extra fine 1/3072; Amiga: period x 4)
static void slide(const k64_tracker_t *t, k64_tracker_chan_t *c, float units, bool up) {
  if (linear(t)) c->pitch += (up ? units : -units) * (1.f / 192);
  else {
    c->pitch += (up ? -units : units) * 4.f;
    if (c->pitch < 1.f) c->pitch = 1.f;
  }
}

static k64_voice_t *mvox(k64_tracker_t *t, u32 i) { return &t->mixer->v[t->first + i]; }

// ---- voices ---------------------------------------------------------------------------------------

static void vox_free(k64_tracker_t *t, u32 i) {
  k64_tracker_voice_t *v = &t->vox[i];
  if (v->attached && t->ch[v->chan].vox == i + 1) t->ch[v->chan].vox = 0;
  v->active = 0;
  mvox(t, i)->on = false;
}

// voice for a new note: free, else a dying one, else the quietest background one, else the
// oldest
static u32 vox_pick(k64_tracker_t *t) {
  int best = -1;
  u32 score = 0;
  for (u32 i = 0; i < t->nvoices; i++) {
    k64_tracker_voice_t *v = &t->vox[i];
    u32 s;
    if (!v->active) s = 0xFFFFFFFFu;
    else if (v->dying) s = 0xF0000000u;
    else if (!v->attached) s = 0x80000000u + (u32)((1.f - v->fade) * 1000.f);
    else s = t->age - v->age < 0x40000000u ? t->age - v->age : 0x3FFFFFFFu;
    if (best < 0 || s > score) { best = (int)i; score = s; }
  }
  if (t->vox[best].active) {
    if (!t->vox[best].dying) t->stats.steals++;   // a live note lost for lack of voices
    vox_free(t, (u32)best);
  }
  return (u32)best;
}

// the note's sound ends: fast fade (no click), freed at the next tick
static void vox_cut(k64_tracker_t *t, u32 i) {
  k64_tracker_voice_t *v = &t->vox[i];
  if (!v->active || v->dying) return;
  v->dying = 1;
  k64_voice_volume(mvox(t, i), 0, 0, 64);
}

// key off: leaves the sustain loop (plays on to the end / the normal loop)
static void vox_keyoff(k64_tracker_t *t, u32 i) {
  k64_tracker_voice_t *v = &t->vox[i];
  if (!v->active || v->keyoff) return;
  if (!v->ins) {                       // sample mode: note off ends the note
    vox_cut(t, i);
    return;
  }
  v->keyoff = 1;
  if (v->sus) {
    k64_voice_t *m = mvox(t, i);
    u32 lb = S_LB(v->smp);
    v->sus = 0;
    m->data = (const s16 *)(t->mod + S_DATA(v->smp));
    m->len = S_LEN(v->smp);
    m->loop_start = lb;
  }
}

// ---- envelopes ------------------------------------------------------------------------------------

// value (y) of envelope `e` at tick `pos`: linear between nodes
static float env_at(const u8 *e, u32 pos) {
  u32 n = e[1];
  if (!n) return 0;
  const u8 *nd = e + 8;
  u32 i = 0;
  while (i + 1 < n && be16(nd + 3 * (i + 1) + 1) <= pos) i++;
  s32 y0 = (s8)nd[3 * i];
  if (i + 1 >= n) return (float)y0;
  u32 t0 = be16(nd + 3 * i + 1), t1 = be16(nd + 3 * (i + 1) + 1);
  s32 y1 = (s8)nd[3 * (i + 1)];
  if (t1 <= t0) return (float)y0;
  return (float)y0 + (float)(y1 - y0) * (float)(pos - t0) / (float)(t1 - t0);
}

// advances an envelope position by a tick, with its loops (the sustain loop until key off)
static u16 env_step(const u8 *e, u16 pos, bool keyoff) {
  u32 n = e[1];
  if (!n) return pos;
  u32 last = be16(e + 8 + 3 * (n - 1) + 1);
  u32 flags = e[0];
  pos++;
  if ((flags & 4) && !keyoff) {            // sustain loop
    u32 sb = be16(e + 8 + 3 * (e[4] < n ? e[4] : n - 1) + 1), se = be16(e + 8 + 3 * (e[5] < n ? e[5] : n - 1) + 1);
    if (pos > se) pos = (u16)sb;
  } else if (flags & 2) {                  // loop
    u32 lb = be16(e + 8 + 3 * (e[2] < n ? e[2] : n - 1) + 1), le = be16(e + 8 + 3 * (e[3] < n ? e[3] : n - 1) + 1);
    if (pos > le) pos = (u16)lb;
  }
  if (pos > last) pos = (u16)last;
  return pos;
}

// ---- per tick voice update ------------------------------------------------------------------------

static void vox_update(k64_tracker_t *t, u32 i, bool unused_first) {
  k64_tracker_voice_t *v = &t->vox[i];
  k64_voice_t *m = mvox(t, i);
  if (!v->active) return;
  if (v->dying) { vox_free(t, i); return; }
  if (!m->on) { vox_free(t, i); return; }
  (void)unused_first;
  bool first_tick = v->fresh;
  v->fresh = 0;
  const u8 *s = v->smp, *in = v->ins;
  k64_tracker_chan_t *c = &t->ch[v->chan];
  float cvol = 1.f, pit = 0.f;
  float pan = v->pan;
  if (v->attached) {
    // the channel's state, with its vibrato / tremolo of this tick
    float vol = (float)c->vol + c->trem;
    v->vol = vol < 0 ? 0 : vol > 64 ? 64 : vol;
    v->pan = (float)c->pan;
    pan = v->pan;
    pit = c->vib;
    v->freq = pitch_freq(t, s, c->pitch, c->vib);
    cvol = (float)c->cvol * (1.f / 64);
  }
  float env = 1.f, fade_step = 0.f;
  if (in) {
    const u8 *ev = in + I_ENV_VOL, *ep = in + I_ENV_PAN, *et = in + I_ENV_PIT;
    if (!first_tick) {
      if (ev[0] & 1) v->vpos = env_step(ev, v->vpos, v->keyoff);
      if (ep[0] & 1) v->ppos = env_step(ep, v->ppos, v->keyoff);
      if (et[0] & 1) v->tpos = env_step(et, v->tpos, v->keyoff);
    }
    if (ev[0] & 1) env = env_at(ev, v->vpos) * (1.f / 64);
    if (v->keyoff || (ev[0] & 1 && v->keyoff)) fade_step = (float)be16(in + 4) * (1.f / 2048);
    if (ep[0] & 1) {
      float e = env_at(ep, v->ppos) * (1.f / 32);
      pan += e * (32.f - (pan > 32.f ? pan - 32.f : 32.f - pan));
    }
    if (et[0] & 1 && !(et[0] & 0x80)) {
      float semis = env_at(et, v->tpos) * 0.5f;
      v->freq *= exp2_(semis * (1.f / 12));
    }
    // volume envelope reached its end after key off at level 0: the note is over
    if (v->keyoff && (ev[0] & 1) && v->vpos >= be16(ev + 8 + 3 * (ev[1] - 1) + 1) && env <= 0.f) {
      vox_cut(t, i);
      return;
    }
    if (!first_tick && v->keyoff) {
      v->fade -= fade_step;
      if (v->fade <= 0.f) { v->fade = 0; vox_cut(t, i); return; }
    }
    cvol *= (float)in[3] * (1.f / 128);
  }
  // final gain
  float g = v->vol * (1.f / 64) * (float)S_GVL(s) * (1.f / 64) * cvol * env * v->fade;
  g *= (float)t->gv * (1.f / 128) * (float)t->mv * (1.f / 128) * GAIN_MAX * t->gain;
  float p = pan;
  if (p < 0) p = 0;
  if (p > 64) p = 64;
  p = 32.f + (p - 32.f) * (float)t->sep * (1.f / 128);
  s32 gl = (s32)(g * (64.f - p) * (1.f / 64)), gr = (s32)(g * p * (1.f / 64));
  if (gl > 32767) gl = 32767;
  if (gr > 32767) gr = 32767;
  if (gl < 0) gl = 0;
  if (gr < 0) gr = 0;
  float st = v->freq / (float)t->rate * 65536.f;
  m->step = st >= 262143.f ? 262143u : st < 1.f ? 1u : (u32)st;
  k64_voice_volume(m, (s16)gl, (s16)gr, (u32)t->ramp);
  (void)pit;
}

// decoder for an ADPCM note: free (no voice on it) and not used in the current list
static k64_tracker_dec_t *dec_get(k64_tracker_t *t) {
  for (u32 k = 0; k < t->ndec; k++) {
    k64_tracker_dec_t *d = &t->dec[k];
    if (d->list == t->list) continue;
    bool busy = false;
    for (u32 i = 0; i < t->nvoices; i++) busy |= mvox(t, i)->on && mvox(t, i)->adpcm == &d->d;
    if (!busy) return d;
  }
  return NULL;
}

// starts the note on a new voice, `off` samples in
static void note_start(k64_tracker_t *t, u32 chn, int note, const u8 *smp, u32 smpn, u32 instn,
                       u32 offset) {
  k64_tracker_chan_t *c = &t->ch[chn];
  u32 i = vox_pick(t);
  k64_tracker_voice_t *v = &t->vox[i];
  k64_voice_t *m = mvox(t, i);
  k64_tracker_dec_t *dc = NULL;
  if (S_FLAGS(smp) & 8) {
    dc = dec_get(t);
    if (!dc || !k64_adpcm_load(&dc->a, t->mod + S_DATA(smp))) {   // no decoder: the note is lost
      if (!dc) t->stats.nodec++;
      return;
    }
  }
  *v = (k64_tracker_voice_t){ .active = 1, .chan = (u8)chn, .attached = 1, .note = (u8)note,
                              .sample = (u8)smpn, .inst = (u16)instn, .smp = smp,
                              .ins = get_inst(t, instn), .fade = 1.f, .age = ++t->age, .fresh = 1 };
  v->vol = c->vol;
  v->pan = c->pan;
  v->freq = pitch_freq(t, smp, c->pitch, 0);
  const u8 *d;
  u32 len, ls;
  if (dc) {
    dc->list = t->list;
    k64_voice_play_adpcm(m, &dc->d, &dc->a, 0x10000, 0, 0);
    goto started;
  }
  if ((S_FLAGS(smp) & 2) && S_ALT(smp)) {
    v->sus = 1;
    d = t->mod + S_ALT(smp);
    len = S_ALEN(smp);
    ls = S_SB(smp);
  } else {
    d = t->mod + S_DATA(smp);
    len = S_LEN(smp);
    ls = S_LB(smp);
  }
  K64_ASSERT(len > 0);
  if (ls != K64_NO_LOOP && ls >= len) ls = K64_NO_LOOP;
  k64_voice_play(m, (const s16 *)d, len, ls, 0x10000, 0, 0);
  if (offset && offset < len) m->idx = offset;
started:
  c->vox = (u8)(i + 1);
  c->lsmp = smp; c->lsmpn = (u16)smpn; c->linst = (u16)instn; c->lnote = (u8)note;
  c->vib = c->trem = 0;
  t->stats.notes++;
  vox_update(t, i, true);
  // start at the target volume at once (no ramp from silence)
  m->vol_l = m->tgt_l;
  m->vol_r = m->tgt_r;
  m->ramp = 0;
}

// the channel's voice leaves the channel (new note): NNA
static void nna_apply(k64_tracker_t *t, u32 chn, u32 nna) {
  k64_tracker_chan_t *c = &t->ch[chn];
  if (!c->vox) return;
  u32 i = c->vox - 1u;
  k64_tracker_voice_t *v = &t->vox[i];
  c->vox = 0;
  if (!v->active) return;
  v->attached = 0;
  switch (nna) {
  case 0: vox_cut(t, i); break;
  case 1: break;                       // continue
  case 2: vox_keyoff(t, i); break;     // note off
  default: vox_keyoff(t, i); break;    // fade: key off with the instrument's fade-out
  }
  if (nna == 3 && v->ins && !(v->ins[I_ENV_VOL] & 1)) v->keyoff = 1;
}

// duplicate check (DCT / DCA) against the channel's background voices
static void dup_check(k64_tracker_t *t, u32 chn, const u8 *ins, int note, u32 smpn) {
  u32 dct = ins[1], dca = ins[2];
  if (!dct) return;
  for (u32 i = 0; i < t->nvoices; i++) {
    k64_tracker_voice_t *v = &t->vox[i];
    if (!v->active || v->chan != chn || v->attached || v->dying) continue;
    bool dup = dct == 1 ? v->note == note : dct == 2 ? v->sample == smpn : v->ins == ins;
    if (!dup) continue;
    if (dca == 0) vox_cut(t, i);
    else vox_keyoff(t, i);
  }
}

// ---- row processing ------------------------------------------------------------------------------

static void trigger(k64_tracker_t *t, u32 chn, u32 note, u32 ins, bool has_ins, u32 offset) {
  k64_tracker_chan_t *c = &t->ch[chn];
  const u8 *smp = NULL;
  const u8 *in = NULL;
  u32 smpn = 0;
  int n = (int)note;
  if (t->flags & F_INST) {
    in = get_inst(t, c->inst);
    if (!in) return;
    n = I_KEY(in, note)[0];
    smpn = I_KEY(in, note)[1];
  } else {
    smpn = c->smp;
  }
  smp = get_sample(t, smpn);
  if (!smp) return;
  if (has_ins) {
    c->vol = S_VOL(smp);
    if (in) {
      if (!(in[6] & 0x80)) c->pan = (u8)(in[6] & 0x7F);
    }
    if (S_FLAGS(smp) & 4) c->pan = S_PAN(smp);
    if (!in && (S_FLAGS(smp) & 4)) c->pan = S_PAN(smp);
  }
  if (in) {
    dup_check(t, chn, in, (int)note, smpn);
    // pitch-pan separation
    if (in[8] || in[7]) {
      float p = (float)c->pan + (float)((int)note - (int)in[8]) * (float)(s8)in[7] * (1.f / 8);
      c->pan = (u8)(p < 0 ? 0 : p > 64 ? 64 : p);
    }
  }
  nna_apply(t, chn, in ? in[0] : 0);
  c->pitch = note_pitch(t, smp, n);
  c->note = (u8)note;
  c->vib_pos = 0;
  c->tremor_cnt = 0;
  note_start(t, chn, n, smp, smpn, in ? c->inst : 0, offset);
  if (in) t->vox[c->vox - 1].note = (u8)note;
}

static void vol_slide(k64_tracker_t *t, u8 *vol, u32 par, u32 maxv, bool tick0) {
  u32 x = par >> 4, y = par & 15;
  (void)t;
  int v = *vol;
  if (x == 15 && y) { if (tick0) v -= (int)y; }            // DFy fine down
  else if (y == 15 && x) { if (tick0) v += (int)x; }       // DxF fine up
  else if (!tick0) {
    if (y == 0) v += (int)x;
    else if (x == 0) v -= (int)y;
  }
  *vol = (u8)(v < 0 ? 0 : v > (int)maxv ? (int)maxv : v);
}

// tone portamento step toward the target
static void porta_to(k64_tracker_t *t, k64_tracker_chan_t *c, u32 amt) {
  float u = (float)amt;
  if (linear(t)) {
    float d = u * (1.f / 192);
    if (c->pitch < c->target) { c->pitch += d; if (c->pitch > c->target) c->pitch = c->target; }
    else if (c->pitch > c->target) { c->pitch -= d; if (c->pitch < c->target) c->pitch = c->target; }
  } else {
    float d = u * 4.f;
    if (c->pitch > c->target) { c->pitch -= d; if (c->pitch < c->target) c->pitch = c->target; }
    else if (c->pitch < c->target) { c->pitch += d; if (c->pitch > c->target) c->pitch = c->target; }
  }
}

static void vibrato(k64_tracker_t *t, k64_tracker_chan_t *c, u32 speed, u32 depth, bool fine) {
  float w = wave(c->vib_wave, c->vib_pos);
  float d = w * (float)depth * (1.f / 192);          // octaves: 1/192 octave per depth unit
  if (fine) d *= 0.25f;
  if (t->flags & F_OLDFX) d *= 2.f;
  c->vib = d;                                         // octaves (Amiga: pitch_freq turns it into a period ratio)
  c->vib_pos = (u8)(c->vib_pos + speed * 4);
}

static void fx_tick0(k64_tracker_t *t, u32 chn, bool volcol_g);

static void apply_volcol(k64_tracker_t *t, u32 chn, u32 v) {
  k64_tracker_chan_t *c = &t->ch[chn];
  if (v <= 64) c->vol = (u8)v;
  else if (v <= 74) { int x = c->vol + (int)(v - 65); c->vol = (u8)(x > 64 ? 64 : x); }
  else if (v <= 84) { int x = c->vol - (int)(v - 75); c->vol = (u8)(x < 0 ? 0 : x); }
  else if (v >= 128 && v <= 192) c->pan = (u8)(v - 128);
}

// sample the channel's instrument / sample plays for `note` (NULL: none)
static const u8 *chan_sample(const k64_tracker_t *t, const k64_tracker_chan_t *c, u32 note) {
  if (t->flags & F_INST) {
    const u8 *in = get_inst(t, c->inst);
    return in && note < 120 ? get_sample(t, I_KEY(in, note)[1]) : NULL;
  }
  return get_sample(t, c->smp);
}

// tone portamento target for `note`; false if the channel has no sample for it
static bool tone_target(const k64_tracker_t *t, k64_tracker_chan_t *c, u32 note, bool has_ins) {
  const u8 *smp = chan_sample(t, c, note);
  if (!smp) return false;
  int n = (int)note;
  if (t->flags & F_INST) n = I_KEY(get_inst(t, c->inst), note)[0];
  c->target = note_pitch(t, smp, n);
  if (has_ins) c->vol = S_VOL(smp);
  return true;
}

static void process_cell(k64_tracker_t *t, u32 chn, const u8 **pp) {
  const u8 *p = *pp;
  k64_tracker_chan_t *c = &t->ch[chn];
  u32 mask = p[1];
  p += 2;
  u32 note = 255 + 1, ins = 0, vol = 0, cmd = 0, par = 0;
  bool has_note = mask & 1, has_ins = mask & 2, has_vol = mask & 4;
  if (has_note) note = *p++;
  if (has_ins) ins = *p++;
  if (has_vol) vol = *p++;
  if (mask & 8) { cmd = p[0]; par = p[1]; p += 2; }
  *pp = p;
  c->cmd = (u8)cmd;
  c->par = (u8)par;
  c->volcol = has_vol ? (u8)vol : 0;
  c->delay = 0;
  if (has_ins && ins) {
    if (t->flags & F_INST) c->inst = (u8)ins;
    else c->smp = (u8)ins;
  }
  // memory for effects with `0` parameter
  u32 sub = par >> 4;
  bool tone = cmd == 7 || cmd == 12 || (has_vol && vol >= 193 && vol <= 202);
  u32 offset = 0;
  if (cmd == 15) {
    u32 o = par ? par : c->m_o;
    if (par) c->m_o = (u8)par;
    offset = (o << 8) + ((u32)c->hi_off << 16);
  }
  if (cmd == 19 && sub == 10) c->hi_off = (u8)(par & 15);
  if (cmd == 19 && sub == 13 && (par & 15) && has_note && note < 120) {
    // note delay: the note starts at tick x
    c->delay = (u8)(par & 15);
    c->d_note = (u8)note;
    c->d_ins = (u8)has_ins;
  } else if (has_note) {
    if (note < 120) {
      if (tone && c->vox && tone_target(t, c, note, has_ins)) {
        // tone portamento: no new note, slide to this one
      } else {
        trigger(t, chn, note, ins, has_ins, offset);
        c->target = c->pitch;
      }
    } else if (note == 254) {
      if (c->vox) vox_cut(t, c->vox - 1u);
    } else {                           // 255 (and 120): note off
      if (c->vox) vox_keyoff(t, c->vox - 1u);
    }
  } else if (has_ins && ins) {
    // instrument without a note: back to the sample's default volume
    const u8 *smp = chan_sample(t, c, c->note);
    if (smp) c->vol = S_VOL(smp);
  }
  if (has_vol) apply_volcol(t, chn, vol);
  fx_tick0(t, chn, false);
}

static const u8 g_tab[10] = { 0, 1, 4, 8, 16, 32, 64, 96, 128, 255 };

// effects on tick 0 (and the set-up of those that run on later ticks)
static void fx_tick0(k64_tracker_t *t, u32 chn, bool unused) {
  (void)unused;
  k64_tracker_chan_t *c = &t->ch[chn];
  u32 cmd = c->cmd, par = c->par, x = par >> 4, y = par & 15;
  // volume column memory-bound effects that act on tick 0
  u32 vc = c->volcol;
  c->vib = 0;
  c->trem = 0;
  switch (cmd) {
  case 1: if (par) t->speed = (u8)par; break;                                   // A
  case 2: t->nextorder = (u8)par; t->jump_set = 1; break;                       // B
  case 3: t->nextrow = (u16)par; t->brk_set = 1; break;                         // C
  case 4: if (par) c->m_d = (u8)par; vol_slide(t, &c->vol, c->m_d, 64, true); break;   // D
  case 5:                                                                        // E
  case 6: {                                                                      // F
    if (par) c->m_e = (u8)par;
    u32 q = c->m_e, qx = q >> 4, qy = q & 15;
    if (qx == 15 && qy) slide(t, c, (float)qy * 4.f, cmd == 6);
    else if (qx == 14 && qy) slide(t, c, (float)qy, cmd == 6);
    break;
  }
  case 7: if (par) { c->m_g = (u8)par; if (t->flags & F_COMPATG) c->m_e = (u8)par; } break;   // G
  case 8: if (x) c->m_hs = (u8)x; if (y) c->m_h = (u8)y; break;                  // H
  case 21: if (x) c->m_hs = (u8)x; if (y) c->m_h = (u8)y; break;                 // U
  case 11: if (par) c->m_d = (u8)par; break;                                     // K
  case 12: if (par) c->m_d = (u8)par; break;                                     // L
  default: break;
  }
  // letters: A=1 .. Z=26; M = 13 channel volume, N = 14, I = 9 tremor, J = 10, Q = 17, R = 18, S = 19, T = 20, V = 22, W = 23, X = 24
  switch (cmd) {
  case 9: if (par) c->m_i = (u8)par; break;                                      // I
  case 10: if (par) c->m_j = (u8)par; break;                                     // J
  case 13: c->cvol = (u8)(par > 64 ? 64 : par); break;                           // M
  case 14: if (par) c->m_n = (u8)par; vol_slide(t, &c->cvol, c->m_n, 64, true); break;   // N
  case 17: if (par) c->m_q = (u8)par; c->retrig_cnt = 0; break;                  // Q
  case 18: if (x) c->m_rs = (u8)x; if (y) c->m_r = (u8)y; break;                 // R
  case 20:                                                                       // T
    if (par >= 0x20) { t->tempo = (u8)par; set_tick_frames(t); }
    else if (par) c->m_t = (u8)par;
    break;
  case 22: t->gv = (u8)(par > 128 ? 128 : par); break;                           // V
  case 23: if (par) c->m_s = (u8)par; { int g = t->gv; u32 q = c->m_s, qx = q >> 4, qy = q & 15;
      if (qx == 15 && qy) g -= (int)qy; else if (qy == 15 && qx) g += (int)qx;
      t->gv = (u8)(g < 0 ? 0 : g > 128 ? 128 : g); } break;                      // W
  case 24: c->pan = (u8)((par * 64 + 127) / 255); break;                         // X
  case 19:                                                                       // S
    switch (x) {
    case 3: c->vib_wave = (u8)(y & 3); break;
    case 4: c->trem_wave = (u8)(y & 3); break;
    case 6: t->fdelay = (u8)(t->fdelay + y); break;
    case 7:
      if (y >= 3 && y <= 6 && c->vox) {
        // NNA of the playing note: 3 cut, 4 continue, 5 off, 6 fade (applied when the next note comes)
      }
      if (y <= 2) {
        for (u32 i = 0; i < t->nvoices; i++) {
          k64_tracker_voice_t *v = &t->vox[i];
          if (!v->active || v->chan != chn || v->attached) continue;
          if (y == 0) vox_cut(t, i); else vox_keyoff(t, i);
        }
      }
      break;
    case 8: c->pan = (u8)((y * 64 + 7) / 15); break;
    case 11:
      if (y == 0) c->loop_row = (u8)t->row;
      else {
        if (c->loop_cnt == 0) c->loop_cnt = (u8)y;
        else c->loop_cnt--;
        if (c->loop_cnt) { t->nextorder = t->order; t->nextrow = c->loop_row; t->jump_set = t->brk_set = 1; }
      }
      break;
    case 12: if (y == 0) { if (c->vox) vox_cut(t, c->vox - 1u); } else c->cutcnt = (u8)y; break;
    case 14: if (!t->pdelay) t->pdelay = (u8)y; break;
    default: break;
    }
    break;
  default: break;
  }
  // volume column effects with memory
  if (vc >= 193 && vc <= 202) { u32 g = g_tab[vc - 193]; if (g) c->m_g = (u8)g; }
  if (vc >= 203 && vc <= 212) { if (vc - 203) c->m_h = (u8)(vc - 203); }
  // vibrato on tick 0 only with old effects
  if (t->flags & F_OLDFX) {
    if (cmd == 8 || cmd == 11) vibrato(t, c, c->m_hs, c->m_h, false);
    if (cmd == 21) vibrato(t, c, c->m_hs, c->m_h, true);
    if (vc >= 203 && vc <= 212) vibrato(t, c, c->m_hs, c->m_h, false);
  }
}

// effects on ticks 1 .. speed - 1
static void fx_tickn(k64_tracker_t *t, u32 chn) {
  k64_tracker_chan_t *c = &t->ch[chn];
  u32 cmd = c->cmd, par = c->par, x = par >> 4, y = par & 15, vc = c->volcol;
  (void)x; (void)y;
  c->trem = 0;
  c->vib = 0;
  if (vc) {
    if (vc >= 85 && vc <= 94) { int v = c->vol + (int)(vc - 85); c->vol = (u8)(v > 64 ? 64 : v); }
    else if (vc >= 95 && vc <= 104) { int v = c->vol - (int)(vc - 95); c->vol = (u8)(v < 0 ? 0 : v); }
    else if (vc >= 105 && vc <= 114) slide(t, c, (float)(vc - 105) * 4.f, false);
    else if (vc >= 115 && vc <= 124) slide(t, c, (float)(vc - 115) * 4.f, true);
    else if (vc >= 193 && vc <= 202) porta_to(t, c, c->m_g * 4u);
    else if (vc >= 203 && vc <= 212) vibrato(t, c, c->m_hs, c->m_h, false);
  }
  switch (cmd) {
  case 4: vol_slide(t, &c->vol, c->m_d, 64, false); break;
  case 5: if (!((c->m_e >> 4) >= 14)) slide(t, c, (float)c->m_e * 4.f, false); break;
  case 6: if (!((c->m_e >> 4) >= 14)) slide(t, c, (float)c->m_e * 4.f, true); break;
  case 7: porta_to(t, c, (u32)c->m_g * 4u); break;
  case 8: vibrato(t, c, c->m_hs, c->m_h, false); break;
  case 21: vibrato(t, c, c->m_hs, c->m_h, true); break;
  case 11: vibrato(t, c, c->m_hs, c->m_h, false); vol_slide(t, &c->vol, c->m_d, 64, false); break;
  case 12: porta_to(t, c, (u32)c->m_g * 4u); vol_slide(t, &c->vol, c->m_d, 64, false); break;
  case 9: {   // tremor: on for x+1 ticks, off for y+1
    u32 on = (c->m_i >> 4) + 1, off = (c->m_i & 15) + 1;
    u32 ph = c->tremor_cnt % (on + off);
    c->tremor_cnt++;
    if (ph >= on) c->trem = -64.f;
    break;
  }
  case 10: {  // arpeggio
    u32 ph = t->tick % 3;
    u32 semis = ph == 0 ? 0 : ph == 1 ? (c->m_j >> 4) : (c->m_j & 15);
    if (linear(t)) c->vib = (float)semis * (1.f / 12);
    break;
  }
  case 14: vol_slide(t, &c->cvol, c->m_n, 64, false); break;
  case 17: {  // retrigger with volume change
    u32 qx = c->m_q >> 4, qy = c->m_q & 15;
    if (qy && ++c->retrig_cnt >= qy) {
      c->retrig_cnt = 0;
      int v = c->vol;
      static const s8 add[16] = { 0, -1, -2, -4, -8, -16, 0, 0, 0, 1, 2, 4, 8, 16, 0, 0 };
      if (qx == 6) v = v * 2 / 3; else if (qx == 7) v = v / 2; else if (qx == 14) v = v * 3 / 2;
      else if (qx == 15) v = v * 2; else v += add[qx];
      c->vol = (u8)(v < 0 ? 0 : v > 64 ? 64 : v);
      // restart the sample from the beginning
      if (c->lsmp) {
        if (c->vox) nna_apply(t, chn, 0);
        note_start(t, chn, c->lnote, c->lsmp, c->lsmpn, c->linst, 0);
      }
    }
    break;
  }
  case 18: {  // tremolo
    float w = wave(c->trem_wave, c->trem_pos);
    c->trem = w * (float)c->m_r * 2.f;
    c->trem_pos = (u8)(c->trem_pos + c->m_rs * 4);
    break;
  }
  case 20:    // tempo slide
    if (c->m_t) {
      int tp = t->tempo;
      if (c->m_t < 0x10) tp -= c->m_t; else if (c->m_t < 0x20) tp += c->m_t & 15;
      t->tempo = (u8)(tp < 32 ? 32 : tp > 255 ? 255 : tp);
      set_tick_frames(t);
    }
    break;
  case 23: {  // global volume slide
    u32 q = c->m_s, qx = q >> 4, qy = q & 15;
    int g = t->gv;
    if (qy == 0 && qx) g += (int)qx; else if (qx == 0 && qy) g -= (int)qy;
    t->gv = (u8)(g < 0 ? 0 : g > 128 ? 128 : g);
    break;
  }
  case 19:
    if ((par >> 4) == 12 && c->cutcnt && t->tick == c->cutcnt) { if (c->vox) vox_cut(t, c->vox - 1u); }
    break;
  default: break;
  }
}

// ---- song flow ------------------------------------------------------------------------------------

static void seek_row(k64_tracker_t *t, u32 row) {
  const u8 *p = t->pat + 4;
  for (u32 r = 0; r < row && r < t->rows; r++) p = skip_row(p);
  t->cur = p;
  t->curr = (u16)row;
}

// loads order `o` (skipping markers; past the end: loop or stop); false if the song ended
static bool load_order(k64_tracker_t *t, u32 o) {
  bool found = false;
  for (u32 guard = 0; guard < 300; guard++) {
    if (o >= t->norders || t->orders[o] == 255) {
      t->stats.loops++;
      if (!t->loop) { t->playing = false; return false; }
      o = 0;
      continue;
    }
    if (t->orders[o] == 254) { o++; continue; }
    found = true;
    break;
  }
  // guard exhausted (no valid order) or an order naming a missing pattern: the song ends
  if (!found || t->orders[o] >= t->npatterns) { t->playing = false; return false; }
  t->order = (u8)o;
  t->pat = pattern(t, t->orders[o]);
  t->rows = (u16)be16(t->pat);
  return true;
}

static void row_start(k64_tracker_t *t) {
  // seek to the row (jumps), then run the cells of the row
  if (t->curr != t->row) seek_row(t, t->row);
  const u8 *p = t->cur;
  u32 n = *p++;
  // only the previous row's channels can hold effect state (cmd / par / volcol / delay / vib / trem): clear those
  for (u32 k = 0; k < t->nfx; k++) {
    k64_tracker_chan_t *c = &t->ch[t->fx[k]];
    c->cmd = c->par = c->volcol = c->delay = 0;
    c->vib = c->trem = 0;
  }
  // first pass: read every cell's effect so that A / B / C / S are known; then process
  const u8 *q = p;
  u32 lo = 0, hi = 0;                      // channels processed in this row (bit masks 0..31, 32..63)
  for (u32 k = 0; k < n; k++) {
    u32 chn = q[0] & 63;
    if (!t->ch[chn].mute) {
      process_cell(t, chn, &q);
      if (chn < 32) lo |= 1u << chn; else hi |= 1u << (chn - 32);
    } else { u32 m = q[1]; q += 2 + (m & 1) + (m >> 1 & 1) + (m >> 2 & 1) + 2 * (m >> 3 & 1); }
  }
  u32 nfx = 0;                             // ascending: the per-tick pass keeps the channel order of a full scan
  for (u32 ch = 0; lo; lo >>= 1, ch++)
    if (lo & 1) t->fx[nfx++] = (u8)ch;
  for (u32 ch = 32; hi; hi >>= 1, ch++)
    if (hi & 1) t->fx[nfx++] = (u8)ch;
  t->nfx = (u8)nfx;
  t->cur = q;
  t->curr = (u16)(t->row + 1);
  t->stats.rows++;
}

static void next_row(k64_tracker_t *t) {
  if (t->pdelay) { t->pdelay--; if (t->pdelay) { t->tick = 0; return; } }
  u32 order = t->order, row = t->row + 1;
  bool jump = t->jump_set, brk = t->brk_set;
  if (jump || brk) {
    order = jump ? t->nextorder : order + 1;
    row = brk ? t->nextrow : 0;
    t->jump_set = t->brk_set = 0;
    if (!load_order(t, order)) return;
    if (row >= t->rows) row = 0;
  } else if (row >= t->rows) {
    if (!load_order(t, order + 1)) return;
    row = 0;
  }
  t->row = (u16)row;
  if (t->curr != t->row) seek_row(t, t->row);
}

// ---- tick -------------------------------------------------------------------------------------------

static void run_tick(k64_tracker_t *t) {
  if (t->playing) {
    if (t->tick == 0 && !t->started) {
      row_start(t);
    } else if (t->tick == 0 && t->pdelay == 0) {
      row_start(t);
    } else {
      for (u32 k = 0; k < t->nfx; k++) {   // channels outside the row's list have no delay / cmd / volcol
        u32 ch = t->fx[k];
        k64_tracker_chan_t *c = &t->ch[ch];
        if (c->delay && t->tick == c->delay) {
          c->delay = 0;
          // delayed note
          u32 note = c->d_note;
          if (note < 120) trigger(t, ch, note, 0, c->d_ins, 0);
        }
        if (c->cmd || c->volcol) fx_tickn(t, ch);
      }
    }
    t->started = 1;
  }
  t->stats.ticks++;
  bool first = t->tick == 0;
  for (u32 i = 0; i < t->nvoices; i++) vox_update(t, i, first);
  if (!t->playing) return;
  t->tick++;
  if (t->tick >= (u32)t->speed + t->fdelay) {
    t->tick = 0;
    t->fdelay = 0;
    next_row(t);
  }
}

void k64_tracker_tick(void *ctx, u32 frame, u32 n) {
  k64_tracker_t *t = ctx;
  if (frame == 0) {                        // a new record list: decoders in use have played in it
    t->list++;
    for (u32 k = 0; k < t->ndec; k++)
      for (u32 i = 0; i < t->nvoices; i++)
        if (mvox(t, i)->on && mvox(t, i)->adpcm == &t->dec[k].d) t->dec[k].list = t->list;
  }
  // no module tick in this block: no voice starts (the mixer keeps its voice list)
  t->mixer->tick_same = t->frames_left > 0.f;
  while (t->frames_left <= 0.f) {
    run_tick(t);
    t->frames_left += t->tick_frames;
  }
  t->frames_left -= (float)n;
}

// ---- API --------------------------------------------------------------------------------------------

void k64_tracker_init(k64_tracker_t *t, k64_mixer_t *m, u32 first, u32 nvoices, u32 rate) {
  K64_ASSERT(first + nvoices <= K64_MIXER_VOICES && nvoices && rate);
  __builtin_memset(t, 0, sizeof *t);
  t->mixer = m;
  t->first = first;
  t->nvoices = nvoices;
  t->rate = rate;
  t->gain = 1.f;
  t->loop = true;
  t->tempo = 125;
  set_tick_frames(t);
}

bool k64_tracker_play(k64_tracker_t *t, const void *blob) {
  const u8 *b = blob;
  if (be32(b) != 0x4B365431) return false;                   // "K6T1"
  k64_tracker_stop(t);
  t->mod = b;
  t->flags = (u16)be16(b + 4);
  t->speed = b[6];
  t->tempo = b[7];
  t->gv = b[8];
  t->mv = b[9];
  t->sep = b[10];
  t->norders = (u16)be16(b + 12);
  t->ninst = (u16)be16(b + 14);
  t->nsamples = (u16)be16(b + 16);
  t->npatterns = (u16)be16(b + 18);
  t->orders = b + be32(b + 24);
  for (u32 i = 0; i < K64_TRACKER_CHANNELS; i++) {
    k64_tracker_chan_t *c = &t->ch[i];
    __builtin_memset(c, 0, sizeof *c);
    u32 p = b[64 + i];
    c->pan = (u8)(p == 100 || (p & 0x7F) > 64 ? 32 : (p & 0x7F));
    c->mute = p >= 128;
    c->surround = p == 100;
    c->cvol = b[128 + i];
    if (c->cvol > 64) c->cvol = 64;
  }
  t->tick = t->speed ? 0 : 0;
  t->nfx = 0;                              // every channel was just cleared
  t->frames_left = 0;
  set_tick_frames(t);
  t->started = 0;
  t->pdelay = t->fdelay = t->jump_set = t->brk_set = 0;
  t->row = t->curr = 0;
  t->playing = false;
  if (!load_order(t, 0)) return false;
  t->curr = 0;
  seek_row(t, 0);
  t->playing = true;
  return true;
}

bool k64_tracker_play_at(k64_tracker_t *t, const void *blob, u32 order) {
  if (!k64_tracker_play(t, blob)) return false;
  if (!order) return true;
  t->playing = false;
  if (order >= t->norders || !load_order(t, order)) return false;
  t->row = t->curr = 0;
  seek_row(t, 0);
  t->playing = true;
  return true;
}

void k64_tracker_stop(k64_tracker_t *t) {
  t->playing = false;
  for (u32 i = 0; i < t->nvoices; i++)
    if (t->vox[i].active) vox_cut(t, i);
}

void k64_tracker_adpcm(k64_tracker_t *t, k64_tracker_dec_t *dec, u32 n) {
  t->dec = dec;
  t->ndec = n;
  for (u32 k = 0; k < n; k++) dec[k].list = 0;
}

void k64_tracker_gain(k64_tracker_t *t, float gain) { t->gain = gain; }

void k64_tracker_loop(k64_tracker_t *t, bool loop) { t->loop = loop; }
