// Music of the 1xx showcase demos: original looping songs (demos/common/music/make_music.py ->
// .mid, baked by the MUSIC keyword) played by the k64 sequencer on the mixer voices above the
// demo's effects. The instruments are synthesized at boot (no sample data in the ROM):
//
//   program 0 square lead   1 saw bass   2 pad   3 marimba   4 electric piano
//           5 saw lead      6 saw pluck (arpeggios)
//   drums (channel 10): 36 kick, 38 snare, 42 closed hat, 46 open hat, 39 clap
//
//   scm_init(&mixer, first_voice, nvoices, k64_audio_rate());   // after the demo's self-test
//   scm_play(song);
//   loop: scm_build(recs, MAXREC, abuf, FRAMES, sc.music);       // instead of k64_mixer_build
#pragma once
#include <k64/k64.h>

extern k64_music_t scm;

void scm_init(k64_mixer_t *m, u32 first, u32 nvoices, u32 rate);
void scm_play(const void *song);
// Mixes one buffer with the song running; level 0 off, 1 low, 2 high (the showcase menu).
u32 scm_build(k64_mixrec_t *recs, u32 cap, s16 *out, u32 frames, u8 level);
