// Shared demo city (demos 60, 61, the 1xx showcases): a crossing of two roads splitting the
// ground in four blocks (brick houses, apartment blocks, glass towers on a plaza, a park), kerbs,
// lamp posts and sedans driving the roads, all built at load time with k64/geo.h and the
// textures from tools/k64texgen.py (demos/60_assets/assets). Drawn with one kgfx list section;
// the sky, fog colour and effects are the caller's.
//
// The demo's CMakeLists names the textures t_road, t_asphalt, ... (see 60_assets).
#pragma once
#include <k64/k64.h>
#include <k64/geo.h>
#include <k64/mat.h>

#define CITY_UNIT     256.f                // model units per metre (world within +-128 m)
#define CITY_MAX_CAR  8
#define CITY_MAX_LAMP 24

typedef struct { float pos, speed, lane; int axis, dir; k64_vec3_t p; float yaw; } city_car_t;

extern city_car_t city_cars[CITY_MAX_CAR];
extern u32 city_ncar;
extern k64_vec3_t city_lamps[CITY_MAX_LAMP];   // lamp heads (world, metres)
extern u32 city_nlamps;
extern u32 city_drawn_q;                       // quads in the last city_draw
extern u32 city_quads, city_fails, city_checks;
// Placed matrices of the last city_draw (fixed point, written back): world and per car.
extern k64_mtxfx_t city_mtx_world, city_mtx_car[CITY_MAX_CAR];

// Loads the textures and builds world + `ncar` cars; checks every geo fits (city_fails).
void city_init(u32 ncar, const char *tag);
// A geo from the shared vertex pool (for the caller's extra geometry).
void city_geo_new(k64_geo_t *g, u32 cap_quads);
// Writes the vertex pool back for the RSP: once, after city_init and the caller's own geometry.
void city_finish(void);
void city_update(float dt);
// World-space lights (directions towards the light) + ambient for the world and the cars.
void city_set_lights(const k64_kgfx_light_t *lt, u32 n, u8 ar, u8 ag, u8 ab);
// World and cars into the list (fog ramp in metres; viewport set by the caller).
void city_draw(k64_kgfx_list_t *l, const k64_mat4_t *viewproj, int fog0, int fog1);
// viewproj x placement(p, yaw) x scale(1 / unit): the matrix an object placed at p is drawn with.
void city_place_mtx(k64_mat4_t *out, const k64_mat4_t *viewproj, k64_vec3_t p, float yaw);
// A point in a placement's local frame (metres, +x forward) to world.
K64_INLINE k64_vec3_t city_local_to_world(k64_vec3_t p, float yaw, k64_vec3_t l) {
  float c = k64_cosf(yaw), s = k64_sinf(yaw);
  return (k64_vec3_t){ p.x + c * l.x + s * l.z, p.y + l.y, p.z - s * l.x + c * l.z };
}
