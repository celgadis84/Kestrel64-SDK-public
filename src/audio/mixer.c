// kestrel64-sdk — voice mixer: record list builder and the CPU reference of the RSP mixer.
//
// Arithmetic (shared by the RSP overlay and k64_mixer_run_cpu, docs/AUDIO.md), per output
// frame f of a record with p = frac + (f - start) * step, i = p >> 16, x = p & 0xFFFF:
//   v   = (s[i] * 65536 + (s[i+1] - s[i]) * x) >> 16              linear interpolation
//   t   = clamp16((v * vol * 2 + 0x8000) >> 16)                    Q15 volume (vmulf)
//   vol = vol_start + (f - start) * d                              with a RAMP record (d),
//                                                                  else d = 0
//   out = clamp16(out + t)                                         per channel (vadd)
//
// VADPCM (kgfx ADPCM overlay): each ADPCM voice decodes its stream into a ring of
// K64_ADPCM_RING samples, in groups of K64_ADPCM_GROUP (16 frames) decoded ahead of the mix
// position; the voice mixes from the ring as a looped sample. A group that crosses the end of
// a looped sample is split into decode records, the part after the loop point reads the loop
// state (slot 0). Each group's last record stores the state for the next group in its slot,
// so the records of one list read only slots written by earlier lists (or earlier records of
// the same list): the list can be run twice (RSP, then the CPU reference) with one result.
#include <k64/k64.h>

#define SRCBUF_BYTES 0x460                     // RSP source buffer (kgfx.S SRCBUF)
#define ADPCM_GROUPS (K64_ADPCM_RING / K64_ADPCM_GROUP)   // decode groups in a voice's ring
#define ADPCM_GFRAMES (K64_ADPCM_GROUP / 16)              // 16-frame records per group

// big-endian u32 at p
static u32 be32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }

bool k64_adpcm_load(k64_adpcm_t *a, const void *blob) {
  const u8 *b = blob;
  if (be32(b) != 0x4B364131) return false;   // "K6A1"
  a->rate = be32(b + 4); a->len = be32(b + 8); a->loop_start = be32(b + 12);
  a->nframes = be32(b + 16); a->npred = be32(b + 20);
  a->codebook = (const s16 *)(b + be32(b + 24));
  a->frames = b + be32(b + 28);
  // loop state: 8 big-endian s16 right after the 32-byte header
  for (u32 i = 0; i < 8; i++) a->loop_state[i] = (s16)(b[32 + i * 2] << 8 | b[33 + i * 2]);
  return true;
}

void k64_voice_play(k64_voice_t *v, const s16 *data, u32 len, u32 loop_start, u32 step,
                    s16 vol_l, s16 vol_r) {
  K64_ASSERT(step > 0 && step < 0x40000 && len > 0);
  K64_ASSERT(loop_start == K64_NO_LOOP || loop_start < len);
  v->data = data; v->len = len; v->loop_start = loop_start;
  v->idx = 0; v->frac = 0; v->step = step;
  v->vol_l = v->tgt_l = vol_l; v->vol_r = v->tgt_r = vol_r;
  v->ramp = 0;
  v->on = true;
  v->adpcm = NULL; v->left = 0;
}

void k64_voice_play_adpcm(k64_voice_t *v, k64_adpcm_voice_t *d, const k64_adpcm_t *a, u32 step,
                          s16 vol_l, s16 vol_r) {
  K64_ASSERT(((u32)d & 15) == 0 && ((u32)a->codebook & 7) == 0);
  K64_ASSERT(a->npred >= 1 && a->npred <= 8 && a->nframes > 0);
  if (a->loop_start == K64_NO_LOOP)
    K64_ASSERT(a->len < a->nframes * 16);      // the guard sample is decoded
  else
    K64_ASSERT(a->loop_start % 16 == 0 && a->loop_start < a->len && a->len == a->nframes * 16);
  d->codebook = K64_PHYS(a->codebook);
  d->codebook_len1 = a->npred * 32 - 1;
  d->mirror = K64_PHYS(&d->ring[K64_ADPCM_RING]);
  d->self = K64_PHYS(d);
  // slot 0 is the loop state; the group slots are written before they are read
  for (u32 k = 0; k < 8; k++) {
    d->state[0][k] = a->loop_state[k];
    for (u32 g = 1; g <= ADPCM_GROUPS; g++) d->state[g][k] = 0;
  }
  // the first record reads slot 1 (the zero start state); the list builder checks no restart
  // happens inside one list (starts)
  d->a = a; d->dec = 0; d->src = 0; d->rd = 0; d->in = 1; d->ended = false;
  d->fb[0] = d->fb[1] = NULL; d->lap = 0;
  d->starts++;
  // header and state only: the ring is filled by the decoder later
  k64_dcache_writeback(d, (u32)((u8 *)d->ring - (u8 *)d));
  k64_voice_play(v, d->ring, K64_ADPCM_RING, 0, step, vol_l, vol_r);
  v->adpcm = d;
  v->left = a->len;
}

void k64_voice_volume(k64_voice_t *v, s16 vol_l, s16 vol_r, u32 frames) {
  K64_ASSERT(vol_l - v->vol_l <= 32767 && v->vol_l - vol_l <= 32767);
  K64_ASSERT(vol_r - v->vol_r <= 32767 && v->vol_r - vol_r <= 32767);
  v->tgt_l = vol_l; v->tgt_r = vol_r;
  // a target equal to the current volume is no ramp (a zero step over `frames` mixes the same):
  // the list builder keeps its one-record fast path for the voice (players re-set it every tick)
  if (vol_l == v->vol_l && vol_r == v->vol_r) frames = 0;
  v->ramp = frames;
  if (!frames) { v->vol_l = vol_l; v->vol_r = vol_r; }
}

// Decode records for an ADPCM voice up to stream sample `need` (exclusive), whole groups.
// The decoder's fields are kept in locals (the record stores may alias them) and stored back.
static u32 adpcm_records(k64_adpcm_voice_t *d, k64_mixrec_t *r, u32 cap, u32 need) {
  const k64_adpcm_t *a = d->a;
  u32 dec = d->dec;
  if (dec >= need) return 0;
  u32 nr = 0, groups = 0;
  u32 src = d->src, in = d->in, lap = d->lap, nframes = a->nframes;
  bool ended = d->ended;
  u32 ring = K64_PHYS(d->ring), self = K64_PHYS(d);
  // the frames' RDRAM address (a streamed source reads the window of the current lap)
  u32 fbase = K64_PHYS(d->fb[lap] ? d->fb[lap] : a->frames);
  // chain: the last record completed a group and ends at output oend with nfr frames; the
  // next group continues it (same input run, next ring group) unless the sample loops or the
  // ring wraps first. One record covers up to 256 frames (the overlay decodes 16 at a time),
  // storing only the state after its last group (intermediate slots are never read: a list
  // starts at the group after the previous list's last one)
  bool chain = false;
  u32 oend = 0, nfr = 0;
  while (dec < need) {
    // g: ring group being decoded; next: state slot before the group after it
    u32 g = dec / K64_ADPCM_GROUP % ADPCM_GROUPS, next = 1 + (g + 1) % ADPCM_GROUPS;
    u32 o = ring + g * K64_ADPCM_GROUP * 2;
    if (!ended && nframes - src >= ADPCM_GFRAMES) {
      // whole groups with no loop / end in them, up to the ring's end: one record (or more
      // frames for the previous one), as the loop below would give them group by group
      u32 ng = (need - dec + K64_ADPCM_GROUP - 1) / K64_ADPCM_GROUP;
      if (ng > ADPCM_GROUPS - g) ng = ADPCM_GROUPS - g;
      if (ng > (nframes - src) / ADPCM_GFRAMES) ng = (nframes - src) / ADPCM_GFRAMES;
      u32 k = ng * ADPCM_GFRAMES;
      next = 1 + (g + ng) % ADPCM_GROUPS;
      if (chain && o == oend && nfr + k <= 256) {
        u32 *w = r[nr - 1].w;
        w[1] += k << 24;
        w[2] = (w[2] & 0x80FFFFFF) | next << 24;
        nfr += k;
      } else {
        K64_ASSERT(nr < cap);
        u32 *w = r[nr++].w;
        w[0] = 2;
        w[1] = (k - 1) << 24 | (fbase + src * 9);
        w[2] = (u32)(o == ring) << 31 | next << 24 | o;
        w[3] = in << 24 | self;
        nfr = k;
      }
      chain = true;
      oend = o + k * 32;
      in = next;
      src += k;
      dec += ng * K64_ADPCM_GROUP;
      groups += ng;
      continue;
    }
    u32 left = ADPCM_GFRAMES;
    while (left && !ended) {
      if (src == nframes) {
        if (a->loop_start == K64_NO_LOOP) { ended = true; break; }
        // loop: the rest is decoded from the loop point, starting from the loop state (slot 0)
        src = a->loop_start / 16;
        in = 0;
        lap ^= 1;
        fbase = K64_PHYS(d->fb[lap] ? d->fb[lap] : a->frames);
        chain = false;
      }
      // frames of this record; last: it completes the group, so the state after it is stored
      u32 k = nframes - src < left ? nframes - src : left;
      bool last = k == left;
      if (chain && o == oend && nfr + k <= 256) {
        // continues the previous record: more frames, and the state after them stored
        u32 *w = r[nr - 1].w;
        w[1] += k << 24;
        w[2] = (w[2] & 0x80FFFFFF) | (last ? next : 0) << 24;
        nfr += k;
        chain = last;
        oend = o + k * 32;
        in = last ? next : 0;
        src += k;
        o += k * 32;
        left -= k;
        continue;
      }
      chain = last;
      oend = o + k * 32;
      nfr = k;
      K64_ASSERT(nr < cap);
      // decode record, layout as read by adpcm_cpu
      u32 *w = r[nr++].w;
      w[0] = 2;
      w[1] = (k - 1) << 24 | (fbase + src * 9);
      w[2] = (u32)(o == ring) << 31 | (last ? next : 0) << 24 | o;
      w[3] = in << 24 | self;
      // after a loop split the next record starts from the loop state (slot 0), else from next
      in = last ? next : 0;
      src += k;
      o += k * 32;
      left -= k;
    }
    dec += K64_ADPCM_GROUP;
    groups++;
  }
  d->dec = dec; d->src = src; d->in = (u8)in; d->lap = lap; d->ended = ended;
  // no decoding over samples still to be mixed
  K64_ASSERT(groups < ADPCM_GROUPS && dec <= d->rd + K64_ADPCM_RING);
  return nr;
}

// Records for one voice over frames [start, start + n) of a block; advances the voice.
static u32 voice_records(k64_voice_t *v, k64_mixrec_t *r, u32 cap, u32 start, u32 n) {
  u32 nr = 0;
  while (n && v->on) {
    u64 p0 = ((u64)v->idx << 16) | v->frac;
    u64 end = (u64)v->len << 16;
    bool fin = v->loop_start == K64_NO_LOOP;
    bool oneshot = v->adpcm && v->adpcm->a->loop_start == K64_NO_LOOP;
    if (oneshot && v->idx + v->left <= v->len) {  // ADPCM one-shot: ends inside the ring
      end = (u64)(v->idx + v->left) << 16;
      fin = true;
    }
    // frames before the position reaches end; the common case (end further than the n frames)
    // needs no 64-bit division: nmax >= n  <=>  end - p0 > (n - 1) * step
    u32 count = n;
    if (end - p0 <= (u64)((n - 1) * v->step)) {
      u32 nmax = (u32)((end - p0 - 1) / v->step) + 1;
      if (nmax < n) count = nmax;
    }
    s32 dl = 0, dr = 0;
    if (v->ramp) {                             // cut at the ramp end, step per frame
      if (count > v->ramp) count = v->ramp;
      dl = (v->tgt_l - v->vol_l) / (s32)v->ramp;
      dr = (v->tgt_r - v->vol_r) / (s32)v->ramp;
    }
    u32 last = (u32)(((u32)v->frac + (count - 1) * v->step) >> 16) + 1;  // highest sample read
    u32 src = K64_PHYS(&v->data[v->idx]);
    // RDRAM the RSP fetches: from src's 8-byte line through the last sample
    u32 bytes = (src & 7) + (last + 1) * 2;
    K64_ASSERT(bytes <= SRCBUF_BYTES);
    // out of records (many voices with ramps / short loops in a long list): the voice holds
    // its position for the rest of this block instead of stopping the program
    if (nr + 2 > cap) { k64_mixer_dropped++; break; }
    if (dl | dr) r[nr++] = (k64_mixrec_t){ .w = { 3, (u32)(u16)dl << 16 | (u16)dr } };
    r[nr++] = (k64_mixrec_t){
      .src = (((bytes + 7) / 8 - 1) << 24) | src, .step = v->step, .frac = v->frac,
      .start = (u8)start, .count1 = (u8)(count - 1), .vol_l = v->vol_l, .vol_r = v->vol_r };
    u64 p = p0 + (u64)count * v->step;
    if (v->ramp) {
      v->vol_l = (s16)(v->vol_l + dl * (s32)count);
      v->vol_r = (s16)(v->vol_r + dr * (s32)count);
      v->ramp -= count;
      if (!v->ramp) { v->vol_l = v->tgt_l; v->vol_r = v->tgt_r; }
    }
    if (v->adpcm) {
      // the decoder follows the voice position (rd is a stream sample index)
      u32 adv = (u32)(p >> 16) - v->idx;
      v->adpcm->rd += adv;
      if (oneshot) v->left -= adv;
    }
    // end reached: a one-shot stops; a loop wraps back into its loop by the loop length
    if (p >= end) {
      if (fin) { v->on = false; break; }
      u64 span = (u64)(v->len - v->loop_start) << 16;
      while (p >= end) p -= span;
    }
    v->idx = (u32)(p >> 16);
    v->frac = (u16)p;
    start += count;
    n -= count;
  }
  return nr;
}

// Decode records go to a scratch list while the blocks are built (a voice may start in any
// block), then in front of the mix records.
static k64_mixrec_t dec_recs[K64_MIXER_VOICES * 24];
u32 k64_mixer_dropped;
// Aux bus copies of one block's voice records (k64_mixer_t.aux).
static k64_mixrec_t aux_recs[K64_MIXER_VOICES * 8];

// Q15 product, the rounding of vmulf is not needed here (aux is an effect input)
static inline s16 qmul(s32 a, s32 send) { return (s16)((a * send) >> 15); }

// Copies a voice's records (RAMP + voice) with volumes and ramp steps scaled by the send.
static u32 aux_records(const k64_mixrec_t *r, u32 n, k64_mixrec_t *o, u32 cap, s16 send) {
  K64_ASSERT(n <= cap);
  for (u32 k = 0; k < n; k++) {
    o[k] = r[k];
    if (r[k].src == 3)
      o[k].w[1] = (u32)(u16)qmul((s16)(r[k].w[1] >> 16), send) << 16 | (u16)qmul((s16)r[k].w[1], send);
    else { o[k].vol_l = qmul(r[k].vol_l, send); o[k].vol_r = qmul(r[k].vol_r, send); }
  }
  return n;
}

// Whole-list build (no tick, no aux bus: the voices do not change between blocks): voice by
// voice instead of block by block. Each ADPCM voice gets its decode records in one go. A voice
// with no ramp whose position stays before its end (or loop wrap) over the whole list has one
// record per block: those are written straight to their place in the list (the common case,
// see direct_records). The others (a ramp, a stop or a wrap inside the list) get their records
// at the tail of `recs` (32-bit arithmetic, or voice_records with a ramp), copied into place
// after. Same records as the block by block build, except the order of the decode records of
// different voices (each voice's own are in order; the voices' decoders are independent).
// Returns 0 without touching anything when it does not apply (a decode that would need the
// ring space of samples mixed in this list, a voice looping on less than 4 blocks, a list that
// might not fit `cap`): the caller then builds block by block.
#define WL_BLOCKS 16

// MIXPV (docs/AUDIO.md "Persistent voices"): the voices with one record per block go into one
// table record each, after the list's END, and a MIXPV record at the start of every block
// mixes them all (the RSP walks the table, advances each voice by a block and keeps the result
// in pv_work for the next block). 0: one record per voice and block (direct_records).
#ifndef K64_MIXER_PV
#define K64_MIXER_PV 1
#endif
// Table entries: a voice over a run of whole blocks with no end / wrap in them (first, last
// block). Chunks of 8 records: 7 entries, then a header record with 2 bytes (first, last) per
// entry. A voice that wraps or stops inside the list has an entry per run of such blocks and
// ordinary records in the blocks where it wraps or stops.
#define PV_MAX  (2 * K64_MIXER_VOICES)
#define PV_WORK ((PV_MAX + 6) / 7 * 8)              // whole 8-record chunks (the RSP writes 128 B)
// written only by the RSP (the CPU reference keeps its own copy): never in D$ after the first
// invalidate below
static k64_mixrec_t pv_work[PV_WORK] __attribute__((aligned(16)));

// The table record of a voice at sample idx + frac / 65536 (frames 0 .. 127; the RSP sets the
// count of a short last block). The DMA length covers any block start (src & 7 up to 7, frac
// up to 0xFFFF).
static void pv_entry(k64_mixrec_t *t, const s16 *data, u32 idx, u32 frac, u32 step, u32 w3) {
  u32 last = ((0xFFFFu + (K64_MIXER_BLOCK - 1) * step) >> 16) + 1;   // highest sample read
  u32 bytes = 7 + (last + 1) * 2;
  K64_ASSERT(bytes <= SRCBUF_BYTES);
  t->w[0] = (((bytes + 7) >> 3) - 1) << 24 | (K64_PHYS(data) + idx * 2);
  t->w[1] = step;
  t->w[2] = frac << 16 | (K64_MIXER_BLOCK - 1);
  t->w[3] = w3;
}

// The table record of a voice with no end / wrap in the list, and the voice advanced over the
// list's frames. Returns the samples advanced.
static u32 pv_record(k64_mixrec_t *t, k64_voice_t *v, u32 frames) {
  u32 step = v->step, idx = v->idx;
  pv_entry(t, v->data, idx, v->frac, step, (u32)(u16)v->vol_l << 16 | (u16)v->vol_r);
  u32 q = v->frac + frames * step;
  v->idx = idx + (q >> 16);
  v->frac = (u16)q;
  return q >> 16;
}

#if !K64_MIXER_PV
// The records of a voice with one record per block (no ramp, no end within the list), each
// written at its slot: an add and a few shifts per block, no multiply but for a short last
// block. Same records as the general loop gives. Plain 32-bit stores (merged into 64-bit ones,
// with their shifts, they cost more). Returns the samples advanced.
static u32 __attribute__((noinline, optimize("no-store-merging")))
direct_records(k64_mixrec_t *recs, const u16 *slot, u32 nb, u32 last_n, k64_voice_t *v) {
  u32 step = v->step, idx = v->idx, frac = v->frac, i0 = idx;
  u32 dphys = K64_PHYS(v->data), w3 = (u32)(u16)v->vol_l << 16 | (u16)v->vol_r;
  u32 bstep = K64_MIXER_BLOCK * step;
  for (u32 b = 0; b < nb; b++) {
    u32 n = K64_MIXER_BLOCK, q = frac + bstep;
    if (b + 1 == nb) { n = last_n; q = frac + n * step; }
    u32 src = dphys + idx * 2;
    u32 last = ((q - step) >> 16) + 1;               // highest sample read
    u32 bytes = (src & 7) + (last + 1) * 2;          // from src's 8-byte line through it
    u32 *w = recs[slot[b]].w;
    w[0] = (((bytes + 7) >> 3) - 1) << 24 | src;
    w[1] = step;
    w[2] = frac << 16 | (n - 1);                     // frac, start 0, count1
    w[3] = w3;
    idx += q >> 16;
    frac = q & 0xFFFF;
  }
  v->idx = idx; v->frac = (u16)frac;
  return idx - i0;
}
#endif

static u32 build_whole(k64_mixer_t *m, k64_mixrec_t *recs, u32 cap, s16 *out, u32 frames) {
  u32 nb = (frames + K64_MIXER_BLOCK - 1) / K64_MIXER_BLOCK;
  if (nb > WL_BLOCKS) return 0;
  u8 act[K64_MIXER_VOICES];
  u32 nact = 0, bound = 0, ndmax = 0;
  for (u32 i = 0; i < K64_MIXER_VOICES; i++) {
    k64_voice_t *v = &m->v[i];
    if (!v->on) continue;
    // a loop shorter than 4 blocks at the fastest step may wrap more than once per block
    if (v->loop_start != K64_NO_LOOP && v->len - v->loop_start < 4 * K64_MIXER_BLOCK * 4) return 0;
    if (v->adpcm) {
      const k64_adpcm_voice_t *d = v->adpcm;
      // decode up to the last sample the list reads (+1: the interpolation neighbour), within
      // the ring room ahead of the samples still to be mixed
      u32 need = d->rd + (((u32)v->frac + (frames - 1) * v->step) >> 16) + 2;
      if (need + K64_ADPCM_GROUP - 1 > d->rd + K64_ADPCM_RING) return 0;
      // groups to decode, each split where the sample loops (a loop under 16 frames: often)
      const k64_adpcm_t *a = d->a;
      u32 per = 1;
      if (a->loop_start != K64_NO_LOOP) {
        u32 lf = a->nframes - a->loop_start / 16;
        per = 2 + (ADPCM_GFRAMES + lf - 1) / lf;
      }
      ndmax += ((need > d->dec ? need - d->dec : 0) / K64_ADPCM_GROUP + 1) * per;
    }
    act[nact++] = (u8)i;
    bound += v->ramp ? 5 : 2;                  // records per block: ramp split + RAMPs, a wrap
  }
  // decode records, BLOCKs and ENDs, the mix records, and as many again in the tail
  if (ndmax + 1 + nb + 1 + 2 * (bound * nb + nact) > cap) return 0;
  // decode records, straight to the front
  u32 nd = 0;
  for (u32 j = 0; j < nact; j++) {
    k64_voice_t *v = &m->v[act[j]];
    if (!v->adpcm) continue;
    u32 need = v->adpcm->rd + (((u32)v->frac + (frames - 1) * v->step) >> 16) + 2;
    nd += adpcm_records(v->adpcm, recs + nd, ndmax - nd, need);
  }
  u32 front = 0;
  if (nd) { recs[nd] = (k64_mixrec_t){ .src = 1 }; front = nd + 1; }
  // records per voice and block: 1 for the direct voices (bit j of `direct`), the others' at
  // the tail of recs (vr[j]), counted in cnt
  u8 cnt[K64_MIXER_VOICES][WL_BLOCKS];
  u32 tail = cap, direct = 0;
  k64_mixrec_t *vr[K64_MIXER_VOICES];
  u32 last_n = frames - (nb - 1) * K64_MIXER_BLOCK;
#if K64_MIXER_PV
  k64_mixrec_t pvt[PV_MAX];                   // the table entries, in voice order
  u8 pvb[PV_MAX][2];                          // their first and last block
  u32 npv = 0;
#endif
  for (u32 j = 0; j < nact; j++) {
    k64_voice_t *v = &m->v[act[j]];
    if (!v->ramp) {
      // lim: where the position ends (a one-shot within the ring) or wraps (loop, ring); the
      // position after the list stays before it: one record per block (lim is fixed meanwhile,
      // idx + left of a one-shot does not move)
      bool oneshot = v->adpcm && v->adpcm->a->loop_start == K64_NO_LOOP;
      u32 lim = oneshot && v->idx + v->left <= v->len ? v->idx + v->left : v->len;
      if (v->idx + (((u32)v->frac + frames * v->step) >> 16) < lim) {
        direct |= 1u << j;
#if K64_MIXER_PV
        // one table entry over every block
        u32 adv = pv_record(&pvt[npv], v, frames);
        pvb[npv][0] = 0; pvb[npv][1] = (u8)(nb - 1);
        npv++;
        if (v->adpcm) { v->adpcm->rd += adv; if (oneshot) v->left -= adv; }
#endif
        continue;
      }
    }
    u32 room = (v->ramp ? 5 : 2) * nb + 1;     // this voice's share of `bound` (+1: a wrap and a stop in one block)
    tail -= room;
    k64_mixrec_t *r = recs + tail;
    vr[j] = r;
    if (!v->ramp) {
      // no ramp: the records of each block in 32-bit arithmetic, split where the position
      // reaches the end (lim - idx is at most a block of samples): a one-shot stops there, a
      // loop wraps back by its length (at least 4 blocks long here, so once per block at most).
      // Same records and voice state as voice_records gives.
      bool oneshot = v->adpcm && v->adpcm->a->loop_start == K64_NO_LOOP;
      u32 step = v->step, idx = v->idx, frac = v->frac, left = v->left, rd = 0;
      u32 span = v->len - v->loop_start;
      u32 w3 = (u32)(u16)v->vol_l << 16 | (u16)v->vol_r;
      const s16 *data = v->data;
      bool stop = false;
      u32 k = 0, b = 0;
      for (; b < nb && !stop; b++) {
        u32 n = b + 1 < nb ? K64_MIXER_BLOCK : last_n, s = 0, k0 = k;
#if K64_MIXER_PV
        if (npv < PV_MAX) {
          // the run of whole blocks from b with no end / wrap in them (each one record, start
          // 0): one table entry. A block is in it while the position at its end stays before
          // lim: frames * step < room (lim is fixed over the run: idx + left of a one-shot does
          // not move). Counted by adds (a divide is 37 cycles)
          u32 lim = oneshot && idx + left <= v->len ? idx + left : v->len, dist = lim - idx;
          u32 m = 0, fr = 0;
          if (dist > 0x7FFF) { m = nb - b; fr = (nb - 1 - b) * K64_MIXER_BLOCK + last_n; }   // > 8192 frames away
          else {
            u32 room = (dist << 16) - frac, bstep = K64_MIXER_BLOCK * step, acc = bstep;
            while (b + m + 1 < nb && acc < room) { m++; acc += bstep; }
            fr = m * K64_MIXER_BLOCK;
            if (b + m + 1 == nb && (fr + last_n) * step < room) { m++; fr += last_n; }
          }
          if (m) {
            pv_entry(&pvt[npv], data, idx, frac, step, w3);
            pvb[npv][0] = (u8)b;
            pvb[npv][1] = (u8)(b + m - 1);
            npv++;
            u32 q = frac + fr * step, adv = q >> 16;
            rd += adv;
            if (oneshot) left -= adv;
            idx += adv;
            frac = q & 0xFFFF;
            for (u32 e = b + m; b < e; b++) cnt[j][b] = 0;
            b--;                               // the for's b++: the block after the run
            continue;
          }
        }
#endif
        while (n) {
          // lim: where the position ends (a one-shot within the ring) or wraps (loop, ring)
          u32 lim = v->len;
          bool fin = v->loop_start == K64_NO_LOOP;
          if (oneshot && idx + left <= v->len) { lim = idx + left; fin = true; }
          u32 c = n;
          if (idx + ((frac + n * step) >> 16) >= lim) {
            u32 m2 = (((lim - idx) << 16) - frac - 1) / step + 1;   // frames before lim
            if (m2 < c) c = m2;
          }
          u32 last = ((frac + (c - 1) * step) >> 16) + 1;
          u32 src = K64_PHYS(&data[idx]);
          u32 bytes = (src & 7) + (last + 1) * 2;
          r[k].w[0] = (((bytes + 7) / 8 - 1) << 24) | src;
          r[k].w[1] = step;
          r[k].w[2] = frac << 16 | s << 8 | (c - 1);   // frac, start, count1
          r[k].w[3] = w3;
          k++;
          u32 q = frac + c * step, adv = q >> 16;
          rd += adv;
          if (oneshot) left -= adv;
          idx += adv;
          frac = q & 0xFFFF;
          if (idx >= lim) {
            if (fin) { stop = true; break; }
            idx -= span;
          }
          s += c;
          n -= c;
        }
        cnt[j][b] = (u8)(k - k0);
      }
      for (; b < nb; b++) cnt[j][b] = 0;
      if (v->adpcm) { v->adpcm->rd += rd; if (oneshot) v->left = left; }
      if (stop) v->on = false;
      else { v->idx = idx; v->frac = (u16)frac; }
    } else {
      u32 k = 0;
      for (u32 b = 0; b < nb; b++) {
        u32 n = b + 1 < nb ? K64_MIXER_BLOCK : last_n;
        u32 c = voice_records(v, r + k, room - k, 0, n);
        cnt[j][b] = (u8)c;
        k += c;
      }
    }
  }
  // the list: per block the voices' records in voice order, then BLOCK. slot[j][b]: where the
  // first record of voice j in block b goes, bslot[b]: the BLOCK record
  u16 slot[K64_MIXER_VOICES][WL_BLOCKS], bslot[WL_BLOCKS];
  u32 nr = front;
#if K64_MIXER_PV
  // the table (MIXPV first in every block), the other records after it
  u16 pvslot[WL_BLOCKS];
  for (u32 b = 0; b < nb; b++) {
    if (npv) pvslot[b] = (u16)nr++;
    for (u32 j = 0; j < nact; j++) {
      slot[j][b] = (u16)nr;
      nr += direct >> j & 1 ? 0 : cnt[j][b];
    }
    bslot[b] = (u16)nr++;
  }
  u32 tbase = nr + 1, ntr = (npv + 6) / 7 * 8;  // the table, after the END
  K64_ASSERT(tbase + ntr <= tail);
  static bool pv_clean;
  if (npv && !pv_clean) { k64_dcache_invalidate(pv_work, sizeof pv_work); pv_clean = true; }
#else
  for (u32 b = 0; b < nb; b++) {
    for (u32 j = 0; j < nact; j++) {
      slot[j][b] = (u16)nr;
      nr += direct >> j & 1 ? 1 : cnt[j][b];
    }
    bslot[b] = (u16)nr++;
  }
  K64_ASSERT(nr < tail);
#endif
  for (u32 j = 0; j < nact; j++) {
    k64_voice_t *v = &m->v[act[j]];
    if (direct >> j & 1) {
#if !K64_MIXER_PV
      u32 adv = direct_records(recs, slot[j], nb, last_n, v);
      if (v->adpcm) {
        v->adpcm->rd += adv;
        if (v->adpcm->a->loop_start == K64_NO_LOOP) v->left -= adv;
      }
#endif
    } else {
      // 16-byte records as two doublewords each (may_alias: written as u32 words)
      typedef u64 __attribute__((may_alias)) u64a;
      const u64a *s = (const u64a *)vr[j];
      for (u32 b = 0; b < nb; b++) {
        u64a *d = (u64a *)(recs + slot[j][b]);
        for (u32 c = cnt[j][b]; c; c--) { d[0] = s[0]; d[1] = s[1]; d += 2; s += 2; }
      }
    }
  }
  for (u32 b = 0; b < nb; b++) {
    u32 n = b + 1 < nb ? K64_MIXER_BLOCK : last_n;
    recs[bslot[b]] = (k64_mixrec_t){ .src = 0, .step = K64_PHYS(out + b * K64_MIXER_BLOCK * 2), .frac = (u16)n };
#if K64_MIXER_PV
    if (npv)
      recs[pvslot[b]] = (k64_mixrec_t){ .w = { 4, K64_PHYS(&recs[tbase]),
                                               b << 16 | npv << 8 | (n - 1), K64_PHYS(pv_work) } };
#endif
  }
  recs[nr++] = (k64_mixrec_t){ .src = 1 };
#if K64_MIXER_PV
  // the table after the END: 7 entries per chunk, then their (first, last) blocks
  {
    typedef u64 __attribute__((may_alias)) u64a;
    k64_mixrec_t *t = recs + tbase;
    u8 *h = (u8 *)(t + 7);
    for (u32 k = 0, e = 0; k < npv; k++) {
      const u64a *s = (const u64a *)&pvt[k];
      u64a *d = (u64a *)t;
      d[0] = s[0]; d[1] = s[1];
      h[0] = pvb[k][0]; h[1] = pvb[k][1];
      t++; h += 2;
      if (++e == 7) { e = 0; t++; h = (u8 *)(t + 7); }   // past the header to the next chunk
    }
  }
  nr += ntr;
#endif
  k64_dcache_writeback(recs, nr * sizeof *recs);
  return nr;
}

u32 k64_mixer_build_ex(k64_mixer_t *m, k64_mixrec_t *recs, u32 cap, s16 *out, u32 frames,
                       k64_mixer_tick_fn tick, void *ctx) {
  K64_ASSERT((frames & 3) == 0);
  if (!tick && !m->aux && frames) {
    u32 nr = build_whole(m, recs, cap, out, frames);
    if (nr) return nr;
  }
  u32 nr = 0, nd = 0;
  const k64_adpcm_voice_t *dv[K64_MIXER_VOICES];
  u32 dec0[K64_MIXER_VOICES], gen[K64_MIXER_VOICES];
  for (u32 i = 0; i < K64_MIXER_VOICES; i++) dv[i] = NULL;
  u8 act[K64_MIXER_VOICES];
  u32 nact = 0, nadp = 0;
  for (u32 b = 0; b < frames; b += K64_MIXER_BLOCK) {
    u32 n = frames - b < K64_MIXER_BLOCK ? frames - b : K64_MIXER_BLOCK;
    m->tick_same = false;
    if (tick) tick(ctx, b, n);
    if (b && (!tick || m->tick_same)) {
      // no voice started since the last block: its list minus the voices that stopped
      u32 k = 0;
      nadp = 0;
      for (u32 j = 0; j < nact; j++)
        if (m->v[act[j]].on) { act[k++] = act[j]; nadp += m->v[act[j]].adpcm != NULL; }
      nact = k;
    } else {
      // the voices playing in this block (tick may start or stop some), one pass over them all
      nact = nadp = 0;
      for (u32 i = 0; i < K64_MIXER_VOICES; i++)
        if (m->v[i].on) { act[nact++] = (u8)i; nadp += m->v[i].adpcm != NULL; }
    }
    for (u32 j = 0; nadp && j < nact; j++) {
      u32 i = act[j];
      k64_voice_t *v = &m->v[i];
      if (!v->adpcm) continue;
      if (dv[i] != v->adpcm) {
        // the voice moved to another decoder (restarted in this list on a new sample): the
        // old one is done for this list; the new one must not have played in it (caller's
        // rule, as for restarts: it would rewrite what earlier records read)
        if (dv[i]) K64_ASSERT((dv[i]->dec - dec0[i]) / K64_ADPCM_GROUP < ADPCM_GROUPS);
        dv[i] = v->adpcm; dec0[i] = v->adpcm->dec; gen[i] = v->adpcm->starts;
      }
      K64_ASSERT(gen[i] == v->adpcm->starts);
      // decode up to the samples this block reads (+1: the interpolation neighbour)
      u32 last = (u32)(((u64)v->frac + (u64)(n - 1) * v->step) >> 16) + 1;
      nd += adpcm_records(v->adpcm, dec_recs + nd, K64_ARRAY_LEN(dec_recs) - nd, v->adpcm->rd + last + 1);
    }
    u32 na = 0;
    // room for this block's voice records: what is left after the decode records so far, the
    // ENDs, a BLOCK per block still to build and their decode records (up to 4 per ADPCM
    // voice and block: 2 groups, each split at a loop point)
    u32 left = (frames - b + K64_MIXER_BLOCK - 1) / K64_MIXER_BLOCK;
    u32 resv = nd + 2 + left * (m->aux ? 2 : 1) + (left - 1) * 4 * nadp;
    u32 room = cap > nr + resv ? cap - nr - resv : 0;
    if (m->aux) room /= 2;                     // the aux copies take as many again
    u32 nb = nr;
    for (u32 j = 0; j < nact; j++) {
      u32 i = act[j];
      k64_voice_t *v = &m->v[i];
      u32 r0 = nr;
      // fast path, the common case: no ramp, and the n frames stay short of the end (no loop
      // wrap, no stop): one record, same as voice_records gives for it
      u32 lim = v->len;
      bool oneshot = v->adpcm && v->adpcm->a->loop_start == K64_NO_LOOP;
      if (oneshot && v->idx + v->left <= v->len) lim = v->idx + v->left;
      u32 q = (u32)v->frac + n * v->step, adv = q >> 16;
      // (a ramp that lasts the whole block too: its RAMP record, if the step is not zero, then
      // the voice record; the ramp state advances as voice_records does it)
      if ((!v->ramp || v->ramp >= n) && v->idx + adv < lim && nr - nb + 2 <= room) {
        u32 last = (((u32)v->frac + (n - 1) * v->step) >> 16) + 1;
        u32 src = K64_PHYS(&v->data[v->idx]);
        u32 bytes = (src & 7) + (last + 1) * 2;
        if (v->ramp) {
          s32 dl = 0, dr = 0;
          if (v->tgt_l != v->vol_l) dl = (v->tgt_l - v->vol_l) / (s32)v->ramp;
          if (v->tgt_r != v->vol_r) dr = (v->tgt_r - v->vol_r) / (s32)v->ramp;
          if (dl | dr) recs[nr++] = (k64_mixrec_t){ .w = { 3, (u32)(u16)dl << 16 | (u16)dr } };
          recs[nr++] = (k64_mixrec_t){
            .src = (((bytes + 7) / 8 - 1) << 24) | src, .step = v->step, .frac = v->frac,
            .start = 0, .count1 = (u8)(n - 1), .vol_l = v->vol_l, .vol_r = v->vol_r };
          v->vol_l = (s16)(v->vol_l + dl * (s32)n);
          v->vol_r = (s16)(v->vol_r + dr * (s32)n);
          v->ramp -= n;
          if (!v->ramp) { v->vol_l = v->tgt_l; v->vol_r = v->tgt_r; }
        } else
        recs[nr++] = (k64_mixrec_t){
          .src = (((bytes + 7) / 8 - 1) << 24) | src, .step = v->step, .frac = v->frac,
          .start = 0, .count1 = (u8)(n - 1), .vol_l = v->vol_l, .vol_r = v->vol_r };
        if (v->adpcm) { v->adpcm->rd += adv; if (oneshot) v->left -= adv; }
        v->idx += adv;
        v->frac = (u16)q;
      } else
        nr += voice_records(v, recs + nr, room - (nr - nb), 0, n);
      if (m->aux && m->send[i]) na += aux_records(recs + r0, nr - r0, aux_recs + na, K64_ARRAY_LEN(aux_recs) - na, m->send[i]);
    }
    K64_ASSERT(nr < cap);
    // BLOCK: the block's n frames are written to out + b (after its voice records)
    recs[nr++] = (k64_mixrec_t){ .src = 0, .step = K64_PHYS(out + b * 2), .frac = (u16)n };
    if (m->aux) {
      // the same voices again, scaled by their sends, into the effects bus
      K64_ASSERT(nr + na + 1 < cap);
      for (u32 k = 0; k < na; k++) recs[nr++] = aux_recs[k];
      recs[nr++] = (k64_mixrec_t){ .src = 0, .step = K64_PHYS(m->aux + b * 2), .frac = (u16)n };
    }
  }
  // one list may not decode over a slot it reads
  for (u32 i = 0; i < K64_MIXER_VOICES; i++)
    if (dv[i]) K64_ASSERT((dv[i]->dec - dec0[i]) / K64_ADPCM_GROUP < ADPCM_GROUPS);
  K64_ASSERT(nr < cap);
  // END of the mix records (decode records, if any, go in front of them below)
  recs[nr++] = (k64_mixrec_t){ .src = 1 };
  // decode records in front, each group of them ended by an END (k64_adpcm_run_cpu stops there)
  if (nd) {
    K64_ASSERT(nr + nd + 1 <= cap);
    for (u32 i = nr; i--;) recs[i + nd + 1] = recs[i];
    for (u32 i = 0; i < nd; i++) recs[i] = dec_recs[i];
    recs[nd] = (k64_mixrec_t){ .src = 1 };
    nr += nd + 1;
  }
  k64_dcache_writeback(recs, nr * sizeof *recs);
  return nr;
}

u32 k64_mixer_build(k64_mixer_t *m, k64_mixrec_t *recs, u32 cap, s16 *out, u32 frames) {
  return k64_mixer_build_ex(m, recs, cap, out, frames, NULL, NULL);
}

// saturate to s16
static inline s16 clamp16(s32 x) { return x > 32767 ? 32767 : x < -32768 ? -32768 : (s16)x; }

void k64_kgfx_audio(k64_kgfx_list_t *l, const k64_mixrec_t *recs) {
  if (recs->src == 2) {
    k64_kgfx_cmd(l, (u32)K64_KGFX_OP_ADPCM << 24, K64_PHYS(recs));
    while (recs->src != 1) recs++;
    recs++;
  }
  k64_kgfx_cmd(l, (u32)K64_KGFX_OP_AUDIO << 24, K64_PHYS(recs));
}

// CPU reference of one decode record (kgfx.S adpcm overlay).
// (record words: w[1] = frames - 1 << 24 | input address; w[2] = mirror flag << 31 |
// state slot to store << 24 | output address; w[3] = input slot << 24 | voice address)
void k64_adpcm_decode(const s16 *cb, const u8 *f, u32 n, s16 s[8], s16 *o) {
  for (; n; n--, f += 9) {
    const s16 *p0 = cb + (f[0] & 15) * 16, *p1 = p0 + 8;
    s32 resid[16];
    for (u32 j = 0; j < 16; j++) {
      s32 nib = j & 1 ? f[1 + j / 2] & 15 : f[1 + j / 2] >> 4;
      // 4-bit two's complement residual (sign by xor/subtract), scaled by the frame's shift
      resid[j] = clamp16(((nib ^ 8) - 8) << (f[0] >> 4));
    }
    for (u32 h = 0; h < 2; h++) {
      const s32 *rrow = resid + h * 8;
      for (u32 j = 0; j < 8; j++) {
        // order-2 prediction from the last two samples (s[6], s[7]) through the codebook rows,
        // plus the residual (Q11, hence the shift below)
        s32 sum = p0[j] * s[6] + p1[j] * s[7] + rrow[j] * 2048;
        // the residuals already in this half-frame, through the second row
        for (u32 k = 0; k < j; k++) sum += rrow[k] * p1[j - k - 1];
        o[j] = clamp16(sum >> 11);
      }
      // the 8 new samples are the history for the next half-frame
      for (u32 k = 0; k < 8; k++) s[k] = o[k];
      o += 8;
    }
  }
}

static void adpcm_cpu(const k64_mixrec_t *r) {
  k64_adpcm_voice_t *d = K64_KSEG0(r->w[3] & 0x00FFFFFF);
  const u8 *f = K64_KSEG0(r->w[1] & 0x00FFFFFF);
  s16 *o = K64_KSEG0(r->w[2] & 0x00FFFFFF), *o0 = o;
  u32 n = (r->w[1] >> 24) + 1, in = r->w[3] >> 24, out = (r->w[2] >> 24) & 0x7F;
  s16 s[8];
  for (u32 k = 0; k < 8; k++) s[k] = d->state[in][k];
  k64_adpcm_decode(K64_KSEG0(d->codebook), f, n, s, o);
  o += n * 16;
  // the RSP and the mixer read the decoded samples from RDRAM
  k64_dcache_writeback(o0, (u32)(o - o0) * 2);
  // guard copy: the ring's first 16 samples are repeated past its end (interpolation)
  if (r->w[2] >> 31) {
    s16 *mir = K64_KSEG0(d->mirror);
    for (u32 k = 0; k < 16; k++) mir[k] = o0[k];
    k64_dcache_writeback(mir, 32);
  }
  // the state after this record, for the next one (slot out)
  if (out) {
    for (u32 k = 0; k < 8; k++) d->state[out][k] = s[k];
    k64_dcache_writeback(d->state[out], 16);
  }
}

const k64_mixrec_t *k64_adpcm_run_cpu(const k64_mixrec_t *r) {
  for (; r->src == 2; r++) adpcm_cpu(r);
  return r + 1;                              // past the END of the decode records
}

// One voice record (segment) into the block, with the per-frame volume step of a RAMP.
static void mix_record(const k64_mixrec_t *r, s32 dl, s32 dr, s16 *blk) {
  const s16 *s = K64_KSEG0(r->src & 0x00FFFFFF);
  u32 p = r->frac;
  for (u32 f = r->start; f <= (u32)r->start + r->count1; f++, p += r->step) {
    // 16.16 position: integer sample index and fraction (linear interpolation)
    u32 i = p >> 16, x = p & 0xFFFF;
    s32 v = (s32)(((s64)s[i] * 65536 + (s64)(s[i + 1] - s[i]) * (s32)x) >> 16);
    s32 vl = r->vol_l + (s32)(f - r->start) * dl, vr = r->vol_r + (s32)(f - r->start) * dr;
    // Q15 volume as vmulf, then the saturating sum into the block
    s32 tl = clamp16((s32)(((s64)v * vl * 2 + 0x8000) >> 16));
    s32 tr = clamp16((s32)(((s64)v * vr * 2 + 0x8000) >> 16));
    blk[f * 2]     = clamp16(blk[f * 2] + tl);
    blk[f * 2 + 1] = clamp16(blk[f * 2 + 1] + tr);
  }
}

void k64_mixer_run_cpu(const k64_mixrec_t *r) {
  s16 blk[K64_MIXER_BLOCK * 2];
  for (u32 i = 0; i < K64_MIXER_BLOCK * 2; i++) blk[i] = 0;
  if (r->src == 2) {
    // the RSP may have written the rings and states: drop stale lines (CPU writes to them
    // are always written back at once)
    for (const k64_mixrec_t *q = r; q->src == 2; q++) {
      k64_adpcm_voice_t *d = K64_KSEG0(q->w[3] & 0x00FFFFFF);
      k64_dcache_invalidate(d->state, (u32)((u8 *)&d->ring[K64_ADPCM_RING + 16] - (u8 *)d->state));
    }
    r = k64_adpcm_run_cpu(r);
  }
  s32 dl = 0, dr = 0;
  k64_mixrec_t pv[PV_WORK];                   // MIXPV: the table, advanced block by block
  for (;; r++) {
    if (r->src == 1) return;
    // RAMP: per-frame volume step for the next voice record
    if (r->src == 3) { dl = (s16)(r->w[1] >> 16); dr = (s16)r->w[1]; continue; }
    // BLOCK: copy the mixed frames out and clear the accumulator
    if (r->src == 0) {
      s16 *out = K64_KSEG0(r->step);
      for (u32 i = 0; i < r->frac * 2u; i++) { out[i] = blk[i]; blk[i] = 0; }
      k64_dcache_writeback(out, r->frac * 4u);
      continue;
    }
    // MIXPV: every table voice over frames 0 .. n - 1, then a block further (as the RSP does)
    if (r->src == 4) {
      u32 b = r->w[2] >> 16, nv = (r->w[2] >> 8) & 0xFF, n1 = r->w[2] & 0xFF;
      K64_ASSERT(nv && nv <= PV_MAX);
      if (b == 0) {
        const k64_mixrec_t *t = K64_KSEG0(r->w[1]);
        for (u32 k = 0; k < (nv + 6) / 7 * 8; k++) pv[k] = t[k];
      }
      for (u32 k = 0; k < nv; k++) {
        k64_mixrec_t *e = &pv[k / 7 * 8 + k % 7];
        const u8 *h = (const u8 *)&pv[k / 7 * 8 + 7] + k % 7 * 2;
        if (b - h[0] > (u32)(h[1] - h[0])) continue;   // outside its blocks
        e->count1 = (u8)n1;
        mix_record(e, 0, 0, blk);
        u32 q = e->frac + K64_MIXER_BLOCK * e->step;
        e->src += (q >> 16) * 2;
        e->frac = (u16)q;
      }
      continue;
    }
    mix_record(r, dl, dr, blk);
    // a RAMP applies to the next voice record only
    dl = dr = 0;
  }
}
