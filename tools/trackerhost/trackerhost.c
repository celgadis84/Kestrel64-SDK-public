// kestrel64-sdk — host build of the tracker player (docs/TRACKER.md).
//
// Links the real src/audio/tracker.c and src/audio/mixer.c (CPU path) against a host arena
// (K64_HOST in hw.h) and renders a .k64t module to a WAV with quality metrics:
//   trackerhost in.k64t out.wav [--rate N] [--maxsec N] [--loops N] [--chan] [--start ORDER]
// --start: play from that order position (a song section) and end the render where the song flow
// re-enters an order already played (a Bxx jump back or the wrap at the end): prints
// "loopstart F" = frame where that order was first entered (the stream's loop point).
// Metrics: duration, peak / clipped frames, RMS, NaN-free by construction (integer mixer),
// longest silence inside the song, voices in use, and with --chan the RMS of every channel
// played alone (a channel that never sounds shows 0).
// Exit status 1 when a check fails (clipping, silent song, runaway length).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <k64/k64.h>
#include <k64/tracker.h>

unsigned char *k64_host_arena;
#define ARENA_SIZE (96u << 20)

__attribute__((noreturn)) void k64_panic(const char *fmt, ...) {
  fprintf(stderr, "panic: %s\n", fmt);
  exit(2);
}
void k64_dcache_writeback(const void *p, u32 len) { (void)p; (void)len; }
void k64_dcache_invalidate(void *p, u32 len) { (void)p; (void)len; }
void k64_kgfx_overflow(void) {}

static u32 be32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }

static void swap16(u8 *p, u32 samples) {
  for (u32 i = 0; i < samples; i++) { u8 t = p[2 * i]; p[2 * i] = p[2 * i + 1]; p[2 * i + 1] = t; }
}

static void put32(FILE *f, u32 v) { fwrite(&v, 4, 1, f); }
static void put16(FILE *f, u32 v) { fwrite(&v, 2, 1, f); }

typedef struct {
  double dur, rms, rms_l, rms_r, longest_sil;
  u32 peak, clipped;
  u32 max_voices;
  u64 frames;
  u32 stolen;
  float cpu_ms_tick;         // CPU time of the sequencer per module tick (host, only a ratio)
} stats_t;

static k64_mixer_t mixer;
static k64_tracker_t trk;
static int g_start = -1;             // --start: section render with revisit loop detection
static long long g_loopstart = -1;

// renders the module (blob at `mod`); `only` >= 0 plays that channel alone. Writes s16 LE
// stereo to `wav` (NULL: none).
static int render(u8 *mod, u32 rate, double maxsec, int loops, int only, FILE *wav, stats_t *st) {
  memset(&mixer, 0, sizeof mixer);
  memset(st, 0, sizeof *st);
  k64_tracker_init(&trk, &mixer, 0, K64_MIXER_VOICES, rate);
  k64_tracker_loop(&trk, loops > 0);
  if (!k64_tracker_play_at(&trk, mod, g_start > 0 ? (u32)g_start : 0)) { fprintf(stderr, "not a K6T1 module (or bad --start)\n"); return -1; }
  long long entry[256];
  for (int i = 0; i < 256; i++) entry[i] = -1;
  int lastord = trk.order;
  entry[lastord] = 0;
  if (only >= 0)
    for (int i = 0; i < K64_TRACKER_CHANNELS; i++) trk.ch[i].mute = i != only;
  enum { CAP = 4096 };
  const u32 FR = g_start >= 0 ? 16 : 512;   // section render: order changes located to the frame
  s16 *out = (s16 *)(k64_host_arena + (80u << 20));
  k64_mixrec_t *recs = (k64_mixrec_t *)(k64_host_arena + (88u << 20));
  double sum = 0, sum_l = 0, sum_r = 0;
  u64 total = 0, sil = 0, longest = 0, started = 0;
  u32 tail = 0, loopsdone = 0, lastloops = 0;
  (void)lastloops;
  while (total < (u64)(maxsec * rate)) {
    u32 nr = k64_tracker_build(&trk, recs, CAP, out, FR);
    if (nr > CAP) { fprintf(stderr, "record cap overflow (%u)\n", nr); return -1; }
    k64_mixer_run_cpu(recs);
    u32 nw = FR;
    int revisit = 0;
    if (g_start >= 0 && trk.order != lastord) {
      // the order changed at a row start (tick 0) inside this chunk: tick_frames - frames_left frames ago
      double since = trk.tick_frames - trk.frames_left;
      long long chg = (long long)total + FR - (long long)(since + 0.5);
      if (chg < (long long)total) chg = (long long)total;
      if (entry[trk.order] >= 0) { revisit = 1; nw = (u32)(chg - (long long)total); g_loopstart = entry[trk.order]; trk.stats.loops = 1; }   // one pass (a wrap at the end already counted it)
      else entry[trk.order] = chg;
      lastord = trk.order;
    }
    u32 act = 0;
    for (u32 i = 0; i < K64_MIXER_VOICES; i++) act += mixer.v[i].on;
    if (act > st->max_voices) st->max_voices = act;
    for (u32 i = 0; i < nw; i++) {
      s32 l = out[2 * i], r = out[2 * i + 1];
      u32 a = (u32)(l < 0 ? -l : l), b = (u32)(r < 0 ? -r : r);
      if (a > st->peak) st->peak = a;
      if (b > st->peak) st->peak = b;
      if (a >= 32767 || b >= 32767) st->clipped++;
      sum += (double)l * l + (double)r * r;
      sum_l += (double)l * l;
      sum_r += (double)r * r;
      if (a < 8 && b < 8) { if (started) sil++; } else { started = 1; if (sil > longest) longest = sil; sil = 0; }
    }
    total += nw;
    if (wav) fwrite(out, 4, nw, wav);
    if (revisit) break;
    if (trk.stats.loops > loopsdone) loopsdone = trk.stats.loops;
    if ((int)loopsdone >= loops && loops > 0) trk.playing = false, loops = 0;
    if (!trk.playing) {
      if (++tail * FR > rate * 3u) break;          // 3 s of release tail
    }
  }
  st->frames = total;
  st->dur = (double)total / rate;
  st->rms = sqrt(sum / (2.0 * (double)total));
  st->rms_l = sqrt(sum_l / (double)total);
  st->rms_r = sqrt(sum_r / (double)total);
  st->longest_sil = (double)longest / rate;
  st->stolen = trk.stats.steals;
  return 0;
}

int main(int argc, char **argv) {
  if (argc < 3) { fprintf(stderr, "usage: trackerhost in.k64t out.wav [--rate N] [--maxsec N] [--loops N] [--chan]\n"); return 2; }
  u32 rate = 32000;
  double maxsec = 900;
  int loops = 1, perchan = 0;
  for (int i = 3; i < argc; i++) {
    if (!strcmp(argv[i], "--rate") && i + 1 < argc) rate = (u32)atoi(argv[++i]);
    else if (!strcmp(argv[i], "--maxsec") && i + 1 < argc) maxsec = atof(argv[++i]);
    else if (!strcmp(argv[i], "--loops") && i + 1 < argc) loops = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--chan")) perchan = 1;
    else if (!strcmp(argv[i], "--start") && i + 1 < argc) g_start = atoi(argv[++i]);
  }
  k64_host_arena = calloc(1, ARENA_SIZE);
  FILE *f = fopen(argv[1], "rb");
  if (!f) { perror(argv[1]); return 2; }
  u8 *mod = k64_host_arena + 0x100000;
  size_t n = fread(mod, 1, 60u << 20, f);
  fclose(f);
  // the mixer reads s16 in host order: swap the sample data once (as the big-endian CPU has it)
  u32 ns = (mod[16] << 8) | mod[17];
  const u8 *srec = mod + be32(mod + 32);
  for (u32 i = 0; i < ns; i++, srec += 40) {
    u32 d = be32(srec), len = be32(srec + 4), alt = be32(srec + 36), alen = be32(srec + 20);
    if (d) swap16(mod + d, len + 1);
    if (alt) swap16(mod + alt, alen + 1);
  }
  stats_t st;
  FILE *w = fopen(argv[2], "wb");
  if (!w) { perror(argv[2]); return 2; }
  fwrite("RIFF", 1, 4, w); put32(w, 0); fwrite("WAVEfmt ", 1, 8, w);
  put32(w, 16); put16(w, 1); put16(w, 2); put32(w, rate); put32(w, rate * 4); put16(w, 4); put16(w, 16);
  fwrite("data", 1, 4, w); put32(w, 0);
  if (render(mod, rate, maxsec, loops, -1, w, &st)) return 2;
  u32 bytes = (u32)(st.frames * 4);
  fseek(w, 4, SEEK_SET); put32(w, 36 + bytes);
  fseek(w, 40, SEEK_SET); put32(w, bytes);
  fclose(w);
  int fail = 0;
  printf("module %s: %zu bytes, rate %u\n", argv[1], n, rate);
  printf("duration %.2f s (%llu frames), loops %u, rows %u, ticks %u, notes %u, voice steals %u, max voices %u\n",
         st.dur, (unsigned long long)st.frames, trk.stats.loops, trk.stats.rows, trk.stats.ticks,
         trk.stats.notes, st.stolen, st.max_voices);
  if (g_start >= 0) printf("section %d: loopstart %lld\n", g_start, g_loopstart);
  printf("peak %u (%.1f dBFS), clipped frames %u, RMS %.0f (L %.0f R %.0f), longest silence %.2f s\n",
         st.peak, 20 * log10((st.peak + 1) / 32768.0), st.clipped, st.rms, st.rms_l, st.rms_r, st.longest_sil);
  if (st.clipped) { printf("CHECK clip: FAIL\n"); fail = 1; } else printf("CHECK clip: ok\n");
  if (st.rms < 50) { printf("CHECK level: FAIL (silent)\n"); fail = 1; } else printf("CHECK level: ok\n");
  if (st.dur >= maxsec - 1) { printf("CHECK length: FAIL (hit --maxsec)\n"); fail = 1; } else printf("CHECK length: ok\n");
  if (st.longest_sil > 4.0) { printf("CHECK silence: FAIL (>4 s)\n"); fail = 1; } else printf("CHECK silence: ok\n");
  if (perchan) {
    u32 nch = (mod[20] << 8) | mod[21];
    printf("per channel RMS (alone):\n");
    for (u32 c = 0; c < nch; c++) {
      stats_t cs;
      render(mod, rate, maxsec, loops, (int)c, NULL, &cs);
      printf("  ch %2u: rms %7.1f peak %5u%s\n", c + 1, cs.rms, cs.peak, cs.rms < 1 ? "  (silent)" : "");
    }
  }
  return fail;
}
