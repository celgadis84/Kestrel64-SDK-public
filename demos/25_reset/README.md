# 25 — Reset button

reset button: counts resets in the NMI buffer (kept across a warm boot), background blue after power-on, green after a reset. Pressing reset turns the screen red and shows how long the pre-NMI warning lasted, until the NMI restarts the ROM.

## Build and run

`ninja -C build` builds `build/demos/25_reset/25_reset.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
