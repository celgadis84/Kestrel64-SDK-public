# Kestrel64 boot logo

Every ROM built with `k64_add_rom` plays a Kestrel64 logo before `main()`. START, A or B skip
it (short fade out). When it returns, every memory zone is reset and the AI is stopped, so
`main()` starts from the same state as without it. There are two variants:

| | 2D (default) | 3D |
|---|---|---|
| What | the bird silhouette is rasterized into 32 x 32 tiles that fly in from off screen and assemble over a starfield; a flash, a sparkle burst, a glint along the bird, the title letters scale in | a stormy canyon at dusk: lightning and thunder, the bird turns from the flat silhouette into the textured 3D model, flies a loop through stone arches in the rain, lands, the title rises |
| Length | ~5.3 s | ~7.5 s |
| ROM | ~16 KB (code + data, no assets) | ~0.18 MB of baked models + track, plus kgfx / model code |
| Shows | the k2d microcode ([K2D.md](K2D.md)): blit lists (FILL, CI8 tiles in COPY and XLU) and sprite batches (additive, tinted, palette, scaled) | kgfx: skinned model, fog, sky, glows, weather |
| Source | `src/logo/logo2d.c`, data `src/logo/logo2d_data.h` | `src/logo/logo3d.c`, `src/logo/blender/`, `src/logo/assets/` |
| Demo | `demos/00_boot_logo_2d` | `demos/00_boot_logo_3d` |

## Choosing

- one ROM without logo: `k64_add_rom(NAME foo ... NO_LOGO)`
- one ROM with the 3D logo: `k64_add_rom(NAME foo ... LOGO3D)`
- the whole build: `cmake -DK64_LOGO=OFF` (none) or `-DK64_LOGO_3D=ON` (3D everywhere)

crt0 calls `k64_logo_play` through a weak reference, so a ROM without the logo object just
skips it. `src/logo/boot2d.c` / `boot3d.c` define it as `k64_logo2d_play` /
`k64_logo3d_play` (both in `include/k64/logo.h`); the object libraries `k64_logo2d` and
`k64_logo3d` hold the players, which the demos call directly.

## 2D: how a frame is drawn

All the drawing is k2d, no kgfx task:

1. **background** — a blit list of one `FILLCOLOR` + `FILL` record per row: a vertical
   gradient with a glow band, 2 x 2 ordered dither in the fill colour pair.
2. **stars** — a sprite batch (16 x 8 RGBA16 atlas made at boot), additive, `K64_SPR_COLOR`
   palette for the twinkle, scaled by depth, drifting.
3. **bird** — a blit list: the XLU shadow of every tile (a black TLUT, alpha from
   PRIM_COLOR), then the tiles in COPY mode. Each tile is a few rects at 4-px granularity
   from one TMEM load; the tiles start off screen, so the RSP's clipping is exercised. The
   256-entry TLUT is rewritten each frame: light by diagonal, the gold outline, the glint
   sweep, the flash, the fade.
4. **sparkles** and **title** — two more sprite batches: a burst from the outline, then the
   letters from the I4 glyph atlas, each scaling 3x -> 1x while its palette entry fades in.

The sound (a whoosh, then a chime) is synthesized on the CPU while it plays.

## 2D data

`tools/k64logo.py` is the single source of the outline (`SHAPE`, the label art), colours and
title font:

    python -I tools/k64logo.py c2d src/logo/logo2d_data.h

writes the outline polygon (half-pixel units), the colours and the title as an I4 atlas
(Lato, ~1.8 KB) with the glyph and letter layout. The runtime rasterizes the polygon at boot
(2 x 2 samples per pixel).

## 3D data

`src/logo/blender/kestrel.py` (bird: mesh, textures, skeleton, clips) and `scene.py` (canyon
set, extruded title, 60 Hz flight + camera track) write `src/logo/assets/` (committed); the
build bakes the glTFs with `k64bake.py model` and the track with `track2bin.py` and keeps
them in ROM (`.rom`), DMA'd to the heap while the logo plays. `camcheck.py` checks the
camera track against the set. Rain, wind and thunder are synthesized at start.

## YouTube videos

The label model and track of `tools/k64logo.py` render offline (numpy rasterizer, 2x
supersampling, ffmpeg):

    python -I tools/k64logo.py video intro.mp4            # 7.5 s, 1920x1080, 60 fps
    python -I tools/k64logo.py video outro.mp4 --outro    # 9 s, "Support Kestrel64 on Patreon"
    python -I tools/k64logo.py still frame.png --t 4.0 [--outro]

`--size WxH`, `--fps N` and `--ffmpeg PATH` change the defaults. The videos have no audio
track.
