# 19 — Compressed assets

compressed assets: ROM-resident .k64z decoded in place while the PI DMA streams it (k64_unpack_rom), checked against a resident copy, timed against a plain PI read of the same raw size. Also the RAM-to-RAM decoder (k64_unpack) and the PI read queue (k64_piq).

## Build and run

`ninja -C build` builds `build/demos/19_pack/19_pack.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
