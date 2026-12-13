# 31 — `k64_mem_fill`: RDRAM fill

k64_mem_fill: RDRAM fill through the MI repeat mode (k64/mem.h). Self-test: fills at every start/end alignment 0..15 around a sentinel buffer, through the cache and from RDRAM (uncached view), and checks the bytes outside are untouched. Then times a 320x240x16bpp clear against memset.

## Build and run

`ninja -C build` builds `build/demos/31_memfill/31_memfill.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
