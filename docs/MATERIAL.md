# Engine material layer

A material is a **technique + parameters**, baked offline and bound at run time by copying prebuilt
RDP words. Nothing is translated or rebuilt per bind. Demo: `demos/93_materials` (fifteen rotating
objects, one technique each, with a self-test).

Pieces:

| File | Role |
|------|------|
| `tools/k64mat.py` | baker: `materials.json` -> `.k64mat` blob (+ `--header` with `K64MAT_*` enums) |
| `include/k64/material.h`, `src/gfx/material.c` | `k64_matset_*` resolve at load, `k64_material_bind` with a state cache |
| `include/k64/mat.h` | the resolved block, `k64_mat_t` (same one used by `k64_mat_emboss_draw`, `k64_mat_shine_texgen`, `k64_mat_sort_key`, `k64_mat_bind_delta`) |

## Flow

1. Offline: `k64mat.py materials.json mats.k64mat --header mats.h`. Everything that does not depend on the
   texture pixels is computed here: other modes, combiner, blend / fog / prim / env colours, kgfx geometry
   mode (tri flags, mip levels, cull + lighting + texgen) and the `K64_MAT_*` flags.
2. Load: `k64_matset_init(&set, blob, mat, info, K64MAT_COUNT, tex_table, K64MAT_NTEX)` resolves each
   record once into a `k64_mat_t`. The only texture-dependent part, the TMEM load (`k64_tex_load_cmds`),
   is written here, once. The baked TLUT / mip-level bits are asserted against the texture given.
3. Per list: `k64_material_begin()` after `k64_kgfx_begin`, then `k64_material_bind(&l, m)` before each draw.

```c
#include "mats.h"
k64_matset_init(&set, mats, mat_store, info_store, K64MAT_COUNT, tex_table, K64MAT_NTEX);
k64_kgfx_begin(&l, buf, len);  k64_material_begin();
k64_material_bind(&l, &set.mat[K64MAT_PLAIN]);   // full bind
k64_geo_draw(&l, v, nq);
k64_material_bind(&l, &set.mat[K64MAT_PLAIN]);   // 0 words
```

## Bind cache

`k64_material_bind` compares with the last material bound in the list:

- same block, or identical words: **0 words**;
- same words, other geometry mode: only the GEOMMODE word;
- otherwise `k64_mat_bind_delta`: the texture load only if the texture differs, only the mode words that differ.

Emboss and shine (`ntex = 0`) and any raw `k64_kgfx_rdp` / sublist between two binds change RDP state behind
the cache: call `k64_material_begin()` again after them (demo 93 does it after `k64_mat_emboss_draw`).

## Techniques

| Technique | What | Notes |
|-----------|------|-------|
| `plain` | lit (or `unlit`) texture x shade, opaque, z-buffered | `wrap`, `mips`, `tlut`, `fog`, `two_sided`, `noz`, `zread`, `point`; no texture = vertex colour |
| `cutout` | alpha-tested (`cutoff`, default 0x80) | usually `two_sided` |
| `xlu` | translucent blend | draw after opaque |
| `add` | additive blend | draw after opaque |
| `decal` | z decal mode, depth read without write | draw over a base with the same vertices |
| `tint` | texture x PRIM colour (`prim`) | no shade |
| `emboss` | RGBA32 / IA height -> bump lighting | draw per face with `k64_mat_emboss_draw` (`gain`, `albedo`, `textured`) |
| `shine` | environment layer, texgen | pass 2 of a base (`pass2` on the base, `k64_matset_pass2`), `k64_mat_shine_texgen` |
| `toon` | matcap ramp via texgen | needs `k64_kgfx_texgen` before the bind |
| `ink` | back-face hull for outlines (cull front) | draw an enlarged copy of the model |
| `scroll` | uv scroll, translucent (`blend` xlu/add) | `k64_matset_animate(&set, seconds)` before building the list |

JSON fields: see the head of `tools/k64mat.py` (technique, texture, wrap, fog, unlit, two_sided, noz, zread,
point, mips, tlut, cutoff, prim, albedo, gain, textured, ia, scroll, blend, pass2).

## Blob format

Big endian. Header 16 bytes: `'K6MT'`, u16 version (1), u16 count, u16 ntex, u16 recsize (96), u32 0.
Record, 96 bytes: `u64 tail[8]` (RDP words after the load), u32 hash (FNV-1a of the name), u32 flags,
u16 tri / tile / cull, u16 tex (0xFFFF none), u16 pass2 (0xFFFF none), s16 scroll_s / scroll_t (8.8 texels
per second), u8 ntail / gain / tech, padding.

## Authoring

1. List the textures in `"textures"`; ids are the indices of the table passed to `k64_matset_init`.
2. One entry per material in `"materials"`; reference with the generated enum `K64MAT_<NAME>` or by name
   (`k64_matset_find`, hash lookup).
3. Sort draws by `k64_mat_sort_key` and bind in that order: runs of the same material cost nothing.
4. Textures must match the record (paletted, mip levels, emboss height format); mismatches assert.

Scrolling materials: `k64_mat_scroll` edits the SET_TILE_SIZE words inside the load prefix, so they re-send
the texture load on every bind.

## Self-test (demo 93)

Per technique the baked record must equal, word for word, what the hand-written `k64_mat_init*` calls
build (SET_FOG_COLOR words skipped); a redundant bind (same block or bit-identical copy) emits 0 words;
plain -> unlit sends fewer than 6 words; the first frame has many distinct colours. Run:
`KESTREL_MAXFLIPS=300 kestrel64.exe build-nologo/demos/93_materials/93_materials.z64 --run`; it prints
`[93] self-test PASS` and `[93] bind us=... words=...` (average per bind).

## Numbers

Demo 93 in kestrel64 (build-nologo equivalent, no cache cost): self-test PASS (113 checks). Average bind 4.0 us and 1.75 kgfx words per bind (8 binds counted after the last cache reset; most binds of a frame are cheap delta or zero-word binds). CPU 670 us per frame, RSP 4478 us per frame for 15 objects (about 1600 quads, with the shine and ink second passes). Emboss and shine are full binds (no delta), scrolling water re-sends its load each bind.
