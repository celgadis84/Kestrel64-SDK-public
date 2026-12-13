# 37 — Audio streaming from ROM

audio streaming from ROM (k64/stream.h): procedural 441 Hz sines (mkwav.py), baked as PCM16 and VADPCM streams, played through the PI-DMA ring on mixer voice 0 and mixed by the CPU reference mixer into AI buffers. Self-test: - every tick the ring is compared sample for sample with the decoded source (PCM from a direct PI read, VADPCM from one-shot k64_adpcm_decode), through loop wraps and the end; - the mixed output is not silent and has the right pitch (positive-going zero crossings of a 441 Hz tone resampled 22050 -> AI rate), no underruns; - pause (silent, position kept), resume, pan/volume, loop off (the stream ends by itself), a one-shot ending in silence, and opening from the ROM file system.

## Build and run

`ninja -C build` builds `build/demos/37_stream/37_stream.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
