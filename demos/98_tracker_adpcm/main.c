// Demo 98 — the tracker module of demo 97 baked with VADPCM samples (k64mod.py bake --adpcm) and decoded by the kgfx ADPCM overlay: a synthetic Impulse Tracker module (synth.it, written by
// tools/k64mod_synth.py: sine / click samples, one pattern per effect — pitch, volume slide,
// tone portamento, vibrato, arpeggio, retrigger, note cut / delay, pan, channel / global
// volume, volume envelope, NNA continue, sustain loop + key off, pattern break, speed change)
// baked to .k64t by the TRACKERS asset keyword and played by the k64 tracker player
// (docs/TRACKER.md). The CPU only sequences (patterns, effects, envelopes, note actions); the
// mixing is the voice mixer's, on the RSP. Every buffer is also mixed on the CPU from the same
// records and compared sample for sample; the screen shows the song position, the voices and
// the cost of the sequencer (build), the RSP mix and the CPU mix.
#include <k64/k64.h>
#include <k64/tracker.h>

#define RATE   32000
#define FRAMES 512
#define MAXREC 1024

extern const u8 song[];

static k64_mixer_t mixer;
static k64_tracker_t trk;
static k64_tracker_dec_t decs[K64_MIXER_VOICES + 4];
static k64_mixrec_t recs[MAXREC] K64_ALIGN(16);
static s16 rsp_out[FRAMES * 2] K64_ALIGN(16);
static u64 list_buf[16] K64_ALIGN(16);

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  k64_audio_init(RATE, FRAMES);
  u32 rate = k64_audio_rate();
  k64_tracker_init(&trk, &mixer, 0, K64_MIXER_VOICES, rate);
  k64_tracker_adpcm(&trk, decs, K64_ARRAY_LEN(decs));
  K64_ASSERT(k64_tracker_play(&trk, song));

  u32 ok = 0, bad = 0, nrec = 0, rsp_us = 0, cpu_us = 0, build_us = 0, bufs = 0;
  for (u32 frame = 0;; frame++) {
    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, NULL);
    k64_rdp_clear(k64_rgba16(12, 10, 28, 255) * 0x10001u, false);

    s16 *buf = k64_audio_next();
    if (buf) {
      u32 t0 = k64_count();
      nrec = k64_tracker_build(&trk, recs, MAXREC, buf, FRAMES);
      build_us = K64_US(k64_count() - t0);
      k64_kgfx_list_t l;
      k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
      k64_kgfx_audio(&l, recs);
      k64_kgfx_end(&l);
      t0 = k64_count();
      k64_kgfx_run(&l);
      u32 st = k64_kgfx_wait();
      rsp_us = K64_US(k64_count() - t0);
      if (st) k64_printf("[98] kgfx status %x\n", st);
      k64_dcache_invalidate(buf, FRAMES * 4);
      for (u32 i = 0; i < FRAMES * 2; i++) rsp_out[i] = buf[i];
      t0 = k64_count();
      k64_mixer_run_cpu(recs);
      cpu_us = K64_US(k64_count() - t0);
      u32 diff = 0, first = 0;
      for (u32 i = 0; i < FRAMES * 2; i++)
        if (rsp_out[i] != buf[i] && diff++ == 0) first = i;
      if (diff) {
        bad++;
        k64_printf("[98] buffer %u MISMATCH %u samples, first %u: rsp %d cpu %d\n", bufs, diff, first,
                   rsp_out[first], buf[first]);
      } else ok++;
      k64_dcache_writeback(buf, sizeof rsp_out);
      k64_audio_submit(buf);
      bufs++;
    }

    // voices: one row each, bar = current volume (L + R)
    k64_rdp_set_other_modes(K64_OM_FILL);
    for (u32 i = 0; i < 12; i++) {
      const k64_tracker_voice_t *v = &trk.vox[i];
      const k64_voice_t *m = &mixer.v[i];
      u32 y = 52 + i * 12;
      if (!v->active || !m->on) {
        k64_text_printf(8, y, 0x606080FF, "%2u  -", i);
        continue;
      }
      k64_text_printf(8, y, 0xFFE040FF, "%2u ch%-2u %s", i + 0, v->chan + 1, v->attached ? "note" : "bg  ");
      u32 w = (u32)(m->vol_l + m->vol_r) / 256;
      k64_rdp_set_fill_color(k64_rgba16(255, 224, 64, 255) * 0x10001u);
      if (w) k64_rdp_fill_rect(120, y + 1, 120 + (w > 180 ? 180 : w), y + 7);
    }
    k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  98 tracker adpcm  %u Hz", rate);
    k64_text_printf(8, 20, 0xC0C0C0FF, "order %2u row %2u speed %u tempo %u loops %u", trk.order, trk.row, trk.speed,
                    trk.tempo, trk.stats.loops);
    k64_text_printf(8, 32, 0xC0C0C0FF, "ticks %u rows %u notes %u steals %u nodec %u", trk.stats.ticks, trk.stats.rows,
                    trk.stats.notes, trk.stats.steals, trk.stats.nodec);
    k64_text_printf(8, 196, 0xFFE040FF, "us per %u frames: seq+build %3u rsp %4u cpu %5u", FRAMES, build_us, rsp_us,
                    cpu_us);
    k64_text_printf(8, 208, 0xFFE040FF, "recs %3u", nrec);
    k64_text_printf(8, 220, bad ? 0xFF4040FF : 0x40FF40FF, "rsp == cpu: %u ok  %u bad", ok, bad);
    k64_rdp_wait_idle();
    k64_display_show(fb);
    if ((frame & 63) == 63)
      k64_printf("[98] frame %u buffers %u ok %u bad %u order %u row %u notes %u steals %u build %u us rsp %u us "
                 "cpu %u us recs %u\n", frame, bufs, ok, bad, trk.order, trk.row, trk.stats.notes, trk.stats.steals,
                 build_us, rsp_us, cpu_us, nrec);
  }
}
