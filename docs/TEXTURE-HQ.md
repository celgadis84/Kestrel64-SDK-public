# High-resolution textures on a small TMEM (plan, 2026-10-23)

TMEM is 4 KB, so a "high-res" texture has to be split into a cheap high-frequency part and a
cheap low-frequency part that the RDP recombines. Studied the other SDK's two modes (ideas only;
our own baker and runtime), plus cheaper variants that keep 1-cycle fill rate.

## Two-texture modes (2-cycle, half fill rate)

| Mode | Stored | B/texel | Recombination |
|---|---|---|---|
| **Subtractive I4 + colour** ("SHQ" idea) | full-res I4 + half-res RGBA16 | ~1.0 | cycle 0: `(TEX0 - TEX1) * K5`, K5 = 255 via the YUV-parameter register; alpha = TEX1. Both textures sampled through consecutive LOD tiles (our mip loader already puts levels on tile+i). Baker: per 2x2 box, one 5-bit RGB + four I4, minimising perceptual (Lab) error. |
| **Detail-path I4 over colour** ("IHQ" idea) | full-res I4 (IA4 with alpha) + RGBA16 at 1/4-1/8 area | ~0.5-0.7 | RDP detail-texture path (TEXTURE_LOD + TEXTURE_DETAIL, detail factor in PRIM_LOD_FRAC): lerp of the high-res intensity over the bilinear low-res colour. Baker searches the blend factor. Max 64x64 / 128x32. |

Also missing and cheap to add with the same machinery: detail textures (repeating fine pattern
over a base texture), sharpen mode, per-level CI palettes.

## Our own 1-cycle variants (full fill rate)

1. **CI4 with per-region palettes** — 0.5 B/texel, near-RGBA16 quality. Baker partitions the
   texture into regions, each with its own 16-colour palette (16 palettes fit in TMEM's palette
   half); the mesh is split along region borders so each batch selects one palette. 1-cycle.
2. **Luminance texture x vertex chroma** — full-res I4/I8 for detail, colour baked into vertex
   colours (dense meshes: terrain, walls): `TEX * SHADE`, 0.25-0.5 B/texel, 1-cycle.
3. **Luminance texture x material colour** — same with PRIM colour per material/batch.

## Status (2026-10-23): all four modes implemented and shown in demo 41 pages 6-11

API: `k64/tex.h` (`k64_hq_t`, `k64_hq_from_blob`, `k64_hq_load_cmds`, `k64_hq_region_cmds`) and
`k64/rdpmode.h` (`K64_OM_2C_TEX`, `K64_CC_HQ_*`, `k64_hq_cfg`, `k64_hq_cmds`, `k64_hq_kgfx`). Baker:
`k64bake.py tex in.png out.k64h --hq sub|detail|ci4regions|lum` (`tools/k64hq.py`, numpy + PIL; options
`--lo 2x4`, `--regions 4x4`, `--lum-bits 4|8`, `--chroma shade|prim`, `--cell 8`); the `K6HQ` blob holds
the textures, the mode parameters, and the PSNR / TMEM bytes that the demo HUD prints. Load and mode
setup go inside the kgfx list (`k64_kgfx_rdp`), so a whole object in an HQ mode is one list.

Measured, procedural 64x64 test image (`demos/41_rdpmodes/gen_hq_src.py`), emulator only:

| Mode | PSNR (baker model) | PSNR (emulator screenshot, 2x) | TMEM | RDP us (emu model, 128x128 px quad) |
|---|---|---|---|---|
| plain half-res RGBA16 (baseline) | 18.19 | 19.74 | 2048 | 704 |
| SUB: I4 + half-res RGBA16, `(TEX0-TEX1)*K5` | 25.72 | 24.75 | 4096 | 723 |
| DETAIL: I4 + RGBA16 32x16, PRIM_LOD_FRAC 120 | 20.79 | 20.12 | 3072 | 723 |
| CI4 per-region palettes (4x4 regions) | 38.09 | 26.97 (see below) | 4096 (2048 + TLUT) | 879 |
| LUM I8 x vertex colours (8-texel cells) | 21.18 | 21.14 | 4096 | 704 |
| LUM I4 x PRIM tint | 17.02 | 16.84 | 2048 | 684 |

Notes. The baker PSNR is a numpy model of the RDP at native resolution; the emulator column compares
the quad drawn at 2x with the source drawn at 2x by the RDP. SUB / DETAIL / LUM match the model within
1 dB: the K5, two-texture, detail-path and SET_CONVERT paths render as expected in the emulator. CI4
regions: each region is clamped to its window, so under magnification there is no filtering across a
region border (a hard 1-pixel step), which the model does not include; the tile's TMEM origin must be
shifted by the window's start because the RDP subtracts SL/TL from s/t (done in `k64_hq_region_cmds`).
DETAIL only covers the magnified case (tile pair 0/1, no LOD pyramid). The RDP microsecond column is the
emulator's model (nearly flat across modes, dominated by the load and set-up, not a per-pixel fill
cost): not HW. Everything here is emulator-verified only, not run on real hardware.

## Showcase: demo 67_hqtex (2026-10-26)

Demo 41's 64x64 brick wall barely changed between modes on a TV. Demo 67 shows each mode as an
equation, `part 1 op part 2 = result` next to the 8 KB source, and below it the result at 2x
against the plain half-res RGBA16 at 2x. Parts: SUB I4 - offset RGBA16; DETAIL I4 + RGBA16
32x16; CI4R indices (read as I4) + the 16 palettes as a 16x16 swatch; LUM8 I8 x the vertex
colours (the same 9x9 grid over a white I4); LUM4P I4 x the PRIM swatch. Two procedural images
made to show the gap: a rainbow sign with a big outlined "64", 5x7 "KESTREL" and one-texel grid
and ring; a circuit board with one-texel traces, pads and coloured chips. PSNR is measured on
the screen (each 2x quad against the source drawn 2x by the RDP, same bilinear sampling) and
tracks the baker model within ~1 dB except CI4R (region-border steps):

| Mode | sign: screen (model) | board: screen (model) | TMEM |
|---|---|---|---|
| plain half-res RGBA16 | 14.44 | 16.70 | 2048 |
| SUB | 19.31 (20.34) | 21.55 (21.26) | 4096 |
| DETAIL | 14.54 (14.45) | 17.17 (17.02) | 3072 |
| CI4 regions | 23.40 (31.67) | 24.93 (33.76) | 4096 |
| LUM x vertex | 14.80 (14.31) | 16.54 (16.18) | 4096 |
| LUM I4 x PRIM | 9.66 (9.67) | 13.79 (13.69) | 2048 |

What it shows: SUB and CI4 regions keep one-texel text and traces sharp in full colour (clearly
visible); DETAIL and LUM x vertex keep the luminance detail but lose saturation on hue changes
inside a cell (fit for terrain / walls with slow colour); LUM x PRIM is for single-colour
materials only (the multicolour images turn monochrome, on purpose). Self-test: SUB > baseline
+3 dB and CI4R > baseline +6 dB on both images (`[67] self-test PASS`).

## Order

Runtime support (combiner presets, detail/K5 setup, two-texture tile load) → baker modes
(`k64bake.py tex --hq sub|detail|ci4regions`) → shown side by side in `41_rdpmodes` with TMEM
bytes and RDP µs per mode. Quality metric printed by the baker (PSNR vs source).
