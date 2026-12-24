# k2d: 2D sprite microcode (`k64/k2d.h`, `src/rsp/k2d.S`)

`k2d` is a standalone RSP microcode that draws a sprite batch (`k64_kgfx_sprites_t`, the same
record format as `k64_2d_sprites` and kgfx's SPRITES overlay) straight into the RDP ring. It
runs as its own task: no kgfx display list, no kgfx IMEM. Output is bit-identical to
`k64_2d_sprites` (CPU) and to kgfx SPRITES; demo 78 checks it.

```c
k64_2d_sprites_begin(tex, w, h, fmt);          // RDP state: same as for the CPU path
k64_k2d_sprites(batch);                          // async: the RSP builds the TEXRECTs
/* ... CPU work ... */
k64_k2d_wait();                                  // ring back to the CPU before more RDP commands
```

`k64_k2d_sprites` loads the microcode if another one is resident (kgfx reloads itself on its
next run), exports the RDP ring into DMEM, writes the batch header words and starts the task.
`k64_k2d_wait` waits, imports the ring back and marks the RDP state as dirty (texture fences;
`prim_color` unknown when the batch used `K64_SPR_COLOR`).

## How it works

- **Eight sprites per vector pass**, one per lane. A 32-record chunk (512 bytes) is DMA'd in
  while the previous one is processed (two input buffers).
- **Transpose in**: eight `lqv` rows, eight `stv` into a scratch block, eight `ltv` back:
  fields land as v16..v23 = x, y, scale, step, s, t, w7, h7 (lane = sprite).
- **Phase A** (saturating vector ops, VCO clear): size from scale (`vmulf`), clip against the
  rectangle with `vge` / `vlt`, drop flags (empty after clip) and the colour index into a
  per-lane byte list, TEXRECT coordinates through the accumulator (`<< 14` / `<< 2` split
  across mid / low halves).
- **Texture start** per axis, exactly the CPU formula
  `q = ((2 d + 1) step + 32 + m) >> 6` (m = -1 when flipped): `a * (step >> 6)` with
  `vmudh` + `a * ((step << 10) & 0xFFFF)` with `vmadn` + rounding / flip terms with `vmadm`,
  then `vsar` of the mid word. One pass of the same transpose turns v24..v31 back into
  16-byte TEXRECT rows.
- **Phase C** (wrapping math, `vaddc` / `vsubc`): flip negation, `s = 32 s0 + q`, dsdx/dtdy
  (`x 4` in COPY mode).
- **Compaction**: unrolled per lane, each row is stored straight from its register (two `sdv`)
  skipping dropped lanes; the next lane's flag loads in the branch delay slot; a
  `SET_PRIM_COLOR` is inserted (short subroutine) when the colour index changes
  (`K64_SPR_COLOR`). In a chunk's last pass the lanes past the end are flagged dropped first.
- **Scheduling**: the pass's vector part (transposes + TEXRECT math, up to the compaction's
  first test) is ordered by `tools/rsp_sched.mjs src/rsp/k2d.S k2dv` (no stalls left in the
  model).
- **Ring**: two output halves; a full half is DMA'd to the RDP ring with the same publish /
  wrap protocol as kgfx (`flush_out` / `flush_publish`).

### DMEM

| Offset | Content |
|---|---|
| 0x000 | RDP ring state (exported by the CPU), `RING_SYNCF`, `RING_PUB` |
| 0x028 | `BATCH` (physical address), `COUNT`, `SLAST` (last colour, -1 = none), `OUTLIMIT` |
| 0x040 | vector constants |
| 0x060 | `KB`: cx0 cy0 cx1 cy1, copy (0/1), dsdx multiplier (1/4), colour mask, tile << 8 |
| 0x080 | batch header copy (palette at 0x090) |
| 0x0D0 | transpose scratch |
| 0x150 | blit job (`BPARAM`: src, count, dst, dend, view, org, `BSTATE`, `BMODES` at 0x180, `BOUT` / `BOVER` at 0x1C0) |
| 0x1D0 | per-lane flags |
| 0x200 / 0x400 | input chunks |
| 0x600 | output buffer, two 0x500 halves |

Every buffer read or written by vector loads / stores sits below 0x3F0 or is reached through a
base register (vector offsets are 7-bit signed x 16).

## Limits / differences

- `K64_SPR_ROT` batches are not handled by k2d itself: `k64_k2d_sprites` sends them to kgfx's
  SPRITES overlay (see "Rotated sprites").
- Sprite coordinates must be within -16384..16383 (the clip arithmetic is 16-bit).
- The RSP must be idle when a batch starts (no kgfx task running).

## Numbers (demo 78, 480 scaled sprites, kestrel64)

| Path | CPU | RSP | RDP |
|---|---|---|---|
| CPU `k64_2d_sprites` | 1257 us | - | 7873 us |
| kgfx SPRITES | 361 us | 698 us | 7962 us |
| k2d | 324 us | 271 us | 7936 us |

Optimisation pass (2026-11-06), RSP cycles over 60 fields (`tools/prof_rsp.py --timing`),
output bit-identical (all demo 78 hashes PASS):

| Step | Cycles | Pass vector part | Copy-out |
|---|---|---|---|
| first version | 795147 | 339840 (124800 stalls) | 386638 (scalar loop via RES) |
| rsp_sched on the vector part | 706827 (derived) | 251520 | unchanged |
| copy-out from registers, unrolled | 514719 | 226560 | out_prim 75957 + unrolled lanes |
| rsp_sched incl. the copy-out test | 510879 | | |

Total -36%; RSP time at 480 sprites 338 -> 271 us.

k2d takes under 40% of the RSP time of the kgfx overlay (no per-sprite scalar setup, no list walk) and
frees the CPU almost entirely. The RDP fill dominates either way.

## Blit lists (`k64_k2d_blits`, entry `BSTART`)

A second entry point turns 32-byte records (`k64_k2d_blit_t`) into RDP commands written to an
RDRAM list (not the ring), for renderers that build a display list per frame from many small
textures, each with its own TLUT:

- **TEX**: a CI8 texture, clipped to the job's view, drawn in TMEM bands (`c[1]` rows per
  LOAD_TILE), SET_TILE_SIZE only when the band shape changes.
- **TILE**: a 32 x 32 CI8 tile loaded once (only the rows its visible rects need) and drawn as up
  to eight clipped rects (`c[]`), top half / bottom half selectable.
- **RECT / FILL / FILLCOLOR**: 1-cycle or fill-mode rects.

TILE fast path: `BSTART` precomputes the view box in which a tile needs no clipping (and in
which every on-screen coordinate fits the 10.2 TEXRECT fields, so nothing wraps) and the TEXRECT
bases per mode (`BKLO`, `BKH`, step words in the static `KSTEP`). A tile inside it skips the
clip collection: its rects never cross row 16 (`k2d.h`), so a visible half keeps them whole, and
each TEXRECT is the per-tile bases plus the packed rect fields shifted into place (24 cycles a
rect, no stalls). Tiles touching the view's edge take the clipping path.

Measured on a tile-map renderer (~520 tiles + ~1300 rects + ~950 texture bands per frame), RSP
cycles over 300 fields (`KESTREL_RSP_TIMING=1`, `tools/prof_rsp.py --load`), output bit-identical
to the CPU emitter it replaced:

| Step | Cycles / 300 fields | Per field |
|---|---|---|
| generic path (clip every tile) | ~54.0M | ~180k (2.9 ms) |
| TILE fast path + `rsp_sched` (`bsq`, `bsgo`, `bsr`, `btr`) | 26.9M | ~90k (1.4 ms) |
| tile header: TLUT / texel base from the packed words, constants from DMEM | 25.8M | ~86k (1.35 ms) |

`rsp_sched` regions in `tools/rsp_sched.mjs`: rect loop 25 -> 24 cycles, TEX band 29 -> 23
(constants in registers, delay slot filled), tile header and clipped-rect loop already stall-free.

The emitter state (mode, TLUT, pitch, tile size) lives in the job and goes from batch to batch,
so redundant SET_OTHER_MODES / LOAD_TLUT / SET_TILE are left out as a CPU emitter would. The CPU
fills the next batch while the RSP expands the current one (double buffer). Output: two DMEM
halves DMA'd to `dst`; past `dend` the job stops at the last whole chunk and sets `over`.

The caller writes back + invalidates the output range in D$ before the first batch (the RSP
writes RDRAM; a dirty line evicted later would overwrite it).

A batch does not have to be waited for where it was started: `k64_k2d_blits` returns at once
and registers itself as the RSP's **pending owner** (`k64_rsp_set_pending`, `k64/rsp.h`). Any
later RSP use (`k64_rsp_load` / `dma_to` / `dma_from` / `run`, or `k64_rsp_claim()` before
poking DMEM of a loaded ucode, as `k64_k2d_sprites` does) first waits for the batch and copies
its results into the job. So a renderer can start the whole frame's list at the end of its
frame and take it (`k64_k2d_blits_wait`) only where it is drawn, while the CPU runs game code
and audio's own RSP tasks wait for the batch on their own. `k64_k2d_blits_busy` polls.

## Rotated sprites (`K64_SPR_ROT`)

A rotated quad cannot be a texture rectangle (texrect has dsdx / dtdy but no dtdx), so it is
two textured triangles. `k64_k2d_sprites` hands a `K64_SPR_ROT` batch to kgfx's SPRITES
overlay as a one-command kgfx list (same batch layout, `k64_kgfx_sprite_rot_t` records);
`k64_k2d_wait` waits for it like any batch. Rotation, scale, flip and colour work per sprite.
Demo 80 uses it for the countdown digits (zoom + spin), the "FINAL LAP" / "FINISH" banners and
the minimap markers.

## Planes (`k64/plane.h`, `src/gfx/plane.c`, `tools/k64plane.py`)

The rotation / scaling / perspective backgrounds of the 16-bit consoles:

| Console | Name there | Here |
|---|---|---|
| SNES | "mode 7": one affine background, perspective faked by changing the matrix per line (HDMA) | `k64_plane_view_affine` (rotation, zoom, shear) |
| Saturn | VDP2 "rotation scroll" planes RBG0 / RBG1 with a per-line coefficient table: a true perspective floor | `k64_plane_view_floor` (camera, pitch, focal, horizon) |
| Saturn | "screen over": past the map's edge repeat the map or one character, out to the horizon (the "infinite plane") | `K64_PLANE_OVER_WRAP` / `_TILE` / `_NONE` |

Here it is a *plane*: a tile map seen through a 3 x 3 projective transform (a homography) of
map texels to screen pixels; any matrix works (roll, pitch, the two builders above).

- **Data**: a 256-colour TLUT, a tileset of 32 x 32 CI8 tiles (1 KB, one TMEM load each) and
  the map as u16 tile indices at up to `K64_PLANE_LODS` levels (level k: cells of 32 << k
  texels, tiles downsampled). `tools/k64plane.py` bakes it from an image (dedup, quantise,
  levels) into one blob, loaded with `k64_plane_from_blob` (pointer relocation only).
- **Drawing**: the CPU walks the visible map as a quadtree (each cell at the coarsest level
  whose texels are about a pixel on screen; split while a corner is behind the near limit or
  an edge is long). Each cell is four `k64_vtx_t` (map units relative to an origin near the
  view) and one tile load; the homography goes to kgfx as a matrix (clip x, y, w from the 3 x 3
  map, z = w - 2 near so kgfx's near clip is the plane's), so the RSP transforms, clips and
  sets up two perspective-correct triangles per cell. The RDP does the per-pixel division: the
  floor is exact, like the Saturn's per-line table. The CPU never writes triangle commands.
- **RDP state in the list**: the draw's modes, scissor and TLUT load are the first raw RDP
  commands of its kgfx list and the scissor reset the last, so the CPU stream is never touched
  while a list runs. Lists alternate between two buffer sets: `K64_PLANE_ASYNC` returns with
  the last one still running (`k64_plane_wait` before any other RDP / RSP use), so the next
  draw's walk, or other CPU work, overlaps it.
- **Visibility mask** (`v.vis`, `v.vis_bits`): when the caller knows which map cells are seen
  (the raycaster marks the cells its rays cross), only those are drawn (an OR pyramid per
  level), no half-plane culling; nothing outside the map then.
- **Depth cue** (`K64_PLANE_CUE`, `v.cue[ncue]`, `v.cue_w`): per-vertex shade colour from W,
  combined TEX × SHADE.
- **Palette cycling**: `k64_pal_cycle` rotates a range of the TLUT (water, boost stripes), the
  16-bit way to animate without touching texels.

Numbers (demo 80, 320 x 240 floor to the horizon, kestrel64): ~160 cells, ~320 triangles,
70-90 tile loads; 4.0 ms of CPU for the plane, of which 2.4 ms waiting for the RSP / RDP
(the CPU walk is ~1.5 ms). The first CPU-only version (CPU setup + clipping) took ~6 ms for
the same image. The kgfx output differs from it only in scattered sub-texel rounding.

Demo 80 (`demos/80_kart`) is a whole kart racer built this way, with original art: the circuit
is one plane (wrap outside), sky and hills are parallax strips, karts, trees and items are
depth-sorted scaled sprites with shadow batches, boost widens the field of view, the HUD uses
rotated glyphs and a rotating affine minimap (a second plane draw). Seven AI karts, three laps,
60 fps. It grew into a small game: four courses (circuit with cars, hills with cars and an
optional pseudo-3D road built from per-line raster layers, sky lanes with drones over clouds,
sea with boats and waves), a start menu (single race with track + class, or a championship over
the four tracks with points), and 2-player split screen (one plane draw per view, scissored).
1P 8-9 ms CPU, 2P ~11 ms, 4P 15-16 ms, 60 fps. Build with `-DK64_KART_TEST=<n>` to autostart:
course = bits 0-1, 2P = bit 2 (old), championship = bit 3, pseudo 3D = bit 4, menu = bit 5,
vehicle = bits 6-7 (0 AUTO, 1 CAR, 2 BOAT, 3 AIR), players = bits 8-10 (0 = use bit 2),
racer of player 1 = bits 11-13 (the other players follow it), select panel = bit 14,
battle = bit 15 (arena course, all humans on autopilot) with bots = bits 16-18 (index 0..4 =
8/16/24/32/40). Items (rocket, shield, boost, oil, mine, magnet) come from item boxes; BATTLE
mode: 3 balloons each, last one standing wins; far racers (screen scale < 0.2) are drawn as one
colour dot batch, the AI is staggered over frames.

## Raster effects (`k64/raster.h`, `src/gfx/raster.c`, demo 81)

The 16-bit consoles changed scroll registers, palettes and windows between scanlines (Mega Drive
per-line / per-column scroll, SNES HDMA). On the N64 there is no beam to race: the same pictures
come from drawing a layer in horizontal bands, each band a TEX record of a blit list whose
source row and offset differ. The CPU fills a line table and writes 32-byte records; runs of
lines that scroll together merge into one record per horizontal copy; the RSP (k2d `BSTART`)
clips them, loads TMEM bands and writes the TEXRECTs. Nothing is drawn by the CPU.

| 16-bit trick | API |
|---|---|
| per-line H scroll (haze, water wobble, wavy text, fighting-game floor) | `k64_raster_layer` + `k64_raster_wave_x`, `k64_raster_floor` |
| line select / V scroll per line (reflections, squash, rolling) | `ln[i].sy`, `k64_raster_mirror`, `k64_raster_wave_y` |
| column scroll (waving flag, melting screen) | `k64_raster_columns` (16-pixel multiples) |
| mid-frame palette change (water below a line, per-band colours) | `ln[i].pal` (four TLUTs per source), `k64_raster_pal_from` |
| windows (iris / diamond wipes, letterbox, curtains, spotlight) | `k64_raster_window` + `k64_raster_iris / _diamond / _band`, inside or outside, solid (FILL) or translucent |
| backdrop gradient (HDMA colour) | `k64_raster_gradient` (2 x 2 dithered, one FILL per line) |
| palette fades | `k64_pal_fade` (towards any colour); `k64_pal_cycle` (plane.h) cycles |

Sources are CI8 images (rows 16-byte aligned, at most 1024 bytes wide) that wrap both ways.

Wide layers (> 1024 texels): the RDP's SET_TEXTURE_IMAGE / SET_TILE_SIZE / LOAD_TILE width fields
(10 bits, width - 1) and the texture coordinates of a TEXRECT (s10.5) cannot express a row longer
than 1024 texels, so a wider image draws garbage (seen at 1600 and 2048). The baker cuts it in
vertical strips, each an independent CI8 image with its own pitch, all sharing one palette:
`k64bake.py tex wide.png wide.k64st --format ci8 --strips 1024` (CMake: `TEXTURES
name=wide.png:ci8+strips1024`; strip width a multiple of 16, <= 1024; 512 keeps the pitch a power
of two, the fast LOAD_BLOCK path). Blob `.k64st`: `'K6SP'`, u16 width, height, strip_w, strips,
u32 reserved, u32 offset[strips] (from the blob start, 16-aligned), then one `.k64t` CI8 blob per
strip. At run time `k64_raster_wide_blob(&w, blob)` parses it (no copy, `K64_RASTER_MAX_STRIPS` =
8, so up to 8192 texels) and `k64_raster_layer_wide(&rs, &w, ln, y0, y1, alpha)` has the same line
semantics as `k64_raster_layer`; a span crossing a strip boundary becomes one record per strip
(the RSP clips each to the view). No runtime conversion. Palettes: `w.tlut[0..3]`. The plain
`k64_raster_layer` / `k64_raster_columns` assert on a pitch above 1024. Demo 96 scrolls a 2048
and a 1600 layer across the boundaries with per-line offsets and compares every pixel with the
strip data (SoftRDP and GPU-RDP agree).
Opaque layers go in COPY mode (4 pixels per clock, TLUT alpha 0 = transparent); a layer with
alpha < 255 goes 1-cycle with PRIM alpha. The translucency colour is one PRIM per list, so a new
alpha / window colour flushes the pending records (`k64_raster_flush`, also when the record
buffer is full). After a flush the CPU RDP trackers are reset (`k64_rmode_forget`,
`k64_tex_tmem_forget`), so CPU drawing (text, `k64_2d_blit`) can follow in the same frame.

Sprite flash mode (`k64_2d_mode_flash(rgba)`, `k64/sprite.h`): the sprite's silhouette in one
colour, texel alpha x colour alpha. White over the sprite = hit flash, black flattened = shadow.

Demo 81 (`demos/81_raster`, original procedural art), three scenes joined by iris / diamond /
curtain wipes: a sunset lake (gradient sky, sun window, two parallax layers, their rippling
mirrored reflection in a darker palette, the sun's translucent reflection, palette fade to
dusk), a night arena (heat haze, a 90-line floor stretched from 64 rows with per-line speed,
robots with flash shadows and hit flashes, letterbox), a flag (column scroll, wavy title, a
translucent spotlight outside a moving circle). kestrel64, 60 fps in all three; CPU time for
records + RSP expansion: lake 3.2 ms (680 records, 2 flushes, 1.6 k list words), arena 1.7 ms
(490 records), flag 2.4-3.0 ms (700-1050 records: the spotlight is two rects per line).

Pitfall: k2d RECT / FILL records are emitted as given. FILL draws inclusive ends, the 1-cycle
RECT exclusive ones, so a one-line translucent rect needs `b = y + 1` (the first spotlight came
out as stripes). raster.c writes each kind correctly; RECT / FILL are not clipped to the view.

## Pitfall found on the way

`vadd` adds the VCO carry: initialising a constant with `vadd vones, vzero, k` at task start
picked up the carry left by the previous task (k2d's own `vaddc` in phase C) and made it 2 in
some lanes. Constants are set with `vor`.

## Big sprites (`k64/bsprite.h`, 2026-11-15)

Sprites of any size (64 x 64, 112 x 124, 128 x 128 and more), each frame with its own CI8
texels, drawn through the same k2d blit list as everything else in `k64/raster.h`. The CPU writes
one 32-byte TEX record per sprite (`k64_bspr_draw`); the RSP loads the texels into TMEM band by
band (rows = 2048 / pitch per band, the TLUT in the rest), clips them to the view and emits the
texrects. Opaque sprites use COPY mode (4 texels per clock). Nothing is converted at run time:
the blob is relocated once (`k64_bspr_sheet_init`) and the records point into it.

The k2d microcode is full (4088 of 4096 IMEM bytes), so the sprite path is the existing TEX kind
with no ucode change. What that fixes in the design:

- **Flip is baked.** COPY mode cannot draw mirrored, so `"mirror": "h"` (also `"v"`, `"hv"`) in the
  manifest bakes the mirrored copies of every frame into the sheet and `K64_BSPR_FLIP_H` just
  picks that block of frames. It costs texel memory (x2 per mirror) and nothing at run time.
- **Palettes are TLUTs.** Frames are CI8 with one 256-colour TLUT per sheet (index 0
  transparent) plus any number of swaps (`"swaps"`: hue / sat / val shifts, optionally only for
  colours in a hue range) selected per sprite with `pal`: team colours, a lava golem, hurt flash,
  night. CI4 multi-palette sheets are not supported (CI8 + swaps instead).
- **Record**: `k64_k2d_blit_t` (32 bytes): `tex | K64_K2D_TEX [| K64_K2D_XLU]`, `tlut`, screen
  x / y of the trimmed box, w / h, `c[0]` pitch, `c[1]` = 2048 / pitch, `c[2]` = log2 pitch.
  Sprites outside the view are dropped on the CPU before they cost a record; the rest is clipped
  by the RSP.

Baker: `k64bake.py sheet manifest.json out.k64bs [--ids out.h]` (`tools/k64sheet.py`), or
`SHEETS name=manifest.json` in `k64_add_rom` / `k64_add_assets`. Manifest: `frames` (list or
name -> file), `colors` (up to 255), `trim` (crop to the opaque box, the frame keeps its canvas
offset), `pitch` (`auto` / `tight` / `pow2`), `swaps`, `mirror`. The palette is a weighted
k-means in Lab seeded by median cut; alpha < 128 is transparent; no dithering. Blob layout:
header of the file `k64sheet.py`.

Art for the demo is procedural (`demos/common/sprgen.py`: a numpy SDF renderer with lighting,
AO, rim light and outline, supersampled; `sprchars.py`: hero, golem, slime, beetle, coin
animations; `sprback.py`: parallax layers), no third-party art; `demos/108_bigsprites/art/gen.py`
regenerates the PNGs.

**Demo 108** (`demos/108_bigsprites`): a four layer parallax (raster layers, gradient sky), hero
64 x 78 (idle 6, run 8, jump 3, hurt 2 frames, 2 swaps), golems 112 x 124 (+ lava swap), slimes,
beetles, coins, about 30 sprites per frame of which about 13 visible, autopilot. Prints a pixel
check (486 sprite texels through the palette, 0 wrong) and PASS. kestrel64, no cache cost:
CPU 1.4 ms per frame (scene + records; the 240-line dithered gradient is a good part of it), RSP
expansion 0.5 ms (44.6 k modelled cycles per frame, `prof_rsp.py --timing`), RDP about 3.7 ms
estimated (`rdpframe.py`: 469 prims, 243 k px, no redundant texture loads).

Gaps: records are 32 bytes (a 16-byte one would need a new ucode); no scale / rotation (use
`k64/sprite.h`); no skip of the TMEM reload when two consecutive records use the same frame;
mirrors cost texel memory.

## Additive records and 2D lights (k64/light2d.h)

`k64_raster_additive(r, true)` switches the translucent record kinds (2 texture, 4 rect) of a raster context from alpha blend to additive (`pixel * a + memory`, FORCE_BLEND, no divide); `k64_raster_rect` draws a translucent / solid rect (a darkness layer). `k64_light2d_*` bakes CI8 soft discs at init and draws one record per light: the palette ramps black -> colour x intensity (16 cached palettes), so lights add up over the darkness layer. All of it is RSP-expanded blit-list work; the CPU writes 32 bytes per light.
