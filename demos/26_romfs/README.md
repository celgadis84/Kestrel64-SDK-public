# 26 — ROM file system

ROM file system (k64/romfs.h): the data/ tree is packed by tools/k64fs.py (*.txt compressed). Self-test: lookups, listing, reads at every RAM/ROM alignment and odd lengths, seeks, packed loads.

## Build and run

`ninja -C build` builds `build/demos/26_romfs/26_romfs.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
