# 74 — Block world

A 64 x 32 x 64 block terrain (grass, dirt, stone, sand, water, trees) through `k64/blocks.h`:
cut into 16^3 chunks, each greedy-meshed into a few hundred quads and frustum-culled as a box.
The camera orbits the island; every 16 frames a ray from the camera digs out the block it hits
(or, every other time, places one in front of it) and only the touched chunks are remeshed.

Self-tests first: a lone block, a solid cube, two types side by side, a chunk border, a ray.

## Build and run

`ninja -C build` builds `build/demos/74_blocks/74_blocks.z64`; it runs on hardware (flashcart)
and in emulators. Description above comes from the header of `main.c`.
