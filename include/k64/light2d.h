// kestrel64-sdk — 2D lights: soft additive light pools over a darkness layer, drawn by the k2d
// blit list (k64/raster.h), so the RSP clips them and writes the RDP commands (the CPU only
// writes one 32-byte record per light).
//
//   k64_raster_rect(&rs, 0, 0, 320, 240, 0x0A0A30B0);   // darkness: a translucent rect over the scene
//   k64_light2d_begin(&rs);                              // additive blender on
//   k64_light2d_draw(&rs, &L, 160, 120, 60.f, 0xFFC060, 255);
//   k64_light2d_end(&rs);                                // back to alpha blending
//
// A light is a CI8 soft disc (radial falloff baked at init, K64_ZONE_TEX) whose palette ramps
// from black to the light colour times the intensity: texel * 1 + memory, so lights add up and
// light the dark layer without a stencil. Palettes are cached by colour (16 slots, evicting
// the oldest; a slot still used by pending records forces a flush first).
#pragma once
#include "raster.h"

#define K64_LIGHT2D_MAXSIZES 4
#define K64_LIGHT2D_PALS     16

typedef struct {
  u16 d;                    // diameter in pixels (multiple of 16)
  u8 *texels;               // d x d CI8, 16-aligned
} k64_light2d_disc_t;

typedef struct {
  k64_light2d_disc_t disc[K64_LIGHT2D_MAXSIZES];
  u32 ndisc;
  u16 *pal;                 // K64_LIGHT2D_PALS x 256 RGBA5551, 8-aligned
  u16 key[K64_LIGHT2D_PALS];     // RGB555 (+ 0x8000 when in use)
  u32 stamp[K64_LIGHT2D_PALS];   // raster flush count when last used
  u32 next;
} k64_light2d_t;

// Bakes nd discs (diameters in pixels, multiples of 16, ascending, <= 256). Once.
void k64_light2d_init(k64_light2d_t *l, const u16 *diam, u32 nd);
// Switch the raster context to additive and back (flushes pending records).
void k64_light2d_begin(k64_raster_t *r);
void k64_light2d_end(k64_raster_t *r);
// A light centred at (cx, cy), radius in pixels (the smallest disc that covers it: it is not
// scaled), colour RGB (0xRRGGBB), intensity 0..255. Returns 1 when a record was written.
u32 k64_light2d_draw(k64_raster_t *r, k64_light2d_t *l, int cx, int cy, float radius, u32 rgb,
                     u32 intensity);
