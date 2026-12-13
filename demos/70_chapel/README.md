# 70 — Megatexture chapel

The chapel of the **N64 Megatextures Tech Demo** rebuilt on the SDK's megatexture surface mode
(k64/megatex.h, docs/MEGATEX.md), to compare speed with the original.

## Credits

- Original demo, engine and scene: **James Lambert** — YouTube channel "James Lambert", source
  https://github.com/lambertjamesd/n64brew2023 (MIT), N64brew Game Jam 2023.
- Stained glass art: **Caitlyn** (caitlingcooke.art). Additional work: **Jeff** (jtn191).
- Original ROM: https://teamultrarare.itch.io/n64-megatextures-tech-demo

The level and its images are **not** in this repo. Point `K64_CHAPEL_SRC` (CMake cache, default
`../ref/n64brew2023`) at a checkout of the original repository; the demo is skipped when it is
missing. Only this port's code is ours; the scene belongs to its authors.

## What it does

bake_chapel.py reads `assets/world/test.blend` with tools/k64blend.py: every
`@megatexture <name> sort_group <n>` object becomes flat surfaces (one per material), each mapped
affinely onto its image. The 18 images are packed into a 4096x4096 atlas baked as a CI8 page
pyramid (32x32 texels + gutter, 1832 bytes a page, 8 levels, 21845 pages, ~40 MB ROM).

Each frame the surfaces are sorted like the original (sort group, then far to near along the
view direction) and k64_megatex_update_surfs picks the nodes per surface (back faces skipped,
frustum culled, refined by distance). Every node draws the surface's polygons clipped to its
square, with no Z buffer: the draw order alone resolves visibility, as in the original.

Controls: the camera tours the nave on its own; START or the stick switch to manual (stick
moves and turns, C buttons look and strafe). A pauses, B tints nodes by level, Z drops every
page (watch the refill).

Self-test: atlas format, convergence of the altar view (all pages resident, nothing left to
load), and the rendered picture covers the screen (black samples < 2%).

## Build and run

`ninja -C build demos/70_chapel/all` builds three ROMs (two bakes), provided the original
checkout is present:

- `70_chapel.z64` runs at 320x240.
- `70_chapel_hi.z64` (CHAPEL_HI) runs at 640x480 interlaced, the original's Expansion Pak mode,
  with 1536 slots and 1024 nodes.
- `70_chapel_hi16.z64` (CHAPEL_HI + CHAPEL_RGBA16) is the same at 640x480 with RGBA16 pages, the
  original's tile format (1152 slots, 52 MB ROM).

No Z buffer, like the original (it sets no Z image). Build with `CHAPEL_ZBUF` to add one.

Both use the adaptive LOD bias: it starts at 2 and sinks to 1, the texel <= 1 px limit of the
original. Stats every 64 frames on the debug output: nodes, visited tree
nodes, triangles, DMA per frame, update / CPU time, fps.
