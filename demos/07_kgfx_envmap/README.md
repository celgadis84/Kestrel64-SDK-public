# 07 — Kgfx texture coordinate generation

kgfx texture coordinate generation: a chrome torus and two spheres, spherically environment mapped on the RSP (s, t from the view-space normal) and lit. The 32x32 RGBA16 environment (sky, horizon, ground, sun) is drawn by the CPU at start-up.

A cycles the modes: env map x lighting, env map only, lighting only. Every 256 frames it moves on by itself, so a headless run logs the RSP cost of each.

## Build and run

`ninja -C build` builds `build/demos/07_kgfx_envmap/07_kgfx_envmap.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
