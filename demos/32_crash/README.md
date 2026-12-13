# 32 — The crash screen

the crash screen. A: bad load (CPU exception), B: k64_panic, Z: K64_ASSERT, each a few calls deep so the backtrace has frames to show. With no button for three seconds it does the bad load by itself.

## Build and run

`ninja -C build` builds `build/demos/32_crash/32_crash.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
