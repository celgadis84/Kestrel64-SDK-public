// kestrel64-sdk — big sprites (docs/K2D.md "Big sprites"): sprites of any size (64 x 64, 128 x 128
// and more), each with its own CI8 texels, drawn by the k2d blit list (k64/raster.h). One 32-byte
// record per sprite (frame, position, palette); the RSP loads the sprite's texels into TMEM band
// by band (2 KB of TMEM for texels, the rest holds the TLUT), clips them to the view and writes
// the texrects. The CPU never touches a texel or an RDP command.
//
// A sheet is baked offline (`k64bake.py sheet manifest.json out.k64bs`, or SHEETS in
// k64_add_assets): CI8 frames trimmed to their opaque box, one auto-quantised 256-colour palette
// plus any number of palette swaps (same texels, other TLUT: team colours, hurt flash, night)
// and optionally the H / V mirrored copies of every frame.
//
//   extern const u8 hero[];                                // SHEETS hero=art/hero.json
//   static k64_bspr_sheet_t sh;
//   k64_bspr_sheet_init(&sh, (void *)hero);                // once: relocates + writes back
//   // per frame, between k64_raster_begin and k64_raster_flush:
//   k64_bspr_draw(&rs, &sh, FRAME_RUN3, x, y, 0, K64_BSPR_FLIP_H);
#pragma once
#include "raster.h"

// Flip flags: the sheet must bake the mirrored frames (manifest "mirror": "h", "v" or "hv"):
// the RSP's COPY mode (4 texels per clock) cannot draw mirrored, so a mirror is its own frame.
#define K64_BSPR_FLIP_H 1
#define K64_BSPR_FLIP_V 2

// One frame of a sheet (24 bytes, in the blob; tex is an offset until k64_bspr_sheet_init turns it
// into a physical address).
typedef struct {
  u32 tex;
  u16 w, h, pitch, lg;     // trimmed size, bytes per row, log2(pitch) or 0
  s16 ox, oy;              // trimmed box position inside the canvas
  u16 cw, ch;              // canvas size (the frame's x, y is the canvas' top-left corner)
  u32 pad;
} k64_bspr_frame_t;

// A loaded sheet.
typedef struct {
  const k64_bspr_frame_t *fr;
  const u16 *pal;          // npal palettes of 256 RGBA5551
  u16 nframes, npal;       // base frames (the mirrored blocks follow them in fr[])
  u8 blk[4];               // mirror block of flip 0, H, V, HV (0: not baked)
} k64_bspr_sheet_t;

// Parses a resident .k64bs blob (16-byte aligned, KSEG0, writable RAM) into *s: relocates the
// texel offsets to physical addresses in place (once per blob) and writes the blob back from D$.
// false: bad header.
bool k64_bspr_sheet_init(k64_bspr_sheet_t *s, void *blob);

// Draws frame f with its canvas' top-left corner at (x, y), palette pal (0 = base, 1.. = swaps),
// flags K64_BSPR_FLIP_H / _V (or both). Opaque sprites draw in COPY mode. Sprites outside the
// view are skipped. Returns 1 when a record was written.
u32 k64_bspr_draw(k64_raster_t *r, const k64_bspr_sheet_t *s, u32 f, int x, int y, u32 pal,
                  u32 flags);
// Same with a translucency alpha (0..254 = 1-cycle mode: texel alpha x alpha / 255).
u32 k64_bspr_draw_a(k64_raster_t *r, const k64_bspr_sheet_t *s, u32 f, int x, int y, u32 pal,
                    u32 flags, u8 alpha);
