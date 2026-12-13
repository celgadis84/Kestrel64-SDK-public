# 65 — Planar reflections

planar reflections (k64/fx/mirror.h): the demo 53 scene (lit floor, spinning cube, bobbing sphere, emissive lamp cube) drawn a second time from the camera mirrored in the floor plane into a small image, then laid on the floor as a translucent Fresnel layer (CPU triangles, a TMEM load per 32x32-texel screen tile, z-tested so the objects hide their own reflection).

Modes (A cycles, also every 192 frames): off, polished floor (160x120, f0 0.35), water tint (160x120, blue, f0 0.3), low res (80x60). HUD: RDP clocks of the reflection pass and of the layer, triangles. Frame-0 self-test: reflection matrix (involution, plane points fixed) and the layer's texture mapping (a gradient image laid on a screen-filling plane at alpha 1 must come back at every pixel within the bilinear step).

## Build and run

`ninja -C build` builds `build/demos/65_mirror/65_mirror.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
