// Demo 37 — audio streaming from ROM (k64/stream.h): procedural 441 Hz sines (mkwav.py), baked
// as PCM16 and VADPCM streams, played through the PI-DMA ring on mixer voice 0 and mixed by the
// CPU reference mixer into AI buffers. Self-test:
//   - every tick the ring is compared sample for sample with the decoded source (PCM from a
//     direct PI read, VADPCM from one-shot k64_adpcm_decode), through loop wraps and the end;
//   - the mixed output is not silent and has the right pitch (positive-going zero crossings of
//     a 441 Hz tone resampled 22050 -> AI rate), no underruns;
//   - pause (silent, position kept), resume, pan/volume, loop off (the stream ends by itself),
//     a one-shot ending in silence, and opening from the ROM file system.
#include <k64/k64.h>

#define RATE    32000
#define FRAMES  544
#define MAXREC  256

static u32 fails;
#define CHECK(c, ...)                              \
  do {                                             \
    if (!(c)) {                                    \
      fails++;                                     \
      k64_printf("[37_stream] FAIL " __VA_ARGS__); \
      k64_printf("\n");                            \
    }                                              \
  } while (0)

extern const u8 tone_pcm[], tone_adpcm[], tone_adpcm_raw[], short_pcm[];

static k64_mixer_t mixer;
static k64_mixrec_t recs[MAXREC] K64_ALIGN(16);
static k64_stream_t st_pcm, st_adpcm, st_adpcm_raw, st_short_a, st_short_p;
static u32 out_rate;

// Source samples as the console will decode them: s->plen of them.
static s16 *build_ref(const k64_stream_t *s) {
  s16 *ref = k64_mem_alloc(K64_ZONE_HEAP, s->plen * 2, 16);
  if (s->fmt == 0) {
    k64_pi_read(ref, s->data, s->plen * 2);
  } else {
    u8 *raw = k64_mem_alloc(K64_ZONE_HEAP, (s->plen / 16 * 9 + 31) & ~15u, 16);
    k64_stream_read_frames((k64_stream_t *)s, raw);        // inflates a compressed (format 2) blob
    s16 state[8] = { 0 };
    k64_adpcm_decode(s->codebook, raw, s->plen / 16, state, ref);
    k64_dcache_writeback(ref, s->plen * 2);
  }
  return ref;
}

// Expected sample at absolute stream position p.
static s16 expect(const k64_stream_t *s, const s16 *ref, u32 p) {
  u32 zero_from = s->end_abs == ~0u ? ~0u : s->end_abs + s->plen - s->len;
  if (p >= zero_from) return 0;
  if (p < s->plen) return ref[p];
  return ref[s->loop_start + (p - s->plen) % (s->plen - s->loop_start)];
}

static u32 ring_bad;
static void verify_ring(const k64_stream_t *s, const s16 *ref) {
  // the oldest samples of the ring are being overwritten by the chunk in flight
  u32 lost = s->pending ? s->pend_n : 0;
  u32 from = s->wr + lost > K64_STREAM_RING ? s->wr + lost - K64_STREAM_RING : 0;
  for (u32 p = from; p < s->wr; p++)
    if (s->ring[p & (K64_STREAM_RING - 1)] != expect(s, ref, p)) {
      if (!ring_bad++)
        k64_printf("[37_stream] ring mismatch at %u: %d vs %d (wr %u)\n", p,
                   s->ring[p & (K64_STREAM_RING - 1)], expect(s, ref, p), s->wr);
      return;
    }
}

// One audio tick: refill, check the ring, mix. NULL when the AI queue is full.
static s16 *tick(k64_stream_t *s, const s16 *ref) {
  s16 *buf = k64_audio_next();
  if (!buf) return NULL;
  k64_stream_update(s);
  verify_ring(s, ref);
  u32 n = k64_mixer_build(&mixer, recs, MAXREC, buf, FRAMES);
  (void)n;
  k64_mixer_run_cpu(recs);
  return buf;
}

static s16 *wait_tick(k64_stream_t *s, const s16 *ref) {
  s16 *b;
  while (!(b = tick(s, ref))) {}
  return b;
}

typedef struct { u32 peak_l, peak_r, cross, frames; s16 prev; } meter_t;
static void meter_add(meter_t *m, const s16 *buf) {
  for (u32 i = 0; i < FRAMES; i++) {
    s16 l = buf[i * 2], r = buf[i * 2 + 1];
    u32 al = l < 0 ? -l : l, ar = r < 0 ? -r : r;
    if (al > m->peak_l) m->peak_l = al;
    if (ar > m->peak_r) m->peak_r = ar;
    if (m->prev < 0 && r >= 0) m->cross++;              // the right channel: pan sends it there
    m->prev = r;
  }
  m->frames += FRAMES;
}
static u32 tick_peak(const s16 *buf) {
  u32 p = 0;
  for (u32 i = 0; i < FRAMES * 2; i++) { u32 a = buf[i] < 0 ? -buf[i] : buf[i]; if (a > p) p = a; }
  return p;
}

// 441 Hz tone, 22050 Hz source: crossings = frames * 22050 / out_rate / 50.
static void check_pitch(const char *name, const meter_t *m) {
  u32 want = (u32)((u64)m->frames * 22050 / out_rate / 50);
  CHECK(m->cross + 3 >= want && m->cross <= want + 3, "%s pitch: %u crossings, want ~%u", name, m->cross, want);
}

// Looped tone stream: ring, pitch, pause/resume, pan; stream may then be run to its end.
static void test_looped(const char *name, k64_stream_t *s, const s16 *ref, bool end_after) {
  k64_printf("[37_stream] %s: %s %u samples, loop at %u\n", name, s->fmt ? "VADPCM" : "PCM16", s->len, s->loop_start);
  ring_bad = 0;
  k64_stream_play(s, &mixer.v[0], out_rate, 8000, 0);
  CHECK(s->wr >= K64_STREAM_RING - K64_STREAM_CHUNK, "%s prefill %u", name, s->wr);
  meter_t m = { 0 };
  for (u32 t = 0; t < 150; t++) {
    s16 *buf = wait_tick(s, ref);
    if (t == 60) {                                     // pause: silent, position kept
      k64_stream_pause(s);
      k64_audio_submit(buf);
      buf = wait_tick(s, ref);                         // the update sees the last tick's advance
      u32 pos = k64_stream_position(s);
      for (u32 k = 0; k < 4; k++) {
        k64_audio_submit(buf);
        buf = wait_tick(s, ref);
        CHECK(tick_peak(buf) == 0, "%s paused but audible", name);
      }
      CHECK(k64_stream_position(s) == pos && !k64_stream_playing(s), "%s pause moved %u -> %u", name, pos, k64_stream_position(s));
      k64_stream_resume(s);
      k64_audio_submit(buf);
      buf = wait_tick(s, ref);
    }
    if (t == 100) k64_stream_volume(s, 16000, 32767, 0);   // hard right, louder
    if (t > 101) CHECK(tick_peak(buf) > 0 && buf[0] == 0 && buf[2] == 0 && buf[FRAMES] == 0, "%s pan", name);
    if (t >= 4) meter_add(&m, buf);
    k64_audio_submit(buf);
  }
  CHECK(!ring_bad, "%s ring mismatches", name);
  CHECK(m.peak_r > 4000 && m.peak_l > 2000, "%s too quiet: peaks %u %u", name, m.peak_l, m.peak_r);
  check_pitch(name, &m);
  CHECK(s->wr > s->plen + s->plen / 2, "%s did not loop: wr %u", name, s->wr);   // 150 ticks > one pass
  CHECK(k64_stream_underruns(s) == 0, "%s underruns %u", name, k64_stream_underruns(s));
  k64_printf("[37_stream] %s: wr %u peaks %u/%u crossings %u (frames %u) bad %u under %u\n", name, s->wr,
             m.peak_l, m.peak_r, m.cross, m.frames, ring_bad, k64_stream_underruns(s));
  if (!end_after) { k64_stream_stop(s); return; }
  // loop off: plays to the end of this pass by itself
  k64_stream_loop(s, false);
  u32 t;
  for (t = 0; t < 120 && k64_stream_playing(s); t++) {
    s16 *buf = wait_tick(s, ref);
    k64_audio_submit(buf);
  }
  CHECK(!k64_stream_playing(s) && t > 10 && t < 70, "%s loop off: ended after %u ticks", name, t);
  CHECK(k64_stream_position(s) >= s->len && s->end_abs != ~0u, "%s end", name);
  s16 *buf = wait_tick(s, ref);
  CHECK(tick_peak(buf) == 0, "%s audible after the end", name);
  k64_audio_submit(buf);
  CHECK(!ring_bad, "%s ring mismatches after the end", name);
}

// One-shot: ends by itself after len samples, then silence.
static void test_oneshot(const char *name, k64_stream_t *s, const s16 *ref) {
  k64_printf("[37_stream] %s: %s %u samples, one-shot\n", name, s->fmt ? "VADPCM" : "PCM16", s->len);
  ring_bad = 0;
  k64_stream_play(s, &mixer.v[0], out_rate, 8000, 0);
  meter_t m = { 0 };
  u32 t, ended = 0;
  for (t = 0; t < 80; t++) {
    s16 *buf = wait_tick(s, ref);
    if (!k64_stream_playing(s)) { ended = t; k64_audio_submit(buf); break; }
    if (t >= 2) meter_add(&m, buf);
    k64_audio_submit(buf);
  }
  // 10001 source samples at 22050 -> ~374.8 per tick of 544 frames: ~26.7 ticks
  u32 want = (u32)((u64)s->len * out_rate / s->rate / FRAMES);
  CHECK(ended + 3 >= want && ended <= want + 3, "%s ended after %u ticks, want ~%u", name, ended, want);
  CHECK(m.peak_r > 2000, "%s too quiet: %u", name, m.peak_r);
  check_pitch(name, &m);
  s16 *buf = wait_tick(s, ref);
  CHECK(tick_peak(buf) == 0, "%s audible after the end", name);
  k64_audio_submit(buf);
  CHECK(!ring_bad && k64_stream_position(s) >= s->len, "%s ring %u pos %u", name, ring_bad, k64_stream_position(s));
  k64_printf("[37_stream] %s: ended tick %u (want ~%u) peak %u crossings %u\n", name, ended, want, m.peak_r, m.cross);
}

int main(void) {
  k64_audio_init(RATE, FRAMES);
  out_rate = k64_audio_rate();

  CHECK(k64_stream_open_rom(&st_pcm, (u32)(uintptr_t)tone_pcm), "open tone_pcm");
  CHECK(k64_stream_open_rom(&st_adpcm, (u32)(uintptr_t)tone_adpcm), "open tone_adpcm");
  CHECK(k64_stream_open(&st_short_a, "short.k64s"), "open short.k64s from the ROM file system");
  CHECK(k64_stream_open_rom(&st_short_p, (u32)(uintptr_t)short_pcm), "open short_pcm");
  CHECK(!k64_stream_open(&st_pcm, "nothing.k64s") && !k64_stream_open_rom(&st_short_p, (u32)(uintptr_t)tone_pcm + 2),
        "bad open accepted");
  CHECK(k64_stream_open_rom(&st_pcm, (u32)(uintptr_t)tone_pcm), "reopen tone_pcm");
  if (fails) goto done;

  s16 *ref_pcm = build_ref(&st_pcm), *ref_adpcm = build_ref(&st_adpcm);
  // the lossless pass (format 2, the baker's default) against the same stream baked plain (format 1)
  CHECK(k64_stream_open_rom(&st_adpcm_raw, (u32)(uintptr_t)tone_adpcm_raw) && st_adpcm_raw.fmt == 1, "open tone_adpcm_raw");
  CHECK(st_adpcm.comp && !st_adpcm_raw.comp, "format flags: compressed %u plain %u", st_adpcm.comp, st_adpcm_raw.comp);
  {
    s16 *ref_raw = build_ref(&st_adpcm_raw);
    u32 diff = 0;
    for (u32 i = 0; i < st_pcm.plen; i++) diff += ref_raw[i] != ref_adpcm[i];
    k64_printf("[37_stream] compressed vs plain VADPCM: %u samples differ\n", diff);
    CHECK(!diff, "compressed stream decodes differently (%u samples)", diff);
  }
  // the codec: VADPCM against the PCM source
  u32 worst = 0;
  for (u32 i = 0; i < st_pcm.plen; i++) {
    s32 d = ref_pcm[i] - ref_adpcm[i];
    u32 a = d < 0 ? -d : d;
    if (a > worst) worst = a;
  }
  k64_printf("[37_stream] VADPCM vs PCM source: worst error %u\n", worst);
  CHECK(worst < 1500, "VADPCM error %u", worst);

  test_looped("pcm_loop", &st_pcm, ref_pcm, false);
  test_looped("adpcm_loop", &st_adpcm, ref_adpcm, true);
  test_oneshot("adpcm_once_romfs", &st_short_a, build_ref(&st_short_a));
  test_oneshot("pcm_once", &st_short_p, build_ref(&st_short_p));
done:
  k64_printf("[37_stream] self-test %s (%u failures)\n", fails ? "FAIL" : "PASS", fails);
  for (;;) {}
}
