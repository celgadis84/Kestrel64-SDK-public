# tiny3d compat — architecture review and migration plan (2026-10-23)

Private working doc (compat/ is excluded from the public export).

## Today

`compat/` = API headers copied from the other SDK (~16k LOC, Unlicense) + some of its sources
(rdpq_tex, rdpq_font/paragraph, rdpq_xform, sprite, fgeom/fmath, ~4.5k LOC) + own code
(`rdpq.c` 1.1k, `rspq.c`, `rspq_cache.c`, display/dfs/joypad, libc ~0.5k) + tiny3d sources
(model/anim/skeleton/math/debug byte-identical, MIT) + own `t3d/src/t3d.c`.

Flow of `t3d_model_draw`: tiny3d code → `rdpq_mode_*` / `t3d_vert_load` / `t3d_tri_draw` write
**rspq words** into a queue (usually inside `rspq_block_*`) → on flush `rspq.c` interprets them
on the CPU (`interp`, block cache in `rspq_cache.c`) → `t3d_exec` unpacks `T3DVertPacked`, maps
the 70-entry vertex cache to kgfx's 32 slots (`flush_tris`) and emits `k64_kgfx_vtx/tri2`;
`rdpq_ovl_exec` turns rdpq words into raw RDP words → `OP_RDP` in the kgfx list → `k64_kgfx_run`.

Encode-to-rspq then decode-on-CPU is pure overhead and keeps a copy of the other SDK's model.

Example status: 26 ROMs build. Not built: 06_offscreen (video), 22/24 (C++ +
own RSP ucode: out of drop-in scope). Built but incomplete (vertex-FX stubs `t3d.c:775-786`):
12_uv_gen, 13_cel_shading, 14_outline (also cull invert), 21_fresnel, 99.

Perf (2026-10-22, TINY3D-AB.md): compat no longer CPU-bound — 03 stress B wins 15% at 28.5% CPU;
17_culling B loses 9% because its RSP runs 9% more instructions. Old "15 µs/tri CPU" figure is stale.
So the rewrite buys simplicity, independence and CPU headroom for uncached (animated/dynamic)
scenes; frame time only drops with kgfx work (interleaved VTX, bigger cache, tri setup = 59% RSP in 17).

## Target

Keep tiny3d public headers and its untouched sources. `t3d_*` and `rdpq_*` act **directly** on a
kgfx recorder (open list, or the block's sub-list). No rspq intermediate format.

- `t3d.c` direct: matrix stack in CPU + dirty flag; `t3d_vert_load` records (ptr, range), no copy;
  `t3d_tri_draw*` queues indices; object close emits `MTX` + `VTX` + `TRI2`.
- Interleaved `VTX` mode in kgfx (DMA the 32-byte pair, de-interleave in DMEM): removes unpack
  + 2 copies per vertex.
- Geometry plan precomputed once per object (70→32 windows + tri2 lists) at model load / block
  record, not on every interpretation (still valid for 04_dynamic: kgfx reads the live buffer).
- Blocks: `rspq_block_begin/end/run` record a typed, decoded list (prebaked kgfx sub-lists +
  state ops: matrix by pointer, light, mode); `run` resolves matrices/segments, emits `MTX`+`CALL`.
  Deterministic replacement for `rspq_cache.c` heuristics.
- rdpq: `rdpq_mode_*` compute SOM/CC on CPU immediately (keep render-mode logic) and emit via
  `k64_rdp_set_*`. `rdpq_tex`/`sprite`/`font` stay CPU-side on top of those primitives at first.
- Assets: `sprite_t` backed by `k64_tex_t`; pipeline with `k64bake`/`romfs`/`pack` instead of the
  other SDK's mkdfs/mkasset/mksprite.

Deleted: `rspq.c`, `rspq_cache.c`, rdpq interpreter (`rdpq_ovl_exec`, staging, `rec_*`) ≈1.2-1.5k
LOC; ~8-10k LOC of headers reduced to shims (cop0, joybus, vi, graphics, dragonfs, n64sys, most of rspq.h).

Backing SDK APIs: display→`vi.h`/`rdp.h`; joypad→`pad.h`; ticks→`timer.h`; malloc_uncached/
surface→`mem.h`; dfs/asset→`romfs.h`/`pack.h`; rdpq_set_*→`rdp.h`; sprite/tex→`tex.h`;
font→`font.h` (missing font64 format, styles, paragraphs, builtin); fm_*→`fmath.h`;
t3d VTX/TRI/MTX/VIEWPORT/fog/dir lights→`kgfx.h`; rspq_block→`k64_kgfx_call` (1 level only);
tpx→kgfx `PARTICLES`.

Missing in kgfx for full t3d: interleaved VTX, 70-entry cache (has 32), RSP matrix stack, point
lights (CPU `light_cpu` today), vertex FX (cel/outline/fresnel/UV offset), cull invert, lighting
modes, depth offset, alpha-to-tile, segments.

Risks: block semantics (mutable matrices by pointer, relative push/pop, segments in 11, callbacks
and `rdpq_sync_full` inside blocks, `rspq_highpri`); raw `rdpq_change_other_modes_raw` mixed with
t3d → RDP/kgfx order must hold; 1-level `CALL`; IMEM for new FX (RSP P×MV fdeab71 dropped in 7546d6a).

## Migration (every example keeps working at each step)

Measure each step: CPU µs/frame and µs/tri on 03 stress, 17, 99 (`t3d_ab.py --timing`), RSP µs/tri,
statehash + image unchanged vs previous step. One demo at a time.

While iterating on a step, check the subset 00, 03, 09, 11, 16, 17 plus the ROM the step
targets; the full no-change pass (`docs/TINY3D-AB.md`) runs only before each commit.

1. Common recorder `__k64c_emit_*` over open list / block sub-list; rspq stays as wrapper.
   **Done** (0c0063c): backend + block recorder in `k64c_rec.c`.
2. rdpq direct: `rdpq_mode_*`/`set_*` stop going through `rspq_write`. **Done**: outside blocks
   and callbacks every rdpq command (and triangle) runs at once through `__k64c_exec` (queued
   commands drain first); inside them it is still queued. Frames identical, timing unchanged
   (03 stress 41.7, 17 87.0, 99 16.7 ms).
3. `t3d_*` direct outside blocks (00, 04 first). **Done**: every t3d command but `C_TRI` goes
   through `__k64c_write` (k64compat.h); triangles stay queued so a run of them still batches
   into one window, drained by the next direct command. Frames identical, timing unchanged.
4. Typed blocks replace `rspq_cache` + precomputed geometry plan; validate 03, 11, 17; delete
   `rspq.c`/`rspq_cache.c`. **Done**: both merged into `k64c_block.c`. A block stores its
   commands (overlay words, typed by overlay + command id) and owns its recordings: no address
   hash table, no 1024-block limit, freed with the block. The recording made on the second run
   is the precomputed plan (70→32 windows, tri2 lists, vertex copies), replayed as MTX + CALL
   per segment. Callbacks and `rspq_block_run` outside blocks run at once; only tiny3d
   triangles still wait as pending words. Frames identical, timing unchanged.
5. kgfx interleaved `VTX`; measure CPU + RSP. **Done, ilv not used**: `t3d_vert_load` no
   longer copies; each vertex keeps its source pair + half and is unpacked once, when its
   window is drawn (one copy instead of two). `k64_kgfx_vtx_ilv` (already in kgfx) was tried
   in `load_runs`: in 17 only ~1.3k of ~23k VTX are an even-aligned run of one load
   (+0.28M RSP cycles / 60 fields); sorting a window's vertices by index to make runs
   (`il_loop` 0.81M cycles, `vtx_iter` -0.11M) loses on the RSP-bound scenes (17, 03 at
   72-74% RSP), and also changed pixels (17: 2600 px, 03: 241 px), so kgfx output depends
   on slot assignment somewhere (to look at with step 8). Reading pairs in `vtx_iter`
   directly needs a second loop variant (IMEM). Frames identical, timing unchanged, RSP
   cycles of 17 identical (40.92M / 60 fields).
6. sprite/tex on `tex.h`; asset pipeline without the other SDK's tools. **Done 2026-10-25**
   (A/B of the text demos 07/09/14 in `TINY3D-AB.md`: same 16.68 ms, RSP 10-16% vs 37-59%):
   - Images go to romfs (`k64fs.py` replaces `mkdfs`, `dfs.c` on `k64/romfs.h`).
     `compat/tools/k64c_mksprite.py` replaces `mksprite` with the same command line; it writes
     the `sprite_t` header + a K6SP block + `.k64t` blobs (`k64c_sprite.h`). Formats:
     RGBA16/32, CI4/8, I4/8, IA4/8/16, IHQ (colour plane + I4/IA4 detail, own search), BOX
     mipmaps, texparms. Own `sprite.c` reads only K6SP. Texels match mksprite except CI
     quantisation and IHQ (own algorithm); 03/09/16 differ only by CI palettes (checked by eye).
   - Fixed on the way: 23_hdr panicked ("block too large to record") already in the baseline.
     A recording's data now grows in chained chunks (`k64c_rec.c`). 23_hdr renders; the IHQ
     look and its hash are not yet compared against libdragon.
   - Own `rdpq_tex.c` (upload/sub/reuse/multi/tlut, LOAD_BLOCK when the line count allows it,
     else LOAD_TILE, 4bpp loaded as 8bpp; tile+1 used internally; blit in TMEM-sized strips
     with flip/scale/rotate/xform) and own `rdpq_sprite.c` (mip/detail tiles): frames
     identical to the copied code (8cc5503).
   - Fonts: `compat/tools/k64c_mkfont.py` replaces `mkfont` (same command line; without `-s`
     it picks the first size in 3..30 that renders without grey levels, else 12) and writes
     our .k64f (`tools/k64font.py`) under the .font64 name. Own `rdpq_font.c` (k64_font_t +
     256 style colours; builtin MONO/VAR fonts built at runtime from the public-domain
     `k64_font8x8`, 10 px lines) and `rdpq_text.c` (one layout pass: `$xx` font / `^xx` style
     escapes, kerning, WRAP_WORD/CHAR, NONE/ELLIPSES truncate, align in width, line/char
     spacing, max_chars, 32 px tabs; then drawn grouped by font and sheet: one mode per font,
     one TMEM load per sheet, one rectangle per glyph). Dropped: the paragraph API (unused by
     the examples), SHQ sprites, valign/height, outline/custom styles. Text demos change hash
     (other font and rasterisation, checked by eye: 07, 14, 15, 17, 23); 10_flipbook_tex
     changed only because its DFS was stale in the previous baseline (same hash with the old
     `sprite.c`).
   - `rdpq_tex` behaviour games rely on (from reading its docs and the current copy):
     tileparms: palette = parms.palette; shift = scale_log; repeats > 1 gives mask = log2(side)
     (side must be a power of 2) + mirror; clamp when repeats * side < 1024; mask 0 forces
     clamp. Tile size (fixed point) = rect s0..s1 + translate, and s1/t1 also get
     (repeats - 1) * side when clamped (`rdpq_set_tile_size_fx` takes exclusive ends).
     TMEM line = round8(row bytes), halved for RGBA32. The limit is 2048 bytes for
     CI4/CI8/RGBA32, 4096 otherwise. 4bpp rects round s0/s1 to even. LOAD_BLOCK only for the
     full width, when stride == row bytes, t0 is even and the line count is below the dxt
     drift limit (h * e < dxt, where e = words * dxt - 2048). The texels are loaded as
     RGBA16 (stride / 2 texels per line) through tile+1, which is set with pitch 0. LOAD_TILE
     loads 4bpp as I8 through tile+1, and other formats on the render tile. In multi mode the
     tile address is RDPQ_AUTOTMEM and `rdpq_set_tile_autotmem(bytes)` runs after each upload;
     multi_begin/end nest. reuse/reuse_sub need multi mode and use
     RDPQ_AUTOTMEM_REUSE(offset); a sub-rect needs even t0 and s0 bytes that are a multiple
     of 8. tlut: texture image RGBA16 width 260 at tlut rounded down to 8 bytes, tile 7 = I4
     at 0x800 + idx * 8 with pitch 264, load_tlut from the leftover offset. Blit:
     strips as tall as TMEM allows (with filtering, one row of overlap). Without rotation it
     draws rects, which are scaled when a scale is given; with rotation it draws two
     triangles. allow_xform goes through `rdpq_xform_*`; flips mirror the coordinates.
7. Slim headers. **Done 2026-10-25.** `compat/libdragon/include` 15570 → 4166 lines: the
   doxygen documentation is gone (read it in libdragon itself), and so is every prototype,
   `#define` and inline function whose name appears nowhere else in compat, `compat/t3d` or
   tiny3d's examples/sources (macros whose prefix is token-pasted with `##` / `*CAT(` stay).
   Biggest cuts: rspq.h 1158 → 158, vi.h 1140 → 88, graphics.h 549 → 81, joybus.h 526 → 44, rsp.h 600 → 140.
   Every example keeps its frames (60-flip hashes identical).
8. kgfx functional gaps: vertex FX, point lights, cull invert; `tpx` → `PARTICLES` adapter (18, 19).
   Analysis (2026-10-25, no code yet). `compat/t3d/src/t3d.c` ignores `t3d_state_set_vertex_fx`
   (except UV_OFFSET, and that one is ignored too), lighting mode and cull invert.
   - Who uses vertex FX: SPHERICAL_UV comes from materials with `g_tex_gen` (gltf importer →
     `vertexFxFunc`): 12, 13, 14, 15, 16, 21, 22. CELSHADE_COLOR/ALPHA: 13. OUTLINE: 13, 14.
     Lighting mode and cull invert: no example.
   - tiny3d semantics (`src/t3d/rsp/vertexFX.rspl`, `rsp_tiny3d.rspl` vertex loop;
     `t3d_state_set_vertex_fx` packs args): every vertex gets `st += (arg0, arg1)` after the
     load (UV_OFFSET = NONE with args; OUTLINE passes (arg0, -arg1)). SPHERICAL: args are
     (w * 16, -h * 16); st is replaced by `n_eye * arg + arg`, i.e. s = w/2 (1 + n.x),
     t = h/2 (1 - n.y) — kgfx TEXGEN's formula (`k64_kgfx_texgen_set`, GEOMMODE
     `K64_KGFX_TEXGEN`) — plus a small screen-position term (scaled by
     `t3d_state_set_vertex_fx_scale`). CELSHADE_COLOR: s = max(r, g, b) of the lit colour << 7
     (s10.5, i.e. 4 texels per step). CELSHADE_ALPHA: s = lit alpha << 7; tiny3d lights the
     alpha channel like rgb (ambient.a + sum light.a × N·L), so light alpha matters. OUTLINE:
     screen xy += n_eye.xy × (arg0, -arg1) in s13.2 (arg / 4 pixels).
   - Plan: SPHERICAL on the RSP (TEXGEN block per snapshot + GEOMMODE bit; window grouping
     must also split on texgen like it does on lighting). CELSHADE on the CPU path that point
     lights use (`light_cpu`, extended with the alpha channel; store light/ambient alpha from
     C_LIGHT p[1] & 0xFF), then st from the result. OUTLINE on the CPU: model-space offset
     n × (arg / 4) × w_clip / (|PMV row 0| × half viewport width). CPU-path vertices make
     the block uncacheable (pass_bad, as point lights). Send func + args through the queue
     (C_SET keys S_VERTEX_FX = args, a new key for the function).
   - kgfx already has RSP point lights (`K64_KGFX_POINTLIGHTS`, PLIGHT overlay, up to 4,
     `k64_kgfx_plights_t`): the compat still lights point lights on the CPU (`light_cpu`),
     which also stops block caching. Moving them to the overlay is part of this step
     (check fall-off: kgfx min(1, r/d)^2 vs tiny3d (size / 2d)^2).
   - **Done 2026-10-26** (A/B rows in `docs/TINY3D-AB.md`): SPHERICAL on the RSP (TEXGEN
     block per snapshot); CELSHADE / OUTLINE on the CPU path (`light_cpu`, 4 channels, alpha
     lit like rgb); point lights on the RSP overlay, now up to 8 (two sets of 4, second pass
     per vertex pair; radius = size / 2 reproduces tiny3d's fall-off; `flat` lights = flat
     mask, N·L = 1); more than 8 point lights fall back to `light_cpu`. Exposure
     (`t3d_light_set_exposure`) without clamping: light colours are scaled by exposure / 2^e
     and the kgfx gain (nmask lane 3 of the light block, lit = colour × light × gain / 2)
     multiplies by 2^e (23_hdr: B 23.3 ms vs A 23.8, diff 2.6%). Results: 15_pointlight
     43.5 → 16.7 ms (A 21.3), 16_light_clip all on the RSP.
     Closed 2026-10-26: `t3d_state_set_lighting_mode` ADD / REPLACE light the vertices on the
     CPU (kgfx's light only multiplies; tiny3d: combine(colour, light) x exposure);
     `t3d_state_set_cull_invert` swaps CULL_FRONT / CULL_BACK in the draw flags (both queued
     as C_SET words, so they apply in command order and inside blocks); with lighting off the
     vertex colour is scaled by the exposure on the CPU when it is not 1 (as tiny3d). No
     example besides 99_testscene uses them; hashes of 00/03/09/11/16/17/23 unchanged. The
     17_culling RSP deficit is triangle-setup scalar work, tracked in WORKPLAN 5b.
   - **tpx done 2026-10-26**: `compat/t3d/include/t3d/tpx.h` (own, API/layout-compatible) +
     `compat/t3d/src/tpx.c`, rspq nibble 3 interpreted on the CPU like t3d. Matrix stack and
     SYNC_T3D on the CPU (MV from t3d's stack top, P from t3d), each draw converts the s8 /
     s16 particles into `k64_particles_t` blocks (256 per block) behind one MTX (P x MV).
     Size: tiny3d's half extent is scale * size / 128 * int(base * 0.5 / w') (10.2 units),
     here size * C / w' with C from `tpx_state_set_scale` per axis (kgfx PARTICLES got x / y
     scales for that, 32-byte header). Texture offset and the mirrored sprite-sheet repeat are
     resolved on the CPU into s, t (8x8 texels per particle). Draw blocks are not recorded
     (the buffer is read at draw time). 18: diff 18.6%, 19: 14.8% / fire 13.0% / coins 4.9%
     (animation phase). Found on the way: the compat libc `rand()` was a 32-bit LCG whose low
     bits repeat every 512 calls (`rand() % 256` positions collapsed onto a few dozen
     points); now a 64-bit LCG returning the high bits, same sequence as newlib.

**To review after the performance analysis (user, 2026-10-25):** blocks that cannot be
recorded (`b->dead` in `k64c_block.c`: callbacks, overlays other than t3d/rdpq, `ST_RECFAIL` +
`ST_WHY`) are interpreted on the CPU every frame. That is correct, but it costs CPU per frame.
For each demo, count recorded vs dead blocks and why, plus the CPU per replay (rdpq state load,
MTX + CALL per segment). Then decide whether to make more of them recordable. Compare with
libdragon's block overhead (RSP overlay switches t3d↔rdpq on every replay, rdpq fixups
decoded again on the RSP). Our design avoids that overhead, but it has not been measured.

Counted 2026-10-31 (`tools/t3d_cachestat.py`, 300 fields, every t3d example): all blocks replay
from recordings except
- **05_splitscreen**: each block runs under 4 viewports (viewport + scissor are in the key) and
  a block kept 2 keys, so both died (2596 interpreted runs). Now 8 keys per block
  (`VARIANTS`): 10 recordings, 0 dead, same picture, CPU work per frame ~50% -> ~6% of a field
  (`flush_tris` 27.6% -> gone; still 60 fps, the CPU now waits on RSP / VI).
- **13_cel_shading** (why=2) and **14_outline** (no key): vertices lit / changed on the CPU,
  so a recording would bake one frame's lighting. By design.
- **23_hdr** (why=32): the scene block's sprite upload sets the detail factor
  (SET_PRIM_COLOR_COMPONENT), which emits the entry prim RGBA. Fixed: such a recording now
  stores that RGBA and replays only under it (`__k64c_rdpq_match`) instead of failing. The
  block records (0 dead), CPU-bound 23.55 -> 21.30 ms per flip (A: 23.83), the CPU now waits
  on the RSP; 8 px differ in the time-driven sky (frame rate changed).
17_culling (177 blocks) and 03_objects timing unchanged.

## SDK gap list (same review)

Priorities for a 3D homebrew game, with what each builds on (done in fa45326: CPU matrix stack
`mtxstack.h`, frustum culling `frustum.h`, math in `fmath.h` = items 1 CPU part, 3, 6):
1. Matrix stack / separate model-view (kgfx `OP_MTX`, fmath) — CPU stack first, RSP later.
2. Multiple clips + blending + bone attach (`k64_model_pose` nlerp, k64model.py bakes clip 0 only).
3. CPU frustum culling per object/chunk (baker already has lo/hi).
4. Multi-material + large textures (single CI atlas today; >4 KB sprite tiling).
5. Point lights (kgfx `light_loop`).
6. Math: quat, inverse, ortho, vec3, atan2/acos, world→screen.
7. Heap with free + minimal libc/stdio shim (on `mem.h` zones).
8. Audio streaming from ROM + effects (PI-filled ring like video).
9. Sprites rotate/flip + high-level mode helpers.
10. Cel shading / outline / vertex FX in kgfx.
11. Mipmaps in `k64bake.py` (`K64_KGFX_LEVELS` already in ucode).
12. USB debug + on-ROM RSP profiler.

Where the SDK is already ahead: bank-aware RDRAM planner, prebaked kgfx lists with RSP culling,
skin-aware LOD decimator, glTF impostors, particles as ucode overlay (~72 RSP cycles/particle),
mixer + VADPCM overlays bit-exact vs CPU, MIDI sequencer with ADSR, own video codec with RSP IDCT,
libultra-compatible pak notes, Transfer Pak MBC1/2/3+RTC/5.
