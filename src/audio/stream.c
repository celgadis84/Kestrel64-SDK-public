// kestrel64-sdk — audio streaming from the cartridge: PI-DMA-filled ring feeding one mixer
// voice (k64/stream.h, docs/AUDIO.md).
//
// The ring holds decoded s16 samples; `wr` and `rd` count samples since the start (absolute),
// the ring offset is the count modulo K64_STREAM_RING. A chunk is at most K64_STREAM_CHUNK
// samples, made of whole 16-sample groups and never crossing the ring end, so its ring offset
// is a multiple of 16 samples (32 bytes: the DMA's 8-byte and the D$ line alignment hold).
// One chunk is in flight at a time; the update finishes it (invalidate, decode) and starts the
// next without waiting.
#include <k64/k64.h>

#define RING K64_STREAM_RING
#define CHUNK K64_STREAM_CHUNK

// PI access: k64/pi.h, or the reads of the code that owns the bus (k64_stream_set_pi).
static const k64_stream_pi_t *pi_ops;
void k64_stream_set_pi(const k64_stream_pi_t *pi) { pi_ops = pi; }
static bool pi_busy(void) { return pi_ops ? pi_ops->busy() : k64_pi_busy(); }
static void pi_wait(void) { while (pi_busy()) {} }
static void pi_clear(void) { if (!pi_ops) PI_STATUS = PI_WR_CLR_INTR; }
static void pi_read_async(void *dst, u32 rom_addr, u32 len) {
  if (pi_ops) pi_ops->read_async(dst, rom_addr, len);
  else k64_pi_read_async(dst, rom_addr, len);
}
static void pi_read(void *dst, u32 rom_addr, u32 len) {
  if (!pi_ops) { k64_pi_read(dst, rom_addr, len); return; }
  k64_dcache_writeback_invalidate(dst, len);             // partial edge lines keep their live data
  pi_ops->read_async(dst, rom_addr, len);
  pi_wait();
}

static u32 be32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }

#define BF K64_VHUF_BLOCK
static u32 blk_frames(const k64_stream_t *s, u32 blk) {
  u32 n = s->plen / 16 - blk * BF;
  return n < BF ? n : BF;
}

// Format 2 (Huffman-compressed VADPCM): the record of block `blk` -> cb_*. The sequential case is
// free (the previous record ends with the length of the next one); anything else reads the block
// table with a blocking DMA.
static void comp_lookup(k64_stream_t *s, u32 blk, u32 *off, u32 *len) {
  static u8 t[16] K64_ALIGN(16);
  u32 a = s->rom + s->tab_off + blk * 4;
  pi_read(t, a & ~7u, 16);
  u32 o = be32(t + (a & 7));
  *off = o;
  *len = be32(t + (a & 7) + 4) - o;
}
static void comp_locate(k64_stream_t *s, u32 blk) {
  if (s->cb_blk == blk) return;
  comp_lookup(s, blk, &s->cb_off, &s->cb_len);
  s->cb_blk = blk;
}

// The record in cstage (DMA done) -> the frames of the chunk (pend_n / 16 frames after `pend_skip`
// of the block) at `out`; moves cb_* on to the next block when the chunk ends this one.
static void comp_unpack(k64_stream_t *s, u8 *out) {
  u32 nf = s->pend_n / 16, skip = s->pend_skip;
  k64_dcache_invalidate(s->cstage, (s->cb_len + 15) & ~15u);
  if (!skip) {
    k64_vhuf_decode(&s->huf, s->cstage, nf, out);
  } else {
    k64_vhuf_decode(&s->huf, s->cstage, skip + nf, s->stage);
    const u8 *a = s->stage + skip * 9;
    for (u32 i = 0, n = nf * 9; i < n; i++) out[i] = a[i];
  }
  if (s->pend_bend) {
    u32 next = (u32)s->cstage[s->cb_len - 2] << 8 | s->cstage[s->cb_len - 1];
    s->cb_blk++; s->cb_off += s->cb_len; s->cb_len = next;
  }
}

// Whole block `blk` -> stage (blocking); returns its frames.
static u32 comp_block(k64_stream_t *s, u32 blk) {
  u32 nb = blk_frames(s, blk);
  comp_locate(s, blk);
  pi_read(s->cstage, s->data + s->cb_off, s->cb_len);
  s->pend_n = nb * 16; s->pend_skip = 0; s->pend_bend = 1;
  comp_unpack(s, s->stage);
  return nb;
}

bool k64_stream_open_rom(k64_stream_t *s, u32 rom_addr) { return k64_stream_open_rom_ex(s, rom_addr, 0); }

bool k64_stream_open_rom_ex(k64_stream_t *s, u32 rom_addr, u32 flags) {
  static u8 hdr[64] K64_ALIGN(16);
  K64_ASSERT(((u32)s & 15) == 0 && (rom_addr & 1) == 0);
  pi_read(hdr, rom_addr, 64);
  if (be32(hdr) != 0x4B365331) return false;           // "K6S1"
  u32 fmt = be32(hdr + 4), npred = be32(hdr + 20);
  if (fmt > 2 || (fmt >= 1 && (npred < 1 || npred > 8))) return false;
  u32 plen = be32(hdr + 28);
  if (!plen || (plen & 15) || be32(hdr + 12) > plen) return false;
  s->fmt = fmt ? 1 : 0; s->comp = fmt == 2; s->rate = be32(hdr + 8); s->len = be32(hdr + 12);
  s->loop_start = be32(hdr + 16); s->npred = npred; s->plen = plen;
  s->rom = rom_addr; s->data = rom_addr + be32(hdr + 24);
  K64_ASSERT((s->data & 1) == 0);
  if (s->loop_start != K64_NO_LOOP && (s->loop_start & 15 || s->loop_start >= plen)) return false;
  for (u32 i = 0; i < 8; i++) s->loop_state[i] = (s16)(hdr[40 + i * 2] << 8 | hdr[41 + i * 2]);
  if (fmt >= 1) pi_read(s->codebook, rom_addr + be32(hdr + 32), npred * 32);
  s->cb_blk = ~0u;
  if (fmt == 2) {                                       // compression section (tools/k64vhuf.py)
    static u8 sec[272] K64_ALIGN(16);
    u32 co = be32(hdr + 36);
    if (co < 64 || (co & 15)) return false;
    pi_read(sec, rom_addr + co, 272);
    s->nblk = be32(sec); s->tab_off = be32(sec + 8);
    if (be32(sec + 4) != BF || sec[12] != K64_VHUF_HDR_BITS || sec[13] != K64_VHUF_PAY_BITS ||
        s->nblk != (plen / 16 + BF - 1) / BF)
      return false;
    k64_vhuf_build(&s->huf, sec + 16, sec + 144);
    if (s->loop_start != K64_NO_LOOP) {
      s->loop_blk = s->loop_start / 16 / BF;
      comp_lookup(s, s->loop_blk, &s->loop_off, &s->loop_len);
    }
  }
  s->seek_every = s->seek_off = 0;
  if (fmt >= 1 && be32(hdr + 56) && !(be32(hdr + 56) & 15) && be32(hdr + 60) >= 64) {
    s->seek_every = be32(hdr + 56); s->seek_off = be32(hdr + 60);
  }
  s->start_pos = 0; s->pre = NULL; s->cb_blk = ~0u;
  s->pending = false; s->voice = NULL; s->under = 0; s->state_ = 1;
  // RSP decoder block: the overlay reads the codebook and the state slots from here
  s->rsp = s->submitted = false; s->ph = s->cur = s->cur0 = 0;
  s->dec.codebook = K64_PHYS(s->codebook); s->dec.codebook_len1 = npred * 32 - 1;
  s->dec.mirror = K64_PHYS(&s->ring[RING]); s->dec.self = K64_PHYS(&s->dec);
  for (u32 k = 0; k < 4; k++)
    for (u32 i = 0; i < 8; i++) s->dec.slot[k][i] = k ? 0 : s->loop_state[i];
  k64_dcache_writeback(&s->dec, sizeof s->dec);
  return !(flags & K64_STREAM_RSP) || k64_stream_set_decoder(s, true);
}

bool k64_stream_open(k64_stream_t *s, const char *path) {
  k64_file_t f;
  if (!k64_romfs_open(&f, path) || f.packed) return false;
  return k64_stream_open_rom(s, f.rom);
}

static void guard(k64_stream_t *s) {
  for (u32 i = 0; i < 8; i++) s->ring[RING + i] = s->ring[i];
  k64_dcache_writeback(&s->ring[RING], 16);
}

// Starts the next chunk if the ring has room. A chunk past the end of a one-shot is silence,
// written at once.
static bool chunk_start(k64_stream_t *s) {
  if (s->pending || s->pre) return false;
  u32 o = s->wr & (RING - 1);
  if (s->sp >= s->plen && s->looping) {
    s->sp = s->loop_start;
    for (u32 i = 0; i < 8; i++) s->state[i] = s->loop_state[i];
    s->cur = 0;                                         // RSP mode: slot 0 holds the loop state
    if (s->comp) { s->cb_blk = s->loop_blk; s->cb_off = s->loop_off; s->cb_len = s->loop_len; }
  }
  bool zero = s->sp >= s->plen;
  u32 n = zero ? CHUNK : s->plen - s->sp;
  if (n > CHUNK) n = CHUNK;
  if (n > RING - o) n = RING - o;
  u32 skip = 0, nbf = 0;
  if (!zero && s->comp) {                               // a chunk stays inside one compressed block
    u32 fr = s->sp / 16;
    nbf = blk_frames(s, fr / BF); skip = fr % BF;
    if (n > (nbf - skip) * 16) n = (nbf - skip) * 16;
  }
  if (s->wr - s->rd + n > RING - 16) return false;
  s16 *dst = &s->ring[o];
  if (zero) {
    if (s->end_abs == ~0u) s->end_abs = s->wr - (s->sp - s->len);   // sp > plen after an underrun skip
    for (u32 i = 0; i < n; i++) dst[i] = 0;
    k64_dcache_writeback(dst, n * 2);
    s->wr += n;
    if (!o) guard(s);
    return true;
  }
  // another stream's chunk is in flight: wait for it (a short DMA) rather than skip this refill:
  // skipping starved the streams updated after the first one once several played together
  if (pi_busy()) {
    if (pi_ops) return false;                       // a foreign bus owner: no waiting on it
    pi_wait();
  }
  s->pend_n = n; s->pend_o = o;
  if (s->comp) {
    // the record goes to cstage; the CPU inflates it after the DMA (comp_unpack): into the staging
    // buffer, or (RSP) into the tail of the chunk's ring region where the overlay decodes in place
    comp_locate(s, s->sp / 16 / BF);
    s->pend_skip = skip; s->pend_bend = skip + n / 16 == nbf;
    k64_dcache_invalidate(s->cstage, (s->cb_len + 15) & ~15u);
    if (s->rsp) {
      u32 bytes = (n / 16 * 9 + 1) & ~1u, t = (n * 2 - bytes) & ~7u;
      K64_ASSERT(368 * ((n + 255) / 256 - 1) <= t);
      s->pend_stage = t;
      s->ph = 1;
      k64_dcache_invalidate(dst, n * 2);
    } else {
      s->pend_stage = 0;
    }
    pi_read_async(s->cstage, s->data + s->cb_off, s->cb_len);
  } else if (s->fmt == 0) {
    k64_dcache_invalidate(dst, n * 2);
    pi_read_async(dst, s->data + s->sp * 2, n * 2);
  } else if (s->rsp) {
    // the compressed frames go to the tail of the chunk's own region, 8-aligned, and are decoded
    // in place: record j (16 frames) writes up to 512 (j + 1) bytes, the unread input starts at
    // t + off + 144 (j + 1)
    u32 a = s->data + s->sp / 16 * 9;
    u32 off = a & 1, bytes = (n / 16 * 9 + off + 1) & ~1u, t = (n * 2 - bytes) & ~7u;
    K64_ASSERT(368 * ((n + 255) / 256 - 1) <= t + off);
    s->pend_stage = t + off;
    s->ph = 1;
    k64_dcache_invalidate(dst, n * 2);
    pi_read_async((u8 *)dst + t, a & ~1u, bytes);
  } else {
    u32 a = s->data + s->sp / 16 * 9;
    u32 off = a & 1, bytes = (n / 16 * 9 + off + 1) & ~1u;
    K64_ASSERT(bytes <= sizeof s->stage);
    s->pend_stage = off;
    k64_dcache_invalidate(s->stage, (bytes + 15) & ~15u);
    pi_read_async(s->stage, a & ~1u, bytes);
  }
  s->sp += n;
  s->pending = true;
  return true;
}

// RSP mode, DMA done: the decode records of the chunk (slots alternate 2 / 3 from the state's slot).
static void rsp_queue(k64_stream_t *s) {
  u32 nf = s->pend_n / 16, nr = 0, a = s->cur;
  u8 *dst = (u8 *)&s->ring[s->pend_o];
  u32 in = K64_PHYS(dst + s->pend_stage);
  for (u32 f = 0; f < nf; f += 16, nr++) {
    u32 k = nf - f < 16 ? nf - f : 16, out = a == 2 ? 3 : 2;
    s->recs[nr] = (k64_mixrec_t){ .w = { 2, (k - 1) << 24 | (in + f * 9),
      (u32)(!s->pend_o && !f) << 31 | out << 24 | K64_PHYS(dst + f * 32), a << 24 | K64_PHYS(&s->dec) } };
    a = out;
  }
  s->recs[nr] = (k64_mixrec_t){ .w = { 1, 0, 0, 0 } };
  k64_dcache_writeback(s->recs, (nr + 1) * sizeof(k64_mixrec_t));
  s->cur0 = s->cur; s->cur = a;
  s->ph = 2; s->submitted = false;
}

// RSP mode, the list has run (or never carried the records: the CPU decodes in place).
static void rsp_finish(k64_stream_t *s) {
  u32 n = s->pend_n;
  s16 *dst = &s->ring[s->pend_o];
  if (s->submitted) {
    k64_dcache_invalidate(dst, n * 2);                  // the RSP wrote RDRAM
    if (!s->pend_o) k64_dcache_invalidate(&s->ring[RING], 32);   // its guard copy
  } else {
    s16 st[8];
    k64_dcache_invalidate(s->dec.slot[s->cur0], 16);
    for (u32 i = 0; i < 8; i++) st[i] = s->dec.slot[s->cur0][i];
    k64_adpcm_decode(s->codebook, (u8 *)dst + s->pend_stage, n / 16, st, dst);
    k64_dcache_writeback(dst, n * 2);
    for (u32 i = 0; i < 8; i++) s->dec.slot[s->cur][i] = st[i];
    k64_dcache_writeback(s->dec.slot[s->cur], 16);
    if (!s->pend_o) guard(s);
  }
  s->wr += n;
  s->ph = 0;
  s->pending = false;
}

// The DMA has finished: make its data visible and count it.
static void chunk_finish(k64_stream_t *s) {
  pi_clear();
  if (s->ph == 1) {                                      // decode follows in the next kgfx list
    if (s->comp) {
      u8 *in = (u8 *)&s->ring[s->pend_o] + s->pend_stage;
      comp_unpack(s, in);
      k64_dcache_writeback(in, (s->pend_n / 16 * 9 + 1) & ~1u);
    }
    rsp_queue(s);
    return;
  }
  s16 *dst = &s->ring[s->pend_o];
  u32 n = s->pend_n;
  if (s->comp) {
    comp_unpack(s, s->stage);
    k64_adpcm_decode(s->codebook, s->stage, n / 16, s->state, dst);
    k64_dcache_writeback(dst, n * 2);
  } else if (s->fmt == 0) {
    k64_dcache_invalidate(dst, n * 2);                 // the RSP and the AI read RDRAM
  } else {
    k64_dcache_invalidate(s->stage, (n / 16 * 9 + s->pend_stage + 15) & ~15u);
    k64_adpcm_decode(s->codebook, s->stage + s->pend_stage, n / 16, s->state, dst);
    k64_dcache_writeback(dst, n * 2);
  }
  s->wr += n;
  if (!s->pend_o) guard(s);
  s->pending = false;
}

// Balance: the channel pan moves away from keeps `vol`, the other is attenuated linearly.
static void pan_gains(s16 vol, s16 pan, s16 *l, s16 *r) {
  *l = *r = vol;
  if (pan > 0) *l = (s16)((s32)vol * (32767 - pan) / 32767);
  if (pan < 0) *r = (s16)((s32)vol * (32767 + pan) / 32767);
}

// Decoder state before sample `pos` (a multiple of 16) -> s->state: from the loop state, a baked
// snapshot, or the start; the rest is decoded and dropped (the ring is the scratch).
static void state_at(k64_stream_t *s, u32 pos) {
  static s16 snap[8] K64_ALIGN(16);
  for (u32 i = 0; i < 8; i++) s->state[i] = 0;
  if (s->fmt == 0 || pos == 0) return;
  if (s->loop_start != K64_NO_LOOP && pos == s->loop_start) {
    for (u32 i = 0; i < 8; i++) s->state[i] = s->loop_state[i];
    return;
  }
  u32 from = 0, k = s->seek_every ? pos / s->seek_every : 0;
  if (k) {
    pi_read(snap, s->rom + s->seek_off + (k - 1) * 16, 16);
    for (u32 i = 0; i < 8; i++) s->state[i] = (s16)(((u8 *)snap)[i * 2] << 8 | ((u8 *)snap)[i * 2 + 1]);
    from = k * s->seek_every;
  }
  while (s->comp && from < pos) {                         // whole blocks through the staging buffer
    u32 fr = from / 16, skip = fr % BF, nb = comp_block(s, fr / BF);
    u32 n = nb - skip;
    if (n > (pos - from) / 16) n = (pos - from) / 16;
    k64_adpcm_decode(s->codebook, s->stage + skip * 9, n, s->state, s->ring);
    from += n * 16;
  }
  while (from < pos) {
    u32 n = pos - from;
    if (n > 2048) n = 2048;                               // 128 frames: fits the staging buffer
    u32 a = s->data + from / 16 * 9, off = a & 1, bytes = (n / 16 * 9 + off + 1) & ~1u;
    pi_read(s->stage, a & ~1u, bytes);
    k64_adpcm_decode(s->codebook, s->stage + off, n / 16, s->state, s->ring);
    from += n;
  }
  k64_dcache_invalidate(s->ring, 2048 * 2);               // drop the scratch (it is not RDRAM data)
}

// Restarts the ring at source sample `pos`: position counters, decoder state, blocking prefill.
// RSP mode: the CPU state (s->state) <-> the decoder block's slots.
static void state_to_slot(k64_stream_t *s) {
  for (u32 i = 0; i < 8; i++) s->dec.slot[1][i] = s->state[i];
  k64_dcache_writeback(s->dec.slot[1], 16);
  s->cur = 1;
}
static void state_from_slot(k64_stream_t *s) {
  k64_dcache_invalidate(s->dec.slot[s->cur], 16);
  for (u32 i = 0; i < 8; i++) s->state[i] = s->dec.slot[s->cur][i];
}

// The prefill is decoded by the CPU in either mode (blocking, in the ring's stage buffer path).
static void position(k64_stream_t *s, u32 pos) {
  if (s->pending) { pi_wait(); pi_clear(); s->pending = false; s->ph = 0; }
  pi_wait();
  bool rsp = s->rsp;
  s->rsp = false;
  s->cb_blk = ~0u;
  s->sp = pos; s->wr = s->rd = pos; s->last_idx = pos & (RING - 1); s->end_abs = ~0u;
  state_at(s, pos);
  while (chunk_start(s)) {
    if (s->pending) { pi_wait(); chunk_finish(s); }
  }
  s->rsp = rsp;
  if (rsp) state_to_slot(s);
}

bool k64_stream_set_decoder(k64_stream_t *s, bool rsp) {
  if (s->state_ == 0 || (rsp && s->fmt != 1)) return false;
  if (rsp == s->rsp) return true;
  while (s->pending) {                                  // settle the chunk in flight
    if (s->ph == 2) rsp_finish(s);
    else { pi_wait(); chunk_finish(s); }
  }
  if (rsp) state_to_slot(s); else state_from_slot(s);
  s->rsp = rsp;
  return true;
}

void k64_stream_rsp_submit(k64_stream_t *s, k64_kgfx_list_t *l) {
  // the chunk's DMA already done (k64_stream_update ran well before the list): decode it in this
  // list rather than the next one, so one chunk per tick, not one per two
  if (s->pending && s->ph == 1 && !pi_busy()) chunk_finish(s);
  if (s->ph != 2 || s->submitted) return;
  k64_kgfx_cmd(l, (u32)K64_KGFX_OP_ADPCM << 24, K64_PHYS(s->recs));
  s->submitted = true;
}

static void play_ch(k64_stream_t *s, k64_voice_t *v, u32 out_rate, s16 l, s16 r) {
  K64_ASSERT(s->state_ >= 1 && v);
  if (s->pending) { pi_wait(); s->pending = false; s->ph = 0; }
  pi_wait();
  u32 pos = s->start_pos;
  s->start_pos = 0;
  s->voice = v;
  s->looping = s->loop_start != K64_NO_LOOP;
  s->step = k64_mixer_step(s->rate, out_rate);
  if (s->pre) {                                           // preloaded: the voice loops by itself
    k64_voice_play(v, s->pre, s->looping ? s->plen : s->len, s->looping ? s->loop_start : K64_NO_LOOP,
                   s->step, l, r);
    v->idx = pos;
    s->wr = s->rd = s->last_idx = pos; s->end_abs = ~0u;
    s->state_ = 2;
    return;
  }
  position(s, pos);
  k64_voice_play(v, s->ring, RING, 0, s->step, l, r);
  v->idx = pos & (RING - 1);
  s->state_ = 2;
}

bool k64_stream_seek_sample(k64_stream_t *s, u32 pos) {
  if (s->state_ == 0) return false;
  if (pos >= s->len) {
    if (s->loop_start == K64_NO_LOOP) return false;
    pos = s->loop_start + (pos - s->loop_start) % (s->plen - s->loop_start);
  }
  pos &= ~15u;
  if (s->state_ == 1) { s->start_pos = pos; return true; }
  k64_voice_t *v = s->voice;
  if (s->pre) {
    s->wr = s->rd = s->last_idx = pos;
  } else {
    position(s, pos);
  }
  v->idx = s->pre ? pos : (pos & (RING - 1));
  v->frac = 0;
  if (s->state_ == 4) { v->on = true; s->state_ = 2; }     // an ended one-shot starts again
  return true;
}

bool k64_stream_seek(k64_stream_t *s, u32 ms) {
  return k64_stream_seek_sample(s, (u32)((u64)ms * s->rate / 1000));
}

bool k64_stream_read_frames(k64_stream_t *s, u8 *dst) {
  if (s->state_ != 1 || s->fmt != 1) return false;
  u32 nf = s->plen / 16;
  if (!s->comp) {
    pi_read(dst, s->data, (nf * 9 + 1) & ~1u);
  } else {
    for (u32 b = 0; b * BF < nf; b++) {
      u32 n = comp_block(s, b);
      for (u32 i = 0; i < n * 9; i++) dst[b * BF * 9 + i] = s->stage[i];
    }
    s->cb_blk = ~0u;
    k64_dcache_writeback(dst, nf * 9);
  }
  return true;
}

bool k64_stream_preload(k64_stream_t *s, s16 *buf) {
  if (s->state_ != 1) return false;
  if (!buf) {
    if (s->plen > RING) return false;
    buf = s->ring;
  }
  K64_ASSERT(((u32)buf & 15) == 0);
  u32 plen = s->plen;
  if (s->fmt == 0) {
    pi_read(buf, s->data, plen * 2);
  } else {
    s16 st[8] = { 0 };
    for (u32 from = 0; s->comp && from < plen;) {
      u32 nb = comp_block(s, from / 16 / BF);
      k64_adpcm_decode(s->codebook, s->stage, nb, st, buf + from);
      from += nb * 16;
    }
    for (u32 from = s->comp ? plen : 0; from < plen;) {
      u32 n = plen - from;
      if (n > 2048) n = 2048;
      u32 a = s->data + from / 16 * 9, off = a & 1, bytes = (n / 16 * 9 + off + 1) & ~1u;
      pi_read(s->stage, a & ~1u, bytes);
      k64_adpcm_decode(s->codebook, s->stage + off, n / 16, st, buf + from);
      from += n;
    }
  }
  // guard samples past the loop end (the loop start's) or the end (silence)
  bool loop = s->loop_start != K64_NO_LOOP;
  u32 end = loop ? plen : s->len;
  for (u32 i = 0; i < 8; i++) buf[end + i] = loop ? buf[s->loop_start + i] : 0;
  k64_dcache_writeback(buf, (plen + 16) * 2);
  s->pre = buf;
  return true;
}

void k64_stream_play(k64_stream_t *s, k64_voice_t *v, u32 out_rate, s16 vol, s16 pan) {
  s16 l, r;
  pan_gains(vol, pan, &l, &r);
  play_ch(s, v, out_rate, l, r);
}

void k64_stream_loop(k64_stream_t *s, bool on) {
  s->looping = on && s->loop_start != K64_NO_LOOP;
  if (s->pre && s->state_ >= 2) {                       // the voice does the looping
    s->voice->loop_start = s->looping ? s->loop_start : K64_NO_LOOP;
    if (!s->looping) { for (u32 i = 0; i < 8; i++) s->pre[s->plen + i] = 0; k64_dcache_writeback(&s->pre[s->plen], 16); }
  }
}

void k64_stream_pause(k64_stream_t *s) {
  if (s->state_ != 2) return;
  s->voice->on = false;
  s->state_ = 3;
}

void k64_stream_resume(k64_stream_t *s) {
  if (s->state_ != 3) return;
  s->voice->on = true;
  s->state_ = 2;
}

void k64_stream_stop(k64_stream_t *s) {
  if (s->state_ < 2) return;
  s->voice->on = false;
  s->state_ = 1;
}

void k64_stream_volume(k64_stream_t *s, s16 vol, s16 pan, u32 frames) {
  s16 l, r;
  pan_gains(vol, pan, &l, &r);
  k64_voice_volume(s->voice, l, r, frames);
}

// Position, completed DMA, end of a one-shot, underrun count; false if not playing / ended.
static bool update_pos(k64_stream_t *s) {
  if (s->state_ < 2 || s->state_ == 4) return false;
  k64_voice_t *v = s->voice;
  if (s->pre) {                                         // no ring: the voice's own index and loop
    if (s->state_ == 2 && !v->on) {                     // a one-shot played out
      s->rd = s->len;
      s->state_ = 4;
      return false;
    }
    s->rd += v->idx >= s->last_idx ? v->idx - s->last_idx : (v->len - s->last_idx) + (v->idx - s->loop_start);
    s->last_idx = v->idx;
    return true;
  }
  // the voice position in the ring -> samples consumed
  s->rd += (v->idx - s->last_idx) & (RING - 1);
  s->last_idx = v->idx;
  if (s->pending && s->ph == 2) rsp_finish(s);          // the last list has run
  else if (s->pending) {
    // one transfer at a time: a busy PI is ours or a later stream's (ours done then)
    if (!pi_ops) pi_wait();
    if (!pi_busy()) chunk_finish(s);
  }
  if ((s32)(s->wr - s->rd) < 0 && !s->pending && s->end_abs == ~0u) {
    // underrun: the voice ran past the decoded data (it replays stale ring samples). Skip the
    // source forward to the voice, else wr - rd wraps and the ring is never refilled again.
    u32 gap = (s->rd - s->wr + 15) & ~15u;
    s->wr += gap;
    s->sp += gap;
    if (s->looping && s->sp >= s->plen)
      s->sp = s->loop_start + (s->sp - s->loop_start) % (s->plen - s->loop_start);
    s->under++;
  }
  if (s->end_abs != ~0u && s->rd >= s->end_abs) {      // a one-shot played out
    v->on = false;
    s->state_ = 4;
    return false;
  }
  // samples the next tick's buffer reads (+ interpolation neighbour)
  u32 need = (u32)((u64)k64_audio_frames() * s->step >> 16) + 2;
  if (s->state_ == 2 && s->wr - s->rd < need && s->end_abs == ~0u) s->under++;
  return true;
}

bool k64_stream_update(k64_stream_t *s) {
  if (!update_pos(s)) return false;
  while (chunk_start(s) && !s->pending) {}              // silence chunks complete at once
  return true;
}

// ---- stereo -------------------------------------------------------------------------------------

bool k64_stream2_open_rom(k64_stream2_t *s, u32 rom_addr) { return k64_stream2_open_rom_ex(s, rom_addr, 0); }

bool k64_stream2_set_decoder(k64_stream2_t *s, bool rsp) {
  return k64_stream_set_decoder(&s->ch[0], rsp) && k64_stream_set_decoder(&s->ch[1], rsp);
}
void k64_stream2_rsp_submit(k64_stream2_t *s, k64_kgfx_list_t *l) {
  k64_stream_rsp_submit(&s->ch[0], l);
  k64_stream_rsp_submit(&s->ch[1], l);
}

bool k64_stream2_open_rom_ex(k64_stream2_t *s, u32 rom_addr, u32 flags) {
  static u8 hdr[64] K64_ALIGN(16);
  K64_ASSERT(((u32)s & 15) == 0 && (rom_addr & 1) == 0);
  pi_read(hdr, rom_addr, 64);
  if (be32(hdr) != 0x4B365332) return false;           // "K6S2"
  u32 lo = be32(hdr + 4), ro = be32(hdr + 8);
  if ((lo | ro) & 15) return false;
  if (!k64_stream_open_rom(&s->ch[0], rom_addr + lo) || !k64_stream_open_rom(&s->ch[1], rom_addr + ro))
    return false;
  const k64_stream_t *a = &s->ch[0], *b = &s->ch[1];
  return a->fmt == b->fmt && a->rate == b->rate && a->len == b->len && a->plen == b->plen &&
         a->loop_start == b->loop_start && (!(flags & K64_STREAM_RSP) || k64_stream2_set_decoder(s, true));
}

bool k64_stream2_open(k64_stream2_t *s, const char *path) {
  k64_file_t f;
  if (!k64_romfs_open(&f, path) || f.packed) return false;
  return k64_stream2_open_rom(s, f.rom);
}

void k64_stream2_play(k64_stream2_t *s, k64_voice_t *l, k64_voice_t *r, u32 out_rate, s16 vol, s16 pan) {
  s16 gl, gr;
  pan_gains(vol, pan, &gl, &gr);
  play_ch(&s->ch[0], l, out_rate, gl, 0);
  play_ch(&s->ch[1], r, out_rate, 0, gr);
}

void k64_stream2_loop(k64_stream2_t *s, bool on) {
  k64_stream_loop(&s->ch[0], on);
  k64_stream_loop(&s->ch[1], on);
}
bool k64_stream2_seek_sample(k64_stream2_t *s, u32 pos) {
  return k64_stream_seek_sample(&s->ch[0], pos) && k64_stream_seek_sample(&s->ch[1], pos);
}
bool k64_stream2_seek(k64_stream2_t *s, u32 ms) {
  return k64_stream_seek(&s->ch[0], ms) && k64_stream_seek(&s->ch[1], ms);
}
bool k64_stream2_preload(k64_stream2_t *s, s16 *buf_l, s16 *buf_r) {
  return k64_stream_preload(&s->ch[0], buf_l) && k64_stream_preload(&s->ch[1], buf_r);
}
void k64_stream2_pause(k64_stream2_t *s) { k64_stream_pause(&s->ch[0]); k64_stream_pause(&s->ch[1]); }
void k64_stream2_resume(k64_stream2_t *s) { k64_stream_resume(&s->ch[0]); k64_stream_resume(&s->ch[1]); }
void k64_stream2_stop(k64_stream2_t *s) { k64_stream_stop(&s->ch[0]); k64_stream_stop(&s->ch[1]); }

void k64_stream2_volume(k64_stream2_t *s, s16 vol, s16 pan, u32 frames) {
  s16 gl, gr;
  pan_gains(vol, pan, &gl, &gr);
  k64_voice_volume(s->ch[0].voice, gl, 0, frames);
  k64_voice_volume(s->ch[1].voice, 0, gr, frames);
}

bool k64_stream2_update(k64_stream2_t *s) {
  k64_stream_t *a = &s->ch[0], *b = &s->ch[1];
  bool pa = update_pos(a), pb = update_pos(b);
  if (!pa && !pb) return false;
  // one DMA at a time: the channel that is behind goes first (silence completes at once), then the other one (its
  // chunk_start waits for the first DMA, ~1 KB): stopping after the first left each channel one chunk every other update,
  // half the refill of a mono stream (an RSP stereo stream at 22050 Hz into 2048-frame buffers at 32 kHz underran)
  for (;;) {
    k64_stream_t *c = a->wr <= b->wr ? a : b;
    if ((c->state_ != 2 && c->state_ != 3) || c->pending) c = c == a ? b : a;   // an RSP decode may be queued
    if ((c->state_ != 2 && c->state_ != 3) || c->pending) break;
    if (!chunk_start(c)) break;
  }
  return pa && pb;
}
