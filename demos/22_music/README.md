# 22 — Music

music: a MIDI song (make_music.py -> song.mid, baked to .k64q by the MUSIC asset keyword) played by the k64 music sequencer on 12 mixer voices: lead and bass (looped VADPCM), pad (looped s16, sustain pedal, expression swell), drums on channel 10 (VADPCM one-shots); pitch bend, pan, a tempo change and a loop.

Self-test first (no audio): the sequencer runs ~20 s of song through k64_mixer_build_ex and the note count after every 128-frame block is checked against note times computed here from the .k64q (tempo map + loop) — notes start on the first block at or after their time. Then it plays: every buffer is mixed on the RSP and again on the CPU and compared sample for sample (as demo 11); the screen shows the voices, the song position and the stats.

## Build and run

`ninja -C build` builds `build/demos/22_music/22_music.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
