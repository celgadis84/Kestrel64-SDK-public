# Kestrel64 boot logo

Every ROM built with `k64_add_rom` plays a Kestrel64 logo before `main()`. START, A or B skip
it (short fade out). When it returns, every memory zone is reset and the AI is stopped, so
`main()` starts from the same state as without it. There are two variants:

| | 2D (default) | 3D |
|---|---|---|
| What | an enamel plate with the bird and the title in raised gold; a light flies over it, hits, and sweeps the relief | a gold and enamel coin (bird / "64") spins down onto a polished floor that mirrors it, a light orbits it, the title folds up in front |
| Length | 4.7 s | 5.6 s |
| Code + data | ~21 KB | ~29 KB |
| Assets | none | none |
| Made at boot | 0.48 s | 0.21 s |
| Shows | RDP only: per-pixel relief lighting, light map, moving shadow, highlights | the same relief on turning objects, with a reflected environment; mirror, bump-mapped floor, rays, vertex lighting (kgfx) |
| Source | `src/logo/logo2d.c` | `src/logo/logo3d.c` |
| Demo | `demos/00_boot_logo_2d` | `demos/00_boot_logo_3d` |

Both share `src/logo/logo_fx.c` (relief, lighting, sprites, sound) and `src/logo/logo2d_data.h`
(bird outline and title glyphs). Sizes are text + data of the objects; the figures were taken in
kestrel64, not on a console.

## Choosing

- one ROM without logo: `k64_add_rom(NAME foo ... NO_LOGO)`
- one ROM with the 3D logo: `k64_add_rom(NAME foo ... LOGO3D)`
- the whole build: `cmake -DK64_LOGO=OFF` (none) or `-DK64_LOGO_3D=ON` (3D everywhere)

crt0 calls `k64_logo_play` through a weak reference, so a ROM without the logo object just
skips it. `src/logo/boot2d.c` / `boot3d.c` define it as `k64_logo2d_play` /
`k64_logo3d_play` (both in `include/k64/logo.h`); the object libraries `k64_logo2d` and
`k64_logo3d` hold the players, which the demos call directly.

## Per-pixel relief on the RDP

The RDP has no normal maps. Here a CI8 texel is not a colour but the **index of a normal**: an
octahedral grid of 15 x 13 directions, plus an outline row (8 directions x 2 coverages) and a
transparent index. The TLUT (IA16) holds the lighting of each normal, and the CPU rewrites those
256 entries every frame (`lfx_light`):

- intensity = ambient + diffuse (N.L) + a small procedural studio looked up with the reflected
  view vector (environment mapping); alpha = coverage
- a second TLUT has the highlight, drawn as another pass over the same texels

So every pixel gets diffuse, highlight and reflection from its own normal for the price of a
palette load. The combiner turns the tone into metal or enamel (ENV -> PRIM ramp). For an object
that turns (3D) the normals are taken to view space with its axes, so one palette serves one pose.

The relief itself is computed at boot: the outline is rasterized to a coverage map, embossed (a
rounded profile from a blurred height), and the gradient of the height becomes the normal index,
with an ordered dither between neighbours.

## 2D: how a frame is drawn

Ready-made RDP lists: the plate (relief x a CI4 light map in the second tile: the light's
position is a palette too), the shadow of the gold (moves away from the light), the gold, its
highlight, then glow and star rectangles.

## 3D: how a frame is drawn

One kgfx list, painter's order, no Z buffer: halo and rays, the coin and the title upside down (the
mirror image), the floor over them (translucent, slab relief, light pool in the vertex colours),
the coin and the title, light and glints. The coin face is 8 chunks of 64 x 32 CI8 texels, one
TMEM load each, drawn in three passes (enamel, gold, highlight); its rim is Gouraud, lit on the CPU
with the same function. The CPU prepares a frame while the RSP and RDP draw the previous one: 60 fps.

The sound of both is struck bells and a swell of noise, synthesized while it plays.

## Data

`tools/k64logo.py` is the single source of the outline (`SHAPE`, the label art), colours and
title font:

    python -I tools/k64logo.py c2d src/logo/logo2d_data.h

writes the outline polygon (half-pixel units), the colours and the title as an I4 atlas
(Lato, ~1.8 KB) with the glyph and letter layout.

## YouTube videos

The intro of the videos is the 3D boot logo itself, captured in kestrel64 with its sound; the outro is
the same player built with a longer hold (`-DT_OUT=8.3f -DT_END=9.0f`) plus text.

`tools/k64logo.py video OUT.mp4 [--outro]` and `still` still render the earlier label model offline
(numpy, no sound).
