// kestrel64-sdk — tracker module player on the voice mixer (docs/TRACKER.md).
//
// Plays .k64t modules baked from Impulse Tracker files (tools/k64mod.py, CMake TRACKERS
// keyword). The CPU is only the sequencer: ticks, patterns, effects, envelopes and note
// actions run once per module tick (2.5 / tempo seconds, 20 ms at tempo 125), triggered from
// inside k64_mixer_build_ex before the 128-frame block in which the tick falls. All the
// per-sample work (resampling, volume, panning, summing) is the mixer's, RSP or CPU
// (docs/AUDIO.md): the player only starts voices and moves their step and volume ramps.
//
// The module's channels are virtual: a channel's note owns a mixer voice, a new note takes a
// free one (or the quietest / oldest of the player's range). With the default NNA (cut) the
// old note fades out over 64 frames (no click); with instruments the NNA continue / off /
// fade and duplicate checks keep it sounding on a background voice.
#pragma once
#include "audio.h"

#define K64_TRACKER_CHANNELS 64

typedef struct {
  u8 active;                            // voice in use (attached to a channel or background)
  u8 chan;                              // channel it came from
  u8 attached;                          // the channel still drives it
  u8 keyoff, dying, fresh;                    // key off given; fast fade out (note cut)
  u8 sus;                               // sustain loop active (data = the sample's sustain copy)
  u8 note, sample;                      // note played, sample number (1-based)
  u16 inst;                             // instrument number (1-based), 0 = none
  const u8 *smp, *ins;                  // sample record, instrument (blob) of the note
  float fade;                           // fade-out, 1 .. 0
  float vol, pan;                       // base volume 0..64 and pan 0..64 (copied from the channel)
  float freq;                           // Hz of the sample's rate (before the pitch envelope)
  u16 vpos, ppos, tpos;                 // volume / pan / pitch envelope tick positions
  u32 age;
} k64_tracker_voice_t;

typedef struct {
  u8 note, inst, smp;                   // last note / instrument / sample number of the channel
  u8 vol, pan, cvol;                    // note volume 0..64, pan 0..64, channel volume 0..64
  u8 mute, surround;
  float pitch;                          // linear: octaves relative to C-5 of the sample; else period
  float target;                         // tone portamento target (same unit)
  u8 vox;                               // voice index + 1 (0 = none)
  u8 m_d, m_e, m_g, m_h, m_hs, m_j, m_o, m_q, m_r, m_rs, m_p, m_n, m_s, m_t, m_i; // effect memories
  u8 vib_pos, trem_pos, pbrello_pos, vib_wave, trem_wave;
  u8 vib_depth_vol;                     // vibrato depth set by the volume column
  u8 hi_off;                            // high sample offset (SAx)
  u8 delay, d_note, d_ins, d_vol;       // note delay: ticks left and the pending cell
  u8 retrig_cnt, tremor_cnt, loop_row, loop_cnt;
  const u8 *lsmp;                       // last started note (retrigger after the voice ended)
  u16 lsmpn, linst;
  u8 lnote;
  u8 cmd, par;                          // effect of this row
  u8 volcol;
  u8 porta_dirty;
  float vib, trem;                      // vibrato (pitch) and tremolo (volume) offsets of this tick
  u8 cutcnt;
  u8 pad;
} k64_tracker_chan_t;

// Decoder of one VADPCM note (modules baked with `k64mod.py bake --adpcm`): the mixer's
// decoder block (~8.5 KB) and the sample's descriptor. The player takes one per ADPCM note.
typedef struct K64_ALIGN(16) {
  k64_adpcm_voice_t d;
  k64_adpcm_t a;
  u32 list;                             // list (k64_tracker_build call) it was last used in
} k64_tracker_dec_t;

typedef struct {
  k64_mixer_t *mixer;
  const u8 *mod;
  k64_tracker_dec_t *dec;               // decoder pool (k64_tracker_adpcm), NULL: PCM modules only
  u32 ndec, list;
  u32 first, nvoices, rate;
  bool playing, loop;
  // blob
  u16 flags, norders, ninst, nsamples, npatterns;
  const u8 *orders;
  // song state
  u8 speed, tempo, gv, mv, sep;
  u8 order, nextorder;
  u16 row, nextrow, rows;
  const u8 *pat;                        // start of the current pattern's rows
  const u8 *cur;                        // read position (row `row` when tick = 0 processing)
  u16 curr;                             // row `cur` points at
  u8 tick, brk_set, jump_set, pdelay, fdelay, started;
  u8 nfx, fx[K64_TRACKER_CHANNELS];     // channels of the current row's cells, ascending (the only ones with effect state)
  float tick_frames, frames_left;
  float gain;                           // output scale (1 = the module's own mixing volume)
  u32 age;
  float ramp;                           // volume ramp frames (a tick)
  k64_tracker_chan_t ch[K64_TRACKER_CHANNELS];
  k64_tracker_voice_t vox[K64_MIXER_VOICES];
  struct { u32 ticks, rows, notes, steals, loops, nodec; } stats;
} k64_tracker_t;

// Voices first .. first + nvoices - 1 of `m` belong to the player. `rate` = output rate
// (k64_audio_rate()).
void k64_tracker_init(k64_tracker_t *t, k64_mixer_t *m, u32 first, u32 nvoices, u32 rate);
// Decoders for the VADPCM samples of a module (the blob's samples with `adpcm`): `n` entries,
// at least the player's voices plus a few spare (a decoder that played in a list cannot be
// restarted in the same list, so a voice that ends and is reused within one list takes
// another). `dec` must stay valid; 16-byte aligned (heap or static). A note finding none
// free is dropped (stats.nodec). Not needed for PCM modules.
void k64_tracker_adpcm(k64_tracker_t *t, k64_tracker_dec_t *dec, u32 n);
// Starts a .k64t module (resident, 4-byte aligned) from order 0. It loops at the end.
// False if the blob is not a module.
bool k64_tracker_play(k64_tracker_t *t, const void *blob);
// Same, starting at order position `order` (a song section that starts mid-module).
bool k64_tracker_play_at(k64_tracker_t *t, const void *blob, u32 order);
// Stops reading patterns and cuts every voice (short fade).
void k64_tracker_stop(k64_tracker_t *t);
// Output scale on top of the module's mixing volume (default 1.0).
void k64_tracker_gain(k64_tracker_t *t, float gain);
// Whether the module loops at its end (default true); false: playing becomes false there.
void k64_tracker_loop(k64_tracker_t *t, bool loop);

// Mixer tick (k64_mixer_tick_fn): runs the module ticks due at this block.
void k64_tracker_tick(void *t, u32 frame, u32 n);
// k64_mixer_build_ex with the player's tick.
K64_INLINE u32 k64_tracker_build(k64_tracker_t *t, k64_mixrec_t *recs, u32 cap, s16 *out, u32 frames) {
  return k64_mixer_build_ex(t->mixer, recs, cap, out, frames, k64_tracker_tick, t);
}
