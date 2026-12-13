// kestrel64-sdk — fx kit: sky and time of day.
//
// A sky dome (k64_geo_dome) recoloured every update from keyframes over the 24 hours: horizon
// and zenith colours, a halo around the sun (orange near the horizon at dawn / dusk), stars at
// night (kgfx particles), a cloud layer (a curved cap under the dome with a tiling cloud
// texture generated at init, lit by the sun / moon, thicker with the overcast, drifting with
// k64_sky_wind), the sun's direction and the lighting it gives (main directional light
// from the sun by day and the moon by night, a fill light, ambient, fog colour). Weather
// (k64/fx/weather.h) greys and darkens it all; a lightning flash whitens it.
//
//   k64_sky_t sky;
//   k64_sky_init(&sky, 256.f, 100.f, 160);                 // model units per metre, radius m, stars
//   ...per frame:
//   k64_sky_wind(&sky, dt);                                 // clouds drift (optional)
//   k64_sky_update(&sky, hours, &weather.cur);              // or NULL for a clear sky
//   k64_sky_lights(&sky, &lights, NULL);                    // world lights (rotate for objects)
//   k64_rdp_set_fog_color(k64_sky_fog_rgba(&sky));
//   ...in the list, with a matrix centred on the eye (viewproj x translate(eye) x scale(1/unit)):
//   k64_sky_draw(&l, &sky);                                 // dome, stars, clouds; no depth: first
#pragma once
#include "../hw.h"
#include "../fmath.h"
#include "../kgfx.h"
#include "../geo.h"
#include "../mat.h"

typedef struct k64_wx_params k64_wx_params_t;   // k64/fx/weather.h

typedef struct {
  // state from the last k64_sky_update
  float hours;                    // 0..24
  k64_vec3_t sun, moon;           // unit directions towards them (world, +y up)
  float day;                      // 0 night .. 1 full day (sun height)
  float stars;                    // star brightness 0..1
  float flash;                    // lightning 0..1 (from the weather)
  u8 horizon[3], zenith[3];       // sky colours
  u8 fog[3];                      // fog colour (the horizon, seen through the haze)
  u8 key[3], fill[3], amb[3];     // main light (sun / moon), fill light (sky bounce), ambient
  k64_vec3_t key_dir, fill_dir;   // their directions
  u8 halo[3];                     // sun halo colour on the dome
  // dome and stars
  float unit, radius;
  k64_geo_t dome;
  u8 *grad;                       // per distinct dome point: height on the gradient 0..255
  k64_vec3_t *vdir;               // per distinct dome point: unit direction from the centre
  u8 *dome_pt;                    // per dome vertex: its distinct point (the quads share corners)
  u32 dome_npt;                   // distinct points
  k64_mat_t dome_mat;
  k64_particles_t *star_blk;
  u8 *star_lum;                   // per star base brightness
  u32 nstars;
  u64 *star_rdp;                  // RDP modes for the stars (fill rectangles, PRIM colour)
  // clouds
  k64_tex_t cloud_tex;             // IA8 64x64, tiles
  k64_mat_t cloud_mat;
  k64_vtx_t *cloud_v;
  u8 *cloud_fade;                 // per cloud vertex: 0 at the rim .. 255 overhead
  u32 cloud_nq;
  float cloud_s, cloud_t;          // scroll, texels
  // view: dome and cloud cap drawn by azimuth sector (k64/geo.h cells), culled against the
  // frustum of the matrix given to the last k64_sky_stars_scale (none: drawn whole)
  k64_geo_cells_t dome_cells, cloud_cells;
  float view[6][4];                // k64_frustum_t planes
  bool view_ok;
  float cover;                    // cloud opacity from the last update, 0..1
  // inputs of the last update (k64_sky_update recolours dome and clouds only when they change)
  float in_overcast, in_fog;
  bool in_valid;
  float cloud_cov;                // cloud opacity and colour the cloud vertices hold (cloud_ok):
  u8 cloud_cc[3];                 // they are rewritten only when these change
  bool cloud_ok;
} k64_sky_t;

// Builds the dome (radius in metres, model units per metre `unit`) and `nstars` stars (<= 1024).
// Allocates from K64_ZONE_TEX.
void k64_sky_init(k64_sky_t *s, float unit, float radius, u32 nstars);
// Time of day `hours` (wraps), weather NULL = clear. Recolours the dome and the stars and
// writes them back for the RSP: call it while no list using them runs (after k64_kgfx_wait).
void k64_sky_update(k64_sky_t *s, float hours, const k64_wx_params_t *wx);
// Light block (key + fill lights, ambient) for an object with model matrix `model` (rotation
// + uniform scale, NULL = world space; as k64_kgfx_lights_set). Write it back before the list.
void k64_sky_lights(const k64_sky_t *s, k64_kgfx_lights_t *out, const k64_mat4_t *model);
K64_INLINE u32 k64_sky_fog_rgba(const k64_sky_t *s) {
  return (u32)s->fog[0] << 24 | (u32)s->fog[1] << 16 | (u32)s->fog[2] << 8 | 0xFF;
}
// Drifts the clouds by dt seconds (faster under an overcast sky).
void k64_sky_wind(k64_sky_t *s, float dt);
// Dome + stars + clouds into a list. Needs the eye-centred matrix loaded and the stars' scale set:
// k64_sky_stars_scale(s, &mvp, &vp) once per frame before (the mvp of the sky matrix).
// k64_sky_stars_scale also keeps that matrix's frustum: dome and clouds then send the RSP only
// the azimuth sectors in view.
void k64_sky_draw(k64_kgfx_list_t *l, const k64_sky_t *s);
void k64_sky_stars_scale(k64_sky_t *s, const k64_mat4_t *mvp, const k64_viewport_t *vp);
// Point on the sky towards direction d (unit), in metres from the eye, inside the dome.
K64_INLINE k64_vec3_t k64_sky_point(const k64_sky_t *s, k64_vec3_t d) {
  float r = s->radius * 0.9f;
  return (k64_vec3_t){ d.x * r, d.y * r, d.z * r };
}
