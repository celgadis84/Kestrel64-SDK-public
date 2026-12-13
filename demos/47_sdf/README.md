# 47 — 2D signed-distance-field fonts and shapes

2D signed-distance-field fonts and shapes (k64/sdf.h, docs/SDF.md). One 16-texel Lato atlas (and a 4-shape atlas) is scaled 0.5x..8x with the RDP's bilinear filter and cut by the combiner: the edge stays sharp at any zoom, and outline / shadow / glow are other thresholds of the same texels. Next to it, the same font baked as a plain antialiased bitmap (--coverage), scaled the same way. LEFT/RIGHT page (text zoom / shapes / sizes)     A outline   B shadow   C-left glow C-right mode (auto / hard / smooth / sharp)      START cpu / rsp quads Z pause the zoom, U/D zoom while paused   R spin (style.angle: two triangles per glyph) At start it checks: atlas sanity, CPU and RSP framebuffers equal (turned: within 0.5 % of the pixels, float CPU setup vs fixed-point RSP), circle area and centre at three scales, upright and turned; then it prints a cost table (one line per effect and scale) to the log.

## Build and run

`ninja -C build` builds `build/demos/47_sdf/47_sdf.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
