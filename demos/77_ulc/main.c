// Demo 77 — ULC music from ROM (k64/ulc.h): 16 s of procedural music (mkmusic.py) baked at
// 96 kbps (data/music.k64u, 188 KB; VADPCM would be ~775 KB), stereo, looped, played on mixer
// voices 0/1 and mixed by the CPU reference mixer into AI buffers. Self-test:
//   - after play the sample rings hash to the host decoder's value (tools/test/ulc_host.c on the
//     same file: the fixed-point decoder is bit-exact between host and console);
//   - ~20 s of play through the loop: no underruns, output not silent, both channels;
//   - CPU cost of the decoder (us per block of 2048 stereo samples, % of real time);
//   - loop off: the music ends by itself;
//   - RSP transforms (k64_ulc_rsp, ucode kulc): rings hash to the host's RSP model
//     (ulc_host --rsp), 5 s without underruns, cost per block; the SH_BLOCKS blocks decoded
//     after that fill (pipeline, windowing on the RSP) hash to the host model's stream hash.
#include <k64/k64.h>

#define RATE    32000
#define FRAMES  544
#define MAXREC  256
#define HOST_RING_HASH 0x772d9e33u      // ulc_host data/music.k64u
#define HOST_RSP_HASH  0x2ead2f22u      // ulc_host data/music.k64u --rsp
#define HOST_RSP_STREAM 0x3729784bu     // ulc_host data/music.k64u --rsp: stream hash
#define SH_BLOCKS 96                    // blocks in it (5 s decode ~108)

static u32 fails;
#define CHECK(c, ...)                           \
  do {                                          \
    if (!(c)) {                                 \
      fails++;                                  \
      k64_printf("[77_ulc] FAIL " __VA_ARGS__); \
      k64_printf("\n");                         \
    }                                           \
  } while (0)

extern const u8 music[];

static k64_mixer_t mixer;
static k64_mixrec_t recs[MAXREC] K64_ALIGN(16);
static k64_ulc_t mus;
static u8 rsp_mem[K64_ULC_RSP_BYTES] K64_ALIGN(16);
static u64 dec_ticks, all_ticks, max_ticks;
static u32 sh_on, sh_h, sh_wr, sh_n;   // stream hash of the blocks written since sh_wr

// Hashes the blocks the rings got since the last call (each well before it is overwritten).
static void stream_hash(void) {
  while (sh_on && sh_n < SH_BLOCKS && mus.wr - sh_wr >= mus.n) {
    u32 o = sh_wr & (K64_ULC_RING - 1);
    for (u32 c = 0; c < mus.nch; c++)
      for (u32 i = 0; i < mus.n; i++) { sh_h ^= (u16)mus.ring[c][o + i]; sh_h *= 16777619u; }
    sh_wr += mus.n; sh_n++;
  }
}

static s16 *tick(void) {
  s16 *buf = k64_audio_next();
  if (!buf) return NULL;
  u32 before = mus.decoded;
  u64 t0 = k64_time();
  k64_ulc_update(&mus);
  u64 dt = k64_time() - t0; all_ticks += dt; if (dt > max_ticks) max_ticks = dt;
  if (mus.decoded != before) dec_ticks += dt;
  stream_hash();
  k64_mixer_build(&mixer, recs, MAXREC, buf, FRAMES);
  k64_mixer_run_cpu(recs);
  return buf;
}

int main(void) {
  k64_audio_init(RATE, FRAMES);
  u32 out_rate = k64_audio_rate();

  CHECK(k64_ulc_open_rom(&mus, (u32)(uintptr_t)music), "open music");
  CHECK(!k64_ulc_open_rom(&mus, (u32)(uintptr_t)music + 2), "bad open accepted");
  CHECK(k64_ulc_open_rom(&mus, (u32)(uintptr_t)music), "reopen music");
  if (fails) goto done;
  k64_printf("[77_ulc] %u Hz %s, %u blocks of %u, max block %u B, loop block %u\n", mus.rate,
             mus.nch == 2 ? "stereo" : "mono", mus.nblocks, mus.n, mus.maxblock, mus.loop_block);

  u64 t0 = k64_time();
  k64_ulc_play(&mus, &mixer.v[0], &mixer.v[1], out_rate, 24000, 0);
  u64 tplay = k64_time() - t0;
  u32 h = 2166136261u;
  for (u32 c = 0; c < mus.nch; c++)
    for (u32 i = 0; i < K64_ULC_RING; i++) { h ^= (u16)mus.ring[c][i]; h *= 16777619u; }
  k64_printf("[77_ulc] play: %u blocks in %u us, ring hash %08x (host %08x)\n", mus.decoded,
             (u32)k64_ticks_to_us(tplay), h, HOST_RING_HASH);
  CHECK(h == HOST_RING_HASH, "ring hash %08x, host %08x", h, HOST_RING_HASH);

  // ~20 s: through the loop point (16 s)
  u32 blocks0 = mus.decoded, peak_l = 0, peak_r = 0;
  dec_ticks = 0;
  u32 ticks = 20 * out_rate / FRAMES;
  for (u32 t = 0; t < ticks; t++) {
    s16 *b;
    while (!(b = tick())) {}
    for (u32 i = 0; i < FRAMES; i++) {
      s16 l = b[i * 2], r = b[i * 2 + 1];
      u32 al = l < 0 ? -l : l, ar = r < 0 ? -r : r;
      if (al > peak_l) peak_l = al;
      if (ar > peak_r) peak_r = ar;
    }
  }
  u32 nb = mus.decoded - blocks0;
  u32 us = nb ? (u32)(k64_ticks_to_us(dec_ticks) / nb) : 0;
  u32 block_us = (u32)((u64)mus.n * 1000000u / mus.rate);
  k64_printf("[77_ulc] 20 s: %u blocks, decode %u us/block (%u.%u%% CPU), position %u, underruns %u, peak %u/%u\n",
             nb, us, us * 100 / block_us, us * 1000 / block_us % 10, k64_ulc_position(&mus),
             k64_ulc_underruns(&mus), peak_l, peak_r);
  CHECK(k64_ulc_underruns(&mus) == 0, "underruns %u", k64_ulc_underruns(&mus));
  CHECK(peak_l > 2000 && peak_r > 2000, "silent output %u/%u", peak_l, peak_r);
  CHECK(k64_ulc_position(&mus) > mus.len, "did not loop: position %u of %u", k64_ulc_position(&mus), mus.len);
  CHECK(k64_ulc_playing(&mus), "stopped while looping");

  // loop off: ends by itself within one pass
  k64_ulc_loop(&mus, false);
  u32 t;
  for (t = 0; t < 20 * out_rate / FRAMES && k64_ulc_playing(&mus); t++) while (!tick()) {}
  k64_printf("[77_ulc] loop off: ended after %u ticks\n", t);
  CHECK(!k64_ulc_playing(&mus), "loop off: still playing");

  // RSP transforms (k64_ulc_rsp): rings hash to the host's RSP model, then 5 s of play
  CHECK(k64_ulc_open_rom(&mus, (u32)(uintptr_t)music), "reopen music (rsp)");
  k64_ulc_rsp(&mus, rsp_mem);
  t0 = k64_time();
  k64_ulc_play(&mus, &mixer.v[0], &mixer.v[1], out_rate, 24000, 0);
  tplay = k64_time() - t0;
  h = 2166136261u;
  for (u32 c = 0; c < mus.nch; c++)
    for (u32 i = 0; i < K64_ULC_RING; i++) { h ^= (u16)mus.ring[c][i]; h *= 16777619u; }
  k64_printf("[77_ulc] rsp play: %u blocks in %u us, ring hash %08x (host model %08x)\n", mus.decoded,
             (u32)k64_ticks_to_us(tplay), h, HOST_RSP_HASH);
  CHECK(h == HOST_RSP_HASH, "rsp ring hash %08x, host model %08x", h, HOST_RSP_HASH);
  blocks0 = mus.decoded; all_ticks = max_ticks = 0;
  sh_h = 2166136261u; sh_wr = mus.wr; sh_n = 0; sh_on = 1;
  dec_ticks = 0;
  for (t = 0; t < 5 * out_rate / FRAMES; t++) while (!tick()) {}
  nb = mus.decoded - blocks0;
  us = nb ? (u32)(k64_ticks_to_us(dec_ticks) / nb) : 0;
  k64_printf("[77_ulc] all %u us/block (every decode call) max %u us\n", nb ? (u32)(k64_ticks_to_us(all_ticks) / nb) : 0, (u32)k64_ticks_to_us(max_ticks));
  k64_printf("[77_ulc] rsp 5 s: %u blocks, decode %u us/block (%u.%u%% CPU+RSP), underruns %u\n", nb, us,
             us * 100 / block_us, us * 1000 / block_us % 10, k64_ulc_underruns(&mus));
  CHECK(k64_ulc_underruns(&mus) == 0, "rsp underruns %u", k64_ulc_underruns(&mus));
  k64_printf("[77_ulc] rsp stream: %u blocks hash %08x (host model %08x)\n", sh_n, sh_h, HOST_RSP_STREAM);
  CHECK(sh_n == SH_BLOCKS && sh_h == HOST_RSP_STREAM, "rsp stream hash %08x (%u blocks), host model %08x",
        sh_h, sh_n, HOST_RSP_STREAM);
done:
  k64_printf("[77_ulc] self-test %s (%u failures)\n", fails ? "FAIL" : "PASS", fails);
  for (;;) {}
}
