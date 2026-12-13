# 2D signed-distance-field fonts and shapes

`include/k64/sdf.h`, `src/gfx/sdf.c`, baker `tools/k64sdf.py` (`k64bake.py sdf ...`), demo
`47_sdf`. No new microcode: glyphs are RDP texture rectangles with bilinear filtering and the
combiner cuts the filtered distance at a threshold. The quads go out from the CPU or through the
RSP sprite batch overlay (`k64_kgfx_sprites`, KGFX.md "Sprite batches").

## Format (.k64s, "K6S1")

Each atlas texel is the distance to the glyph edge, positive inside, clamped to +-spread:
`v = 255 * (0.5 + d / (2 * spread))`, so the edge is at ~127.5. Every cell carries a border of
`ceil(spread) + 1` texels (value 0) so bilinear filtering never reads a neighbour.

- 48-byte header (spread x16 at 32, base size at 34, flags at 36: bit 0 = coverage atlas).
- 12-byte glyph records: u8 sx, sy, w, h; s8 xoff, yoff; u16 advance (1/16 texel); u8 sheet.
- Kerning like `.k64f` (quarter texels).
- Sheets: 64 B per row (I8 64 wide, I4 128 wide), at most 64 rows: one TMEM load each.
  Lato 14 px spread 2, 95 ASCII glyphs = 8 sheets at I8 (~12 glyphs per sheet).
- Coverage atlases (`--coverage`) hold a plain antialiased bitmap instead: used as the
  comparison "normal bitmap font" in demo 47.

## Baker

```
k64bake.py sdf font   Lato.ttf  out.k64s --size 14 --spread 2 --chars 32-126 [--bits 4] [--coverage]
k64bake.py sdf shapes out.k64s --cell 32 --spread 4        # circle, rounded box, star, ring
k64bake.py sdf png    in.png    out.k64s --cell 32 --spread 4
python tools/k64sdf.py --selftest                           # EDT vs analytic circle/box
```

The EDT is our own (numpy, exact squared Euclidean, separable, Felzenszwalb-style parabola
envelope). The selftest bakes a circle and a box and compares against the analytic distance:
max error 0.054 texel. CMake: `k64_add_rom(... SDFS "name=file.ttf:opts" "name=@shapes:opts"
"name=file.png:opts")` produces `name.k64s`. Lato (SIL OFL) is in `assets/fonts`.

## Runtime

```c
k64_sdf_font_t f; k64_sdf_font_from_blob(&f, blob);
k64_sdf_style_t st = k64_sdf_style(0xFFE040FF);
st.outline = 0x2040C0FF; st.outline_w = 0.8f;
st.shadow = 0x00000080; st.shadow_dx = st.shadow_dy = 2;
st.glow = 0x40A0FFFF; st.glow_r = 1.5f;
k64_sdf_text(&f, x, y, scale, "Hello", &st);          // scale = pixels per texel
k64_sdf_shape(&shapes, 0, cx, cy, scale, &st);
```

Scale 1 = baked size; useful range ~0.035 .. 64 (8.8 fixed point on the texture step, 9 ..
16383). Passes go in the order glow, shadow, outline, fill: per sheet when the call uses one
sheet, pass by pass across all sheets when it uses several (correct layering, one TMEM load per
sheet and pass). `style.angle` (radians, clockwise) turns text about its (x, y) and a shape
about its centre; turned glyphs are two triangles each (K64_SPR_ROT records, 40 bytes).
`k64_sdf_stats` reports batches, quads, pixels, TMEM loads and RSP ticks. Passes change
other-modes, combiner, env/prim/blend colour and tiles K64_SPRITE_TILE and K64_SPRITE_TILE + 1;
set your own state after.

## RDP modes

Combiner inputs: PRIM rgb = colour, PRIM alpha = threshold T, ENV alpha = 255 (~1.0),
PRIM_LOD_FRAC = opacity. Edge level at an expansion of w texels is `c = 127.5 * (1 - w / spread)`.

| Mode | Cycles | Alpha equation | Use |
|------|--------|----------------|-----|
| HARD | 1, opaque + alpha compare, no FB read | (TEX0 - PRIM) * ENV | scale >~ 3, cheapest, aliased edge |
| HARD2 | 2, as HARD | ((TEX0 + TEX1) / 2 - PRIM) * ENV | HARD at scale >= 3 (automatic) |
| SMOOTH | 1, XLU blend | (TEX0 - PRIM) * ENV + TEX0 (gain 2) | scale 0.5 .. 1.5 |
| SHARP | 2, XLU blend | gain 4 (cycle 1 = COMB*ENV + COMB) | scale 1.5 .. 3 |
| SOFT | 2, XLU blend | gain 2 * PRIM_LOD_FRAC | translucent fill/outline/shadow |
| GLOW | 1, XLU blend | (TEX0 - PRIM) * PRIM_LOD_FRAC (linear) | glow |
| COVER | 1, XLU blend | TEX0 * PRIM_A | bitmap atlas |

`K64_SDF_AUTO` needs a gain g = 2 * spread * scale of the filtered ramp to span one pixel:
g <= 3 SMOOTH, g <= 6 SHARP, else HARD. A pass with colour alpha 255 uses the style mode,
alpha < 255 uses SOFT, glow is always GLOW.

HARD2: the RDP "bilinear" filter is 3-point (it interpolates over the texel triangle the sample
falls in), so a thresholded field magnified a lot shows notches and blobs along diagonal
strokes. HARD2 samples the same sheet twice, TEX1 on tile K64_SPRITE_TILE + 1 with its origin
+0.5 texel, and averages them (PRIM_LOD_FRAC = 128): the triangle errors mostly cancel and the
edge is close to true bilinear. The average is centred a quarter texel off, so the runtime
moves axis-aligned quads back by k/4 pixels and turned quads' texture coordinates by +1/4.
Cost: one more cycle per pixel (fill at 7.45x, kestrel64: 4378 -> 5172 us, +18 %).

## Measured cost (kestrel64, PIPEBUSY at 62.5 MHz, text "Rg", demo 47 bench)

| Effect | scale 1 | scale 4 |
|--------|---------|---------|
| fill HARD | 47 us (493 px, 5.95 cyc/px) | 179 us (7888 px, 1.41 cyc/px) |
| fill SMOOTH / SHARP | 58 us | 336 us (2.66 cyc/px) |
| + outline | 57 us (986 px) | 321 us |
| + shadow | 70 us | 479 us |
| + glow | 70 us | 479 us |
| all four passes | 103 us (1972 px) | 922 us (1.82 cyc/px) |
| bitmap atlas (reference) | 58 us | 336 us |

Rules of thumb: each effect is one more pass over the same pixels, so cost = passes x quad
area x cycles/px. HARD is about 2x cheaper than the blended modes (no framebuffer read). The
emulator does not distinguish 1-cycle from 2-cycle in PIPEBUSY, so SHARP = SMOOTH here; on
hardware 2-cycle is slower: treat as emulator numbers. Per-quad setup dominates at scale 1
(~6 cyc/px). Issue cost: ~41 us CPU for 2 quads, or ~41 us CPU + 24 us RSP through the RSP
batch (task overhead ~500 RSP cycles): the RSP path only pays with many glyphs per call (all
effects: 83 us CPU vs 65 + 48 RSP). CPU and RSP paths give identical framebuffers (checked in
the demo).

## Limits

- Outline width: <= spread/2 (SMOOTH), <= 0.75 spread (SHARP), < spread (HARD). Glow r < spread.
- Quad positions are integers (batch x, y): each glyph position is rounded; text at tiny
  scales can show uneven spacing. Bilinear needs the quad shifted half a texel, done by the
  runtime.
- I4 atlases quantise distance to 16 levels: only for large spread / low quality.
- Corners round off (one distance channel): sharp corners at 8x are slightly rounded.
- Spread 2 at 14 px is cheap but thin strokes at >6x show wobble; bake larger or higher spread
  for big display text.
- Turned text: each glyph centre is turned about the pivot in float on the CPU; CPU and RSP
  paths differ on a few edge pixels (fixed-point setup on the RSP). Turned glyphs are not
  culled against the screen (the edge-clip of the triangles does that).

## Demo 47_sdf

Pages (left/right): zoom text SDF vs bitmap, shapes zoom, fixed sizes. A outline, B shadow,
C-left glow, C-right mode, START CPU/RSP, Z pause (U/D zoom), R spin. HUD: cpu/rsp/rdp us. At
frame 2 it self-checks (atlas, CPU == RSP framebuffer at two zooms, turned CPU vs RSP within
0.5 % of the pixels, circle area and centre at k=1/4/8 and turned at k=4/8) and
prints `[47] self-check: PASS`; included in `tools/test/run_selftests.sh`.
