# 06 — Kgfx lighting

kgfx lighting: a smooth sphere and flat-shaded cubes lit on the RSP by a warm key light, a blue fill light and ambient. Normals are packed into the vertex (5.6.5); per object the CPU only moves the world-space lights into model space (k64_kgfx_lights_set).

The sphere is drawn band by band with its rings alternating between two halves of the vertex cache, so each vertex is transformed and lit once.

A toggles lighting (off = the vertex colors as they are); it also flips by itself every 256 frames so a headless run logs the RSP cost of both.

## Build and run

`ninja -C build` builds `build/demos/06_kgfx_lit/06_kgfx_lit.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
