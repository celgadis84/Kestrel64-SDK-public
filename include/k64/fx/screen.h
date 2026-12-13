// kestrel64-sdk — fx kit: full-screen RDP passes over a finished frame (fades and flashes,
// vignette, CRT scanlines, mosaic). Each is a handful of RDP commands on the current stream
// into the attached surface (1-cycle mode, one pixel per clock: a full 320 x 240 pass costs
// ~1.3 ms of RDP); the kpost microcode (k64/post.h) covers the per-pixel filters (blur / DOF,
// bloom, grade, curves, outlines, trails), fx/distort.h the refraction.
//
//   k64_screen_vignette(W, H, 0x000000C0);       // after the scene, before the HUD
//   k64_screen_scanlines(W, H, 0x00000060);
//   k64_screen_tint(W, H, 0xFFFFFF00 | flash);   // white flash; black + rising alpha = fade out
//   k64_screen_mosaic(fb->pixels, W, H, 8);      // in place
//
// They change other modes, combine, PRIM colour and tile 0: set yours again after.
#pragma once
#include "../hw.h"

// Covers the surface with rgba, alpha = amount (0 = nothing, 255 = solid): fades, flashes,
// damage tints.
void k64_screen_tint(u32 w, u32 h, u32 rgba);

// Darkens toward the corners (an ellipse over the surface): rgba = colour of the edge, its
// alpha = strength at the corners. The centre ~45 % of the radius is untouched. One 32 x 32 I8
// texture (built on first use) stretched over the surface, bilinear.
void k64_screen_vignette(u32 w, u32 h, u32 rgba);

// Every other row (odd ones) mixed toward rgba by its alpha: CRT scanlines.
void k64_screen_scanlines(u32 w, u32 h, u32 rgba);

// n x n blocks (2..64), each the colour of the pixel at its centre; in place on fb (the
// attached RGBA16 surface, w % 16 == 0). One TMEM load of a row per block row + one
// rectangle per block. The RDP must have finished the scene in fb (it reads fb through TMEM).
void k64_screen_mosaic(u16 *fb, u32 w, u32 h, u32 n);
