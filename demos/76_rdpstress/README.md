# 76_rdpstress — RDP command stream bench

Fill-rate and command-stream stress for the RDP, made to measure the stream optimisations of
`docs/ROADMAP.md` ("RDP command stream optimisation") before and after each change.

- 128 lit, textured spheres in 4 layers, 16 materials over 8 procedural 32x32 textures
  (RGBA16, CI4 + TLUT, RGBA32, I8): opaque, fog, cutout, translucent, additive.
- 64 textured rectangles on top through the CPU RDP stream (`k64_rdp_*`).
- Draw order alternates every 64 frames:
  - **NAIVE**: spheres in index order, materials interleaved (every sphere rebinds).
  - **SORTED**: opaque, then fog (1-cycle blender), then translucent back to front; inside a
    class by texture, then material, front to back; binds with `k64_mat_bind_delta` (only what
    changed: a material sharing the previous texture skips the TMEM load).
- Pad: A = naive only, B = sorted only, START = alternate.

Measured on the RDP itself, between two idle waits: `DPC_CLOCK`, `DPC_PIPEBUSY`, `DPC_BUFBUSY`,
`DPC_TMEM` deltas (us), plus the 2D pass and the syncs the CPU stream emitted. Averages over
frames 8..63 of each phase go to the ISViewer log:

```
[76] NAIVE  clk ... us  pipe ... us  buf ... us  tmem ... us  2d ... us  cpu-syncs p t l
```

Per-command view of one frame: `kestrel64/tools/rdpframe.py 76_rdpstress.z64 --frames 40`.
