// kestrel64-sdk — 2D signed-distance-field fonts and shapes (.k64s, baked by `k64bake.py sdf` /
// k64_add_rom SDFS; docs/SDF.md).
//
// An SDF atlas stores, per texel, the distance to the glyph edge (0.5 = on the edge). The RDP
// scales the cell up with bilinear filtering and the combiner cuts the interpolated distance at
// a threshold, so a 16x16 cell stays sharp from 0.5x to 8x and more, and the outline, shadow and
// glow are other thresholds of the same texels. No new microcode: the quads are RDP texture
// rectangles, emitted by the CPU or by the RSP sprite batch overlay (k64_kgfx_sprites).
//
// Passes, drawn per sheet (one TMEM load each) in this order: glow, shadow, outline, fill.
//   HARD    1 cycle, alpha compare, opaque writes (no framebuffer read). Edge exact to a fraction
//           of a texel but one-pixel steps (no antialiasing): the cheapest, right for scale >~ 3.
//   SMOOTH  1 cycle, blended, edge ramp of gain 2: antialiased for scale ~0.5 .. 1.5 (spread 2).
//   SHARP   2 cycles, blended, gain 4: antialiased for scale ~1.5 .. 3.
//   SOFT    2 cycles, blended, gain 2 times the colour alpha: translucent fill / outline / shadow.
//   GLOW    1 cycle, blended, linear falloff (gain 1) times the colour alpha.
// A pass whose colour alpha is 255 is drawn in style.mode (K64_SDF_AUTO picks SMOOTH / SHARP /
// HARD from the scale); a translucent one is SOFT. Glow is always GLOW.
// Passes change other-modes, combiner, env/prim/blend colour and the texture on tile
// K64_SPRITE_TILE: set your own state afterwards, as after any k64_rdp_set_*.
#pragma once
#include "hw.h"
#include "tex.h"
#include "sprite.h"

#define K64_SDF_MAX_SHEETS 16

typedef struct {
  u8 sx, sy, w, h;              // cell on the sheet, border included
  s8 xoff, yoff;                // cell top-left from the pen and from the line top (texels)
  u16 advance;                  // 1/16 texel
  u8 sheet;
  u8 pad[3];
} k64_sdf_glyph_t;

typedef struct {
  const u16 *codepoints;        // ascending
  const k64_sdf_glyph_t *glyphs;
  const u32 *kern;              // left << 20 | right << 8 | (s8 adjust, quarter texel), ascending
  const u16 *kern_first;        // [glyph]: first pair with that left glyph (nglyphs + 1)
  u16 nglyphs, nkern, line_height, ascent, fallback;
  u16 size;                     // pixels per em at scale 1 (1 texel = 1 pixel)
  u16 spread16;                 // distance range, texels * 16 (cut at +-spread)
  u8 nsheets, bits;             // bits: 8 (I8) or 4 (I4)
  bool coverage, ascii;         // coverage: a plain antialiased bitmap atlas (no distances)
  k64_tex_t sheets[K64_SDF_MAX_SHEETS];
} k64_sdf_font_t;

// Parse a resident .k64s blob (8-byte aligned). Returns false on a bad header.
bool k64_sdf_font_from_blob(k64_sdf_font_t *f, const void *blob);
// Glyph index for a codepoint (the fallback glyph when missing). For shape atlases the
// codepoint is the shape's index in the bake order.
u32 k64_sdf_glyph(const k64_sdf_font_t *f, u32 cp);

enum { K64_SDF_AUTO = 0, K64_SDF_HARD, K64_SDF_SMOOTH, K64_SDF_SHARP };

typedef struct {
  u32 fill;                     // RGBA8888; alpha 0 = no fill pass, < 255 = translucent (SOFT)
  u32 outline;                  // alpha 0 = none
  float outline_w;              // texels of the atlas, 0 < w < spread (SMOOTH <= spread / 2, SHARP <= 3/4)
  u32 shadow;                   // alpha 0 = none
  s8 shadow_dx, shadow_dy;      // pixels
  u32 glow;                     // alpha 0 = none
  float glow_r;                 // texels, 0 < r < spread
  u8 mode;                      // K64_SDF_*
  bool rsp;                     // quads through the RSP sprite batch overlay, one task per call
  float angle;                  // radians, clockwise on screen: text turns about its (x, y), a
                                // shape about its centre (two triangles per glyph, K64_SPR_ROT)
} k64_sdf_style_t;

// Only a fill colour.
K64_INLINE k64_sdf_style_t k64_sdf_style(u32 fill) {
  k64_sdf_style_t s = { 0 };
  s.fill = fill;
  return s;
}

// Draws `s` (UTF-8, '\n' = next line) with the top-left of the first line at (x, y);
// scale = pixels per texel (1 = the baked size). Returns the width of the widest line, pixels.
float k64_sdf_text(const k64_sdf_font_t *f, float x, float y, float scale, const char *s,
                   const k64_sdf_style_t *st);
// The same measure without drawing.
float k64_sdf_text_width(const k64_sdf_font_t *f, float scale, const char *s);
// Shape (or any glyph) `glyph` centred on (cx, cy); scale = pixels per texel.
void k64_sdf_shape(const k64_sdf_font_t *f, u32 glyph, float cx, float cy, float scale,
                   const k64_sdf_style_t *st);

// What the calls since k64_sdf_stats_reset issued: batches (sheet x effect), texture rectangles,
// their area in pixels (RDP cycles ~ pixels x cycles per pixel of the pass), TMEM loads, RSP
// tasks and the count ticks spent in them (run + wait).
typedef struct { u32 batches, quads, pixels, loads, tasks, rsp_ticks; } k64_sdf_stats_t;
extern k64_sdf_stats_t k64_sdf_stats;
void k64_sdf_stats_reset(void);
