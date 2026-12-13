# 46 — Sprite batches

sprite batches: N bouncing sprites of one atlas, drawn either by the CPU (k64_2d_sprites) or by the RSP SPRITES overlay (k64_kgfx_sprites). A cycles RSP, CPU, RSP COPY, CPU COPY, RSP ROT, CPU ROT; the HUD shows the cost of each part of the frame. ROT (K64_SPR_ROT) spins every sprite: the CPU turns the corners, two triangles per sprite. COPY mode (K64_SPR_COPY) draws the sprites unscaled and not flipped in X, 4 pixels per RDP clock. The two paths emit the same RDP commands (see the sprites test of demo 04), so the picture does not change when switching: at start the demo draws the first frame both ways, in both modes, and compares the framebuffers (PASS / FAIL in the log).

## Build and run

`ninja -C build` builds `build/demos/46_sprites/46_sprites.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
