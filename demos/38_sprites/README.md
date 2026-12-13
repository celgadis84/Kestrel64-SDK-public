# 38 — 2D sprites with transform

2D sprites with transform (k64/sprite.h): X/Y flip, scale, rotation around a pivot, spritesheet frames, tint / alpha / additive modes, textures bigger than TMEM (drawn in chunks). All art is procedural. Self-test: a fixed scene is drawn first and pixels at known positions are compared (flips, scale, 90 and 45 degree rotation, chunked big texture, sub-rectangle, blend / tint / additive); then the demo animates the same sprites forever.

## Build and run

`ninja -C build` builds `build/demos/38_sprites/38_sprites.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
