# 67 — High-resolution textures on a 4 KB TMEM

high-resolution textures on a 4 KB TMEM, shown as an equation (docs/TEXTURE-HQ.md).

Each page is one HQ mode: the two parts the RDP recombines, the result, and the source:

[ part 1 ]  op  [ part 2 ]  =  [ HQ result ]      [ source 64x64 ] (8 KB RGBA16: does not fit TMEM) [ HQ result 2x ]            [ plain RGBA16 32x32, 2x: what fits without the trick ]

Parts: SUB  I4 64x64 - RGBA16 32x32 offset, x K5 (2-cycle) DETAIL  I4 64x64 lerped over RGBA16 32x16 by PRIM_LOD_FRAC (2-cycle) CI4R  CI4 indices (drawn as grey) + 16 palettes of 16 (one per 16x16 region) LUM8  I8 64x64 x vertex colours (9x9 grid, drawn untextured) LUM4P I4 64x64 x one PRIM colour (single-colour materials only) Two source images (sign, board) chosen so the half-res baseline visibly fails: one-texel lines and small text over strong colour. The bottom labels give the PSNR measured on the screen: the 2x quads against the source drawn 2x by the RDP (same bilinear sampling).

Pad: L / R or D-pad = mode, A = image. Without input it cycles every 90 frames; the first pass goes fast (4 frames a page), measures every page and logs "[67] self-test PASS" if SUB and CI4R beat the baseline.

## Build and run

`ninja -C build` builds `build/demos/67_hqtex/67_hqtex.z64`; it runs on hardware (flashcart) and in emulators. Description above comes from the header of `main.c`.
