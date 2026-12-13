# Megatextures

One large unique texture (typically a terrain's whole ground: hand-painted or generated, with
lighting baked in) that never fits RDRAM, let alone TMEM, streamed from ROM in TMEM-sized pages.
API: `include/k64/megatex.h`, code: `src/gfx/megatex.c`, baker: `tools/k64megatex.py`
(`k64bake.py megatex`), demo: `demos/68_megatex`.

## Format (`.k64mt`)

The baker takes a square image whose side is `tile x 2^k` and builds a mip pyramid (2x2 box
filter) down to a single page. Every level is cut into pages of `tile x tile` texels; a page
stores `(tile + 1)^2` texels, the extra column and row copied from its right / bottom neighbour
(the image edge repeated on the last page). With the gutter, bilinear filtering at a page border
reads the texel the neighbour page starts with, so pages join without seams while each page is
drawn clamped (no wrap, no shared TMEM).

Each page is a self-contained TMEM image: lines padded to 8 bytes, then (CI formats) its own
16 / 256-colour RGBA5551 palette quantised for that page only. Per-page palettes are what makes
CI4 usable for a whole terrain: 32x32 texels rarely need more than 16 colours to look right.

```
header (64 bytes, big-endian)
  0  'K6MT'   4 u16 width   6 u16 height   8 u16 tile   10 u16 stored (tile + 1)
  12 u8 fmt   13 u8 siz     14 u8 tlut/16  15 u8 levels
  16 u16 line_bytes  20 u32 pix_bytes  24 u32 page_bytes  28 u32 npages  32 u32 data_off
pages: level 0 row-major, then level 1, ...; level L has max(1, (width / tile) >> L) per side
page:  pixels | pad to 8 | TLUT
```

| 2048x2048 source, tile 32 | page bytes | ROM | level-0 PSNR | bake |
|---------------------------|-----------:|----:|-------------:|-----:|
| CI4                       | 824        | 4.3 MB | 34.5 dB | ~7 s |
| CI8                       | 1832       | 9.5 MB | 38.1 dB | ~5 s |
| RGBA16                    | 2376       | 12.4 MB | 38.1 dB (5551) | — |

7 levels, 5461 pages. CI4 and CI8 look alike on the demo terrain once filtered; CI4 halves
the ROM, the RDRAM per slot and the DMA per page. `--preview prefix` writes the decoded level 0.

CMake: `k64_add_rom(... MEGATEX "name=image.png:--tile 32 --fmt ci4")` bakes into the ROM
section; the C symbol `name` is the blob's PI address.

## Runtime

**Selection.** The texture lies on a flat quadtree over world x / z (`origin`, `texel` world
units per level-0 texel). `k64_megatex_update` walks it from the top page: nodes outside the
frustum (box `y_lo..y_hi`) are dropped, a node is refined while one of its texels would cover
more than `lod_bias` pixels (`texel x 2^L x focal > lod_bias x distance`), until `max_nodes`. With `lod_min` > 0 the bias adapts, as in the original megatexture demo. An
update that ran out of nodes or slots raises it by 2^(1/32). One with room lowers it by
2^(-1/128), never below `lod_min` (`st.lod`, `st.capped`). The picture stays as sharp as the
budgets allow, and the refinement is never cut off midway through the draw order.
Result: `mt->nodes`, one per drawn square, and a per-level-0-tile level map
(`k64_megatex_level_at`) for crack-free geometry.

**Fallback.** A node whose page is not resident binds the nearest resident ancestor and gets
its sub-square in that page (`s0`, `t0`, `size`, s10.5). The top `pin_levels` levels (default 2:
5 pages) are read at init and never evicted, so a node always has a page: no holes, only blur
while streaming.

**Streaming.** Missing pages are sorted by (gap between the wanted and the shown level,
then distance) and queued on a `k64/piq.h` queue, up to `dma_budget` bytes per update (at
least one page) and 16 in flight, into a free slot or the least recently used resident one.
A slot bound by the current or the previous update is never evicted, so `update` can run
while the previous frame is still on the RCP. The queue only advances when polled: call
`k64_megatex_poll` while the CPU waits (demo 68 polls while it waits for the RSP);
`k64_megatex_flush` waits for everything (tests, loading screens).

**Drawing.** One `k64_mat_t` per slot is built at init (texture at TMEM 0, clamped,
`mat_flags` added): `k64_megatex_bind` is one `k64_mat_bind`. Demo 68 draws every node as a
4x4-quad height-map patch (25 vertices in one `VTX`, 16 `TRI2`); the vertices of an edge shared
with a coarser neighbour are moved onto that neighbour's edge (height interpolated between its
vertices), so there are no cracks between levels. Texture coordinates: `s = s0 + size x u`.

## Surface mode (demo 70)

`k64_megatex_update_surfs(mt, surf, order, count, viewproj, eye, focal)` walks the tree once
per flat surface instead of once over a terrain: the texture is an atlas of the scene's images,
and each `k64_megatex_surf_t` maps its texel rectangle `s0..s1 x t0..t1` to world space by
`o + s x ds + t x dt`, with a front normal `n` (zero = two-sided). Per surface, in `order`
(the caller's draw order):

- back-facing (eye behind the plane through `o`) is skipped;
- the walk starts at the finest level whose single node holds the whole rectangle (the levels
  above would only shrink to it);
- a node is clipped to the rectangle and tested in texel space: the frustum planes are
  rewritten per surface as `a + b s + c t` (planes the parent was wholly inside are skipped),
  the distance is exact when ds is perpendicular to dt (else the world box), refined on the
  squared distance (the square root only for emitted nodes) by the longer texel axis;
- emitted nodes carry `surf` and are contiguous per surface; the level map (`level_at`) is not
  kept in this mode.

The caller draws its own polygons clipped to each node's square (demo 70: Sutherland-Hodgman
on s/t, polygons wholly inside a node copy their world positions rounded at start-up).

## Budgets (demo 68)

| item | value |
|------|-------|
| RDRAM slots | 320 x 824 B = 257 KB (K64_ZONE_TEX); per-slot material + texture, per-page slot index (heap) |
| pinned | 5 pages (levels 5, 6) |
| DMA per update | 16 KB budget = 19 CI4 pages |
| nodes | <= 256 (157-189 seen in flight) |
| vertex buffer | 256 x 25 x 16 B = 100 KB |

## Measured (kestrel64, not hardware)

- Self-test: marker view converges in 3 updates (24 nodes, 29 pages resident); four
  teleports after a drop: 44 updates in all, 398 evictions, 597 KB read, never starved.
- Flyover at ~1.9 km over the map: 157-189 nodes, steady state 360-600 B of DMA per frame on
  average (bursts up to the budget when turning), 0-1 fallback nodes.
- CPU: `k64_megatex_update` 1.5-1.7 ms per frame (tree walk, culling, sort, queueing); the
  demo's patch build + list ~4.4 ms at 189 nodes (~23 us per node). Was ~6.5 ms: heights now
  read straight from the height map rows with integer x/s/t, vertices stored as four words,
  and the 16 TRI2 of a patch recorded once and copied per node (total CPU at frame 575:
  8127 -> 6075 us, RSP unchanged).
- RSP + RDP: 22-26 ms per frame for ~5.5-6k textured fogged triangles (2-cycle), one TMEM
  load per node. The demo records frame N+1 (update + patch build) while the RCP draws frame
  N, so the CPU time is hidden: 19-20 ms left to wait at frame 575. `ab_stats.py` over 120
  fields: 33.4 ms per flip, RSP running 73% of the time, RDP busy 31%, ~3.4k triangles drawn
  per flip: the RSP (kgfx triangle setup) sets the pace, two fields per frame.
  Triple buffering (2026-10-30): with two buffers the RCP sat idle from the end of a frame to
  the vblank that freed the next buffer. Three buffers: 33.4 -> 24.1 ms per flip (30 -> ~42
  fps, the demo's counter 42-44), RSP running 98%, RDP busy 35%; self-test PASS.

- Demo 70 (chapel of the N64 Megatextures Tech Demo, 108 surfaces, 4096^2 CI8 atlas, 8 levels,
  21845 pages, 40.9 MB ROM, no Z buffer: surfaces sorted like the original): self-test view
  converges in 31 updates. Nave tour at 59 fps (vsync cap), 220-310 nodes, ~480 tree nodes
  visited, 540-840 triangles. CPU per frame 11.7 -> 7.4 ms: update 5.0 -> 2.9 ms (start level,
  centre/extent box + masked frustum, squared refinement test), record 6.7 -> 4.5 ms (baked
  polygon boxes, world positions rounded once, inlined clipping) and `k64_mat_bind` sending a
  material block up to 256 bytes without scanning it for SYNC_FULL. The VR4300 FPU does not
  pipeline (mul.s 5 cycles): the walk's cost is its FPU operations per node.

- Demo 70 against the original ROM (kestrel64, 120 fields, `ab_stats.py --raw`, frames counted
  by SYNC_FULL; the msPerFlip column counts per-field origins in 480i). The original runs at
  640x480 with the Expansion Pak, 2048 RGBA16 tiles, and an adaptive LOD bias that sinks to 0
  (texel <= 1 px). Our `lod_min` 1.0 is the same rule.

  | ROM | fps | tris / frame | TMEM loads / frame | RDP gclk / 60 frames (pixel / tmem / sync / fill) | RDP busy |
  |-----|----:|-----:|-----:|-----:|-----:|
  | original, 640x480, RGBA16 | 30 | 842 | 462 LOAD_BLOCK | 86.6M (74.7 / 7.5 / 4.4 / 0) | 69% |
  | 70_chapel_hi16, 640x480, RGBA16 | 30 | 1598 | 636 LOAD_BLOCK | 51.6M (28.6 / 11.9 / 6.0 / 5.0) | 41% |
  | 70_chapel_hi, 640x480, CI8 | 30 | 1561 | 681 LOAD_BLOCK + TLUT | 49.9M (28.5 / 10.6 / 5.8 / 5.0) | 40% |
  | 70_chapel, 320x240, CI8 | 60 | 724 | 663 | — | 44% (LOAD_TILE) |

  The original sets no Z image: its triangles are TRI_TXTR_Z but its other modes never compare
  or update depth (zCmp = zUpd = 0), and it never clears the screen. Its pixel cost is its
  blender reading the framebuffer for every pixel (imRd = 26.6M pixels written); ours writes
  opaque (imRd 0) and clears the colour buffer (fill). So no Z buffer on our side either;
  `CHAPEL_ZBUF` adds one: 116.8M gclk, RDP 93% busy, with the 640x480 Z clear and Z reads.

  Pages were loaded with LOAD_TILE (~706 clocks per load against ~270 for the original's
  LOAD_BLOCK: TMEM 28.9M gclk). The baker now stores odd rows in TMEM order and the page goes
  in with one LOAD_BLOCK (`K64_TEX_BLOCK`, header flag 1): 10.6M. RGBA16 instead of CI8 saves the
  TLUT loads but not their clocks (sync, not tmem) and costs 1.3x the ROM.

  At 640x480 ours is CPU-bound: update 7.0 ms plus record ~14.8 ms at ~770 nodes, with lod
  settling at 1.33 because max_nodes is 1024. Page rebinds send only the load
  (`k64_megatex_bind_after`: no SET_OTHER_MODES / SET_COMBINE / SYNC_PIPE per node).

  Record (2026-10-30): a polygon clipped to a node box needs no edge intersections (one divide
  each) when it is a quad whose corners sit on its texel box (88 of the 198: clamp the corners)
  or when it holds the whole box (edge half-planes baked at init: the result is the box).
  70_chapel_hi at frame 255: CPU 22.8 -> 20.2 ms (record ~15 -> ~12.3 ms); 70_chapel 11.6 ->
  10.5 ms. The picture moves by at most one 5-bit step on 1.3% of the pixels (filtering of
  coordinates that now land exactly on the node edge). `queue_missing` keeps only the requests
  one update can issue (stable top-K instead of an insertion sort of all of them): same pages
  in the same order, the converging frames go 22 -> 29 fps.

  Walk in texel space (2026-10-30): per surface the six frustum planes are rewritten as
  `a + b s + c t` and the eye as (s, t, height); a node is then tested with its rectangle's exact
  support `|b| hs + |c| ht` (tighter than its world box) and, when ds is perpendicular to dt, its
  exact distance (other surfaces keep the world box). No world box per node: update 9.7 -> 7.3 ms
  (hi, frame 63), 4.7 -> 3.7 ms (320); same node counts within 1%, the altar view differs on
  61 pixels (one node's level). Next: fewer clipped triangles (we draw ~1.9x the original's).

## Pages from the SD card (demo 70_chapel_sd)

`cfg.read(ctx, dst, off, len)` replaces the PI: init reads the header and the pinned pages
through it, and `update` reads every page it issues there and then (resident on return, no
queue, no fallback while streaming; `dma_budget` still caps the bytes per update; a failed
read leaves the page unbound and counts in `st.read_errors`). `rom_blob` is then the offset of
the blob in the source. Demo 70_chapel_sd opens `chapel.k64mt` with `k64_sd_find` +
`k64_sd_open` (FatFs fast seek) and passes `k64_sd_pread`: 640x480, 2 MB ROM instead of
40.9 MB, self-test picture identical to 70_chapel_hi (159fc66b). kestrel64 answers SD reads
without latency, so its numbers say nothing about the cost: on a cart every page is a card
read into the cart SDRAM plus a PI copy, synchronous on the CPU. Measure on an SC64 /
EverDrive.

Runs: with a synchronous source (`cfg.read` or packed) an update sorts its requests by page
and reads each run of consecutive page indices (same level, consecutive x; packed: the bytes
from the first page's offset to the last page's end) with one call into `run` (`dma_budget`
bytes, at least a page), then copies or unpacks each page into its slot. `st.reads` counts
the source reads of the last update (PI DMA: one per page). 70_chapel_sd / _pk altar view:
832 pages in 662 reads (was 832), picture 159fc66b unchanged. Few long runs because the
requests of one update are the most wanted pages, scattered over the levels; prefetching
the neighbours would lengthen them, but only pays if a card read is costly (measure first).

## Per-field 480i (demo 70_chapel_fd)

`k64_display_cfg_t.per_field`: 640x480 interlaced output from 640x240 buffers, one field drawn
per frame, field 0's viewport half a line up (`k64_display_field_dy`). Same self-test view as
70_chapel_hi; over 120 fields in kestrel64 the RDP is busy 26.5% instead of 40.0% (RSP 43%
both). The tour was CPU-bound in kestrel64 (update + record, 33.4 ms per frame on both).
Then the record cache (below) took the CPU out: 60 fps at 640x480 on both, RDP busy 81% (hi)
against 55% (fd), RSP 81% on both, so kgfx triangle setup sets the pace next.

## Record cache per node (demo 70)

The demo's `record` (polygon clip to the node box + vertex build, ~46% of the CPU samples at
640x480) keeps each node's output: its vertices and its VTX / TRI words, in the list it just
wrote. The next record (the other list, while the RCP still reads this one) looks every node
up by surface, level and position; with the same square in its page and the same colour it
copies the vertices and the words, moving the VTX addresses by the distance between the two
vertex buffers (32-bit add, no carry into the command word), and emits the page bind as
usual. The self-test records the same view twice more, one in each direction, and checks every
node hit and the same picture. Tour at frame ~575 (kestrel64): CPU per frame 18.5 -> 8.1 ms, 29
-> 59 fps at 640x480 (`ab_stats.py` over 120 fields: 33.4 -> 16.7 ms per frame).

## Packed pages (demo 70_chapel_pk)

`k64bake.py megatex --pack` (CMake: add it to the MEGATEX options) packs every page alone with
k64pack (LZ4): header flag bit 1, then a table of npages + 1 u32 offsets, then the pages back to
back, each a .k64z or the raw page when packing would not shrink it. Init keeps the table in
K64_ZONE_HEAP (4 bytes a page: 87 KB for the chapel) and makes it absolute; `update` loads a
packed page synchronously (read of its packed bytes into a page-sized stage buffer, then
`k64_unpack` into the slot and a write-back for the RDP), like the `cfg.read` path, so both
combine (packed blob on the SD card). The chapel's CI8 atlas packs to 0.39x (RGBA16: 0.34x):
ROM 40.9 -> 15.7 MB, picture identical to 70_chapel_hi (159fc66b). In kestrel64 the update is
5.4 ms against 7.3 (hi, frame 63): no fallback nodes since a page is resident when issued; the
decode costs on the CPU (~1.8 KB per page, ~8 pages a frame at the 16 KB budget). On hardware
the PI read is synchronous too (~0.7 KB per page): measure before raising the budget.

## Open

- Hardware measurement (PI throughput with the queue, RDP time per node).
- ~~Sort nodes by slot~~ dropped 2026-10-30: in demo 68 only 0-1 nodes per frame fall back
  (frames 63-319), every other node binds its own page, so a sort saves no TMEM load; demo 70
  draws in painter order and cannot reorder. Was: fallback nodes sharing a page load TMEM once (one load per
  bound-page change in node order).
- Patch build on the RSP or cached per node for the terrain. Low value since triple buffering
  (2026-10-30): demo 68 is RSP-bound, CPU 4.5-5.2 ms per frame against 17-19 ms waiting for the RSP.
  (Demo 68; the surface mode of demo 70
  caches its record per node, above) (only rebuilt when the node or a neighbour level
  changes).
- Non-square / non-power-of-two sources. (Compressed pages: done, `--pack` above.)
