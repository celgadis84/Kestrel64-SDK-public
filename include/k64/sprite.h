// kestrel64-sdk — 2D sprites: flip, scale, rotate, spritesheet frames, tint/alpha, big textures.
//
// k64_2d_blit draws a texture (or a sub-rectangle of it) with a transform around a pivot:
//   * axis-aligned (angle 0): a texture rectangle, any scale, X/Y flip (negative dsdx/dtdy);
//     in COPY mode (4 px/clk) when the mode allows it, otherwise 1-cycle;
//   * rotated: two textured RDP triangles per chunk (k64_rdp_tri, no Z, no shade).
// A texture (or source rectangle) that does not fit TMEM is drawn in TMEM-sized chunks
// (k64_rdp_load_tex_sub); chunk edges are shared exactly, so there are no seams.
// Level 0 only (mipmaps are ignored). Point sampled unless K64_BLIT_FILTER (bilinear: texels
// at a chunk edge clamp, so a filtered rotated sprite that needs chunks can show faint seams).
//
// The mode helpers pick the other-modes/combiner/prim color for the following blits and are
// applied lazily (state tracked: no command, no sync when nothing changed):
//   copy      4 px/clk, alpha 0 texels dropped, no blend/tint. Only valid for unscaled-in-X,
//             not X-flipped, not rotated 16bpp RGBA textures on a 16bpp target: any other blit
//             falls back to the equivalent 1-cycle cutout (same pixels, slower).
//   blend(a)  1-cycle, texel alpha * a / 255 blended over the framebuffer.
//   tint(c)   texel * c (RGBA8888, alpha = opacity), blended.
//   additive  framebuffer + texel * a / 255, e.g. glows. The blender wraps on overflow (it does
//             not saturate): keep texel * a / 255 + framebuffer under 255 (dim texels / low a).
//   flash(c)  the silhouette in colour c (texel alpha * c alpha): hit flash, solid shadow.
// k64_2d_blit changes other-modes, combiner and prim/blend color (the next primitive code
// must set its own, as after any k64_rdp_set_*).
#pragma once
#include "tex.h"
#include "tri.h"
#include "kgfx.h"

enum {
  K64_BLIT_FLIPX  = 1,   // mirror horizontally (applied before rotation and pivot)
  K64_BLIT_FLIPY  = 2,   // mirror vertically
  K64_BLIT_FILTER = 4,   // bilinear sampling (1-cycle only)
};

typedef struct {
  float x, y;            // screen position of the pivot, pixels
  float ox, oy;          // pivot inside the (flipped) source rectangle, texels from its top-left
  float sx, sy;          // scale (1 = texel per pixel); negative = extra flip
  float angle;           // radians, clockwise on screen (y grows down)
  u32   flags;           // K64_BLIT_*
  s16   rx, ry, rw, rh;  // source rectangle in texels; rw or rh 0 = the whole texture
} k64_blit_t;

// Unscaled, unrotated, whole texture with its top-left corner at (x, y).
K64_INLINE k64_blit_t k64_blit_init(float x, float y) {
  return (k64_blit_t){ .x = x, .y = y, .sx = 1.f, .sy = 1.f };
}
// Spritesheet frame: sheet cells of fw x fh texels, `index` counted row by row.
K64_INLINE void k64_blit_frame(k64_blit_t *b, const k64_tex_t *t, u32 fw, u32 fh, u32 index) {
  u32 per_row = t->width / fw;
  b->rw = (s16)fw; b->rh = (s16)fh;
  b->rx = (s16)((index % per_row) * fw); b->ry = (s16)((index / per_row) * fh);
}
// Pivot at the middle of the source rectangle (needs rw/rh set, or the whole texture).
K64_INLINE void k64_blit_center(k64_blit_t *b, const k64_tex_t *t) {
  b->ox = (b->rw ? b->rw : t->width) * 0.5f; b->oy = (b->rh ? b->rh : t->height) * 0.5f;
}

// Selects COPY mode for the following blits (the default at startup); see the list above.
void k64_2d_mode_copy(void);
// Selects blend mode: texel alpha * alpha / 255 over the framebuffer.
void k64_2d_mode_blend(u8 alpha);
// Selects tint mode: texel * rgba (RGBA8888, alpha = opacity), blended.
void k64_2d_mode_tint(u32 rgba);
// Selects additive mode: framebuffer + texel * alpha / 255 (the blender wraps on overflow).
void k64_2d_mode_additive(u8 alpha);
// Selects flash mode: the sprite's silhouette in rgba (texel alpha x rgba alpha): hit flashes
// (white over the sprite drawn normally), solid shadows (black), team colours, a fade to a colour.
// In a batch with K64_SPR_COLOR each sprite gives its own colour.
void k64_2d_mode_flash(u32 rgba);

// Draws texture t as described by *b (position, scale, flips, angle, pivot, source rectangle)
// in the current 2D mode. Draws nothing for a zero scale or a source rectangle outside t.
void k64_2d_blit(const k64_tex_t *t, const k64_blit_t *b);
// Plain unscaled draw of the whole texture at (x, y).
void k64_2d_sprite(const k64_tex_t *t, int x, int y);

// ---- sprite batches: CPU path of the RSP SPRITES overlay (kgfx.h) ----
// Many sprites of one texture (atlas), uniform scale, flips, clipped to a rectangle, in fixed
// point. k64_2d_sprites emits exactly the RDP commands the RSP overlay does for the same batch
// (k64_kgfx_sprites), so the two paths can be switched per frame; the comparison is the
// SPRITES test of demos/04_rsp. For power-of-two scales (and any scale without clipping) it
// also equals k64_2d_blit; otherwise a clipped sprite's texel start may differ by 1/32 texel.
// COPY mode: batch flag K64_SPR_COPY + k64_2d_sprites_begin_copy. Rotated: batch flag
// K64_SPR_ROT with k64_kgfx_sprite_rot records (two triangles each; edge pixels may differ).
#define K64_SPRITE_TILE 2          // RDP tile of the batch's texture (k64_kgfx_sprites_t.tile)
// Sets the current 2D mode (blend / tint / additive; copy gives its 1-cycle cutout twin) and
// loads the whole texture (it must fit TMEM) on K64_SPRITE_TILE. false: it does not fit.
bool k64_2d_sprites_begin(const k64_tex_t *t);
// The same in COPY mode (4 px/clk, alpha 0 texels dropped, no tint) for batches flagged
// K64_SPR_COPY. false: the texture does not fit TMEM, or COPY is not possible (it needs
// RGBA16 texels and a 16-bit target); draw the batch without the flag then.
bool k64_2d_sprites_begin_copy(const k64_tex_t *t);
// Draws a batch on the CPU, the RDP state as left by k64_2d_sprites_begin.
void k64_2d_sprites(const k64_kgfx_sprites_t *b);

// ---- big scaled sprites in TMEM bands (source larger than TMEM, any 8.8 scale) ----
// A source rectangle that does not fit TMEM is drawn as horizontal bands of at most `max_rows`
// source rows, each its own scaled texture rectangle. Band edges are y + ((row * scale + 128)
// >> 8) for the band's first row, so consecutive bands share an edge exactly (no gap, no
// overlap) and the whole equals the height of one rectangle, (rows * scale + 128) >> 8. The
// texel phase of every band is computed at its first pixel centre from the sprite's origin, so
// the sampling is the one of an unbanded draw.
typedef struct { s16 y0, y1; u16 row, rows; } k64_band_t;
// Plans the bands of a sprite `rows` source rows high drawn at screen y with vertical scale
// `scale` (8.8, 1 .. 16383). Bands of zero height (heavily shrunk) are kept so the row coverage
// stays contiguous. Returns the number of bands (<= max_out).
u32 k64_sprite_band_plan(k64_band_t *out, u32 max_out, int y, u32 rows, u32 scale, u32 max_rows);
// Draws source rectangle (rx, ry, rw, rh) of t (any size; rx need not be 16-aligned) with its
// top-left corner at (x, y), scales 8.8 per axis, K64_BLIT_FLIPX optional (K64_BLIT_FLIPY is
// ignored), cut to clip (x0, y0, x1, y1; NULL: the colour image). Uses the current 2D mode
// (k64_2d_mode_*); loads the bands on the sprite tile.
void k64_2d_blit_bands(const k64_tex_t *t, int x, int y, int rx, int ry, int rw, int rh, u32 scale_x,
                       u32 scale_y, u32 flags, const s16 *clip);
