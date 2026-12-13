# 68 — Megatexture terrain

megatexture terrain: one 2048x2048 unique ground texture streamed from ROM (k64/megatex.h, docs/MEGATEX.md).

gen_terrain.py makes the ground (procedural, hill shading baked in) and its height map; the build bakes the image as a CI4 page pyramid (32x32 texels + gutter, 824 bytes a page, 7 levels, 5461 pages, 4.3 MB in ROM). Each frame k64_megatex_update picks the quadtree nodes for the camera and queues the missing pages; every node is a 4x4-quad height-map patch (25 vertices, 32 triangles) textured with its page, or with a sub-square of the nearest resident ancestor while its own page streams in. Edges against a coarser neighbour are bent onto its edge (no cracks). The camera flies a loop over the map; A pauses, B tints nodes by level, Z drops every page (watch the refill).

Self-test: format, pinned pages, convergence over the magenta marker at the centre (top-down view: all pages resident, slots match ROM, the cell map matches the nodes, the rendered centre is magenta and a corner is not), then four teleports across the map (fallback pages while streaming, DMA per update within budget, evictions, no starved update).

## Build and run

`ninja -C build` builds `build/demos/68_megatex/68_megatex.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
