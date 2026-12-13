// Demo 102 — first person shooter (showcase): a fenced industrial yard with a warehouse
// (catwalk, stairs, trusses), shipping containers, crates, an office, street lamps and explosive
// barrels, patrolled by six skinned soldiers (k64/model.h: multi-material blob, seven clips,
// cross-faded) that see, chase, shoot and die. Everything comes from the SDK kits: the level is a
// baked world (k64/world.h: art/make_level.py, per-vertex light, sectors, one CI4 palette per
// surface re-tinted by the hour), the player walks the same boxes as a collision mesh (k64/col/mesh.h) with the
// FPS camera (k64/cam/fps.h: head bob, stair smoothing), sky with time of day and weather
// (k64/fx/sky.h, weather.h), muzzle flashes, sparks, smoke, tracers and lamp halos as glows
// (k64/fx/glow.h), bullet decals, and gun / footstep / explosion / wind / rain sound mixed on
// the RSP (k64/audio.h). The weapon (a static model, gun_*.glb from art/make_guns.py) is drawn last
// over a cleared depth band with its own near plane, so it never clips into walls.
//
// Multiplayer (k64/split.h): up to four local players in split-screen (2P top/bottom or
// left/right; 3P on a 2x2 grid with a free panel showing the map or the scores, or with one
// player on half the screen; 4P), each with a soldier body the others see. Modes: solo patrol,
// deathmatch (players and soldier bots, everyone against everyone, first to 10 frags) and horde
// (the players together against waves of soldiers, each wave bigger and tougher; the fallen come
// back when a wave is cleared). A missing or idle pad plays itself (autopilot).
//
// Controls: stick forward / back and turn, C left / right strafe, C up / down look, Z fire,
// R aim down the sights, A jump, B reload, D-pad left / right time of day, D-pad up weather,
// START pause, L graphics options.
//
// Front end (../common/front.h): title screen "IRON VANGUARD" over the attract game, main menu,
// campaign (three missions: hour, weather, loadout, difficulty, kill objective, three lives) and
// multiplayer (deathmatch or horde, map variant, players, split layout, bots, frag limit, weapon).
//
// Self-test (CPU): the collision mesh is built, the stairs climb to the catwalk, the south wall
// stops the player, ground and wall rays, a warehouse wall blocks the line of sight, head and
// body hit spheres, the soldier clips and scale, gun sound; on the first frame the hands are on
// screen and the yard is drawn.
#include <k64/lod.h>
#include <k64/k64.h>
#include <k64/camera.h>
#include <k64/geo.h>
#include <k64/mat.h>
#include <k64/fx.h>
#include <k64/audio.h>
#include <k64/model.h>
#include <k64/col/mesh.h>
#include <k64/frustum.h>
#include <k64/world.h>
#include <k64/split.h>
#include <k64/rdpmode.h>
#include "../common/showcase.h"
#include "../common/front.h"
#include "../common/props.h"
#include "guns.h"
#include "level.h"

#define W        320
#define H        240
#define UNIT     32.f                      // model units per metre (+-1024 m)
#define NEAR     0.2f
#define FAR      200.f
#define FOG0     60
#define FOG1     190
#define CS       16.f                      // soldiers: clip space scaled up (w precision)
#define SG       256.f                     // gun: clip space scale
#define GNEAR    0.03f
#define GFAR     4.f
#define NENEMY   6
#define NBARREL  6
#define NPART    200
#define NDECAL   48
#define NTRACER  16
#define NCH      24                        // 4 x 4 yard cells of 20 m + 8 outer sectors
#ifndef START_HOUR
#define START_HOUR 15.f
#endif

// audio
#define RATE     22050
#define FRAMES   1104                      // ~50 ms, multiple of 4
#define SHOT_N   5500
#define STEP_N   1300
#define CLICK_N  300
#define BOOM_N   22000
#define NOISE_N  4096
#define BLIP_N   1100
#define HURT_N   3300
#define MAXREC   (K64_MIXER_VOICES * ((FRAMES + 127) / 128) * 5 + (FRAMES + 127) / 128 + 1)

extern u8 t_grass[], t_crate[], t_metal[], t_fence[], t_facade[];
extern u8 soldier[], soldier_end[];
extern u8 gun_carbine[], gun_carbine_end[], gun_smg[], gun_smg_end[], gun_shotgun[], gun_shotgun_end[], gun_sniper[],
    gun_sniper_end[], gun_lmg[], gun_lmg_end[], gun_pistol[], gun_pistol_end[];
static u8 *const gun_blob[GUN_COUNT][2] = {
  { gun_carbine, gun_carbine_end }, { gun_smg, gun_smg_end }, { gun_shotgun, gun_shotgun_end },
  { gun_sniper, gun_sniper_end }, { gun_lmg, gun_lmg_end }, { gun_pistol, gun_pistol_end },
};

// Weapon handling: magazine, rate, damage, spread (degrees, hip / aimed), recoil, sound.
typedef struct {
  int mag, reserve, pellets;
  float cd, dmg, head, range, spread_hip, spread_ads, bloom, reload, kick_pitch, kick_back, ads_fov, flash;
  bool autof, scoped;
  u32 pitch;
  float vol;
} wstat_t;
static const wstat_t wstat[GUN_COUNT] = {
  //        mag res pel  cd     dmg  head  range spr hip/ads bloom reload kick p/back ads fov flash auto  scope pitch    vol
  [GUN_CARBINE] = { 30, 210, 1, 0.10f, 34.f, 100.f, 120.f, 1.2f, 0.3f, 0.35f, 1.6f, 0.6f, 0.06f, 45.f, 1.0f, true, false, 0x10000, 16000.f },
  [GUN_SMG]     = { 32, 224, 1, 0.065f, 24.f, 60.f, 70.f, 1.6f, 0.6f, 0.25f, 1.4f, 0.4f, 0.045f, 50.f, 0.8f, true, false, 0x12800, 13000.f },
  [GUN_SHOTGUN] = { 6, 36, 8, 0.80f, 18.f, 30.f, 40.f, 4.5f, 3.5f, 0.f, 2.4f, 2.5f, 0.12f, 55.f, 1.6f, false, false, 0x9000, 21000.f },
  [GUN_SNIPER]  = { 5, 30, 1, 1.20f, 100.f, 200.f, 200.f, 3.0f, 0.f, 0.f, 2.6f, 3.0f, 0.14f, 16.f, 1.4f, false, true, 0xB000, 22000.f },
  [GUN_LMG]     = { 100, 300, 1, 0.085f, 30.f, 90.f, 120.f, 1.8f, 0.6f, 0.3f, 4.0f, 0.5f, 0.05f, 48.f, 1.2f, true, false, 0xD800, 17000.f },
  [GUN_PISTOL]  = { 12, 72, 1, 0.15f, 30.f, 80.f, 60.f, 1.0f, 0.4f, 0.5f, 1.3f, 1.2f, 0.08f, 55.f, 0.6f, false, false, 0x15000, 11000.f },
};
#define NPRIMARY GUN_PISTOL                // carbine .. LMG: the primary choice; the pistol is everyone's sidearm
static int weapon = GUN_CARBINE;           // player 1's primary (START menu); the others get the next ones

static k64_sky_t sky;
static k64_weather_t wx;
static k64_glow_t glow;
static k64_flare_t flare;   // quality mode
static k64_glow_batch_t glows, flash_b;
#define LIST_N 16384
static u64 *list_buf;   // heap (not bss): bank 0 is full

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

// ---- materials and geometry pools --------------------------------------------------------------
enum { M_GRASS, M_CRATE, M_METAL, M_FENCE, M_FACADE, M_SOLID, M_POOL, M_COUNT };
static const u16 mat_cap[M_COUNT] = { 80, 1, 1, 16, 110, 420, 80 };
static k64_tex_t tex[M_COUNT];
static k64_mat_t mats[M_COUNT], barrel_mat;
static k64_geo_t geo[M_COUNT], barrel_g, crate_g, cont_g[4];
static k64_decal_t decals;                // bullet holes (k64/fx/decal.h ring, fade after 40 s)
#define POOL_Q 2800
static k64_vtx_t *pool_v;                // POOL_Q quads, texture zone
static u32 pool_used;

static void geo_new(k64_geo_t *g, u32 cap, float unit) {
  K64_ASSERT(pool_used + cap <= POOL_Q);
  k64_geo_init(g, pool_v + pool_used * 4, cap, unit);
  pool_used += cap;
}

// Quad p0..p3 (any winding) turned so its face looks along `face`; uv per corner (repeats) or
// NULL; colour of the geo.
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

// collision mesh
#define MAXCTRI 3200
static k64_vec3_t *cverts;
static u16 *cidx;
static u32 ntri;
static k64_colmesh_t mesh;
#define COLMEM (320 * 1024)
static u8 *colmem;
static u32 col_need;

static void ctri(k64_vec3_t a, k64_vec3_t b, k64_vec3_t c) {
  if (ntri >= MAXCTRI) return;
  u32 v = ntri * 3;
  cverts[v] = a; cverts[v + 1] = b; cverts[v + 2] = c;
  cidx[v] = (u16)v; cidx[v + 1] = (u16)(v + 1); cidx[v + 2] = (u16)(v + 2);
  ntri++;
}
static void cquad(k64_vec3_t a, k64_vec3_t b, k64_vec3_t c, k64_vec3_t d, k64_vec3_t face) {
  if (dot(k64_vec3_cross(sub(b, a), sub(d, a)), face) < 0.f) { k64_vec3_t t = b; b = d; d = t; }
  ctri(a, b, c);
  ctri(a, c, d);
}

// ---- chunks ------------------------------------------------------------------------------------
// The map is built once per chunk (only the pieces whose centre falls in it) and once more for
// the collision mesh (cur_chunk -1), so each material's quads come out grouped by chunk.
static int cur_chunk;
static u16 chunk_q[M_COUNT][NCH + 1];
static k64_vec3_t chunk_lo[NCH], chunk_hi[NCH];
static k64_geo_faces_t chunk_f[M_COUNT][NCH];   // back-facing wall groups skipped on the CPU
static u32 drawn_q;

static int chunk_of(float x, float z) {
  if (x > -40.f && x < 40.f && z > -40.f && z < 40.f) return (int)((z + 40.f) / 20.f) * 4 + (int)((x + 40.f) / 20.f);
  int s = (int)((k64_atan2f(z, x) + K64_PI) / (2.f * K64_PI) * 8.f);
  return 16 + (s < 0 ? 0 : s > 7 ? 7 : s);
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

static float mapbox[256][4];               // x0 z0 x1 z1 of the solid boxes, for the panel map
static int nmapbox;
static void col_box(k64_vec3_t lo, k64_vec3_t hi, u32 faces) {
  if (!col_pass()) return;
  if (hi.y - lo.y > 0.8f && lo.y < 1.5f && nmapbox < 256) {
    float *b = mapbox[nmapbox++];
    b[0] = lo.x; b[1] = lo.z; b[2] = hi.x; b[3] = hi.z;
  }
  if (faces & K64_GEO_PX) cquad(V(hi.x, lo.y, lo.z), V(hi.x, lo.y, hi.z), V(hi.x, hi.y, hi.z), V(hi.x, hi.y, lo.z), V(1, 0, 0));
  if (faces & K64_GEO_NX) cquad(V(lo.x, lo.y, lo.z), V(lo.x, lo.y, hi.z), V(lo.x, hi.y, hi.z), V(lo.x, hi.y, lo.z), V(-1, 0, 0));
  if (faces & K64_GEO_PZ) cquad(V(lo.x, lo.y, hi.z), V(hi.x, lo.y, hi.z), V(hi.x, hi.y, hi.z), V(lo.x, hi.y, hi.z), V(0, 0, 1));
  if (faces & K64_GEO_NZ) cquad(V(lo.x, lo.y, lo.z), V(hi.x, lo.y, lo.z), V(hi.x, hi.y, lo.z), V(lo.x, hi.y, lo.z), V(0, 0, -1));
  if (faces & K64_GEO_PY) cquad(V(lo.x, hi.y, lo.z), V(hi.x, hi.y, lo.z), V(hi.x, hi.y, hi.z), V(lo.x, hi.y, hi.z), V(0, 1, 0));
  if (faces & K64_GEO_NY) cquad(V(lo.x, lo.y, lo.z), V(hi.x, lo.y, lo.z), V(hi.x, lo.y, hi.z), V(lo.x, lo.y, hi.z), V(0, -1, 0));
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
// Solid box: drawn without its bottom, collides on its sides and top.
static void wbox(int m, k64_vec3_t lo, k64_vec3_t hi, float rep) {
  vis_box(m, lo, hi, K64_GEO_ALL & ~K64_GEO_NY, rep);
  col_box(lo, hi, K64_GEO_SIDES | K64_GEO_PY);
}
// Long wall split into pieces of 10 m or less (chunks, culling).
static void wall(int m, k64_vec3_t lo, k64_vec3_t hi, float rep) {
  bool along_x = hi.x - lo.x > hi.z - lo.z;
  float len = along_x ? hi.x - lo.x : hi.z - lo.z;
  int n = (int)(len / 10.f + 0.999f);
  for (int i = 0; i < n; i++) {
    k64_vec3_t a = lo, b = hi;
    if (along_x) { a.x = lo.x + len * (float)i / n; b.x = lo.x + len * (float)(i + 1) / n; }
    else { a.z = lo.z + len * (float)i / n; b.z = lo.z + len * (float)(i + 1) / n; }
    wbox(m, a, b, rep);
  }
}
// Horizontal quad x0..x1, z0..z1 at height y facing up, `rep` texture repeats per side.
static void floor_q(int m, float x0, float z0, float x1, float z1, float y, float rep) {
  if (!vis_pass((x0 + x1) * 0.5f, (z0 + z1) * 0.5f)) return;
  const float uv[4][2] = { { 0, rep }, { rep, rep }, { rep, 0 }, { 0, 0 } };
  quad(&geo[m], V(x0, y, z1), V(x1, y, z1), V(x1, y, z0), V(x0, y, z0), uv, V(0, 1, 0));
  grow(V(x0, y, z0));
  grow(V(x1, y, z1));
}
static void col_floor(float x0, float z0, float x1, float z1, float y) {
  if (col_pass()) cquad(V(x0, y, z0), V(x1, y, z0), V(x1, y, z1), V(x0, y, z1), V(0, 1, 0));
}
static void color(int m, u8 r, u8 g, u8 b) { k64_geo_color(&geo[m], r, g, b); }

// ---- map ---------------------------------------------------------------------------------------
// Yard x/z -40..40 (concrete walls N / S / W, chain-link fence E), warehouse x -30..0 z -36..-14.
static const float lamp_xz[][2] = { { -6, -6 }, { 18, -6 }, { -6, 20 }, { 18, 20 }, { 34, 0 }, { -36, -6 } };
#define NLAMP 6
static k64_vec3_t lamp_head[NLAMP];
static const float wlight_xz[][2] = { { -24, -30 }, { -15, -30 }, { -6, -30 }, { -24, -20 }, { -15, -20 }, { -6, -20 } };

// The two buildings stand on a slab 5 cm above the yard.
static bool on_slab(k64_vec3_t p) { return (p.x > -30.f && p.x < 0.f && p.z > -36.f && p.z < -14.f) || (p.x > 12.f && p.x < 34.f && p.z > 14.f && p.z < 32.f); }

// Crates and shipping containers are prop instances (props.h, near / far level), drawn one by
// one after the chunks; the map keeps only their collision boxes.
#define NCRATE 16
#define NCONT  10
#define NCONT_COL 4
static const u8 cont_rgb[NCONT_COL][3] = { { 190, 60, 50 }, { 50, 80, 160 }, { 60, 140, 70 }, { 210, 120, 40 } };
static k64_vec3_t crate_at[NCRATE];
static struct { k64_vec3_t pos; u8 along_x, col; } cont_at[NCONT];
static int ncrate, ncont;

static void build_map(void) {
  // Everything that makes up the yard, the warehouse and the offices is the baked world
  // (art/make_level.py -> level.glb -> k64 world). Built here at run time: the grass outside, the
  // skyline, the fence and the street lamps, plus the collision the level exports in level.h.
  for (int iz = 0; iz < 8; iz++)
    for (int ix = 0; ix < 8; ix++) {
      float x0 = -160.f + 40.f * ix, z0 = -160.f + 40.f * iz;
      if (x0 >= -40.f && x0 < 40.f && z0 >= -40.f && z0 < 40.f) continue;
      floor_q(M_GRASS, x0, z0, x0 + 40.f, z0 + 40.f, -0.02f, 10.f);
    }
  // skyline: dark blocks 90..150 m out (no collision)
  u32 save = rng;
  rng = 0xBEEF5u;
  for (int i = 0; i < 18; i++) {
    float a = (float)i / 18.f * 2.f * K64_PI + rnd() * 0.2f, d = 95.f + rnd() * 50.f;
    float x = k64_sinf(a) * d, z = k64_cosf(a) * d, w = 8.f + rnd() * 14.f, h = 10.f + rnd() * 30.f;
    u8 c = (u8)(120 + rnd() * 60);
    color(M_FACADE, c, (u8)(c + 4), (u8)(c + 12));
    vis_box(M_FACADE, V(x - w, 0.f, z - w * 0.6f), V(x + w, h, z + w * 0.6f), K64_GEO_ALL & ~K64_GEO_NY, 13.f);
  }
  rng = save;
  // chain-link fence on the east side
  for (int i = 0; i < 8; i++) {
    float z0 = -40.f + 10.f * i, z1 = z0 + 10.f;
    if (vis_pass(40.f, (z0 + z1) * 0.5f)) {
      const float uv[4][2] = { { 0, 1 }, { 3.3f, 1 }, { 3.3f, 0 }, { 0, 0 } };
      quad(&geo[M_FENCE], V(40, 0, z0), V(40, 0, z1), V(40, 3, z1), V(40, 3, z0), uv, V(-1, 0, 0));
      grow(V(40, 0, z0));
      grow(V(40, 3, z1));
    }
    if (col_pass()) {
      cquad(V(40, 0, z0), V(40, 0, z1), V(40, 3.5f, z1), V(40, 3.5f, z0), V(-1, 0, 0));
      cquad(V(40, 0, z0), V(40, 0, z1), V(40, 3.5f, z1), V(40, 3.5f, z0), V(1, 0, 0));
    }
  }
  color(M_SOLID, 90, 92, 96);
  for (int i = 0; i <= 20; i++) vis_box(M_SOLID, V(39.94f, 0, -40.06f + 4.f * i), V(40.06f, 3.1f, -39.94f + 4.f * i), K64_GEO_SIDES | K64_GEO_PY, 1.f);
  // street lamps: pole, arm, light pool on the ground
  color(M_SOLID, 70, 72, 76);
  for (int i = 0; i < NLAMP; i++) {
    float x = lamp_xz[i][0], z = lamp_xz[i][1];
    lamp_head[i] = V(x + 1.1f, 5.85f, z);
    if (vis_pass(x, z)) {
      k64_geo_cyl(&geo[M_SOLID], V(x, 0, z), 0.12f, 0.08f, 6.f, 6, 1.f, 1.f, false);
      k64_geo_box(&geo[M_SOLID], V(x, 5.9f, z - 0.06f), V(x + 1.3f, 6.f, z + 0.06f), 1.f, 1.f, K64_GEO_ALL);
      k64_geo_disc(&geo[M_POOL], V(x + 1.1f, 0.06f, z), 3.f, 12, true);
      grow(V(x - 2.f, 0.f, z - 3.f));
      grow(V(x + 4.2f, 6.f, z + 3.f));
    }
    col_box(V(x - 0.12f, 0, z - 0.12f), V(x + 0.12f, 6.f, z + 0.12f), K64_GEO_SIDES);
  }
  if (!col_pass()) return;
  for (u32 i = 0; i < K64_ARRAY_LEN(level_box); i++) {
    const float *b = level_box[i];
    col_box(V(b[0], b[1], b[2]), V(b[3], b[4], b[5]), (u32)b[6]);
  }
  for (u32 i = 0; i < K64_ARRAY_LEN(level_floor); i++) {
    const float *b = level_floor[i];
    col_floor(b[0], b[1], b[2], b[3], b[4]);
  }
  // the warehouse stairs are drawn as steps and collide as a ramp through their noses
  cquad(V(-1.7f, 0.f, -35.7f), V(-8.f, 4.2f, -35.7f), V(-8.f, 4.2f, -33.7f), V(-1.7f, 0.f, -33.7f), V(0.55f, 0.83f, 0));
  ctri(V(-1.7f, 0.f, -33.7f), V(-8.f, 0.f, -33.7f), V(-8.f, 4.2f, -33.7f));
  ctri(V(-1.7f, 0.f, -33.7f), V(-8.f, 4.2f, -33.7f), V(-8.f, 0.f, -33.7f));
  for (u32 i = 0; i < K64_ARRAY_LEN(level_crate) && ncrate < NCRATE; i++) crate_at[ncrate++] = V(level_crate[i][0], level_crate[i][2], level_crate[i][1]);
  for (u32 i = 0; i < K64_ARRAY_LEN(level_cont) && ncont < NCONT; i++) {
    const float *c = level_cont[i];
    cont_at[ncont].pos = V(c[0], c[2], c[1]);
    cont_at[ncont].along_x = (u8)c[3];
    cont_at[ncont++].col = (u8)c[4];
  }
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
  col_need = k64_colmesh_mem_size(cverts, cidx, (u16)ntri, 4.f);
}

// barrels: one drum (demos/common/props.h) drawn with a matrix each
static const float barrel_xz[NBARREL][2] = { { 2, -10 }, { 2.8f, -10.6f }, { -4, 10 }, { 6.2f, 27 }, { -22, -15.5f }, { 28, -4 } };
typedef struct { k64_vec3_t pos; int hits, by; bool alive; float fuse, respawn; } barrel_t;   // by: last shooter
static barrel_t barrel[NBARREL];
static u32 barrel_nq;   // quads of the detailed drum, then the plain one
static u32 crate_nq, cont_nq[4];

static void build_props(void) {
  static const u8 paint[3] = { 200, 50, 35 }, band[3] = { 230, 200, 60 };
  prop_barrel(&barrel_g, paint, band, &barrel_nq);
  for (int i = 0; i < NBARREL; i++) {
    barrel[i].pos = V(barrel_xz[i][0], on_slab(V(barrel_xz[i][0], 0, barrel_xz[i][1])) ? 0.05f : 0.f, barrel_xz[i][1]);
    barrel[i].alive = true;
    barrel[i].hits = 0;
    barrel[i].fuse = -1.f;
    barrel[i].by = -1;
  }
}

// ---- the baked level ---------------------------------------------------------------------------
// The vertex colours hold the light of the bake: a high sun and the sky outside, the fixtures
// inside. The hour reaches the outside by rewriting the palettes of its materials from a saved
// copy (16 colours each), so there is no lighting on the RSP and the bake still follows the
// day. Inside the lights stay on.
extern u8 levelw[], levelw_end[];
static k64_world_t world;
#define LEVEL_NMAT (K64_ARRAY_LEN(level_outdoor))
static u16 level_pal[LEVEL_NMAT][16];
static float tint_ref[3];
static u32 tint_last = ~0u;

static void level_load(void) {
  u32 size = (u32)(levelw_end - levelw + 1) & ~1u;
  void *blob = k64_memalign(16, size);
  K64_ASSERT(blob);
  k64_pi_read(blob, (u32)(uintptr_t)levelw, size);
  K64_ASSERT(k64_world_load(&world, blob));
  K64_ASSERT(world.hdr->nmats == LEVEL_NMAT);
  k64_model_matmode_t mode;
  k64_world_matmode_default(&mode);
  mode.om = K64_OM_1C_FOG_SHADE | K64_OM_ZBUF | K64_OM_PERSP_TEX | K64_OM_SAMPLE_BILINEAR;   // fog as the rest of the scene
  mode.cc_flat = K64_CC_FOG_SHADE;
  k64_world_set_matmode(&world, &mode);
  k64_world_set_base(&world, level_ground, K64_ARRAY_LEN(level_ground));   // flat ground: no Z read
  for (u32 i = 0; i < LEVEL_NMAT; i++)
    if (level_outdoor[i] && world.tex[i].tlut) __builtin_memcpy(level_pal[i], world.tex[i].tlut, sizeof level_pal[i]);
}

// k64_world_view rebuilds the sector translations around the eye: seams cannot open.
static void level_view(const k64_mat4_t *vp, k64_vec3_t eye) { k64_world_view(&world, vp, eye); }

static void level_tint(void) {
  float k[3];
  u32 key = 0;
  for (int c = 0; c < 3; c++) {
    k[c] = ((float)sky.amb[c] + (float)sky.key[c] * 0.7f) / tint_ref[c];
    k[c] = k[c] > 1.f ? 1.f : k[c] < 0.2f ? 0.2f : k[c];
    key = key << 8 | (u32)(k[c] * 200.f);
  }
  if (key == tint_last) return;
  tint_last = key;
  for (u32 i = 0; i < LEVEL_NMAT; i++) {
    if (!level_outdoor[i] || !world.tex[i].tlut) continue;
    u16 *d = (u16 *)world.tex[i].tlut;
    for (int j = 0; j < 16; j++) {
      u32 s = level_pal[i][j];
      u32 r = (u32)((float)(s >> 11 & 31) * k[0] + 0.5f), g = (u32)((float)(s >> 6 & 31) * k[1] + 0.5f), b = (u32)((float)(s >> 1 & 31) * k[2] + 0.5f);
      d[j] = (u16)(r << 11 | g << 6 | b << 1 | (s & 1));
    }
    k64_dcache_writeback(d, 32);
  }
}

// ---- particles, decals, tracers ----------------------------------------------------------------
static k64_part_t part_buf[NPART];
static k64_part_pool_t parts;            // k64/fx/part.h: sparks (ballistic), smoke (drag, rise, grow)
static void part_add(k64_vec3_t p, k64_vec3_t v, float life, float size, u32 rgb, u8 sprite) {
  k64_part_add(&parts, p, v, life, size, rgb, sprite, (rgb >> 24) > 0xC0 ? K64_PART_LIT : 0);
}
static void part_update(float dt) { k64_part_update(&parts, dt); }
static void sparks(k64_vec3_t p, k64_vec3_t n, int count) {
  for (int i = 0; i < count; i++)
    part_add(p, add(mul(n, 2.f + rnd() * 2.f), V(rnds() * 2.f, rnd() * 2.f, rnds() * 2.f)), 0.25f + rnd() * 0.2f, 0.05f,
             0xFFD080FF, K64_GLOW_STAR);
  part_add(add(p, mul(n, 0.05f)), mul(n, 0.4f), 0.6f, 0.12f, 0x9A9690FF, K64_GLOW_SOFT);
}

static void decal_add(k64_vec3_t p, k64_vec3_t n, float size, u32 rgba) {
  k64_decal_add(&decals, p, n, absf(n.y) < 0.9f ? V(0, 1, 0) : V(1, 0, 0), size, size, rgba);
}

// ---- impacts: what a bullet does depends on what it hit --------------------------------------
enum { SF_CONCRETE, SF_METAL, SF_WOOD, SF_DIRT, SF_GLASS };   // classes baked into level.h

// Surface class at a hit point: the level's floors, then the face of the box the point lies on.
static int surf_at(k64_vec3_t p, k64_vec3_t n) {
  if (n.y > 0.7f)
    for (u32 i = 0; i < K64_ARRAY_LEN(level_floor); i++) {
      const float *b = level_floor[i];
      if (absf(p.y - b[4]) < 0.05f && p.x >= b[0] && p.x <= b[2] && p.z >= b[1] && p.z <= b[3]) return (int)b[5];
    }
  float ax = absf(n.x), ay = absf(n.y), az = absf(n.z);
  int face = ax >= ay && ax >= az ? (n.x > 0.f ? 0 : 1) : ay >= az ? (n.y > 0.f ? 2 : 3) : (n.z > 0.f ? 4 : 5);
  const float e = 0.03f;
  for (u32 i = 0; i < K64_ARRAY_LEN(level_box); i++) {
    const float *b = level_box[i];
    if (p.x >= b[0] - e && p.x <= b[3] + e && p.y >= b[1] - e && p.y <= b[4] + e && p.z >= b[2] - e && p.z <= b[5] + e)
      return level_box_surf[i][face];
  }
  return p.y < 0.05f ? SF_DIRT : SF_METAL;   // fence, posts and stairs are steel; the rest is ground
}

// `count` chips thrown off the surface; they fall (K64_GLOW_STAR particles are ballistic).
static void chips(k64_vec3_t p, k64_vec3_t n, int count, float speed, float size, u32 rgb) {
  for (int i = 0; i < count; i++)
    part_add(p, add(mul(n, speed * (0.6f + rnd())), V(rnds() * speed * 0.6f, rnd() * speed * 0.7f, rnds() * speed * 0.6f)),
             0.3f + rnd() * 0.25f, size, rgb, K64_GLOW_STAR);
}

// Debris, dust and bullet hole for a wall hit. A shotgun's pellets land together, so each of them
// (pellets > 1) leaves only a fraction of the debris of a single round.
static void impact(k64_vec3_t p, k64_vec3_t n, int pellets) {
  int s = surf_at(p, n), k = pellets > 1 ? 1 : 3;
  k64_vec3_t q = add(p, mul(n, 0.05f));
  switch (s) {
    case SF_METAL:
      sparks(p, n, k + 2);
      decal_add(p, n, 0.05f, 0x24242AC8u);
      break;
    case SF_WOOD:
      chips(q, n, k, 2.2f, 0.035f, 0xB08848FF);
      part_add(q, mul(n, 0.5f), 0.4f, 0.10f, 0x786044FF, K64_GLOW_SOFT);
      decal_add(p, n, 0.06f, 0x1E140CD0u);
      break;
    case SF_DIRT:
      chips(q, n, k, 2.6f, 0.04f, 0x584C3CFF);
      part_add(q, mul(n, 0.9f), 0.8f, 0.20f, 0x6C6250FF, K64_GLOW_SOFT);
      decal_add(p, n, 0.09f, 0x1A1610A8u);
      break;
    case SF_GLASS:
      chips(q, n, k * 2, 3.0f, 0.03f, 0xD8ECF8FF);
      decal_add(p, n, 0.12f, 0xD0DCE880u);
      break;
    default:
      chips(q, n, k, 2.0f, 0.03f, 0xB4AC9CFF);
      part_add(q, mul(n, 0.7f), 0.7f, 0.15f, 0xA09A8CFF, K64_GLOW_SOFT);
      if (pellets == 1) part_add(q, add(mul(n, 0.3f), V(rnds() * 0.3f, 0.2f, rnds() * 0.3f)), 1.0f, 0.10f, 0x8C8678FF, K64_GLOW_SOFT);
      decal_add(p, n, 0.07f, 0x2A2620D0u);
      break;
  }
}

static void blood(k64_vec3_t p, k64_vec3_t dir, bool head) {
  k64_vec3_t back = mul(dir, -1.f);
  chips(p, back, head ? 5 : 2, 1.2f, 0.04f, 0x8C1008FF);
  part_add(p, mul(dir, 1.1f), 0.3f, head ? 0.16f : 0.10f, 0x701410FF, K64_GLOW_SOFT);   // through and out
  part_add(p, mul(back, 0.6f), 0.35f, head ? 0.20f : 0.12f, 0x8A1810FF, K64_GLOW_SOFT);
}

typedef struct { k64_vec3_t a, b; float age; } tracer_t;
static tracer_t tracer[NTRACER];
static u32 tracer_next;
static void tracer_add(k64_vec3_t a, k64_vec3_t b) {
  tracer_t *t = &tracer[tracer_next++ % NTRACER];
  t->a = a; t->b = b; t->age = 0.f;
}

// ---- soldiers ----------------------------------------------------------------------------------
enum { C_IDLE, C_WALK, C_RUN, C_AIM, C_AIMWALK, C_HIT, C_DIE, C_COUNT };
static const char *const clip_names[C_COUNT] = { "idle", "walk", "run", "aim", "aimwalk", "hit", "die" };
static int clip_id[C_COUNT];
static u32 clip_nf[C_COUNT];
static float upm;                          // soldier model units per metre
enum { S_PATROL, S_COMBAT, S_SEARCH, S_HIT, S_DIE };
static const float routes[5][4][2] = {
  { { 6, -20 }, { 30, -20 }, { 30, 4 }, { 6, 4 } },
  { { -10, 4 }, { -30, 4 }, { -30, 30 }, { -10, 30 } },
  { { -26, -17 }, { -4, -17 }, { -4, -28 }, { -26, -28 } },
  { { 9, 34 }, { 37, 34 }, { 37, 23.2f }, { 9, 23.2f } },       // through the office corridor
  { { -34, -8 }, { -8, -8 }, { -8, 0 }, { -34, 0 } },
};
static const int route_of[NENEMY] = { 0, 0, 1, 2, 3, 4 };

typedef struct {
  k64_model_t m;
  k64_mat4_t world;
  k64_vec3_t pos, seen, muzzle;
  float yaw, hp, t, fire_t, lost_t, flash_t, respawn_t;
  int wp, state, burst;
  int clip, pclip;
  float frame, pframe, blend;
  bool drawn, on;                          // on: in play (deathmatch bots / horde waves)
  int target, kills, deaths;               // combatant id it fights (-1 none)
  k64_colmesh_mover_t mv;                  // deathmatch / horde: walks the collision mesh
  k64_vec3_t detour;
  float stuck_t, detour_t;
  u8 lod[4];                  // level of detail per view (char_lod)
} enemy_t;
static const k64_lod_t char_lod = { 4, { 70.f, 50.f, 37.f }, 0.15f, 1.f };   // soldiers / hero: radius in px, LOD 3 = welded ~150 tris
static enemy_t enemy[NENEMY];

static void enemy_spawn(enemy_t *e, int k, int wp) {
  const float (*r)[2] = routes[route_of[k]];
  e->wp = (wp + 1) & 3;
  e->pos = V(r[wp][0], 0.f, r[wp][1]);
  if (on_slab(e->pos)) e->pos.y = 0.05f;
  e->yaw = yaw_to(e->pos, V(r[e->wp][0], 0, r[e->wp][1]));
  e->hp = 100.f;
  e->state = S_PATROL;
  e->clip = e->pclip = C_WALK;
  e->frame = rnd() * 30.f;
  e->blend = 1.f;
  e->burst = 0;
  e->fire_t = 1.f;
  e->flash_t = 0.f;
  e->target = -1;
  e->on = true;
  e->stuck_t = e->detour_t = 0.f;
  k64_colmesh_mover_init(&e->mv, e->pos, 0.35f, 1.75f);
}
static void enemy_place(enemy_t *e, k64_vec3_t p) {
  if (on_slab(p)) p.y = 0.05f;
  e->pos = p;
  k64_colmesh_mover_init(&e->mv, p, 0.35f, 1.75f);
}
static void set_clip(enemy_t *e, int c) {
  if (e->clip == c) return;
  e->pclip = e->clip; e->pframe = e->frame;
  e->clip = c; e->frame = 0.f; e->blend = 0.f;
}
static void enemy_pose(enemy_t *e) {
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
  // muzzle: down the right forearm's y axis
  const k64_mat4_t *j = k64_model_joint(&e->m, 6);
  k64_vec3_t ay = k64_vec3_normalize(V(j->m[1][0], j->m[1][1], j->m[1][2]));
  k64_vec3_t lp = add(V(j->m[3][0], j->m[3][1], j->m[3][2]), mul(ay, -0.88f * upm));
  e->muzzle = xform(&e->world, lp);
}

// Hit spheres: head, then four along the body. Ray o + d t (d unit); returns 0 miss, 1 body, 2 head.
static bool ray_sphere(k64_vec3_t o, k64_vec3_t d, k64_vec3_t c, float r, float *t) {
  k64_vec3_t oc = sub(o, c);
  float b = dot(oc, d), cc = dot(oc, oc) - r * r, disc = b * b - cc;
  if (disc < 0.f) return false;
  float s = k64_sqrtf(disc), t0 = -b - s;
  if (t0 < 0.f) t0 = -b + s;
  if (t0 < 0.f) return false;
  *t = t0;
  return true;
}
static int body_hit(k64_vec3_t feet, k64_vec3_t o, k64_vec3_t d, float *t) {
  static const float hy[4] = { 0.45f, 0.75f, 1.05f, 1.3f };
  int got = 0;
  float best = 1e9f, tt;
  if (ray_sphere(o, d, add(feet, V(0, 1.62f, 0)), 0.14f, &tt)) { best = tt; got = 2; }
  for (int i = 0; i < 4; i++)
    if (ray_sphere(o, d, add(feet, V(0, hy[i], 0)), 0.28f, &tt) && tt < best) { best = tt; got = 1; }
  *t = best;
  return got;
}

// ---- players -----------------------------------------------------------------------------------
// Up to four local players, each with a split-screen view (k64/split.h), a pad (the autopilot
// plays while the pad is missing or idle) and a soldier body that the other players see.
// Combatant ids: 0..NPLAY-1 the players, ENT(k) soldier k (patrol / horde enemy or deathmatch bot).
#define NPLAY    4
#define ENT(k)   (NPLAY + (k))
#define NCOMBAT  (NPLAY + NENEMY)
#define DM_FRAGS 10
// First-person weapon, per view: [0] / [1] the primary (ping-pong: a new choice loads into the copy
// the RSP is not drawing), [2] the pistol. Own copies: k64_model_load relocates in place and
// prepare writes per-copy buffers.
static k64_model_t gunm[NPLAY][3];
static u8 *gunbuf[NPLAY][3];
static int gunw[NPLAY][3] = { { -1, -1, -1 }, { -1, -1, -1 }, { -1, -1, -1 }, { -1, -1, -1 } };

static void gun_load(int p, int i, int w) {
  if (gunw[p][i] == w) return;
  u32 n = (u32)(gun_blob[w][1] - gun_blob[w][0]);
  __builtin_memcpy(gunbuf[p][i], gun_blob[w][0], n);
  k64_dcache_writeback(gunbuf[p][i], n);
  K64_ASSERT(k64_model_load(&gunm[p][i], gunbuf[p][i]));
  k64_model_matmode_t md;                       // no Z: the blob is in painter's order (--painter)
  k64_model_matmode_default(&md);
  md.om &= ~K64_OM_ZBUF;
  md.om_mip &= ~K64_OM_ZBUF;
  md.tri_flags &= ~(u32)K64_TRI_Z;
  k64_model_set_matmode(&gunm[p][i], &md);
  k64_model_pose(&gunm[p][i], 0.f);             // static: the one identity joint
  gunw[p][i] = w;
}
static const k64_vec3_t spawn = { 0.f, 0.f, 36.f };
static const float spawn_xz[][2] = { { 0, 36 }, { 30, -20 }, { -30, 30 }, { 37, 10 }, { -10, 4 }, { 8, 34 }, { -34, -8 }, { -4, -28 } };
#define NSPAWN ((int)K64_ARRAY_LEN(spawn_xz))
static const u32 pcolor[NPLAY] = { 0x4C8CFFFF, 0xFF5048FF, 0x50E060FF, 0xFFD840FF };

typedef struct {
  k64_colmesh_mover_t mv;
  k64_cam_fps_t cam;
  k64_view_t view;
  k64_mat4_t vmx, viewproj;
  enemy_t body;                     // seen by the other players: model, clips, muzzle
  float vy, hp, hurt_t, dead_t, speed;
  bool ground, autopilot;
  int mag[2], reserve[2], kills, deaths, ap_wp;
  int prim, slot, gcopy;            // primary weapon, slot in hand (0 primary, 1 pistol), primary's model copy
  float reload_t, fire_cd, bloom, kick, ads_k, hitmark_t, dmg_flash, flash_t, step_acc, switch_t, flash_k;
} player_t;
static int pweap(const player_t *q) { return q->slot ? GUN_PISTOL : q->prim; }
static player_t pl[NPLAY];
static float shot_noise_t = 10.f;
static const float ap_route[][2] = { { 0, 30 }, { 0, 4 }, { 16, -8 }, { -15, -8 }, { -15, -24 }, { -15, -8 }, { 0, 4 } };
#define NAP ((int)K64_ARRAY_LEN(ap_route))
static float lamp_k;

// game setup (START menu)
enum { G_SOLO, G_DM, G_HORDE, G_COUNT };
static const char *const gmode_names[G_COUNT] = { "SOLO PATROL", "DEATHMATCH", "HORDE" };
static int gmode = G_SOLO, nplay = 1, nbots = 3, wave, wave_left, winner = -1;
static bool panel_scores, pilot_all = true;
static float wave_t, over_t;
static float enemy_dmg = 1.f;                     // campaign difficulty
static int frag_limit = DM_FRAGS;                 // deathmatch: frags to win (multiplayer page)
static void match_over(void);                     // front end (below): a played game ended
static void mission_check(void);
enum { PLAY_ATTRACT, PLAY_MISSION, PLAY_MATCH };
static int play_kind;                             // what the game behind the front end is
static k64_split_mode_t layout = K64_SPLIT_1;
static k64_split_rect_t view_rect[NPLAY], panel_rect;
static bool has_panel;

// ---- audio -------------------------------------------------------------------------------------
static s16 shot_s[SHOT_N + 1] K64_ALIGN(16), step_s[STEP_N + 1] K64_ALIGN(16), click_s[CLICK_N + 1] K64_ALIGN(16),
    boom_s[BOOM_N + 1] K64_ALIGN(16), noise_s[NOISE_N + 1] K64_ALIGN(16), blip_s[BLIP_N + 1] K64_ALIGN(16),
    hurt_s[HURT_N + 1] K64_ALIGN(16);
static k64_mixer_t mixer;
static k64_mixrec_t recs[MAXREC] K64_ALIGN(16);
static s16 test_buf[FRAMES * 2] K64_ALIGN(16);
enum { V_SHOT0, V_SHOT1, V_ESHOT0, V_ESHOT1, V_STEP, V_CLICK, V_BOOM, V_WIND, V_RAIN, V_BLIP, V_HURT };
static u32 shot_alt, eshot_alt;

static void make_sounds(void) {
  float lp = 0.f, lp2 = 0.f;
  for (int i = 0; i < SHOT_N; i++) {       // gun: crack of bright noise, a low thump, a noisy tail
    float u = (float)i / SHOT_N;
    lp += (rnds() - lp) * 0.6f;
    lp2 += (rnds() - lp2) * 0.08f;
    float crack = lp * k64_exp2f(-(float)i * 0.006f), tail = lp2 * 3.f * (1.f - u) * (1.f - u);
    float thump = k64_sinf((float)i * 0.045f) * k64_exp2f(-(float)i * 0.0025f);
    shot_s[i] = (s16)clampf((crack * 1.4f + tail + thump * 0.8f) * 24000.f, -30000.f, 30000.f);
  }
  lp = 0.f;
  for (int i = 0; i < STEP_N; i++) {       // footstep: soft filtered tick
    lp += (rnds() - lp) * 0.15f;
    step_s[i] = (s16)clampf(lp * k64_exp2f(-(float)i * 0.006f) * 40000.f, -30000.f, 30000.f);
  }
  for (int i = 0; i < CLICK_N; i++) click_s[i] = (s16)((i & 8 ? 9000.f : -9000.f) * (1.f - (float)i / CLICK_N));
  lp = lp2 = 0.f;
  for (int i = 0; i < BOOM_N; i++) {       // explosion: rumble plus a decaying body
    float u = (float)i / BOOM_N;
    lp += (rnds() - lp) * 0.05f;
    lp2 += (rnds() - lp2) * 0.4f;
    float env = (1.f - u) * (1.f - u);
    float thump = k64_sinf((float)i * 0.012f) * k64_exp2f(-(float)i * 0.0006f);
    boom_s[i] = (s16)clampf((lp * 5.f * env + lp2 * env * env * k64_exp2f(-(float)i * 0.001f) + thump) * 22000.f, -30000.f, 30000.f);
  }
  lp = 0.f;
  for (int i = 0; i < NOISE_N; i++) {
    lp += (rnds() - lp) * 0.3f;
    noise_s[i] = (s16)clampf(lp * 42000.f, -30000.f, 30000.f);
  }
  noise_s[NOISE_N] = noise_s[0];
  for (int i = 0; i < BLIP_N; i++)         // hit marker: 1800 Hz blip
    blip_s[i] = (s16)(k64_sinf((float)i * 2.f * K64_PI * 1800.f / RATE) * 9000.f * (1.f - (float)i / BLIP_N));
  lp = 0.f;
  for (int i = 0; i < HURT_N; i++) {       // hurt: low grunt of filtered noise and a falling tone
    float u = (float)i / HURT_N;
    lp += (rnds() - lp) * 0.1f;
    float tone = k64_sinf((float)i * 2.f * K64_PI * (180.f - 80.f * u) / RATE);
    hurt_s[i] = (s16)clampf((tone * 0.6f + lp * 1.5f) * (1.f - u) * 16000.f, -30000.f, 30000.f);
  }
  shot_s[SHOT_N] = step_s[STEP_N] = click_s[CLICK_N] = boom_s[BOOM_N] = blip_s[BLIP_N] = hurt_s[HURT_N] = 0;
  k64_dcache_writeback(shot_s, sizeof shot_s);
  k64_dcache_writeback(step_s, sizeof step_s);
  k64_dcache_writeback(click_s, sizeof click_s);
  k64_dcache_writeback(boom_s, sizeof boom_s);
  k64_dcache_writeback(noise_s, sizeof noise_s);
  k64_dcache_writeback(blip_s, sizeof blip_s);
  k64_dcache_writeback(hurt_s, sizeof hurt_s);
}
static void audio_start(void) {
  k64_voice_play(&mixer.v[V_WIND], noise_s, NOISE_N, 0, 0x8000, 0, 0);
  k64_voice_play(&mixer.v[V_RAIN], noise_s, NOISE_N, 0, 0x18000, 0, 0);
}
static void play(int v, const s16 *s, u32 n, u32 step, float vl, float vr) {
  k64_voice_play(&mixer.v[v], s, n, K64_NO_LOOP, step, (s16)clampf(vl, 0.f, 30000.f), (s16)clampf(vr, 0.f, 30000.f));
}
// a sound at p heard from the eye: distance falloff and pan
static k64_vec3_t ear_eye, ear_right;
static void play_at(int v, const s16 *s, u32 n, u32 step, float vol, k64_vec3_t p) {
  k64_vec3_t d = sub(p, ear_eye);
  float dist = k64_sqrtf(dot(d, d) + 1e-4f), pan = clampf(dot(d, ear_right) / dist, -1.f, 1.f);
  float k = vol / (1.f + dist / 8.f);
  play(v, s, n, step, k * (1.f - pan * 0.7f), k * (1.f + pan * 0.7f));
}

// ---- gameplay ----------------------------------------------------------------------------------
static k64_vec3_t player_eye(int p) { return add(pl[p].mv.pos, V(0, 1.6f, 0)); }

static bool los(k64_vec3_t a, k64_vec3_t b) {
  k64_col_hit_t h;
  return !k64_colmesh_ray(&mesh, a, b, &h) && !k64_colmesh_ray(&mesh, b, a, &h);
}

// Combatants: players fight the soldiers, in deathmatch everyone fights everyone.
static bool hostile(int a, int b) { return a != b && (gmode == G_DM || (a < NPLAY) != (b < NPLAY)); }
static bool ent_alive(int id) {
  if (id < NPLAY) return id < nplay && pl[id].dead_t <= 0.f;
  const enemy_t *e = &enemy[id - NPLAY];
  return e->on && e->state != S_DIE;
}
static k64_vec3_t ent_pos(int id) { return id < NPLAY ? pl[id].mv.pos : enemy[id - NPLAY].pos; }
static k64_vec3_t ent_eye(int id) { return add(ent_pos(id), V(0, id < NPLAY ? 1.6f : 1.5f, 0)); }
static float ent_speed(int id) { return id < NPLAY ? pl[id].speed : enemy[id - NPLAY].state == S_COMBAT ? 0.f : 1.4f; }
static const char *ent_name(int id) {
  static const char *const n[NCOMBAT] = { "P1", "P2", "P3", "P4", "BOT1", "BOT2", "BOT3", "BOT4", "BOT5", "BOT6" };
  return n[id];
}
static int *ent_kills(int id) { return id < NPLAY ? &pl[id].kills : &enemy[id - NPLAY].kills; }
static void credit(int by, int victim) {
  if (by < 0 || by == victim) return;
  (*ent_kills(by))++;
  if (gmode == G_DM && winner < 0 && *ent_kills(by) >= frag_limit) { winner = by; over_t = 6.f; }
}

// Spawn point furthest from every live hostile of `id` (random among the two best).
static k64_vec3_t far_spawn(int id) {
  int best = 0, second = 0;
  float bd = -1.f, sd = -1.f;
  for (int s = 0; s < NSPAWN; s++) {
    k64_vec3_t p = V(spawn_xz[s][0], 0, spawn_xz[s][1]);
    float m = 1e9f;
    for (int o = 0; o < NCOMBAT; o++)
      if (o != id && ent_alive(o) && (hostile(id, o) || o < NPLAY)) { float d = hdist(p, ent_pos(o)); if (d < m) m = d; }
    if (m > bd) { second = best; sd = bd; best = s; bd = m; }
    else if (m > sd) { second = s; sd = m; }
  }
  int s = rnd() < 0.5f ? best : second;
  k64_vec3_t p = V(spawn_xz[s][0], 0, spawn_xz[s][1]);
  if (on_slab(p)) p.y = 0.05f;
  return p;
}

static void player_spawn(int p, k64_vec3_t at) {
  player_t *q = &pl[p];
  k64_colmesh_mover_init(&q->mv, at, 0.35f, 1.75f);
  q->cam.yaw = gmode == G_SOLO && p == 0 ? 0.f : yaw_to(at, V(0, 0, 0));
  q->cam.pitch = 0.f;
  q->hp = 100.f; q->vy = 0.f; q->ap_wp = 0; q->dead_t = 0.f;
  q->mag[0] = wstat[q->prim].mag; q->reserve[0] = wstat[q->prim].reserve;
  q->mag[1] = wstat[GUN_PISTOL].mag; q->reserve[1] = wstat[GUN_PISTOL].reserve;
  q->slot = 0; q->switch_t = 0.f;
  q->reload_t = 0.f; q->hurt_t = 10.f;
  set_clip(&q->body, C_AIM);
}

static void player_damage(int p, float d, int by) {
  player_t *q = &pl[p];
  if (q->dead_t > 0.f) return;
  if (by >= NPLAY) d *= enemy_dmg;
  q->hp -= d;
  q->hurt_t = 0.f;
  q->dmg_flash = sat(q->dmg_flash + d / 40.f);
  if (p == 0) play(V_HURT, hurt_s, HURT_N, 0x10000, 9000.f, 9000.f);
  if (q->hp <= 0.f) {
    q->hp = 0.f;
    q->dead_t = gmode == G_HORDE ? 1e9f : 3.f;   // horde: back when the wave is cleared
    q->deaths++;
    credit(by, p);
    set_clip(&q->body, C_DIE);
  }
}

static void enemy_damage(enemy_t *e, float d, int by) {
  if (!e->on || e->state == S_DIE) return;
  e->hp -= d;
  if (e->hp <= 0.f) {
    e->state = S_DIE;
    set_clip(e, C_DIE);
    e->respawn_t = gmode == G_DM ? 4.f : 8.f;
    e->deaths++;
    credit(by, ENT((int)(e - enemy)));
  } else {
    e->state = S_HIT;
    e->t = 0.4f;
    if (by >= 0) { e->seen = ent_pos(by); e->target = by; }
    set_clip(e, C_HIT);
  }
}
static void ent_damage(int id, float d, int by) {
  if (id < NPLAY) player_damage(id, d, by);
  else enemy_damage(&enemy[id - NPLAY], d, by);
}

static void explode(int i) {
  barrel_t *b = &barrel[i];
  b->alive = false;
  b->respawn = 25.f;
  k64_vec3_t c = add(b->pos, V(0, 0.5f, 0));
  for (int k = 0; k < 18; k++)
    part_add(c, V(rnds() * 7.f, 3.f + rnd() * 6.f, rnds() * 7.f), 0.6f + rnd() * 0.5f, 0.09f, 0xFFB050FF, K64_GLOW_STAR);
  for (int k = 0; k < 6; k++)
    part_add(add(c, V(rnds(), rnd(), rnds())), V(rnds() * 2.f, 2.f + rnd() * 2.f, rnds() * 2.f), 0.5f + rnd() * 0.3f, 0.9f,
             0xFF8030FF, K64_GLOW_SOFT);
  for (int k = 0; k < 8; k++)
    part_add(add(c, V(rnds(), rnd() * 2.f, rnds())), V(rnds(), 1.5f + rnd() * 1.5f, rnds()), 2.2f + rnd(), 1.2f, 0x3A3836FF,
             K64_GLOW_SOFT);
  play_at(V_BOOM, boom_s, BOOM_N, 0x10000, 30000.f, c);
  for (int k = 0; k < NENEMY; k++) {
    float d = hdist(enemy[k].pos, b->pos);
    if (d < 5.f) enemy_damage(&enemy[k], 150.f * (1.f - d / 5.f), b->by);
  }
  for (int p = 0; p < nplay; p++) {
    float d = hdist(pl[p].mv.pos, b->pos);
    if (d < 5.f) player_damage(p, 80.f * (1.f - d / 5.f), b->by);
  }
  for (int k = 0; k < NBARREL; k++)
    if (barrel[k].alive && barrel[k].fuse < 0.f && hdist(barrel[k].pos, b->pos) < 5.f) {
      barrel[k].fuse = 0.15f;
      barrel[k].by = b->by;
    }
}

// Player p's hitscan from the eye along `dir`: soldiers, hostile players, barrels, walls.
static void player_shoot(int p, k64_vec3_t eye, k64_vec3_t dir, k64_vec3_t muzzle_w, const wstat_t *ws) {
  const float range = ws->range;
  k64_col_hit_t h;
  float tw = range;
  bool wall = k64_colmesh_ray(&mesh, eye, add(eye, mul(dir, range)), &h);
  if (wall) tw = h.t * range;
  int best = -1, part_ = 0, bar = -1;
  float tb = tw, t;
  for (int id = 0; id < NCOMBAT; id++) {
    if (!hostile(p, id) || !ent_alive(id)) continue;
    int got = body_hit(ent_pos(id), eye, dir, &t);
    if (got && t < tb) { tb = t; best = id; part_ = got; }
  }
  for (int k = 0; k < NBARREL; k++)
    if (barrel[k].alive && ray_sphere(eye, dir, add(barrel[k].pos, V(0, 0.45f, 0)), 0.38f, &t) && t < tb) {
      tb = t; bar = k; best = -1;
    }
  k64_vec3_t hit = add(eye, mul(dir, tb));
  tracer_add(muzzle_w, hit);
  if (bar >= 0) {
    sparks(hit, mul(dir, -1.f), 3);
    barrel[bar].by = p;
    if (++barrel[bar].hits >= 2 && barrel[bar].fuse < 0.f) barrel[bar].fuse = 0.01f;
    pl[p].hitmark_t = 0.2f;
  } else if (best >= 0) {
    ent_damage(best, part_ == 2 ? ws->head : ws->dmg, p);
    blood(hit, dir, part_ == 2);
    pl[p].hitmark_t = 0.2f;
    play(V_BLIP, blip_s, BLIP_N, 0x10000, 5000.f, 5000.f);
  } else if (wall) {
    impact(hit, h.normal, ws->pellets);
  }
}

// Nearest live hostile of `self` within `range` (the current target counts as nearer).
static int nearest_hostile(int self, k64_vec3_t from, float range, int keep) {
  int tgt = -1;
  float best = range;
  for (int id = 0; id < NCOMBAT; id++) {
    if (!hostile(self, id) || !ent_alive(id)) continue;
    float d = hdist(from, ent_pos(id)) * (id == keep ? 0.7f : 1.f);
    if (d < best) { best = d; tgt = id; }
  }
  return tgt;
}

static void enemy_spawn_far(enemy_t *e, int k) {
  enemy_spawn(e, k, 0);
  enemy_place(e, far_spawn(ENT(k)));
  e->yaw = yaw_to(e->pos, V(0, 0, 0));
}

static void enemy_update(enemy_t *e, int k, float dt) {
  const float (*r)[2] = routes[route_of[k]];
  e->frame += dt * 30.f;
  e->pframe += dt * 30.f;
  e->blend = sat(e->blend + dt / 0.2f);
  e->flash_t -= dt;
  int self = ENT(k);
  int tgt = e->state == S_DIE ? -1 : nearest_hostile(self, e->pos, 1e9f, e->target);
  if (tgt >= 0) e->target = tgt;
  k64_vec3_t head = add(e->pos, V(0, 1.5f, 0));
  k64_vec3_t tpos = tgt >= 0 ? ent_pos(tgt) : e->pos, teye = tgt >= 0 ? ent_eye(tgt) : head;
  k64_vec3_t d = sub(teye, head);
  float dist = k64_sqrtf(dot(d, d));
  bool sees = false;
  if (tgt >= 0 && dist < 30.f) {
    float a = absf(wrap_pi(yaw_to(e->pos, tpos) - e->yaw));
    bool cone = a < K64_PI / 3.f || e->state == S_COMBAT || (shot_noise_t < 0.3f && dist < 15.f);
    sees = cone && los(head, teye);
  }
  float speed = 0.f;
  k64_vec3_t goal = V(r[e->wp][0], e->pos.y, r[e->wp][1]);
  switch (e->state) {
  case S_PATROL:
    if (sees) { e->state = S_COMBAT; e->fire_t = 0.6f + rnd() * 0.5f; e->burst = 0; break; }
    if (gmode == G_HORDE && tgt >= 0) { e->state = S_SEARCH; e->seen = tpos; e->t = 6.f; break; }   // the horde hunts
    speed = 1.4f;
    set_clip(e, C_WALK);
    break;
  case S_COMBAT:
    if (sees) { e->seen = tpos; e->lost_t = 0.f; }
    else if ((e->lost_t += dt) > 1.f) { e->state = S_SEARCH; e->t = 4.f; break; }
    if (dist > 14.f) { speed = 1.4f; set_clip(e, C_AIMWALK); }
    else set_clip(e, C_AIM);
    e->fire_t -= dt;
    if (sees && e->fire_t <= 0.f) {
      if (e->burst < 3) {
        e->burst++;
        e->fire_t = 0.12f;
        e->flash_t = 0.06f;
        float chance = clampf(0.6f - 0.012f * dist - (ent_speed(tgt) > 0.5f ? 0.15f : 0.f) + 0.02f * (float)wave, 0.05f, 0.9f);
        bool hit = rnd() < chance;
        k64_vec3_t to = add(teye, hit ? V(0, -0.3f, 0) : V(rnds() * 0.8f, rnds() * 0.6f, rnds() * 0.8f));
        tracer_add(e->muzzle, to);
        play_at(V_ESHOT0 + (int)(eshot_alt++ & 1), shot_s, SHOT_N, 0xE000, 20000.f, e->muzzle);
        if (hit) ent_damage(tgt, 8.f, self);
      } else { e->burst = 0; e->fire_t = 1.f + rnd() * 0.5f; }
    }
    break;
  case S_SEARCH:
    if (sees) { e->state = S_COMBAT; break; }
    if (gmode == G_HORDE && tgt >= 0) { e->seen = tpos; e->t = 6.f; }
    if (hdist(e->pos, e->seen) > 1.f) { goal = e->seen; speed = gmode == G_HORDE ? 2.2f : 1.4f; set_clip(e, C_AIMWALK); }
    else set_clip(e, C_AIM);
    if ((e->t -= dt) <= 0.f) e->state = S_PATROL;
    break;
  case S_HIT:
    if ((e->t -= dt) <= 0.f) { e->state = S_COMBAT; e->lost_t = 0.f; set_clip(e, C_AIM); }
    break;
  case S_DIE:
    e->respawn_t -= dt;
    if (gmode == G_SOLO) {
      if (e->respawn_t <= 0.f && !e->drawn && hdist(e->pos, pl[0].mv.pos) > 12.f) enemy_spawn(e, k, (e->wp + 2) & 3);
    } else if (e->respawn_t <= 0.f) {
      if (gmode == G_DM) { if (!e->drawn) enemy_spawn_far(e, k); }
      else e->on = false;                          // horde: the body goes, the wave decides
    }
    break;
  }
  // a stuck walker (mesh modes) takes a detour to a random route point for a while
  if (e->detour_t > 0.f) { e->detour_t -= dt; goal = e->detour; if (speed <= 0.f) speed = 1.4f; }
  // face: the target in combat, else where it walks
  float want = e->yaw;
  if (e->state == S_COMBAT || e->state == S_HIT) want = yaw_to(e->pos, e->state == S_COMBAT && sees ? tpos : e->seen);
  else if (speed > 0.f) want = yaw_to(e->pos, goal);
  float dy = wrap_pi(want - e->yaw), turn = 4.f * dt;
  e->yaw = wrap_pi(e->yaw + clampf(dy, -turn, turn));
  if (gmode == G_SOLO) {                            // patrol routes are clear: straight lines
    if (speed > 0.f) {
      k64_vec3_t to = sub(goal, e->pos);
      to.y = 0.f;
      float l = k64_sqrtf(dot(to, to));
      if (l < 0.5f) {
        if (e->state == S_PATROL || e->state == S_COMBAT) e->wp = (e->wp + 1) & 3;
      } else e->pos = add(e->pos, mul(to, speed * dt / l));
    }
    e->pos.y = on_slab(e->pos) ? 0.05f : 0.f;
  } else if (e->state != S_DIE) {                   // hunting anywhere: walk the collision mesh
    k64_vec3_t to = sub(goal, e->pos), step = V(0, 0, 0);
    to.y = 0.f;
    float l = k64_sqrtf(dot(to, to));
    if (speed > 0.f && l < 0.5f) {
      if (e->state == S_PATROL || e->state == S_COMBAT) e->wp = (e->wp + 1) & 3;
      if (e->detour_t > 0.f) e->detour_t = 0.f;
    } else if (speed > 0.f) step = mul(to, speed * dt / l);
    k64_vec3_t before = e->mv.pos;
    k64_colmesh_result_t res;
    k64_colmesh_move(&mesh, &e->mv, V(step.x, -3.f * dt, step.z), true, &res);
    if (speed > 0.f && hdist(e->mv.pos, before) < 0.3f * speed * dt) e->stuck_t += dt;
    else e->stuck_t = 0.f;
    if (e->stuck_t > 0.7f) {
      e->stuck_t = 0.f;
      int ri = (int)(rnd() * 5.f), wi = (int)(rnd() * 4.f);
      e->detour = V(routes[ri][wi][0], 0, routes[ri][wi][1]);
      e->detour_t = 2.5f;
    }
    if (e->mv.pos.y < -5.f) enemy_place(e, far_spawn(self));
    e->pos = e->mv.pos;
  }
  enemy_pose(e);
}

// ---- game modes ----------------------------------------------------------------------------------
static k64_viewport_t vp[NPLAY] K64_ALIGN(16), vp_u[NPLAY] K64_ALIGN(16), vp_g[NPLAY] K64_ALIGN(16);

static void layout_apply(void) {
  for (int v = 0; v < nplay; v++) {
    k64_split_rect(layout, v, W, H, &view_rect[v]);
    k64_split_viewport(&vp[v], &view_rect[v]);
    k64_viewport_wnorm(&vp[v], NEAR, FAR);
    vp_u[v] = vp[v];
    k64_viewport_wnorm(&vp_u[v], NEAR * CS, FAR * CS);
    vp_g[v] = vp[v];
    k64_viewport_wnorm(&vp_g[v], GNEAR * SG, GFAR * SG);
  }
  has_panel = k64_split_rect(layout, nplay, W, H, &panel_rect);
  k64_dcache_writeback(vp, sizeof vp);
  k64_dcache_writeback(vp_u, sizeof vp_u);
  k64_dcache_writeback(vp_g, sizeof vp_g);
}

static void game_start(void) {
  layout_apply();
  winner = -1; over_t = 0.f; wave = 0; wave_t = 0.f;
  for (int k = 0; k < NENEMY; k++) {
    enemy_t *e = &enemy[k];
    e->kills = e->deaths = 0;
    e->on = false;
    e->state = S_DIE;
  }
  for (int p = 0; p < NPLAY; p++) {
    pl[p].kills = pl[p].deaths = 0;
    pl[p].autopilot = pilot_all || !k64_pads[p].present;
    int w = (weapon + p) % NPRIMARY;
    if (gunw[p][pl[p].gcopy] != w) {                      // into the copy the last frame did not draw
      pl[p].gcopy ^= 1;
      gun_load(p, pl[p].gcopy, w);
    }
    pl[p].prim = w;
    if (p < nplay) player_spawn(p, gmode == G_DM ? far_spawn(p) : V(spawn_xz[p][0], 0, spawn_xz[p][1]));
  }
  for (int k = 0; k < NENEMY; k++) {
    enemy_t *e = &enemy[k];
    if (gmode == G_SOLO) enemy_spawn(e, k, k == 1 ? 2 : 0);
    else if (gmode == G_DM && k < nbots) enemy_spawn_far(e, k);
    else continue;
    enemy_pose(e);
  }
}

// Horde waves and the deathmatch end: called once per frame after the combatants moved.
static void game_update(float dt) {
  if (over_t > 0.f) {
    if ((over_t -= dt) <= 0.f) match_over();
    return;
  }
  mission_check();
  if (gmode != G_HORDE) return;
  int alive = 0, up = 0;
  for (int k = 0; k < NENEMY; k++) alive += enemy[k].on && enemy[k].state != S_DIE;
  for (int p = 0; p < nplay; p++) up += pl[p].dead_t <= 0.f;
  wave_left = alive;
  if (!up) { over_t = 6.f; winner = -1; return; }   // everyone down: game over
  if (alive == 0 && wave_t <= 0.f) {                // wave cleared: a break, the fallen come back
    wave_t = wave ? 5.f : 3.f;
    for (int p = 0; p < nplay; p++)
      if (pl[p].dead_t > 0.f) player_spawn(p, V(spawn_xz[p][0], 0, spawn_xz[p][1]));
      else pl[p].hp = 100.f;
  }
  if (wave_t > 0.f && (wave_t -= dt) <= 0.f) {
    wave++;
    int n = wave + nplay;
    if (n > NENEMY) n = NENEMY;
    for (int k = 0; k < n; k++) {
      enemy_t *e = &enemy[k];
      enemy_spawn_far(e, k);
      e->hp = 100.f + 15.f * (float)(wave - 1);
      e->state = S_SEARCH;
      e->seen = pl[0].mv.pos;
      e->t = 6.f;
      enemy_pose(e);
    }
    wave_left = n;
  }
}

// One player's frame: pad or autopilot, death, movement, camera, weapon.
static void player_update(int p, const k64_pad_t *pad, float dt) {
  player_t *q = &pl[p];
  k64_cam_fps_t *cam = &q->cam;
  if ((pad->held & ~(K64_PAD_LEFT | K64_PAD_RIGHT | K64_PAD_UP | K64_PAD_START)) || pad->x > 12 || pad->x < -12 ||
      pad->y > 12 || pad->y < -12)
    q->autopilot = false;
  // ---- input (pad or autopilot)
  k64_cam_input_t in = { 0 };
  float fwd = 0.f, strafe = 0.f;
  bool fire = false, ads = false, jump = false, reload = false, swap = false;
  const wstat_t *ws = &wstat[pweap(q)];
  if (!q->autopilot) {
    float sx = (float)pad->x / 70.f, sy = (float)pad->y / 70.f;
    in.look_x = absf(sx) < 0.1f ? 0.f : clampf(sx, -1.f, 1.f);
    fwd = absf(sy) < 0.1f ? 0.f : clampf(sy, -1.f, 1.f);
    strafe = (pad->held & K64_PAD_CRIGHT ? 1.f : 0.f) - (pad->held & K64_PAD_CLEFT ? 1.f : 0.f);
    in.look_y = (pad->held & K64_PAD_CUP ? 1.f : 0.f) - (pad->held & K64_PAD_CDOWN ? 1.f : 0.f);
    fire = ((ws->autof ? pad->held : pad->pressed) & K64_PAD_Z) != 0;   // semi-automatic: one shot per pull
    ads = (pad->held & K64_PAD_R) != 0;
    jump = (pad->pressed & K64_PAD_A) != 0;
    reload = (pad->pressed & K64_PAD_B) != 0;
    swap = (pad->pressed & K64_PAD_DOWN) != 0;
  } else if (q->dead_t <= 0.f) {
    // engage the nearest hostile in view, else walk the route
    k64_vec3_t eye = player_eye(p);
    int tgt = -1;
    float best = 30.f;
    for (int id = 0; id < NCOMBAT; id++) {
      if (!hostile(p, id) || !ent_alive(id)) continue;
      k64_vec3_t ep_ = ent_pos(id);
      float d = hdist(ep_, q->mv.pos), a = absf(wrap_pi(yaw_to(q->mv.pos, ep_) - cam->yaw));
      if (d < best && a < K64_PI / 3.f && los(eye, add(ep_, V(0, 1.1f, 0)))) { best = d; tgt = id; }
    }
    if (tgt >= 0) {
      k64_vec3_t c = add(ent_pos(tgt), V(0, 1.1f, 0));
      float ey = wrap_pi(yaw_to(eye, c) - cam->yaw);
      float ep = k64_atan2f(c.y - eye.y, hdist(c, eye)) - cam->pitch;
      in.look_x = clampf(ey * 4.f, -1.f, 1.f);
      in.look_y = clampf(ep * 4.f, -1.f, 1.f);
      ads = best > (ws->scoped ? 6.f : 12.f);
      fire = absf(ey) < 3.f * K64_PI / 180.f && absf(ep) < 3.f * K64_PI / 180.f &&
             (!ws->scoped || q->ads_k > 0.9f) && best < ws->range;
    } else {
      k64_vec3_t w = V(ap_route[q->ap_wp][0], 0, ap_route[q->ap_wp][1]);
      if (hdist(w, q->mv.pos) < 1.f) q->ap_wp = (q->ap_wp + 1) % NAP;
      float ey = wrap_pi(yaw_to(q->mv.pos, w) - cam->yaw);
      in.look_x = clampf(ey * 3.f, -1.f, 1.f);
      in.look_y = clampf(-cam->pitch * 3.f, -1.f, 1.f);
      fwd = absf(ey) < 0.5f ? 1.f : 0.2f;
    }
    if (q->mag[q->slot] == 0) {                   // empty: the pistol while the primary has nothing left
      if (q->reserve[q->slot] > 0) reload = true;
      else if (q->mag[!q->slot] + q->reserve[!q->slot] > 0) swap = true;
    } else if (q->slot && q->reserve[0] + q->mag[0] > 0 && tgt < 0) swap = true;
  }
  if (q->dead_t > 0.f) {
    fwd = strafe = 0.f; fire = ads = jump = false;
    in.look_x = in.look_y = 0.f;
    if ((q->dead_t -= dt) <= 0.f) player_spawn(p, gmode == G_SOLO ? spawn : far_spawn(p));
  }

  // ---- movement
  q->ads_k = clampf(q->ads_k + (ads ? dt : -dt) * 6.f, 0.f, 1.f);
  k64_vec3_t fw = k64_yaw_forward(cam->yaw), rt = V(k64_cosf(cam->yaw), 0, k64_sinf(cam->yaw));
  float sp = (4.5f - 1.5f * q->ads_k);
  k64_vec3_t mvv = add(mul(fw, fwd * sp), mul(rt, strafe * 3.5f));
  if (jump && q->ground) q->vy = 6.f;
  else if (q->ground && q->vy <= 0.f) q->vy = -3.f;
  else q->vy -= 20.f * dt;
  k64_vec3_t before = q->mv.pos;
  k64_colmesh_result_t res;
  k64_colmesh_move(&mesh, &q->mv, V(mvv.x * dt, q->vy * dt, mvv.z * dt), q->ground, &res);
  q->ground = res.ground;
  if (res.ground && q->vy < 0.f) q->vy = 0.f;
  if (res.ceiling && q->vy > 0.f) q->vy = 0.f;
  for (int id = 0; id < NCOMBAT; id++) {                   // soldiers, players and barrels push out
    if (id == p || !ent_alive(id)) continue;
    k64_vec3_t d = sub(q->mv.pos, ent_pos(id));
    d.y = 0.f;
    float l = k64_sqrtf(dot(d, d)), r = 0.4f + 0.35f;
    if (l < r && l > 1e-3f) q->mv.pos = add(q->mv.pos, mul(d, (r - l) / l));
  }
  for (int k = 0; k < NBARREL; k++) {
    if (!barrel[k].alive) continue;
    k64_vec3_t d = sub(q->mv.pos, barrel[k].pos);
    d.y = 0.f;
    float l = k64_sqrtf(dot(d, d)), r = 0.3f + 0.35f;
    if (l < r && l > 1e-3f) q->mv.pos = add(q->mv.pos, mul(d, (r - l) / l));
  }
  q->speed = hdist(q->mv.pos, before) / dt;
  if (q->ground && q->speed > 0.5f) {
    float prev = q->step_acc;
    q->step_acc += q->speed * dt;
    if (p == 0 && (int)(prev / 1.8f) != (int)(q->step_acc / 1.8f))
      play(V_STEP, step_s, STEP_N, 0x10000 + (u32)(rnd() * 6000.f), 7000.f, 7000.f);
  }
  if (q->mv.pos.y < -5.f) k64_colmesh_mover_init(&q->mv, spawn, 0.35f, 1.75f);

  // ---- camera
  cam->fov = (70.f - (70.f - ws->ads_fov) * q->ads_k) * K64_PI / 180.f;
  if (ads) { float s = ws->scoped ? 0.4f : 1.f; cam->turn_speed = 1.3f * s; cam->pitch_speed = 1.f * s; } else { cam->turn_speed = 2.6f; cam->pitch_speed = 1.8f; }
  k64_cam_fps_update(cam, q->mv.pos, q->speed * (1.f - q->ads_k * 0.8f), &in, dt, &q->view);
  k64_mat4_t proj;
  k64_mat4_perspective(&proj, q->view.fov, k64_split_aspect(&view_rect[p]), NEAR, FAR);
  k64_view_matrix(&q->view, &q->vmx);
  k64_mat4_mul(&q->viewproj, &proj, &q->vmx);
  if (p == 0) {
    ear_eye = q->view.eye;
    ear_right = V(q->vmx.m[0][0], q->vmx.m[1][0], q->vmx.m[2][0]);
  }

  // ---- weapon
  q->fire_cd -= dt;
  q->kick = minf(q->kick, 1.f) * (1.f - sat(dt * 12.f));
  q->bloom = clampf(q->bloom - 3.f * dt, 0.f, 3.f);
  q->flash_t -= dt;
  if (swap && q->dead_t <= 0.f) {                   // D-pad down: primary <-> pistol (cancels a reload)
    q->slot ^= 1;
    q->switch_t = 0.35f;
    q->reload_t = 0.f;
    ws = &wstat[pweap(q)];
    if (p == 0) play(V_CLICK, click_s, CLICK_N, 0xA000, 6000.f, 6000.f);
  }
  q->switch_t = maxf(q->switch_t - dt, 0.f);
  int *mag = &q->mag[q->slot], *ammo = &q->reserve[q->slot];
  if (reload && q->reload_t <= 0.f && *mag < ws->mag && *ammo > 0) {
    q->reload_t = ws->reload;
    if (p == 0) play(V_CLICK, click_s, CLICK_N, 0xC000, 7000.f, 7000.f);
  }
  if (q->reload_t > 0.f && (q->reload_t -= dt) <= 0.f) {
    int n = ws->mag - *mag < *ammo ? ws->mag - *mag : *ammo;
    *mag += n; *ammo -= n;
    if (p == 0) play(V_CLICK, click_s, CLICK_N, 0x14000, 7000.f, 7000.f);
  }
  if (fire && q->fire_cd <= 0.f && q->reload_t <= 0.f && q->switch_t <= 0.f) {
    q->fire_cd = ws->cd;
    if (*mag > 0) {
      (*mag)--;
      q->flash_t = 0.05f;
      q->flash_k = ws->flash;
      q->kick = 1.f;
      shot_noise_t = 0.f;
      float sp_ = ws->spread_hip + (ws->spread_ads - ws->spread_hip) * q->ads_k;
      if (ws->scoped && q->ads_k < 0.9f) sp_ = ws->spread_hip;   // no-scope: wide
      float spread = (sp_ + (q->speed > 0.5f ? 0.8f : 0.f) + q->bloom) * K64_PI / 180.f;
      q->bloom = minf(q->bloom + ws->bloom, 3.f);
      k64_vec3_t aim = k64_cam_dir(cam->yaw, cam->pitch);
      k64_vec3_t up = k64_vec3_cross(rt, aim);
      // tracers leave the barrel tip: forward to the muzzle, right / down to the hip position
      const float *mz = gun_geo[pweap(q)].muzzle;
      k64_vec3_t muzzle = add(q->view.eye, add(mul(aim, 0.02f - mz[2]),
                                               add(mul(rt, 0.13f * (1.f - q->ads_k)), mul(up, -0.06f))));
      for (int k = 0; k < ws->pellets; k++) {
        float a = rnd() * 2.f * K64_PI, r = k64_sqrtf(rnd()) * spread;
        k64_vec3_t dir = k64_vec3_normalize(add(aim, add(mul(rt, k64_cosf(a) * r), mul(up, k64_sinf(a) * r))));
        player_shoot(p, q->view.eye, dir, muzzle, ws);
      }
      // the spent case leaves the port to the right and falls (shotgun hulls are red); powder
      // smoke hangs in front of the muzzle
      k64_vec3_t port = add(q->view.eye, add(mul(aim, 0.24f), add(mul(rt, 0.13f * (1.f - q->ads_k) + 0.02f), mul(up, -0.05f))));
      part_add(port, add(mul(rt, 2.2f + rnd()), add(mul(up, 1.6f + rnd()), mul(aim, -0.4f))), 0.45f, 0.022f,
               ws->pellets > 1 ? 0xB02818FF : 0xE0B040FF, K64_GLOW_STAR);
      part_add(add(muzzle, mul(aim, 0.12f)), add(mul(aim, 0.5f), V(rnds() * 0.1f, 0.2f, rnds() * 0.1f)), 0.55f, 0.05f, 0x8C8880FF,
               K64_GLOW_SOFT);
      cam->pitch = clampf(cam->pitch + ws->kick_pitch * K64_PI / 180.f * (1.f - 0.5f * q->ads_k), cam->pitch_min,
                          cam->pitch_max);
      cam->yaw += (rnd() - 0.5f) * ws->kick_pitch * 0.4f * K64_PI / 180.f;
      if (p == 0) play(V_SHOT0 + (int)(shot_alt++ & 1), shot_s, SHOT_N, ws->pitch, ws->vol, ws->vol);
      else play_at(V_ESHOT0 + (int)(eshot_alt++ & 1), shot_s, SHOT_N, ws->pitch, ws->vol * 1.25f, muzzle);
    } else if (p == 0) play(V_CLICK, click_s, CLICK_N, 0x10000, 6000.f, 6000.f);
  }
  if (*mag == 0 && *ammo > 0 && q->reload_t <= 0.f && fire) q->reload_t = ws->reload;
  q->hurt_t += dt;
  if (q->hurt_t > 4.f && q->dead_t <= 0.f) q->hp = minf(q->hp + 20.f * dt, 100.f);
  q->dmg_flash = sat(q->dmg_flash - dt * 1.5f);
  q->hitmark_t -= dt;

  // ---- body for the other views
  if (nplay > 1) {
    enemy_t *b = &q->body;
    b->pos = q->mv.pos;
    b->yaw = cam->yaw;
    b->frame += dt * 30.f;
    b->pframe += dt * 30.f;
    b->blend = sat(b->blend + dt / 0.2f);
    if (q->dead_t <= 0.f) set_clip(b, q->speed < 0.3f ? C_AIM : q->speed < 3.f ? C_AIMWALK : C_RUN);
    enemy_pose(b);
  }
}

// ---- drawing -----------------------------------------------------------------------------------
static k64_mtxfx_t mtx_sky, mtx_world, mtx_barrel[NBARREL], mtx_flash K64_ALIGN(16);
static k64_mtxfx_t mtx_crate[NCRATE], mtx_cont[NCONT] K64_ALIGN(16);
static k64_kgfx_lights_t lt_world, lt_turn K64_ALIGN(16);
static float hour = START_HOUR;

static void chunk_run(k64_kgfx_list_t *l, int m, u32 a, u32 b, bool *bound) {
  if (b <= a) return;
  if (!*bound) { k64_mat_bind(l, &mats[m]); *bound = true; }
  k64_geo_draw(l, geo[m].v + a * 4, b - a);
  drawn_q += b - a;
}

// Visible chunks of material m, without the wall groups facing away from the eye; runs that
// follow each other in the buffer go out as one draw.
static void draw_chunks(k64_kgfx_list_t *l, int m, const u8 *vis, k64_vec3_t eye) {
  u32 a = 0, b = 0;
  bool bound = false;
  for (int c = 0; c < NCH; c++) {
    if (!vis[c]) continue;
    const k64_geo_faces_t *f = &chunk_f[m][c];
    u32 mask = m == M_FENCE ? 0x7Fu : k64_geo_faces_mask(f, eye);   // fences: two-sided
    for (int k = 0; k < K64_GEO_NFACE; k++) {
      u32 s = f->start[k], e = f->start[k + 1];
      if (!(mask >> k & 1) || s == e) continue;
      if (s == b) { b = e; continue; }
      chunk_run(l, m, a, b, &bound);
      a = s; b = e;
    }
  }
  chunk_run(l, m, a, b, &bound);
}

static void build_glows(k64_vec3_t eye, int viewer) {
  k64_glow_batch_clear(&glows);
  float lum = 0.3f + 0.7f * sky.day;
  k64_part_glows(&parts, &glows, &glow, lum);
  for (int i = 0; i < NTRACER; i++) {
    tracer_t *t = &tracer[i];
    if (t->age > 0.08f) continue;
    k64_vec3_t d = sub(t->b, t->a);
    for (int s = 0; s < 3; s++) {
      float u = sat(t->age / 0.08f * 0.7f + (float)s * 0.1f);
      k64_glow_add(&glows, &glow, add(t->a, mul(d, u)), 0.04f, 0xFFE0A0C0, K64_GLOW_SOFT);
    }
  }
  for (int k = 0; k < NENEMY; k++)
    if (enemy[k].on && enemy[k].flash_t > 0.f) {
      k64_glow_add(&glows, &glow, enemy[k].muzzle, 0.35f, 0xFFD070FF, K64_GLOW_STAR);
      k64_glow_add(&glows, &glow, enemy[k].muzzle, 0.25f, 0xFFB050C0, K64_GLOW_SOFT);
    }
  // the other players: muzzle flash on their body, a marker over the head in their colour
  for (int p = 0; p < nplay && nplay > 1; p++) {
    if (p == viewer) continue;
    player_t *q = &pl[p];
    if (q->flash_t > 0.f) {
      k64_glow_add(&glows, &glow, q->body.muzzle, 0.35f, 0xFFD070FF, K64_GLOW_STAR);
      k64_glow_add(&glows, &glow, q->body.muzzle, 0.25f, 0xFFB050C0, K64_GLOW_SOFT);
    }
    if (q->dead_t <= 0.f) k64_glow_add(&glows, &glow, add(q->mv.pos, V(0, 2.1f, 0)), 0.22f, (pcolor[p] & 0xFFFFFF00u) | 0xE0, K64_GLOW_SOFT);
    // a scope aimed at this view catches the light and gives the sniper away
    if (q->dead_t <= 0.f && wstat[pweap(q)].scoped && q->ads_k > 0.5f) {
      k64_vec3_t a = k64_cam_dir(q->cam.yaw, q->cam.pitch);
      float k = dot(k64_vec3_normalize(sub(eye, q->view.eye)), a);
      if (k > 0.97f) k64_glow_add(&glows, &glow, add(q->view.eye, mul(a, 0.35f)), 0.25f + (k - 0.97f) * 20.f, 0xFFFFE0FF, K64_GLOW_STAR);
    }
  }
  for (int i = 0; i < NLAMP && lamp_k > 0.01f; i++) {
    k64_vec3_t d = sub(lamp_head[i], eye);
    if (dot(d, d) > 150.f * 150.f) continue;
    k64_glow_add(&glows, &glow, lamp_head[i], 1.4f, rgba(1, 0.85f, 0.55f, lamp_k), K64_GLOW_SOFT);
  }
  for (int i = 0; i < 6; i++)
    k64_glow_add(&glows, &glow, V(wlight_xz[i][0], 7.55f, wlight_xz[i][1]), 0.9f, rgba(1, 0.95f, 0.8f, 0.5f + 0.4f * lamp_k),
                 K64_GLOW_SOFT);
}

static void pool_colors(void) {
  k64_geo_t *g = &geo[M_POOL];
  float k = lamp_k * 0.85f;
  for (u32 i = 0; i < g->nq * 4; i++) {
    g->v[i].r = (u8)(255.f * k); g->v[i].g = (u8)(200.f * k); g->v[i].b = (u8)(130.f * k);
  }
  k64_dcache_writeback(g->v, g->nq * 4 * sizeof(k64_vtx_t));
}

// One player's view as its own kgfx list (the matrix / light / model buffers are shared, so the
// views run one after the other): scissor to its rect, world, soldiers and the other players,
// translucent pass, then the weapon over a cleared depth band.
static u64 scis[NPLAY][2] K64_ALIGN(16);
static void draw(k64_kgfx_list_t *lp, int v, int fog0, int fog1, bool audio_on, k64_mixrec_t *recs_) {
  player_t *q = &pl[v];
  const k64_mat4_t *viewproj = &q->viewproj, *vmx = &q->vmx;
  k64_vec3_t eye = q->view.eye;
  const k64_split_rect_t *r = &view_rect[v];
#define l (*lp)
  k64_kgfx_begin(&l, list_buf, LIST_N);
  if (audio_on) k64_kgfx_audio(&l, recs_);
  k64_split_scissor_kgfx(&l, scis[v], r);
  k64_kgfx_viewport(&l, &vp[v]);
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
  k64_sky_stars_scale(&sky, &m, &vp[v]);
  k64_kgfx_mtx(&l, &mtx_sky);
  k64_sky_draw(&l, &sky);
  // world chunks, material by material
  k64_kgfx_fog(&l, fog0, fog1);
  k64_mat4_t id;
  k64_mat4_identity(&id);
  mvp_fixed(&mtx_world, viewproj, &id);
  k64_kgfx_mtx(&l, &mtx_world);
  k64_kgfx_lights_set(&lt_world, lt, 2, sky.amb[0], sky.amb[1], sky.amb[2], &id);
  k64_kgfx_lights(&l, &lt_world);
  k64_frustum_t f;
  k64_frustum_from_matrix(&f, viewproj);
  u8 vis[NCH];
  for (int c = 0; c < NCH; c++) vis[c] = chunk_lo[c].x <= chunk_hi[c].x && k64_frustum_aabb(&f, chunk_lo[c], chunk_hi[c]);
  // baked level first: its ground writes Z without reading it (k64_world_set_base), so nothing
  // with Z may come before it; its translucent materials go after the chunks
  level_view(viewproj, eye);
  world.pass_mask = 1;
  k64_world_draw(&world, &l);
  k64_kgfx_mtx(&l, &mtx_world);
  for (int i = 0; i < M_POOL; i++) draw_chunks(&l, i, vis, eye);
  world.pass_mask = 2;
  k64_world_draw(&world, &l);
  world.pass_mask = 3;
  // barrels
  bool bound = false;
  for (int i = 0; i < NBARREL; i++) {
    if (!barrel[i].alive || !k64_frustum_sphere(&f, add(barrel[i].pos, V(0, 0.45f, 0)), 0.6f)) continue;
    if (!bound) { k64_mat_bind(&l, &barrel_mat); bound = true; }
    k64_mat4_t t;
    k64_mat4_translate(&t, barrel[i].pos.x, barrel[i].pos.y, barrel[i].pos.z);
    mvp_fixed(&mtx_barrel[i], viewproj, &t);
    k64_kgfx_mtx(&l, &mtx_barrel[i]);
    bool bn = hdist(barrel[i].pos, eye) < PROP_BARREL_NEAR;
    k64_geo_draw(&l, bn ? barrel_g.v : barrel_g.v + barrel_nq * 4, bn ? barrel_nq : barrel_g.nq - barrel_nq);
    drawn_q += bn ? barrel_nq : barrel_g.nq - barrel_nq;
  }
  // crates
  bound = false;
  for (int i = 0; i < ncrate; i++) {
    k64_vec3_t p = crate_at[i];
    if (!k64_frustum_sphere(&f, add(p, V(0, 0.6f, 0)), 1.05f)) continue;
    if (!bound) { k64_mat_bind(&l, &mats[M_CRATE]); bound = true; }
    k64_mat4_t t;
    k64_mat4_translate(&t, p.x, p.y, p.z);
    mvp_fixed(&mtx_crate[i], viewproj, &t);
    k64_kgfx_mtx(&l, &mtx_crate[i]);
    bool cn = hdist(p, eye) < PROP_CRATE_NEAR;
    k64_geo_draw(&l, cn ? crate_g.v : crate_g.v + crate_nq * 4, cn ? crate_nq : crate_g.nq - crate_nq);
    drawn_q += cn ? crate_nq : crate_g.nq - crate_nq;
  }
  // shipping containers: along z ones turned a quarter, with the lights turned with them
  bound = false;
  int turned = -1;
  k64_mat4_t rq;
  k64_mat4_rotate_y(&rq, 1.5707963f);
  k64_kgfx_lights_set(&lt_turn, lt, 2, sky.amb[0], sky.amb[1], sky.amb[2], &rq);
  for (int i = 0; i < ncont; i++) {
    k64_vec3_t p = cont_at[i].pos;
    if (!k64_frustum_sphere(&f, add(p, V(0, 1.3f, 0)), 3.6f)) continue;
    if (!bound) { k64_mat_bind(&l, &mats[M_METAL]); bound = true; }
    int tu = !cont_at[i].along_x;
    if (tu != turned) { k64_kgfx_lights(&l, tu ? &lt_turn : &lt_world); turned = tu; }
    k64_mat4_t t;
    k64_mat4_translate(&t, p.x, p.y, p.z);
    if (tu) k64_mat4_mul(&t, &t, &rq);
    mvp_fixed(&mtx_cont[i], viewproj, &t);
    k64_kgfx_mtx(&l, &mtx_cont[i]);
    const k64_geo_t *g = &cont_g[cont_at[i].col];
    u32 nn = cont_nq[cont_at[i].col];
    bool cn = hdist(p, eye) < PROP_CONTAINER_NEAR;
    k64_geo_draw(&l, cn ? g->v : g->v + nn * 4, cn ? nn : g->nq - nn);
    drawn_q += cn ? nn : g->nq - nn;
  }
  if (turned == 1) k64_kgfx_lights(&l, &lt_world);
  // soldiers and the other players: clip space x CS (w precision for small model units), fog scaled with it
  k64_mat4_t vpcs = *viewproj;
  mat_scale_all(&vpcs, CS);
  k64_kgfx_viewport(&l, &vp_u[v]);
  k64_kgfx_fog(&l, (s32)(fog0 * CS), (s32)(fog1 * CS));
  for (int k = 0; k < NENEMY + nplay; k++) {
    enemy_t *e = k < NENEMY ? &enemy[k] : &pl[k - NENEMY].body;
    if (k < NENEMY ? !e->on : k - NENEMY == v || nplay < 2) continue;
    bool in = k64_frustum_sphere(&f, add(e->pos, V(0, 0.9f, 0)), 1.2f);
    e->drawn |= in;
    if (!in) continue;
    k64_model_prepare(&e->m, &vpcs, &e->world, lt, 2, sky.amb[0], sky.amb[1], sky.amb[2]);
    // level of detail by size on screen (char_lod), kept per actor and view
    float px = k64_lod_px(viewproj, add(e->pos, V(0, 0.9f, 0)), 0.9f, (float)(view_rect[v].y1 - view_rect[v].y0));
    e->lod[v] = (u8)k64_lod_pick(&char_lod, e->lod[v], px);
    k64_model_draw_lod(&l, &e->m, e->lod[v]);
  }
  k64_kgfx_viewport(&l, &vp[v]);
  // translucent: decals, light pools, glows, rain (no fog: it would replace the alpha)
  k64_kgfx_fog_off(&l);
  k64_kgfx_mtx(&l, &mtx_world);
  k64_kgfx_lights(&l, &lt_world);
  k64_decal_draw(&l, &decals);
  if (lamp_k > 0.01f) draw_chunks(&l, M_POOL, vis, eye);
  k64_mat4_identity(&place);
  place.m[0][0] = place.m[1][1] = place.m[2][2] = 1.f / UNIT;
  k64_mat4_mul(&m, viewproj, &place);
  build_glows(eye, v);
  k64_glow_draw(&l, &glow, &glows, &m, &vp[v], true);
  if (nplay > 1) k64_weather_follow(&wx, eye);
  k64_weather_draw(&l, &wx, &glow, &m, &vp[v]);
  int gw_ = pweap(q);
  const wstat_t *ws = &wstat[gw_];
  const gun_geo_t *gg = &gun_geo[gw_];
  if (q->dead_t <= 0.f && !(ws->scoped && q->ads_k > 0.8f)) {   // through a scope only the overlay shows
    // weapon: drawn over everything without Z (its triangles are baked in painter's order,
    // k64bake.py model --painter), own projection and near plane, lit by the sky
    k64_rmode_forget();
    k64_mat4_t pg, t, rx, rz, sc, a, b, gm, tr;
    k64_mat4_perspective(&pg, 60.f * K64_PI / 180.f, k64_split_aspect(r), GNEAR, GFAR);
    // hip / aimed (sight line on the eye) offset, recoil, bob, reload dip and roll, draw from below
    k64_vec3_t hip = gw_ == GUN_PISTOL ? V(0.10f, -0.095f, -0.36f) : V(0.15f, -0.085f, -0.40f);
    k64_vec3_t off = add(mul(hip, 1.f - q->ads_k), mul(V(0.f, -gg->sight, -0.32f), q->ads_k));
    float rl = q->reload_t > 0.f ? k64_sinf(K64_PI * (1.f - q->reload_t / ws->reload)) : 0.f;
    float sw = q->switch_t / 0.35f;
    off.z += q->kick * ws->kick_back;
    off.y += k64_sinf(q->step_acc * 2.6f) * 0.006f * (1.f - q->ads_k) * sat(q->speed) - 0.07f * rl - 0.22f * sw;
    k64_mat4_translate(&t, off.x, off.y, off.z);
    k64_mat4_rotate_x(&rx, q->kick * 0.08f * minf(ws->kick_back / 0.06f, 2.f) +
                               0.25f * rl - 0.7f * sw);
    k64_mat4_rotate_z(&rz, 0.55f * rl);
    k64_mat4_mul(&tr, &t, &rz);
    // from the hip the muzzle turns in towards the crosshair: shows the weapon's flank and length
    // and sends the stock off-screen, instead of a view straight down its back end
    k64_mat4_t ry, try_;
    k64_mat4_rotate_y(&ry, (gw_ == GUN_PISTOL ? 0.07f : 0.14f) * (1.f - q->ads_k));
    k64_mat4_mul(&try_, &tr, &ry);
    k64_mat4_mul(&a, &try_, &rx);                    // gun -> camera
    k64_mat4_mul(&b, &pg, &a);
    mat_scale_all(&b, SG);
    k64_mat4_scale(&sc, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
    k64_mat4_t fm;
    k64_mat4_mul(&fm, &b, &sc);
    k64_mtx_to_fixed(&mtx_flash, &fm);
    // the gun model: world = gun -> world (lit by the sky like the soldiers), viewproj = its own
    // projection x view, so viewproj x world = b
    k64_mat4_t inv, gw, gvp;
    k64_mat4_inverse_affine(&inv, vmx);
    k64_mat4_mul(&gw, &inv, &a);
    float mpu = gg->ext / 4096.f;                    // the baker maps the farthest coordinate to 4096 units
    k64_mat4_scale(&sc, mpu, mpu, mpu);
    k64_mat4_mul(&gm, &gw, &sc);
    k64_mat4_mul(&gvp, &pg, vmx);
    mat_scale_all(&gvp, SG);
    k64_model_t *gmod = &gunm[v][q->slot ? 2 : q->gcopy];
    k64_model_prepare(gmod, &gvp, &gm, lt, 2, sky.amb[0], sky.amb[1], sky.amb[2]);
    k64_kgfx_viewport(&l, &vp_g[v]);
    k64_model_draw_lod(&l, gmod, 0);              // the one ~350-tri level (--tris): the weapon fills a third of the screen
    // muzzle flash in gun space at the barrel tip, sized by the weapon, over everything
    k64_glow_batch_clear(&flash_b);
    if (q->flash_t > 0.f) {
      const float *mz = gg->muzzle, fk = q->flash_k;
      k64_glow_add(&flash_b, &glow, V(mz[0], mz[1] + 0.005f, mz[2]), (0.09f + rnd() * 0.04f) * fk, 0xFFE090FF,
                   K64_GLOW_STAR);
      k64_glow_add(&flash_b, &glow, V(mz[0], mz[1] + 0.005f, mz[2] + 0.02f), 0.12f * fk, 0xFFB050D0, K64_GLOW_SOFT);
      k64_kgfx_mtx(&l, &mtx_flash);
      k64_glow_draw(&l, &glow, &flash_b, &fm, &vp_g[v], false);
    }
  }
  k64_kgfx_end(&l);
#undef l
}

// Kicks a list built by draw(): the matrices and lights it reads are written back first.
static void draw_kick(k64_kgfx_list_t *l) {
  k64_dcache_writeback(&mtx_sky, sizeof mtx_sky);
  k64_dcache_writeback(&mtx_world, sizeof mtx_world);
  k64_dcache_writeback(mtx_barrel, sizeof mtx_barrel);
  k64_dcache_writeback(mtx_crate, sizeof mtx_crate);
  k64_dcache_writeback(mtx_cont, sizeof mtx_cont);
  k64_dcache_writeback(&mtx_flash, sizeof mtx_flash);
  k64_dcache_writeback(&lt_world, sizeof lt_world);
  k64_dcache_writeback(&lt_turn, sizeof lt_turn);
  k64_kgfx_run(l);
}

// ---- self-test ---------------------------------------------------------------------------------
static u32 fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; k64_printf("[102] FAIL " __VA_ARGS__); } } while (0)

static k64_colmesh_result_t walk(k64_colmesh_mover_t *mv, k64_vec3_t dir, float speed, int frames) {
  k64_colmesh_result_t res = { 0 };
  bool ground = true;
  float vy = 0.f;
  for (int i = 0; i < frames; i++) {
    vy = ground ? -3.f : vy - 20.f / 30.f;
    k64_colmesh_move(&mesh, mv, V(dir.x * speed / 30.f, vy / 30.f, dir.z * speed / 30.f), ground, &res);
    ground = res.ground;
  }
  return res;
}

static void selftest_cpu(bool built) {
  CHECK(built, "collision mesh: %u tris, %u bytes\n", ntri, col_need);
  CHECK(ntri < MAXCTRI, "collision triangles full\n");
  for (int m = 0; m < M_COUNT; m++) CHECK(!geo[m].full, "geometry %d full\n", m);
  CHECK(!barrel_g.full, "prop geometry full\n");
  for (int w = 0; w < GUN_COUNT; w++) {          // every weapon: its muzzle tip is the nearest z
    gun_load(0, 1, w);
    const k64_model_t *g = &gunm[0][1];
    float lz = gun_geo[w].muzzle[2] / gun_geo[w].ext * 4096.f;
    CHECK(g->nmats >= 1 && absf(g->hdr->lo[2] - lz) < 0.01f * 4096.f, "gun %s: lo z %d (muzzle %d), %u batches\n",
          gun_geo[w].name, (int)g->hdr->lo[2], (int)lz, (unsigned)g->nmats);
  }
  if (!built) return;
  // stairs: walk west up the steps onto the catwalk
  k64_colmesh_mover_t mv;
  k64_colmesh_mover_init(&mv, V(-1.f, 0.05f, -34.7f), 0.35f, 1.75f);
  walk(&mv, V(-1, 0, 0), 3.f, 150);
  CHECK(mv.pos.y > 4.f, "stairs: y %d cm x %d cm\n", (int)(mv.pos.y * 100), (int)(mv.pos.x * 100));
  // the south wall stops the player
  k64_colmesh_mover_init(&mv, spawn, 0.35f, 1.75f);
  walk(&mv, V(0, 0, 1), 4.5f, 60);
  CHECK(mv.pos.z < 39.7f && mv.pos.z > 38.f, "south wall: z %d cm\n", (int)(mv.pos.z * 100));
  k64_col_hit_t h;
  bool g = k64_colmesh_ray(&mesh, V(5, 5, 5), V(5, -5, 5), &h);
  CHECK(g && absf(h.pos.y) < 0.05f && h.normal.y > 0.9f, "ground ray\n");
  g = k64_colmesh_ray(&mesh, V(0, 1.5f, 30), V(0, 1.5f, 50), &h);
  CHECK(g && absf(h.pos.z - 40.f) < 0.05f, "wall ray: z %d cm\n", g ? (int)(h.pos.z * 100) : 0);
  CHECK(!los(V(-25, 1.5f, -10), V(-25, 1.5f, -25)), "warehouse wall LOS\n");
  CHECK(los(V(-15, 1.5f, -10), V(-15, 1.5f, -25)), "south door LOS\n");
  // hit spheres
  float t;
  CHECK(body_hit(V(0, 0, 0), V(0, 1.62f, 5), V(0, 0, -1), &t) == 2 && absf(t - 4.86f) < 0.02f, "head hit\n");
  CHECK(body_hit(V(0, 0, 0), V(0.1f, 1.f, 5), V(0, 0, -1), &t) == 1, "body hit\n");
  CHECK(body_hit(V(0, 0, 0), V(0.6f, 1.f, 5), V(0, 0, -1), &t) == 0, "miss\n");
  // soldier clips and scale
  for (int c = 0; c < C_COUNT; c++) CHECK(clip_id[c] >= 0 && clip_nf[c] > 4, "clip %s\n", clip_names[c]);
  CHECK(upm > 0.01f && upm < 10000.f, "soldier scale %d\n", (int)upm);
  k64_printf("[102] soldier: %u clips, %d units / m\n", k64_model_clip_count(&enemy[0].m), (int)upm);
  // a gun shot makes sound (CPU mixer, same records as the RSP)
  play(V_SHOT0, shot_s, SHOT_N, 0x10000, 20000.f, 20000.f);
  u32 n = k64_mixer_build(&mixer, recs, MAXREC, test_buf, FRAMES);
  k64_mixer_run_cpu(recs);
  k64_dcache_invalidate(test_buf, sizeof test_buf);
  float e = 0.f;
  for (int i = 0; i < FRAMES * 2; i += 2) e += absf((float)test_buf[i]);
  e /= FRAMES;
  CHECK(n > 0 && e > 1000.f, "audio recs %u level %d\n", n, (int)e);
  for (int i = 0; i < K64_MIXER_VOICES; i++) mixer.v[i].on = false;
  // split-screen layouts: views plus the free panel tile the screen
  for (int m = 0; m < K64_SPLIT_COUNT; m++) {
    u32 area = 0;
    k64_split_rect_t r;
    for (int i = 0; i <= k64_split_views((k64_split_mode_t)m); i++)
      if (k64_split_rect((k64_split_mode_t)m, i, W, H, &r)) area += (u32)((r.x1 - r.x0) * (r.y1 - r.y0));
    CHECK(area == W * H, "split %s area %u\n", k64_split_name((k64_split_mode_t)m), area);
  }
  CHECK(k64_split_rect(K64_SPLIT_3GRID, 3, W, H, &(k64_split_rect_t){ 0 }) && !k64_split_rect(K64_SPLIT_3TOP, 3, W, H, &(k64_split_rect_t){ 0 }),
        "split panel\n");
}

static void check_frame(const k64_surface_t *fb, u16 clear) {
  int skin = 0, world = 0, n = 0;
  const u16 *px = (const u16 *)fb->pixels;
  for (int y = 140; y < 240; y++)
    for (int x = 160; x < 320; x++) {
      u16 p = px[y * fb->width + x];
      int r = (p >> 11) & 31, g = (p >> 6) & 31, b = (p >> 1) & 31;
      if (r > g && g > b && r > 12 && r - b > 5) skin++;
    }
  for (int y = 150; y < 230; y += 2)
    for (int x = 20; x < 140; x += 2) {
      n++;
      world += (px[y * fb->width + x] & 0xFFFE) != (clear & 0xFFFE);
    }
  CHECK(skin > 40, "hand pixels %d\n", skin);
  CHECK(world * 2 > n, "yard pixels %d of %d\n", world, n);
}

// ---- HUD ---------------------------------------------------------------------------------------
// Per view: damage flash, crosshair, hit marker, health, radar (the 1P layout keeps the full-screen
// positions). Rectangles first for every view, then the text.
static void hud_rects(int v) {
  player_t *q = &pl[v];
  const k64_split_rect_t *r = &view_rect[v];
  int cx = (r->x0 + r->x1) / 2, cy = (r->y0 + r->y1) / 2;
  if (q->dmg_flash > 0.01f || q->dead_t > 0.f) {
    k64_rdp_set_prim_color(rgba(0.7f, 0.f, 0.f, q->dead_t > 0.f ? 0.55f : q->dmg_flash * 0.45f));
    k64_rdp_fill_rect(r->x0, r->y0, r->x1, r->y1);
  }
  if (wstat[pweap(q)].scoped && q->ads_k > 0.8f && q->dead_t <= 0.f) {
    // telescopic sight: black outside a circle (one span pair per 2-pixel row), thin reticle
    int rr = (r->y1 - r->y0) * 9 / 20;
    k64_rdp_set_prim_color(0x000000FF);
    k64_rdp_fill_rect(r->x0, r->y0, r->x1, cy - rr);
    k64_rdp_fill_rect(r->x0, cy + rr, r->x1, r->y1);
    for (int y = cy - rr; y < cy + rr; y += 2) {
      float fy = (float)(y + 1 - cy);
      int hw = (int)k64_sqrtf((float)(rr * rr) - fy * fy);
      k64_rdp_fill_rect(r->x0, y, cx - hw, y + 2);
      k64_rdp_fill_rect(cx + hw, y, r->x1, y + 2);
    }
    k64_rdp_fill_rect(cx - rr, cy, cx - 4, cy + 1);
    k64_rdp_fill_rect(cx + 4, cy, cx + rr, cy + 1);
    k64_rdp_fill_rect(cx, cy - rr, cx + 1, cy - 4);
    k64_rdp_fill_rect(cx, cy + 4, cx + 1, cy + rr);
    k64_rdp_fill_rect(cx - rr, cy - 1, cx - rr / 2, cy + 2);   // thick outer posts
    k64_rdp_fill_rect(cx + rr / 2, cy - 1, cx + rr, cy + 2);
    k64_rdp_fill_rect(cx - 1, cy + rr / 2, cx + 2, cy + rr);
    k64_rdp_set_prim_color(0xFF3020FF);
    k64_rdp_fill_rect(cx, cy, cx + 1, cy + 1);
  }
  if (q->ads_k < 0.5f && q->dead_t <= 0.f) {
    int g = 3 + (int)(q->bloom * 2.f) + (pweap(q) == GUN_SHOTGUN ? 8 : 0);
    k64_rdp_set_prim_color(0xFFFFFFC0);
    k64_rdp_fill_rect(cx - g - 5, cy - 1, cx - g, cy + 1);
    k64_rdp_fill_rect(cx + g, cy - 1, cx + g + 5, cy + 1);
    k64_rdp_fill_rect(cx - 1, cy - g - 5, cx + 1, cy - g);
    k64_rdp_fill_rect(cx - 1, cy + g, cx + 1, cy + g + 5);
  }
  if (q->hitmark_t > 0.f) {
    k64_rdp_set_prim_color(0xFF4030FF);
    for (int i = 0; i < 4; i++) {
      int dx = i & 1 ? 1 : -1, dy = i & 2 ? 1 : -1;
      k64_rdp_fill_rect(cx + dx * 6 - 1, cy + dy * 6 - 1, cx + dx * 6 + 2, cy + dy * 6 + 2);
    }
  }
  int hw = r->x1 - r->x0 < 200 ? 50 : 80;
  k64_rdp_set_prim_color(0x00000080);
  k64_rdp_fill_rect(r->x0 + 8, r->y1 - 18, r->x0 + 10 + hw, r->y1 - 10);
  k64_rdp_set_prim_color(q->hp > 30.f ? 0x60E060E0 : 0xFF3020E0);
  k64_rdp_fill_rect(r->x0 + 9, r->y1 - 17, r->x0 + 9 + (int)(q->hp * (float)hw / 100.f), r->y1 - 11);
  // radar, forward up: 30 m (1P 24 px at 290,110; split views 16 px in the top right corner)
  bool big = layout == K64_SPLIT_1;
  int rr = big ? 24 : 16, rx = big ? 290 : r->x1 - rr - 4, ry = big ? 110 : r->y0 + rr + 14;
  float ks = big ? 0.8f : 0.53f;
  k64_rdp_set_prim_color(0x00000090);
  k64_rdp_fill_rect(rx - rr, ry - rr, rx + rr, ry + rr);
  k64_rdp_set_prim_color(pcolor[v] | 0xFF);
  k64_rdp_fill_rect(rx - 1, ry - 1, rx + 2, ry + 2);
  float cy_ = k64_cosf(q->cam.yaw), sy_ = k64_sinf(q->cam.yaw);
  for (int id = 0; id < NCOMBAT; id++) {
    if (id == v || !ent_alive(id)) continue;
    k64_vec3_t p = ent_pos(id);
    float dx = p.x - q->mv.pos.x, dz = p.z - q->mv.pos.z;
    float sx = dx * cy_ + dz * sy_, sz = -dx * sy_ + dz * cy_;   // view space: x right, z back
    int px_ = rx + (int)(sx * ks), py_ = ry + (int)(sz * ks);
    if (px_ < rx - rr + 1 || px_ > rx + rr - 2 || py_ < ry - rr + 1 || py_ > ry + rr - 2) continue;
    u32 c = id < NPLAY ? pcolor[id] : enemy[id - NPLAY].state == S_COMBAT ? 0xFF3020FF : 0xFFB040FF;
    if (gmode == G_DM && id >= NPLAY) c = 0xD0D0D0FF;
    k64_rdp_set_prim_color(c);
    k64_rdp_fill_rect(px_ - 1, py_ - 1, px_ + 2, py_ + 2);
  }
}

static void hud_text(int v) {
  player_t *q = &pl[v];
  const k64_split_rect_t *r = &view_rect[v];
  int cx = (r->x0 + r->x1) / 2, cy = (r->y0 + r->y1) / 2;
  k64_text_printf(r->x1 - 84, r->y1 - 18, q->reload_t > 0.f ? 0xFFE040FF : 0xFFFFFFFF, q->reload_t > 0.f ? "RELOAD" : "%2d / %3d",
                  q->mag[q->slot], q->reserve[q->slot]);
  if (r->x1 - r->x0 >= 200) k64_text_printf(r->x1 - 84, r->y1 - 30, 0xC0C8D0FF, "%s", gun_geo[pweap(q)].name);
  if (q->dead_t > 0.f) k64_text_printf(cx - 28, cy - 10, 0xFFFFFFFF, gmode == G_HORDE ? "DOWN" : "YOU DIED");
  if (nplay > 1) k64_text_printf(r->x0 + 4, r->y0 + 4, pcolor[v], "P%d  K%d D%d", v + 1, q->kills, q->deaths);
}

// Free panel of the 3-player grid: overhead map or the score table.
static void panel_draw(void) {
  if (!has_panel) return;
  const k64_split_rect_t *r = &panel_rect;
  int pw = r->x1 - r->x0, ph = r->y1 - r->y0;
  k64_rdp_set_other_modes(K64_OM_1C_XLU);
  k64_rdp_set_combine(K64_CC_PRIM);
  k64_rdp_set_prim_color(0x0C1018FF);
  k64_rdp_fill_rect(r->x0, r->y0, r->x1, r->y1);
  if (!panel_scores) {
    // map: yard -40..40 m, north up, buildings grey, players in colour, soldiers red
    float k = (float)((pw < ph ? pw : ph) - 12) / 80.f;
    int mx = (r->x0 + r->x1) / 2, my = (r->y0 + r->y1) / 2 + 4;
    k64_rdp_set_prim_color(0x283038FF);
    k64_rdp_fill_rect(mx - (int)(40.f * k), my - (int)(40.f * k), mx + (int)(40.f * k), my + (int)(40.f * k));
    k64_rdp_set_prim_color(0x7A8088FF);
    for (int i = 0; i < nmapbox; i++) {
      int x0 = mx + (int)(mapbox[i][0] * k), z0 = my + (int)(mapbox[i][1] * k);
      int x1 = mx + (int)(mapbox[i][2] * k), z1 = my + (int)(mapbox[i][3] * k);
      if (x1 <= x0) x1 = x0 + 1;
      if (z1 <= z0) z1 = z0 + 1;
      k64_rdp_fill_rect(x0, z0, x1, z1);
    }
    for (int id = 0; id < NCOMBAT; id++) {
      if (!ent_alive(id)) continue;
      k64_vec3_t p = ent_pos(id);
      int x = mx + (int)(p.x * k), y = my + (int)(p.z * k);
      k64_rdp_set_prim_color(id < NPLAY ? pcolor[id] : gmode == G_DM ? 0xD0D0D0FF : 0xFF3020FF);
      k64_rdp_fill_rect(x - 1, y - 1, x + 2, y + 2);
    }
    k64_rmode_forget();
    k64_text_printf(r->x0 + 4, r->y0 + 3, 0xFFE040FF, "MAP");
    return;
  }
  k64_rmode_forget();
  // scores: kills, then fewer deaths
  int ids[NCOMBAT], n = 0;
  for (int id = 0; id < NCOMBAT; id++)
    if (id < NPLAY ? id < nplay : gmode == G_DM && id - NPLAY < nbots) ids[n++] = id;
  for (int i = 1; i < n; i++)
    for (int j = i; j > 0; j--) {
      int a = ids[j - 1], b = ids[j];
      int ka = *ent_kills(a), kb = *ent_kills(b);
      int da = a < NPLAY ? pl[a].deaths : enemy[a - NPLAY].deaths, db = b < NPLAY ? pl[b].deaths : enemy[b - NPLAY].deaths;
      if (kb > ka || (kb == ka && db < da)) { ids[j - 1] = b; ids[j] = a; } else break;
    }
  k64_text_printf(r->x0 + 4, r->y0 + 3, 0xFFE040FF, gmode == G_DM ? "FRAGS (TO %d)" : "SCORES", frag_limit);
  int y = r->y0 + 16;
  for (int i = 0; i < n && y < r->y1 - 18; i++, y += 10) {
    int id = ids[i];
    int d = id < NPLAY ? pl[id].deaths : enemy[id - NPLAY].deaths;
    k64_text_printf(r->x0 + 8, y, id < NPLAY ? pcolor[id] : 0xC0C0C0FF, "%-5s %3d %3d", ent_name(id), *ent_kills(id), d);
  }
  if (gmode == G_HORDE) k64_text_printf(r->x0 + 8, r->y1 - 14, 0xFF8060FF, "WAVE %d  LEFT %d", wave, wave_left);
}

// Game banners over the whole screen: winner, game over, next wave.
static void banners(void) {
  int cx = W / 2;
  if (over_t > 0.f) {
    if (play_kind == PLAY_MISSION) {
      if (winner == 0) k64_text_printf(cx - 64, 60, 0x80FF80FF, "MISSION COMPLETE");
      else k64_text_printf(cx - 56, 60, 0xFF6040FF, "MISSION FAILED");
    } else if (gmode == G_DM && winner >= 0) k64_text_printf(cx - 40, 60, winner < NPLAY ? pcolor[winner] : 0xFFFFFFFF, "%s WINS", ent_name(winner));
    else if (gmode == G_HORDE) k64_text_printf(cx - 64, 60, 0xFF6040FF, "GAME OVER  WAVE %d", wave);
  } else if (gmode == G_HORDE && wave_t > 0.f)
    k64_text_printf(cx - 48, 60, 0xFFE040FF, "WAVE %d IN %d", wave + 1, (int)wave_t + 1);
}

// ---- front end ---------------------------------------------------------------------------------
// Title over the attract game (solo patrol on autopilot), main menu, campaign (three missions on
// the depot at different hours and weather, a kill objective and three lives), multiplayer
// (deathmatch or horde, map variant, players, split, bots, frag limit, weapon), pause menu.
extern const u8 f_title[], f_menu[];
static k64_font_t font_title, font_menu;

typedef struct {
  const char *name, *where, *brief;
  float hour;
  u8 wx, target;
} mission_t;
static const mission_t missions[] = {
  { "IRON GATE", "Freight depot, 14:00, clear",
    "Insurgents hold the rail depot. Clear the yard, the warehouse and the catwalk.", 14.f, K64_WX_CLEAR, 8 },
  { "NIGHTFALL", "Freight depot, 23:00, fog",
    "Night raid under fog. The yard lamps are the only light; they know the ground.", 23.f, K64_WX_FOG, 12 },
  { "BLACK RAIN", "Freight depot, 18:00, storm",
    "A storm rolls in while they reinforce the depot. Barrels explode: use them.", 18.f, K64_WX_STORM, 15 },
};
#define NMISSION 3
static const char *const diff_names[] = { "RECRUIT", "REGULAR", "VETERAN" };
static const float diff_dmg[] = { 0.5f, 1.f, 1.8f };
static const char *const mp_modes[] = { "DEATHMATCH", "HORDE" };
static const struct { const char *name; float hour; u8 wx; } maps[] = {
  { "DEPOT - DAY", 13.f, K64_WX_CLEAR }, { "DEPOT - DUSK", 19.f, K64_WX_CLOUDY },
  { "DEPOT - NIGHT", 23.5f, K64_WX_CLEAR }, { "DEPOT - STORM", 16.f, K64_WX_STORM },
  { "DEPOT - SNOW", 11.f, K64_WX_SNOW },
};
static const char *const player_names[] = { "1", "2", "3", "4" };
static const char *const frag_names[] = { "5", "10", "20", "30" };
static const int frag_vals[] = { 5, 10, 20, 30 };
static const char *const bot_names[] = { "0", "1", "2", "3", "4", "5", "6" };
static const char *const panel_names[] = { "MAP", "SCORES" };
static int fe_mission, fe_diff = 1, fe_loadout, fe_mpmode, fe_map, fe_players = 1, fe_split, fe_bots = 3, fe_frags = 1,
           fe_weapon, fe_panel;
static int mission = -1, mission_kills;
static char card_text[320];

enum { ACT_BRIEF = FE_USER, ACT_MISSION, ACT_MATCH, ACT_RESULT_DONE };
enum { PAGE_MAIN, PAGE_CAMPAIGN, PAGE_MP, PAGE_COUNT };

static const k64_split_mode_t layouts_of[5][3] = {
  { K64_SPLIT_1 }, { K64_SPLIT_1 }, { K64_SPLIT_2H, K64_SPLIT_2V }, { K64_SPLIT_3GRID, K64_SPLIT_3TOP, K64_SPLIT_3LEFT },
  { K64_SPLIT_4 },
};
static const int nlayouts_of[5] = { 1, 1, 2, 3, 1 };

static const char *map_name(int v) { return maps[v].name; }
static const char *mission_name(int v) { return missions[v].name; }
static const char *gun_name(int v) { return gun_geo[v].name; }
static int gun_count(void) { return NPRIMARY; }
static int split_count(void) { return nlayouts_of[fe_players + 1]; }
static const char *split_name(int v) { return k64_split_name(layouts_of[fe_players + 1][v % split_count()]); }
static bool split_on(void) { return split_count() > 1; }
static bool dm_on(void) { return fe_mpmode == 0; }
static bool panel_on(void) { return fe_players == 2 && layouts_of[3][fe_split % 3] == K64_SPLIT_3GRID; }
static int bots_count(void) { return NENEMY + 1; }

static const fe_item_t main_items[] = {
  { "CAMPAIGN", .act = FE_PAGE(PAGE_CAMPAIGN), .help = "Three missions at the freight depot" },
  { "MULTIPLAYER", .act = FE_PAGE(PAGE_MP), .help = "1-4 players split screen, bots" },
  { "OPTIONS", .act = FE_OPTIONS, .help = "Graphics, effects, time and weather" },
  { "CONTROLS", .act = FE_USER + 10, .help = "Pad layout" },
  { "CREDITS", .act = FE_USER + 11 },
};
static const fe_item_t campaign_items[] = {
  { "MISSION", .name = mission_name, .n = NMISSION, .val = &fe_mission, .help = "Left / right: choose the operation" },
  { "DIFFICULTY", .opts = diff_names, .n = 3, .val = &fe_diff, .help = "Damage the enemy deals" },
  { "LOADOUT", .name = gun_name, .count = gun_count, .val = &fe_loadout, .help = "Primary weapon (pistol as sidearm)" },
  { "BRIEFING", .act = ACT_BRIEF, .help = "Read the orders and deploy" },
  { "BACK", .act = FE_BACK },
};
static const fe_item_t mp_items[] = {
  { "MODE", .opts = mp_modes, .n = 2, .val = &fe_mpmode, .help = "Free for all, or the waves together" },
  { "MAP", .name = map_name, .n = 5, .val = &fe_map, .help = "Freight depot: hour and weather" },
  { "PLAYERS", .opts = player_names, .n = 4, .val = &fe_players, .help = "Missing pads play on autopilot" },
  { "SPLIT", .name = split_name, .count = split_count, .val = &fe_split, .on = split_on },
  { "BOTS", .opts = bot_names, .count = bots_count, .val = &fe_bots, .on = dm_on },
  { "FRAG LIMIT", .opts = frag_names, .n = 4, .val = &fe_frags, .on = dm_on },
  { "WEAPON", .name = gun_name, .count = gun_count, .val = &fe_weapon },
  { "FREE PANEL", .opts = panel_names, .n = 2, .val = &fe_panel, .on = panel_on, .help = "3P grid: the fourth corner" },
  { "START MATCH", .act = ACT_MATCH },
  { "BACK", .act = FE_BACK },
};
static const fe_page_t pages[PAGE_COUNT] = {
  { "MAIN MENU", main_items, 5 },
  { "CAMPAIGN", campaign_items, 5 },
  { "MULTIPLAYER", mp_items, 10 },
};

static void set_world(float h, u32 type) {
  hour = h;
  wx.random = false;
  k64_weather_set(&wx, type, true);
}

// The attract game behind the title: solo patrol on autopilot.
static void attract_start(void) {
  play_kind = PLAY_ATTRACT;
  mission = -1;
  gmode = G_SOLO; nplay = 1; layout = K64_SPLIT_1; pilot_all = true; enemy_dmg = 1.f;
  weapon = GUN_CARBINE;
  game_start();
}

static void mission_start(void) {
  const mission_t *m = &missions[fe_mission];
  play_kind = PLAY_MISSION;
  mission = fe_mission;
  gmode = G_SOLO; nplay = 1; layout = K64_SPLIT_1; pilot_all = false;
  enemy_dmg = diff_dmg[fe_diff];
  weapon = fe_loadout;
  set_world(m->hour, m->wx);
  game_start();
  fe_play();
}

static void match_start(void) {
  play_kind = PLAY_MATCH;
  mission = -1;
  gmode = fe_mpmode ? G_HORDE : G_DM;
  nplay = fe_players + 1;
  layout = layouts_of[nplay][fe_split % nlayouts_of[nplay]];
  nbots = fe_bots;
  frag_limit = frag_vals[fe_frags];
  panel_scores = fe_panel == 1;
  pilot_all = false; enemy_dmg = 1.f;
  weapon = fe_weapon;
  set_world(maps[fe_map].hour, maps[fe_map].wx);
  game_start();
  fe_play();
}

// Campaign: the objective and the lives, checked every frame of a mission.
static void mission_check(void) {
  if (play_kind != PLAY_MISSION || over_t > 0.f) return;
  if (pl[0].kills >= missions[mission].target) { winner = 0; over_t = 4.f; }
  else if (pl[0].deaths >= 3) { winner = -1; over_t = 4.f; }
}

// A game ended (its banner timed out): the attract game starts over, a played one shows its card.
static void match_over(void) {
  if (play_kind == PLAY_ATTRACT) { game_start(); return; }
  if (play_kind == PLAY_MISSION) {
    const mission_t *m = &missions[mission];
    k64_snprintf(card_text, sizeof card_text, "%s\n\nHostiles neutralised: %d / %d\nLives lost: %d\nDifficulty: %s",
                 winner == 0 ? "Objective complete. Extraction is on its way." : "You were overrun. Regroup and try again.",
                 pl[0].kills, m->target, pl[0].deaths, diff_names[fe_diff]);
    fe_card(winner == 0 ? "MISSION COMPLETE" : "MISSION FAILED", card_text, ACT_RESULT_DONE, ACT_RESULT_DONE);
  } else {
    char *o = card_text, *e = card_text + sizeof card_text;
    if (gmode == G_DM) o += k64_snprintf(o, (u32)(e - o), "Winner: %s\n\n", winner >= 0 ? ent_name(winner) : "-");
    else o += k64_snprintf(o, (u32)(e - o), "The depot fell on wave %d.\n\n", wave);
    for (int p = 0; p < nplay && o < e; p++)
      o += k64_snprintf(o, (u32)(e - o), "P%d   kills %d   deaths %d\n", p + 1, pl[p].kills, pl[p].deaths);
    fe_card(gmode == G_DM ? "MATCH OVER" : "GAME OVER", card_text, ACT_RESULT_DONE, ACT_RESULT_DONE);
  }
  attract_start();
}

static void front_action(int act) {
  switch (act) {
  case ACT_BRIEF: {
    const mission_t *m = &missions[fe_mission];
    k64_snprintf(card_text, sizeof card_text, "%s\n%s\n\x02Objective:\x01 neutralise %d hostiles, 3 lives\n\x02Loadout:\x01 %s + pistol",
                 m->where, m->brief, m->target, gun_geo[fe_loadout].name);
    fe_card(m->name, card_text, ACT_MISSION, FE_NONE);
    break;
  }
  case ACT_MISSION: mission_start(); break;
  case ACT_MATCH: match_start(); break;
  case ACT_RESULT_DONE: fe_page(play_kind == PLAY_MISSION ? PAGE_CAMPAIGN : PAGE_MAIN); break;
  case FE_USER + 10:
    fe_card("CONTROLS", "Stick: move and turn     C left / right: strafe\nC up / down: look     Z: fire     R: aim\n"
            "A: jump     B: reload     START: pause\nL: graphics options", FE_NONE, FE_NONE);
    break;
  case FE_USER + 11:
    fe_card("CREDITS", "A kestrel64-sdk showcase. Level, soldiers and weapons modelled in Blender and baked for the "
            "kgfx RSP microcode. Split screen, bots, sky, weather and sound from the SDK kits.", FE_NONE, FE_NONE);
    break;
  case FE_RESTART:
    if (play_kind == PLAY_MISSION) mission_start(); else if (play_kind == PLAY_MATCH) match_start();
    break;
  case FE_QUIT: attract_start(); break;
  }
}

static void front_init(void) {
  K64_ASSERT(k64_font_from_blob(&font_title, f_title) && k64_font_from_blob(&font_menu, f_menu));
  fe_init(&(fe_cfg_t){ .title = "IRON VANGUARD", .tag = "MODERN COMBAT  -  FREIGHT DEPOT", .big = &font_title,
                       .body = &font_menu, .pages = pages, .npages = PAGE_COUNT, .accent = 0xE0A030FF, .w = W, .h = H });
}

// ---- main --------------------------------------------------------------------------------------
int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 3 });   // showcase "Buffers" row: double / triple
  k64_rdp_init();
  k64_text_init();
  front_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);
  list_buf = k64_mem_alloc(K64_ZONE_HEAP, LIST_N * sizeof(u64), 16);

  pool_v = k64_mem_alloc(K64_ZONE_TEX, POOL_Q * 4 * sizeof(k64_vtx_t), 16);
  cverts = k64_mem_alloc(K64_ZONE_HEAP, MAXCTRI * 3 * sizeof(k64_vec3_t), 16);
  cidx = k64_mem_alloc(K64_ZONE_HEAP, MAXCTRI * 3 * sizeof(u16), 16);
  colmem = k64_mem_alloc(K64_ZONE_HEAP, COLMEM, 16);
  K64_ASSERT(pool_v && cverts && cidx && colmem);
  k64_sky_init(&sky, UNIT, 150.f, 200);
  k64_weather_init(&wx, UNIT, 400, 0xF0F5u);
  k64_sky_update(&sky, 12.f, &wx.cur);                              // noon: palette tint = 1
  for (int c = 0; c < 3; c++) tint_ref[c] = (float)sky.amb[c] + (float)sky.key[c] * 0.7f;
  k64_glow_init(&glow, UNIT);
  k64_glow_batch_init(&glows, 320);
  k64_part_init(&parts, part_buf, NPART);
  k64_glow_batch_init(&flash_b, 4);
  u8 *blob[M_COUNT] = { t_grass, t_crate, t_metal, t_fence, t_facade, 0, 0 };
  for (int i = 0; i < M_COUNT; i++) {
    u32 flags = K64_MAT_FOG | K64_MAT_WRAP;
    if (i == M_FENCE) flags |= K64_MAT_CUTOUT | K64_MAT_TWO;
    if (blob[i]) K64_ASSERT(k64_tex_from_blob(&tex[i], blob[i]));
    if (i == M_POOL) k64_mat_init(&mats[i], &glow.pool, K64_MAT_ADD | K64_MAT_UNLIT);
    else k64_mat_init(&mats[i], blob[i] ? &tex[i] : 0, blob[i] ? flags : K64_MAT_FOG);
    geo_new(&geo[i], mat_cap[i], UNIT);
    k64_geo_tex(&geo[i], 32, 32);
    k64_geo_color(&geo[i], 255, 255, 255);
  }
  k64_mat_init(&barrel_mat, &tex[M_METAL], K64_MAT_FOG | K64_MAT_WRAP);
  geo_new(&barrel_g, PROP_BARREL_Q, UNIT);
  k64_geo_tex(&barrel_g, 32, 32);
  geo_new(&crate_g, PROP_CRATE_Q, UNIT);
  k64_geo_tex(&crate_g, 32, 32);
  prop_crate(&crate_g, &crate_nq);
  for (int c = 0; c < NCONT_COL; c++) {
    geo_new(&cont_g[c], PROP_CONTAINER_Q, UNIT);
    k64_geo_tex(&cont_g[c], 32, 32);
    prop_container(&cont_g[c], cont_rgb[c], &cont_nq[c]);
  }
  k64_decal_init(&decals, NDECAL, UNIT, 40.f, 0);
  decals.lift = 0.01f;
  level_load();
  build_world();
  build_props();
  bool built = col_need <= COLMEM && k64_colmesh_build(&mesh, cverts, cidx, (u16)ntri, 4.f, colmem, COLMEM);
  k64_dcache_writeback(pool_v, POOL_Q * 4 * sizeof(k64_vtx_t));
  u32 quads = 0;
  for (int m = 0; m < M_COUNT; m++) quads += geo[m].nq;
  k64_printf("[102] map %u quads, %u col tris (%u bytes), pool %u / %u\n", quads, ntri, col_need, pool_used, POOL_Q);

  // soldiers and player bodies: each gets its own copy of the blob (patched in place, own pose buffers)
  u32 bsize = (u32)(soldier_end - soldier);
  k64_model_matmode_t mode;
  k64_model_matmode_default(&mode);
  mode.om = K64_OM_1C_FOG_SHADE | K64_OM_ZBUF;   // 1-cycle fog: twice the fill rate of 2-cycle
  mode.cc_flat = K64_CC_FOG_SHADE;
  for (int k = 0; k < NENEMY + NPLAY; k++) {
    k64_model_t *mdl = k < NENEMY ? &enemy[k].m : &pl[k - NENEMY].body.m;
    u8 *copy = k64_mem_alloc(K64_ZONE_HEAP, bsize, 16);
    K64_ASSERT(copy);
    __builtin_memcpy(copy, soldier, bsize);
    k64_dcache_writeback(copy, bsize);
    K64_ASSERT(k64_model_load(mdl, copy));
    k64_model_set_matmode(mdl, &mode);
  }
  for (int c = 0; c < C_COUNT; c++) {
    clip_id[c] = k64_model_clip_find(&enemy[0].m, clip_names[c]);
    clip_nf[c] = clip_id[c] >= 0 ? k64_model_clip_frames(&enemy[0].m, (u32)clip_id[c]) : 0;
    if (clip_id[c] < 0) clip_id[c] = 0;
  }
  k64_model_pose_clip(&enemy[0].m, (u32)clip_id[C_IDLE], 0.f);
  upm = k64_model_joint(&enemy[0].m, 2)->m[3][1] / 1.5f;
  // first-person weapons: three copies per view (primary ping-pong + pistol), each big enough for
  // the largest blob; the baker scales each so its farthest coordinate (guns.h ext) is 4096 units
  u32 gsize = 0;
  for (int w = 0; w < GUN_COUNT; w++) {
    u32 n = (u32)(gun_blob[w][1] - gun_blob[w][0]);
    gsize = n > gsize ? n : gsize;
  }
  for (int p = 0; p < NPLAY; p++)
    for (int i = 0; i < 3; i++) {
      gunbuf[p][i] = k64_mem_alloc(K64_ZONE_HEAP, gsize, 16);
      K64_ASSERT(gunbuf[p][i]);
    }
  for (int p = 0; p < NPLAY; p++) {
    gun_load(p, 0, GUN_CARBINE);
    gun_load(p, 2, GUN_PISTOL);
  }
  for (int p = 0; p < NPLAY; p++) {
    enemy_t *b = &pl[p].body;
    b->clip = b->pclip = C_AIM;
    b->blend = 1.f;
    b->pos = V(spawn_xz[p][0], 0, spawn_xz[p][1]);
    enemy_pose(b);
  }

  make_sounds();
  selftest_cpu(built);
  k64_printf("[102] self-test cpu: %u failures / %u checks\n", fails, checks);
  k64_audio_init(RATE, FRAMES);
  audio_start();
  wx.random = true;
  sc_init(SC_FX_ALL & ~SC_REFLECT, W, H);
  sc.ov_y = 44;   // below the status lines, above the radar

  for (int p = 0; p < NPLAY; p++) k64_cam_fps_init(&pl[p].cam);
  game_start();
  float dt = 1.f / 30;
  u32 cpu_us = 0, rsp_us = 0, rsp_vtx = 0, rsp_tri = 0;
  u32 rdp_us = 0, rdp_pipe0 = DPC_PIPEBUSY & 0xFFFFFF;   // RDP pipeline busy time per frame (hardware counter)
  u32 rsp_t = 0;                       // wait time of the frame being finished
  const k64_surface_t *prev_fb = 0;   // frame in flight on the RSP / RDP
  u16 *prev_tgt = 0, prev_clear = 0;
  s16 *prev_abuf = 0;
  u32 prev_st = 0;
  int prev_nplay = 1;
  float prev_day = 0.f, prev_flare = 0.f;
  bool prev_flare_on = false;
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
    if (pad->pressed & K64_PAD_UP) {
      u32 nt = wx.random ? 0 : wx.type + 1;
      wx.random = nt >= K64_WX_COUNT;
      if (!wx.random) k64_weather_set(&wx, nt, false);
    }
    // Pipelined frame: the game logic below only touches CPU state (model poses are
    // double-buffered by k64_model, vertex data is written back in draw()), so it runs while
    // the RSP / RDP still draw the previous frame. Then wait for that list, finish its frame
    // (post, flare, HUD, show) and build what this frame's list reads (sky, pool, audio).
    bool flare_on = nplay == 1 && sc_on(SC_FLARE);

    // ---- players, soldiers, barrels, game rules (frozen while paused)
    if (fe_state() != FE_PAUSE) {
      shot_noise_t += dt;
      for (int p = 0; p < nplay; p++) {
        if (!k64_pads[p].present) pl[p].autopilot = true;
        player_update(p, p ? (fe_playing() ? &k64_pads[p] : &fe_none) : pad, dt);
      }
      for (int k = 0; k < NENEMY; k++)
        if (enemy[k].on) enemy_update(&enemy[k], k, dt);
      for (int i = 0; i < NBARREL; i++) {
        barrel_t *b = &barrel[i];
        if (b->alive && b->fuse >= 0.f && (b->fuse -= dt) < 0.f) explode(i);
        bool clear = true;
        for (int p = 0; p < nplay; p++) clear &= hdist(b->pos, pl[p].mv.pos) > 3.f;
        if (!b->alive && (b->respawn -= dt) <= 0.f && clear) { b->alive = true; b->hits = 0; b->fuse = -1.f; b->by = -1; }
      }
      part_update(dt);
      k64_decal_update(&decals, dt);
      for (int i = 0; i < NTRACER; i++) tracer[i].age += dt;
      if (tracer_next == 0) for (int i = 0; i < NTRACER; i++) tracer[i].age = 1.f;
      game_update(dt);
    }

    k64_weather_update(&wx, dt, pl[0].view.eye);
    {   // motion blur follows how fast the camera turns (one view only)
      static k64_vec3_t fwd0;
      k64_vec3_t fwd = V(pl[0].vmx.m[0][2], pl[0].vmx.m[1][2], pl[0].vmx.m[2][2]);
      sc.mblur = nplay == 1 ? sat((1.f - dot(fwd, fwd0)) * 400.f) * 0.5f : 0.f;
      fwd0 = fwd;
    }

    // ---- finish the previous frame: its last view's list is still in flight
    u32 t1 = k64_count();
    if (prev_fb) {
      u32 st = prev_st | k64_kgfx_wait();
      rsp_t += k64_count() - t1;
      rsp_vtx += k64_kgfx_vtx_count();
      rsp_tri += k64_kgfx_tri_count();
      rsp_us = K64_US(rsp_t);
      k64_tex_tmem_forget();
      k64_rmode_forget();
      if (prev_abuf) k64_audio_submit(prev_abuf);
      if (prev_nplay > 1) k64_split_scissor_full(W, H);
      if (st) k64_printf("[102] kgfx status %x\n", st);
      if (frame == 1) {   // the first scene, before the post chain
        k64_surface_t scr = *prev_fb;
        scr.pixels = prev_tgt;
        k64_rdp_wait_idle();
        k64_dcache_invalidate(prev_tgt, prev_fb->stride * prev_fb->height);
        if (prev_day > 0.6f && prev_nplay == 1) check_frame(&scr, prev_clear);
        else k64_printf("[102] frame check skipped (night / split)\n");
        k64_printf("[102] self-test %s (%u failures / %u checks)\n", fails ? "FAIL" : "PASS", fails, checks);
      }

      sc_post(prev_fb);
      if (prev_flare_on) k64_flare_draw(&flare, &glow, prev_flare, W, H);
      k64_tex_tmem_forget();
      // ---- HUD per view, free panel, seams, banners, menus
      k64_rdp_set_other_modes(K64_OM_1C_XLU);
      k64_rdp_set_combine(K64_CC_PRIM);
      bool hud = fe_state() == FE_PLAY || fe_state() == FE_PAUSE;   // none behind the title and menus
      for (int v = 0; hud && v < nplay; v++) hud_rects(v);
      if (nplay > 1) k64_split_borders(layout, W, H, 0x101010FF);
      if (hud) panel_draw();
      k64_rmode_forget();
      for (int v = 0; hud && v < nplay; v++) hud_text(v);
      if (nplay == 1) {
        int hh = (int)hour, mm = (int)((hour - (float)hh) * 60.f);
        if (sc.show_fps) k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  102 fps  %s", fails ? "FAIL" : "PASS");
        if (!hud) {
        } else if (play_kind == PLAY_MISSION)
          k64_text_printf(8, 20, 0xFFE040FF, "%02d:%02d %s  %d/%d  LIVES %d", hh, mm, missions[mission].name, pl[0].kills,
                          missions[mission].target, 3 - pl[0].deaths);
        else if (gmode == G_SOLO)
          k64_text_printf(8, 20, 0xFFE040FF, "%02d:%02d %s%s  kills %d", hh, mm, k64_wx_names[wx.type], wx.random ? " (rnd)" : "", pl[0].kills);
        else if (gmode == G_DM)
          k64_text_printf(8, 20, 0xFFE040FF, "%02d:%02d DEATHMATCH  frags %d / %d", hh, mm, pl[0].kills, frag_limit);
        else
          k64_text_printf(8, 20, 0xFFE040FF, "%02d:%02d HORDE  wave %d  left %d  kills %d", hh, mm, wave, wave_left, pl[0].kills);
        if (sc.show_fps) {
          k64_text_printf(8, 32, 0xC0E0FFFF, "tris %4u  verts %4u", rsp_tri, rsp_vtx);
          k64_text_printf(8, 44, 0xC0E0FFFF, "cpu %2u.%u  rsp %2u.%u  rdp %2u.%u ms", cpu_us / 1000, cpu_us / 100 % 10, rsp_us / 1000,
                          rsp_us / 100 % 10, rdp_us / 1000, rdp_us / 100 % 10);
        }
      }
      if (hud) banners();
      fe_draw();
      sc.cpu_us = cpu_us;
      sc.rsp_us = rsp_us;
      sc_overlay();
      if ((frame & 63) == 0)
        k64_printf("[102] frame %u %s %dp pos %d,%d,%d hp %d kills %d deaths %d wave %d %s q %u cpu %u us rsp %u us post %u us rdp %u us fps %d vtx %u tri %u\n",
                   frame - 1, gmode_names[gmode], nplay, (int)pl[0].mv.pos.x, (int)pl[0].mv.pos.y, (int)pl[0].mv.pos.z, (int)pl[0].hp,
                   pl[0].kills, pl[0].deaths, wave, k64_wx_names[wx.type], drawn_q, cpu_us, rsp_us, sc.post_us, rdp_us, (int)sc.fps, rsp_vtx, rsp_tri);
    }
    // Triple buffering: this frame's target is known before frame N is shown. Attach it now and
    // clear it once the sky is updated, behind frame N's commands, unless the lens flare still has
    // to read frame N's depth.
    const k64_surface_t *fb = NULL;
    u16 *tgt = NULL;
    u16 clear16 = 0;
    bool flare_test = prev_fb && flare_on && prev_flare_on;
    if (prev_fb && !flare_test && (fb = k64_display_next(prev_fb))) {
      tgt = sc_target(fb);
      k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, tgt, zbuf);
    }
    k64_rdp_flush();   // the RDP finishes frame N while the CPU prepares and builds this one
    k64_pad_poll_end();
    u32 t2 = k64_count();

    // ---- what this frame's list reads: sky, pool, audio (the previous list is done)
    // the previous frame's depth is in zbuf: test the sun against it before the clear (1P only)
    float flare_str = sat(sky.sun.y * 4.f) * (1.f - wx.cur.overcast);
    if (flare_test) {   // frame N's depth, before this frame's clear
      k64_rdp_wait_idle();
      k64_flare_update(&flare, &prev_vp, sky.sun, zbuf, W, H, dt);
    }
    k64_sky_wind(&sky, dt);
    k64_sky_update(&sky, hour, &wx.cur);
    level_tint();
    float night = 1.f - sky.day;
    lamp_k = sat(night * 1.6f - 0.2f + wx.cur.fog * 0.4f);
    int fog0, fog1;
    k64_weather_fog(&wx, FOG0, FOG1, &fog0, &fog1);
    pool_colors();
    s16 *abuf = k64_audio_next();
    if (abuf) {
      s16 wv = (s16)(600.f + 2500.f * wx.cur.overcast), rv = (s16)(6000.f * wx.cur.rain);
      k64_voice_volume(&mixer.v[V_WIND], wv, wv, FRAMES);
      k64_voice_volume(&mixer.v[V_RAIN], rv, rv, FRAMES);
      k64_mixer_build(&mixer, recs, MAXREC, abuf, FRAMES);
    }

    // ---- one kgfx list per view, run back to back; the last one is finished next frame. With the
    // target attached above, the first list is built while the RDP still draws frame N (the
    // weapon's depth band reads the attached images).
    drawn_q = 0;
    for (int k = 0; k < NENEMY; k++) enemy[k].drawn = false;
    for (int p = 0; p < NPLAY; p++) pl[p].body.drawn = false;
    k64_kgfx_list_t vl;
    if (fb) {
      clear16 = k64_rgba16(sky.fog[0], sky.fog[1], sky.fog[2], 255);
      k64_rdp_clear_z();   // the sky dome and the ground cover every pixel: no colour clear
      k64_rdp_flush();
      draw(&vl, 0, fog0, fog1, abuf != NULL, recs);
    }
    if (prev_fb) {   // frame N done on the RDP: show it
      k64_rdp_wait_idle();
      u32 pipe = DPC_PIPEBUSY & 0xFFFFFF;
      rdp_us = ((pipe - rdp_pipe0) & 0xFFFFFF) * 4u / 250u;   // 62.5 MHz cycles
      rdp_pipe0 = pipe;
      k64_display_show(prev_fb);
    }
    bool built = fb != NULL;
    if (!fb) {
      fb = k64_display_acquire();
      clear16 = k64_rgba16(sky.fog[0], sky.fog[1], sky.fog[2], 255);
      tgt = sc_target(fb);
      k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, tgt, zbuf);
      k64_rdp_clear_z();   // the sky dome and the ground cover every pixel: no colour clear
    } else {
      const k64_surface_t *a = k64_display_acquire();
      K64_ASSERT(a == fb);
      (void)a;
    }
    k64_rdp_set_fog_color(k64_sky_fog_rgba(&sky));
    u32 st = 0;
    rsp_t = 0;
    rsp_vtx = rsp_tri = 0;
    for (int v = 0; v < nplay; v++) {
      if (v || !built) draw(&vl, v, fog0, fog1, abuf && v == 0, recs);
      draw_kick(&vl);
      if (v == nplay - 1) break;   // kicked, in flight
      u32 tw = k64_count();
      st |= k64_kgfx_wait();
      rsp_t += k64_count() - tw;
      rsp_vtx += k64_kgfx_vtx_count();
      rsp_tri += k64_kgfx_tri_count();
      k64_tex_tmem_forget();
      k64_rmode_forget();
    }
    cpu_us = K64_US(t1 - t0) + K64_US(k64_count() - t2 - rsp_t);
    prev_fb = fb;
    prev_tgt = tgt;
    prev_abuf = abuf;
    prev_st = st;
    prev_nplay = nplay;
    prev_clear = clear16;
    prev_day = sky.day;
    prev_vp = pl[0].viewproj;
    prev_flare = flare_str;
    prev_flare_on = flare_on;
  }
}
