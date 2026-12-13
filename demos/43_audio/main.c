// Demo 43 — audio streams, round two (k64/stream.h): stereo streams, seek points, preload mode
// and RSP-decoded VADPCM. Procedural sines (mkwav.py), baked as PCM16 / VADPCM streams. Headless
// self-test, CPU mixer into AI buffers:
//   - stereo: two channel rings == their decoded sources every tick (loop wraps), the two mixer
//     voices keep identical positions, the left output carries the 441 Hz channel only and the
//     right output the 735 Hz channel only, no underruns;
//   - (later steps add seek, preload and the CPU/RSP decoder checks)
#include <k64/k64.h>

#define RATE    32000
#define FRAMES  544
#define MAXREC  256

static u32 fails;
#define CHECK(c, ...)                              \
  do {                                             \
    if (!(c)) {                                    \
      fails++;                                     \
      k64_printf("[43_audio] FAIL " __VA_ARGS__);  \
      k64_printf("\n");                            \
    }                                              \
  } while (0)

extern const u8 st_pcm[], st_adpcm[], mono_pcm[], mono_adpcm[], once_adpcm[], once_pcm[], small_adpcm[], small_pcm[];

static k64_mixer_t mixer;
static k64_mixrec_t recs[MAXREC] K64_ALIGN(16);
static k64_stream2_t st2;
static u32 out_rate;

// Source samples as the console will decode them: s->plen of them.
#define MAXS 33616
static s16 *build_ref(const k64_stream_t *s, int slot) {
  static s16 *refs[2];
  static u8 *raw;
  if (!refs[slot]) refs[slot] = k64_mem_alloc(K64_ZONE_HEAP, MAXS * 2, 16);
  if (!raw) raw = k64_mem_alloc(K64_ZONE_HEAP, MAXS / 16 * 9 + 32, 16);
  s16 *ref = refs[slot];
  if (s->fmt == 0) {
    k64_pi_read(ref, s->data, s->plen * 2);
  } else {
    k64_stream_read_frames((k64_stream_t *)s, raw);        // inflates a compressed (format 2) blob
    s16 state[8] = { 0 };
    k64_adpcm_decode(s->codebook, raw, s->plen / 16, state, ref);
    k64_dcache_writeback(ref, s->plen * 2);
  }
  return ref;
}

// Expected sample at absolute stream position p (a whole-stream loop, loop_start 0, or a one-shot).
static s16 expect(const k64_stream_t *s, const s16 *ref, u32 p) {
  u32 zero_from = s->end_abs == ~0u ? ~0u : s->end_abs + s->plen - s->len;
  if (p >= zero_from) return 0;
  if (p < s->plen) return ref[p];
  return ref[s->loop_start + (p - s->plen) % (s->plen - s->loop_start)];
}

static u32 ring_bad, ring_base;        // ring_base: first valid sample (after a seek)
static void verify_ring(const k64_stream_t *s, const s16 *ref) {
  // the oldest samples of the ring are being overwritten by the chunk in flight
  u32 lost = s->pending ? s->pend_n : 0;
  u32 from = s->wr + lost > K64_STREAM_RING ? s->wr + lost - K64_STREAM_RING : 0;
  if (from < ring_base) from = ring_base;
  for (u32 p = from; p < s->wr; p++)
    if (s->ring[p & (K64_STREAM_RING - 1)] != expect(s, ref, p)) {
      if (!ring_bad++)
        k64_printf("[43_audio] ring mismatch at %u: %d vs %d (wr %u)\n", p,
                   s->ring[p & (K64_STREAM_RING - 1)], expect(s, ref, p), s->wr);
      return;
    }
}

typedef struct { u32 peak_l, peak_r, cross_l, cross_r, frames; s16 prev_l, prev_r; } meter_t;
static void meter_add(meter_t *m, const s16 *buf) {
  for (u32 i = 0; i < FRAMES; i++) {
    s16 l = buf[i * 2], r = buf[i * 2 + 1];
    u32 al = l < 0 ? -l : l, ar = r < 0 ? -r : r;
    if (al > m->peak_l) m->peak_l = al;
    if (ar > m->peak_r) m->peak_r = ar;
    if (m->prev_l < 0 && l >= 0) m->cross_l++;          // positive-going zero crossings
    if (m->prev_r < 0 && r >= 0) m->cross_r++;
    m->prev_l = l; m->prev_r = r;
  }
  m->frames += FRAMES;
}

// Source tone of `period` samples per cycle at 22050 Hz: crossings = frames * 22050 / out_rate / period.
static bool pitch_ok(u32 cross, u32 frames, u32 period) {
  u32 want = (u32)((u64)frames * 22050 / out_rate / period);
  return cross + 3 >= want && cross <= want + 3;
}

// ---- stereo ---------------------------------------------------------------------------------------

static void test_stereo(const char *name, u32 rom) {
  CHECK(k64_stream2_open_rom(&st2, rom), "%s open", name);
  if (fails) return;
  k64_stream_t *l = &st2.ch[0], *r = &st2.ch[1];
  s16 *ref_l = build_ref(l, 0), *ref_r = build_ref(r, 1);
  k64_printf("[43_audio] %s: stereo %s %u samples, loop at %u\n", name, l->fmt ? "VADPCM" : "PCM16", l->len, l->loop_start);
  ring_bad = 0;
  k64_stream2_play(&st2, &mixer.v[0], &mixer.v[1], out_rate, 8000, 0);
  meter_t m = { 0 };
  u32 unlocked = 0;
  for (u32 t = 0; t < 150;) {
    s16 *buf = k64_audio_next();
    if (!buf) continue;
    k64_stream2_update(&st2);
    verify_ring(l, ref_l);
    verify_ring(r, ref_r);
    if (mixer.v[0].idx != mixer.v[1].idx || mixer.v[0].frac != mixer.v[1].frac) unlocked++;
    k64_mixer_build(&mixer, recs, MAXREC, buf, FRAMES);
    k64_mixer_run_cpu(recs);
    if (t >= 4) meter_add(&m, buf);
    k64_audio_submit(buf);
    t++;
  }
  CHECK(!ring_bad, "%s ring mismatches", name);
  CHECK(!unlocked, "%s voice positions differ in %u ticks", name, unlocked);
  CHECK(l->rd == r->rd && l->wr > l->plen + l->plen / 2, "%s rd %u/%u wr %u", name, l->rd, r->rd, l->wr);
  CHECK(m.peak_l > 2000 && m.peak_r > 1500, "%s too quiet: peaks %u %u", name, m.peak_l, m.peak_r);
  CHECK(pitch_ok(m.cross_l, m.frames, 50), "%s left pitch: %u crossings", name, m.cross_l);
  CHECK(pitch_ok(m.cross_r, m.frames, 30), "%s right pitch: %u crossings", name, m.cross_r);
  CHECK(k64_stream2_underruns(&st2) == 0, "%s underruns %u", name, k64_stream2_underruns(&st2));
  k64_printf("[43_audio] %s: wr %u peaks %u/%u crossings %u/%u (frames %u) bad %u locked %s under %u\n", name,
             l->wr, m.peak_l, m.peak_r, m.cross_l, m.cross_r, m.frames, ring_bad, unlocked ? "NO" : "yes",
             k64_stream2_underruns(&st2));
  k64_stream2_stop(&st2);
}

// ---- mono helpers, seek, preload ------------------------------------------------------------------

static k64_stream_t mono;

// One audio tick of a single stream on voice 0 (ring checked when `ref`); NULL if the AI is full.
static s16 *mono_tick(const s16 *ref) {
  s16 *buf = k64_audio_next();
  if (!buf) return NULL;
  k64_stream_update(&mono);
  if (ref) verify_ring(&mono, ref);
  k64_mixer_build(&mixer, recs, MAXREC, buf, FRAMES);
  k64_mixer_run_cpu(recs);
  return buf;
}
static s16 *mono_wait(const s16 *ref) {
  s16 *b;
  while (!(b = mono_tick(ref))) {}
  return b;
}
static s16 mix1(s16 v, s16 vol) {         // the mixer's Q15 volume of a frame at frac 0
  s32 t = (s32)(((s64)v * vol * 2 + 0x8000) >> 16);
  return (s16)(t > 32767 ? 32767 : t < -32768 ? -32768 : t);
}

#define VOL 8000

// Seeks and checks: position, ring == decode from the start, the first mixed frame.
static void seek_check(const char *name, const s16 *ref, bool by_ms, u32 arg, u32 want_pos) {
  bool ok = by_ms ? k64_stream_seek(&mono, arg) : k64_stream_seek_sample(&mono, arg);
  CHECK(ok, "%s seek %s %u refused", name, by_ms ? "ms" : "sample", arg);
  CHECK(k64_stream_position(&mono) == want_pos, "%s seek: position %u want %u", name, k64_stream_position(&mono), want_pos);
  ring_base = want_pos;
  verify_ring(&mono, ref);
  CHECK(mono.wr - mono.rd >= K64_STREAM_RING - 2 * K64_STREAM_CHUNK, "%s seek: prefill %u", name, mono.wr - mono.rd);
  s16 *buf = mono_wait(ref);
  s16 want = mix1(expect(&mono, ref, want_pos), VOL);
  CHECK(mono.state_ != 2 || (buf[0] == want && buf[1] == want), "%s seek to %u: first frame %d/%d want %d", name, want_pos, buf[0], buf[1], want);
  k64_audio_submit(buf);
  for (u32 t = 0; t < 4; t++) k64_audio_submit(mono_wait(ref));
  CHECK(!ring_bad, "%s ring mismatches after seek to %u", name, want_pos);
}

// Looped stream: seeks to a time, the start, snapshot boundaries, the last frame (the prefill
// crosses the loop point) and past the end (wraps into the loop).
static void test_seek(const char *name, u32 rom, bool adpcm) {
  CHECK(k64_stream_open_rom(&mono, rom), "%s open", name);
  if (fails) return;
  CHECK(!adpcm || mono.seek_every == 4096, "%s: seek table %u", name, mono.seek_every);
  s16 *ref = build_ref(&mono, 0);
  ring_bad = ring_base = 0;
  k64_printf("[43_audio] %s: seek, %s %u samples, snapshots every %u\n", name, adpcm ? "VADPCM" : "PCM16", mono.len, mono.seek_every);
  k64_stream_play(&mono, &mixer.v[0], out_rate, VOL, 0);
  for (u32 t = 0; t < 6; t++) k64_audio_submit(mono_wait(ref));
  seek_check(name, ref, true, 777, 17120);              // 777 ms = sample 17132
  seek_check(name, ref, false, 0, 0);
  seek_check(name, ref, false, 8192, 8192);             // on a snapshot
  seek_check(name, ref, false, 8192 + 16, 8192 + 16);   // one frame after it
  seek_check(name, ref, false, 12285, 12272);           // not a multiple of 16
  seek_check(name, ref, false, 33600 - 16, 33600 - 16); // the prefill loops
  seek_check(name, ref, false, 40000, 6400);            // wraps into the loop
  k64_stream_pause(&mono);                              // seek while paused stays paused
  seek_check(name, ref, false, 9000, 8992);
  k64_stream_resume(&mono);
  k64_stream_stop(&mono);
}

// One-shot: seek before play (starts there), seek to the end refused, an ended stream starts
// again from a seek.
static void test_seek_oneshot(const char *name, u32 rom) {
  CHECK(k64_stream_open_rom(&mono, rom), "%s open", name);
  if (fails) return;
  s16 *ref = build_ref(&mono, 0);
  ring_bad = 0;
  ring_base = 4000;
  CHECK(k64_stream_seek_sample(&mono, 4000), "%s seek before play", name);
  CHECK(!k64_stream_seek_sample(&mono, 10001) && !k64_stream_seek_sample(&mono, 50000), "%s seek past the end accepted", name);
  k64_stream_play(&mono, &mixer.v[0], out_rate, VOL, 0);
  CHECK(k64_stream_position(&mono) == 4000, "%s play from %u", name, k64_stream_position(&mono));
  u32 t;
  for (t = 0; t < 60 && k64_stream_playing(&mono); t++) k64_audio_submit(mono_wait(ref));
  u32 want = (u32)((u64)(10001 - 4000) * out_rate / 22050 / FRAMES);   // ~ 6017 source samples
  CHECK(t + 3 >= want && t <= want + 3, "%s ended after %u ticks, want ~%u", name, t, want);
  CHECK(!ring_bad, "%s ring mismatches", name);
  ring_base = 2000;                                     // restart from the ended state
  seek_check(name, ref, false, 2000, 2000);
  for (t = 0; t < 40 && k64_stream_playing(&mono); t++) k64_audio_submit(mono_wait(ref));
  CHECK(!k64_stream_playing(&mono) && t > 5, "%s second end after %u ticks", name, t);
  k64_printf("[43_audio] %s: one-shot seeks ok (ended after %u ticks)\n", name, t);
}

// Preload: the buffer is the decoded source; the voice loops / ends by itself; position tracking.
static void test_preload(const char *name, u32 rom, bool use_ring) {
  CHECK(k64_stream_open_rom(&mono, rom), "%s open", name);
  if (fails) return;
  s16 *ref = build_ref(&mono, 0);
  bool loop = mono.loop_start != K64_NO_LOOP;
  static s16 *pbuf;
  if (!pbuf) pbuf = k64_mem_alloc(K64_ZONE_HEAP, 20480 + 64, 16);
  s16 *buf = use_ring ? NULL : pbuf;
  CHECK(k64_stream_preload(&mono, buf), "%s preload refused", name);
  CHECK(mono.pre == (use_ring ? mono.ring : buf), "%s preload buffer", name);
  k64_dcache_invalidate(mono.pre, k64_stream_preload_size(&mono));
  u32 bad = 0;
  for (u32 i = 0; i < mono.len; i++) bad += mono.pre[i] != ref[i];
  CHECK(!bad, "%s preloaded buffer differs from the decode in %u samples", name, bad);
  CHECK(mono.pre[mono.plen] == (loop ? ref[mono.loop_start] : 0), "%s guard", name);
  k64_printf("[43_audio] %s: preload %s %u samples into %s\n", name, mono.fmt ? "VADPCM" : "PCM16", mono.plen, use_ring ? "the stream ring" : "heap");
  k64_stream_play(&mono, &mixer.v[0], out_rate, VOL, 0);
  meter_t m = { 0 };
  u32 t, total = 0;
  u32 step = k64_mixer_step(mono.rate, out_rate), ended = 0;
  for (t = 0; t < 40; t++) {
    s16 *buf2 = mono_wait(NULL);
    if (!k64_stream_playing(&mono)) { ended = t; k64_audio_submit(buf2); break; }
    if (t >= 2) meter_add(&m, buf2);
    if (t == 0) CHECK(buf2[0] == mix1(ref[0], VOL), "%s first frame %d", name, buf2[0]);
    k64_audio_submit(buf2);
    total += FRAMES;
  }
  if (loop) {
    u32 expect_rd = (u32)((u64)total * step >> 16);       // samples the voice advanced (one tick behind the update)
    u32 d = k64_stream_position(&mono) > expect_rd ? k64_stream_position(&mono) - expect_rd : expect_rd - k64_stream_position(&mono);
    CHECK(d <= FRAMES * step / 65536 + 3, "%s position %u, advanced ~%u", name, k64_stream_position(&mono), expect_rd);
    CHECK(pitch_ok(m.cross_l, m.frames, 50), "%s pitch: %u crossings", name, m.cross_l);
    CHECK(mono.wr == 0 && mono.rd > 3 * mono.plen, "%s no ring use: wr %u rd %u", name, mono.wr, mono.rd);
    // seek in the preloaded voice
    CHECK(k64_stream_seek_sample(&mono, 2005) && k64_stream_position(&mono) == 2000, "%s seek", name);
    s16 *b = mono_wait(NULL);
    CHECK(b[0] == mix1(ref[2000], VOL), "%s seek first frame %d want %d", name, b[0], mix1(ref[2000], VOL));
    k64_audio_submit(b);
    k64_stream_loop(&mono, false);                        // plays to the end of this pass
    for (t = 0; t < 40 && k64_stream_playing(&mono); t++) k64_audio_submit(mono_wait(NULL));
    CHECK(!k64_stream_playing(&mono) && t > 3 && t < 20, "%s loop off: ended after %u ticks", name, t);
  } else {
    u32 want = (u32)((u64)mono.len * out_rate / mono.rate / FRAMES);
    CHECK(ended + 3 >= want && ended <= want + 3, "%s ended after %u ticks, want ~%u", name, ended, want);
    CHECK(k64_stream_position(&mono) == mono.len, "%s end position %u", name, k64_stream_position(&mono));
    s16 *b = mono_wait(NULL);
    u32 pk = 0;
    for (u32 i = 0; i < FRAMES * 2; i++) { u32 a = b[i] < 0 ? -b[i] : b[i]; if (a > pk) pk = a; }
    CHECK(pk == 0, "%s audible after the end", name);
    k64_audio_submit(b);
    CHECK(k64_stream_seek_sample(&mono, 100) && k64_stream_playing(&mono), "%s restart by seek", name);
  }
  k64_stream_stop(&mono);
  k64_printf("[43_audio] %s: ok (ticks %u, rd %u)\n", name, t, k64_stream_position(&mono));
}

// Stereo preload (heap buffers): locked voices, both pitches.
static void test_stereo_preload(const char *name, u32 rom) {
  CHECK(k64_stream2_open_rom(&st2, rom), "%s open", name);
  if (fails) return;
  k64_stream_t *l = &st2.ch[0];
  static s16 *bl, *br;
  if (!bl) bl = k64_mem_alloc(K64_ZONE_HEAP, MAXS * 2, 16), br = k64_mem_alloc(K64_ZONE_HEAP, MAXS * 2, 16);
  CHECK(k64_stream2_preload(&st2, bl, br), "%s preload", name);
  k64_stream2_play(&st2, &mixer.v[0], &mixer.v[1], out_rate, VOL, 0);
  meter_t m = { 0 };
  u32 unlocked = 0;
  for (u32 t = 0; t < 30;) {
    s16 *buf = k64_audio_next();
    if (!buf) continue;
    k64_stream2_update(&st2);
    if (mixer.v[0].idx != mixer.v[1].idx) unlocked++;
    k64_mixer_build(&mixer, recs, MAXREC, buf, FRAMES);
    k64_mixer_run_cpu(recs);
    if (t >= 2) meter_add(&m, buf);
    k64_audio_submit(buf);
    t++;
  }
  CHECK(!unlocked && pitch_ok(m.cross_l, m.frames, 50) && pitch_ok(m.cross_r, m.frames, 30), "%s locked %u pitches %u/%u", name,
        unlocked, m.cross_l, m.cross_r);
  CHECK(k64_stream2_seek_sample(&st2, 5000) && k64_stream2_position(&st2) == 4992 && st2.ch[1].rd == 4992, "%s seek", name);
  CHECK(mixer.v[0].idx == 4992 && mixer.v[1].idx == 4992, "%s seek voices %u/%u", name, mixer.v[0].idx, mixer.v[1].idx);
  k64_stream2_stop(&st2);
  k64_printf("[43_audio] %s: stereo preload ok\n", name);
}

// ---- RSP-decoded streams: the decode records ride in the same kgfx list as the mix -----------------

static u64 list_buf[16] K64_ALIGN(16);
static u32 t_sub, n_sub, t_nosub, n_nosub;     // kgfx task time (us) with / without a decode in the list
static u32 t_upd;                              // time in the stream update (us)

// One audio tick (mono, or stereo with `stereo`): update, ring check against `rl` / `rr`, one kgfx
// list = decode records + mix on the RSP. `skip`: leave the decode records out (CPU fallback).
static s16 *rsp_tick(bool stereo, bool skip, const s16 *rl, const s16 *rr) {
  s16 *buf = k64_audio_next();
  if (!buf) return NULL;
  u32 t0 = k64_count();
  if (stereo) k64_stream2_update(&st2); else k64_stream_update(&mono);
  t_upd += K64_US(k64_count() - t0);
  if (rl) verify_ring(stereo ? &st2.ch[0] : &mono, rl);
  if (rr) verify_ring(&st2.ch[1], rr);
  bool sub = !skip && (stereo ? st2.ch[0].ph == 2 || st2.ch[1].ph == 2 : mono.ph == 2);
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  if (!skip) {
    if (stereo) k64_stream2_rsp_submit(&st2, &l); else k64_stream_rsp_submit(&mono, &l);
  }
  k64_mixer_build(&mixer, recs, MAXREC, buf, FRAMES);
  k64_kgfx_audio(&l, recs);
  k64_kgfx_end(&l);
  t0 = k64_count();
  k64_kgfx_run(&l);
  u32 st = k64_kgfx_wait();
  u32 us = K64_US(k64_count() - t0);
  CHECK(!st, "kgfx status %x", st);
  k64_dcache_invalidate(buf, FRAMES * 4);
  if (sub) { t_sub += us; n_sub++; } else { t_nosub += us; n_nosub++; }
  return buf;
}
static void rsp_ticks(bool stereo, bool skip, const s16 *rl, const s16 *rr, u32 n) {
  for (u32 t = 0; t < n; t++) {
    s16 *b;
    while (!(b = rsp_tick(stereo, skip, rl, rr))) {}
    k64_audio_submit(b);
  }
}

// Mono: RSP decode == the CPU decode from the start (every chunk, the loop wrap, after seeks),
// switching decoder in flight, the CPU fallback, and the cost of both decoders.
static void test_rsp(const char *name, u32 rom) {
  CHECK(k64_stream_open_rom_ex(&mono, rom, K64_STREAM_RSP) && mono.rsp, "%s open RSP", name);
  if (fails) return;
  s16 *ref = build_ref(&mono, 0);
  ring_bad = ring_base = 0;
  k64_stream_play(&mono, &mixer.v[0], out_rate, VOL, 0);
  rsp_ticks(false, false, ref, NULL, 8);
  CHECK(mono.wr > 2 * K64_STREAM_CHUNK, "%s RSP refilled only %u samples", name, mono.wr);
  u32 chunks_rsp = mono.wr;
  // across the loop point (loop state in slot 0)
  CHECK(k64_stream_seek_sample(&mono, 23888), "%s seek", name);
  ring_base = 23888;
  rsp_ticks(false, false, ref, NULL, 14);
  CHECK(mono.wr > 33600, "%s did not cross the loop (wr %u)", name, mono.wr);
  // decoder switches (with a chunk in flight / queued): the state is carried over
  CHECK(k64_stream_set_decoder(&mono, false) && !mono.rsp, "%s to CPU", name);
  rsp_ticks(false, false, ref, NULL, 4);
  CHECK(k64_stream_set_decoder(&mono, true) && mono.rsp, "%s to RSP", name);
  rsp_ticks(false, false, ref, NULL, 4);
  // records left out of the lists: the update decodes on the CPU, same samples
  rsp_ticks(false, true, ref, NULL, 6);
  rsp_ticks(false, false, ref, NULL, 3);
  // seek in RSP mode: decode after the seek == the decode from the start at that point
  CHECK(k64_stream_seek_sample(&mono, 12285), "%s seek 2", name);
  ring_base = 12272;
  rsp_ticks(false, false, ref, NULL, 6);
  CHECK(!ring_bad, "%s: %u ring samples differ from the CPU decode", name, ring_bad);
  CHECK(mono.under == 0, "%s underruns %u", name, mono.under);
  // cost: the same 24 ticks in each mode; chunks counted by the samples written
  u32 res[2][3];
  for (u32 m = 0; m < 2; m++) {
    CHECK(k64_stream_set_decoder(&mono, m == 0), "%s switch", name);
    t_upd = t_sub = n_sub = t_nosub = n_nosub = 0;
    u32 w0 = mono.wr;
    rsp_ticks(false, m != 0, NULL, NULL, 24);       // m = 0: RSP, 1: CPU (no records submitted)
    if (m == 1) { k64_stream_set_decoder(&mono, false); }
    res[m][0] = (mono.wr - w0) / K64_STREAM_CHUNK;
    res[m][1] = t_upd;
    res[m][2] = n_sub ? t_sub / n_sub : 0;
    u32 nosub = n_nosub ? t_nosub / n_nosub : 0;
    k64_printf("[43_audio] %s %s: %u chunks in 24 ticks, update %u us total (%u us per chunk), kgfx task %u us with a decode (%u us without)\n",
               name, m ? "CPU" : "RSP", res[m][0], t_upd, res[m][0] ? t_upd / res[m][0] : 0, res[m][2], nosub);
  }
  (void)chunks_rsp;
  k64_stream_stop(&mono);
}

// Stereo: both channels RSP-decoded and locked, == the CPU decode; seek; back to the CPU.
static void test_rsp_stereo(const char *name, u32 rom) {
  CHECK(k64_stream2_open_rom_ex(&st2, rom, K64_STREAM_RSP) && st2.ch[0].rsp && st2.ch[1].rsp, "%s open RSP", name);
  if (fails) return;
  const s16 *rl = build_ref(&st2.ch[0], 0), *rr = build_ref(&st2.ch[1], 1);
  ring_bad = ring_base = 0;
  k64_stream2_play(&st2, &mixer.v[0], &mixer.v[1], out_rate, VOL, 0);
  rsp_ticks(true, false, rl, rr, 14);
  CHECK(k64_stream2_seek_sample(&st2, 20000) && k64_stream2_position(&st2) == 20000, "%s seek", name);
  ring_base = 20000;
  rsp_ticks(true, false, rl, rr, 10);
  CHECK(mixer.v[0].idx == mixer.v[1].idx, "%s voices unlocked %u/%u", name, mixer.v[0].idx, mixer.v[1].idx);
  CHECK(k64_stream2_set_decoder(&st2, false), "%s to CPU", name);
  rsp_ticks(true, false, rl, rr, 6);
  CHECK(!ring_bad, "%s: %u ring samples differ from the CPU decode", name, ring_bad);
  CHECK(k64_stream2_underruns(&st2) == 0, "%s underruns %u", name, k64_stream2_underruns(&st2));
  k64_stream2_stop(&st2);
  k64_printf("[43_audio] %s: stereo RSP ok (bad %u, wr %u)\n", name, ring_bad, st2.ch[0].wr);
}

int main(void) {
  k64_audio_init(RATE, FRAMES);
  out_rate = k64_audio_rate();

  CHECK(!k64_stream2_open_rom(&st2, (u32)(uintptr_t)mono_pcm), "mono blob accepted as stereo");
  CHECK(!k64_stream_open_rom(&st2.ch[0], (u32)(uintptr_t)st_pcm), "stereo blob accepted as mono");
  test_stereo("st_pcm", (u32)(uintptr_t)st_pcm);
  test_stereo("st_adpcm", (u32)(uintptr_t)st_adpcm);
  test_seek("seek_pcm", (u32)(uintptr_t)mono_pcm, false);
  test_seek("seek_adpcm", (u32)(uintptr_t)mono_adpcm, true);
  test_seek_oneshot("seek_once_adpcm", (u32)(uintptr_t)once_adpcm);
  test_seek_oneshot("seek_once_pcm", (u32)(uintptr_t)once_pcm);
  test_preload("preload_small_adpcm", (u32)(uintptr_t)small_adpcm, true);
  test_preload("preload_small_pcm", (u32)(uintptr_t)small_pcm, true);
  test_preload("preload_once_adpcm", (u32)(uintptr_t)once_adpcm, false);
  test_preload("preload_once_pcm", (u32)(uintptr_t)once_pcm, false);
  test_stereo_preload("preload_st_adpcm", (u32)(uintptr_t)st_adpcm);
  test_rsp("rsp_adpcm", (u32)(uintptr_t)mono_adpcm);
  test_rsp_stereo("rsp_st_adpcm", (u32)(uintptr_t)st_adpcm);

  k64_printf("[43_audio] self-test %s (%u failures)\n", fails ? "FAIL" : "PASS", fails);
  for (;;) {}
}
