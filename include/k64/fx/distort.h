// kestrel64-sdk — fx kit: screen distortion (heat haze, shockwaves).
//
// The finished frame is drawn again into another buffer as small textured cells, each one
// sampling the source at its own offset (bilinear, sub-pixel): the RDP does the per-pixel
// gather the RSP cannot. Offsets live in a grid of cells (cw x ch pixels); the add_* helpers
// accumulate into it, so haze, several shockwaves and game-made offsets combine. Runs of
// cells with the same offset (most of the screen: zero) are drawn as one wide rectangle, so
// the cost follows the distorted area. Seams between cells with different offsets are the
// look (heat shimmer, a refracting ring); smaller cells smooth them at more RDP commands.
//
//   static k64_distort_off_t off[(W / 16) * (H / 4)];
//   k64_distort_clear(off, W / 16, H / 4);
//   k64_distort_add_haze(off, W / 16, H / 4, 16, 4, 150, 240, 1.5f, 24.f, t * 6.f);
//   k64_distort_add_shock(off, W / 16, H / 4, 16, 4, bx, by, r, 18.f, 6.f);
//   k64_distort_apply(fb, scratch, W, H, 16, 4, off);  // RDP, in place (attaches fb)
//   (or k64_distort_grid(fb, scene, ...): the whole frame from another buffer)
#pragma once
#include "../hw.h"

typedef struct {
  s16 dx, dy;        // where the cell samples, relative to itself: pixels s10.5 (32 = 1 px)
} k64_distort_off_t;

// Zeroes cols * rows offsets (no distortion).
void k64_distort_clear(k64_distort_off_t *off, u32 cols, u32 rows);

// Rows [y0, y1) sway sideways (and a little up / down) by amp pixels on a wave of `wavelen`
// pixels; the strength fades in and out across the band (sin envelope). phase: animate it.
void k64_distort_add_haze(k64_distort_off_t *off, u32 cols, u32 rows, u32 cw, u32 ch, int y0, int y1,
                          float amp, float wavelen, float phase);

// A ring of radius r around (cx, cy), `width` pixels thick, refracting amp pixels outwards at
// its middle (a lens bump: (1 - u^2)^2 across the ring). Grow r over time for a blast wave.
void k64_distort_add_shock(k64_distort_off_t *off, u32 cols, u32 rows, u32 cw, u32 ch, float cx, float cy,
                           float r, float width, float amp);

// dst (w x h RGBA5551) = src resampled cell by cell with off[row * (w / cw) + col]; cells are
// cw x ch pixels (w % cw == 0, w % 16 == 0; the last cell row may be shorter). RDP commands
// on the current stream; attaches dst (re-attach yours after). dst != src. Offsets beyond the
// image clamp to its edge.
void k64_distort_grid(u16 *dst, const u16 *src, u32 w, u32 h, u32 cw, u32 ch, const k64_distort_off_t *off);

// In place, the usual way: only the cells with an offset are drawn again, from a copy of the
// part of fb they read (fb -> scratch, copy mode); the rest of fb is not touched. Cost follows
// the distorted area; no offset at all = no RDP work (returns false). scratch: w x h, != fb.
// The RDP must have finished drawing fb's scene before this (it reads fb through TMEM).
bool k64_distort_apply(u16 *fb, u16 *scratch, u32 w, u32 h, u32 cw, u32 ch, const k64_distort_off_t *off);
