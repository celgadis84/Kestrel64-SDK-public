// kestrel64-sdk — fx kit: open water (sea, lakes).
//
// A grid mesh centred on the camera, displaced every frame by a sum of Gerstner waves (crests
// pinch, troughs widen) and coloured per vertex on the CPU: the water body lit by the sky's key
// light, the sky reflected by a Fresnel term (deep colour looking down, sky colour at grazing
// angles), the sun / moon glint, light scattered through the crests, foam where the waves
// pinch, and the fog towards the horizon. The grid is fine near the camera and coarser towards
// the edge, snapped to the near cell so it does not swim; short waves fade out where the grid
// is too coarse for them. Rows of the grid that fall outside the view are not drawn.
// The same wave sum answers height / normal queries for buoyancy (boats, jet skis, debris).
//
//   k64_water_t sea;
//   k64_water_init(&sea, 64.f, 46, 1.5f, 260.f);     // units / m, grid side, near cell m, radius m
//   k64_water_waves(&sea, 0.6f, 0.5f);              // wind direction (radians), roughness 0..1
//   per frame, after the previous list finished (k64_kgfx_wait):
//   k64_water_update(&sea, dt, eye, &viewproj, &sky, fog0, fog1);
//   ... load the matrix placed at sea.origin (scale 1 / unit), then
//   k64_water_draw(&l, &sea);
//   float y = k64_water_height(&sea, x, z, &n);      // surface height and normal under (x, z)
#pragma once
#include "../kgfx.h"
#include "../mat.h"
#include "../tex.h"
#include "sky.h"

#define K64_WATER_WAVES 6
#define K64_WATER_MAX_N 61     // grid vertices per side: 16, 31, 46 or 61 (bands of 15 quads)

typedef struct {
  float dx, dz;          // unit direction of travel
  float k, w;            // wave number 2 pi / length, angular speed (deep water: sqrt(g k))
  float amp, q;          // amplitude (m) and pinch (Gerstner Q x amplitude)
  float len, phase;
} k64_wave_t;

typedef struct {
  float unit;                        // model units per metre
  u32 n;                             // grid vertices per side
  float cell, radius;                // near cell size, grid half size (metres)
  float *off;                        // per grid index: offset from the centre (metres)
  float *spacing;                    // per grid index: local cell size (wave fade)
  k64_wave_t wave[K64_WATER_WAVES];
  u32 nwave;
  float t;                           // seconds
  float rough;                       // roughness the waves were made for (foam amount)
  float wind;                        // wind direction (radians)
  float chaos;                       // wave-group strength 0..1 (k64_water_chaos)
  float env_kx[2], env_kz[2], env_w[2];   // wave-group envelope: wave vector (rad / m) and angular speed
  float cfade[K64_WATER_WAVES];      // per wave: its fade on the near cell (0 = gone), for the height queries
  float env_ph[2];                   // envelope phases at time t (k64_water_update)
  k64_vec3_t origin;                 // grid centre this frame (metres, y = 0 = sea level)
  k64_vtx_t *v;                      // n x n vertices, relative to `origin` (the buffer of this frame)
  k64_vtx_t *vb[2];                  // two buffers, alternated by k64_water_update: the CPU can build
                                     // the next frame while the RSP draws the last one
  u8 *rowvis;                        // per band x row: outcode AND (0 = maybe visible)
  u8 *stamp[2];                      // per buffer and vertex: low byte of the frame that wrote it
  u32 frame;                         // k64_water_update count (half-rate shading)
  float sh_ox, sh_oz;                // grid origin of the last update
  float tex_m;                       // metres per repeat of the ripple texture
  k64_tex_t ripple;                  // 32x32 I8 detail
  k64_mat_t mat;
  u8 deep[3], scatter[3], foam[3];   // water body, light through the crests, foam
  u32 drawn_q;                       // quads drawn by the last k64_water_draw
  bool toon;                         // toon style (k64_water_toon)
  u8 toon_lo[3], toon_hi[3];         // toon blues: calm / deep, lit crest
  float toon_tex_m;                  // metres per repeat of the net texture
  k64_tex_t net;                     // 64x64 I8 caustic net (white lines up, shadow lines down from 96)
  k64_mat_t toon_mat;
} k64_water_t;

// Allocates the grid (`n` per side, see K64_WATER_MAX_N), near cell and radius in metres.
void k64_water_init(k64_water_t *w, float unit, u32 n, float cell, float radius);
// A wave set for a wind direction (radians, direction the waves travel) and roughness 0 calm
// .. 1 rough sea (longer, higher, steeper waves, more foam).
void k64_water_waves(k64_water_t *w, float wind, float rough);
// Advances the time, re-centres the grid under the eye, displaces and colours it from the
// sky's lights and colours, fogs it towards the sky's fog colour (ramp in metres), finds the
// rows in view (`viewproj`: world to clip). Writes the vertices back.
void k64_water_update(k64_water_t *w, float dt, k64_vec3_t eye, const k64_mat4_t *viewproj, const k64_sky_t *sky,
                      int fog0, int fog1);
// Toon ("anime") style on / off (default off = the lit sea). On: flat saturated blues per vertex
// (w->toon_lo / toon_hi, tinted by the sky light), crests whiter, and a caustic net texture
// (white cell lines + dark shadow lines) added by the combiner; the lines fade with distance.
// The first call generates the 64x64 I8 net texture (K64_ZONE_TEX). Waves / height queries unchanged.
void k64_water_toon(k64_water_t *w, bool on);
// Draws the grid: binds its material, needs the matrix placed at w->origin loaded (no lights).
void k64_water_draw(k64_kgfx_list_t *l, k64_water_t *w);
// Wave groups: a slow envelope over world x / z and time (two very long swells drifting with the
// wind) scales all wave heights and pinch between 1 - 0.6 amount and 1 + 0.6 amount, so bigger
// sets and calmer patches pass by. 0 = the plain regular sea (default), 1 = strong groups
// Height / normal queries follow the same envelope.
void k64_water_chaos(k64_water_t *w, float amount);
// Surface height (metres) at world (x, z), and its unit normal if `n` is not NULL.
float k64_water_height(const k64_water_t *w, float x, float z, k64_vec3_t *n);
// Cheaper height (one wave sum, about 1/3 the cost): the crest pinch shifts it sideways by up to
// the pinch amount. For decoration that only sits on the water (wakes, foam, debris).
float k64_water_height_approx(const k64_water_t *w, float x, float z);
