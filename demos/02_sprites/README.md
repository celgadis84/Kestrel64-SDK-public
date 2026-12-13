# 02 — 2D on the RDP

2D on the RDP: scrolling tiled background (1-cycle, CI4 + TLUT, wrap), N bouncing sprites in COPY mode (4 px/clk, alpha-compare), HUD text from an I4 font. Shows: RDP command stream, TMEM loads + residency cache, sync elision, baked textures.

## Build and run

`ninja -C build` builds `build/demos/02_sprites/02_sprites.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
