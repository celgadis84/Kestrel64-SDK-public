# Lightmaps on the world renderer

`k64/world.h` can draw a world whose materials carry a second texture, a baked lightmap. The
microcode (kgfx) is unchanged: every vertex still has one ST. The lightmap ST is an affine function
of the base ST, so the RDP derives it from a second tile.

Demo: `demos/110_lightmap` (6 x 3 x 6 m room, CI4 brick x CI4 lightmap, 11 surfaces packed into 3 pages,
A toggles a flat 1-cycle copy).

## How it renders

- RDP 2-cycle. Tile 0 = base CI4 (palette 0), tile 1 = lightmap page CI4 (palette 1).
- Combiner: cycle 0 `TEXEL0 * TEXEL1`; cycle 1 `(COMB - 0) * ENV + COMB`. `ENV = 0xFFFFFFFF` gives x2
  (overbright), `ENV = 0` gives x1. Set `lm_env` and call `k64_world_lm_apply()`.
- Tile 1 uses a power-of-two scale (tile shift) of the base ST, plus a per-patch offset: every patch (one
  flat chart of a lightmap page) is preceded in the sublist by raw `SYNC_TILE` + `SET_TILE(tile 1)` +
  `SET_TILE_SIZE(tile 1)`. The `SET_TILE` carries the patch's own shift (so every surface can have its
  own lightmap density), the `SET_TILE_SIZE` its offset (`k64_lm_offset_cmd`). Negative offsets come from
  the pow2 mask wrap (mask = log2 of the page size).
- Several pages: a world has `npages` pages of one size (`k64_world_lm_t`, table of K6T1 blobs), each
  with its own 16-colour palette. Only one is in TMEM at a time. Every draw (`k64_world_draw_t`) carries
  its page; the draw table is sorted by (material, page, sector) and `k64_world_draw` emits the page's
  TMEM load (`K64_LM_LOAD_CMDS` words, built at load) only when the page changes. The page stays in TMEM
  across lightmapped materials (they only reload the base at 0x400); a non-lightmapped textured material
  loads at TMEM 0 and so forgets it. Pages are walked up for even materials and down for odd ones, so the
  page left by one material usually starts the next. `w->npageloads` is the count of the last draw.
- Real hardware: `SYNC_TILE` is required before changing a tile descriptor, and it is in the per-patch
  commands. `SYNC_LOAD` is not needed between patches because no TMEM load happens there.
- The world is drawn without vertex shading for lightmapped textured materials (the light is baked).

## TMEM rule (important)

With CI + TLUT the RDP fetches texels only from the lower 2 KB of TMEM (`offset & 0x7FF`). The upper
2 KB holds palettes (CI4 palette p at `0x800 + 0x80 * p`). So the lightmap page and the base texture
must both live below 0x800. Default layout: page at `0x000` (64x32 CI4 = 1 KB), base at `0x400`
(32x32 CI4 = 512 B), palettes 0 and 1 at `0x800`/`0x880`.

Page size trade-off (`--lm-page WxH`, page bytes + base bytes <= 2048): 64x32 (1 KB) leaves a 32x32
base; 32x32 (512 B) leaves 64x32 / 48x... bases but holds 4 times fewer lightmap texels per load (more
page loads, more patches per chart split); 64x64 (2 KB) leaves nothing. The baker warns and drops the
lightmap flag of a material whose base does not fit next to the page. A larger page means fewer loads;
a larger base means a sharper surface texture: 64x32 + 32x32 is the default.

## Baking

From the glTF (the normal path):

```
python tools/k64bake.py world room.glb room.k64w --cell 6 --mat-fmt default=ci4 --lm-glb [--lm-page 64x32] [--lm-bias 0]

`--lm-mips N` bakes an N-level box-filtered (linear light) mip chain into the lightmapped base textures. The RDP LOD cannot be used
(TEXEL1 is the lightmap), so the runtime picks one level per sector from the distance of its box centre to the eye
(`k64_world_t.lod_dist`: level 0 up to that distance, +1 per doubling, at most 4 levels; 0 = off) and loads only that level.
`no_far_clip` keeps triangles crossing the far plane whole.
```

Input contract (`tools/k64lightmap.py`): every primitive that has a lightmap is one patch, a flat chart:
`TEXCOORD_0` = base ST, `TEXCOORD_1` = coordinates in the patch's lightmap image (0..1 over the image, v
down like glTF), primitive `extras {"k64_lm": <glTF image index>}`. Primitives without it are drawn with a
shared fullbright patch. The baker:

1. fits `chart = A * base_st + b` per patch on its vertices (least squares, so rotated/shifted charts work);
2. picks the shift per base axis: the power of two nearest the chart's density (`--lm-bias` +1 halves it;
   a chart too big for the page is coarsened until it fits), and RESAMPLES the chart (bilinear) at exactly
   that density with a 1 texel gutter of clamped edge light;
3. shelf-packs the charts into pages, patches ordered by sector so one place uses few pages;
4. quantises each page to a 16-colour palette (median cut over the used texels, no dither). CI4 keeps colour
   (tinted lights, and the combiner multiplies RGBA texels); I4 would give 16 grey levels for the same
   texels and no palette load, but loses tint, so it is not used;
5. writes K6W2: header + `k64_world_lm_t` + page blobs; draws sorted by (material, page, sector), each patch
   led by its `SYNC_TILE`/`SET_TILE`/`SET_TILE_SIZE`.

The packed atlas is cached next to the output (`<out>.lm`, keyed by a hash of the UVs, charts and options)
and the output file is only rewritten when its bytes change, so ninja does not rebuild anything downstream
of an unchanged input.

The older JSON path still works (`--lightmap lm.json`: `page` (image or list of images), `shift` [s, t],
`lm_tmem`, `base_tmem`, `tri_patch`, `patches` ([x, y] per patch), optional `patch_page`, `patch_shift`).
The blob is K6W2; K6W1 files still load. `demos/110_lightmap/make_room.py` shows the GLB data.

## Cost (kestrel64, 320x240, 131 triangles-planes visible, same room)

| mode | RDP ops | 3D time (CPU view) |
|---|---|---|
| 1-cycle, vertex shade, no lightmap | TRI_SHADE_TXTR_Z, 2 tile loads/frame | 14.5 ms |
| 2-cycle, lightmap | TRI_TXTR_Z + 103 SYNC_TILE/SET_TILE_SIZE per frame | 14.5 ms |

The `rdpframe.py` HW estimate is the same for both (9.12 ms, Z/edge model; it does not charge the
second cycle per pixel). On real hardware 2-cycle textured pixels cost about twice the 1-cycle ones
when fill bound. The 3D time here is bound by the CPU/RSP, not the RDP, and does not change.

## Without palettes: `--lm-duo` (64x64 base textures)

CI textures only get the lower 2 KB of TMEM, so the CI4 path leaves 32x32 for the base. `--lm-duo --lm-page 32x32` drops
the palettes and uses the whole 4 KB: lightmap page RGBA16 32x32 at 0x000, base at 0x800 as I4 up to 64x64 with two
tones per material (`lo + texel * (hi - lo)`, the main axis of the texture's colours), or RGBA16 32x32 when that is
closer to the original (colourful textures, cutouts). Header flag `K64_WORLD_HDR_DUO`; `lo` / `hi` are the 16 bytes
before the base texture blob. Combiner: cycle 0 `(PRIM - ENV) * TEXEL0 + ENV`, cycle 1 `COMB * lightmap`. The x2 of the
light is baked: each material takes a gain of 1..2 in its tones and its patches' light the rest, so `lm_env` is unused.

An indoor map (32 materials, 30 two-tone), 320x240: RDP 13.7 -> 14.4 ms, RSP 16.7 -> 16.9, RAM +159 KB, 43 -> 75 pages.

A base texture resized to fit next to the page now rescales its vertices' ST (before, its pattern repeated twice as often).

## Notes for an atlas packer (GLB TEXCOORD_1)

- One patch = one chart; the lightmap region of a patch needs a 1 texel gutter on every side
  (bilinear/half-texel sampling) filled with clamped edge light.
- The page is power of two and must fit TMEM below 0x800 together with the base texture:
  roughly 2048 CI4 texels minus the base texture.
- All triangles of one patch must be contiguous after the bake (the baker groups them per patch).
- kgfx rejects triangles that cross the near plane: subdivide big surfaces (about 1 m in the demo).
- Lightmap texel density must be a power-of-two ratio to the base texture density (the shift); the
  baker resamples for you.
- Base texture + page are CI4 with 16 levels: quantize the light (the demo uses 15 steps + a tint).
