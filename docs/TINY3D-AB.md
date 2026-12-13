# tiny3d A/B: libdragon vs kestrel64-sdk

> The compat layer used for side B (`compat/`) is not part of the public release yet, so
> side B cannot be rebuilt from this repository. All figures come from the kestrel64
> emulator, whose RSP/RDP timing is not calibrated against hardware: read them as
> indicative.

Same tiny3d example sources, built twice:

- **A**: tiny3d on libdragon (preview branch, commit 43c67dc), official prebuilt
  toolchain (GCC 16.2, libdragon `.deb`), tiny3d's own RSP microcode.
- **B**: kestrel64-sdk with the compat layer (`compat/`, clang): libdragon's rspq/rdpq and
  tiny3d's API run on the CPU and drive the kgfx microcode (see MODELS.md §4).

Scenes: `00_quad`, `01_model`, `03_objects`. Same resolution (320×240, 16 bpp), same
filters, same assets (B loads the `.t3dm` / `.sprite` files unconverted).

## Patches

- Example sources: **none**, on either side.
- libdragon and tiny3d: **none**. Before kestrel64 b2aec21 every A ROM died at boot
  ("rspq_syncpoint_wait timed out"). The cause was the emulator: in threaded mode a
  CLEAR_HALT that landed between the RSP's `break` and its delayed halt was lost (see
  EMULATOR-NOTES.md). A temporary re-kick patch in libdragon confirmed the cause; with
  b2aec21 the unpatched ROMs give the same numbers.
- A prints one "VI WARNING: __vblank_interrupt outside of vblank period: 374" at boot (a VI
  interrupt still pending from before libdragon sets V_INTR). Harmless.

## Method

kestrel64 b2aec21 (build-static), `tools/ab_stats.py`: 3 s warm-up, then
`rdp.stats` over 120 fields. `msPerFlip` is guest time between framebuffer flips; RSP and
RDP busy are percentages of guest time. With `--timing` (`KESTREL_RSP_TIMING=1`) the
default scenes gave identical numbers (not investigated).
These are emulator figures: kestrel64's RSP and RDP timing models are not calibrated
against hardware yet.

## No-change check for compat refactors

A compat change meant to keep the output must keep every example's frames. Build the
previous commit and the new one with `-DK64_COMPAT_FIXED_DT=ON -DK64_LOGO=OFF
-DK64_BUILD_DEMOS=OFF` and compare `tools/t3d_hash.sh -b <dir> -f 60` (framebuffer md5 after
60 flips). The option fixes every clock an example can read: `display_get_delta_time()` =
1/60 s, `display_get_fps()` = 60 (04 and 16 print it), and `get_ticks*()` is a virtual clock
of 1/60 s per frame shown (09 and 11 animate by `get_ticks_us`). A frame then depends only on
its number, not on how long the CPU took. Stopping at an instruction count instead (`-n`)
shifts the animated scenes whenever the CPU cost changes. 23_hdr never reaches 60 flips
(NO-FB on both sides).

## Full run (2026-10-26)

`tools/t3d_ab.py <17 scenes> --bdir build-gcc --timing`, one batch. ms = per flip, RSP / RDP =
busy % of guest time (RSP: pipeline model, see below).

| Scene | ms A | ms B | RSP A | RSP B | RDP A | RDP B | tris A | tris B | diff |
|---|---|---|---|---|---|---|---|---|---|
| 00_quad | 16.68 | 16.68 | 6.8% | 0.3% | 4.9% | 7.0% | 2 | 2 | 1.6% |
| 01_model | 16.68 | 16.68 | 46.0% | 24.9% | 32.1% | 33.9% | 523 | 520 | 20.3% |
| 02_lighting | 16.68 | 16.68 | 19.6% | 12.4% | 11.7% | 13.6% | 271 | 270 | 8.7% |
| 04_dynamic | 16.68 | 16.68 | 112.0% | 13.9% | 64.9% | 65.0% | 307 | 302 | 35.7% |
| 05_splitscreen | 16.68 | 16.68 | 58.9% | 20.8% | 32.4% | 34.1% | 190 | 185 | 1.4% |
| 08_animation | 16.68 | 16.68 | 70.4% | 16.7% | 36.6% | 37.4% | 342 | 338 | 3.9% |
| 10_flipbook_tex | 16.68 | 16.68 | 62.4% | 14.9% | 46.4% | 48.4% | 327 | 324 | 11.4% |
| 11_segments | 16.68 | 16.68 | 43.0% | 43.8% | 18.4% | 20.4% | 981 | 967 | 13.5% |
| 12_uv_gen | 16.68 | 16.68 | 33.4% | 28.2% | 28.8% | 28.7% | 690 | 688 | 16.6% |
| 13_cel_shading | 16.68 | 16.68 | 33.5% | 5.7% | 19.9% | 18.4% | 148 | 148 | 7.0% |
| 14_outline | 16.68 | 16.68 | 39.5% | 16.2% | 29.9% | 28.7% | 439 | 437 | 6.5% |
| 15_pointlight | 21.30 | **16.68** | 114.7% | 86.1% | 33.9% | 43.5% | 695 | 731 | 23.8% |
| 16_light_clip | 16.68 | 16.68 | 45.8% | 26.8% | 35.5% | 35.6% | 577 | 578 | 20.4% |
| 17_culling | **83.51** | 91.00 | 74.0% | 71.5% | 22.9% | 20.1% | 9888 | 9716 | 14.3% |
| 20_mipmaps | 16.68 | 16.68 | 85.4% | 10.4% | 66.2% | 46.2% | 633 | 167 | (96.5%) |
| 21_fresnel | 16.68 | 16.68 | 41.3% | 32.9% | 27.3% | 27.1% | 792 | 787 | 9.5% |
| 23_hdr | 23.83 | **23.55** | 98.7% | 60.0% | 64.4% | 65.6% | 2101 | 2045 | 2.6% |

Same speed or faster on 16 of 17; B's RSP is lower everywhere except 11 (equal). Only
17_culling is slower (see below). 20_mipmaps is not comparable in this run: B showed scene
2/3 (no mipmaps, tunnel) while A was on 1/3, hence the triangle count and the diff (the
example only switches on L / R; not reproduced on 2026-10-31, B stays on 1/3).

20_mipmaps fixed 2026-10-31. Two compat / kgfx bugs, seen once B drew the same scene as A:
- No mip levels: t3d's GEOMMODE always passed tile 0, so the triangle command carried
  level 0 and the RDP never left the first level (the whole tunnel red, A shows the
  per-level colours). The t3d front end now passes the rdpq SOM's level count
  (`__k64c_rdpq_lods`) in the GEOMMODE tile field.
- Blue specks on triangle edges (670 px): kgfx normalised the RDP W to peak at 0x7FFF; the
  W the RDP extrapolates past a vertex (edge pixels, the LOD's next-line sample) wrapped
  s16 and the per-pixel divide gave a huge LOD (last level). tiny3d peaks near 0x4000;
  kgfx now does too (`srl minw, 2`, same instruction count; `k64_rdp_tri` likewise). 3 px
  left. Other scenes: 08_kgfx_room only rounding (0% of pixels off by > 24), t3d 01_model
  0.01%.
  `t3d_ab.py 20_mipmaps --bdir build-nologo --timing`: 16.68 / 16.68 ms, RSP 85.4 / 30.3%,
  RDP 66.2 / 66.0%, 633 / 625 tris.
- Open: B's 01_model shows thin green slivers on the gear teeth's side faces seen edge-on
  (present before the W change; A's capture is at another angle, not compared yet).
  Default `t3d_ab.py` frame: 0 green pixels in both A and B. RDP dumps show shade-overshoot slivers
  in both (A 63/509 tris, B 80/536 with overshoot > 64), so it is a pose-dependent sliver
  artefact, not a systematic kgfx shade bug. Low priority; recheck if a game shows it.

## Re-run 2026-10-31 (current kgfx, build-gcc)

| Scene | ms A | ms B | RSP A | RSP B | RDP A | RDP B | tris A | tris B | diff |
|---|---|---|---|---|---|---|---|---|---|
| 00_quad | 16.68 | 16.68 | 6.8% | 8.4% | 4.9% | 6.9% | 2 | 2 | 5.6% |
| 01_model | 16.68 | 16.68 | 46.0% | 32.4% | 32.1% | 33.9% | 523 | 520 | 20.3% |
| 03_objects | 16.68 | 16.68 | 60.3% | 44.0% | 19.3% | 18.9% | 889 | 886 | 8.3% |
| 17_culling | 83.42 | 91.00 | 73.9% | 72.0% | 22.9% | 19.9% | 9876 | 9626 | 15.3% |

Same ms everywhere, but B's RSP busy went up on the light scenes (00: 0.3 → 8.4%, 01:
24.9 → 32.4%, 03: 40.6 → 44.0%). Bisected to 504e8c3 (2026-10-27, hardware fix: no
DPC_START / DPC_END while a SYNC_FULL runs): 504e8c3^ gives 0.3% / 24.9%, 504e8c3 gives
8.4% / 32.4%. The compat's `rdpq_detach_show` ends each frame with a non-blocking
SYNC_FULL, so the first `flush_out` of the next frame spins in `flush_pub_start` until the
RDP has finished the previous frame. That is waiting, not work, but it removes the RSP/RDP
overlap across the frame boundary; it costs nothing when the RSP is the limit (17 is
unchanged at 91.00 ms) and would cost frames in a scene heavy on both.

Pending fix (kgfx, IMEM 4088/4096, so space must be freed first): while RING_SYNCF is
busy, `flush_out` keeps DMAing into the ring without publishing (RING_PUB stays behind)
and only waits when it must, at a block switch (publish the old block's tail first, START
it if it never was) and in `flush_publish` at the end of the task. Measure 00/01/03/17
RSP cycles before / after; hardware check with t3d_01_model (the case 504e8c3 fixed).

**Done 2026-10-31** (build-nologo, `--timing`): `flush_out` with a half to send no longer
waits for a busy RDP (SYNC_FULL running or START not latched): it DMAs the half and leaves
RING_PUB behind; `flush_publish` (END), `rdp_syncf` and a ring block switch (`flush_next_block`
loops through `flush_wait` until the tail is published) still wait. +4 instructions, 2 paid by
filling two delay slots: IMEM 4096/4096. Pixels identical on all four; ms unchanged.

| Scene | RSP B before | after |
|---|---|---|
| 00_quad | 8.4% | 6.7% |
| 01_model | 32.4% | 25.2% |
| 03_objects | 44.0% | 37.1% |
| 17_culling | 72.0% | 72.2% (91.00 ms both) |

Self-tests 21, 23, 34, 38, 40, 46, 47, 69 pass. Hardware check with t3d_01_model still open.
IMEM is now full: the next kgfx change must free space first.

Where space can come from (resident image, 2026-10-31, sizes from `build-nologo/ucode/kgfx.lst`):
the cold overlay ends at 0x5F4 and the VTX slot at ~0x7C4, so ~460 B of the slot are unused by
it. `cmd_cull` (188 B resident, 0x0C0) is used only by demo 08 (tiny3d lists never send it):
moving it into the cold overlay frees 47 resident instructions, at the price of a cold load
(and a VTX reload) per CULL in 08-style lists. Measured (`prof_rsp.py --timing --fields 30`):
08 runs ~50 CULLs per field, each right after a VTX; cmd_cull is 4.0% of its RSP cycles
(101k / 2.55M). Two overlay DMAs per CULL (~1.2 KB VTX reload) would cost ~30k cycles per
field against ~3.4k now (~+35% RSP for 08): rejected, cmd_cull stays resident. Next
candidates by size: `cmd_viewport` sub-op decode (52 B), `ci_loop` / `il_loop` (76 B, colour
index input paths). What the freed space would buy for 17_culling is not known yet: it is
setup-bound with every block in use, so it needs a cheaper setup, not a skipped one.

## Full run 2026-10-31 (all 27 compat examples, build-nologo, `--timing`)

| Scene | ms A | ms B | RSP A | RSP B | RDP A | RDP B | tris A | tris B | diff |
|---|---|---|---|---|---|---|---|---|---|
| 00_quad | 16.68 | 16.68 | 6.8% | 6.7% | 4.9% | 6.9% | 2 | 2 | 5.6% |
| 01_model | 16.68 | 16.68 | 46.0% | 25.2% | 32.1% | 33.9% | 523 | 519 | 20.3% |
| 02_lighting | 16.68 | 16.68 | 19.6% | 12.5% | 11.7% | 13.7% | 271 | 270 | 8.7% |
| 03_objects | 16.68 | 16.68 | 60.3% | 37.1% | 19.3% | 18.9% | 889 | 886 | 8.3% |
| 04_dynamic | 16.68 | 16.68 | 112.0% | 14.4% | 64.9% | 65.0% | 307 | 302 | 35.6% |
| 05_splitscreen | 16.68 | 16.68 | 58.9% | 21.1% | 32.4% | 34.1% | 190 | 185 | 1.7% |
| 06_offscreen | 16.68 | 16.68 | 95.3% | 29.6% | 40.0% | 40.9% | 384 | 382 | 8.8% |
| 07_skeleton | 16.68 | 16.68 | 58.7% | 12.1% | 38.8% | 32.6% | 268 | 262 | 10.5% |
| 08_animation | 16.68 | 16.68 | 70.4% | 16.9% | 36.6% | 37.4% | 342 | 338 | 3.9% |
| 09_anim_viewer | 16.68 | 16.68 | 36.5% | 10.8% | 23.7% | 17.0% | 270 | 270 | 12.3% |
| 10_flipbook_tex | 16.68 | 16.68 | 62.4% | 15.2% | 46.4% | 48.4% | 327 | 324 | 11.5% |
| 11_segments | 16.68 | 16.68 | 43.0% | 44.4% | 18.4% | 20.4% | 981 | 968 | 11.2% |
| 12_uv_gen | 16.68 | 16.68 | 33.4% | 28.6% | 28.8% | 28.7% | 690 | 688 | 16.6% |
| 13_cel_shading | 16.68 | 16.68 | 33.5% | 5.7% | 19.9% | 18.3% | 148 | 148 | 6.9% |
| 14_outline | 16.68 | 16.68 | 39.5% | 16.4% | 29.9% | 28.8% | 439 | 437 | 6.4% |
| 15_pointlight | 21.30 | **16.68** | 114.7% | 85.0% | 33.9% | 42.4% | 695 | 679 | 4.0% |
| 16_light_clip | 16.68 | 16.68 | 45.8% | 27.2% | 35.5% | 35.5% | 577 | 577 | 19.4% |
| 17_culling | **83.42** | 91.00 | 73.9% | 72.2% | 22.9% | 19.9% | 9876 | 9627 | 15.0% |
| 18_particles | 16.68 | 16.68 | 19.5% | 17.0% | 28.4% | 30.4% | 59 | 59 | 20.1% |
| 19_particles_tex | 16.68 | 16.68 | 14.6% | 7.0% | 8.6% | 10.5% | 0 | 0 | 19.5% |
| 20_mipmaps | 16.68 | 16.68 | 85.4% | 30.3% | 66.2% | 66.0% | 633 | 625 | 29.4% |
| 21_fresnel | 16.68 | 16.68 | 41.3% | 33.5% | 27.3% | 27.1% | 792 | 787 | 9.1% |
| 23_hdr | 23.83 | **21.53** | 98.7% | 66.5% | 64.4% | 71.6% | 2101 | 2037 | 2.6% |
| 96_animtest | 16.68 | 16.68 | 63.0% | 42.6% | 30.7% | 29.8% | 1094 | 1089 | 15.9% |
| 97_cliptest | 16.68 | 16.68 | 8.8% | 5.2% | 92.6% | 92.8% | 27 | 24 | 15.3% |
| 98_depthtest | 16.68 | 16.68 | 49.9% | 6.8% | 22.9% | 24.8% | 2 | 2 | 0.8% |
| 99_testscene | 16.68 | 16.68 | 51.2% | 58.2% | 30.7% | 32.8% | 1484 | 1478 | 0.3% |

25 of 27 tie at 60 fps, B faster on 15_pointlight (60 vs 47 fps) and 23_hdr; B slower on
17_culling (RSP triangle setup, above). 06_offscreen was 26.69 ms in this run (K64V video
decoded on the CPU); with the kvid RSP decode (same day) it is 16.68 ms, image diff = video
frame phase. B's RSP busy is lower on 24 of 27.

## Earlier figures (2026-10-22 .. 26)

`tools/t3d_ab.py <scene> --bdir build-gcc --timing` (B built with GCC 16.2 like A). RSP busy
here is the kestrel64 pipeline model (`KESTREL_RSP_TIMING=1`: SU/VU dual issue, stalls, DMA
wait) over guest time. The model only reports: the emulated RSP still advances one
instruction per cycle, and that is what sets ms/flip. With dual issue a microcode can take
fewer modelled cycles than instructions (both sides run at IPC ~1.3), so a modelled RSP
under 100% does not mean the emulated frame was not RSP-bound.

| Scene | ms/flip A | ms/flip B | RSP A | RSP B | RDP A | RDP B | tris/flip A | B | image diff |
|---|---|---|---|---|---|---|---|---|---|
| 03_objects (50 actors) | 16.68 | 16.68 | 60.3% | 40.6% | 19.3% | 21.5% | 889 | 886 | 6.1% |
| 03_objects, 250 actors (`--pad cright --warmup 5`) | 48.83 | **41.71** | 85.9% | 79.8% | 26.5% | 32.5% | 4355 | 4378 | 21.3% |
| 17_culling | **83.42** | 91.00 | 73.9% | 76.7% | 22.9% | 20.6% | 9876 | 9486 | 5.4% |
| 07_skeleton (text, builtin font; 2026-10-25, `--bdir build-hash`) | 16.68 | 16.68 | 58.7% | 12.1% | 38.8% | 32.7% | 268 | 261 | - |
| 09_anim_viewer (text, builtin font; 2026-10-25) | 16.68 | 16.68 | 36.5% | 10.7% | 23.7% | 17.0% | 270 | 269 | 12.4% |
| 14_outline (TTF font, wrap; 2026-10-25) | 16.68 | 16.68 | 39.5% | 16.0% | 29.9% | 28.0% | 439 | 448 | 11.1% |
| 12_uv_gen (vertex FX on the RSP; 2026-10-26, `build-hash`) | 16.68 | 16.68 | 33.4% | 28.2% | 28.8% | 28.7% | 690 | 688 | 16.6% |
| 13_cel_shading (CELSHADE + OUTLINE; 2026-10-26) | 16.68 | 16.68 | 33.5% | 5.7% | 19.9% | 18.4% | 148 | 148 | 7.0% |
| 14_outline (OUTLINE; 2026-10-26) | 16.68 | 16.68 | 39.5% | 16.2% | 29.9% | 28.7% | 439 | 437 | 6.4% |
| 18_particles (tpx → PARTICLES, 2000 rects; 2026-10-26) | 16.68 | 16.68 | 15.5% | 33.8% | 29.1% | 31.8% | 59 | 59 | 18.6% |
| 19_particles_tex (textured, 1000; 2026-10-26) | 16.68 | 16.68 | 9.7% | 14.6% | 8.6% | 9.7% | 0 | 0 | 14.8% |
| 18_particles (vector cut + viewport reject, `--timing`; 2026-10-26) | 16.68 | 16.68 | 19.5% | **16.9%** | 28.4% | 30.0% | 59 | 59 | 18.6% |
| 19_particles_tex (same, `--timing`; 2026-10-26) | 16.68 | 16.68 | 14.6% | **7.0%** | 8.6% | 10.1% | 0 | 0 | 14.8% |
| 15_pointlight (5 point lights, RSP 2 sets; 2026-10-26) | 21.30 | **16.68** | 114.7% | 84.7% | 33.9% | 42.4% | 695 | 679 | 4.0% |
| 16_light_clip (flat point light; 2026-10-26) | 16.68 | 16.68 | 45.8% | 26.8% | 35.5% | 35.5% | 577 | 578 | 18.7% |
| 21_fresnel (2026-10-26) | 16.68 | 16.68 | 41.3% | 32.9% | 27.3% | 27.1% | 792 | 787 | 9.5% |
| 23_hdr (exposure gain; 2026-10-26) | 23.83 | **23.28** | 98.7% | 60.0% | 64.4% | 65.8% | 2101 | 2022 | 2.6% |

The text rows run our own fonts and text (COMPAT-PLAN step 6): the image diff is the
different glyphs (own 8x8 builtin font, own TTF baking), not a rendering error.

- 03 under stress: B is 15% faster (A 48.8, B 41.7 ms). B's CPU is busy 28.5% of the time
  and waits on the RSP the rest.
- 17_culling: B is 9% slower. Both RSPs are saturated in the emulator (~1.04M instructions
  per field each); B needs ~9% more RSP instructions per frame (modelled cycles: +13%).
  The CPU is not the limit any more (busy 19%): every tiny3d vertex goes to kgfx once
  (1.00×, 12.9 per VTX), and the block cache replays all 243 object blocks without
  interpreting them. B's RSP time is ~59% triangle setup, ~29% vertex transform + lighting.
  RSP profile 2026-10-31 (`prof_rsp.py --timing --fields 30`): triangle routines ~60% of
  the cycles (tri_w2 13%, tri_s3 10%, tri 9%, tri_nz 7%, tri_nok 6%), vtx_iter 19.5%, light
  7%. The setup is branch-free (disabled shade / tex / z blocks are stored to scratch);
  skipping the unused ones needs IMEM that is not there (4088 / 4096 then; 4048 after the 2026-10-31 cut). Left as is; it would
  not help 17 anyway: every triangle there is textured, shaded and z-buffered (tile PNGs on
  the whole level), so no block is unused.
  Instruction counts (what bounds the emulator; `prof_rsp.py --fields 30`, 2026-10-31):
  vtx_iter 25.5%, light 9%, other VTX ~3% (~37% vertex); tri_w2 14.9%, tri_s3 11.9%, tri_nz
  8.7%, tri 7.6%, tri_nok 7.0%, sort ~3% (~58% triangle). vtx_iter is ~127 instructions per
  vertex pair, already scheduler-ordered; no cheap cut left in either loop without IMEM.
  Triangle cut 2026-10-31 (1/NZ x8 folded into the Newton-Raphson step, KGFX.md): −5
  instructions per drawn triangle, 17 −1.0% RSP instructions (`--fields 10`, normalized to
  the same work); frees 40 bytes of IMEM (4048 / 4096).
  Vertex cut 2026-10-31 (1/w x2 folded the same way, with -4W from the guard band): −3
  instructions per vertex pair (vtx_iter −2.4%), 17 −0.6% RSP instructions; IMEM 4032.
  Clip flags repacked the same day (VCC low byte = <= -W, high byte = >= W, so A and B
  come out with `andi`/`srl` only): −8 instructions per pair, vtx_iter 25.8% → 23.8% of
  17's RSP instructions; IMEM 4024.
  Where 17 loses (A-side profile, 2026-10-31): triangle setup + culling cost the same on
  both (A ~347 instructions per drawn triangle, B ~338). The gap is all vertices: B ~178
  instructions per vertex pair vs A ~120 (A lights inside the vertex loop, packs fewer
  flags, stores less). Next: cheaper fog, fewer vmov / stores, lighting in vtx_iter if
  IMEM allows.
  Not the vertex cache size (tiny3d 70, kgfx 32): over the same 10 fields A runs 26158
  vertex pairs (~2.0 frames), B 24486 (~1.92 frames), ~13.1k vs ~12.8k pairs per frame, so
  the compat batching re-transforms nothing extra. vtx_iter is VU bound (56 VU + 45 SU ops,
  modelled 60 cycles per pair); storing z and 1/w with ssv instead of 4 vmov models 66
  (store dependencies), 2 vmrg + 2 ctc2 models 67 (VCC latency): both rejected. 06_offscreen is not slower: 16.68 ms both (vsync), RSP
  busy A 95% / B 30%.
  Reading 17's ms: kestrel runs the RSP at one instruction per cycle (10 fields = 10.4M
  profile samples, never idle), so its A/B ms follow instruction counts, while the
  modelled dual-issue cycles (`--timing`, the hardware view) give RSP busy A 73.9% / B
  74.7%: ~1% apart. Scalar-only cuts lower kestrel's ms but not the hardware time; vector
  op cuts lower both.
- The 21% image diff of 03 under stress is not analysed: 250 animated actors and A / B are
  not frame-locked (the captured frames differ in time). Default scenes diff ~5-6%.

What closed the gap (each measured on 03 / 17):

| Change | Effect |
|---|---|
| Block cache keeps GEOMMODE / fog / projection state across replays (162e6e8) | 03 RSP 43.7 → 41.1%, stress 43.5 → 42.6 ms |
| Projection × model-view on the CPU, not in the microcode (7546d6a) | 03 RSP 41.1 → 40.6%, stress 42.6 → 41.7 ms; VIEWPORT / FOG back in resident IMEM |
| Block cache 64 → 1024 entries, hashed (41e6dc6; 17_culling has 243 blocks) | 17: 111.2 → 91.0 ms |

The RSP projection product (fdeab71, reverted) moved VIEWPORT and FOG into the clip overlay
to fit IMEM: each use then evicted VTX from the overlay slot. On the CPU the 4×4 product per
snapshot costs ~1% of a CPU that mostly waits for the RSP.

## Results (earlier, clang build)

Default scenes (vsync-limited):

| Scene | Side | ms/flip | RDP busy | RSP busy | tris/flip | RDP gclk/flip |
|---|---|---|---|---|---|---|
| 00_quad | A | 16.68 | 4.95% | 3.14% | 2 | 51.6k |
| | B | 16.68 | 6.97% | 0.22% | 2 | 72.7k |
| 01_model | A | 16.68 | 32.1% | 44.5% | 523 | 335k |
| | B | 16.68 | 33.9% | 34.6% | 520 | 354k |
| 03_objects (50 actors) | A | 16.68 | 19.3% | 64.4% | 889 | 202k |
| | B | 16.68 | 21.5% | 49.5% | 880 | 224k |

Stress: `03_objects` with C-right held (250 actors, `--pad cright --warmup 5`):

| Side | ms/flip | RDP busy | RSP busy | tris/flip | RSP time/flip |
|---|---|---|---|---|---|
| A | 50.05 | 26.2% | 100% | 4458 | 50.1 ms (11.2 µs/tri) |
| B | 69.03 | 19.8% | 60.3% | 4443 | 41.6 ms (9.4 µs/tri) |

Both render the same images (`build/a_*.png` vs `build/b_*.png`).

## Reading

- At the default load both sides hold 60 fps. B now spends less RSP than tiny3d's own
  microcode (01: 34.6% vs 44.5%, 03: 49.5% vs 64.4%) and a bit more RDP.
- Under stress A is RSP-bound (100%). B is CPU-bound: the compat interprets the rspq queue
  on the CPU (vertex unpacking, kgfx cache allocation, list building), ~15.5 µs of CPU per
  triangle (69 ms / 4443), and the RSP waits on it. CPU profile: triangle windows 56%, t3d
  command decode 16%, rdpq overlay 8%, render-mode updates 4%. The compat is built
  `-ffreestanding`, so `<string.h>` maps constant-size `mem*` calls to the compiler builtins
  (inlined word copies): that alone took the stress frame from 77 to 69 ms.
  Per triangle B's RSP time is 9.4 µs against tiny3d's 11.2 µs.
- The RDP side is close. B's `00_quad` frame costs 72.7k gclk vs 51.6k; both clear with
  fill rectangles, so the gap is elsewhere in the command stream (not investigated).

## Vertex loading in the compat

tiny3d loads up to 70 vertices into its own cache, kgfx keeps 32. The first compat made a
tiny3d vertex resident when a triangle missed it and extended the load only over adjacent,
free slots: in `03_objects` (50 actors) that was 1.9 vertices per VTX command (debug
counters: 136.8k VTX for 264k vertices over 120 fields), and each VTX has a fixed RSP cost.
Now triangles are queued per tiny3d
draw command and drawn in windows: a window takes triangles while their vertices fit in the
kgfx cache, loads every missing vertex at once (gathered from the tiny3d buffer, into
consecutive slots from a wrapping cursor, skipping the slots the window uses), then emits
the triangles in pairs. The images are pixel-identical to before; RSP time per frame
dropped 27..36%.

## What the compat needed to reach 60 fps

Before, B ran `01_model` and `03_objects` at 33.4 ms/flip: each frame was interpreted, then
the CPU waited for the RSP, then for the vblank. Now (commit 03d6c54):

- kgfx submissions are double-buffered and asynchronous; raw RDP always goes into a list;
- `rdpq_detach_show` (SYNC_FULL + callback) and rspq callbacks are deferred until their
  submission is done; `rspq_flush` does not wait when the RSP is busy;
- three framebuffers: `k64_display_show` writes `VI_ORIGIN` at once (one swap per field);
- one list-space check per batch of triangles in the t3d interpreter.

## Caveats

- kestrel64 sometimes dies mid-run while being driven over telemetry (about 1 in 5 runs,
  both sides, not reproducible with `--run`); `ab_stats.py` retries.
- No hardware numbers yet.
- `t3d_06_offscreen` (2026-10-31) plays its video through `compat/libdragon/src/video.c`:
  the `.m1v` is re-encoded at asset time to a K64V stream (`compat/tools/k64c_m1v.py`,
  ffmpeg + `tools/k64vid.py`, ~2 min for the 996-frame clip), decoded by the RSP (kvid,
  which also writes the RGBA16 frame) and drawn with `rdpq_tex_blit`. `video_next_frame`
  joins the compat lists in flight first; kgfx reloads itself on the next list. No MPEG-1
  decoder at run time; `video_seek` only to frame 0.
