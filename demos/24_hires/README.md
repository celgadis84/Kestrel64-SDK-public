# 24 — 640x480 interlaced

640x480 interlaced: per-field VI_ORIGIN from the vblank interrupt (no threads). Even rows red, odd rows blue: both fields must show, each on its own scanline set. A moving 1-pixel-high white line checks rows land where drawn. From frame 4 the thread module takes the interrupts: its handler must keep loading the per-field origin.

## Build and run

`ninja -C build` builds `build/demos/24_hires/24_hires.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
