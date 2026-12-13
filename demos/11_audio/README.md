# 11 — Audio

audio: a few voices (looped waveforms at several pitches, a one-shot drum, and two VADPCM samples: a plucked string one-shot and a looped organ, decoded by the kgfx ADPCM overlay) mixed by the kgfx AUDIO overlay on the RSP into AI buffers. Every buffer is mixed a second time by the CPU reference (k64_mixer_run_cpu) and compared sample for sample; the screen shows the result, the RSP/CPU mixing times and a scope of the last buffer. The AUDIO command shares its kgfx list with a spinning cube drawn after it (the overlay slot goes back to VTX).

## Build and run

`ninja -C build` builds `build/demos/11_audio/11_audio.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
