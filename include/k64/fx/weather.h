// kestrel64-sdk — fx kit: weather.
//
// Six presets (clear, cloudy, fog, rain, storm, snow) as parameter sets the current state
// glides towards (a few seconds per change), optionally picked at random every so often.
// Storms throw lightning (a flash value with a double flicker). Rain and snow are kgfx
// particles in a box that follows the eye: textured squares from the glow atlas (k64/fx/glow.h,
// a vertical streak for rain, a soft dot for snow), additive, depth-tested.
//
//   k64_weather_t wx;
//   k64_weather_init(&wx, 256.f, 600, seed);           // unit, max drops
//   k64_weather_set(&wx, K64_WX_RAIN, false);          // glide there (true: at once)
//   wx.random = true;                                  // or let it change by itself
//   ...per frame: k64_weather_update(&wx, dt, eye);    // after k64_kgfx_wait
//   k64_sky_update(&sky, hours, &wx.cur);
//   ...in the list, world matrix loaded: k64_weather_draw(&l, &wx, &glow, &mvp, &vp);
#pragma once
#include "../hw.h"
#include "../fmath.h"
#include "../kgfx.h"

enum { K64_WX_CLEAR, K64_WX_CLOUDY, K64_WX_FOG, K64_WX_RAIN, K64_WX_STORM, K64_WX_SNOW, K64_WX_COUNT };
extern const char *const k64_wx_names[K64_WX_COUNT];

struct k64_wx_params {
  float overcast;   // 0 clear .. 1 grey sky, dim sun
  float fog;        // 0 normal visibility .. 1 dense fog
  float rain;       // precipitation amount 0..1
  float snow;
  float wet;        // ground wetness 0..1 (follows rain slowly)
  float wind;       // slant of the precipitation, m/s
  float storm;      // lightning rate 0..1
  float flash;      // current lightning brightness 0..1
};
typedef struct k64_wx_params k64_wx_params_t;

typedef struct k64_glow k64_glow_t;   // k64/fx/glow.h

typedef struct {
  u32 type;                 // the preset being approached
  bool random;              // pick a new preset every 25..60 s
  float change_s;           // seconds per transition (default 6)
  k64_wx_params_t cur;
  float timer, bolt_t, bolt_age;
  u32 rng;
  // precipitation
  float unit;
  u32 cap;
  k64_vec3_t *drop;         // metres, absolute; drawn wrapped into the box around the eye
  k64_particles_t *blk;
  u32 drawn;
} k64_weather_t;

// Starts clear. unit: model units per metre; max_drops is capped at 4096 (drops come from
// K64_ZONE_HEAP, the particle block from K64_ZONE_TEX); seed 0 picks a default.
void k64_weather_init(k64_weather_t *w, float unit, u32 max_drops, u32 seed);
// Picks preset K64_WX_* (out of range = clear). now: jump there at once (no lightning flash),
// otherwise the state glides over change_s seconds. Also restarts the random-change timer.
void k64_weather_set(k64_weather_t *w, u32 type, bool now);
// Advances the transition, random changes, lightning and the drops (box around `eye`).
void k64_weather_update(k64_weather_t *w, float dt, k64_vec3_t eye);
// Re-centres the drops on another eye without advancing time: split-screen calls it before
// each view's k64_weather_draw (after k64_kgfx_wait of the previous view).
void k64_weather_follow(k64_weather_t *w, k64_vec3_t eye);
// Fog ramp for the weather: the clear-sky ramp (metres) pulled in by fog / precipitation.
void k64_weather_fog(const k64_weather_t *w, float clear0, float clear1, int *start, int *end);
// Precipitation particles (current matrix: world, metres x unit). `mvp` is that matrix in
// float (for the particle scale). Sets its own RDP modes and texture.
void k64_weather_draw(k64_kgfx_list_t *l, k64_weather_t *w, const k64_glow_t *g, const k64_mat4_t *mvp,
                      const k64_viewport_t *vp);
