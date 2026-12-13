# RDP command stream optimisation

Result of the ROADMAP phase "RDP command stream optimisation" (2026-11-05). Every item was
measured before / after with `kestrel64/tools/rdpframe.py` (one frame: commands, syncs and their
audit, TMEM loads, estimated HW cost) and with the RDP's own counters in demo 76
(`DPC_CLOCK`, `DPC_PIPEBUSY`, `DPC_BUFBUSY`, `DPC_TMEM`, GCLK at 62.5 MHz: us = clk * 2 / 125).
Those counters time the RDP itself, which a CPU `COUNT` read around a submit cannot.

Bench: `demos/76_rdpstress` (128 lit textured spheres, 16 materials over 8 textures in
RGBA16 / CI4 / RGBA32 / I8, opaque / fog / cutout / translucent / additive, plus 64 textured
rectangles through the CPU stream). It alternates NAIVE (index order, every sphere rebinds)
and SORTED (`k64_mat_sort_key`-style order + `k64_mat_bind_delta`).

## What changed

| # | Item | Change |
|---|---|---|
| 1 | 16-bit formats | `k64_vi_init` bpp 0 = RGBA16 (half the colour RDRAM traffic); Z stays 16-bit, compare / update per material flag (NOZ, ZREAD) |
| 2 | TMEM / TLUT | `cmds_load` (src/gfx/tex.c): a contiguous level loads with one `LOAD_BLOCK` + dxt instead of `LOAD_TILE`; `k64_mat_bind_delta` skips the load when the texture words match; sort by texture |
| 3 | Fill rate / order | `K64_OM_1C_FOG_SHADE` + `K64_CC_FOG_*`: fog without mips in 1-cycle (mat.c, model modes of demos 102/103/104); `k64_mat_sort_key` class order opaque 1C, opaque 2C, cutout, translucent |
| 4 | Syncs | CPU stream: a resident texture whose tile words are unchanged emits nothing (no `SYNC_TILE`); one `SYNC_FULL` per frame in the scenes (demo 76 has 4: its timing waits) |
| 5 | DPC submission | `k64_rdp_more` extends `DPC_END` every 256 words without spinning (skipped while a `DPC_START` is queued or a `SYNC_FULL` runs) |
| 6 | Combiner | combiners were already minimal per material; `k64_mat_bind_delta` now emits only the run of mode words that differ, so a bucket keeps one `SET_COMBINE` |

## Word layouts

Material block (`k64_mat_t.rdp`, built once by `k64_mat_init`, bound with one kgfx `OP_RDP`):

```
[0] SYNC_PIPE  [1] SYNC_LOAD  [2] SYNC_TILE          (texture load header)
    CI:  SET_TEXTURE_IMAGE tlut / SET_TILE 7 @0x100 / LOAD_TLUT / SYNC_TILE
    per level: SET_TEXTURE_IMAGE / SET_TILE 7 / LOAD_BLOCK texels,dxt  (LOAD_TILE if not contiguous)
               (SYNC_TILE between levels)
    per level: SET_TILE tile+i / SET_TILE_SIZE tile+i          <- m->ntex words end here
[n-3] SET_BLEND_COLOR 0x80   (CUTOUT only)
[n-2] SET_OTHER_MODES
[n-1] SET_COMBINE
```

`k64_mat_bind_delta(l, m, prev)`:

- same texture words `[3, ntex)` -> no load; the modes that differ go out behind one SYNC_PIPE;
- new texture -> `[0, ntex)` (its SYNC_PIPE also covers the modes) + the differing mode run;
- mode tails of equal length are compared word by word: only `[lo, hi)` of the differing words;
- geometry mode only when tri / tile / cull differ.

LOAD_BLOCK rule (tex.c): words per line `wpl = line / 8`, `dxt = ceil(2048 / wpl)`; exact when
`(h - 1) * (wpl * dxt - 2048) < dxt` (always for power-of-two lines), at most 2048 texels;
4 / 8-bit textures load as 16-bit, RGBA32 as 32-bit (the RDP splits it), YUV stays on LOAD_TILE.

1-cycle fog: `CYCLE_1 | FORCE_BLEND`, blender `FOG * SHADE_A + IN * (1 - A)` in both cycle
fields. FORCE_BLEND is required: without it the 1-cycle blender only mixes partly covered pixels
and writes the fog colour on fully covered ones. Image = 2-cycle fog but 10 edge pixels.

## Before / after

Demo 76, RDP counters (us per frame, averages over frames 8..63 of a phase):

| Stage | NAIVE clk | NAIVE tmem | NAIVE 2D | SORTED clk | SORTED tmem | SORTED 2D | SORTED syncs p/t/l (CPU 2D) |
|---|---|---|---|---|---|---|---|
| before (old sphere config) | 116230 | 2011 | 2400 | – | – | – | – |
| LOAD_BLOCK (2) | – | 678 | 1984 | – | – | – | – |
| config SPHERE 5, sort + delta (2) | 49382 | 678 | 1912 | 48370 | 81 | 1285 | 8 / 63 / 7 |
| 1-cycle fog (3) | 49382 | 678 | 1912 | 48370 | 81 | 1285 | 8 / 63 / 7 |
| tile skip (4) | 49449 | 678 | 1978 | 48311 | 81 | 1226 | 8 / 7 / 7 |
| chunked DPC_END (5) | 48862 | 678 | 1391 | 48312 | 81 | 1227 | 8 / 7 / 7 |
| mode-run delta (6) | 48862 | 678 | 1391 | 48301 | 81 | 1227 | 8 / 7 / 7 |

Demo 76 rdpframe, NAIVE (field 60) vs SORTED (field 300), final build: TMEM loads 265 vs 30,
syncs pipe/tile/load 192/263/191 vs 24/28/21, commands 7646 vs 5773 (SORTED was 5988 after
item 2, 5952 after 3, 5778 after 4). HW estimate 82.6 ms either way: the scene is span-bound
(per-line cost ~78% of the RDP time), state changes are a small share.

Other scenes, rdpframe at field 120 (HW estimate, ms; loads; syncs p/t/l):

| ROM | before | after | notes |
|---|---|---|---|
| 42_stress | 15.77; 0; 1/4/0 | 15.79; 0; 1/0/0 | fill-bound, tile syncs gone |
| 10_trex | 6.24; 3; 3/7/1 | 6.24; 3; 3/2/1 | |
| 08_kgfx_room | 9.68; 2; 3/3/1 | 9.68; 2; 3/1/1 | |
| 70_chapel | 6.22; 723; 362/727/362 | 6.23; 715; 358/715/358 | its tile "dups" have a LOAD_TLUT between them (real HW hazard, kept) |
| 104_city | 18.58; 60; 29/60/15 | 18.69; 60; 29/60/15 | +0.1 ms = more lines drawn at that field (10617 vs 10578); 1-cycle fog is free next to Z |

Reading: with Z on, 2-cycle costs nothing over 1-cycle on hardware (docs/RDP-MODES.md,
2026-11-04 sweep: the pipe waits on memory), so 1-cycle fog pays off on Z-less passes and
keeps the second cycle free. The big wins are TMEM (LOAD_BLOCK, sort + delta: -88% TMEM time
in demo 76) and the CPU stream (tile skip + chunked submission: the 2D pass -42% NAIVE, -4%
SORTED). Chapel's 715 loads per frame are inherent: every megatexture node is its own page and
the draw order is the painter's order (no Z), so there is nothing to sort or share.
