// kestrel64-sdk — fx kit: lens flare.
//
// When the sun is on screen: a bright star burst on it plus a line of ghosts (rings and soft
// discs in tints) from the sun through the screen centre and beyond, the way stray light
// bounces between the lens elements of a real camera. Occlusion comes from the previous
// frame's depth buffer: a few samples around the sun's pixel that still hold the cleared depth
// (sky, drawn without depth) count as visible; the visibility glides so the flare fades in and
// out behind buildings instead of popping. Drawn with CPU RDP commands after the 3D list.
//
//   k64_flare_t fl = { 0 };
//   ...after the frame's RDP is idle, before the next clear:
//   k64_flare_update(&fl, &viewproj, sky.sun, zbuf, W, H, dt);
//   ...after the 3D list, with the HUD:
//   k64_flare_draw(&fl, &glow, sky.day * (1 - wx.cur.overcast), W, H);
#pragma once
#include "../hw.h"
#include "../fmath.h"

typedef struct k64_glow k64_glow_t;

typedef struct {
  float sx, sy;      // sun on screen (pixels), valid when `on`
  float vis;         // smoothed visibility 0..1
  bool on;           // in front of the camera and near the screen
} k64_flare_t;

// `viewproj`: projection x view (world, metres); `dir`: unit direction towards the sun; `zbuf`:
// the 16-bit depth buffer of the frame just finished (NULL: no occlusion test).
void k64_flare_update(k64_flare_t *f, const k64_mat4_t *viewproj, k64_vec3_t dir, const u16 *zbuf, int w, int h,
                      float dt);
// Draws the star, the ghosts and a veil of glare over the screen; `strength` 0..1 (sun height,
// cloud cover). Leaves additive modes set: k64_rmode_forget is not needed, the next setters see them.
void k64_flare_draw(const k64_flare_t *f, const k64_glow_t *g, float strength, int w, int h);
