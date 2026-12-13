# 18 — Opt-in threads

opt-in threads (k64/thread.h, docs/SCHEDULER.md): self-test of the libultra semantics that code written for them relies on, then a frame loop with a VI-woken thread.

## Build and run

`ninja -C build` builds `build/demos/18_threads/18_threads.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
