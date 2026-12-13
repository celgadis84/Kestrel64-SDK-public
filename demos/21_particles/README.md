# 21 — Particles

particles: the kgfx PARTICLES command. Each particle is a point through the matrix and one screen-aligned RDP rectangle sized by perspective (no triangles, no vertex cache). A fountain of textured sparks (4 sprites in one atlas, per-particle color, z against the floor) over a triangle floor. Self-test first: positions, sizes, rejects, edge cuts and prim depth against CPU projection.

## Build and run

`ninja -C build` builds `build/demos/21_particles/21_particles.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
