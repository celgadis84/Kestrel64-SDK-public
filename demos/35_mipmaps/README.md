# 35 — Mipmapped texture on a receding floor

mipmapped texture on a receding floor. The checker is baked with `k64bake tex --mips` (32x32 RGBA16 + 5 halved levels); k64_rdp_load_tex puts every level in TMEM, the RDP samples them trilinearly (2-cycle, TEX_LOD) and kgfx passes the level count into the triangle command (K64_KGFX_LEVELS). A switches to level 0 only (1-cycle bilinear) to compare: the far floor shimmers and turns to noise without mips. The demo also switches by itself every 64 frames so a headless run logs both.

## Build and run

`ninja -C build` builds `build/demos/35_mipmaps/35_mipmaps.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
