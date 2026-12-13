// Demo 104 — open city (showcase): a 5 x 5 grid of blocks cut by a ring and four avenues, with
// office towers of glass, brick and plastered blocks, a plaza with a fountain, two parks, street
// lamps and traffic lights at every inner crossing. Ten cars drive the grid on the right-hand
// lane (k64/vehicle.h arcade model), stop at red lights and behind each other, turn at random
// and get unstuck; eight pedestrians (demo 102's soldier rig) walk round the blocks and are
// knocked down by fast cars. The player walks (over-the-shoulder camera, k64/cam/tps.h) and can
// take any car (B): driving uses the chase camera (k64/cam/chase.h) pulled in by walls. Static
// collision is k64/col/city.h (boxes in a sector grid, flat ground), the moving actors meet in
// the spatial hash of k64/col/hash.h. At night the lamps light the streets (RSP point lights on
// the asphalt and pavements), headlights and windows glow.
//
// Controls on foot: stick move (camera relative), C buttons orbit, B take the nearest car.
// Driving: stick steer, A throttle, Z brake / reverse, R handbrake, C-down horn, B get out.
// C-up tapped: first-person view on / off (eyes on foot, hood when driving; held, it still
// tilts the orbit camera). A lens flare follows the sun (k64/fx/flare.h).
// D-pad left / right time of day, D-pad up weather, START pause.
//
// Front end (../common/front.h): title screen "METRO DRIVE" over the attract autopilot (walks to
// a car, drives a while, gets out, walks, again), main menu, FREE ROAM (hour, weather, traffic
// and pedestrian counts) and CHECKPOINT RUN (five crossings picked from the grid, lit by a beacon,
// against a time limit set by the difficulty; result card with the time or FAILED).
//
// Self-test (CPU): city grid built, ground / pavement / wall rays, a car settles on its wheels
// and accelerates, hash pairs, traffic light cycle, chase camera pulled in by a wall, soldier
// clips and scale, engine sound; on the first frame the city is drawn.
#include <k64/lod.h>
#include <k64/k64.h>
#include <k64/camera.h>
#include <k64/geo.h>
#include <k64/mat.h>
#include <k64/fx.h>
#include <k64/audio.h>
#include <k64/sfx.h>
#include "../common/showcase_music.h"

extern const u8 song[];   // demos/common/music/city.mid
#include <k64/model.h>
#include <k64/collision.h>
#include <k64/vehicle.h>
#include <k64/frustum.h>
#include "../common/showcase.h"
#include "../common/front.h"
#include "../common/owncars.h"
#include "../common/props.h"

#define W        320
#define H        240
#define UNIT     32.f                      // model units per metre (+-1024 m)
#define NEAR     0.3f
#define FAR      220.f
#define FOG0     70
#define FOG1     210
#define CS       16.f                      // soldiers: clip space scaled up (w precision)
#define NCAR     10
#define NPED     8
#define NPART    160
#define NWIN     64
#define NLAMP    50
#define NCH      33                        // 5 x 5 blocks of 48 m + 8 outer sectors
#define MAXBOX   320
#ifndef START_HOUR
#define START_HOUR 17.f
#endif

// audio
#define RATE     22050
#define FRAMES   1104                      // ~50 ms, multiple of 4
#define STEP_N   1300
#define HIT_N    5000
#define NOISE_N  4096
#define ENG_N    1024                      // engine loop (ENG_F firings)
#define ENG_F    16
#define HORN_N   200
#define MAXREC   (K64_MIXER_VOICES * ((FRAMES + 127) / 128) * 5 + (FRAMES + 127) / 128 + 1)

extern u8 t_asphalt[], t_paving[], t_concrete[], t_grass[], t_facade[], t_fglass[], t_brick[], t_roof[], t_bark[], t_leaves[];
extern u8 soldier[], soldier_end[], hero_glb[], hero_glb_end[];

static k64_sky_t sky;
static k64_weather_t wx;
static k64_glow_t glow;
static k64_glow_batch_t glows;
static k64_flare_t flare;
static k64_decal_t shadows, skids;        // blob shadows (per frame), skid marks (ring, 20 s)
static k64_decal_trail_t skid_tr[NCAR][2];
static k64_ribbon_t tail_rb[NCAR][2];      // tail light streaks at night
static k64_ribbon_batch_t ribbons;
static k64_tex_t ripple;                  // fountain water: 32x32 I8, scrolled (k64_mat_scroll)
static float ripple_s;
static k64_viewport_t vp K64_ALIGN(16), vp_u K64_ALIGN(16);
#define LIST_N 16384
static u64 *list_buf;  // heap (not bss): bank 0 is full

#define V(x, y, z) ((k64_vec3_t){ x, y, z })
static float sat(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }
static float absf(float v) { return v < 0.f ? -v : v; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float minf(float a, float b) { return a < b ? a : b; }
static float maxf(float a, float b) { return a > b ? a : b; }
static u32 rgba(float r, float g, float b, float a) {
  return (u32)(sat(r) * 255.f) << 24 | (u32)(sat(g) * 255.f) << 16 | (u32)(sat(b) * 255.f) << 8 | (u32)(sat(a) * 255.f);
}
static k64_vec3_t add(k64_vec3_t a, k64_vec3_t b) { return V(a.x + b.x, a.y + b.y, a.z + b.z); }
static k64_vec3_t sub(k64_vec3_t a, k64_vec3_t b) { return V(a.x - b.x, a.y - b.y, a.z - b.z); }
static k64_vec3_t mul(k64_vec3_t a, float k) { return V(a.x * k, a.y * k, a.z * k); }
static float dot(k64_vec3_t a, k64_vec3_t b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static float hdist(k64_vec3_t a, k64_vec3_t b) { float dx = a.x - b.x, dz = a.z - b.z; return k64_sqrtf(dx * dx + dz * dz); }
static float wrap_pi(float a) {
  while (a > K64_PI) a -= 2.f * K64_PI;
  while (a < -K64_PI) a += 2.f * K64_PI;
  return a;
}
static u32 rng = 0x2468ACEu;
static float rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return (float)(rng & 0xFFFF) / 65536.f; }
static float rnds(void) { return rnd() * 2.f - 1.f; }
static float yaw_to(k64_vec3_t from, k64_vec3_t to) { return k64_atan2f(to.x - from.x, -(to.z - from.z)); }
static float yaw_of(k64_vec3_t f) { return k64_atan2f(f.x, -f.z); }
static k64_vec3_t xform(const k64_mat4_t *m, k64_vec3_t p) {
  return V(m->m[0][0] * p.x + m->m[1][0] * p.y + m->m[2][0] * p.z + m->m[3][0],
           m->m[0][1] * p.x + m->m[1][1] * p.y + m->m[2][1] * p.z + m->m[3][1],
           m->m[0][2] * p.x + m->m[1][2] * p.y + m->m[2][2] * p.z + m->m[3][2]);
}
static void basis(k64_mat4_t *m, k64_vec3_t o, k64_vec3_t ax, k64_vec3_t ay, k64_vec3_t az) {
  k64_mat4_identity(m);
  m->m[0][0] = ax.x; m->m[0][1] = ax.y; m->m[0][2] = ax.z;
  m->m[1][0] = ay.x; m->m[1][1] = ay.y; m->m[1][2] = ay.z;
  m->m[2][0] = az.x; m->m[2][1] = az.y; m->m[2][2] = az.z;
  m->m[3][0] = o.x; m->m[3][1] = o.y; m->m[3][2] = o.z;
}
// viewproj x model x (1 / UNIT), fixed point
static void mvp_fixed(k64_mtxfx_t *out, const k64_mat4_t *viewproj, const k64_mat4_t *model) {
  k64_mat4_t sc, m, mvp;
  k64_mat4_scale(&sc, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
  k64_mat4_mul(&m, model, &sc);
  k64_mat4_mul(&mvp, viewproj, &m);
  k64_mtx_to_fixed(out, &mvp);
}
static void mat_scale_all(k64_mat4_t *m, float k) {
  for (int c = 0; c < 4; c++)
    for (int r = 0; r < 4; r++) m->m[c][r] *= k;
}
#define DEG (K64_PI / 180.f)

// ---- city layout -------------------------------------------------------------------------------
// Streets (x = const and z = const) at rc(i) = -120 + 48 i, i = 0..5, carriageway +-6 m; blocks
// centred at -96 + 48 i, +-18 m, raised 0.12 m (pavement), buildings within +-15 m. Barriers at
// +-129, grass out to +-220.
#define NODES    6
#define KERB     0.12f
static float rc(int i) { return -120.f + 48.f * (float)i; }
static float bc(int i) { return -96.f + 48.f * (float)i; }
static bool in_block(float v) {
  if (v <= -114.f || v >= 114.f) return false;
  float m = v + 120.f;
  m -= 48.f * (float)(int)(m / 48.f);
  return m > 6.f && m < 42.f;
}
static float ground_h(float x, float z) { return in_block(x) && in_block(z) ? KERB : 0.f; }
// block kinds: plaza (2,2), parks (1,3) and (3,1), towers on a few, houses elsewhere
enum { B_HOUSES, B_TOWER, B_PLAZA, B_PARK };
static int block_kind(int ix, int iz) {
  if (ix == 2 && iz == 2) return B_PLAZA;
  if ((ix == 1 && iz == 3) || (ix == 3 && iz == 1)) return B_PARK;
  if ((ix == 1 && iz == 1) || (ix == 3 && iz == 3) || (ix == 2 && iz == 3) || (ix == 4 && iz == 2)) return B_TOWER;
  return B_HOUSES;
}
// traffic lights at the inner crossings: 20 s cycle, north-south green 0-8, amber 8-10, east-west
// green 10-18, amber 18-20
static float light_t;
static bool has_light(int ix, int iz) { return ix >= 1 && ix <= 4 && iz >= 1 && iz <= 4; }
static int light_state(bool ns, float t) {   // 0 green, 1 amber, 2 red
  t -= 20.f * (float)(int)(t / 20.f);
  if (!ns) t = t >= 10.f ? t - 10.f : t + 10.f;
  return t < 8.f ? 0 : t < 10.f ? 1 : 2;
}
static const k64_vec3_t dirv[4] = { { 1, 0, 0 }, { 0, 0, 1 }, { -1, 0, 0 }, { 0, 0, -1 } };   // right of d is d + 1
static const float dir_yaw[4] = { K64_PI / 2.f, K64_PI, -K64_PI / 2.f, 0.f };
static k64_vec3_t node(int ix, int iz) { return V(rc(ix), 0.f, rc(iz)); }

// ---- materials and geometry pools --------------------------------------------------------------
enum { M_ASPH, M_PAVE, M_CONC, M_GRASS, M_FACADE, M_FGLASS, M_BRICK, M_ROOF, M_BARK, M_LEAVES, M_SOLID, M_WATER, M_POOL,
       M_COUNT };
static const u16 mat_cap[M_COUNT] = { 150, 160, 560, 220, 440, 120, 320, 140, 140, 60, 1000, 16, 70 };
static k64_tex_t tex[M_COUNT];
static k64_mat_t mats[M_COUNT], car_mat, wheel_mat, paint_env, glass_env;
static k64_mat_t line_mat;   // the world's M_SOLID quads (road centre lines): drawn right after the asphalt
static u32 mat_cull[M_COUNT];
static k64_geo_t geo[M_COUNT], wheel_g;
#define POOL_Q 4000
static k64_vtx_t *pool_v;                // POOL_Q quads, texture zone
static u32 pool_used;
static k64_vtx_t wheel_v[24 * 4] K64_ALIGN(16);

static void geo_new(k64_geo_t *g, u32 cap, float unit) {
  K64_ASSERT(pool_used + cap <= POOL_Q);
  k64_geo_init(g, pool_v + pool_used * 4, cap, unit);
  pool_used += cap;
}

// Quad p0..p3 (any winding) turned so its face looks along `face`; uv per corner or NULL.
static void quad(k64_geo_t *g, k64_vec3_t p0, k64_vec3_t p1, k64_vec3_t p2, k64_vec3_t p3, const float uv[4][2],
                 k64_vec3_t face) {
  k64_vec3_t p[4] = { p0, p1, p2, p3 };
  float u[4][2] = { { 0, 1 }, { 1, 1 }, { 1, 0 }, { 0, 0 } };
  if (uv) for (int i = 0; i < 4; i++) { u[i][0] = uv[i][0]; u[i][1] = uv[i][1]; }
  k64_vec3_t n = k64_vec3_cross(sub(p1, p0), sub(p3, p0));
  if (dot(n, face) < 0.f) {
    k64_vec3_t t = p[1]; p[1] = p[3]; p[3] = t;
    for (int k = 0; k < 2; k++) { float s = u[1][k]; u[1][k] = u[3][k]; u[3][k] = s; }
  }
  k64_geo_quad_ex(g, p, u, 0, 0);
}

// ---- chunks and collision boxes ----------------------------------------------------------------
// The map is built once per chunk (only the pieces whose centre falls in it) and once more for
// the collision boxes (cur_chunk -1), so each material's quads come out grouped by chunk.
static int cur_chunk;
static u16 chunk_q[M_COUNT][NCH + 1];
static k64_vec3_t chunk_lo[NCH], chunk_hi[NCH];
static k64_geo_faces_t chunk_f[M_COUNT][NCH];   // back-facing wall groups skipped on the CPU
static u32 drawn_q;
static k64_aabb_t cbox[MAXBOX];
static u16 nbox;
static k64_city_t city;
static u8 *citymem;
static u32 city_need;

static int chunk_of(float x, float z) {
  if (x > -120.f && x < 120.f && z > -120.f && z < 120.f) return (int)((z + 120.f) / 48.f) * 5 + (int)((x + 120.f) / 48.f);
  int s = (int)((k64_atan2f(z, x) + K64_PI) / (2.f * K64_PI) * 8.f);
  return 25 + (s < 0 ? 0 : s > 7 ? 7 : s);
}
static bool vis_pass(float x, float z) { return cur_chunk >= 0 && chunk_of(x, z) == cur_chunk; }
static bool col_pass(void) { return cur_chunk < 0; }
static void grow(k64_vec3_t p) {
  k64_vec3_t *lo = &chunk_lo[cur_chunk], *hi = &chunk_hi[cur_chunk];
  if (p.x < lo->x) lo->x = p.x;
  if (p.y < lo->y) lo->y = p.y;
  if (p.z < lo->z) lo->z = p.z;
  if (p.x > hi->x) hi->x = p.x;
  if (p.y > hi->y) hi->y = p.y;
  if (p.z > hi->z) hi->z = p.z;
}
static void col_box(k64_vec3_t lo, k64_vec3_t hi) {
  if (col_pass() && nbox < MAXBOX) cbox[nbox++] = (k64_aabb_t){ lo, hi };
}
// Visual box, tiled about one repeat per `rep` metres.
static void vis_box(int m, k64_vec3_t lo, k64_vec3_t hi, u32 faces, float rep) {
  if (!vis_pass((lo.x + hi.x) * 0.5f, (lo.z + hi.z) * 0.5f)) return;
  float dx = hi.x - lo.x, dz = hi.z - lo.z, dy = hi.y - lo.y;
  float tu = (dx > dz ? dx : dz) / rep, tv = dy / rep;
  k64_geo_box(&geo[m], lo, hi, tu < 1.f ? 1.f : tu, tv < 0.25f ? 0.25f : tv, faces);
  grow(lo);
  grow(hi);
}
static void wbox(int m, k64_vec3_t lo, k64_vec3_t hi, float rep) {
  vis_box(m, lo, hi, K64_GEO_ALL & ~K64_GEO_NY, rep);
  col_box(lo, hi);
}
// Horizontal quad x0..x1, z0..z1 at height y facing up, `rep` texture repeats per side.
static void floor_q(int m, float x0, float z0, float x1, float z1, float y, float rep) {
  if (!vis_pass((x0 + x1) * 0.5f, (z0 + z1) * 0.5f)) return;
  const float uv[4][2] = { { 0, rep }, { rep, rep }, { rep, 0 }, { 0, 0 } };
  quad(&geo[m], V(x0, y, z1), V(x1, y, z1), V(x1, y, z0), V(x0, y, z0), uv, V(0, 1, 0));
  grow(V(x0, y, z0));
  grow(V(x1, y, z1));
}
static void color(int m, u8 r, u8 g, u8 b) { k64_geo_color(&geo[m], r, g, b); }

// ---- map ---------------------------------------------------------------------------------------
static k64_vec3_t lamp_head[NLAMP];
static u32 nlamp;
static k64_vec3_t win_pos[NWIN];
static u32 nwin;
static k64_vec3_t sig_pos[16][2];   // traffic light heads per inner crossing: [0] faces x traffic, [1] z
static k64_vec3_t sig_base[16];     // their pole bases
#define NBENCH 32
static k64_vec3_t bench_pos[NBENCH];  // plaza benches (draw_props), quarter turn in bench_dir
static u8 bench_dir[NBENCH];
static u32 nbench;

// Building: walls in m (textured every `rep` m), flat roof, a parapet; lit windows for the night.
static void building(int m, float x0, float z0, float x1, float z1, float h, float rep) {
  vis_box(m, V(x0, 0.f, z0), V(x1, h, z1), K64_GEO_SIDES, rep);
  floor_q(M_ROOF, x0, z0, x1, z1, h, maxf(1.f, (x1 - x0) / 8.f));
  color(M_CONC, 150, 148, 142);
  vis_box(M_CONC, V(x0 - 0.15f, h, z0 - 0.15f), V(x1 + 0.15f, h + 0.5f, z1 + 0.15f), K64_GEO_SIDES, 2.f);
  color(M_CONC, 255, 255, 255);
  col_box(V(x0, 0.f, z0), V(x1, h + 0.5f, z1));
  if (col_pass())
    for (int i = 0; i < 3 && nwin < NWIN; i++) {
      if (rnd() < 0.4f) continue;
      float y = 2.f + rnd() * (h - 4.f);
      int side = (int)(rnd() * 4.f) & 3;
      float u = 0.2f + 0.6f * rnd();
      k64_vec3_t p = side == 0 ? V(x0 + (x1 - x0) * u, y, z0 - 0.3f) : side == 1 ? V(x1 + 0.3f, y, z0 + (z1 - z0) * u)
                   : side == 2 ? V(x0 + (x1 - x0) * u, y, z1 + 0.3f) : V(x0 - 0.3f, y, z0 + (z1 - z0) * u);
      win_pos[nwin++] = p;
    }
}

static void tree(float x, float z) {
  if (vis_pass(x, z)) {
    k64_geo_cyl(&geo[M_BARK], V(x, KERB, z), 0.25f, 0.18f, 3.2f, 6, 1.f, 2.f, false);
    k64_geo_cross(&geo[M_LEAVES], V(x, 2.f, z), 5.f, 5.f);
    grow(V(x - 2.6f, 0, z - 2.6f));
    grow(V(x + 2.6f, 7.2f, z + 2.6f));
  }
  col_box(V(x - 0.25f, 0, z - 0.25f), V(x + 0.25f, 3.f, z + 0.25f));
}

static void lamp(float x, float z) {
  if (col_pass() && nlamp < NLAMP) lamp_head[nlamp++] = V(x, 5.f + PROP_LAMP_LANTERN * 0.5f + 0.1f, z);   // glows 0.1 lower
  if (vis_pass(x, z)) {   // the lamp itself is a prop instance (draw_props), the light pool stays here
    const float uv[4][2] = { { 0, 1 }, { 1, 1 }, { 1, 0 }, { 0, 0 } };
    quad(&geo[M_POOL], V(x - 4.f, 0.1f, z + 4.f), V(x + 4.f, 0.1f, z + 4.f), V(x + 4.f, 0.1f, z - 4.f), V(x - 4.f, 0.1f, z - 4.f),
         uv, V(0, 1, 0));
    grow(V(x - 4.f, 0.f, z - 4.f));
    grow(V(x + 4.f, 5.8f, z + 4.f));
  }
  col_box(V(x - 0.1f, 0, z - 0.1f), V(x + 0.1f, 5.f, z + 0.1f));
}

static void block(int ix, int iz) {
  float cx = bc(ix), cz = bc(iz);
  int kind = block_kind(ix, iz);
  // pavement slab (top + kerb sides), grass in parks
  color(M_CONC, 170, 168, 160);
  vis_box(M_CONC, V(cx - 18.f, 0.f, cz - 18.f), V(cx + 18.f, KERB, cz + 18.f), K64_GEO_SIDES, 4.f);
  color(M_CONC, 255, 255, 255);
  if (kind == B_PARK) {
    floor_q(M_PAVE, cx - 18.f, cz - 18.f, cx + 18.f, cz - 15.f, KERB, 1.f);
    floor_q(M_PAVE, cx - 18.f, cz + 15.f, cx + 18.f, cz + 18.f, KERB, 1.f);
    floor_q(M_PAVE, cx - 18.f, cz - 15.f, cx - 15.f, cz + 15.f, KERB, 1.f);
    floor_q(M_PAVE, cx + 15.f, cz - 15.f, cx + 18.f, cz + 15.f, KERB, 1.f);
    floor_q(M_GRASS, cx - 15.f, cz - 15.f, cx + 15.f, cz + 15.f, KERB, 4.f);
    for (int i = 0; i < 9; i++) tree(cx - 10.f + 10.f * (float)(i % 3) + rnds() * 2.f, cz - 10.f + 10.f * (float)(i / 3) + rnds() * 2.f);
  } else floor_q(M_PAVE, cx - 18.f, cz - 18.f, cx + 18.f, cz + 18.f, KERB, 6.f);
  if (kind == B_PLAZA) {   // fountain: basin, water, column with a bowl; benches of concrete
    color(M_CONC, 200, 194, 180);
    if (vis_pass(cx, cz)) {
      k64_geo_cyl(&geo[M_CONC], V(cx, KERB, cz), 4.f, 4.f, 0.6f, 14, 6.f, 0.4f, false);
      k64_geo_cyl(&geo[M_CONC], V(cx, KERB, cz), 0.4f, 0.3f, 2.4f, 8, 1.f, 1.f, false);
      k64_geo_cyl(&geo[M_CONC], V(cx, 2.f, cz), 1.1f, 1.4f, 0.3f, 10, 2.f, 0.2f, true);
      k64_geo_disc(&geo[M_WATER], V(cx, 0.6f, cz), 3.95f, 14, true);
      grow(V(cx - 4.1f, 0.f, cz - 4.1f));
      grow(V(cx + 4.1f, 2.5f, cz + 4.1f));
    }
    col_box(V(cx - 3.6f, 0.f, cz - 3.6f), V(cx + 3.6f, 0.72f, cz + 3.6f));
    col_box(V(cx - 0.4f, 0.f, cz - 0.4f), V(cx + 0.4f, 2.4f, cz + 0.4f));
    for (int i = 0; i < 4; i++) {
      float a = (float)i * K64_PI * 0.5f, x = cx + k64_sinf(a) * 9.f, z = cz + k64_cosf(a) * 9.f;
      bool ax = (i & 1) == 0;
      // two park benches facing the fountain
      for (int j = -1; j <= 1; j += 2) {
        float bx = x + (ax ? 1.1f * j : 0.f), bz = z + (ax ? 0.f : 1.1f * j);
        if (col_pass() && nbench < NBENCH) {   // the bench is a prop instance (draw_props)
          bench_pos[nbench] = V(bx, KERB, bz);
          bench_dir[nbench++] = (u8)i;
        }
        col_box(V(bx - (ax ? 0.9f : 0.3f), 0.f, bz - (ax ? 0.3f : 0.9f)), V(bx + (ax ? 0.9f : 0.3f), 0.9f, bz + (ax ? 0.3f : 0.9f)));
      }
      tree(cx + (i & 1 ? 11.f : -11.f), cz + (i & 2 ? 11.f : -11.f));
    }
    color(M_CONC, 255, 255, 255);
  } else if (kind == B_TOWER) {
    float h = 40.f + rnd() * 20.f;
    building(M_FGLASS, cx - 13.f, cz - 13.f, cx + 13.f, cz + 13.f, h, 8.f);
    color(M_CONC, 120, 122, 128);
    vis_box(M_CONC, V(cx - 15.f, KERB, cz - 15.f), V(cx + 15.f, 4.f, cz + 15.f), K64_GEO_SIDES | K64_GEO_PY, 3.f);   // podium
    col_box(V(cx - 15.f, 0.f, cz - 15.f), V(cx + 15.f, 4.f, cz + 15.f));
    color(M_CONC, 255, 255, 255);
  } else if (kind == B_HOUSES) {   // four buildings, one per quarter, a lane between them
    for (int q = 0; q < 4; q++) {
      float x0 = q & 1 ? cx + 1.f : cx - 15.f, z0 = q & 2 ? cz + 1.f : cz - 15.f;
      float h = 8.f + rnd() * 22.f;
      bool brick = rnd() < 0.45f;
      if (brick) color(M_BRICK, 255, 255, 255);
      else {
        u8 c = (u8)(200 + rnd() * 55.f);
        color(M_FACADE, c, (u8)(c - rnd() * 30.f), (u8)(c - rnd() * 50.f));
      }
      building(brick ? M_BRICK : M_FACADE, x0, z0, x0 + 14.f, z0 + 14.f, h, brick ? 4.f : 6.f);
    }
    color(M_FACADE, 255, 255, 255);
  }
  // lamps on two corners
  lamp(cx - 17.2f, cz - 17.2f);
  lamp(cx + 17.2f, cz + 17.2f);
}

static void signal(int ix, int iz) {
  // pole on the north-east corner of the crossing, one head per axis
  k64_vec3_t n = node(ix, iz);
  float x = n.x + 6.8f, z = n.z - 6.8f;
  int k = (iz - 1) * 4 + (ix - 1);
  if (col_pass()) {
    sig_pos[k][0] = V(x - 0.25f, 3.6f, z);
    sig_pos[k][1] = V(x, 3.6f, z + 0.25f);
  }
  if (col_pass()) sig_base[k] = V(x, KERB, z);   // the signal is a prop instance (draw_props)
  col_box(V(x - 0.1f, 0, z - 0.1f), V(x + 0.1f, 3.2f, z + 0.1f));
}

static void build_map(void) {
  u32 save = rng;
  rng = 0xC17Bu;
  if (col_pass()) nlamp = nwin = nbench = 0;
  // asphalt under the whole grid (24 m slabs), grass outside
  for (int iz = 0; iz < 11; iz++)
    for (int ix = 0; ix < 11; ix++) {
      float x0 = -132.f + 24.f * ix, z0 = -132.f + 24.f * iz;
      floor_q(M_ASPH, x0, z0, x0 + 24.f, z0 + 24.f, 0.f, 3.f);
    }
  for (int iz = 0; iz < 14; iz++)
    for (int ix = 0; ix < 14; ix++) {
      float x0 = -224.f + 32.f * ix, z0 = -224.f + 32.f * iz;
      if (x0 >= -132.f && x0 + 32.f <= 132.f && z0 >= -132.f && z0 + 32.f <= 132.f) continue;
      if (x0 + 32.f > -132.f && x0 < 132.f && z0 + 32.f > -132.f && z0 < 132.f) {   // edge tiles: clip to the asphalt
        float a0 = x0, a1 = x0 + 32.f, b0 = z0, b1 = z0 + 32.f;
        if (b0 < -132.f) { floor_q(M_GRASS, a0, b0, a1, -132.f, -0.02f, 8.f); continue; }
        if (b1 > 132.f) { floor_q(M_GRASS, a0, 132.f, a1, b1, -0.02f, 8.f); continue; }
        if (a0 < -132.f) { floor_q(M_GRASS, a0, b0, -132.f, b1, -0.02f, 8.f); continue; }
        if (a1 > 132.f) { floor_q(M_GRASS, 132.f, b0, a1, b1, -0.02f, 8.f); continue; }
        continue;
      }
      floor_q(M_GRASS, x0, z0, x0 + 32.f, z0 + 32.f, -0.02f, 8.f);
    }
  // centre lines between the crossings
  color(M_SOLID, 230, 220, 160);
  for (int i = 0; i < NODES; i++)
    for (int j = 0; j < NODES - 1; j++) {
      float a = rc(j) + 7.f, b = rc(j + 1) - 7.f, s = rc(i);
      floor_q(M_SOLID, s - 0.08f, a, s + 0.08f, b, 0.015f, 1.f);
      floor_q(M_SOLID, a, s - 0.08f, b, s + 0.08f, 0.015f, 1.f);
    }
  color(M_SOLID, 255, 255, 255);
  // blocks, signals, ring barriers
  for (int iz = 0; iz < 5; iz++)
    for (int ix = 0; ix < 5; ix++) block(ix, iz);
  for (int iz = 1; iz <= 4; iz++)
    for (int ix = 1; ix <= 4; ix++) signal(ix, iz);
  color(M_CONC, 200, 196, 186);
  wbox(M_CONC, V(-130.f, 0.f, -130.f), V(130.f, 1.2f, -128.5f), 2.f);
  wbox(M_CONC, V(-130.f, 0.f, 128.5f), V(130.f, 1.2f, 130.f), 2.f);
  wbox(M_CONC, V(-130.f, 0.f, -128.5f), V(-128.5f, 1.2f, 128.5f), 2.f);
  wbox(M_CONC, V(128.5f, 0.f, -128.5f), V(130.f, 1.2f, 128.5f), 2.f);
  color(M_CONC, 255, 255, 255);
  // skyline: far towers past the grass (no collision)
  rng = 0xBEEF5u;
  for (int i = 0; i < 16; i++) {
    float a = (float)i / 16.f * 2.f * K64_PI + rnd() * 0.2f, d = 175.f + rnd() * 30.f;
    float x = k64_sinf(a) * d, z = k64_cosf(a) * d, w = 8.f + rnd() * 8.f, h = 20.f + rnd() * 40.f;
    u8 c = (u8)(110 + rnd() * 50);
    color(M_FGLASS, c, c, (u8)(c + 20));
    vis_box(M_FGLASS, V(x - w, 0.f, z - w), V(x + w, h, z + w), K64_GEO_SIDES, 8.f);
  }
  color(M_FGLASS, 255, 255, 255);
  rng = save;
}

static void build_world(void) {
  for (int c = 0; c < NCH; c++) { chunk_lo[c] = V(1e9f, 1e9f, 1e9f); chunk_hi[c] = V(-1e9f, -1e9f, -1e9f); }
  cur_chunk = -1;
  build_map();
  for (cur_chunk = 0; cur_chunk < NCH; cur_chunk++) {
    for (int m = 0; m < M_COUNT; m++) chunk_q[m][cur_chunk] = (u16)geo[m].nq;
    build_map();
  }
  for (int m = 0; m < M_COUNT; m++) chunk_q[m][NCH] = (u16)geo[m].nq;
  for (int m = 0; m < M_COUNT; m++)
    for (int c = 0; c < NCH; c++) k64_geo_faces_build(&geo[m], chunk_q[m][c], chunk_q[m][c + 1] - chunk_q[m][c], &chunk_f[m][c]);
  city_need = k64_city_mem_size(cbox, nbox, 16.f);
}

// Rays for the car wheels and the camera: the city's boxes, its ground plane raised on the
// pavements (kerbs are not boxes: a wheel ray landing on a block sees y = KERB).
static bool ray_world(void *user, k64_vec3_t from, k64_vec3_t to, k64_col_hit_t *hit) {
  (void)user;
  bool got = k64_city_ray(&city, from, to, hit);
  if (got && hit->id != K64_CITY_GROUND) return true;
  float gh = ground_h(from.x, from.z);
  if (from.y < gh || to.y >= gh) return false;
  float t = (from.y - gh) / (from.y - to.y);
  hit->t = t;
  hit->pos = add(from, mul(sub(to, from), t));
  hit->pos.y = gh;
  hit->normal = V(0, 1, 0);
  hit->id = K64_CITY_GROUND;
  return true;
}

// ---- particles ---------------------------------------------------------------------------------
static k64_part_t part_buf[NPART];
static k64_part_pool_t parts;            // k64/fx/part.h: sparks (ballistic), smoke (drag, rise, grow)
static void part_add(k64_vec3_t p, k64_vec3_t v, float life, float size, u32 rgb, u8 sprite) {
  k64_part_add(&parts, p, v, life, size, rgb, sprite, 0);
}
static void part_update(float dt) { k64_part_update(&parts, dt); }

// ---- people ------------------------------------------------------------------------------------
enum { C_IDLE, C_WALK, C_RUN, C_AIM, C_AIMWALK, C_HIT, C_DIE, C_COUNT };
static const char *const clip_names[C_COUNT] = { "idle", "walk", "run", "aim", "aimwalk", "hit", "die" };
static int clip_id[C_COUNT];
static u32 clip_nf[C_COUNT];
static float upm;                          // soldier model units per metre

typedef struct {
  k64_model_t m;
  k64_mat4_t world;
  k64_vec3_t pos;
  float yaw;
  int clip, pclip;
  float frame, pframe, blend;
  bool drawn;
  // pedestrians: block, place on its walk round (0..132 m), direction, down time
  int bx, bz;
  float u, dir, down_t;
  u8 lod;                     // level of detail (char_lod)
} actor_t;
static const k64_lod_t char_lod = { 4, { 70.f, 50.f, 37.f }, 0.15f, 1.f };   // soldiers / hero: radius in px, LOD 3 = welded ~150 tris
static actor_t ped[NPED], hero;
static int nped_on = NPED;               // pedestrians in play (front end: 0, 3 or 8)

static void set_clip(actor_t *e, int c) {
  if (e->clip == c) return;
  e->pclip = e->clip; e->pframe = e->frame;
  e->clip = c; e->frame = 0.f; e->blend = 0.f;
}
static void actor_pose(actor_t *e) {
  float f = e->clip == C_DIE ? minf(e->frame, (float)clip_nf[C_DIE] - 1.f) : e->frame;
  if (e->blend < 1.f) {
    float pf = e->pclip == C_DIE ? minf(e->pframe, (float)clip_nf[C_DIE] - 1.f) : e->pframe;
    k64_model_pose_blend(&e->m, (u32)clip_id[e->pclip], pf, (u32)clip_id[e->clip], f, e->blend);
  } else k64_model_pose_clip(&e->m, (u32)clip_id[e->clip], f);
  k64_vec3_t fw = V(k64_sinf(e->yaw), 0, -k64_cosf(e->yaw)), up = V(0, 1, 0);
  k64_mat4_t b, s;
  basis(&b, e->pos, k64_vec3_cross(up, fw), up, fw);
  k64_mat4_scale(&s, 1.f / upm, 1.f / upm, 1.f / upm);
  k64_mat4_mul(&e->world, &b, &s);
}

// walk round the block at 16.3 m from its centre
static k64_vec3_t ped_at(const actor_t *p, float u) {
  const float h = 16.3f;
  while (u < 0.f) u += 4.f * 2.f * h;
  while (u >= 4.f * 2.f * h) u -= 4.f * 2.f * h;
  int side = (int)(u / (2.f * h));
  float t = u - (float)side * 2.f * h - h;
  float x = side == 0 ? t : side == 1 ? h : side == 2 ? -t : -h;
  float z = side == 0 ? -h : side == 1 ? t : side == 2 ? h : -t;
  return V(bc(p->bx) + x, KERB, bc(p->bz) + z);
}
static void ped_spawn(actor_t *p, int k) {
  p->bx = (k * 3 + 1) % 5;
  p->bz = (k * 2 + (k >> 2)) % 5;
  p->u = rnd() * 130.f;
  p->dir = k & 1 ? 1.f : -1.f;
  p->down_t = 0.f;
  p->pos = ped_at(p, p->u);
  p->clip = p->pclip = C_WALK;
  p->frame = rnd() * 30.f;
  p->blend = 1.f;
}

// ---- cars --------------------------------------------------------------------------------------
typedef struct { float tx, wz, wr, lx, hy, hz, ty, tz, len; } car_kind_t;
static const car_kind_t kinds[2] = {
  { 0.82f, 1.40f, 0.33f, 0.62f, 0.60f, 2.42f, 0.70f, -2.40f, 2.5f },   // sedan
  { 0.80f, 1.30f, 0.33f, 0.55f, 0.58f, 2.24f, 0.66f, -2.12f, 2.3f },   // coupe
};
// Paint: random per car at start (own generator: the city's rnd() sequence stays the same);
// the driven car cycles through `palette` with C-left / C-right (owncar_recolor, no rebuild).
static u8 paint_col[NCAR][3];
static const u8 palette[][3] = { { 220, 36, 36 },  { 30, 90, 220 },  { 250, 200, 30 }, { 235, 235, 240 }, { 30, 150, 80 },
                                 { 160, 50, 170 }, { 250, 120, 20 }, { 44, 44, 50 },   { 90, 200, 230 },  { 170, 170, 178 },
                                 { 240, 90, 160 }, { 150, 220, 40 }, { 20, 150, 150 }, { 200, 160, 70 },  { 120, 20, 30 },
                                 { 20, 30, 90 } };
#define NPAL ((int)K64_ARRAY_LEN(palette))
static int pick_col[NCAR];   // palette index once the player picked a colour (-1: the random one)
static u32 paint_rng = 0x9E3779B9u;
static float paint_rnd(void) {
  paint_rng ^= paint_rng << 13;
  paint_rng ^= paint_rng >> 17;
  paint_rng ^= paint_rng << 5;
  return (float)(paint_rng & 0xFFFF) / 65536.f;
}

// Random paint of car k: a saturated hue, or (one in four) white / grey / black.
static void random_paint(int k) {
  u8 *o = paint_col[k];
  pick_col[k] = -1;
  if (paint_rnd() < 0.25f) {
    u8 v = (u8)(30 + (int)(paint_rnd() * 3.f) % 3 * 100);
    o[0] = o[1] = v;
    o[2] = (u8)(v + 6);
    return;
  }
  float h = paint_rnd() * 6.f, sat = 0.70f + 0.28f * paint_rnd(), val = 0.60f + 0.35f * paint_rnd();
  int i = (int)h % 6;
  float f = h - (float)(int)h, p = val * (1.f - sat), q = val * (1.f - sat * f), t = val * (1.f - sat * (1.f - f));
  float rgb[6][3] = { { val, t, p }, { q, val, p }, { p, val, t }, { p, q, val }, { t, p, val }, { val, p, q } };
  for (int c = 0; c < 3; c++) o[c] = (u8)(rgb[i][c] * 255.f);
}
typedef struct {
  k64_veh_arcade_t a;
  k64_veh_input_t in;
  k64_veh_result_t res;
  k64_vec3_t org, rt, up, fw, wheel[4];
  float speed, spin, stuck_t, rev_t, vt;
  int kind, ix, iz, d, nd;   // traffic: segment from node (ix, iz) along d, then nd at the next node
  bool ai, braking;
} car_t;
static car_t car[NCAR];
static int ncar_on = NCAR;               // cars in play: car 0 (the player's) and the traffic (front end: 1, 5 or 10)
// The cars are the showcase's own models (demos/101_drive/make_cars.py, demos/common/owncars.h):
// saloons, estates and hatchbacks drive as sedans, coupes and the supercar as coupes. Each is
// scaled to the kind's body (2 len x 1.9 m) and its wheels sit on the model's own axles.
extern const u8 own_cars_rom[], own_cars_rom_end[];
static owncars_t own_cars;
static owncar_t occ[NCAR];
static const u8 car_style[2][5] = { { OWNCAR_SALOON, OWNCAR_ESTATE, OWNCAR_HATCH, OWNCAR_SALOON, OWNCAR_ESTATE },
                                    { OWNCAR_COUPE, OWNCAR_SUPER, OWNCAR_COUPE, OWNCAR_SUPER, OWNCAR_COUPE } };
#define CAR_NEAR 25.f   // full model and its own wheels up to here, then the whole-body mesh

static void build_car(car_t *c, int k) {
  random_paint(k);
  owncar_alloc(&own_cars, &occ[k]);
  owncar_build(&own_cars, &occ[k], car_style[c->kind][(k >> 1) % 5], k, 2.f * kinds[c->kind].len, 1.9f, UNIT, paint_col[k]);
}

static void car_tune(car_t *c, float top) {
  const car_kind_t *d = &kinds[c->kind];
  k64_veh_arcade_t *a = &c->a;
  for (int i = 0; i < 4; i++) a->wheel[i] = V((i & 1) ? d->tx : -d->tx, 0.f, i < 2 ? d->wz : -d->wz);
  a->wheel_r = d->wr;
  a->wheelbase = 2.f * d->wz;
  a->steer_max = 0.6f;
  a->engine = 9.f;
  a->brake = 14.f;
  a->max_speed = 1.25f * top;
  a->roll_drag = 0.02f;
  float dr = (a->engine * 0.2f / top - a->roll_drag) / top;
  a->drag = dr > 0.f ? dr : 0.f;
  a->body_z = d->wz * 0.8f;
  a->ray = ray_world;
  a->push = k64_city_sphere_push;
  a->user = &city;
}

static void car_pose(car_t *c) {
  k64_veh_arcade_t *a = &c->a;
  c->rt = a->right; c->up = a->up; c->fw = a->fwd;
  k64_vec3_t m = V(0, 0, 0);
  for (int i = 0; i < 4; i++) { c->wheel[i] = k64_veh_arcade_wheel_pos(a, i); m = add(m, c->wheel[i]); }
  c->org = sub(mul(m, 0.25f), mul(c->up, a->wheel_r));
  c->speed = dot(a->vel, c->fw);
}

static bool seg_ok(int ix, int iz, int d) {
  int nx = ix + (int)dirv[d].x, nz = iz + (int)dirv[d].z;
  return nx >= 0 && nx < NODES && nz >= 0 && nz < NODES;
}
// next direction at the end of the segment: 60 % straight, 20 % left, 20 % right (when possible)
static void car_choose(car_t *c) {
  int nx = c->ix + (int)dirv[c->d].x, nz = c->iz + (int)dirv[c->d].z;
  for (int tries = 0; tries < 8; tries++) {
    float r = rnd();
    int nd = r < 0.6f ? c->d : r < 0.8f ? (c->d + 3) & 3 : (c->d + 1) & 3;
    if (seg_ok(nx, nz, nd)) { c->nd = nd; return; }
  }
  for (int nd = 0; nd < 4; nd++)
    if (nd != ((c->d + 2) & 3) && seg_ok(nx, nz, nd)) { c->nd = nd; return; }
  c->nd = (c->d + 2) & 3;
}
// Segment from where the car is: heading -> d, the node behind on its street.
static void car_seg_from_pos(car_t *c) {
  int best = 0;
  float bd = -2.f;
  for (int d = 0; d < 4; d++) {
    float k = dot(dirv[d], c->fw);
    if (k > bd) { bd = k; best = d; }
  }
  c->d = best;
  float along = best & 1 ? c->a.pos.z : c->a.pos.x, across = best & 1 ? c->a.pos.x : c->a.pos.z;
  int ia = (int)((along + 120.f) / 48.f + (dirv[best].x + dirv[best].z < 0.f ? 0.999f : 0.f));
  int ic = (int)((across + 120.f) / 48.f + 0.5f);
  ic = ic < 0 ? 0 : ic > 5 ? 5 : ic;
  ia = ia < 0 ? 0 : ia > 5 ? 5 : ia;
  if (!seg_ok(best & 1 ? ic : ia, best & 1 ? ia : ic, best)) ia += dirv[best].x + dirv[best].z < 0.f ? 1 : -1;
  c->ix = best & 1 ? ic : ia;
  c->iz = best & 1 ? ia : ic;
  car_choose(c);
}

static k64_vec3_t player_pos(void);
static void car_spawn(car_t *c, bool far) {
  for (int tries = 0; tries < 40; tries++) {
    int ix = (int)(rnd() * 6.f), iz = (int)(rnd() * 6.f), d = (int)(rnd() * 4.f) & 3;
    if (ix > 5 || iz > 5 || !seg_ok(ix, iz, d)) continue;
    k64_vec3_t p = add(add(node(ix, iz), mul(dirv[d], 10.f + rnd() * 20.f)), mul(dirv[(d + 1) & 3], 3.f));
    if (far && hdist(p, player_pos()) < 60.f) continue;
    bool clear = true;
    for (int k = 0; k < ncar_on; k++)
      if (&car[k] != c && hdist(car[k].a.pos, p) < 8.f) clear = false;
    if (!clear) continue;
    p.y = 0.8f;
    k64_veh_arcade_init(&c->a, p, dir_yaw[d]);
    car_tune(c, 16.f);
    c->ix = ix; c->iz = iz; c->d = d;
    c->stuck_t = c->rev_t = 0.f;
    car_pose(c);
    car_choose(c);
    return;
  }
}

// Traffic: lane following with a look-ahead point, turns through a waypoint past the crossing,
// red / amber lights, a gap to the car in front.
static float hero_x, hero_z;
static bool hero_on_foot;
static void car_ai(car_t *c, int self, float dt) {
  k64_vec3_t D = dirv[c->d], R = dirv[(c->d + 1) & 3], n0 = node(c->ix, c->iz), n1 = add(n0, mul(D, 48.f));
  k64_vec3_t D2 = dirv[c->nd], R2 = dirv[(c->nd + 1) & 3];
  k64_vec3_t p = c->a.pos;
  if (dot(sub(p, n1), D) > -9.f && dot(sub(p, n1), D2) > (c->nd == c->d ? 0.f : 2.f)) {   // into the next segment
    c->ix += (int)D.x; c->iz += (int)D.z; c->d = c->nd;
    car_choose(c);
    D = dirv[c->d]; R = dirv[(c->d + 1) & 3]; n0 = node(c->ix, c->iz); n1 = add(n0, mul(D, 48.f));
    D2 = dirv[c->nd]; R2 = dirv[(c->nd + 1) & 3];
  }
  float s = dot(sub(p, n0), D);
  k64_vec3_t tgt = s < 36.f ? add(add(n0, mul(D, minf(s + 9.f, 42.f))), mul(R, 3.f)) : add(add(n1, mul(D2, 8.f)), mul(R2, 3.f));
  float vt = 11.f;
  if (c->nd != c->d && s > 28.f) vt = 5.f;
  int nx = c->ix + (int)D.x, nz = c->iz + (int)D.z;
  if (has_light(nx, nz) && s < 38.5f && light_state((c->d & 1) != 0, light_t) != 0) vt = minf(vt, maxf(0.f, (38.5f - s) * 1.2f));
  // gap to whatever is ahead in the lane: cars, the player on foot
  for (int k = 0; k <= ncar_on; k++) {
    k64_vec3_t q;
    if (k < ncar_on) { if (k == self) continue; q = car[k].a.pos; }
    else { if (!hero_on_foot) continue; q = V(hero_x, 0.f, hero_z); }
    k64_vec3_t r = sub(q, p);
    float along = dot(r, c->fw), lat = dot(r, c->rt);
    if (along > 0.f && along < 18.f && absf(lat) < 2.2f) vt = minf(vt, maxf(0.f, (along - 6.f) * 1.2f));
  }
  c->vt = vt;
  float err = wrap_pi(yaw_to(p, tgt) - yaw_of(c->fw));
  c->in = (k64_veh_input_t){ 0 };
  c->in.steer = clampf(err * 2.5f, -1.f, 1.f);
  if (vt < 0.5f && c->speed < 1.f) c->in.handbrake = true;
  else if (c->speed < vt) c->in.throttle = clampf((vt - c->speed) * 0.5f, 0.f, 1.f);
  else c->in.brake = clampf((c->speed - vt) * 0.4f, 0.f, 1.f);
  if (c->speed < -0.5f && c->rev_t <= 0.f) c->in.throttle = 1.f;
  // stuck against something: back off 1.5 s steering the other way, then try again
  if (c->rev_t > 0.f) {
    c->rev_t -= dt;
    c->in = (k64_veh_input_t){ .brake = 1.f, .steer = -c->in.steer };
  } else if (vt > 3.f && c->speed < 0.5f) {
    c->stuck_t += dt;
    if (c->stuck_t > 2.f && ((int)(c->stuck_t * 2.f) & 3) == 0) c->rev_t = 1.5f;
  }
  if (c->speed > 2.f) c->stuck_t = 0.f;
}

// ---- player ------------------------------------------------------------------------------------
static const k64_vec3_t spawn = { -6.f, KERB, 16.f };
static k64_cam_tps_t cam;
static k64_cam_chase_t chase;
static int pcar = -1;                     // car being driven
static float paint_t;                     // seconds the paint hint stays up
static float p_speed, step_acc, horn_t;
static bool fpv;                           // first-person view (C-up tap)
static float cup_t;                        // how long C-up has been held
static bool autopilot = true;
static int ap_phase;                       // 0 walk to the car, 1 drive, 2 walk about
static float ap_t;
static float lamp_k, hour = START_HOUR;
static int knocked;

// ---- checkpoint run (front end): five crossings of the grid, a beacon on the next one -----------
#define NCP 5
static bool run_on;
static int run_idx, run_node[NCP][2];
static float run_t, run_clock;             // time left, time used
static k64_vec3_t player_pos(void) { return pcar >= 0 ? car[pcar].a.pos : hero.pos; }

// ---- audio -------------------------------------------------------------------------------------
static s16 step_s[STEP_N + 1] K64_ALIGN(16), hit_s[HIT_N + 1] K64_ALIGN(16), noise_s[NOISE_N + 1] K64_ALIGN(16),
    eng_s[ENG_N + 1] K64_ALIGN(16), horn_s[HORN_N + 1] K64_ALIGN(16);
static k64_mixer_t mixer;
static k64_mixrec_t recs[MAXREC] K64_ALIGN(16);
static s16 test_buf[FRAMES * 2] K64_ALIGN(16);
enum { V_ENG, V_ENG2, V_AI, V_HORN, V_WIND, V_RAIN, V_STEP, V_HIT };
static u32 eng_step(float hz) { return k64_sfx_engine_step(hz, ENG_N, ENG_F, RATE); }
static float eng_hz = 40.f;               // player engine pitch, eased

static void make_sounds(void) {
  float lp = 0.f, lp2 = 0.f;
  for (int i = 0; i < STEP_N; i++) {       // footstep: soft filtered tick
    lp += (rnds() - lp) * 0.15f;
    step_s[i] = (s16)clampf(lp * k64_exp2f(-(float)i * 0.006f) * 40000.f, -30000.f, 30000.f);
  }
  lp = 0.f;
  for (int i = 0; i < HIT_N; i++) {        // crash: thump and crunch
    float u = (float)i / HIT_N;
    lp += (rnds() - lp) * 0.3f;
    lp2 += (rnds() - lp2) * 0.05f;
    float thump = k64_sinf((float)i * 0.03f) * k64_exp2f(-(float)i * 0.002f);
    hit_s[i] = (s16)clampf((lp * (1.f - u) * (1.f - u) * 1.4f + lp2 * 3.f * (1.f - u) + thump) * 20000.f, -30000.f, 30000.f);
  }
  lp = 0.f;
  for (int i = 0; i < NOISE_N; i++) {
    lp += (rnds() - lp) * 0.3f;
    noise_s[i] = (s16)clampf(lp * 42000.f, -30000.f, 30000.f);
  }
  noise_s[NOISE_N] = noise_s[0];
  // engine: a car four-stroke (k64/sfx.h: exhaust pulses, a touch of roughness)
  k64_sfx_engine_t e = { .fires = ENG_F, .res = 2.8f, .decay = 0.35f, .rough = 0.08f, .tone = 0.55f,
                         .sub = 0.3f, .seed = 0xCA5, .amp = 14000 };
  k64_sfx_engine(eng_s, ENG_N, &e);
  for (int i = 0; i < HORN_N; i++) {       // horn: two square tones (loop of 200 samples)
    float a = k64_sinf(2.f * K64_PI * (float)i * 4.f / HORN_N) > 0.f ? 1.f : -1.f;
    float b = k64_sinf(2.f * K64_PI * (float)i * 5.f / HORN_N) > 0.f ? 1.f : -1.f;
    horn_s[i] = (s16)((a + b) * 6000.f);
  }
  horn_s[HORN_N] = horn_s[0];
  step_s[STEP_N] = hit_s[HIT_N] = 0;
  k64_dcache_writeback(step_s, sizeof step_s);
  k64_dcache_writeback(hit_s, sizeof hit_s);
  k64_dcache_writeback(noise_s, sizeof noise_s);
  k64_dcache_writeback(horn_s, sizeof horn_s);
}
static void audio_start(void) {
  k64_voice_t *v = mixer.v;
  k64_voice_play(&v[V_ENG], eng_s, ENG_N, 0, eng_step(40.f), 0, 0);
  k64_voice_play(&v[V_ENG2], eng_s, ENG_N, ENG_N / 2, eng_step(20.f), 0, 0);
  k64_voice_play(&v[V_AI], eng_s, ENG_N, ENG_N / 4, eng_step(50.f), 0, 0);
  k64_voice_play(&v[V_HORN], horn_s, HORN_N, 0, 0x10000, 0, 0);
  k64_voice_play(&v[V_WIND], noise_s, NOISE_N, 0, 0x8000, 0, 0);
  k64_voice_play(&v[V_RAIN], noise_s, NOISE_N, 0, 0x18000, 0, 0);
}
static void play(int v, const s16 *s, u32 n, u32 step, float vl, float vr) {
  k64_voice_play(&mixer.v[v], s, n, K64_NO_LOOP, step, (s16)clampf(vl, 0.f, 30000.f), (s16)clampf(vr, 0.f, 30000.f));
}
static k64_vec3_t ear_eye, ear_right;
static void play_at(int v, const s16 *s, u32 n, u32 step, float vol, k64_vec3_t p) {
  k64_vec3_t d = sub(p, ear_eye);
  float dist = k64_sqrtf(dot(d, d) + 1e-4f), pan = clampf(dot(d, ear_right) / dist, -1.f, 1.f);
  float k = vol / (1.f + dist / 8.f);
  play(v, s, n, step, k * (1.f - pan * 0.7f), k * (1.f + pan * 0.7f));
}
// engine of the player's car and of the nearest other car
static void audio_engines(float frames_dt) {
  (void)frames_dt;
  k64_voice_t *v = mixer.v;
  float ev = 0.f;
  if (pcar >= 0) {
    car_t *c = &car[pcar];
    float asp = absf(c->speed), rpm = 900.f + asp * 160.f;
    float hz = 18.f + rpm / 60.f * 1.5f;
    eng_hz += (hz - eng_hz) * 0.35f;
    v[V_ENG].step = eng_step(eng_hz);
    v[V_ENG2].step = eng_step(eng_hz * 0.5f);   // crank rumble an octave down
    ev = 3000.f + 3500.f * c->in.throttle + 50.f * asp;
  }
  k64_voice_volume(&v[V_ENG], (s16)ev, (s16)ev, FRAMES);
  k64_voice_volume(&v[V_ENG2], (s16)(ev * 0.5f), (s16)(ev * 0.5f), FRAMES);
  int best = -1;
  float bd = 40.f;
  for (int k = 0; k < ncar_on; k++) {
    if (k == pcar) continue;
    float d = hdist(car[k].a.pos, ear_eye);
    if (d < bd) { bd = d; best = k; }
  }
  float av = 0.f;
  if (best >= 0) {
    float asp = absf(car[best].speed);
    v[V_AI].step = eng_step(18.f + (900.f + asp * 160.f) / 40.f);
    av = (2500.f + 150.f * asp) / (1.f + bd / 6.f);
  }
  k64_voice_volume(&v[V_AI], (s16)av, (s16)av, FRAMES);
  float hv = horn_t > 0.f ? 7000.f : 0.f;
  k64_voice_volume(&v[V_HORN], (s16)hv, (s16)hv, FRAMES);
}

// ---- moving actors: spatial hash ---------------------------------------------------------------
#define ID_PED   NCAR
#define ID_HERO  (NCAR + NPED)
static k64_hash_t hash;
static u8 hashmem[2048] K64_ALIGN(16);
static float car_r(void) { return 2.4f; }
// position of q in the car's frame: along (forward), lat (right)
static bool car_touch(const car_t *c, k64_vec3_t q, float r, float *along, float *lat) {
  k64_vec3_t d = sub(q, c->a.pos);
  *along = dot(d, c->fw);
  *lat = dot(d, c->rt);
  return absf(*along) < kinds[c->kind].len + r && absf(*lat) < 0.95f + r;
}
static void on_pair(void *user, u16 a, u16 b) {
  (void)user;
  if (a > b) { u16 t = a; a = b; b = t; }
  if (b < NCAR) {   // car - car
    float imp = k64_veh_arcade_collide(&car[a].a, &car[b].a);
    if (imp > 3.f) {
      k64_vec3_t m = mul(add(car[a].a.pos, car[b].a.pos), 0.5f);
      play_at(V_HIT, hit_s, HIT_N, 0x10000, minf(imp * 3000.f, 30000.f), m);
      for (int i = 0; i < 6; i++) part_add(add(m, V(0, 0.6f, 0)), V(rnds() * 3.f, 1.f + rnd() * 3.f, rnds() * 3.f), 0.4f, 0.05f, 0xFFD080FF, K64_GLOW_STAR);
    }
    return;
  }
  if (a >= NCAR) return;   // people do not collide with each other here
  car_t *c = &car[a];
  float along, lat;
  if (b == ID_HERO) {
    if (!car_touch(c, hero.pos, 0.35f, &along, &lat)) return;
    // push the walker out sideways (or ahead / behind past the corners)
    float ex = 0.95f + 0.35f - absf(lat), ez = kinds[c->kind].len + 0.35f - absf(along);
    if (ex < ez) hero.pos = add(hero.pos, mul(c->rt, lat < 0.f ? -ex : ex));
    else hero.pos = add(hero.pos, mul(c->fw, along < 0.f ? -ez : ez));
    return;
  }
  actor_t *p = &ped[b - ID_PED];
  if (p->down_t > 0.f || absf(c->speed) < 3.f || !car_touch(c, p->pos, 0.3f, &along, &lat)) return;
  p->down_t = 6.f;
  set_clip(p, C_DIE);
  p->yaw = yaw_of(c->fw);
  knocked++;
  play_at(V_HIT, hit_s, HIT_N, 0x14000, 14000.f, p->pos);
}
static void hash_step(void) {
  k64_hash_clear(&hash);
  for (int k = 0; k < ncar_on; k++) k64_hash_insert(&hash, (u16)k, car[k].a.pos, car_r());
  for (int k = 0; k < nped_on; k++)
    if (ped[k].down_t <= 0.f) k64_hash_insert(&hash, (u16)(ID_PED + k), ped[k].pos, 0.4f);
  if (pcar < 0) k64_hash_insert(&hash, ID_HERO, hero.pos, 0.4f);
  k64_hash_pairs(&hash, on_pair, 0);
}

// ---- drawing -----------------------------------------------------------------------------------
static k64_mtxfx_t mtx_sky, mtx_world, mtx_car[NCAR], mtx_wheel[NCAR][4] K64_ALIGN(16);
static k64_kgfx_lights_t lt_world K64_ALIGN(16), lt_car[NCAR] K64_ALIGN(16);
static k64_kgfx_plights_t pl_world;
static k64_kgfx_texgen_t tg_car[NCAR];
static k64_kgfx_texgen_t tg_glass;
static k64_mat_t glass_shine;   // glass towers: the sky reflection added over the facade (quality mode)
static k64_mat4_t view_mx;           // world -> view
static u32 npl;

// Visible chunks of material m, without the wall groups facing away from the eye (k64_geo_faces,
// only when the material culls back faces); consecutive ranges go out as one run.
static void chunk_run(k64_kgfx_list_t *l, int m, const k64_mat_t *mat, u32 a, u32 b, bool *bound) {
  if (b <= a) return;
  if (!*bound) { k64_mat_bind(l, mat); *bound = true; }
  k64_geo_draw(l, geo[m].v + a * 4, b - a);
  drawn_q += b - a;
}
static void draw_chunks_mat(k64_kgfx_list_t *l, int m, const k64_mat_t *mat, const u8 *vis, k64_vec3_t eye) {
  u32 a = 0, b = 0;
  bool bound = false;
  bool back = (mat->cull & (K64_KGFX_CULL_BACK | K64_KGFX_CULL_FRONT)) == K64_KGFX_CULL_BACK;
  for (int c = 0; c < NCH; c++) {
    if (!vis[c]) continue;
    const k64_geo_faces_t *f = &chunk_f[m][c];
    u32 mask = back ? k64_geo_faces_mask(f, eye) : 0x7Fu;
    for (int k = 0; k < K64_GEO_NFACE; k++) {
      u32 s0 = f->start[k], e = f->start[k + 1];
      if (!(mask >> k & 1) || s0 == e) continue;
      if (s0 == b) { b = e; continue; }
      chunk_run(l, m, mat, a, b, &bound);
      a = s0; b = e;
    }
  }
  chunk_run(l, m, mat, a, b, &bound);
}
static void draw_chunks(k64_kgfx_list_t *l, int m, const u8 *vis, k64_vec3_t eye) { draw_chunks_mat(l, m, &mats[m], vis, eye); }

// Street lamps and traffic signals: prop instances (props.h, near / far level), translated only,
// so the world lights serve them. The light pools and the collision stay in the world chunks.
#define LAMP_NEAR 20.f
#define PROP_FAR 150.f
static k64_geo_t lamp_g, sig_g, bench_g[4];   // bench_g: one per quarter turn, so no turned lights
static u32 lamp_nq, sig_nq, bench_nq;
static k64_mtxfx_t mtx_lamp[NLAMP], mtx_sig[16], mtx_bench[NBENCH] K64_ALIGN(16);

static void draw_one(k64_kgfx_list_t *l, k64_mtxfx_t *mtx, const k64_mat4_t *viewproj, k64_vec3_t p, const k64_geo_t *g,
                     u32 nq, bool near) {
  k64_mat4_t t;
  k64_mat4_translate(&t, p.x, p.y, p.z);
  mvp_fixed(mtx, viewproj, &t);
  k64_kgfx_mtx(l, mtx);
  k64_geo_draw(l, near ? g->v : g->v + nq * 4, near ? nq : g->nq - nq);
  drawn_q += near ? nq : g->nq - nq;
}

static void draw_props(k64_kgfx_list_t *l, const k64_frustum_t *f, const k64_mat4_t *viewproj, k64_vec3_t eye) {
  bool bound = false;
  for (u32 i = 0; i < nlamp; i++) {
    k64_vec3_t p = V(lamp_head[i].x, KERB, lamp_head[i].z);
    float d = hdist(p, eye);
    if (d > PROP_FAR || !k64_frustum_sphere(f, add(p, V(0, 2.8f, 0)), 3.f)) continue;
    if (!bound) { k64_mat_bind(l, &mats[M_SOLID]); bound = true; }
    draw_one(l, &mtx_lamp[i], viewproj, p, &lamp_g, lamp_nq, d < LAMP_NEAR);
  }
  for (int k = 0; k < 16; k++) {
    k64_vec3_t p = sig_base[k];
    float d = hdist(p, eye);
    if (d > PROP_FAR || !k64_frustum_sphere(f, add(p, V(0, 2.f, 0)), 2.4f)) continue;
    if (!bound) { k64_mat_bind(l, &mats[M_SOLID]); bound = true; }
    draw_one(l, &mtx_sig[k], viewproj, p, &sig_g, sig_nq, d < PROP_SIGNAL_NEAR);
  }
  for (u32 k = 0; k < nbench; k++) {
    k64_vec3_t p = bench_pos[k];
    float d = hdist(p, eye);
    if (d > PROP_FAR * 0.5f || !k64_frustum_sphere(f, add(p, V(0, 0.5f, 0)), 1.f)) continue;
    if (!bound) { k64_mat_bind(l, &mats[M_SOLID]); bound = true; }
    draw_one(l, &mtx_bench[k], viewproj, p, &bench_g[bench_dir[k]], bench_nq, d < PROP_BENCH_NEAR);
  }
  k64_kgfx_mtx(l, &mtx_world);
}

static void headlights(const car_t *c, k64_vec3_t *l, k64_vec3_t *r) {
  const car_kind_t *d = &kinds[c->kind];
  *l = k64_veh_to_world(c->org, c->rt, c->up, c->fw, V(-d->lx, d->hy, d->hz));
  *r = k64_veh_to_world(c->org, c->rt, c->up, c->fw, V(d->lx, d->hy, d->hz));
}

static void build_glows(k64_vec3_t eye) {
  k64_glow_batch_clear(&glows);
  float lum = 0.3f + 0.7f * sky.day;
  k64_part_glows(&parts, &glows, &glow, lum);
  // checkpoint run: a column of glows over the next crossing, visible over the roofs
  if (run_on) {
    k64_vec3_t cp = node(run_node[run_idx][0], run_node[run_idx][1]);
    for (int i = 0; i < 6; i++) {
      float pulse = 0.7f + 0.3f * k64_sinf(light_t * 5.f - (float)i);
      k64_glow_add(&glows, &glow, add(cp, V(0.f, 1.f + 3.f * (float)i, 0.f)), 3.4f - 0.3f * (float)i, rgba(1.f, 0.85f, 0.15f, pulse),
                   K64_GLOW_SOFT);
    }
  }
  // traffic lights (always lit)
  for (int k = 0; k < 16; k++)
    for (int a = 0; a < 2; a++) {
      k64_vec3_t p = sig_pos[k][a];
      if (hdist(p, eye) > 110.f) continue;
      int st = light_state(a == 1, light_t);
      u32 col = st == 0 ? 0x30FF60FF : st == 1 ? 0xFFC020FF : 0xFF2010FF;
      k64_vec3_t off = V(0, st == 0 ? -0.28f : st == 1 ? 0.f : 0.28f, 0);
      k64_glow_add(&glows, &glow, add(p, off), 0.35f + 0.4f * lamp_k, col, K64_GLOW_SOFT);
    }
  // car lamps: headlights at night, brake lights
  for (int k = 0; k < ncar_on; k++) {
    car_t *c = &car[k];
    if (hdist(c->a.pos, eye) > 120.f) continue;
    const car_kind_t *d = &kinds[c->kind];
    if (lamp_k > 0.05f) {
      k64_vec3_t hl, hr;
      headlights(c, &hl, &hr);
      k64_glow_add(&glows, &glow, hl, 0.5f, rgba(1, 1, 0.9f, lamp_k), K64_GLOW_SOFT);
      k64_glow_add(&glows, &glow, hr, 0.5f, rgba(1, 1, 0.9f, lamp_k), K64_GLOW_SOFT);
    }
    float tk = c->braking ? 0.9f : lamp_k * 0.5f;
    if (tk > 0.05f)
      for (int s = -1; s <= 1; s += 2)
        k64_glow_add(&glows, &glow, k64_veh_to_world(c->org, c->rt, c->up, c->fw, V((float)s * d->lx, d->ty, d->tz)), 0.35f,
                     rgba(1, 0.1f, 0.05f, tk), K64_GLOW_SOFT);
  }
  for (u32 i = 0; i < nlamp && lamp_k > 0.01f; i++) {
    k64_vec3_t d = sub(lamp_head[i], eye);
    if (dot(d, d) > 130.f * 130.f) continue;
    k64_glow_add(&glows, &glow, sub(lamp_head[i], V(0, 0.1f, 0)), 1.3f, rgba(1, 0.85f, 0.55f, lamp_k), K64_GLOW_SOFT);
  }
  for (u32 i = 0; i < nwin && lamp_k > 0.01f; i++)
    if (hdist(win_pos[i], eye) < 140.f) k64_glow_add(&glows, &glow, win_pos[i], 1.6f, rgba(1, 0.75f, 0.4f, lamp_k * 0.5f), K64_GLOW_SOFT);
}

static void pool_colors(void) {
  k64_geo_t *g = &geo[M_POOL];
  float k = lamp_k * 0.8f;
  for (u32 i = 0; i < g->nq * 4; i++) {
    g->v[i].r = (u8)(255.f * k); g->v[i].g = (u8)(200.f * k); g->v[i].b = (u8)(130.f * k);
  }
  k64_dcache_writeback(g->v, g->nq * 4 * sizeof(k64_vtx_t));
}

// Point lights at night: the lamps nearest the eye and the driven car's headlights, on the
// asphalt and the pavements.
static void point_lights(k64_kgfx_light_t *unused, k64_vec3_t eye) {
  (void)unused;
  k64_kgfx_plight_t pl[K64_KGFX_PLIGHTS];
  npl = 0;
  if (lamp_k > 0.05f) {
    if (pcar >= 0) {
      car_t *c = &car[pcar];
      pl[npl++] = (k64_kgfx_plight_t){ k64_veh_to_world(c->org, c->rt, c->up, c->fw, V(0, 1.f, 9.f)), 7.f, (u8)(230.f * lamp_k),
                                      (u8)(225.f * lamp_k), (u8)(190.f * lamp_k), 1 };
    }
    float best_d[K64_KGFX_PLIGHTS];
    int best_i[K64_KGFX_PLIGHTS], nb = 0, room = (int)(K64_KGFX_PLSET - npl);
    for (u32 i = 0; i < nlamp; i++) {
      float d = hdist(lamp_head[i], eye);
      int j = nb < room ? nb++ : room - 1;
      if (j == room - 1 && nb == room && d >= best_d[j] && i >= (u32)room) continue;
      best_d[j] = d; best_i[j] = (int)i;
      for (; j > 0 && best_d[j] < best_d[j - 1]; j--) {
        float t = best_d[j]; best_d[j] = best_d[j - 1]; best_d[j - 1] = t;
        int u = best_i[j]; best_i[j] = best_i[j - 1]; best_i[j - 1] = u;
      }
    }
    for (int j = 0; j < nb; j++)
      pl[npl++] = (k64_kgfx_plight_t){ sub(lamp_head[best_i[j]], V(0, 0.3f, 0)), 6.f, (u8)(255.f * lamp_k), (u8)(200.f * lamp_k),
                                      (u8)(130.f * lamp_k), 0 };
  }
  for (int m = 0; m < M_COUNT; m++) mats[m].cull = mat_cull[m];
  if (!npl) return;
  k64_mat4_t sc;
  k64_mat4_scale(&sc, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
  k64_kgfx_plights_set(&pl_world, &lt_world, pl, npl, &sc);
  mats[M_ASPH].cull |= K64_KGFX_POINTLIGHTS;
  mats[M_PAVE].cull |= K64_KGFX_POINTLIGHTS;
}

static void draw_car(k64_kgfx_list_t *l, int k, const k64_mat4_t *viewproj, const k64_kgfx_light_t *lt, float dist) {
  car_t *c = &car[k];
  const owncar_t *o = &occ[k];
  const car_kind_t *d = &kinds[c->kind];
  bool near = dist < CAR_NEAR;
  k64_mat4_t model;
  basis(&model, c->org, c->fw, c->up, c->rt);
  mvp_fixed(&mtx_car[k], viewproj, &model);
  k64_kgfx_lights_set(&lt_car[k], lt, 2, sky.amb[0], sky.amb[1], sky.amb[2], &model);
  k64_kgfx_mtx(l, &mtx_car[k]);
  k64_kgfx_lights(l, &lt_car[k]);
  bool refl = sc_on(SC_REFLECT);
  if (refl) {
    k64_mat4_t mv;
    k64_mat4_mul(&mv, &view_mx, &model);
    k64_kgfx_texgen_set(&tg_car[k], &mv, SC_ENV, SC_ENV);
    k64_kgfx_texgen(l, &tg_car[k]);
  }
  const k64_mat_t *body = o->textured ? &o->mat : &car_mat;
  k64_mat_bind(l, body);
  k64_kgfx_call(l, o->list[near ? OWNCAR_NEAR : OWNCAR_FAR]);
  drawn_q += o->tris[near ? OWNCAR_NEAR : OWNCAR_FAR] / 2u;
  if (near && o->split) {   // paint and glass: the sky reflection in quality mode
    if (refl && !o->npages) k64_mat_bind(l, &paint_env);   // (paged: own pages, baked shine)
    k64_kgfx_call(l, o->list[OWNCAR_PAINT]);
    if (refl && !o->npages) k64_mat_bind(l, &glass_env);
    k64_kgfx_call(l, o->list[OWNCAR_GLASS]);
    if (refl && o->npages) owncar_shine_draw(l, o);   // the sky over the pages (tg_car: 32 x 32)
    drawn_q += (o->tris[OWNCAR_PAINT] + o->tris[OWNCAR_GLASS]) / 2u;
  }
  // wheels on the model's axles: steer on the front pair, spin with the distance rolled
  float cs = k64_cosf(c->spin), sn = k64_sinf(c->spin), sr = o->wr / 0.33f;
  for (int w = 0; w < 4; w++) {
    float st = w < 2 ? c->a.steer : 0.f;
    k64_vec3_t f = add(mul(c->fw, k64_cosf(st)), mul(c->rt, k64_sinf(st)));
    k64_vec3_t out = mul(sub(mul(c->rt, k64_cosf(st)), mul(c->fw, k64_sinf(st))), w & 1 ? 1.f : -1.f);
    k64_vec3_t wf = sub(mul(f, cs), mul(c->up, sn));
    k64_vec3_t side = (w & 1) ? c->rt : mul(c->rt, -1.f);
    k64_vec3_t at = add(c->wheel[w], mul(c->fw, w < 2 ? o->hw - d->wz : d->wz - o->hw));
    at = add(at, add(mul(side, o->tx - d->tx), mul(c->up, o->wr - d->wr)));
    k64_mat4_t wm;
    basis(&wm, at, mul(wf, sr), mul(out, sr), mul(k64_vec3_cross(wf, out), sr));
    mvp_fixed(&mtx_wheel[k][w], viewproj, &wm);
  }
  if (near) {
    k64_mat_bind(l, body);
    for (int w = 0; w < 4; w++) { k64_kgfx_mtx(l, &mtx_wheel[k][w]); k64_kgfx_call(l, o->list[OWNCAR_WHEEL]); }
    drawn_q += 4u * o->tris[OWNCAR_WHEEL] / 2u;
    return;
  }
  k64_mat_bind(l, &wheel_mat);
  for (int w = 0; w < 4; w++) { k64_kgfx_mtx(l, &mtx_wheel[k][w]); k64_geo_draw(l, wheel_g.v, wheel_g.nq); }
  drawn_q += 4u * wheel_g.nq;
}

static void draw(const k64_mat4_t *viewproj, k64_vec3_t eye, int fog0, int fog1, bool audio_on, k64_mixrec_t *recs_) {
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, LIST_N);
  if (audio_on) k64_kgfx_audio(&l, recs_);
  k64_kgfx_viewport(&l, &vp);
  drawn_q = 0;
  k64_kgfx_light_t lt[2] = {
    { sky.key_dir, sky.key[0], sky.key[1], sky.key[2] },
    { sky.fill_dir, sky.fill[0], sky.fill[1], sky.fill[2] },
  };
  // sky around the eye (no depth)
  k64_mat4_t place, m;
  k64_mat4_identity(&place);
  place.m[0][0] = place.m[1][1] = place.m[2][2] = 1.f / UNIT;
  place.m[3][0] = eye.x; place.m[3][2] = eye.z;
  k64_mat4_mul(&m, viewproj, &place);
  k64_mtx_to_fixed(&mtx_sky, &m);
  k64_sky_stars_scale(&sky, &m, &vp);
  k64_kgfx_mtx(&l, &mtx_sky);
  k64_sky_draw(&l, &sky);
  // world chunks, material by material
  k64_kgfx_fog(&l, fog0, fog1);
  k64_mat4_t id;
  k64_mat4_identity(&id);
  mvp_fixed(&mtx_world, viewproj, &id);
  k64_kgfx_mtx(&l, &mtx_world);
  k64_kgfx_lights_set(&lt_world, lt, 2, sky.amb[0], sky.amb[1], sky.amb[2], &id);
  point_lights(0, eye);
  k64_kgfx_lights(&l, &lt_world);
  k64_frustum_t f;
  k64_frustum_from_matrix(&f, viewproj);
  u8 vis[NCH];
  for (int c = 0; c < NCH; c++) vis[c] = chunk_lo[c].x <= chunk_hi[c].x && k64_frustum_aabb(&f, chunk_lo[c], chunk_hi[c]);
  // the asphalt and the lines painted on it write depth without the test (K64_MAT_ZFIRST): one
  // plane and strips 1.5 cm over it, before any other depth geometry
  draw_chunks(&l, M_ASPH, vis, eye);
  draw_chunks_mat(&l, M_SOLID, &line_mat, vis, eye);
  for (int i = 0; i < M_POOL; i++)
    if (i != M_ASPH && i != M_SOLID) draw_chunks(&l, i, vis, eye);
  if (sc_on(SC_REFLECT)) {   // glass towers mirror the sky: a texgen shine pass over the same quads
    k64_mat_shine_texgen(&tg_glass, &glass_shine, &view_mx);
    k64_kgfx_texgen(&l, &tg_glass);
    draw_chunks_mat(&l, M_FGLASS, &glass_shine, vis, eye);
  }
  draw_props(&l, &f, viewproj, eye);
  // cars
  for (int k = 0; k < ncar_on; k++) {
    float cd = hdist(car[k].a.pos, eye);
    if (fpv && k == pcar) continue;   // hood view: the driven car stays out of the picture
    if (cd < FAR && k64_frustum_sphere(&f, add(car[k].a.pos, V(0, 0.6f, 0)), 2.8f)) draw_car(&l, k, viewproj, lt, cd);
  }
  // people: clip space x CS (w precision for small model units), fog scaled with it
  k64_mat4_t vpcs = *viewproj;
  mat_scale_all(&vpcs, CS);
  k64_kgfx_viewport(&l, &vp_u);
  k64_kgfx_fog(&l, (s32)(fog0 * CS), (s32)(fog1 * CS));
  for (int k = 0; k <= NPED; k++) {
    actor_t *e = k < NPED ? &ped[k] : &hero;
    if ((k == NPED && (pcar >= 0 || fpv)) || (k < NPED && k >= nped_on)) { e->drawn = false; continue; }
    e->drawn = hdist(e->pos, eye) < 90.f && k64_frustum_sphere(&f, add(e->pos, V(0, 0.9f, 0)), 1.2f);
    if (!e->drawn) continue;
    k64_model_prepare(&e->m, &vpcs, &e->world, lt, 2, sky.amb[0], sky.amb[1], sky.amb[2]);
    // level of detail by size on screen (char_lod), kept per actor
    e->lod = (u8)k64_lod_pick(&char_lod, e->lod, k64_lod_px(viewproj, add(e->pos, V(0, 0.9f, 0)), 0.9f, H));
    k64_model_draw_lod(&l, &e->m, e->lod);
  }
  k64_kgfx_viewport(&l, &vp);
  // translucent: light pools, glows, rain (no fog: it would replace the alpha)
  k64_kgfx_fog_off(&l);
  k64_kgfx_mtx(&l, &mtx_world);
  k64_kgfx_lights(&l, &lt_world);
  k64_decal_draw(&l, &skids);
  k64_decal_draw(&l, &shadows);
  if (lamp_k > 0.01f) draw_chunks(&l, M_POOL, vis, eye);
  k64_mat4_identity(&place);
  place.m[0][0] = place.m[1][1] = place.m[2][2] = 1.f / UNIT;
  k64_mat4_mul(&m, viewproj, &place);
  k64_ribbon_batch_draw(&l, &ribbons);
  k64_glow_draw(&l, &glow, &glows, &m, &vp, true);
  k64_weather_draw(&l, &wx, &glow, &m, &vp);
  k64_kgfx_end(&l);
  k64_dcache_writeback(&mtx_sky, sizeof mtx_sky);
  k64_dcache_writeback(&mtx_world, sizeof mtx_world);
  k64_dcache_writeback(mtx_car, sizeof mtx_car);
  k64_dcache_writeback(mtx_wheel, sizeof mtx_wheel);
  k64_dcache_writeback(mtx_lamp, sizeof mtx_lamp);
  k64_dcache_writeback(mtx_sig, sizeof mtx_sig);
  k64_dcache_writeback(mtx_bench, sizeof mtx_bench);
  k64_dcache_writeback(&lt_world, sizeof lt_world);
  k64_dcache_writeback(lt_car, sizeof lt_car);
  k64_dcache_writeback(&pl_world, sizeof pl_world);
  k64_dcache_writeback(tg_car, sizeof tg_car);
  k64_kgfx_run(&l);
}

// ---- self-test ---------------------------------------------------------------------------------
static u32 fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; k64_printf("[104] FAIL " __VA_ARGS__); } } while (0)
static void count_pair(void *user, u16 a, u16 b) { (void)a; (void)b; (*(u32 *)user)++; }

static void selftest_cpu(bool built) {
  CHECK(built, "city grid: %u boxes, %u bytes\n", nbox, city_need);
  CHECK(nbox < MAXBOX, "collision boxes full\n");
  for (int m = 0; m < M_COUNT; m++) CHECK(!geo[m].full, "geometry %d full\n", m);
  for (int k = 0; k < NCAR; k++)
    CHECK(occ[k].tris[OWNCAR_NEAR] && occ[k].tris[OWNCAR_FAR] && occ[k].wr > 0.25f && occ[k].wr < 0.45f, "car %d model (wr %.2f)\n", k,
          (double)occ[k].wr);
  CHECK(nlamp == NLAMP, "lamps %u\n", nlamp);
  CHECK(nbench > 0 && !bench_g[3].full && !lamp_g.full && !sig_g.full, "props: %u benches, full %d %d %d (%u %u %u)\n", nbench,
        bench_g[3].full, lamp_g.full, sig_g.full, bench_g[3].nq, lamp_g.nq, sig_g.nq);
  {   // owncar_recolor: another colour changes the paint entries, the old one gives them back
    owncar_t *o = &occ[0];
    u16 was[16], mid0 = 0;
    for (int e = 0; e < 16; e++) was[e] = o->tlut[0][e];
    static const u8 blue[3] = { 20, 40, 230 };
    bool ok = owncar_recolor(&own_cars, o, blue);
    mid0 = o->tlut[0][0];
    owncar_recolor(&own_cars, o, paint_col[0]);
    int same = 0;
    for (int e = 0; e < 16; e++) same += o->tlut[0][e] == was[e];
    CHECK(ok && o->npages && mid0 != was[0] && same == 16, "recolor ok %d pages %d %04x %04x same %d\n", ok, o->npages, mid0,
          was[0], same);
  }
  {   // decals: ring wraps, trail lays a segment per `seg`, fade, reset
    k64_decal_t d;
    k64_decal_init(&d, 4, UNIT, 10.f, 0);
    for (int i = 0; i < 5; i++) k64_decal_add(&d, V((float)i, 0, 0), V(0, 1, 0), V(0, 0, 1), 1.f, 2.f, 0x000000A0u);
    CHECK(d.count == 4 && d.next == 1 && d.g.nq == 4, "decal ring %u %u\n", d.count, d.next);
    CHECK(absf(d.g.v[0].x / UNIT - 5.f) < 0.05f && absf(d.g.v[0].z / UNIT + 2.f) < 0.05f && absf(d.g.v[0].y / UNIT - 0.03f) < 0.02f,
          "decal corner %d %d %d\n", d.g.v[0].x, d.g.v[0].y, d.g.v[0].z);
    k64_decal_reset(&d);
    k64_decal_trail_t t = { 0 };
    k64_decal_trail(&d, &t, V(0, 0, 0), V(0, 1, 0), 0.1f, 0x101010FFu, true);
    k64_decal_trail(&d, &t, V(0, 0, 0.3f), V(0, 1, 0), 0.1f, 0x101010FFu, true);
    u32 c0 = d.count;
    k64_decal_trail(&d, &t, V(0, 0, 0.6f), V(0, 1, 0), 0.1f, 0x101010FFu, true);
    k64_decal_trail(&d, &t, V(0, 0, 1.2f), V(0, 1, 0), 0.1f, 0x101010FFu, false);
    CHECK(c0 == 0 && d.count == 1 && !t.on, "decal trail %u %u\n", c0, d.count);
    k64_decal_update(&d, 8.5f);
    u8 a1 = d.g.v[0].a;
    k64_decal_update(&d, 2.f);
    CHECK(a1 > 100 && a1 < 255 && d.g.v[0].a == 0, "decal fade %u %u\n", a1, d.g.v[0].a);
  }
  {   // particles: ring recycles the oldest, stars fall, smoke damps and rises, expiry
    k64_part_t pb[4];
    k64_part_pool_t ps;
    k64_part_init(&ps, pb, 4);
    for (int i = 0; i < 5; i++) k64_part_add(&ps, V((float)i, 0, 0), V(0, 0, 0), 1.f, 0.1f, 0xFFFFFFFFu, K64_GLOW_STAR, 0);
    CHECK(pb[0].p.x == 4.f && pb[1].p.x == 1.f && k64_part_live(&ps) == 4, "part ring %d %d\n", (int)pb[0].p.x, (int)pb[1].p.x);
    k64_part_add(&ps, V(0, 0, 0), V(2, 0, 0), 0.5f, 0.1f, 0x808080FFu, K64_GLOW_SOFT, 0);   // slot 1
    k64_part_update(&ps, 0.1f);
    CHECK(absf(pb[0].v.y + 0.98f) < 1e-3f && absf(pb[0].p.y + 0.098f) < 1e-3f, "part star v %d p %d mm\n",
          (int)(pb[0].v.y * 1000.f), (int)(pb[0].p.y * 1000.f));
    CHECK(absf(pb[1].v.x - 1.7f) < 1e-3f && absf(pb[1].v.y - 0.08f) < 1e-3f, "part smoke v %d,%d mm/s\n",
          (int)(pb[1].v.x * 1000.f), (int)(pb[1].v.y * 1000.f));
    for (int i = 0; i < 5; i++) k64_part_update(&ps, 0.1f);
    CHECK(k64_part_live(&ps) == 3, "part expiry live %u\n", k64_part_live(&ps));
  }
  {   // material scroll: tile SL/TL wrapped to -offset, SH/TH follow, load tile untouched
    k64_mat_t mt;
    k64_mat_init(&mt, &ripple, K64_MAT_WRAP);
    k64_mat_scroll(&mt, 5.f, -3.f);
    int seen = 0, ok = 1;
    for (u32 i = 0; i < mt.n; i++) {
      u64 w = mt.rdp[i];
      if ((u32)(w >> 56) != 0x32 || ((w >> 24) & 7) == 7) continue;
      seen++;
      ok &= ((w >> 44) & 0xFFF) == 27 * 4 && ((w >> 32) & 0xFFF) == 3 * 4 && ((w >> 12) & 0xFFF) == 58 * 4 && (w & 0xFFF) == 34 * 4;
    }
    CHECK(seen == 1 && ok, "mat scroll seen %d ok %d\n", seen, ok);
  }
  {   // ribbon: tip follows, a point kept per step, quads face the eye, points expire
    k64_ribbon_t r;
    k64_ribbon_init(&r, 1.f, 0.5f);
    k64_ribbon_push(&r, V(0, 0, 0), 0.f);
    k64_ribbon_push(&r, V(0, 0, 0.3f), 0.1f);
    u32 n0 = r.n;
    k64_ribbon_push(&r, V(0, 0, 0.6f), 0.1f);
    k64_ribbon_push(&r, V(0, 0, 0.8f), 0.1f);
    CHECK(n0 == 2 && r.n == 3, "ribbon points %u %u\n", n0, r.n);
    k64_ribbon_batch_begin(&ribbons, V(0, 10, 0));
    k64_ribbon_batch_add(&ribbons, &r, 0.2f, 0xFFFFFFFFu);
    const k64_vtx_t *v = ribbons.g.v;
    CHECK(ribbons.g.nq == 2 && absf((float)(v[1].x - v[0].x) / UNIT) > 0.1f && v[0].y == v[1].y && v[2].a == 255 && v[0].a < 255,
          "ribbon quads %u %d %d a %u %u\n", ribbons.g.nq, v[0].x, v[1].x, v[0].a, v[2].a);
    k64_ribbon_age(&r, 1.5f);
    CHECK(r.n == 0, "ribbon expire %u\n", r.n);
    k64_ribbon_batch_begin(&ribbons, V(0, 0, 0));
  }
  if (!built) return;
  k64_col_hit_t h;
  bool g = ray_world(0, V(-24, 5, 3), V(-24, -5, 3), &h);
  CHECK(g && absf(h.pos.y) < 0.02f && h.normal.y > 0.9f, "street ray\n");
  g = ray_world(0, V(-48.f + 16.5f, 5, -48), V(-48.f + 16.5f, -5, -48), &h);
  CHECK(g && absf(h.pos.y - KERB) < 0.02f, "pavement ray: y %d mm\n", g ? (int)(h.pos.y * 1000) : -1);
  g = ray_world(0, V(-24, 1.5f, -41), V(0, 1.5f, -41), &h);
  CHECK(g && absf(h.pos.x + 15.f) < 0.05f && h.normal.x < -0.9f, "wall ray: x %d cm\n", g ? (int)(h.pos.x * 100) : 0);
  // a car on the ring road settles on its wheels and pulls away
  k64_veh_arcade_t a;
  k64_veh_arcade_init(&a, V(-100.f, 0.8f, -117.f), dir_yaw[0]);
  car_t tmp = { 0 };
  tmp.a = a;
  car_tune(&tmp, 30.f);
  k64_veh_input_t in = { 0 };
  k64_veh_result_t res = { 0 };
  for (int i = 0; i < 30; i++) k64_veh_arcade_update(&tmp.a, &in, 1.f / 30, &res);
  CHECK(res.wheels == 4 && absf(tmp.a.pos.y - 0.33f - 0.2f) < 0.3f, "car settle: wheels %u y %d cm\n", res.wheels, (int)(tmp.a.pos.y * 100));
  in.throttle = 1.f;
  for (int i = 0; i < 90; i++) k64_veh_arcade_update(&tmp.a, &in, 1.f / 30, &res);
  CHECK(res.speed > 8.f && absf(tmp.a.pos.z + 117.f) < 1.f, "car pull away: %d cm/s z %d\n", (int)(res.speed * 100), (int)tmp.a.pos.z);
  // hash: two touching spheres and one apart
  k64_hash_clear(&hash);
  k64_hash_insert(&hash, 0, V(0, 0, 0), 1.f);
  k64_hash_insert(&hash, 1, V(1.5f, 0, 0), 1.f);
  k64_hash_insert(&hash, 2, V(30, 0, 0), 1.f);
  u32 np = 0;
  k64_hash_pairs(&hash, count_pair, &np);
  CHECK(np == 1, "hash pairs %u\n", np);
  // light cycle
  CHECK(light_state(true, 3.f) == 0 && light_state(false, 3.f) == 2 && light_state(true, 9.f) == 1 && light_state(false, 12.f) == 0 &&
            light_state(true, 12.f) == 2 && light_state(false, 19.f) == 1, "traffic lights\n");
  // chase camera behind a car backed up to a wall is pulled in front of it
  k64_cam_chase_t c;
  k64_cam_chase_init(&c);
  c.dist = 6.5f;
  c.height = 2.2f;
  c.ray = k64_city_cam_ray;
  c.ray_user = &city;
  k64_view_t v;
  for (int i = 0; i < 30; i++) k64_cam_chase_update(&c, V(-18.f, 0.f, -41.f), dir_yaw[2], 0.f, 1.f / 30, &v);
  CHECK(v.eye.x < -15.f && v.eye.x > -18.f, "chase pull-in: x %d cm\n", (int)(v.eye.x * 100));
  for (int i = 0; i < C_COUNT; i++) CHECK(clip_id[i] >= 0 && clip_nf[i] > 4, "clip %s\n", clip_names[i]);
  CHECK(upm > 0.01f && upm < 10000.f, "soldier scale %d\n", (int)upm);
  // the engine makes sound (CPU mixer, same records as the RSP)
  k64_voice_play(&mixer.v[V_ENG], eng_s, ENG_N, 0, eng_step(60.f), 12000, 12000);
  u32 n = k64_mixer_build(&mixer, recs, MAXREC, test_buf, FRAMES);
  k64_mixer_run_cpu(recs);
  k64_dcache_invalidate(test_buf, sizeof test_buf);
  float e = 0.f;
  for (int i = 0; i < FRAMES * 2; i += 2) e += absf((float)test_buf[i]);
  e /= FRAMES;
  CHECK(n > 0 && e > 1000.f, "audio recs %u level %d\n", n, (int)e);
  for (int i = 0; i < K64_MIXER_VOICES; i++) mixer.v[i].on = false;
}

// First frame: the city covers the lower half of the screen.
static void check_frame(const k64_surface_t *fb, u16 clear) {
  int world = 0, n = 0;
  const u16 *px = (const u16 *)fb->pixels;
  for (int y = 150; y < 236; y += 2)
    for (int x = 10; x < 310; x += 2) {
      n++;
      world += (px[y * fb->width + x] & 0xFFFE) != (clear & 0xFFFE);
    }
  CHECK(world * 2 > n, "city pixels %d of %d\n", world, n);
}

static void hero_place(k64_vec3_t p, float yaw) {
  hero.pos = p;
  hero.pos.y = ground_h(p.x, p.z);
  hero.yaw = yaw;
  hero.clip = hero.pclip = C_IDLE;
  hero.blend = 1.f;
  hero.frame = 0.f;
}

static void enter_car(int k) {
  pcar = k;
  paint_t = 3.f;
  car[k].ai = false;
  car_tune(&car[k], 30.f);
  k64_cam_chase_init(&chase);
  chase.dist = 6.5f;
  chase.height = 2.2f;
  chase.ray = k64_city_cam_ray;
  chase.ray_user = &city;
  car_seg_from_pos(&car[k]);
}
static void exit_car(void) {
  car_t *c = &car[pcar];
  k64_vec3_t p = sub(c->a.pos, mul(c->rt, 1.9f));
  if (k64_city_ray(&city, add(c->a.pos, V(0, 1, 0)), add(p, V(0, 1, 0)), &(k64_col_hit_t){ 0 })) p = add(c->a.pos, mul(c->rt, 1.9f));
  hero_place(p, yaw_of(c->fw));
  cam.yaw = hero.yaw;
  cam.pitch = -12.f * DEG;
  pcar = -1;
}
static int nearest_car(float maxd) {
  int best = -1;
  for (int k = 0; k < ncar_on; k++) {
    float d = hdist(car[k].a.pos, hero.pos);
    if (d < maxd) { maxd = d; best = k; }
  }
  return best;
}

// Map (1 px = 4 m, north up): grid, cars, the player and the next checkpoint. Ring modes set by the caller.
static void hud_map(void) {
  const int mx = 276, my = 196, mr = 34;
  k64_rdp_set_prim_color(0x00000090);
  k64_rdp_fill_rect(mx - mr, my - mr, mx + mr, my + mr);
  k64_rdp_set_prim_color(0x60606880);
  for (int i = 0; i < NODES; i++) {
    int s = (int)(rc(i) / 4.f);
    k64_rdp_fill_rect(mx + s - 1, my - 31, mx + s + 1, my + 31);
    k64_rdp_fill_rect(mx - 31, my + s - 1, mx + 31, my + s + 1);
  }
  for (int k = 0; k < ncar_on; k++) {
    int px_ = mx + (int)(car[k].a.pos.x / 4.f), py_ = my + (int)(car[k].a.pos.z / 4.f);
    if (px_ < mx - mr + 1 || px_ > mx + mr - 2 || py_ < my - mr + 1 || py_ > my + mr - 2) continue;
    k64_rdp_set_prim_color(k == pcar ? 0x60FF60FF : 0xFFB040FF);
    k64_rdp_fill_rect(px_ - 1, py_ - 1, px_ + 1, py_ + 1);
  }
  if (run_on && ((int)(light_t * 4.f) & 1)) {   // the checkpoint blinks, pinned to the edge when it is off the map
    k64_vec3_t cp = node(run_node[run_idx][0], run_node[run_idx][1]);
    int px_ = (int)clampf((float)mx + cp.x / 4.f, (float)(mx - mr + 2), (float)(mx + mr - 3));
    int py_ = (int)clampf((float)my + cp.z / 4.f, (float)(my - mr + 2), (float)(my + mr - 3));
    k64_rdp_set_prim_color(0xFFE020FF);
    k64_rdp_fill_rect(px_ - 2, py_ - 2, px_ + 3, py_ + 3);
  }
  {
    k64_vec3_t pp = player_pos();
    int px_ = mx + (int)(pp.x / 4.f), py_ = my + (int)(pp.z / 4.f);
    k64_rdp_set_prim_color(0x6080FFFF);
    k64_rdp_fill_rect(px_ - 1, py_ - 1, px_ + 2, py_ + 2);
  }
}

// ---- front end ---------------------------------------------------------------------------------
// Title over the attract autopilot, main menu, FREE ROAM (hour, weather, traffic, pedestrians) and
// CHECKPOINT RUN (five crossings picked from the grid, time limit by difficulty), pause menu.
extern const u8 f_title[], f_menu[];
static k64_font_t font_title, font_menu;

static const char *const hour_names[] = { "MORNING", "NOON", "EVENING", "NIGHT" };
static const float hour_vals[] = { 8.f, 13.f, 18.f, 23.f };
static const char *const traffic_names[] = { "OFF", "LIGHT", "NORMAL" };
static const int traffic_cars[] = { 1, 5, NCAR };   // car 0 is the player's
static const char *const ped_names[] = { "OFF", "FEW", "NORMAL" };
static const int ped_counts[] = { 0, 3, NPED };
static const char *const diff_names[] = { "EASY  120 S", "NORMAL  90 S", "HARD  65 S" };
static const float diff_time[] = { 120.f, 90.f, 65.f };
static int fe_hour = 2, fe_wx, fe_traffic = 2, fe_peds = 2, fe_diff = 1;
static int best_t[3];                      // best run times in tenths of a second, per difficulty
static char card_text[256];

enum { ACT_FREE = FE_USER, ACT_BRIEF, ACT_RUN, ACT_RESULT_DONE, ACT_CONTROLS, ACT_CREDITS };
enum { PAGE_MAIN, PAGE_FREE, PAGE_RUN, PAGE_COUNT };
enum { PLAY_ATTRACT, PLAY_FREE, PLAY_RUN };
static int play_kind;

static const char *wx_name(int v) { return v == 0 ? "RANDOM" : k64_wx_names[v - 1]; }

static const fe_item_t main_items[] = {
  { "FREE ROAM", .act = FE_PAGE(PAGE_FREE), .help = "Walk, drive, take any car" },
  { "CHECKPOINT RUN", .act = FE_PAGE(PAGE_RUN), .help = "Five crossings against the clock" },
  { "OPTIONS", .act = FE_OPTIONS, .help = "Graphics, effects, time and weather" },
  { "CONTROLS", .act = ACT_CONTROLS, .help = "Pad layout" },
  { "CREDITS", .act = ACT_CREDITS },
};
static const fe_item_t free_items[] = {
  { "TIME OF DAY", .opts = hour_names, .n = 4, .val = &fe_hour },
  { "WEATHER", .name = wx_name, .n = K64_WX_COUNT + 1, .val = &fe_wx },
  { "TRAFFIC", .opts = traffic_names, .n = 3, .val = &fe_traffic, .help = "Cars on the grid" },
  { "PEDESTRIANS", .opts = ped_names, .n = 3, .val = &fe_peds, .help = "People walking round the blocks" },
  { "GO", .act = ACT_FREE },
  { "BACK", .act = FE_BACK },
};
static const fe_item_t run_items[] = {
  { "DIFFICULTY", .opts = diff_names, .n = 3, .val = &fe_diff, .help = "Time limit for the run" },
  { "TIME OF DAY", .opts = hour_names, .n = 4, .val = &fe_hour },
  { "WEATHER", .name = wx_name, .n = K64_WX_COUNT + 1, .val = &fe_wx },
  { "TRAFFIC", .opts = traffic_names, .n = 3, .val = &fe_traffic, .help = "More cars, longer waits at lights" },
  { "BRIEFING", .act = ACT_BRIEF, .help = "Read the rules and start" },
  { "BACK", .act = FE_BACK },
};
static const fe_page_t pages[PAGE_COUNT] = {
  { "MAIN MENU", main_items, 5 },
  { "FREE ROAM", free_items, 6 },
  { "CHECKPOINT RUN", run_items, 6 },
};

// A fresh city: the player on foot by the parked car, traffic and people respawned.
static void city_reset(int ncars, int npeds) {
  ncar_on = NCAR;
  nped_on = NPED;
  pcar = -1;
  hero_place(spawn, K64_PI / 2.f);
  cam.yaw = hero.yaw;
  cam.pitch = -12.f * DEG;
  k64_veh_arcade_init(&car[0].a, V(-2.f, 0.8f, 27.f), dir_yaw[0]);
  car_tune(&car[0], 30.f);
  car_pose(&car[0]);
  car[0].ai = false;
  for (int k = 1; k < NCAR; k++) {
    car_spawn(&car[k], true);
    car[k].ai = true;
  }
  for (int k = 0; k < NPED; k++) ped_spawn(&ped[k], k);
  ncar_on = ncars;
  nped_on = npeds;
  hour = hour_vals[fe_hour];
  wx.random = fe_wx == 0;
  if (fe_wx) k64_weather_set(&wx, (u32)fe_wx - 1, true);
  autopilot = false;
  ap_phase = 0;
  ap_t = 0.f;
}

// The attract game behind the title: the autopilot with the whole city, random weather.
static void attract_start(void) {
  int c0 = ncar_on, p0 = nped_on;
  run_on = false;
  play_kind = PLAY_ATTRACT;
  ncar_on = NCAR;
  nped_on = NPED;
  for (int k = c0; k < NCAR; k++) { car_spawn(&car[k], true); car[k].ai = true; }
  for (int k = p0; k < NPED; k++) ped_spawn(&ped[k], k);
  wx.random = true;
  autopilot = true;
  ap_phase = pcar >= 0 ? 1 : 0;
  ap_t = 0.f;
}

static void free_start(void) {
  play_kind = PLAY_FREE;
  run_on = false;
  city_reset(traffic_cars[fe_traffic], ped_counts[fe_peds]);
  fe_play();
}

// Five crossings of the inner grid, each two to four blocks from the one before.
static void run_start(void) {
  play_kind = PLAY_RUN;
  city_reset(traffic_cars[fe_traffic], NPED);
  int px = 2, pz = 3;
  for (int i = 0; i < NCP; i++) {
    int ix, iz;
    for (int tries = 0;; tries++) {
      ix = 1 + (int)(rnd() * 4.f);
      iz = 1 + (int)(rnd() * 4.f);
      int d = (ix > px ? ix - px : px - ix) + (iz > pz ? iz - pz : pz - iz);
      if ((d >= 2 && d <= 4) || tries > 60) break;
    }
    run_node[i][0] = px = ix;
    run_node[i][1] = pz = iz;
  }
  run_idx = 0;
  run_t = diff_time[fe_diff];
  run_clock = 0.f;
  run_on = true;
  enter_car(0);
  fe_play();
}

// The run ended: the result card, then the attract game again.
static void run_finish(bool won) {
  int tenths = (int)(run_clock * 10.f);
  if (won && (!best_t[fe_diff] || tenths < best_t[fe_diff])) best_t[fe_diff] = tenths;
  char *o = card_text, *e = card_text + sizeof card_text;
  o += k64_snprintf(o, (u32)(e - o), "\x02Checkpoints:\x01 %d / %d\n\x02Time:\x01 %d.%d s  (limit %d s)\n", run_idx, NCP, tenths / 10,
                    tenths % 10, (int)diff_time[fe_diff]);
  if (won) k64_snprintf(o, (u32)(e - o), "\x02Best:\x01 %d.%d s", best_t[fe_diff] / 10, best_t[fe_diff] % 10);
  else k64_snprintf(o, (u32)(e - o), "Time ran out.");
  fe_card(won ? "RUN COMPLETE" : "RUN FAILED", card_text, ACT_RESULT_DONE, ACT_RESULT_DONE);
  attract_start();
}

// Every frame of a run: the clock, the next checkpoint reached.
static void run_update(float dt) {
  if (!run_on || !fe_playing()) return;
  run_clock += dt;
  run_t -= dt;
  if (hdist(player_pos(), node(run_node[run_idx][0], run_node[run_idx][1])) < 9.f) {
    if (++run_idx >= NCP) run_finish(true);
  } else if (run_t <= 0.f) run_finish(false);
}

// Run HUD, top right: checkpoint, time left, distance and which way to turn.
static void run_hud(const k64_view_t *v) {
  if (!run_on) return;
  k64_vec3_t pp = player_pos(), cp = node(run_node[run_idx][0], run_node[run_idx][1]);
  float rel = wrap_pi(yaw_to(pp, cp) - yaw_to(v->eye, v->at));
  const char *dir = absf(rel) > 2.4f ? "BEHIND" : rel > 0.4f ? ">>" : rel < -0.4f ? "<<" : "^^";
  int t = (int)run_t + 1;
  k64_text_printf(208, 8, 0xFFE040FF, "CHECKPOINT %d/%d", run_idx + 1, NCP);
  k64_text_printf(208, 20, run_t < 10.f && ((int)(run_t * 4.f) & 1) ? 0xFF4030FF : 0xFFFFFFFF, "TIME %d:%02d", t / 60, t % 60);
  k64_text_printf(208, 32, 0xC0E0FFFF, "%d m  %s", (int)hdist(pp, cp), dir);
}

static void front_action(int act) {
  switch (act) {
  case ACT_FREE: free_start(); break;
  case ACT_BRIEF:
    k64_snprintf(card_text, sizeof card_text, "Drive through the five lit crossings in order before the time runs out. "
                 "A glow marks the next one, the map blinks it and the HUD gives the distance and the way.\n\n"
                 "\x02Limit:\x01 %d s    \x02Start:\x01 in the parked car", (int)diff_time[fe_diff]);
    fe_card("CHECKPOINT RUN", card_text, ACT_RUN, FE_NONE);
    break;
  case ACT_RUN: run_start(); break;
  case ACT_RESULT_DONE: fe_page(play_kind == PLAY_RUN ? PAGE_RUN : PAGE_MAIN); break;
  case ACT_CONTROLS:
    fe_card("CONTROLS", "On foot: stick move, C orbit, B take a car\nDriving: stick steer, A gas, Z brake, R handbrake\n"
            "C down horn, C left / right paint, B get out\nC up tap: first person    D-pad: hour, weather\nSTART: pause    L: graphics options",
            FE_NONE, FE_NONE);
    break;
  case ACT_CREDITS:
    fe_card("CREDITS", "A kestrel64-sdk showcase. City, cars and people built from the SDK kits: kgfx RSP microcode, "
            "arcade vehicle model, city collision, sky, weather and glow effects.", FE_NONE, FE_NONE);
    break;
  case FE_RESTART:
    if (play_kind == PLAY_RUN) run_start(); else if (play_kind == PLAY_FREE) free_start();
    break;
  case FE_QUIT: attract_start(); break;
  }
}

static void front_init(void) {
  K64_ASSERT(k64_font_from_blob(&font_title, f_title) && k64_font_from_blob(&font_menu, f_menu));
  fe_init(&(fe_cfg_t){ .title = "METRO DRIVE", .tag = "OPEN CITY", .big = &font_title, .body = &font_menu,
                       .pages = pages, .npages = PAGE_COUNT, .accent = 0xFFB020FF, .w = W, .h = H });
}

// ---- main --------------------------------------------------------------------------------------
int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 3 });   // showcase "Buffers" row: double / triple
  k64_rdp_init();
  k64_text_init();
  front_init();
  list_buf = k64_mem_alloc(K64_ZONE_HEAP, LIST_N * sizeof(u64), 16);
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);
  k64_viewport_set(&vp, W, H);
  k64_viewport_wnorm(&vp, NEAR, FAR);
  k64_viewport_set(&vp_u, W, H);
  k64_viewport_wnorm(&vp_u, NEAR * CS, FAR * CS);
  k64_dcache_writeback(&vp, sizeof vp);
  k64_dcache_writeback(&vp_u, sizeof vp_u);

  pool_v = k64_mem_alloc(K64_ZONE_TEX, POOL_Q * 4 * sizeof(k64_vtx_t), 16);
  owncars_load(&own_cars, own_cars_rom, own_cars_rom_end);
  K64_ASSERT(pool_v);
  k64_sky_init(&sky, UNIT, 160.f, 200);
  k64_weather_init(&wx, UNIT, 400, 0xF0F5u);
  k64_glow_init(&glow, UNIT);
  k64_glow_batch_init(&glows, 420);
  k64_part_init(&parts, part_buf, NPART);
  k64_decal_init(&shadows, NCAR + NPED + 1, UNIT, 0.f, 0);
  k64_decal_init(&skids, 384, UNIT, 20.f, 0);
  k64_ribbon_batch_init(&ribbons, NCAR * 2 * 8, UNIT, true);
  for (int k = 0; k < NCAR; k++) k64_ribbon_init(&tail_rb[k][0], 0.3f, 1.2f), k64_ribbon_init(&tail_rb[k][1], 0.3f, 1.2f);
  u8 *blob[M_COUNT] = { t_asphalt, t_paving, t_concrete, t_grass, t_facade, t_fglass, t_brick, t_roof, t_bark, t_leaves, 0, 0, 0 };
  for (int i = 0; i < M_COUNT; i++) {
    u32 flags = K64_MAT_FOG | K64_MAT_WRAP;
    if (i == M_LEAVES) flags |= K64_MAT_CUTOUT | K64_MAT_TWO;
    if (i == M_ASPH) flags |= K64_MAT_ZFIRST;   // asphalt under the whole grid, drawn first (one plane)
    if (blob[i]) K64_ASSERT(k64_tex_from_blob(&tex[i], blob[i]));
    if (i == M_POOL) k64_mat_init(&mats[i], &glow.pool, K64_MAT_ADD | K64_MAT_UNLIT);
    else k64_mat_init(&mats[i], blob[i] ? &tex[i] : 0, blob[i] ? flags : K64_MAT_FOG);
    mat_cull[i] = mats[i].cull;
    geo_new(&geo[i], mat_cap[i], UNIT);
    k64_geo_tex(&geo[i], 32, 32);
    k64_geo_color(&geo[i], 255, 255, 255);
  }
  {   // ripple: two crossing wave trains, periodic over the tile
    u8 *p = k64_mem_alloc(K64_ZONE_TEX, 32 * 32, 64);
    for (int y = 0; y < 32; y++)
      for (int x = 0; x < 32; x++) {
        float a = k64_sinf(2.f * K64_PI * (float)(2 * x + y) / 32.f), b = k64_sinf(2.f * K64_PI * (float)(3 * y - x) / 32.f);
        p[y * 32 + x] = (u8)(200.f + 27.f * (a + b));
      }
    k64_dcache_writeback(p, 32 * 32);
    ripple = (k64_tex_t){ .width = 32, .height = 32, .fmt = K64_FMT_I, .siz = K64_SIZ_8, .line_bytes = 32, .tmem_line = 4, .pixels = p };
    k64_mat_init(&mats[M_WATER], &ripple, K64_MAT_FOG | K64_MAT_WRAP);
  }
  {   // prop instances: street lamp (near, far), traffic signal (both levels)
    static const u8 glow[3] = { 250, 220, 150 };
    geo_new(&lamp_g, PROP_LAMP_Q + PROP_LAMP_FAR_Q, UNIT);
    prop_lamp(&lamp_g, 5.f - KERB, glow);
    lamp_nq = lamp_g.nq;
    prop_lamp_far(&lamp_g, 5.f - KERB, glow);
    geo_new(&sig_g, PROP_SIGNAL_Q, UNIT);
    prop_signal(&sig_g, 3.6f - KERB, &sig_nq);
    static const u8 wood[3] = { 150, 104, 62 };
    for (int i = 0; i < 4; i++) {
      geo_new(&bench_g[i], PROP_BENCH_Q + PROP_BENCH_FAR_Q, UNIT);
      k64_geo_place(&bench_g[i], V(0, 0, 0), (float)i * K64_PI * 0.5f);
      prop_bench(&bench_g[i], wood);
      bench_nq = bench_g[i].nq;
      prop_bench_far(&bench_g[i], wood);
    }
  }
  k64_mat_init(&car_mat, 0, K64_MAT_FOG);
  k64_mat_init(&line_mat, 0, K64_MAT_FOG | K64_MAT_ZFIRST);   // flat on the asphalt, nothing else in Z yet
  k64_mat_init(&wheel_mat, 0, K64_MAT_FOG);
  color(M_WATER, 52, 96, 124);
  build_world();
  bool built = city_need <= 64 * 1024 && (citymem = k64_mem_alloc(K64_ZONE_HEAP, city_need, 16)) != 0 &&
               k64_city_build(&city, cbox, nbox, 16.f, 0.f, citymem, city_need);
  k64_dcache_writeback(pool_v, POOL_Q * 4 * sizeof(k64_vtx_t));
  // wheel: tyre and hubs
  k64_geo_init(&wheel_g, wheel_v, 24, UNIT);
  k64_geo_color(&wheel_g, 26, 26, 28);
  k64_geo_cyl(&wheel_g, V(0, -0.12f, 0), 0.33f, 0.33f, 0.24f, 10, 1.f, 1.f, false);
  k64_geo_color(&wheel_g, 170, 170, 176);
  k64_geo_disc(&wheel_g, V(0, 0.12f, 0), 0.22f, 8, true);
  k64_geo_disc(&wheel_g, V(0, -0.12f, 0), 0.22f, 8, false);
  k64_dcache_writeback(wheel_v, sizeof wheel_v);
  u32 quads = 0;
  for (int m = 0; m < M_COUNT; m++) quads += geo[m].nq;
  k64_printf("[104] map %u quads, %u boxes (%u bytes), pool %u / %u, %u lamps %u windows\n", quads, nbox, city_need, pool_used, POOL_Q,
             nlamp, nwin);
  k64_hash_init(&hash, 12.f, 64, 32, hashmem);
  K64_ASSERT(k64_hash_mem_size(64, 32) <= sizeof hashmem);

  // people: each soldier gets its own copy of the blob (patched in place, own pose buffers)
  u32 bsize = (u32)(soldier_end - soldier);
  k64_model_matmode_t mode;
  k64_model_matmode_default(&mode);
  mode.om = K64_OM_1C_FOG_SHADE | K64_OM_ZBUF;   // 1-cycle fog: twice the fill rate of 2-cycle
  mode.cc_flat = K64_CC_FOG_SHADE;
  for (int k = 0; k < NPED; k++) {
    u8 *copy = k64_mem_alloc(K64_ZONE_HEAP, bsize, 16);
    K64_ASSERT(copy);
    __builtin_memcpy(copy, soldier, bsize);
    k64_dcache_writeback(copy, bsize);
    K64_ASSERT(k64_model_load(&ped[k].m, copy));
    k64_model_set_matmode(&ped[k].m, &mode);
  }
  K64_ASSERT(k64_model_load(&hero.m, hero_glb));
  k64_model_set_matmode(&hero.m, &mode);
  for (int c = 0; c < C_COUNT; c++) {
    clip_id[c] = k64_model_clip_find(&ped[0].m, clip_names[c]);
    clip_nf[c] = clip_id[c] >= 0 ? k64_model_clip_frames(&ped[0].m, (u32)clip_id[c]) : 0;
    if (clip_id[c] < 0) clip_id[c] = 0;
  }
  k64_model_pose_clip(&ped[0].m, (u32)clip_id[C_IDLE], 0.f);
  upm = k64_model_joint(&ped[0].m, 2)->m[3][1] / 1.5f;
  for (int k = 0; k < NPED; k++) {
    ped_spawn(&ped[k], k);
    actor_pose(&ped[k]);
  }
  hero_place(spawn, K64_PI / 2.f);
  actor_pose(&hero);

  // cars: car 0 parked by the plaza for the player, the rest in traffic
  for (int k = 0; k < NCAR; k++) {
    car[k].kind = k & 1;
    build_car(&car[k], k);
  }
  k64_veh_arcade_init(&car[0].a, V(-2.f, 0.8f, 27.f), dir_yaw[0]);
  car_tune(&car[0], 30.f);
  car_pose(&car[0]);
  car[0].ai = false;
  for (int k = 1; k < NCAR; k++) {
    car_spawn(&car[k], false);
    car[k].ai = true;
  }
  for (int i = 0; i < 20; i++)   // settle on the springs
    for (int k = 0; k < NCAR; k++) {
      k64_veh_input_t in = { .handbrake = true };
      k64_veh_arcade_update(&car[k].a, &in, 1.f / 30, &car[k].res);
      car_pose(&car[k]);
    }

  make_sounds();
  k64_cam_tps_init(&cam);
  cam.ray = k64_city_cam_ray;
  cam.ray_user = &city;
  cam.pitch_max = 35.f * DEG;
  cam.recenter_delay = 2.f;
  cam.yaw = hero.yaw;
  cam.pitch = -12.f * DEG;
  selftest_cpu(built);
  k64_printf("[104] self-test cpu: %u failures / %u checks\n", fails, checks);
  k64_audio_init(RATE, FRAMES);
  audio_start();
  scm_init(&mixer, V_HIT + 1, K64_MIXER_VOICES - (V_HIT + 1), k64_audio_rate());   // music above the effects
  scm_play(song);
  wx.random = true;
  sc_init(SC_FX_ALL, W, H);
  sc.ov_y = 44;
  sc_env_mat(&paint_env, K64_MAT_FOG, 0x585858);
  owncar_shine_init(false);
  sc_env_mat(&glass_env, K64_MAT_FOG, 0xB0B0B0);
  k64_mat_init_shine(&glass_shine, &sc.env, 0, 0x8088A0FF);

  float dt = 1.f / 30;
  u32 cpu_us = 0, rsp_us = 0;
  k64_view_t view = { .eye = V(-6, 3, 20), .at = V(-6, 1.6f, 16), .up = V(0, 1, 0), .fov = 1.f };
  k64_mat4_t viewproj, vmx;
  // pipelined: the game update runs while the RSP / RDP draw the previous frame
  const k64_surface_t *prev_fb = 0;
  u16 *prev_tgt = 0, prev_clear = 0;
  s16 *prev_abuf = 0;
  float prev_day = 0.f, prev_flare = 0.f;
  k64_mat4_t prev_vp;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    sc_frame();
    dt = sc.dt;
    const k64_pad_t *pad = sc_pad(&k64_pads[0]);   // L: graphics options
    front_action(fe_update(&pad));                // title, menus, cards, pause (START)
    u32 t0 = k64_count();
    if (pad->held & K64_PAD_RIGHT) hour += 2.f * dt;
    if (pad->held & K64_PAD_LEFT) hour -= 2.f * dt;
    hour += 0.01f * dt;
    while (hour >= 24.f) hour -= 24.f;
    while (hour < 0.f) hour += 24.f;
    sc_world(&hour, &wx);   // L menu: fixed hour / weather choice
    light_t += dt;
    horn_t -= dt;
    paint_t -= dt;
    if (pad->pressed & K64_PAD_UP) {
      u32 nt = wx.random ? 0 : wx.type + 1;
      wx.random = nt >= K64_WX_COUNT;
      if (!wx.random) k64_weather_set(&wx, nt, false);
    }
    // C-up: a tap (released within 0.25 s) toggles the first-person view, a hold tilts the orbit
    if (pad->held & K64_PAD_CUP) cup_t += dt;
    else {
      if (cup_t > 0.f && cup_t < 0.25f) fpv = !fpv;
      cup_t = 0.f;
    }

    // ---- player input (pad or autopilot)
    k64_cam_input_t in = { 0 };
    float fwd = 0.f, strafe = 0.f;
    bool use = false;
    k64_vec3_t cfw = k64_yaw_forward(cam.yaw), crt = k64_yaw_right(cam.yaw);
    if (!autopilot) {
      use = (pad->pressed & K64_PAD_B) != 0;
      if (pcar < 0) {
        float sx = (float)pad->x / 70.f, sy = (float)pad->y / 70.f;
        strafe = absf(sx) < 0.1f ? 0.f : clampf(sx, -1.f, 1.f);
        fwd = absf(sy) < 0.1f ? 0.f : clampf(sy, -1.f, 1.f);
        in.look_x = (pad->held & K64_PAD_CRIGHT ? 1.f : 0.f) - (pad->held & K64_PAD_CLEFT ? 1.f : 0.f);
        in.look_y = (cup_t > 0.25f ? 1.f : 0.f) - (pad->held & K64_PAD_CDOWN ? 1.f : 0.f);
      } else {
        car_t *c = &car[pcar];
        float sx = (float)pad->x / 70.f;
        c->in = (k64_veh_input_t){ 0 };
        c->in.steer = absf(sx) < 0.08f ? 0.f : clampf(sx, -1.f, 1.f);
        c->in.throttle = pad->held & K64_PAD_A ? 1.f : 0.f;
        c->in.brake = pad->held & K64_PAD_Z ? 1.f : 0.f;
        c->in.handbrake = (pad->held & K64_PAD_R) != 0;
        if (pad->held & K64_PAD_CDOWN) horn_t = 0.1f;
        int dc = (pad->pressed & K64_PAD_CRIGHT) ? 1 : (pad->pressed & K64_PAD_CLEFT) ? -1 : 0;
        if (dc) {   // repaint the driven car: its palettes re-tinted, nothing rebuilt
          int *pc = &pick_col[pcar];
          *pc = *pc < 0 ? (dc > 0 ? 0 : NPAL - 1) : (*pc + dc + NPAL) % NPAL;
          for (int i = 0; i < 3; i++) paint_col[pcar][i] = palette[*pc][i];
          owncar_recolor(&own_cars, &occ[pcar], paint_col[pcar]);
          paint_t = 2.f;
        }
      }
    } else {
      // autopilot: walk to the car, drive 40 s, get out, walk about 15 s, again
      ap_t += dt;
      if (ap_phase == 0) {
        int k = nearest_car(1e9f);
        if (pcar < 0 && k >= 0) {
          k64_vec3_t w = car[k].a.pos, d = sub(w, hero.pos);
          if (hdist(w, hero.pos) < 2.8f || ap_t > 20.f) { use = true; ap_phase = 1; ap_t = 0.f; }
          d.y = 0.f;
          d = mul(d, 1.f / maxf(k64_sqrtf(dot(d, d)), 1e-3f));
          fwd = dot(d, cfw);
          strafe = dot(d, crt);
          in.look_x = clampf(wrap_pi(yaw_to(hero.pos, w) - cam.yaw) * 1.5f, -1.f, 1.f);
          in.look_y = clampf((-12.f * DEG - cam.pitch) * 3.f, -1.f, 1.f);
        }
      } else if (ap_phase == 1) {
        if (pcar >= 0) {
          car_ai(&car[pcar], pcar, dt);
          if (ap_t > 40.f && absf(car[pcar].speed) < 1.f) { use = true; ap_phase = 2; ap_t = 0.f; }
          else if (ap_t > 40.f) { car[pcar].in = (k64_veh_input_t){ .brake = 0.6f }; }
        } else ap_phase = 0;
      } else {
        // walk along the pavement away from the street, then back to phase 0
        k64_vec3_t d = V(k64_sinf(ap_t * 0.3f), 0.f, k64_cosf(ap_t * 0.3f));
        fwd = dot(d, cfw) * 0.6f;
        strafe = dot(d, crt) * 0.6f;
        in.look_x = clampf(wrap_pi(yaw_of(d) - cam.yaw) * 0.8f, -1.f, 1.f);
        if (ap_t > 15.f) { ap_phase = 0; ap_t = 0.f; }
      }
    }
    if (use) {
      if (pcar >= 0) { if (absf(car[pcar].speed) < 3.f) exit_car(); }
      else {
        int k = nearest_car(autopilot ? 1e9f : 3.f);
        if (k >= 0) enter_car(k);
      }
    }

    // ---- on foot: camera-relative walk, pushed out of the city's boxes
    if (pcar < 0) {
      float tilt = k64_sqrtf(fwd * fwd + strafe * strafe);
      k64_vec3_t mvv = V(0, 0, 0);
      if (tilt > 0.05f) mvv = mul(add(mul(cfw, fwd), mul(crt, strafe)), (tilt > 0.85f ? 5.2f : 2.4f) / maxf(tilt, 1.f));
      k64_vec3_t before = hero.pos;
      hero.pos = add(hero.pos, mul(mvv, dt));
      for (int it = 0; it < 2; it++) {
        k64_vec3_t push;
        if (k64_city_sphere_push(&city, add(hero.pos, V(0, 0.9f, 0)), 0.35f, &push)) { push.y = 0.f; hero.pos = add(hero.pos, push); }
      }
      hero.pos.x = clampf(hero.pos.x, -200.f, 200.f);
      hero.pos.z = clampf(hero.pos.z, -200.f, 200.f);
      hero.pos.y = ground_h(hero.pos.x, hero.pos.z);
      p_speed = hdist(hero.pos, before) / dt;
      if (p_speed > 0.5f) {
        float prev = step_acc;
        step_acc += p_speed * dt;
        if ((int)(prev / 1.6f) != (int)(step_acc / 1.6f)) play(V_STEP, step_s, STEP_N, 0x10000 + (u32)(rnd() * 6000.f), 6000.f, 6000.f);
      }
      float want = hero.yaw;
      if (p_speed > 0.3f) want = k64_atan2f(mvv.x, -mvv.z);
      float dy = wrap_pi(want - hero.yaw), turn = 12.f * dt;
      hero.yaw = wrap_pi(hero.yaw + clampf(dy, -turn, turn));
      set_clip(&hero, p_speed > 3.6f ? C_RUN : p_speed > 0.3f ? C_WALK : C_IDLE);
      float rate = hero.clip == C_RUN ? p_speed / 5.2f : hero.clip == C_WALK ? p_speed / 1.5f : 1.f;
      hero.frame += dt * 30.f * clampf(rate, 0.5f, 1.8f);
      hero.pframe += dt * 30.f;
      hero.blend = sat(hero.blend + dt / 0.15f);
    } else {
      hero.pos = car[pcar].a.pos;
    }
    run_update(dt);
    hero_on_foot = pcar < 0;
    hero_x = hero.pos.x;
    hero_z = hero.pos.z;

    // ---- traffic, cars, people
    for (int k = 0; k < ncar_on; k++) {
      car_t *c = &car[k];
      if (c->ai) car_ai(c, k, dt);
      else if (k != pcar) c->in = (k64_veh_input_t){ .handbrake = true };
      k64_veh_arcade_update(&c->a, &c->in, dt, &c->res);
      car_pose(c);
      c->braking = c->in.brake > 0.1f || c->in.handbrake;
      c->spin += c->speed * dt / kinds[c->kind].wr;
      if (c->spin > 2.f * K64_PI) c->spin -= 2.f * K64_PI;
      if (c->spin < 0.f) c->spin += 2.f * K64_PI;
      if (c->res.impact > 4.f) play_at(V_HIT, hit_s, HIT_N, 0x10000, minf(c->res.impact * 2500.f, 30000.f), c->a.pos);
      if (c->ai && (c->stuck_t > 9.f || c->a.up.y < 0.3f || c->a.pos.y < -5.f)) car_spawn(c, true);
      // skid marks under the rear wheels: sliding, or locked up at speed
      bool skid = c->res.wheels > 2 && (absf(c->res.slip) > 4.f || (c->in.handbrake && absf(c->speed) > 5.f) ||
                                         (c->in.brake > 0.8f && c->speed > 9.f));
      for (int w = 0; w < 2; w++)
        k64_decal_trail(&skids, &skid_tr[k][w], sub(c->wheel[2 + w], mul(c->up, c->a.wheel_r)), c->up, 0.13f, 0x16161490u,
                        skid && c->a.grounded[2 + w]);
      for (int s = 0; s < 2; s++) {
        const car_kind_t *d = &kinds[c->kind];
        if (lamp_k > 0.05f && absf(c->speed) > 6.f)
          k64_ribbon_push(&tail_rb[k][s], k64_veh_to_world(c->org, c->rt, c->up, c->fw, V((s ? 1.f : -1.f) * d->lx, d->ty, d->tz - 0.05f)), dt);
        else k64_ribbon_age(&tail_rb[k][s], dt);
      }
      if (absf(c->res.slip) > 4.f && c->res.wheels > 2 && (frame & 3) == 0)
        part_add(add(c->wheel[2 + (frame & 4 ? 1 : 0)], V(0, 0.1f, 0)), V(rnds(), 0.6f, rnds()), 0.8f, 0.5f, 0x9A9690FF, K64_GLOW_SOFT);
    }
    for (int k = 0; k < nped_on; k++) {
      actor_t *p = &ped[k];
      p->frame += dt * 30.f;
      p->pframe += dt * 30.f;
      p->blend = sat(p->blend + dt / 0.2f);
      if (p->down_t > 0.f) {
        if ((p->down_t -= dt) <= 0.f) {
          if (!p->drawn) { ped_spawn(p, k + (int)(rnd() * 5.f)); }
          else p->down_t = 0.5f;
        }
      } else {
        p->u += p->dir * 1.4f * dt;
        k64_vec3_t a = ped_at(p, p->u), b = ped_at(p, p->u + p->dir * 0.5f);
        p->pos = a;
        p->yaw = yaw_to(a, b);
        set_clip(p, C_WALK);
      }
      actor_pose(p);
    }
    hash_step();
    if (pcar < 0) hero.pos.y = ground_h(hero.pos.x, hero.pos.z);
    actor_pose(&hero);

    // ---- camera
    if (pcar < 0) {
      cam.dist = 3.8f;
      cam.shoulder = 0.4f;
      cam.height = 1.6f;
      cam.fov = 65.f * DEG;
      k64_cam_tps_update(&cam, hero.pos, hero.yaw, fwd > -0.2f ? p_speed : 0.f, &in, dt, &view);
      if (fpv) {   // eyes: the orbit camera's yaw / pitch, seen from the head (hero not drawn)
        k64_vec3_t d = sub(view.at, view.eye);
        d = mul(d, 1.f / maxf(k64_sqrtf(dot(d, d)), 1e-3f));
        view.eye = add(hero.pos, add(V(0, 1.62f, 0), mul(k64_yaw_forward(cam.yaw), 0.12f)));
        view.at = add(view.eye, mul(d, 10.f));
        view.up = V(0, 1, 0);
        view.fov = 70.f * DEG;
      }
    } else {
      car_t *c = &car[pcar];
      k64_cam_chase_update(&chase, c->org, yaw_of(c->fw), c->speed, dt, &view);
      cam.yaw = yaw_of(c->fw);
      if (fpv) {   // hood: above the bonnet, looking down the road (the car itself not drawn)
        view.eye = k64_veh_to_world(c->org, c->rt, c->up, c->fw, V(0.f, 1.05f, 0.6f));
        view.at = add(view.eye, add(mul(c->fw, 10.f), mul(c->up, -0.4f)));
        view.up = c->up;
        view.fov = 66.f * DEG;
      }
    }
    k64_mat4_t proj;
    k64_mat4_perspective(&proj, view.fov, (float)W / H, NEAR, FAR);
    k64_view_matrix(&view, &vmx);
    view_mx = vmx;
    k64_mat4_mul(&viewproj, &proj, &vmx);
    ear_eye = view.eye;
    ear_right = V(vmx.m[0][0], vmx.m[1][0], vmx.m[2][0]);

    k64_weather_update(&wx, dt, view.eye);
    {   // motion blur follows how fast the camera turns
      static k64_vec3_t fwd0;
      k64_vec3_t fw = V(vmx.m[0][2], vmx.m[1][2], vmx.m[2][2]);
      sc.mblur = sat((1.f - dot(fw, fwd0)) * 400.f) * 0.5f;
      fwd0 = fw;
    }
    // ---- finish the previous frame (its list ran while the CPU did the work above)
    u32 t1 = k64_count();
    if (prev_fb) {
      u32 st = k64_kgfx_wait();
      rsp_us = K64_US(k64_count() - t1);     // RSP / RDP time not hidden behind the CPU
      if (prev_abuf) k64_audio_submit(prev_abuf);
      k64_tex_tmem_forget();
      k64_rmode_forget();
      if (st) k64_printf("[104] kgfx status %x\n", st);
      if (frame == 1) {   // the first scene, before the post chain
        k64_surface_t scr = *prev_fb;
        scr.pixels = prev_tgt;
        k64_rdp_wait_idle();
        k64_dcache_invalidate(prev_tgt, prev_fb->stride * prev_fb->height);
        if (prev_day > 0.5f) check_frame(&scr, prev_clear);
        else k64_printf("[104] frame check skipped (night)\n");
        k64_printf("[104] self-test %s (%u failures / %u checks)\n", fails ? "FAIL" : "PASS", fails, checks);
      }

      sc_post(prev_fb);
      if (sc_on(SC_FLARE)) k64_flare_draw(&flare, &glow, prev_flare, W, H);
      k64_tex_tmem_forget();
      // ---- HUD: map (1 px = 4 m, north up), speed
      k64_rdp_set_other_modes(K64_OM_1C_XLU);
      k64_rdp_set_combine(K64_CC_PRIM);
      bool hud = fe_state() == FE_PLAY || fe_state() == FE_PAUSE;   // none behind the title and menus
      if (hud) hud_map();
      k64_rmode_forget();
      int hh = (int)hour, mm = (int)((hour - (float)hh) * 60.f);
      if (sc.show_fps) {
        k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  104 city  %s", fails ? "FAIL" : "PASS");
        k64_text_printf(8, 20, 0xFFE040FF, "%02d:%02d %s%s  %s", hh, mm, k64_wx_names[wx.type], wx.random ? " (rnd)" : "",
                        pcar >= 0 ? "DRIVE" : "FOOT");
        k64_text_printf(8, 32, 0xC0E0FFFF, "q %4u cpu %5u us rsp %5u us", drawn_q, cpu_us, rsp_us);
      }
      run_hud(&view);
      if (!hud) {
      } else if (pcar >= 0) {
        k64_text_printf(8, 222, 0xFFFFFFFF, "%3d km/h", (int)(absf(car[pcar].speed) * 3.6f));
        if (paint_t > 0.f) k64_text_printf(208, 222, 0xFFFFFFFF, "C< > colour");
      }
      else if (nearest_car(3.f) >= 0) k64_text_printf(120, 180, 0xFFFFFFFF, "B - take the car");
      fe_draw();
      sc.cpu_us = cpu_us;
      sc.rsp_us = rsp_us;
      sc_overlay();
      k64_rdp_wait_idle();
      k64_display_show(prev_fb);
      if ((frame & 63) == 0)
        k64_printf("[104] frame %u %s pos %d,%d,%d speed %d knocked %d decals %u+%u rb %u %s q %u cpu %u us rsp %u us post %u us fps %d\n", frame - 1,
                   pcar >= 0 ? "drive" : "foot", (int)player_pos().x, (int)player_pos().y, (int)player_pos().z,
                   pcar >= 0 ? (int)(car[pcar].speed * 3.6f) : 0, knocked, shadows.count, skids.count, ribbons.g.nq, k64_wx_names[wx.type], drawn_q, cpu_us, rsp_us, sc.post_us,
                   (int)sc.fps);
    }
    k64_pad_poll_end();
    u32 t2 = k64_count();
    // ---- what this frame's list reads (the previous list is done)
    // the previous frame's depth is in zbuf: test the sun against it before the clear
    if (prev_fb && sc_on(SC_FLARE)) k64_flare_update(&flare, &prev_vp, sky.sun, zbuf, W, H, dt);
    // ---- world update
    for (int i = 0; i < 2; i++) {   // fountain spray
      float x = bc(2), z = bc(2);
      part_add(V(x + rnds() * 0.15f, 2.4f, z + rnds() * 0.15f), V(rnds() * 1.2f, 2.2f + rnd() * 1.2f, rnds() * 1.2f), 0.8f, 0.06f,
               0xB0D0F0A0, K64_GLOW_STAR);
    }
    part_update(dt);
    k64_decal_update(&skids, dt);
    ripple_s += dt * 4.f;
    if (ripple_s > 32.f * 64.f) ripple_s -= 32.f * 64.f;
    k64_mat_scroll(&mats[M_WATER], ripple_s, ripple_s * 0.6f);
    {   // blob shadows: cars and people, fainter at night and in fog
      u32 a = (u32)(40.f + 110.f * sky.day * (1.f - wx.cur.fog * 0.5f));
      k64_decal_reset(&shadows);
      for (int k = 0; k < ncar_on; k++)
        if (hdist(car[k].org, view.eye) < 90.f)
          k64_decal_add(&shadows, car[k].org, car[k].up, car[k].fw, kinds[car[k].kind].tx + 0.25f, kinds[car[k].kind].wz + 1.f, a);
      for (int k = 0; k <= NPED; k++) {
        actor_t *e = k < NPED ? &ped[k] : &hero;
        if ((k == NPED && pcar >= 0) || (k < NPED && k >= nped_on) || hdist(e->pos, view.eye) >= 60.f) continue;
        k64_decal_add(&shadows, e->pos, V(0, 1, 0), V(0, 0, 1), 0.42f, 0.42f, a);
      }
      k64_ribbon_batch_begin(&ribbons, view.eye);
      for (int k = 0; k < ncar_on; k++)
        if (hdist(car[k].org, view.eye) < 120.f)
          for (int s = 0; s < 2; s++) k64_ribbon_batch_add(&ribbons, &tail_rb[k][s], 0.22f, rgba(1, 0.12f, 0.06f, lamp_k * 0.8f));
    }
    k64_sky_wind(&sky, dt);
    k64_sky_update(&sky, hour, &wx.cur);
    float night = 1.f - sky.day;
    lamp_k = sat(night * 1.6f - 0.2f + wx.cur.fog * 0.4f);
    if (sc_on(SC_REFLECT)) sc_env_update(&vmx, &sky, lamp_k);
    int fog0, fog1;
    k64_weather_fog(&wx, FOG0, FOG1, &fog0, &fog1);
    pool_colors();
    build_glows(view.eye);
    s16 *abuf = k64_audio_next();
    if (abuf) {
      s16 wv = (s16)(600.f + 2500.f * wx.cur.overcast), rv = (s16)(6000.f * wx.cur.rain);
      k64_voice_volume(&mixer.v[V_WIND], wv, wv, FRAMES);
      k64_voice_volume(&mixer.v[V_RAIN], rv, rv, FRAMES);
      audio_engines(dt);
      scm_build(recs, MAXREC, abuf, FRAMES, sc.music);
    }

    const k64_surface_t *fb = k64_display_acquire();
    u16 clear16 = k64_rgba16(sky.fog[0], sky.fog[1], sky.fog[2], 255);
    u16 *tgt = sc_target(fb);
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, tgt, zbuf);
    k64_rdp_clear_z();   // the sky dome and the ground cover every pixel: no colour clear
    k64_rdp_set_fog_color(k64_sky_fog_rgba(&sky));
    draw(&viewproj, view.eye, fog0, fog1, abuf != 0, recs);   // kicked; finished next frame
    cpu_us = K64_US(t1 - t0) + K64_US(k64_count() - t2);
    prev_fb = fb;
    prev_tgt = tgt;
    prev_abuf = abuf;
    prev_clear = clear16;
    prev_day = sky.day;
    prev_vp = viewproj;
    prev_flare = sat(sky.sun.y * 4.f) * (1.f - wx.cur.overcast);
  }
}
