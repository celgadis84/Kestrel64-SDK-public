# 01 — Boot, VI, double buffer, debug print

boot, VI, double buffer, CPU-drawn gradient + moving bar, debug print. Proves: IPL3 handoff, crt0, BSS, cache maintenance, VI timing, ISViewer.

## Build and run

`ninja -C build` builds `build/demos/01_hello/01_hello.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
