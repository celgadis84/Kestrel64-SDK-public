# 28 — Joybus devices

joybus devices: identify every channel, read the cartridge clock when there is one, show mouse motion when a mouse is plugged. Self-test: identification of the controller in port 1, k64_weekday; with a clock: read, set/read-back/restore, SRAM round trip; without one: the clock API answering "no clock" cleanly.

## Build and run

`ninja -C build` builds `build/demos/28_joybus/28_joybus.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
