# 14 — Cartridge save memory

cartridge save memory: a boot counter that survives power-off, plus a read-back check of unaligned writes across block edges. Built four times (EEPROM 16K, SRAM 256K, SRAM 768K, FlashRAM).

## Build and run

`ninja -C build` builds `build/demos/14_save/14_save.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
