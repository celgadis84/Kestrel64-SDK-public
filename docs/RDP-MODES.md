# RDP modes: FILL, COPY, 1-cycle, 2-cycle

What each cycle type can draw, what it costs, and what that means for "canvas" rendering and
for cheaper triangles. Bench: `demos/09_rdp_bench` (results in the log and on screen, so the
same ROM gives hardware numbers from a flashcart).

## What each mode can draw

| mode | rate (pipeline) | primitives | per pixel |
|------|-----------------|------------|-----------|
| FILL | 64 bits/clk: 4 px at 16 bpp, 2 at 32 bpp | fill rectangles **and triangles** (edges only) | the 32-bit FILL color register; at 16 bpp it holds two pixels, so odd/even columns can differ (dither/stripes for free). No Z, blend, dither, AA, shade, texture |
| COPY | 64 bits/clk: 4 texels at 16 bpp | texture rectangles only | TMEM texels copied as is; TLUT lookup works (CI4/CI8 → RGBA16 at copy speed); alpha compare (drop alpha 0) is the only per-pixel test. 16-bpp color image only (32 bpp hangs the RDP, libdragon) |
| 1-cycle | 1 px/clk | everything | combiner + blender once, Z, AA, bilinear, perspective, LOD |
| 2-cycle | 1 px / 2 clk | everything | two combiner/blender passes (fog, trilinear, multitexture) |

Notes:

- **FILL triangles work**: any triangle command (no shade/texture/Z coefficients) rasterizes
  with the fill color; verified in kestrel64 SoftRDP and gpuRDP (bench final frame:
  star of FILL triangles). Sub-pixel edges are honored. Good for flat geometry, shadows
  under objects, UI, polygon "flat shading" when the color changes rarely.
- **Changing the FILL color needs SYNC_PIPE** (libdragon autosync) — 50 GCLK each. PRIM color
  in 1-cycle is latched per primitive and needs none. So per-primitive colors favour 1-cycle.
- **COPY cannot scale horizontally**: it emits 4 consecutive texels per clock (dsdx must be
  4.0 in the command's terms). Vertical scaling (dtdy) and wrap/mirror work. COPY triangles are
  not useful (see "Triangles in FILL/COPY" below).
- Fill/copy rectangles take inclusive bottom-right coordinates (`k64_rdp_fill_rect` adjusts).
- **2-cycle presets** (rdp.h): `K64_OM_2C_FOG_SHADE` (cycle 0 = FOG_COLOR × shade alpha +
  pixel × (1 − a), cycle 1 = pass-through) with `K64_CC_2C_TEX_SHADE` / `K64_CC_2C_SHADE`
  (cycle 0 = the equation, alpha without the shade since it holds the fog factor; cycle 1 =
  COMB). The shade alpha comes from kgfx FOG (docs/KGFX.md). The cycle-0 blend runs without
  FORCE_BLEND on hardware and gpuRDP; kestrel64 SoftRDP skips it (reported).

## Measured (kestrel64, model) and caveats

320×240 RGBA16, VI on, framebuffer and Z in separate banks. `busy` = DPC_PIPEBUSY,
`wall` = DPC_CLOCK including time spent waiting for the CPU to write commands.
kestrel64 cdfb818 RDP model (2026-10-02).

| test | busy clk | clk/px | busy clk/prim | CPU µs to build |
|------|---------:|-------:|--------------:|----------------:|
| fill rect | 21 150 | 0.27 | | 1 |
| fill 2 tris | 21 670 | 0.28 | | 18 |
| 1-cycle rect | 92 457 | 1.20 | | 2 |
| 1-cycle 2 tris | 93 017 | 1.21 | | 18 |
| 2-cycle rect | 169 257 | 2.20 | | 1 |
| copy 80 × 32×32 sprites | 22 670 | 0.29 | | 128 |
| copy one wrapped rect | 21 062 | 0.27 | | 4 |
| fill canvas 16×16 (color change + SYNC_PIPE per block) | 41 050 | 0.53 | 136 | 344 |
| fill canvas 8×8 | 91 150 | 1.18 | 75 | 1 407 |
| fill canvas 4×4 | 278 350 | 3.62 | 57 | 5 732 |
| prim canvas 8×8 (1-cycle, PRIM per block) | 167 185 | 2.17 | 139 | 1 121 |
| prim canvas 4×4 | 186 560 | 2.42 | 38 | 4 469 |
| prim canvas 2×2 | 440 320 | 5.73 | 22 | 17 924 |
| 1-cycle 2 tris per 16×16 cell (CPU setup) | 108 600 | 1.41 | 362 | 5 385 |
| 1-cycle 2 tris per 8×8 cell | 140 400 | 1.82 | 117 | 21 535 |
| 80×60 canvas upscaled ×4 (1-cycle bilinear texrects) | 92 673 | 1.20 | | 18 |

What the model now contains (kestrel64 docs/RDP-TIMING.md, "FILL/COPY path and per-line
cost"), all from documented behaviour, no fitted constants:

- FILL/COPY bypass the span buffer and write 64 bits per GCLK straight to RDRAM: ~4.4× the
  1-cycle rate, in line with libdragon's "approximately 4 times faster".
- Every line of every primitive pays 1 dead pipeline GCLK (n64brew).
- 1/2-cycle span-buffer chunks (8 px) are rounded per line: a 2-px-wide line pays a chunk.

Caveats:

- The 1/2-cycle constants are calibrated on Thar0's RDP-Timing-Tests; FILL/COPY follow
  documented rates but no hardware measurement of them exists in the sources.
- **No per-primitive setup cost** (edge walker, command fetch) is modelled — no source gives
  a number. Small primitives are still somewhat cheaper here than on hardware. Running 09 on
  a flashcart would be the first hardware data point for both.

## 3D geometry in FILL mode (demo 13_fillgeo)

Can flat-shaded 3D (Star Fox style: one lit color per face, no texture) use the cheap modes?
COPY cannot (rectangles only); FILL can: kgfx with GEOMMODE 0 (no shade / texture / Z
coefficients) emits edge-only triangles, which the RDP fills with the FILL color. Without Z,
correct order comes from the painter's algorithm: convex, non-intersecting objects, back-face
culled, sorted back to front on the CPU (one sort per frame over objects, not triangles).

Scene: floor + 30 spinning cubes, ~177 triangles drawn, ~89 face colors (a face color change
is `SYNC_PIPE` + `SET_FILL_COLOR` in FILL, `SET_PRIM_COLOR` in 1-cycle, sent as kgfx RDP
commands between the triangles). kestrel64 cdfb818 model, 320×240 RGBA16, average of 64
frames, color + Z clear included:

| mode | RDP busy clk | RDP ms | vs Z1C | RSP µs |
|------|-------------:|-------:|-------:|-------:|
| Z1C: 1-cycle + Z, PRIM color, front to back | 395 934 | 6.33 | 1× | 1 387 |
| P1C: 1-cycle, no Z, PRIM color, painter | 140 858 | 2.25 | 2.8× | 1 061 |
| FILL: no Z, SYNC_PIPE + FILL color per face, painter | 58 024 | 0.93 | 6.8× | 1 068 |
| clear only | 21 150 | 0.34 | | |

Reading:

- **Z is the expensive part**, not the cycle type: dropping Z (Z clear + per-pixel Z
  read/write) is 2.8×, with the same 1-cycle pixels. Any scene that can be ordered on the
  CPU (objects that do not interpenetrate, or a BSP / portal order) gains this first.
- **FILL on top is another 2.4×** for the triangles: 89 pipe syncs (~4.5k clk) are noise
  against the fill rate. Consecutive faces with the same color skip the sync.
- **The RSP becomes the bottleneck**: in FILL the RDP is busy 58k clk of a 127k clk wall;
  it waits for kgfx triangle setup (1.07 ms, about 67k GCLK). Without Z, kgfx also skips the
  Z coefficients (RSP 1.39 → 1.07 ms). More FILL geometry therefore costs RSP setup, not fill.
- Mixing works: FILL for the flat, unlit, far or background parts (terrain, buildings,
  shadows as flat polygons drawn before the objects), 1-cycle for what needs Gouraud,
  texture or blending. A mode switch is SYNC_PIPE + SET_OTHER_MODES (~50 clk).

Limits of FILL geometry: one color per primitive, no Z, no shading, texture, blending, dither
or anti-aliasing (hard, aliased edges); 16 bpp lets odd/even columns differ (two-pixel fill
color) for a dither-like pattern. Same caveat as above: no hardware measurement yet, and no
per-primitive setup cost in the model (this favours many small FILL triangles).

Demo detail: raw RDP commands sent through kgfx are invisible to the CPU's RDP state tracking
(`k64_rdps`), so after `k64_kgfx_wait` the demo invalidates the tracked fill / prim colors;
otherwise the next frame's clear skips its SET_FILL_COLOR and fills with the last face color.

## "Canvas" rendering: a 3D game from many small squares?

What the bench shows, independent of the exact constants:

1. **The squares' colors have to be computed somewhere** — that is the renderer itself (ray
   casting, voxel terrain, SDF, a software rasterizer). The RDP only blits the result.
2. One primitive per square costs a command (8 B rect + 8 B color) the CPU or RSP must write,
   plus per-line RDP overhead. At 4×4 blocks (80×60 effective) that is 4800 primitives
   and ~77 KB of commands per frame; the CPU alone needed 4.5 ms just to write them. FILL
   blocks are cheap to rasterize but every color change adds a 50-GCLK pipe sync: FILL wins
   at 8×8 and above (1.18 vs 2.17 clk/px), PRIM-colored 1-cycle rects win at 4×4 (2.42 vs
   3.62). Both are far from the 0.27 clk/px of one big FILL or COPY.
3. **The fast path is a texture**: compute the canvas at low resolution into RDRAM (16-bit, or
   8-bit indices to halve the bandwidth) and let the RDP upscale it:
   - 1-cycle bilinear texture rectangles in TMEM-sized strips: ~1.2 clk/px, ~1.5 ms full screen,
     smooth upscale (measured above, 3 loads + 3 rects).
   - COPY with CI8 + TLUT and dtdy = 0.5 (vertical ×2), horizontal ×2 by writing each index
     twice (or in a 2-pixel FILL-color trick): the fastest blit, ~0.3 clk/px, no filtering —
     4× cheaper than the bilinear upscale, so ~1.1 ms of RDP time per frame are freed.
4. So the canvas approach is a real option for *non-polygonal* renderers whose per-pixel work
   runs on the RSP: budget at 30 fps is ~2 M RSP cycles × 8 lanes per frame — ~3400 lane-ops
   per pixel at 80×60, ~850 at 160×120. Candidates: the SDF ray marcher (ROADMAP), a
   Comanche-style voxel terrain (column ray casting, ~10–20 ops per sample), Wolfenstein/Doom
   style column renderers. For polygon games, triangles at 1 px/clk are still the best use of
   the RDP.

## Cheaper triangles

An RDP triangle command is self-contained: edges (32 B) + shade (64 B) + texture (64 B) + Z
(16 B) = up to 176 B, no strips or fans, nothing carried over from the previous triangle. The
rasterization cost per pixel depends only on the mode. What can be saved:

- **RSP setup is the real cost.** kgfx profile with `KESTREL_RSP_TIMING=1` (06_kgfx_lit,
  `tools/prof_rsp.py --timing`): triangle setup (`tri*`) ≈ 75% of RSP cycles, vertex
  transform ≈ 13%, lighting ≈ 2%; IPC 0.95.
- **Coplanar quads share gradients.** Across a plane, s/w, t/w, 1/w, z and flat or linearly
  lit colors are linear in screen space, so both triangles of a quad have *identical*
  DxDx/DxDy coefficients. A QUAD command (or TRI2 detecting a shared plane) computes the
  gradient block once and only redoes edges and start values: roughly half the setup for
  walls, floors, sprites, terrain cells.
- **Shared edges in strips/fans**: the inverse slope of an edge is reused by the next
  triangle; the RSP keeps the last edge's 1/dy. (kgfx: ~0 gain, the reciprocals already pair
  with scalar work; KGFX.md.)
- **Drop unused coefficient blocks** (kgfx already does, per GEOMMODE triangle type):
  flat-shaded geometry uses PRIM color (no 64 B shade block), untextured skips the texture
  block, no-Z skips 16 B. Fewer bytes to DMA and write.
- **Rectangles where possible**: screen-aligned quads (particles, unrotated billboards, HUD,
  text) as texture rectangles: 16 B and no setup at all.
- **FILL triangles** for flat, unlit, unblended geometry: the 4 px/clk path (on hardware).
- **Don't draw it**: back-face, frustum and occlusion culling, and front-to-back order
  with Z (failing pixels skip the color/Z writes — Thar0's tests show the gain).

Follow-ups (ROADMAP): FILL / no-Z geometry path in kgfx (demo 13 measured it); QUAD/planar gradient reuse and edge reuse in kgfx; CI8 COPY canvas
test; voxel-terrain canvas demo; hardware run of 09.

## Additive blend wraps: the bounded "screen" mode (flashes, sparks, halos, flares)

The blender has no clamp: with FORCE_BLEND, `P*A + M*1` (`K64_BL_B_ONE`) is truncated to 8 bits, so a
flash over a pixel that is already bright wraps and shows blue / purple / green blotches (seen in
demo 102's muzzle flash over sky, 2026-12-16: channels 0x08 / 0x10 where the background was 0x20+).
Effects now use `K64_OM_1C_SCREEN`: `P*A + M*(1-A)` with P = the effect colour and A = the texel
intensity (I4 / I8 / IA: alpha = intensity) x the effect alpha (`K64_CC_SCREEN_PRIM / _SHADE /
_ENV_PRIM`, `rdpmode.h`). Black is transparent, white is the full colour, never above 255, one cycle
(same cost as the additive). The RGB is not multiplied by the intensity as well (it would come out
dark). Changed public behaviour: the default `k64_glow_t` particle mode (`k64_glow_set_alpha(g,
false)`), `k64_flare_draw`, and `K64_MAT_ADD` materials (light pools, ribbons; colour = SHADE and
alpha = texel x shade when the texture is I / IA, colour x shade with the shade alpha when it is a
colour texture). Two glows no longer sum: the second blends over the first. Still the exact
wrapping sum (keep totals under 255): `k64_raster_additive` / `k64_light2d` (palette lights over a
dark scene), `k64_2d_mode_additive` (2D sprites), and the emboss / shine layers (`docs/EMBOSS.md`).

## 2D sprites with transform (`k64/sprite.h`, demo 38)

`k64_2d_blit(tex, &blit)` draws a texture or sub-rectangle (spritesheet frame, `k64_blit_frame`)
with flip X/Y, scale (negative = extra flip) and rotation around a pivot (`ox/oy`, texels in the
flipped rectangle; `k64_blit_center`). Axis-aligned blits are one texture rectangle (flip =
negative dsdx/dtdy, texel sampled at the pixel centre); rotated ones are two `k64_rdp_tri`
textured triangles per chunk (no Z, no shade). A source that does not fit TMEM is cut into
chunks (128-byte rows, `k64_rdp_load_tex_sub`, x aligned to 16 texels) and each chunk is drawn
with exactly shared edges. Mode helpers: `k64_2d_mode_copy / _blend(a) / _tint(rgba) /
_additive(a) / _flash(rgba)` (flash: the silhouette in one colour, for hit flashes and shadows). COPY is used only when valid (16bpp RGBA texture, 16bpp target, X scale 1, no X
flip, no rotation, no bilinear): COPY steps 4 texels per clock, so X scale/flip cannot work
there; Y flip/scale can. Anything else falls back to the 1-cycle cutout (same pixels). Additive
wraps on overflow in the RDP blender (no saturation in kestrel64): keep sums under 255.
Demo 38 self-test checks 70 pixels (flip corners, scale edges, 90/45 degree rotation, chunked
and sub-rect big texture, blend/tint/additive).

## Triangles in FILL/COPY (WORKPLAN 1a)

What the references say (MiSTer N64 `RDP_raster.vhd` read as oracle, n64brew RDP Commands;
nothing copied):

- **FILL**: bypasses the pixel pipeline, writes 64-bit words with byte enables. At 16 bpp spans
  are pixel exact (not rounded to 4 px). No shade, texture or Z: only the edge walker runs, so a
  kgfx list with GEOMMODE 0 (edge-only triangles) is a valid FILL path, no microcode change.
- **HW result (2026-10-24, EverDrive64 v1, demo 42)**: FILL triangles **hang the RDP** on real
  hardware. Crash page: DPC stuck mid-buffer on a run of tiny FILL triangles (~3 lines high,
  one with an inverted XM/XH first span), DPC_STATUS 0x760 (cmd/pipe busy, start_gclk 0). The
  same scene without the FILL modes runs; FILL again → hang. Demo 45 showed only its text on HW
  (no FILL triangle drawn), so no FILL triangle is known to work on hardware. Emulators (kestrel64 SoftRDP, gpuRDP) do not
  reproduce it. SDK fix: `K64_RM_FLAT` = 1-cycle + `K64_CC_PRIM` (`SET_PRIM_COLOR` per colour,
  no sync); FILL stays for rectangles. **Open idea (later)**: FILL is ~4x faster for flat
  geometry; first check on HW whether any FILL triangle draws at all (one big triangle), then
  which are safe (min height / width, no inverted spans, no sub-scanline). Demo 13_fillgeo still emits FILL triangles.
- **COPY**: the rasterizer still computes colour/texture/Z/coverage; the step is 4 px per clock
  (`line_stepsize` 4 for a 16 bpp framebuffer, error flag otherwise). The oracle shows no
  triangle-specific rule; n64brew documents COPY only for texture rectangles (dsdx = 4.0). Treat
  COPY triangles as unusable: no filtering, 4 px stepping, no bilinear/blend.
- **Hardware risks (n64brew, not modelled by the MiSTer rasterizer)**: a FILL triangle with the
  left-major flag unset probably deadlocks the RDP; FILL triangles behave "oddly" against
  scissor bounds, so keep them fully on screen and off the scissor border. FILL rects: multiples
  of 4 px.

Emulator (kestrel64) only, NOT confirmed by the oracle (startup self-test of demo 41, log `[41]`):
FILL triangle 1253 px vs 1165 px for the same 1-cycle flat triangle (88 differ): FILL spans start
1 px further left, right ends equal. COPY triangle has the FILL footprint and samples the same
texel as 1-cycle point sampling in only 502 of 1165 common pixels. Ask the kestrel64 session to
check these two against the oracle; the FILL left-major deadlock is not modelled either.

kestrel64 session answer (2026-10-23, its docs/GAPS.md "Triangulos en ciclo FILL"): real HW
computes FILL spans in 64-bit words and leaves partial-byte writes at span edges; SoftRDP draws
the exact geometric span and gpuRDP does not model it either. Undefined behaviour, no
commercial game uses it, not planned in the emulator. So FILL triangle edges (and COPY texel
stepping inside a 4-px group) on HW are unknown until tested on a console: keep FILL geometry for
far/small objects where an edge pixel does not matter; FILL rects are exact on both.

### SDK support (`k64/rdpmode.h`, `src/gfx/rdpmode.c`)

- `k64_rmode_t` (FLAT, GOURAUD, TEX, 2C, MIP): `k64_rmode_cmds/kgfx` emit mode + combiner (+ fog)
  and the matching kgfx geometry flags; `k64_rmode_flat_cmds` + `k64_flat_color_lit` = flat colour
  per object (one SET_PRIM_COLOR, no sync). `k64_rmode_forget()` after `k64_kgfx_wait` (raw RDP
  words sent through kgfx are invisible to `k64_rdps` tracking).
- `k64_rmode_screen_radius` + `k64_rmode_select(policy)`: per-object mode from projected size
  (`tex_px`, `gouraud_px`); `k64_sort_depth` + `k64_rmode_batch`: one batch per mode, FILL far to
  near (painter), others near to far (Z).
- Layered scene = FILL batch first (no Z clear needed where it is covered), then Z modes.
- Demos: `41_rdpmodes` (6 spheres, pad/C-buttons pick the mode; COPY shows bg + sprites and says
  triangles are unusable), `42_stress` (A/B add/remove, D-pad shape/rows, L/R mode incl. MIXED, Z
  freeze, START reset, C buttons direct pick). Tests: `tools/test/run_rom.py`,
  `tools/test/rdpmodes_shots.py`, pad tapes `tools/k64movie.py`.

### Measured (kestrel64 model, NOT calibrated to hardware)

The "RSP" column is the wait for kgfx, which the RDP FIFO throttles, so it is RDP bound; true RSP
cycles still need `KESTREL_RSP_TIMING=1` (not measured).

| Demo 41, 6 spheres, ~800 tris | CPU us | RDP us |
|---|---|---|
| FILL (per-quad colour, ~430 colour changes) | 2045 | 4495 |
| COPY (bg + sprites) | 36 | 425 |
| 1-cycle gouraud | 147 | 6441 |
| 1-cycle textured | ~150 | 6536 |
| 2-cycle fog | ~150 | 6557 |
| 2-cycle trilinear | 185 | ~6540 |

| Demo 42, 96 spheres, ~10.1k tris | CPU us | RDP us |
|---|---|---|
| FILL, flat per object | 1107 | 62817 |
| 1-cycle gouraud | 2028 | 82938 |
| 1-cycle textured | 2038 | 84194 |
| 2-cycle fog | 2039 | 84319 |

Reading: flat FILL is ~25% cheaper than gouraud at this tri size in the model (small triangles
are setup bound, not fill bound), and per-object colour changes cost a SYNC_PIPE each. The gain
grows with triangle area; FILL is worth it for far/small or large flat objects, not for many tiny
triangles. MIXED (by size) lands between FILL and textured.

Why these numbers are suspect (kestrel64 session, 2026-10-23; its docs/RDP-TIMING.md,
src/rdp/rdp.cpp chunkCost/accountPixels): the model charges per span line ceil(px/8) chunks, a
chunk = max(pipeline, memory); 1-cycle + Z without IM_RD = 3 transactions x 6.677 + 3.583 latency
≈ 23.6 GCLK per chunk, so a small triangle pays ~25 GCLK per *line* almost regardless of width
(15-20 lines ≈ 400-500 GCLK ≈ 8 us). No per-primitive setup cost. Fitted to Thar0's RDP timing
tests (320-px-wide rects, full 8-px chunks, rmse 0.13 clk/px), so short spans are not measured
and probably pessimistic (a 2-px span likely moves fewer bytes on HW). FILL/COPY = 1 GCLK per
aligned 64-bit word from n64brew, unmeasured. So in FILL demo 42 is probably no longer RDP bound
(check PIPEBUSY/BUFBUSY + RSP time). Real numbers need HW: 42_stress L+R benchmark photo, and a
triangle-size sweep ROM (PIPEBUSY/BUFBUSY around N triangles per size, Thar0 style) in the
optimisation phase.

## Triangle timing sweep (demo 45)

`demos/45_tritiming`: the RDP alone, no RSP and no CPU in the loop. Per cell (config x size) the
whole batch of N triangles is built in RDRAM first (CPU setup, `k64_rdp_tri`), then one
DPC_START/END, the CPU waits for the SYNC_FULL interrupt. Deltas of DPC_CLOCK / PIPEBUSY / BUFBUSY /
TMEM and of the CPU count around the batch. The sweep runs once at boot (progress screen), START
runs it again. ROM: `build-<dir>/demos/45_tritiming/45_tritiming.z64`.

- Configs (pages 2..8): FILL 16bpp; 1-cycle shade (no Z); 1-cycle shade + Z; 1-cycle shade + Z +
  IM_RD + AA; 1-cycle texture (32x32 RGBA16 in TMEM, bilinear, persp) + Z; 2-cycle shade + Z; 32bpp
  1-cycle shade + Z. 320x240, Z 16bpp, Z decreasing per triangle so every pixel passes.
- Sizes (right triangles WxH, W = width of the first line shrinking to 0, flat top, area W*H/2):
  zero (same command, three equal Y: parsed, no scanline = per-primitive overhead), 2x1, 64x1, 2x2,
  4x4, 8x8, 16x16, 32x32, 64x64, 2x16, 64x16, 2x64. N = 40000/(24H+16) clamped to 32..1000 (>= ~20k
  GCLK per cell; the zero cell has 1000). Positions on a grid over the screen, x shifted by 0.25 px.
- Page 1 = overview (clk/tri for zero and 2x1; clk/line for 8x8, 64x16, 64x64), pages 2..8 one per
  config with all sizes: N, clk/tri, clk/line, pipe%, buf% (busy / clock). Footer: page n/8 and
  build id (git short hash [-dirty], date, hh:mm).
- ISViewer lines: `[45] cfg,size,N,clk,pipe,buf,clk_per_tri_x10,clk_per_line_x10,tmem,us` (us = CPU
  count from START to the interrupt). Same ROM, same lines in the emulator and on hardware.

**HW data status (2026-10-24): `docs/hw/45_tritiming_hw_2026-10-24.csv` is not valid for
calibrating the emulator** (one photo-transcribed pass, one N per cell, no repeats or spread).
Demo 54 (below) replaces it.

How to run on HW (EverDrive-64 v1, no USB): load the .z64, wait until "running" ends (a few
seconds), photograph pages 1 to 8 (L/R changes page), plus the build id footer in each photo. If it
looks wrong (all zeros, hang) photograph that too. Emulator: `tools/test/run_rom.py <rom> --maxinsn
6000000000 --lines 300 --grep '^\[45\]'` (about 80 s).

Emulator numbers (kestrel64 build-static, 2026-10-24, GCLK; this is the model, NOT hardware):

| clk/line (clk/tri for zero) | zero | 2x1 | 64x1 | 2x2 | 8x8 | 16x16 | 64x64 | 2x16 | 64x16 | 2x64 |
|---|---|---|---|---|---|---|---|---|---|---|
| FILL | 0.1 | 3.1 | 19.1 | 2.6 | 3.2 | 4.4 | 10.9 | 2.4 | 11.4 | 2.4 |
| 1C shade, no Z | 0.1 | 7.1 | 77.1 | 7.0 | 7.3 | 11.9 | 40.7 | 5.9 | 42.2 | 5.9 |
| 1C shade + Z | 0.1 | 25.1 | 205.1 | 25.5 | 25.7 | 38.5 | 115.6 | 20.9 | 115.6 | 20.9 |
| 1C + Z + IM_RD/AA | 0.1 | 32.1 | 287.9 | 32.5 | 36.0 | 52.5 | 151.4 | 33.0 | 160.6 | 33.0 |
| 1C TEX + Z, 2C + Z, 32bpp 1C + Z | same as 1C + Z (the model does not tell them apart) |

Reading: short spans (up to 8 px) cost ~25 GCLK per line with Z (7 without, 3 FILL) whatever the
width; wide spans scale per 8-px chunk (64x1: 205). A zero-height triangle costs ~0.1 GCLK: there is
no per-primitive setup/command-fetch cost in the model, and the command size (4..22 words) is not
charged either. pipe% = buf% = 99 almost everywhere (the model is memory/pipe bound by construction).
Things to compare on HW: per-primitive cost (zero column), 2x1/2x2 (is a short span really ~25
GCLK with Z, and ~3 in FILL), Z vs no Z, IM_RD/AA, texture / 2-cycle / 32bpp vs the 1-cycle row, and
the relation us vs clk (clk/62.5 should equal us if the RDP is the only thing running).

## RDP timing ROM (demo 54)

`demos/54_rdptiming` replaces demo 45 for calibration. Same principle (CPU builds each batch in
RDRAM, one DPC_START/END, waits for the SYNC_FULL interrupt, DPC_CLOCK delta), plus:

- Batch = setup (sync pipe, colour + Z image, scissor, other modes, combine) + N primitives +
  SYNC_FULL. Per cell N = 0, n, 2n, 3n (n picked for ~20k GCLK at N = n, 8..300), so slope =
  clk per primitive and intercept = fixed cost; N = 0 is the setup + SYNC_FULL alone. The batch
  is built once with 3n primitives and SYNC_FULL is patched in at primitive N.
- 5 repeats, interleaved (rep outer, N inner); colour and Z cleared (untimed) before every batch.
- Cells: height sweep H = 1..64 (powers of 2) at W = 2, 16, 64; width sweep W = 2..128 at
  H = 1, 16, 64; 33 distinct (W, H).
- Configs: FILL (rectangles only), 1C, 1C+Z, 1C+Z+AA, 1C TEX+Z, 2C TEX+Z, 2C+Z, 32B 1C+Z
  (triangles as in demo 45), TEXRECT 1C (point sampled, 1 texel/px) and COPY (dsdx 4) texture
  rectangles; texture 32x32 RGBA16 in TMEM, wrapped. Rectangles: integer positions, FILL / COPY
  with inclusive end.
- Drawn into the framebuffer shown next (the last batch of each cell stays visible under the
  progress text); 32B draws into an offscreen 32 bpp buffer (the display is 16 bpp).
- DPC_STATUS (low 11 bits) read before DPC_START and after the interrupt, per batch.
- Output: one row per batch, `build,config,prim,W,H,N,rep,clk_delta,dpc_status_pre,
  dpc_status_post,clk_per_prim,pipe_delta,buf_delta,tmem_delta,cpu_us` (clk_per_prim = clk / N,
  0 for N = 0; the slope is better), last row `END,<rows>,<SD state>`. Written to
  `RDPTIME.CSV` in the SD root (FatFs, buffered, flushed after each config) and to ISViewer with
  the prefix `T54,`. 61 configs x 33 cells x 4 N x 5 reps = 40260 rows (the first HW run, 2026-11-04, had 10 configs: 6600 rows).
- Result page: per config N = 0 clk and median slopes (clk/prim) for 2x1, 16x16, 64x1, 64x64;
  rows and SD state; build id. START runs it again (RDPTIME.CSV is overwritten).

On HW: copy the .z64 to the EverDrive, run, wait for the result page (rows 40260, "RDPTIME.CSV
written"), then take `RDPTIME.CSV` from the card root. Kestrel64 (which also emulates the SD):
`LOG_LINES=100000 sh tools/run_kestrel.sh <rom> out.png 3000000000`, grep `T54,`.

kestrel64 model (2026-10-24, NOT hardware): N = 0 = 120 GCLK in every config; spread between
repeats <= 1 clk; all 330 cells linear (N = 2n on the line through n and 3n). Slopes, clk/prim:

| config | 2x1 | 16x16 | 64x1 | 64x64 |
|---|---|---|---|---|
| FILL rect, COPY | 2 | 96 | 18 | 1218 |
| 1C | 7 | 190 | 77 | 2606 |
| 1C+Z, 1C TEX+Z, 2C TEX+Z, 2C+Z | 26 | 630 | 210 | 7570 |
| 1C+Z+AA | 34 | 870 | 298 | 10039 |
| 32B 1C+Z | 25 | 616 | 205 | 7399 |
| TEXRECT 1C | 7 | 323 | 77 | 4982 |

**Hardware, 2026-11-04** (NTSC console, EverDrive, Expansion Pak; `docs/data/rdptime_hw_2026-11-04.csv`,
build 0907a23). N = 0 = 271 GCLK in every config. Slopes, clk/prim:

| config | 2x1 | 16x16 | 64x1 | 64x64 |
|---|---|---|---|---|
| FILL rect | 23 | 370 | 53 | 3304 |
| 1C | 36 | 398 | 100 | 2850 |
| 1C+Z | 77 | 1188 | 235 | 8520 |
| 1C+Z+AA (IM_RD) | 97 | 1634 | 300 | 11110 |
| 1C TEX+Z | 87 | 1184 | 243 | 8532 |
| 2C TEX+Z | 90 | 1215 | 253 | 8465 |
| 2C+Z | 78 | 1202 | 243 | 8445 |
| 32B 1C+Z | 88 | 1396 | 336 | 11437 |
| TEXRECT 1C | 28 | 485 | 90 | 4956 |
| COPY | 33 | 442 | 75 | 3867 |

`tools/rdptime_fit.py <csv>` fits clk/prim = base + a * lines + b * pixels per config (rough,
max error ~50-70 %: the per-line cost is not constant in width). Order of magnitude:

| config | base | per line | per pixel |
|---|---|---|---|
| 1C, TEXRECT | ~38 / 9 | ~14 | ~1.0 |
| any + Z (1C, 2C, textured) | ~75 | **~50** | ~2.7 |
| 1C+Z+AA (IM_RD) | ~71 | **~76** | ~3.3 |
| FILL | ~3 | ~13 | ~0.6 |

Read: Z costs ~36 extra GCLK per scanline (span) and ~1.7 per pixel; a 2x64 Z triangle is 3240
clk for 64 pixels. Texture and 2-cycle are free next to Z (the pipe waits on memory). kestrel64
is close on large spans (64x64 1C+Z 7570 vs 8520) but far too cheap on short / narrow spans
(2x1 26 vs 77, 16x16 630 vs 1188), which is why it under-reads a real game scene (~600 tris of short spans)
by ~3x. Second pass added 1C+Z+RA (AA without IM_RD), 1C+ZC (compare only), 1C+ZU (update only).

**Hardware, mode sweep, 2026-11-04** (raw table not in this repository, 61 configs, build
7f1a7ba; `tools/rdptime_fit.py` on it). Per line / per pixel, GCLK (base ~40-90):

| what | /line | /px | read |
|---|---|---|---|
| no Z, no memory read (1C, RA no Z, texrect, rect) | 14 | 1.0 | the floor |
| 2-cycle, no Z (2C TEX, TXR 2C) | 11 | 2.0 | 2 cycles per pixel shows only without Z |
| framebuffer read, no Z (1C AA IM_RD, 1C XLU, RECT/TXR XLU) | 39 | 1.9 | colour read = +25 / line |
| Z update only | 25 | 1.7 | Z write = +11 / line |
| Z compare only | 39 | 2.1 | Z read = +25 / line |
| Z compare + update (any 1C / 2C / textured / dithered / RA) | 48-51 | 2.6 | |
| Z compare failing (decal vs far Z), nothing written | 29 | 1.1 | hidden pixels ~60 % of drawn |
| Z + framebuffer read (AA IM_RD any cvg dest, INTER, TEX EDGE, 2C AA) | 71-73 | 3.3 | |
| Z compare + blend (XLU, Z mode 2) | 59 | 2.7 | |
| 32 bpp colour, Z + AA / XLU | 59-70 | 7-7.7 | 32 bpp doubles the pixel cost |

- Free next to Z: texture format (CI4 / CI8 / I8 / IA16 / RGBA32), point / bilinear / mid texel,
  perspective, alpha compare, dither mode, 2-cycle, FORCE_BL without IM_RD, coverage destination.
- RA (AA_EN without IM_RD) costs what plain Z costs: the AA price is the colour read, all of it.
  kgfx's RA override (K64_KGFX_GBI_AA_RA) is therefore the right default for games written with
  AA surfaces; OFF gains nothing more on opaque surfaces.
- Per-span cost dominates small triangles: memory accesses are per span (Z and colour row
  bursts), ~25 GCLK each. Front-to-back order saves only on pixels that fail (~40 %), and only
  where there is overdraw.
- Z PRIM (prim depth on triangles) does not fit the model (84 % error): per pixel cheap, per line
  like Z; not used by anything.
