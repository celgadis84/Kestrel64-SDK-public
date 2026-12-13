# 27 — Transfer Pak

Transfer Pak: Game Boy cartridges on all four ports (k64/tpak.h). Expects the synthetic carts from mkgbrom.py (port 1 MBC1, 2 MBC3+RTC, 3 MBC5, 4 MBC2). Self-test: header decode, ROM reads across bank edges (incl. the MBC1 0x20 bank banks), RAM write/read in every RAM bank, MBC2 4-bit RAM, MBC3 clock set/latch/read.

## Build and run

`ninja -C build` builds `build/demos/27_tpak/27_tpak.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
