# 43 — Audio streams, round two

audio streams, round two (k64/stream.h): stereo streams, seek points, preload mode and RSP-decoded VADPCM. Procedural sines (mkwav.py), baked as PCM16 / VADPCM streams. Headless self-test, CPU mixer into AI buffers: - stereo: two channel rings == their decoded sources every tick (loop wraps), the two mixer voices keep identical positions, the left output carries the 441 Hz channel only and the right output the 735 Hz channel only, no underruns; - (later steps add seek, preload and the CPU/RSP decoder checks)

## Build and run

`ninja -C build` builds `build/demos/43_audio/43_audio.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
