// Demo 103 — third person shooter (showcase): a town square at dusk ringed by plastered and
// brick houses with tiled gable roofs, a church with a bell tower, a fountain spraying water, a
// market with striped awnings, plane trees, parked cars, lamps and cover (barriers, sandbags,
// crates, explosive barrels). The player is a skinned soldier in navy (same rig as demo 102's
// enemies, own colours, seven clips cross-faded) followed by the over-the-shoulder camera of
// k64/cam/tps.h, pulled in by the collision mesh so walls never hide him; aiming (R) zooms over
// the shoulder and turns him to the crosshair. Shots are traced twice: from the camera through
// the crosshair to find the aim point, then from the rifle's muzzle to it (corners block). Six
// enemy soldiers patrol, see, chase, shoot and die. Same kits as demo 102: k64/geo.h chunks drawn
// behind a frustum test, k64/col/mesh.h, sky with time of day and weather, glows (muzzle flashes,
// sparks, spray, lit windows and lamps at night), decals, RSP-mixed sound.
//
// Controls: stick move (camera relative; full tilt runs), C buttons orbit the camera, R aim,
// Z fire, A jump, B reload, D-pad left / right time of day, D-pad up weather, START pause,
// L graphics options.
//
// Front end (../common/front.h): title screen "LAST STAND" over the attract game (the hero on
// autopilot), main menu, story (three missions in the square at other hours and weather, a kill
// objective, three lives, difficulty scales the damage enemies deal), survival (endless, score =
// kills until three deaths or the time limit) and result cards.
//
// Self-test (CPU): the collision mesh is built, the church steps climb, a house front stops the
// player, ground and wall rays, a house blocks the line of sight and the square does not, the
// camera is pulled in by a wall, hit spheres, soldier and hero clips, gun sound; on the first
// frame the hero is on screen and the square is drawn.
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
#include <k64/rdpmode.h>
#include "../common/showcase.h"
#include "../common/front.h"
#include "../common/props.h"

#define W        320
#define H        240
#define UNIT     32.f                      // model units per metre (+-1024 m)
#define NEAR     0.2f
#define FAR      200.f
#define FOG0     60
#define FOG1     190
#define CS       16.f                      // soldiers: clip space scaled up (w precision)
#define NENEMY   6
#define NBARREL  6
#define NPART    192
#define NDECAL   48
#define NTRACER  16
#define NWIN     40
#define NCH      160                       // 12 x 12 square cells of 8 m + 16 outer sectors
#ifndef START_HOUR
#define START_HOUR 17.f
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

extern u8 t_paving[], t_plaster[], t_brick[], t_roof[], t_grass[], t_crate[], t_metal[], t_bark[], t_leaves[];
extern u8 soldier[], soldier_end[], hero_glb[], hero_glb_end[];

static k64_sky_t sky;
static k64_weather_t wx;
static k64_glow_t glow;
static k64_flare_t flare;   // quality mode
static k64_glow_batch_t glows;
static k64_viewport_t vp K64_ALIGN(16), vp_u K64_ALIGN(16);
#define LIST_WORDS 16384
static u64 *list_buf;                     // LIST_WORDS, heap (bank 0 holds the chunk tables)
// Emboss bump variants of the brick and plaster materials (quality option SC_BUMP): RGBA32
// colour + height textures, the per-quad offset blocks of one view in emb_cmds.
#define EMB_WORDS 1536
static u32 h_brick[32 * 32] K64_ALIGN(8), h_plas[32 * 32] K64_ALIGN(8);
static k64_tex_t ht_brick, ht_plas;
static u64 emb_cmds[EMB_WORDS] K64_ALIGN(16);
static u32 emb_n;
static k64_vec3_t emb_light;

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
enum { M_PAVE, M_PLASTER, M_BRICK, M_ROOF, M_GRASS, M_CRATE, M_METAL, M_BARK, M_LEAVES, M_SOLID, M_DETAIL, M_CLOTH, M_PAINT,
       M_GLASS, M_WATER, M_POOL, M_COUNT };
static const u16 mat_cap[M_COUNT] = { 90, 420, 120, 320, 90, 90, 8, 60, 24, 570, 1100, 48, 120, 40, 16, 110 };
static k64_tex_t tex[M_COUNT];
static k64_mat_t mats[M_COUNT], barrel_mat;
static k64_geo_t geo[M_COUNT], barrel_g, crate_g, lamp_g, bench_g[4];   // props (props.h), one bench per quarter turn
static k64_decal_t decals, shadows;       // bullet holes (ring, fade after 40 s), blob shadows (per frame)
#define POOL_Q 3900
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
#define MAXCTRI 1800
static k64_vec3_t *cverts;
static u16 *cidx;
static u32 ntri;
static k64_colmesh_t mesh;
#define COLMEM (200 * 1024)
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
  if (x > -48.f && x < 48.f && z > -48.f && z < 48.f) return (int)((z + 48.f) / 8.f) * 12 + (int)((x + 48.f) / 8.f);
  int s = (int)((k64_atan2f(z, x) + K64_PI) / (2.f * K64_PI) * 16.f);
  return 144 + (s < 0 ? 0 : s > 15 ? 15 : s);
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

static void col_box(k64_vec3_t lo, k64_vec3_t hi, u32 faces) {
  if (!col_pass()) return;
  if (faces & K64_GEO_PX) cquad(V(hi.x, lo.y, lo.z), V(hi.x, lo.y, hi.z), V(hi.x, hi.y, hi.z), V(hi.x, hi.y, lo.z), V(1, 0, 0));
  if (faces & K64_GEO_NX) cquad(V(lo.x, lo.y, lo.z), V(lo.x, lo.y, hi.z), V(lo.x, hi.y, hi.z), V(lo.x, hi.y, lo.z), V(-1, 0, 0));
  if (faces & K64_GEO_PZ) cquad(V(lo.x, lo.y, hi.z), V(hi.x, lo.y, hi.z), V(hi.x, hi.y, hi.z), V(lo.x, hi.y, hi.z), V(0, 0, 1));
  if (faces & K64_GEO_NZ) cquad(V(lo.x, lo.y, lo.z), V(hi.x, lo.y, lo.z), V(hi.x, hi.y, lo.z), V(lo.x, hi.y, lo.z), V(0, 0, -1));
  if (faces & K64_GEO_PY) cquad(V(lo.x, hi.y, lo.z), V(hi.x, hi.y, lo.z), V(hi.x, hi.y, hi.z), V(lo.x, hi.y, hi.z), V(0, 1, 0));
  if (faces & K64_GEO_NY) cquad(V(lo.x, lo.y, lo.z), V(hi.x, lo.y, lo.z), V(hi.x, lo.y, hi.z), V(lo.x, lo.y, hi.z), V(0, -1, 0));
}
// Upright prism of `sides` around c, radius r, height h: walls and top.
static void col_cyl(k64_vec3_t c, float r, float h, int sides) {
  if (!col_pass()) return;
  for (int i = 0; i < sides; i++) {
    float a0 = 2.f * K64_PI * (float)i / sides, a1 = 2.f * K64_PI * (float)(i + 1) / sides;
    k64_vec3_t p0 = V(c.x + k64_cosf(a0) * r, c.y, c.z + k64_sinf(a0) * r), p1 = V(c.x + k64_cosf(a1) * r, c.y, c.z + k64_sinf(a1) * r);
    k64_vec3_t out = V(k64_cosf((a0 + a1) * 0.5f), 0, k64_sinf((a0 + a1) * 0.5f));
    cquad(p0, p1, V(p1.x, c.y + h, p1.z), V(p0.x, c.y + h, p0.z), out);
    k64_vec3_t t0 = V(p0.x, c.y + h, p0.z), t1 = V(p1.x, c.y + h, p1.z), tc = V(c.x, c.y + h, c.z);
    if (dot(k64_vec3_cross(sub(t1, tc), sub(t0, tc)), V(0, 1, 0)) > 0.f) ctri(tc, t1, t0);
    else ctri(tc, t0, t1);
  }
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
static void color(int m, u8 r, u8 g, u8 b) {
  k64_geo_color(&geo[m], r, g, b);
  if (m == M_SOLID) k64_geo_color(&geo[M_DETAIL], r, g, b);   // facade() pieces take the same colour
}
static void gable(k64_vec3_t lo, k64_vec3_t hi, float h, float ov, bool along_x) {
  if (!vis_pass((lo.x + hi.x) * 0.5f, (lo.z + hi.z) * 0.5f)) return;
  k64_geo_gable(&geo[M_ROOF], lo, hi, h, ov, along_x, 3.f, 2.f);
  grow(V(lo.x - ov, lo.y, lo.z - ov));
  grow(V(hi.x + ov, hi.y + h, hi.z + ov));
}

// ---- map ---------------------------------------------------------------------------------------
// Square x/z -36..36; house rows 8 m deep on its four sides (fronts at +-36), church and bell
// tower in the north row, fountain in the middle.
#define NLAMP 8
#define LAMP_H 4.f   // pole top
static const float lamp_xz[NLAMP][2] = { { 9, 9 }, { -9, 9 }, { 9, -9 }, { -9, -9 }, { 28, 0 }, { -28, 0 }, { 6, -33 }, { -6, -33 } };
static k64_vec3_t lamp_head[NLAMP];
static const float tree_xz[][2] = { { 20, 16 }, { -20, 16 }, { 20, -16 }, { -20, -16 }, { 8, 20 }, { -8, 20 }, { 8, -20 }, { -8, -20 } };
static const float stall_xz[4][2] = { { 31, -16 }, { 31, -4 }, { -31, 8 }, { -31, 20 } };
static const u8 stall_col[4][3] = { { 200, 40, 36 }, { 40, 90, 170 }, { 40, 140, 70 }, { 220, 170, 40 } };
static const float car_x[3] = { -24.f, -14.f, 20.f };
static const u8 car_col[3][3] = { { 180, 30, 30 }, { 230, 225, 215 }, { 40, 80, 160 } };
static const k64_geo_prof_t sedan[] = {
  { -2.20f, 0.32f, 0.72f, 0.74f, 0.84f },
  { -1.95f, 0.26f, 0.84f, 0.88f, 0.84f },
  { -1.15f, 0.26f, 0.88f, 0.94f, 0.80f },   // rear window from here
  { -0.55f, 0.26f, 0.92f, 1.38f, 0.66f },   // roof
  { 0.45f, 0.26f, 0.92f, 1.40f, 0.66f },    // windscreen from here
  { 1.20f, 0.26f, 0.88f, 0.94f, 0.80f },    // bonnet
  { 2.05f, 0.30f, 0.74f, 0.80f, 0.82f },
  { 2.25f, 0.36f, 0.58f, 0.64f, 0.78f },    // nose
};
static const u8 plaster_col[5][3] = { { 236, 204, 150 }, { 226, 160, 128 }, { 240, 230, 204 }, { 172, 192, 206 }, { 214, 184, 118 } };
static k64_vec3_t win_pos[NWIN];
static u32 nwin;

static float side_sign(int side) { return side == 0 || side == 2 ? -1.f : 1.f; }   // 0 N, 1 S, 2 W, 3 E
// Flat piece on a front (plane 36 m out on `side`): u0..u1 along the row, y0..y1, `out` metres
// towards the square.
static void facade(int side, float u0, float u1, float y0, float y1, float out) {
  float s = side_sign(side), f = 36.f * s, d = f - s * out;
  k64_vec3_t lo, hi;
  u32 face;
  if (side < 2) { lo = V(u0, y0, minf(f, d)); hi = V(u1, y1, maxf(f, d)); face = s < 0.f ? K64_GEO_PZ : K64_GEO_NZ; }
  else { lo = V(minf(f, d), y0, u0); hi = V(maxf(f, d), y1, u1); face = s < 0.f ? K64_GEO_PX : K64_GEO_NX; }
  vis_box(M_DETAIL, lo, hi, face, 1.f);
}
static k64_vec3_t front_point(int side, float u, float y, float out) {
  float d = 36.f * side_sign(side) * (1.f - out / 36.f);
  return side < 2 ? V(u, y, d) : V(d, y, u);
}

static void house(int side, float u0, float u1, float h, int k) {
  float s = side_sign(side), dl = minf(36.f * s, 44.f * s), dh = maxf(36.f * s, 44.f * s);
  bool ax = side < 2;
  k64_vec3_t lo = ax ? V(u0, 0, dl) : V(dl, 0, u0), hi = ax ? V(u1, h, dh) : V(dh, h, u1);
  int m = k % 3 == 1 ? M_BRICK : M_PLASTER;
  const u8 *c = plaster_col[k % 5];
  color(M_PLASTER, c[0], c[1], c[2]);
  wbox(m, lo, hi, m == M_BRICK ? 2.f : 3.f);
  color(M_PLASTER, 255, 255, 255);
  gable(V(lo.x, h, lo.z), V(hi.x, h, hi.z), 2.4f, 0.4f, ax);
  // front: plinth, door, windows (frame + glass) on every floor
  float w = u1 - u0;
  color(M_SOLID, 118, 110, 100);
  facade(side, u0, u1, 0.f, 0.5f, 0.03f);
  int nw = (int)(w / 2.6f), floors = (int)((h - 0.5f) / 3.f), door = nw / 2;
  if (nw < 2) nw = 2;
  for (int f = 0; f < floors; f++)
    for (int i = 0; i < nw; i++) {
      float uc = u0 + w * ((float)i + 0.5f) / (float)nw, y = 1.f + 3.f * (float)f;
      bool lit = rnd() < 0.3f;
      if (f == 0 && i == door) {
        color(M_SOLID, 236, 232, 222);
        facade(side, uc - 0.75f, uc + 0.75f, 0.f, 2.5f, 0.04f);
        color(M_SOLID, 96, 60, 36);
        facade(side, uc - 0.6f, uc + 0.6f, 0.f, 2.35f, 0.07f);
        continue;
      }
      color(M_SOLID, 236, 232, 222);
      facade(side, uc - 0.62f, uc + 0.62f, y - 0.12f, y + 1.62f, 0.04f);
      color(M_SOLID, f == 0 ? 60 : 44, f == 0 ? 70 : 52, f == 0 ? 82 : 66);
      facade(side, uc - 0.5f, uc + 0.5f, y, y + 1.5f, 0.07f);
      if (f > 0) {                                   // shutters
        color(M_SOLID, 50, 96, 64);
        facade(side, uc - 1.0f, uc - 0.64f, y, y + 1.5f, 0.05f);
        facade(side, uc + 0.64f, uc + 1.0f, y, y + 1.5f, 0.05f);
      }
      if (col_pass() && lit && nwin < NWIN) win_pos[nwin++] = front_point(side, uc, y + 0.75f, 0.3f);
    }
}
static void row(int side, float a, float b, int *k) {
  for (float u = a; u < b - 0.1f;) {
    float w = 7.f + rnd() * 4.f;
    if (b - u - w < 5.f) w = b - u;
    float h = rnd() < 0.5f ? 6.5f : 9.5f;
    house(side, u, u + w, h, (*k)++);
    u += w;
  }
}

// Crates and benches are prop instances (draw_props); the map only records them and their collision.
#define NCRATE 8
#define NBENCH 4
static k64_vec3_t crate_at[NCRATE], bench_at[NBENCH];
static u8 bench_dir[NBENCH];
static u32 ncrate, nbench;
static void crate(float x, float z, float y) {
  col_box(V(x - 0.6f, y, z - 0.6f), V(x + 0.6f, y + 1.2f, z + 0.6f), K64_GEO_SIDES | K64_GEO_PY);
  if (col_pass() && ncrate < NCRATE) crate_at[ncrate++] = V(x, y, z);
}
// Bench 1.8 m long; dir = quarter turns (0: along x facing -z, 1: along z facing -x).
static void bench(float x, float z, int dir) {
  float hx = dir & 1 ? 0.3f : 0.9f, hz = dir & 1 ? 0.9f : 0.3f;
  col_box(V(x - hx, 0, z - hz), V(x + hx, 0.9f, z + hz), K64_GEO_SIDES | K64_GEO_PY);
  if (col_pass() && nbench < NBENCH) { bench_at[nbench] = V(x, 0, z); bench_dir[nbench++] = (u8)dir; }
}

static void build_map(void) {
  u32 save = rng;
  // ground: paving square (12 m tiles, 24 m collision quads), grass outside
  for (int iz = 0; iz < 8; iz++)
    for (int ix = 0; ix < 8; ix++) {
      float x0 = -48.f + 12.f * ix, z0 = -48.f + 12.f * iz;
      floor_q(M_PAVE, x0, z0, x0 + 12.f, z0 + 12.f, 0.f, 4.f);
    }
  for (int iz = 0; iz < 4; iz++)
    for (int ix = 0; ix < 4; ix++) col_floor(-48.f + 24.f * ix, -48.f + 24.f * iz, -24.f + 24.f * ix, -24.f + 24.f * iz, 0.f);
  for (int iz = 0; iz < 9; iz++)
    for (int ix = 0; ix < 9; ix++) {
      if (ix >= 3 && ix <= 5 && iz >= 3 && iz <= 5) continue;
      float x0 = -144.f + 32.f * ix, z0 = -144.f + 32.f * iz;
      floor_q(M_GRASS, x0, z0, x0 + 32.f, z0 + 32.f, -0.02f, 8.f);
    }
  // skyline: the rest of the town 70..140 m out (no collision)
  rng = 0xBEEF5u;
  for (int i = 0; i < 18; i++) {
    float a = (float)i / 18.f * 2.f * K64_PI + rnd() * 0.2f, d = 75.f + rnd() * 50.f;
    float x = k64_sinf(a) * d, z = k64_cosf(a) * d, w = 8.f + rnd() * 10.f, h = 8.f + rnd() * 14.f;
    u8 c = (u8)(90 + rnd() * 40);
    color(M_SOLID, c, (u8)(c - 8), (u8)(c - 18));
    vis_box(M_SOLID, V(x - w, 0.f, z - w * 0.6f), V(x + w, h, z + w * 0.6f), K64_GEO_ALL & ~K64_GEO_NY, 4.f);
    gable(V(x - w, h, z - w * 0.6f), V(x + w, h, z + w * 0.6f), 3.f, 0.3f, true);
  }
  // house rows (corners: plain blocks), church and tower in the north row
  rng = 0x51A7Eu;
  int k = 0;
  row(0, -36.f, -8.f, &k);
  row(0, 13.f, 36.f, &k);
  row(1, -36.f, 36.f, &k);
  row(2, -36.f, 36.f, &k);
  row(3, -36.f, 36.f, &k);
  for (int i = 0; i < 4; i++) {
    float x = i & 1 ? 36.f : -44.f, z = i & 2 ? 36.f : -44.f;
    color(M_PLASTER, 222, 196, 160);
    wbox(M_PLASTER, V(x, 0, z), V(x + 8.f, 9.5f, z + 8.f), 3.f);
    gable(V(x, 9.5f, z), V(x + 8.f, 9.5f, z + 8.f), 2.4f, 0.4f, true);
  }
  color(M_PLASTER, 214, 202, 180);
  wbox(M_PLASTER, V(-8.f, 0, -58.f), V(8.f, 12.f, -36.f), 3.f);
  gable(V(-8.f, 12.f, -58.f), V(8.f, 12.f, -36.f), 5.f, 0.5f, false);
  wbox(M_PLASTER, V(8.f, 0, -44.f), V(13.f, 19.f, -36.f), 3.f);
  gable(V(8.f, 19.f, -44.f), V(13.f, 19.f, -36.f), 3.f, 0.3f, false);
  color(M_PLASTER, 255, 255, 255);
  color(M_SOLID, 96, 60, 36);
  facade(0, -1.6f, 1.6f, 0.45f, 5.f, 0.06f);                         // church door
  color(M_SOLID, 236, 232, 222);
  facade(0, -1.4f, 1.4f, 7.f, 9.8f, 0.04f);                          // rose window
  facade(0, -5.4f, -4.4f, 2.f, 7.f, 0.04f);
  facade(0, 4.4f, 5.4f, 2.f, 7.f, 0.04f);
  color(M_SOLID, 60, 64, 96);
  facade(0, -1.2f, 1.2f, 7.3f, 9.5f, 0.07f);
  facade(0, -5.2f, -4.6f, 2.2f, 6.8f, 0.07f);
  facade(0, 4.6f, 5.2f, 2.2f, 6.8f, 0.07f);
  color(M_SOLID, 30, 28, 30);
  facade(0, 9.3f, 11.7f, 15.f, 17.6f, 0.04f);                        // belfry
  color(M_SOLID, 236, 230, 210);
  facade(0, 9.5f, 11.5f, 11.f, 13.f, 0.04f);                         // clock
  color(M_SOLID, 30, 28, 30);
  facade(0, 10.45f, 10.55f, 12.f, 12.8f, 0.07f);
  facade(0, 10.45f, 11.2f, 11.95f, 12.05f, 0.07f);
  for (int i = 0; i < 3; i++) {                                     // church steps
    color(M_PLASTER, 190, 184, 170);
    wbox(M_PLASTER, V(-4.f, 0, -36.f), V(4.f, 0.15f * (float)(i + 1), -33.5f - 0.5f * (float)i), 1.f);
  }
  color(M_PLASTER, 255, 255, 255);
  // fountain: basin, water, column with a bowl
  color(M_PLASTER, 200, 194, 180);
  if (vis_pass(0.f, 0.f)) {
    k64_geo_cyl(&geo[M_PLASTER], V(0, 0, 0), 3.2f, 3.2f, 0.6f, 14, 6.f, 0.4f, false);
    k64_geo_cyl(&geo[M_PLASTER], V(0, 0, 0), 0.35f, 0.3f, 2.3f, 8, 1.f, 1.f, false);
    k64_geo_cyl(&geo[M_PLASTER], V(0, 1.9f, 0), 1.0f, 1.3f, 0.3f, 10, 2.f, 0.2f, true);
    k64_geo_disc(&geo[M_WATER], V(0, 0.5f, 0), 3.15f, 14, true);
    grow(V(-3.3f, 0.f, -3.3f));
    grow(V(3.3f, 2.4f, 3.3f));
  }
  col_cyl(V(0, 0, 0), 3.2f, 0.6f, 12);
  col_cyl(V(0, 0, 0), 0.4f, 2.3f, 6);
  color(M_PLASTER, 255, 255, 255);
  // trees: trunk and crossed leaves
  for (u32 i = 0; i < K64_ARRAY_LEN(tree_xz); i++) {
    float x = tree_xz[i][0], z = tree_xz[i][1];
    if (vis_pass(x, z)) {
      k64_geo_cyl(&geo[M_BARK], V(x, 0, z), 0.25f, 0.18f, 3.2f, 6, 1.f, 2.f, false);
      k64_geo_cross(&geo[M_LEAVES], V(x, 1.8f, z), 5.5f, 5.5f);
      grow(V(x - 2.8f, 0, z - 2.8f));
      grow(V(x + 2.8f, 7.3f, z + 2.8f));
    }
    col_box(V(x - 0.25f, 0, z - 0.25f), V(x + 0.25f, 3.f, z + 0.25f), K64_GEO_SIDES);
  }
  // market stalls: table of produce crates, posts, striped awning
  for (int i = 0; i < 4; i++) {
    float x = stall_xz[i][0], z = stall_xz[i][1];
    wbox(M_CRATE, V(x - 0.5f, 0, z - 1.4f), V(x + 0.5f, 0.9f, z + 1.4f), 0.9f);
    static const u8 fruit[3][3] = { { 230, 120, 30 }, { 190, 30, 30 }, { 120, 170, 40 } };
    for (int j = 0; j < 3; j++) {
      color(M_SOLID, fruit[(i + j) % 3][0], fruit[(i + j) % 3][1], fruit[(i + j) % 3][2]);
      vis_box(M_SOLID, V(x - 0.4f, 0.9f, z - 1.3f + 0.9f * j), V(x + 0.4f, 1.1f, z - 0.6f + 0.9f * j), K64_GEO_ALL & ~K64_GEO_NY, 1.f);
    }
    color(M_SOLID, 110, 80, 50);
    for (int j = 0; j < 4; j++) {
      float px = x + (j & 1 ? 0.9f : -0.9f), pz = z + (j & 2 ? 1.5f : -1.5f);
      vis_box(M_SOLID, V(px - 0.04f, 0, pz - 0.04f), V(px + 0.04f, 2.3f, pz + 0.04f), K64_GEO_SIDES, 1.f);
    }
    color(M_CLOTH, stall_col[i][0], stall_col[i][1], stall_col[i][2]);
    if (vis_pass(x, z)) {
      k64_geo_gable(&geo[M_CLOTH], V(x - 1.1f, 2.3f, z - 1.7f), V(x + 1.1f, 2.3f, z + 1.7f), 0.5f, 0.15f, false, 1.f, 1.f);
      grow(V(x - 1.3f, 0, z - 1.9f));
      grow(V(x + 1.3f, 2.8f, z + 1.9f));
    }
  }
  // parked cars along the south row
  for (int i = 0; i < 3; i++) {
    float x = car_x[i], z = 31.5f;
    if (vis_pass(x, z)) {
      color(M_PAINT, car_col[i][0], car_col[i][1], car_col[i][2]);
      color(M_GLASS, 30, 38, 50);
      k64_geo_place(&geo[M_PAINT], V(x, 0, z), i == 1 ? K64_PI : 0.f);
      k64_geo_place(&geo[M_GLASS], V(x, 0, z), i == 1 ? K64_PI : 0.f);
      k64_geo_hull(&geo[M_PAINT], &geo[M_GLASS], sedan, K64_ARRAY_LEN(sedan), 0.88f, (1u << 2) | (1u << 4),
                   (1u << 2) | (1u << 3) | (1u << 4));
      k64_geo_place(&geo[M_PAINT], V(0, 0, 0), 0.f);
      k64_geo_place(&geo[M_GLASS], V(0, 0, 0), 0.f);
      color(M_SOLID, 24, 24, 26);
      for (int j = 0; j < 4; j++) {
        float wx_ = x + (j & 1 ? 1.4f : -1.35f), wz = z + (j & 2 ? 0.7f : -0.92f);
        k64_geo_place_basis(&geo[M_SOLID], V(wx_, 0.33f, wz), V(1, 0, 0), V(0, 0, 1), V(0, -1, 0));
        k64_geo_cyl(&geo[M_SOLID], V(0, 0, 0), 0.33f, 0.33f, 0.22f, 8, 1.f, 1.f, true);
      }
      k64_geo_place(&geo[M_SOLID], V(0, 0, 0), 0.f);
      grow(V(x - 2.3f, 0, z - 1.f));
      grow(V(x + 2.3f, 1.4f, z + 1.f));
    }
    col_box(V(x - 2.2f, 0, z - 0.9f), V(x + 2.2f, 1.3f, z + 0.9f), K64_GEO_SIDES | K64_GEO_PY);
  }
  // cover: concrete barriers, sandbags, crates
  color(M_PLASTER, 170, 170, 166);
  wbox(M_PLASTER, V(8.5f, 0, -18.3f), V(11.5f, 1.f, -17.7f), 1.f);
  wbox(M_PLASTER, V(-11.5f, 0, -18.3f), V(-8.5f, 1.f, -17.7f), 1.f);
  wbox(M_PLASTER, V(17.7f, 0, -1.5f), V(18.3f, 1.f, 1.5f), 1.f);
  wbox(M_PLASTER, V(-18.3f, 0, -1.5f), V(-17.7f, 1.f, 1.5f), 1.f);
  color(M_PLASTER, 255, 255, 255);
  if (col_pass()) ncrate = nbench = 0;
  bench(0.f, 12.f, 0);
  bench(21.f, 9.3f, 1);
  bench(-21.f, -9.3f, 3);
  crate(28.6f, -10.f, 0.f);
  crate(28.6f, -11.3f, 0.f);
  crate(28.6f, -10.65f, 1.2f);
  crate(-28.6f, 14.f, 0.f);
  crate(-10.f, -32.f, 0.f);
  crate(-11.3f, -32.f, 0.f);
  crate(24.f, 24.f, 0.f);
  // lamps: the lamp itself is a prop instance (draw_props), the light pool stays in the chunk
  for (int i = 0; i < NLAMP; i++) {
    float x = lamp_xz[i][0], z = lamp_xz[i][1];
    lamp_head[i] = V(x, LAMP_H + PROP_LAMP_LANTERN * 0.5f, z);
    if (vis_pass(x, z)) {
      k64_geo_disc(&geo[M_POOL], V(x, 0.06f, z), 3.f, 12, true);
      grow(V(x - 3.f, 0.f, z - 3.f));
      grow(V(x + 3.f, 0.1f, z + 3.f));
    }
    col_box(V(x - 0.12f, 0, z - 0.12f), V(x + 0.12f, 4.f, z + 0.12f), K64_GEO_SIDES);
  }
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
  col_need = k64_colmesh_mem_size(cverts, cidx, (u16)ntri, 4.f);
}

// barrels: one drum (demos/common/props.h) drawn with a matrix each
static const float barrel_xz[NBARREL][2] = { { 15, -9 }, { 15.7f, -9.6f }, { -15, 10 }, { 22, 24 }, { -22, -22 }, { 4, -30 } };
typedef struct { k64_vec3_t pos; int hits; bool alive; float fuse, respawn; } barrel_t;
static barrel_t barrel[NBARREL];
static u32 barrel_nq;   // quads of the detailed drum, then the plain one

static void build_props(void) {
  static const u8 paint[3] = { 200, 50, 35 }, band[3] = { 230, 200, 60 };
  prop_barrel(&barrel_g, paint, band, &barrel_nq);
  for (int i = 0; i < NBARREL; i++) {
    barrel[i].pos = V(barrel_xz[i][0], 0.f, barrel_xz[i][1]);
    barrel[i].alive = true;
    barrel[i].hits = 0;
    barrel[i].fuse = -1.f;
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

static void decal_add(k64_vec3_t p, k64_vec3_t n) {
  k64_decal_add(&decals, p, n, absf(n.y) < 0.9f ? V(0, 1, 0) : V(1, 0, 0), 0.07f, 0.07f, 0x1A1816D0u);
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
  { { 14, -26 }, { 26, -26 }, { 26, -6 }, { 14, -6 } },
  { { -14, -26 }, { -26, -26 }, { -26, -6 }, { -14, -6 } },
  { { -26, 6 }, { -14, 6 }, { -14, 26 }, { -26, 26 } },
  { { 14, 6 }, { 26, 6 }, { 26, 26 }, { 14, 26 } },
  { { -6, -14 }, { 6, -14 }, { 6, -28 }, { -6, -28 } },
};
static const int route_of[NENEMY] = { 0, 1, 2, 3, 4, 4 };

typedef struct {
  k64_model_t m;
  k64_mat4_t world;
  k64_vec3_t pos, seen, muzzle;
  float yaw, hp, t, fire_t, lost_t, flash_t, respawn_t;
  int wp, state, burst;
  int clip, pclip;
  float frame, pframe, blend;
  bool drawn;
  u8 lod;                     // level of detail (char_lod)
} enemy_t;
static const k64_lod_t char_lod = { 4, { 70.f, 50.f, 37.f }, 0.15f, 1.f };   // soldiers / hero: radius in px, LOD 3 = welded ~150 tris
static enemy_t enemy[NENEMY], hero;

static void enemy_spawn(enemy_t *e, int k, int wp) {
  const float (*r)[2] = routes[route_of[k]];
  e->wp = (wp + 1) & 3;
  e->pos = V(r[wp][0], 0.f, r[wp][1]);
  e->yaw = yaw_to(e->pos, V(r[e->wp][0], 0, r[e->wp][1]));
  e->hp = 100.f;
  e->state = S_PATROL;
  e->clip = e->pclip = C_WALK;
  e->frame = rnd() * 30.f;
  e->blend = 1.f;
  e->burst = 0;
  e->fire_t = 1.f;
  e->flash_t = 0.f;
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

// ---- player ------------------------------------------------------------------------------------
static const k64_vec3_t spawn = { 0.f, 0.f, 24.f };
static k64_colmesh_mover_t pmv;
static k64_cam_tps_t cam;
static float p_vy, p_hp = 100.f, p_hurt_t = 10.f, p_dead_t, p_speed;
static bool p_ground;
static int mag = 30, reserve = 210, kills, deaths;
static float reload_t, fire_cd, bloom, ads_k, aim_hold, hitmark_t, dmg_flash, step_acc, shot_noise_t = 10.f;
static bool autopilot = true;
static float enemy_dmg = 1.f;              // difficulty: damage the soldiers deal
static int ap_wp;
static const float ap_route[][2] = { { 0, 24 }, { -12, 12 }, { -12, -12 }, { 0, -20 }, { 12, -12 }, { 12, 12 } };
#define NAP ((int)K64_ARRAY_LEN(ap_route))
static float lamp_k;
#define DEG (K64_PI / 180.f)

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
// a sound at p heard from the camera: distance falloff and pan
static k64_vec3_t ear_eye, ear_right;
static void play_at(int v, const s16 *s, u32 n, u32 step, float vol, k64_vec3_t p) {
  k64_vec3_t d = sub(p, ear_eye);
  float dist = k64_sqrtf(dot(d, d) + 1e-4f), pan = clampf(dot(d, ear_right) / dist, -1.f, 1.f);
  float k = vol / (1.f + dist / 8.f);
  play(v, s, n, step, k * (1.f - pan * 0.7f), k * (1.f + pan * 0.7f));
}

// ---- gameplay ----------------------------------------------------------------------------------
static k64_vec3_t player_eye(void) { return add(pmv.pos, V(0, 1.6f, 0)); }

static bool los(k64_vec3_t a, k64_vec3_t b) {
  k64_col_hit_t h;
  return !k64_colmesh_ray(&mesh, a, b, &h) && !k64_colmesh_ray(&mesh, b, a, &h);
}
static bool cam_ray(void *user, k64_vec3_t from, k64_vec3_t to, float *t) {
  (void)user;
  k64_col_hit_t h;
  if (!k64_colmesh_ray(&mesh, from, to, &h)) return false;
  *t = h.t;
  return true;
}

static void player_damage(float d) {
  if (p_dead_t > 0.f) return;
  p_hp -= d;
  p_hurt_t = 0.f;
  dmg_flash = sat(dmg_flash + d / 40.f);
  play(V_HURT, hurt_s, HURT_N, 0x10000, 9000.f, 9000.f);
  if (p_hp <= 0.f) { p_hp = 0.f; p_dead_t = 3.f; deaths++; set_clip(&hero, C_DIE); }
}

static void enemy_damage(enemy_t *e, float d, bool by_player) {
  if (e->state == S_DIE) return;
  e->hp -= d;
  if (e->hp <= 0.f) {
    e->state = S_DIE;
    set_clip(e, C_DIE);
    e->respawn_t = 8.f;
    if (by_player) kills++;
  } else {
    e->state = S_HIT;
    e->t = 0.4f;
    e->seen = pmv.pos;
    set_clip(e, C_HIT);
  }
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
    if (d < 5.f) enemy_damage(&enemy[k], 150.f * (1.f - d / 5.f), true);
  }
  float d = hdist(pmv.pos, b->pos);
  if (d < 5.f) player_damage(80.f * (1.f - d / 5.f));
  for (int k = 0; k < NBARREL; k++)
    if (barrel[k].alive && barrel[k].fuse < 0.f && hdist(barrel[k].pos, b->pos) < 5.f) barrel[k].fuse = 0.15f;
}

// Nearest thing along o + d t (d unit, t <= range): the wall hit, soldier (and which part) or barrel.
typedef struct { float t; bool wall; int enemy, part, barrel; k64_col_hit_t h; } trace_t;
static void trace(k64_vec3_t o, k64_vec3_t d, float range, trace_t *r) {
  r->t = range;
  r->wall = k64_colmesh_ray(&mesh, o, add(o, mul(d, range)), &r->h);
  if (r->wall) r->t = r->h.t * range;
  r->enemy = r->barrel = -1;
  r->part = 0;
  float t;
  for (int k = 0; k < NENEMY; k++) {
    if (enemy[k].state == S_DIE) continue;
    int got = body_hit(enemy[k].pos, o, d, &t);
    if (got && t < r->t) { r->t = t; r->enemy = k; r->part = got; }
  }
  for (int k = 0; k < NBARREL; k++)
    if (barrel[k].alive && ray_sphere(o, d, add(barrel[k].pos, V(0, 0.45f, 0)), 0.38f, &t) && t < r->t) {
      r->t = t; r->barrel = k; r->enemy = -1;
    }
}

// Player shot: the camera ray through the crosshair (from the hero's depth on) finds the aim
// point, then the muzzle ray to it decides what is hit.
static void player_shoot(k64_vec3_t eye, k64_vec3_t cdir, k64_vec3_t muzzle) {
  trace_t r;
  float t0 = maxf(dot(sub(add(pmv.pos, V(0, 1.4f, 0)), eye), cdir), 0.f);
  k64_vec3_t o = add(eye, mul(cdir, t0));
  trace(o, cdir, 120.f, &r);
  k64_vec3_t aim = add(o, mul(cdir, r.t)), to = sub(aim, muzzle);
  float len = k64_sqrtf(dot(to, to));
  if (len < 0.3f) { to = cdir; len = 1.f; }
  k64_vec3_t dir = mul(to, 1.f / len);
  trace(muzzle, dir, minf(len + 0.5f, 120.f), &r);
  k64_vec3_t hit = add(muzzle, mul(dir, r.t));
  tracer_add(muzzle, hit);
  if (r.barrel >= 0) {
    sparks(hit, mul(dir, -1.f), 3);
    if (++barrel[r.barrel].hits >= 2 && barrel[r.barrel].fuse < 0.f) barrel[r.barrel].fuse = 0.01f;
    hitmark_t = 0.2f;
  } else if (r.enemy >= 0) {
    enemy_damage(&enemy[r.enemy], r.part == 2 ? 100.f : 34.f, true);
    part_add(hit, mul(dir, -0.6f), 0.35f, 0.12f, 0x8A1810FF, K64_GLOW_SOFT);
    hitmark_t = 0.2f;
    play(V_BLIP, blip_s, BLIP_N, 0x10000, 5000.f, 5000.f);
  } else if (r.wall) {
    sparks(hit, r.h.normal, 4);
    decal_add(hit, r.h.normal);
  }
}

static void enemy_update(enemy_t *e, int k, float dt, k64_vec3_t peye) {
  const float (*r)[2] = routes[route_of[k]];
  e->frame += dt * 30.f;
  e->pframe += dt * 30.f;
  e->blend = sat(e->blend + dt / 0.2f);
  e->flash_t -= dt;
  k64_vec3_t head = add(e->pos, V(0, 1.5f, 0));
  k64_vec3_t d = sub(peye, head);
  float dist = k64_sqrtf(dot(d, d));
  bool alive_p = p_dead_t <= 0.f;
  bool sees = false;
  if (alive_p && dist < 30.f && e->state != S_DIE) {
    float a = absf(wrap_pi(yaw_to(e->pos, pmv.pos) - e->yaw));
    bool cone = a < K64_PI / 3.f || e->state == S_COMBAT || (shot_noise_t < 0.3f && dist < 15.f);
    sees = cone && los(head, peye);
  }
  float speed = 0.f;
  k64_vec3_t goal = V(r[e->wp][0], e->pos.y, r[e->wp][1]);
  switch (e->state) {
  case S_PATROL:
    if (sees) { e->state = S_COMBAT; e->fire_t = 0.6f + rnd() * 0.5f; e->burst = 0; break; }
    speed = 1.4f;
    set_clip(e, C_WALK);
    break;
  case S_COMBAT:
    if (sees) { e->seen = pmv.pos; e->lost_t = 0.f; }
    else if ((e->lost_t += dt) > 1.f) { e->state = S_SEARCH; e->t = 4.f; break; }
    if (dist > 14.f) { speed = 1.4f; set_clip(e, C_AIMWALK); }
    else set_clip(e, C_AIM);
    e->fire_t -= dt;
    if (sees && e->fire_t <= 0.f) {
      if (e->burst < 3) {
        e->burst++;
        e->fire_t = 0.12f;
        e->flash_t = 0.06f;
        float chance = clampf(0.5f - 0.012f * dist - (p_speed > 0.5f ? 0.15f : 0.f), 0.05f, 0.9f);
        bool hit = rnd() < chance;
        k64_vec3_t to = add(peye, hit ? V(0, -0.3f, 0) : V(rnds() * 0.8f, rnds() * 0.6f, rnds() * 0.8f));
        tracer_add(e->muzzle, to);
        play_at(V_ESHOT0 + (int)(eshot_alt++ & 1), shot_s, SHOT_N, 0xE000, 20000.f, e->muzzle);
        if (hit) player_damage(7.f * enemy_dmg);
      } else { e->burst = 0; e->fire_t = 1.f + rnd() * 0.5f; }
    }
    break;
  case S_SEARCH:
    if (sees) { e->state = S_COMBAT; break; }
    if (hdist(e->pos, e->seen) > 1.f) { goal = e->seen; speed = 1.4f; set_clip(e, C_AIMWALK); }
    else set_clip(e, C_AIM);
    if ((e->t -= dt) <= 0.f) e->state = S_PATROL;
    break;
  case S_HIT:
    if ((e->t -= dt) <= 0.f) { e->state = S_COMBAT; e->lost_t = 0.f; set_clip(e, C_AIM); }
    break;
  case S_DIE:
    e->respawn_t -= dt;
    if (e->respawn_t <= 0.f && !e->drawn && hdist(e->pos, pmv.pos) > 12.f) enemy_spawn(e, k, (e->wp + 2) & 3);
    break;
  }
  // face: the player in combat, else where it walks
  float want = e->yaw;
  if (e->state == S_COMBAT || e->state == S_HIT) want = yaw_to(e->pos, e->state == S_COMBAT && sees ? pmv.pos : e->seen);
  else if (speed > 0.f) want = yaw_to(e->pos, goal);
  float dy = wrap_pi(want - e->yaw), turn = 4.f * dt;
  e->yaw = wrap_pi(e->yaw + clampf(dy, -turn, turn));
  if (speed > 0.f) {
    k64_vec3_t to = sub(goal, e->pos);
    to.y = 0.f;
    float l = k64_sqrtf(dot(to, to));
    if (l < 0.5f) {
      if (e->state == S_PATROL || e->state == S_COMBAT) e->wp = (e->wp + 1) & 3;
    } else e->pos = add(e->pos, mul(to, speed * dt / l));
  }
  e->pos.y = 0.f;
  enemy_pose(e);
}

// ---- drawing -----------------------------------------------------------------------------------
static k64_mtxfx_t mtx_sky, mtx_world, mtx_barrel[NBARREL], mtx_crate[NCRATE], mtx_lamp[NLAMP],
                   mtx_bench[NBENCH] K64_ALIGN(16);
static u32 crate_nq, lamp_nq, bench_nq;   // quads of each prop's near level, the far one follows
#define LAMP_NEAR 20.f

// One prop instance, translated only (the world lights serve it): near or far level.
static void draw_one(k64_kgfx_list_t *l, k64_mtxfx_t *mtx, const k64_mat4_t *viewproj, k64_vec3_t p, const k64_geo_t *g,
                     u32 nq, bool near) {
  k64_mat4_t t;
  k64_mat4_translate(&t, p.x, p.y, p.z);
  mvp_fixed(mtx, viewproj, &t);
  k64_kgfx_mtx(l, mtx);
  k64_geo_draw(l, near ? g->v : g->v + nq * 4, near ? nq : g->nq - nq);
  drawn_q += near ? nq : g->nq - nq;
}
static k64_kgfx_lights_t lt_world K64_ALIGN(16);
static k64_kgfx_texgen_t tg_world;   // reflection map coordinates of the parked cars (quality mode)
static k64_mat4_t view_mx;           // world -> view
static k64_mat_t paint_env, glass_env;
static float hour = START_HOUR;

static k64_mat_t bump[M_COUNT];
static bool bump_on(int m) { return (bump[m].flags & K64_MAT_EMBOSS) && sc_on(SC_BUMP); }

// Visible chunks of material m, without the wall groups facing away from the eye (k64_geo_faces);
// consecutive ranges go out as one run.
static void chunk_run(k64_kgfx_list_t *l, int m, u32 a, u32 b, bool *bound) {
  if (b <= a) return;
  if (bump_on(m)) {
    emb_n += k64_mat_emboss_draw(l, &bump[m], geo[m].v + a * 4, b - a, emb_light, emb_cmds + emb_n, EMB_WORDS - emb_n);
  } else {
    if (!*bound) {
      bool refl = sc_on(SC_REFLECT) && (m == M_PAINT || m == M_GLASS);
      k64_mat_bind(l, refl ? (m == M_PAINT ? &paint_env : &glass_env) : &mats[m]);
      *bound = true;
    }
    k64_geo_draw(l, geo[m].v + a * 4, b - a);
  }
  drawn_q += b - a;
}
static void draw_chunks(k64_kgfx_list_t *l, int m, const u8 *vis, k64_vec3_t eye) {
  u32 a = 0, b = 0;
  bool bound = false;
  for (int c = 0; c < NCH; c++) {
    if (!vis[c]) continue;
    const k64_geo_faces_t *f = &chunk_f[m][c];
    u32 mask = (mats[m].cull & (K64_KGFX_CULL_BACK | K64_KGFX_CULL_FRONT)) == K64_KGFX_CULL_BACK ? k64_geo_faces_mask(f, eye) : 0x7Fu;
    for (int k = 0; k < K64_GEO_NFACE; k++) {
      u32 s0 = f->start[k], e = f->start[k + 1];
      if (!(mask >> k & 1) || s0 == e) continue;
      if (s0 == b) { b = e; continue; }
      chunk_run(l, m, a, b, &bound);
      a = s0; b = e;
    }
  }
  chunk_run(l, m, a, b, &bound);
}

static void build_glows(k64_vec3_t eye) {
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
  for (int k = 0; k <= NENEMY; k++) {
    enemy_t *e = k < NENEMY ? &enemy[k] : &hero;
    if (e->flash_t > 0.f) {
      k64_glow_add(&glows, &glow, e->muzzle, 0.35f, 0xFFD070FF, K64_GLOW_STAR);
      k64_glow_add(&glows, &glow, e->muzzle, 0.25f, 0xFFB050C0, K64_GLOW_SOFT);
    }
  }
  for (int i = 0; i < NLAMP && lamp_k > 0.01f; i++) {
    k64_vec3_t d = sub(lamp_head[i], eye);
    if (dot(d, d) > 150.f * 150.f) continue;
    k64_glow_add(&glows, &glow, add(lamp_head[i], V(0, 0.03f, 0)), 1.2f, rgba(1, 0.85f, 0.55f, lamp_k), K64_GLOW_SOFT);
  }
  for (u32 i = 0; i < nwin && lamp_k > 0.01f; i++)
    k64_glow_add(&glows, &glow, win_pos[i], 1.1f, rgba(1, 0.75f, 0.4f, lamp_k * 0.55f), K64_GLOW_SOFT);
}

static void pool_colors(void) {
  k64_geo_t *g = &geo[M_POOL];
  float k = lamp_k * 0.85f;
  for (u32 i = 0; i < g->nq * 4; i++) {
    g->v[i].r = (u8)(255.f * k); g->v[i].g = (u8)(200.f * k); g->v[i].b = (u8)(130.f * k);
  }
  k64_dcache_writeback(g->v, g->nq * 4 * sizeof(k64_vtx_t));
}

static void draw(k64_kgfx_list_t *lp, const k64_mat4_t *viewproj, k64_vec3_t eye, int fog0, int fog1, bool audio_on,
                 k64_mixrec_t *recs_) {
#define l (*lp)
  k64_kgfx_begin(&l, list_buf, LIST_WORDS);
  if (audio_on) k64_kgfx_audio(&l, recs_);
  k64_kgfx_viewport(&l, &vp);
  drawn_q = 0;
  k64_kgfx_light_t lt[2] = {
    { sky.key_dir, sky.key[0], sky.key[1], sky.key[2] },
    { sky.fill_dir, sky.fill[0], sky.fill[1], sky.fill[2] },
  };
  // bumps follow the key light (sun or moon), stronger the brighter it is
  emb_n = 0;
  emb_light = sky.key_dir;
  float key = (float)(sky.key[0] + sky.key[1] + sky.key[2]) * (1.f / 765.f);
  bump[M_BRICK].gain = (u8)(255.f * sat(key * 2.5f));
  bump[M_PLASTER].gain = (u8)(180.f * sat(key * 2.5f));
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
  k64_kgfx_lights(&l, &lt_world);
  if (sc_on(SC_REFLECT)) {
    k64_kgfx_texgen_set(&tg_world, &view_mx, SC_ENV, SC_ENV);
    k64_kgfx_texgen(&l, &tg_world);
  }
  k64_frustum_t f;
  k64_frustum_from_matrix(&f, viewproj);
  u8 vis[NCH];
  for (int c = 0; c < NCH; c++) vis[c] = chunk_lo[c].x <= chunk_hi[c].x && k64_frustum_aabb(&f, chunk_lo[c], chunk_hi[c]);
  // the ground first, depth written without the test (K64_MAT_ZFIRST): the grass (2 cm lower, outside
  // the square) before the paving, so where a grazing ray meets both the paving, nearer, wins
  draw_chunks(&l, M_GRASS, vis, eye);
  draw_chunks(&l, M_PAVE, vis, eye);
  for (int i = 0; i < M_POOL; i++)
    if (i != M_GRASS && i != M_PAVE) draw_chunks(&l, i, vis, eye);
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
  // crates, then the untextured lamps and benches
  bound = false;
  for (u32 i = 0; i < ncrate; i++) {
    k64_vec3_t p = crate_at[i];
    if (!k64_frustum_sphere(&f, add(p, V(0, 0.6f, 0)), 1.05f)) continue;
    if (!bound) { k64_mat_bind(&l, &mats[M_CRATE]); bound = true; }
    draw_one(&l, &mtx_crate[i], viewproj, p, &crate_g, crate_nq, hdist(p, eye) < PROP_CRATE_NEAR);
  }
  bound = false;
  for (u32 i = 0; i < NLAMP; i++) {
    k64_vec3_t p = V(lamp_head[i].x, 0, lamp_head[i].z);
    if (!k64_frustum_sphere(&f, add(p, V(0, 2.3f, 0)), 2.6f)) continue;
    if (!bound) { k64_mat_bind(&l, &mats[M_SOLID]); bound = true; }
    draw_one(&l, &mtx_lamp[i], viewproj, p, &lamp_g, lamp_nq, hdist(p, eye) < LAMP_NEAR);
  }
  for (u32 i = 0; i < nbench; i++) {
    k64_vec3_t p = bench_at[i];
    if (!k64_frustum_sphere(&f, add(p, V(0, 0.5f, 0)), 1.f)) continue;
    if (!bound) { k64_mat_bind(&l, &mats[M_SOLID]); bound = true; }
    draw_one(&l, &mtx_bench[i], viewproj, p, &bench_g[bench_dir[i]], bench_nq, hdist(p, eye) < PROP_BENCH_NEAR);
  }
  // soldiers and the hero: clip space x CS (w precision for small model units), fog scaled with it
  k64_mat4_t vpcs = *viewproj;
  mat_scale_all(&vpcs, CS);
  k64_kgfx_viewport(&l, &vp_u);
  k64_kgfx_fog(&l, (s32)(fog0 * CS), (s32)(fog1 * CS));
  for (int k = 0; k <= NENEMY; k++) {
    enemy_t *e = k < NENEMY ? &enemy[k] : &hero;
    e->drawn = k64_frustum_sphere(&f, add(e->pos, V(0, 0.9f, 0)), 1.2f);
    if (!e->drawn) continue;
    k64_model_prepare(&e->m, &vpcs, &e->world, lt, 2, sky.amb[0], sky.amb[1], sky.amb[2]);
    // level of detail by size on screen (char_lod), kept per actor
    e->lod = (u8)k64_lod_pick(&char_lod, e->lod, k64_lod_px(viewproj, add(e->pos, V(0, 0.9f, 0)), 0.9f, H));
    k64_model_draw_lod(&l, &e->m, e->lod);
  }
  k64_kgfx_viewport(&l, &vp);
  // translucent: decals, light pools, glows, rain (no fog: it would replace the alpha)
  k64_kgfx_fog_off(&l);
  k64_kgfx_mtx(&l, &mtx_world);
  k64_kgfx_lights(&l, &lt_world);
  k64_decal_draw(&l, &decals);
  k64_decal_draw(&l, &shadows);
  if (lamp_k > 0.01f) draw_chunks(&l, M_POOL, vis, eye);
  k64_mat4_identity(&place);
  place.m[0][0] = place.m[1][1] = place.m[2][2] = 1.f / UNIT;
  k64_mat4_mul(&m, viewproj, &place);
  k64_glow_draw(&l, &glow, &glows, &m, &vp, true);
  k64_weather_draw(&l, &wx, &glow, &m, &vp);
  k64_kgfx_end(&l);
#undef l
}

// Kicks a list built by draw(): the matrices, lights and texgen it reads are written back first.
static void draw_kick(k64_kgfx_list_t *l) {
  k64_dcache_writeback(&mtx_sky, sizeof mtx_sky);
  k64_dcache_writeback(&mtx_world, sizeof mtx_world);
  k64_dcache_writeback(mtx_barrel, sizeof mtx_barrel);
  k64_dcache_writeback(mtx_crate, sizeof mtx_crate);
  k64_dcache_writeback(mtx_lamp, sizeof mtx_lamp);
  k64_dcache_writeback(mtx_bench, sizeof mtx_bench);
  k64_dcache_writeback(&lt_world, sizeof lt_world);
  k64_dcache_writeback(&tg_world, sizeof tg_world);
  k64_kgfx_run(l);
}

// ---- self-test ---------------------------------------------------------------------------------
static u32 fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; k64_printf("[103] FAIL " __VA_ARGS__); } } while (0)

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
  CHECK(!barrel_g.full && !crate_g.full && !lamp_g.full && !bench_g[3].full, "prop geometry full\n");
  CHECK(ncrate == 7 && nbench == 3, "props: %u crates %u benches\n", ncrate, nbench);
  CHECK(ht_plas.siz == K64_SIZ_32 && (bump[M_PLASTER].flags & K64_MAT_EMBOSS), "emboss plaster\n");
  if (!built) return;
  // church steps: walk north up the three steps to the door
  k64_colmesh_mover_t mv;
  k64_colmesh_mover_init(&mv, V(0.f, 0.f, -30.f), 0.35f, 1.75f);
  walk(&mv, V(0, 0, -1), 3.f, 90);
  CHECK(mv.pos.y > 0.4f && mv.pos.z > -36.f, "steps: y %d cm z %d cm\n", (int)(mv.pos.y * 100), (int)(mv.pos.z * 100));
  // a house front stops the player
  k64_colmesh_mover_init(&mv, spawn, 0.35f, 1.75f);
  walk(&mv, V(0, 0, 1), 4.5f, 90);
  CHECK(mv.pos.z < 36.f && mv.pos.z > 35.f, "house front: z %d cm\n", (int)(mv.pos.z * 100));
  k64_col_hit_t h;
  bool g = k64_colmesh_ray(&mesh, V(5, 5, 5), V(5, -5, 5), &h);
  CHECK(g && absf(h.pos.y) < 0.05f && h.normal.y > 0.9f, "ground ray\n");
  g = k64_colmesh_ray(&mesh, V(0, 1.5f, 30), V(0, 1.5f, 50), &h);
  CHECK(g && absf(h.pos.z - 36.f) < 0.05f, "wall ray: z %d cm\n", g ? (int)(h.pos.z * 100) : 0);
  CHECK(!los(V(-30, 1.5f, -30), V(-40, 1.5f, -30)), "house LOS\n");
  CHECK(los(V(-24, 1.5f, -10), V(24, 1.5f, -10)), "square LOS\n");
  // the camera behind a hero backed against a house is pulled in front of the wall
  k64_cam_tps_t c;
  k64_cam_tps_init(&c);
  c.ray = cam_ray;
  c.dist = 4.f;
  k64_view_t v;
  k64_cam_tps_update(&c, V(0, 0, 34.5f), 0.f, 0.f, 0, 1.f / 30, &v);
  CHECK(v.eye.z < 36.f && v.eye.z > 34.5f, "camera pull-in: z %d cm\n", (int)(v.eye.z * 100));
  // hit spheres
  float t;
  CHECK(body_hit(V(0, 0, 0), V(0, 1.62f, 5), V(0, 0, -1), &t) == 2 && absf(t - 4.86f) < 0.02f, "head hit\n");
  CHECK(body_hit(V(0, 0, 0), V(0.1f, 1.f, 5), V(0, 0, -1), &t) == 1, "body hit\n");
  CHECK(body_hit(V(0, 0, 0), V(0.6f, 1.f, 5), V(0, 0, -1), &t) == 0, "miss\n");
  // soldier and hero clips, scale
  for (int i = 0; i < C_COUNT; i++) {
    CHECK(clip_id[i] >= 0 && clip_nf[i] > 4, "clip %s\n", clip_names[i]);
    CHECK(k64_model_clip_find(&hero.m, clip_names[i]) == clip_id[i], "hero clip %s\n", clip_names[i]);
  }
  CHECK(upm > 0.01f && upm < 10000.f, "soldier scale %d\n", (int)upm);
  k64_printf("[103] soldier: %u clips, %d units / m, %u lit windows\n", k64_model_clip_count(&enemy[0].m), (int)upm, nwin);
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
}

// First frame: the hero's navy jacket near the middle, the square drawn at the bottom.
static void check_frame(const k64_surface_t *fb, u16 clear) {
  int navy = 0, world = 0, n = 0;
  const u16 *px = (const u16 *)fb->pixels;
  for (int y = 100; y < 220; y++)
    for (int x = 90; x < 200; x++) {
      u16 p = px[y * fb->width + x];
      int r = (p >> 11) & 31, g = (p >> 6) & 31, b = (p >> 1) & 31;
      if (b > r + 3 && b > g + 1 && b > 5) navy++;
    }
  for (int y = 180; y < 236; y += 2)
    for (int x = 10; x < 310; x += 2) {
      n++;
      world += (px[y * fb->width + x] & 0xFFFE) != (clear & 0xFFFE);
    }
  CHECK(navy > 30, "hero pixels %d\n", navy);
  CHECK(world * 2 > n, "square pixels %d of %d\n", world, n);
}

static void player_respawn(void) {
  k64_colmesh_mover_init(&pmv, spawn, 0.35f, 1.75f);
  cam.yaw = 0.f;
  cam.pitch = -12.f * DEG;
  hero.pos = spawn;
  hero.yaw = 0.f;
  hero.clip = hero.pclip = C_IDLE;
  hero.blend = 1.f;
  hero.frame = 0.f;
  p_hp = 100.f; mag = 30; reserve = 210; p_vy = 0.f; ap_wp = 0;
}

// ---- front end ---------------------------------------------------------------------------------
// Title over the attract game (the hero on autopilot), main menu, story (three missions: hour,
// weather, kill objective, three lives), survival (kills until three deaths or the time limit),
// pause menu.
extern const u8 f_title[], f_menu[];
static k64_font_t font_title, font_menu;

typedef struct {
  const char *name, *where, *brief;
  float hour;
  u8 wx, target;
} mission_t;
static const mission_t missions[] = {
  { "FIRST LIGHT", "Old town square, 17:30, clear",
    "Raiders have taken the square at dusk. Drive them out before the lamps come on.", 17.5f, K64_WX_CLEAR, 8 },
  { "LONG NIGHT", "Old town square, 22:30, fog",
    "They return at night under fog. The lamps and the fountain are the only light.", 22.5f, K64_WX_FOG, 12 },
  { "STORM FRONT", "Old town square, 14:00, storm",
    "A storm covers their reinforcements. Barrels explode: use them.", 14.f, K64_WX_STORM, 15 },
};
#define NMISSION 3
static const char *const diff_names[] = { "RECRUIT", "REGULAR", "VETERAN" };
static const float diff_dmg[] = { 0.5f, 1.f, 1.8f };
static const char *const dur_names[] = { "3 MIN", "5 MIN", "10 MIN" };
static const float dur_secs[] = { 180.f, 300.f, 600.f };
static const char *const sv_wx_names[] = { "CLEAR", "FOG", "RAIN", "STORM", "SNOW" };
static const u8 sv_wx[] = { K64_WX_CLEAR, K64_WX_FOG, K64_WX_RAIN, K64_WX_STORM, K64_WX_SNOW };
static const char *const sv_hour_names[] = { "DAWN", "NOON", "DUSK", "NIGHT" };
static const float sv_hour[] = { 6.f, 12.f, 18.f, 23.f };
static int fe_mission, fe_diff = 1, fe_dur = 1, fe_sv_wx, fe_sv_hour = 2;
static const char *mission_name(int v) { return missions[v].name; }

enum { PLAY_ATTRACT, PLAY_MISSION, PLAY_SURVIVAL };
static int play_kind;                       // what the game behind the front end is
static int mission;
static float play_t, over_t;                // time played; end banner countdown
static bool won;
static char card_text[320];

enum { ACT_BRIEF = FE_USER, ACT_MISSION, ACT_SURVIVAL, ACT_RESULT_DONE, ACT_CONTROLS, ACT_CREDITS };
enum { PAGE_MAIN, PAGE_STORY, PAGE_SURVIVAL, PAGE_COUNT };

static const fe_item_t main_items[] = {
  { "STORY", .act = FE_PAGE(PAGE_STORY), .help = "Three missions in the square" },
  { "SURVIVAL", .act = FE_PAGE(PAGE_SURVIVAL), .help = "Endless: kills until three deaths" },
  { "OPTIONS", .act = FE_OPTIONS, .help = "Graphics, effects, time and weather" },
  { "CONTROLS", .act = ACT_CONTROLS, .help = "Pad layout" },
  { "CREDITS", .act = ACT_CREDITS },
};
static const fe_item_t story_items[] = {
  { "MISSION", .name = mission_name, .n = NMISSION, .val = &fe_mission, .help = "Left / right: choose the mission" },
  { "DIFFICULTY", .opts = diff_names, .n = 3, .val = &fe_diff, .help = "Damage the soldiers deal" },
  { "BRIEFING", .act = ACT_BRIEF, .help = "Read the orders and deploy" },
  { "BACK", .act = FE_BACK },
};
static const fe_item_t survival_items[] = {
  { "TIME LIMIT", .opts = dur_names, .n = 3, .val = &fe_dur, .help = "The run ends then, or at three deaths" },
  { "DIFFICULTY", .opts = diff_names, .n = 3, .val = &fe_diff, .help = "Damage the soldiers deal" },
  { "TIME OF DAY", .opts = sv_hour_names, .n = 4, .val = &fe_sv_hour },
  { "WEATHER", .opts = sv_wx_names, .n = 5, .val = &fe_sv_wx },
  { "START SURVIVAL", .act = ACT_SURVIVAL },
  { "BACK", .act = FE_BACK },
};
static const fe_page_t pages[PAGE_COUNT] = {
  { "MAIN MENU", main_items, 5 },
  { "STORY", story_items, 4 },
  { "SURVIVAL", survival_items, 6 },
};

// A fresh game: soldiers back on their routes, the hero at the spawn, score and lives cleared.
static void game_start(void) {
  for (int k = 0; k < NENEMY; k++) {
    enemy_spawn(&enemy[k], k, k == 5 ? 2 : k == 1 ? 2 : 0);
    enemy_pose(&enemy[k]);
  }
  player_respawn();
  enemy_pose(&hero);
  kills = deaths = 0;
  p_dead_t = 0.f; p_hurt_t = 10.f; dmg_flash = 0.f;
  play_t = over_t = 0.f;
}

// The attract game behind the title: the hero on autopilot, weather random.
static void attract_start(void) {
  play_kind = PLAY_ATTRACT;
  autopilot = true; enemy_dmg = 1.f;
  wx.random = true;
  game_start();
}

static void play_world(float h, u32 type) {
  hour = h;
  wx.random = false;
  k64_weather_set(&wx, type, true);
}

static void mission_start(void) {
  play_kind = PLAY_MISSION;
  mission = fe_mission;
  autopilot = false; enemy_dmg = diff_dmg[fe_diff];
  play_world(missions[mission].hour, missions[mission].wx);
  game_start();
  fe_play();
}

static void survival_start(void) {
  play_kind = PLAY_SURVIVAL;
  autopilot = false; enemy_dmg = diff_dmg[fe_diff];
  play_world(sv_hour[fe_sv_hour], sv_wx[fe_sv_wx]);
  game_start();
  fe_play();
}

// The objective, the lives and the clock, once per frame.
static void game_update(float dt) {
  if (over_t > 0.f) {
    if ((over_t -= dt) <= 0.f) {
      int m = (int)play_t;
      if (play_kind == PLAY_MISSION) {
        k64_snprintf(card_text, sizeof card_text, "%s\n\nHostiles down: %d / %d\nLives lost: %d\nDifficulty: %s",
                     won ? "Square secured. Extraction is on its way." : "You were overrun. Regroup and try again.",
                     kills, missions[mission].target, deaths, diff_names[fe_diff]);
        fe_card(won ? "MISSION COMPLETE" : "MISSION FAILED", card_text, ACT_RESULT_DONE, ACT_RESULT_DONE);
      } else {
        k64_snprintf(card_text, sizeof card_text, "%s\n\n\x02Kills:\x01 %d\n\x02Time:\x01 %d:%02d\nDifficulty: %s",
                     won ? "Time limit reached. You held the square." : "Your last life is gone.", kills, m / 60, m % 60,
                     diff_names[fe_diff]);
        fe_card("SURVIVAL OVER", card_text, ACT_RESULT_DONE, ACT_RESULT_DONE);
      }
      attract_start();
    }
    return;
  }
  if (!fe_playing()) return;
  play_t += dt;
  if (play_kind == PLAY_MISSION) {
    if (kills >= missions[mission].target) { won = true; over_t = 3.f; }
    else if (deaths >= 3) { won = false; over_t = 3.f; }
  } else if (play_kind == PLAY_SURVIVAL) {
    if (play_t >= dur_secs[fe_dur]) { won = true; over_t = 3.f; }
    else if (deaths >= 3) { won = false; over_t = 3.f; }
  }
}

static void front_action(int act) {
  switch (act) {
  case ACT_BRIEF: {
    const mission_t *m = &missions[fe_mission];
    k64_snprintf(card_text, sizeof card_text, "%s\n%s\n\x02Objective:\x01 down %d hostiles, 3 lives", m->where, m->brief,
                 m->target);
    fe_card(m->name, card_text, ACT_MISSION, FE_NONE);
    break;
  }
  case ACT_MISSION: mission_start(); break;
  case ACT_SURVIVAL: survival_start(); break;
  case ACT_RESULT_DONE: fe_page(play_kind == PLAY_MISSION ? PAGE_STORY : PAGE_SURVIVAL); break;
  case ACT_CONTROLS:
    fe_card("CONTROLS", "Stick: move (full tilt runs)     C: orbit camera\nR: aim     Z: fire     A: jump     B: reload\n"
            "D-pad left / right: hour     D-pad up: weather\nSTART: pause     L: graphics options", FE_NONE, FE_NONE);
    break;
  case ACT_CREDITS:
    fe_card("CREDITS", "A kestrel64-sdk showcase. Town square, soldiers and hero modelled in Blender and baked for the "
            "kgfx RSP microcode. Sky, weather, glows, decals and sound from the SDK kits.", FE_NONE, FE_NONE);
    break;
  case FE_RESTART:
    if (play_kind == PLAY_MISSION) mission_start(); else if (play_kind == PLAY_SURVIVAL) survival_start();
    break;
  case FE_QUIT: attract_start(); break;
  }
}

static void front_init(void) {
  K64_ASSERT(k64_font_from_blob(&font_title, f_title) && k64_font_from_blob(&font_menu, f_menu));
  fe_init(&(fe_cfg_t){ .title = "LAST STAND", .tag = "TACTICAL THIRD PERSON ACTION", .big = &font_title,
                       .body = &font_menu, .pages = pages, .npages = PAGE_COUNT, .accent = 0xD8683CFF, .w = W, .h = H });
}

// ---- main --------------------------------------------------------------------------------------
int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 3 });   // showcase "Buffers" row: double / triple
  k64_rdp_init();
  k64_text_init();
  front_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);
  k64_viewport_set(&vp, W, H);
  k64_viewport_wnorm(&vp, NEAR, FAR);
  k64_viewport_set(&vp_u, W, H);
  k64_viewport_wnorm(&vp_u, NEAR * CS, FAR * CS);
  k64_dcache_writeback(&vp, sizeof vp);
  k64_dcache_writeback(&vp_u, sizeof vp_u);

  pool_v = k64_mem_alloc(K64_ZONE_TEX, POOL_Q * 4 * sizeof(k64_vtx_t), 16);
  cverts = k64_mem_alloc(K64_ZONE_HEAP, MAXCTRI * 3 * sizeof(k64_vec3_t), 16);
  cidx = k64_mem_alloc(K64_ZONE_HEAP, MAXCTRI * 3 * sizeof(u16), 16);
  colmem = k64_mem_alloc(K64_ZONE_HEAP, COLMEM, 16);
  list_buf = k64_mem_alloc(K64_ZONE_HEAP, LIST_WORDS * 8, 16);
  K64_ASSERT(pool_v && cverts && cidx && colmem && list_buf);
  k64_sky_init(&sky, UNIT, 150.f, 200);
  k64_weather_init(&wx, UNIT, 400, 0xF0F5u);
  k64_glow_init(&glow, UNIT);
  k64_glow_batch_init(&glows, 400);
  k64_part_init(&parts, part_buf, NPART);
  u8 *blob[M_COUNT] = { t_paving, t_plaster, t_brick, t_roof, t_grass, t_crate, t_metal, t_bark, t_leaves, 0, 0, 0, 0, 0, 0, 0 };
  for (int i = 0; i < M_COUNT; i++) {
    u32 flags = K64_MAT_FOG | K64_MAT_WRAP;
    if (i == M_LEAVES) flags |= K64_MAT_CUTOUT | K64_MAT_TWO;
    if (i == M_GRASS || i == M_PAVE) flags |= K64_MAT_ZFIRST;   // the ground: drawn first (draw)
    if (blob[i]) K64_ASSERT(k64_tex_from_blob(&tex[i], blob[i]));
    if (i == M_POOL) k64_mat_init(&mats[i], &glow.pool, K64_MAT_ADD | K64_MAT_UNLIT);
    // facade pieces (frames, glass, doors, shutters) lie a few cm in front of their wall, drawn after
    // it: depth test without write (the wall's depth serves what comes later; cheaper on the RDP)
    else if (i == M_DETAIL) k64_mat_init(&mats[i], 0, K64_MAT_FOG | K64_MAT_ZREAD);
    else k64_mat_init(&mats[i], blob[i] ? &tex[i] : 0, blob[i] ? flags : K64_MAT_FOG);
    geo_new(&geo[i], mat_cap[i], UNIT);
    k64_geo_tex(&geo[i], 32, 32);
    k64_geo_color(&geo[i], 255, 255, 255);
  }
  k64_emboss_rgba32(h_brick, &ht_brick, &tex[M_BRICK], 0, true);    // light mortar sinks
  k64_emboss_rgba32(h_plas, &ht_plas, &tex[M_PLASTER], 0, false);   // dark joints sink
  k64_dcache_writeback(h_brick, sizeof h_brick);
  k64_dcache_writeback(h_plas, sizeof h_plas);
  k64_mat_init_emboss(&bump[M_BRICK], &ht_brick, K64_MAT_FOG, 0, 255);
  k64_mat_init_emboss(&bump[M_PLASTER], &ht_plas, K64_MAT_FOG, 0, 180);
  bump[M_BRICK].bump_texels = bump[M_PLASTER].bump_texels = 1.5f;
  k64_mat_init(&barrel_mat, &tex[M_METAL], K64_MAT_FOG | K64_MAT_WRAP);
  geo_new(&barrel_g, PROP_BARREL_Q, UNIT);
  k64_geo_tex(&barrel_g, 32, 32);
  geo_new(&crate_g, PROP_CRATE_Q, UNIT);
  k64_geo_tex(&crate_g, 32, 32);
  prop_crate(&crate_g, &crate_nq);
  {
    static const u8 glow_c[3] = { 250, 220, 150 }, wood[3] = { 150, 104, 62 };
    geo_new(&lamp_g, PROP_LAMP_Q + PROP_LAMP_FAR_Q, UNIT);
    prop_lamp(&lamp_g, LAMP_H, glow_c);
    lamp_nq = lamp_g.nq;
    prop_lamp_far(&lamp_g, LAMP_H, glow_c);
    for (int i = 0; i < 4; i++) {
      geo_new(&bench_g[i], PROP_BENCH_Q + PROP_BENCH_FAR_Q, UNIT);
      k64_geo_place(&bench_g[i], V(0, 0, 0), (float)i * K64_PI * 0.5f);
      prop_bench(&bench_g[i], wood);
      bench_nq = bench_g[i].nq;
      prop_bench_far(&bench_g[i], wood);
    }
  }
  k64_decal_init(&decals, NDECAL, UNIT, 40.f, 0);
  decals.lift = 0.01f;
  k64_decal_init(&shadows, NENEMY + 1, UNIT, 0.f, 0);
  color(M_WATER, 52, 96, 124);
  build_world();
  build_props();
  bool built = col_need <= COLMEM && k64_colmesh_build(&mesh, cverts, cidx, (u16)ntri, 4.f, colmem, COLMEM);
  k64_dcache_writeback(pool_v, POOL_Q * 4 * sizeof(k64_vtx_t));
  u32 quads = 0;
  for (int m = 0; m < M_COUNT; m++) quads += geo[m].nq;
  k64_printf("[103] map %u quads, %u col tris (%u bytes), pool %u / %u\n", quads, ntri, col_need, pool_used, POOL_Q);

  // soldiers: each gets its own copy of the blob (patched in place, own pose buffers); the hero
  // uses its own blob (same rig and clips, navy colours)
  u32 bsize = (u32)(soldier_end - soldier);
  k64_model_matmode_t mode;
  k64_model_matmode_default(&mode);
  mode.om = K64_OM_1C_FOG_SHADE | K64_OM_ZBUF;   // 1-cycle fog: twice the fill rate of 2-cycle
  mode.cc_flat = K64_CC_FOG_SHADE;
  for (int k = 0; k < NENEMY; k++) {
    u8 *copy = k64_mem_alloc(K64_ZONE_HEAP, bsize, 16);
    K64_ASSERT(copy);
    __builtin_memcpy(copy, soldier, bsize);
    k64_dcache_writeback(copy, bsize);
    K64_ASSERT(k64_model_load(&enemy[k].m, copy));
    k64_model_set_matmode(&enemy[k].m, &mode);
  }
  K64_ASSERT(k64_model_load(&hero.m, hero_glb));
  k64_model_set_matmode(&hero.m, &mode);
  for (int c = 0; c < C_COUNT; c++) {
    clip_id[c] = k64_model_clip_find(&enemy[0].m, clip_names[c]);
    clip_nf[c] = clip_id[c] >= 0 ? k64_model_clip_frames(&enemy[0].m, (u32)clip_id[c]) : 0;
    if (clip_id[c] < 0) clip_id[c] = 0;
  }
  k64_model_pose_clip(&enemy[0].m, (u32)clip_id[C_IDLE], 0.f);
  upm = k64_model_joint(&enemy[0].m, 2)->m[3][1] / 1.5f;
  for (int k = 0; k < NENEMY; k++) {
    enemy_spawn(&enemy[k], k, k == 5 ? 2 : k == 1 ? 2 : 0);
    enemy_pose(&enemy[k]);
  }

  make_sounds();
  k64_cam_tps_init(&cam);
  cam.ray = cam_ray;
  cam.pitch_max = 35.f * DEG;
  cam.recenter_delay = 2.f;
  player_respawn();
  enemy_pose(&hero);
  selftest_cpu(built);
  k64_printf("[103] self-test cpu: %u failures / %u checks\n", fails, checks);
  k64_audio_init(RATE, FRAMES);
  audio_start();
  wx.random = true;
  sc_init(SC_FX_ALL | SC_BUMP, W, H);
  sc.ov_y = 44;   // below the status lines, above the radar
  sc_env_mat(&paint_env, K64_MAT_FOG, 0x585858);
  sc_env_mat(&glass_env, K64_MAT_FOG, 0xB0B0B0);

  float dt = 1.f / 30;
  u32 cpu_us = 0, rsp_us = 0;
  k64_view_t view = { .eye = V(0, 3, 28), .at = V(0, 1.6f, 24), .up = V(0, 1, 0), .fov = 1.f };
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
    if (pad->pressed & K64_PAD_UP) {
      u32 nt = wx.random ? 0 : wx.type + 1;
      wx.random = nt >= K64_WX_COUNT;
      if (!wx.random) k64_weather_set(&wx, nt, false);
    }
    if (fe_state() != FE_PAUSE) game_update(dt);

    // ---- player input (pad or autopilot): move relative to the camera
    k64_cam_input_t in = { 0 };
    float fwd = 0.f, strafe = 0.f;
    bool fire = false, ads = false, jump = false, reload = false;
    k64_vec3_t cfw = k64_yaw_forward(cam.yaw), crt = k64_yaw_right(cam.yaw);
    if (!autopilot) {
      float sx = (float)pad->x / 70.f, sy = (float)pad->y / 70.f;
      strafe = absf(sx) < 0.1f ? 0.f : clampf(sx, -1.f, 1.f);
      fwd = absf(sy) < 0.1f ? 0.f : clampf(sy, -1.f, 1.f);
      in.look_x = (pad->held & K64_PAD_CRIGHT ? 1.f : 0.f) - (pad->held & K64_PAD_CLEFT ? 1.f : 0.f);
      in.look_y = (pad->held & K64_PAD_CUP ? 1.f : 0.f) - (pad->held & K64_PAD_CDOWN ? 1.f : 0.f);
      fire = (pad->held & K64_PAD_Z) != 0;
      ads = (pad->held & K64_PAD_R) != 0;
      jump = (pad->pressed & K64_PAD_A) != 0;
      reload = (pad->pressed & K64_PAD_B) != 0;
    } else if (p_dead_t <= 0.f) {
      // engage the nearest soldier in view (aim over the shoulder, strafe), else walk the route
      k64_vec3_t eye = player_eye();
      int tgt = -1;
      float best = 28.f;
      for (int k = 0; k < NENEMY; k++) {
        enemy_t *e = &enemy[k];
        if (e->state == S_DIE) continue;
        float d = hdist(e->pos, pmv.pos), a = absf(wrap_pi(yaw_to(pmv.pos, e->pos) - cam.yaw));
        if (d < best && a < K64_PI / 2.5f && los(eye, add(e->pos, V(0, 1.1f, 0)))) { best = d; tgt = k; }
      }
      if (tgt >= 0) {
        k64_vec3_t c = add(enemy[tgt].pos, V(0, 1.1f, 0));
        float ey = wrap_pi(yaw_to(view.eye, c) - cam.yaw);
        float ep = k64_atan2f(c.y - view.eye.y, hdist(c, view.eye)) - cam.pitch;
        in.look_x = clampf(ey * 4.f, -1.f, 1.f);
        in.look_y = clampf(ep * 4.f, -1.f, 1.f);
        ads = true;
        strafe = k64_sinf((float)frame * 0.05f) * 0.6f;
        fire = ads_k > 0.8f && absf(ey) < 2.5f * DEG && absf(ep) < 3.f * DEG;
      } else {
        k64_vec3_t w = V(ap_route[ap_wp][0], 0, ap_route[ap_wp][1]), d = sub(w, pmv.pos);
        if (hdist(w, pmv.pos) < 1.f) ap_wp = (ap_wp + 1) % NAP;
        d.y = 0.f;
        d = mul(d, 1.f / maxf(k64_sqrtf(dot(d, d)), 1e-3f));
        float ey = wrap_pi(yaw_to(pmv.pos, w) - cam.yaw);
        in.look_x = clampf(ey * 1.5f, -1.f, 1.f);
        in.look_y = clampf((-12.f * DEG - cam.pitch) * 3.f, -1.f, 1.f);
        fwd = dot(d, cfw);
        strafe = dot(d, crt);
      }
      if (mag == 0) reload = true;
    }
    if (p_dead_t > 0.f) {
      fwd = strafe = 0.f; fire = ads = jump = false;
      in.look_x = in.look_y = 0.f;
      if ((p_dead_t -= dt) <= 0.f) player_respawn();
    }

    // ---- movement: full tilt runs; aiming (or just fired) walks and faces the crosshair
    ads_k = clampf(ads_k + (ads ? dt : -dt) * 6.f, 0.f, 1.f);
    aim_hold = fire ? 0.6f : aim_hold - dt;
    bool aiming = ads || aim_hold > 0.f;
    float tilt = k64_sqrtf(fwd * fwd + strafe * strafe);
    k64_vec3_t mvv = V(0, 0, 0);
    if (tilt > 0.05f) {
      float sp = aiming ? 2.4f : tilt > 0.85f ? 5.2f : 2.4f;
      mvv = mul(add(mul(cfw, fwd), mul(crt, strafe)), sp / maxf(tilt, 1.f));
    }
    if (jump && p_ground) p_vy = 6.f;
    else if (p_ground && p_vy <= 0.f) p_vy = -3.f;
    else p_vy -= 20.f * dt;
    k64_vec3_t before = pmv.pos;
    k64_colmesh_result_t res;
    k64_colmesh_move(&mesh, &pmv, V(mvv.x * dt, p_vy * dt, mvv.z * dt), p_ground, &res);
    p_ground = res.ground;
    if (res.ground && p_vy < 0.f) p_vy = 0.f;
    if (res.ceiling && p_vy > 0.f) p_vy = 0.f;
    for (int k = 0; k < NENEMY; k++) {                       // soldiers and barrels push the player out
      if (enemy[k].state == S_DIE) continue;
      k64_vec3_t d = sub(pmv.pos, enemy[k].pos);
      d.y = 0.f;
      float l = k64_sqrtf(dot(d, d)), r = 0.4f + 0.35f;
      if (l < r && l > 1e-3f) pmv.pos = add(pmv.pos, mul(d, (r - l) / l));
    }
    for (int k = 0; k < NBARREL; k++) {
      if (!barrel[k].alive) continue;
      k64_vec3_t d = sub(pmv.pos, barrel[k].pos);
      d.y = 0.f;
      float l = k64_sqrtf(dot(d, d)), r = 0.3f + 0.35f;
      if (l < r && l > 1e-3f) pmv.pos = add(pmv.pos, mul(d, (r - l) / l));
    }
    p_speed = hdist(pmv.pos, before) / dt;
    if (p_ground && p_speed > 0.5f) {
      float prev = step_acc;
      step_acc += p_speed * dt;
      if ((int)(prev / 1.6f) != (int)(step_acc / 1.6f)) play(V_STEP, step_s, STEP_N, 0x10000 + (u32)(rnd() * 6000.f), 6000.f, 6000.f);
    }
    if (pmv.pos.y < -5.f) k64_colmesh_mover_init(&pmv, spawn, 0.35f, 1.75f);

    // ---- hero: heading and clip
    hero.pos = pmv.pos;
    if (p_dead_t <= 0.f) {
      float want = hero.yaw;
      if (aiming) want = cam.yaw;
      else if (p_speed > 0.3f) want = k64_atan2f(mvv.x, -mvv.z);
      float dy = wrap_pi(want - hero.yaw), turn = 12.f * dt;
      hero.yaw = wrap_pi(hero.yaw + clampf(dy, -turn, turn));
      int c = aiming ? (p_speed > 0.3f ? C_AIMWALK : C_AIM) : p_speed > 3.6f ? C_RUN : p_speed > 0.3f ? C_WALK : C_IDLE;
      set_clip(&hero, c);
    }
    float rate = hero.clip == C_RUN ? p_speed / 5.2f : hero.clip == C_WALK || hero.clip == C_AIMWALK ? p_speed / 1.5f : 1.f;
    hero.frame += dt * 30.f * clampf(rate, 0.5f, 1.8f);
    hero.pframe += dt * 30.f;
    hero.blend = sat(hero.blend + dt / 0.15f);
    hero.flash_t -= dt;
    enemy_pose(&hero);

    // ---- camera: over the shoulder, closer and narrower while aiming
    cam.dist = 3.6f - 1.6f * ads_k;
    cam.shoulder = 0.45f + 0.2f * ads_k;
    cam.height = 1.6f - 0.05f * ads_k;
    cam.fov = (65.f - 17.f * ads_k) * DEG;
    if (ads) { cam.turn_speed = 1.3f; cam.pitch_speed = 1.f; } else { cam.turn_speed = 2.4f; cam.pitch_speed = 1.6f; }
    k64_cam_tps_update(&cam, pmv.pos, hero.yaw, fwd > -0.2f ? p_speed : 0.f, &in, dt, &view);
    float flare_str = sat(sky.sun.y * 4.f) * (1.f - wx.cur.overcast);
    k64_mat4_t proj;
    k64_mat4_perspective(&proj, view.fov, (float)W / H, NEAR, FAR);
    k64_view_matrix(&view, &vmx);
    view_mx = vmx;
    k64_mat4_mul(&viewproj, &proj, &vmx);
    ear_eye = view.eye;
    ear_right = V(vmx.m[0][0], vmx.m[1][0], vmx.m[2][0]);

    // ---- weapon
    fire_cd -= dt;
    bloom = clampf(bloom - 3.f * dt, 0.f, 3.f);
    shot_noise_t += dt;
    if (reload && reload_t <= 0.f && mag < 30 && reserve > 0) {
      reload_t = 1.6f;
      play(V_CLICK, click_s, CLICK_N, 0xC000, 7000.f, 7000.f);
    }
    if (reload_t > 0.f && (reload_t -= dt) <= 0.f) {
      int n = 30 - mag < reserve ? 30 - mag : reserve;
      mag += n; reserve -= n;
      play(V_CLICK, click_s, CLICK_N, 0x14000, 7000.f, 7000.f);
    }
    if (fire && fire_cd <= 0.f && reload_t <= 0.f && absf(wrap_pi(hero.yaw - cam.yaw)) < 20.f * DEG) {
      fire_cd = 0.1f;
      if (mag > 0) {
        mag--;
        hero.flash_t = 0.05f;
        shot_noise_t = 0.f;
        float spread = ((1.4f - 1.f * ads_k) + (p_speed > 0.5f ? 0.8f : 0.f) + bloom) * DEG;
        bloom = minf(bloom + 0.35f, 3.f);
        k64_vec3_t dir = k64_cam_dir(cam.yaw, cam.pitch);
        k64_vec3_t up = k64_vec3_cross(crt, dir);
        float a = rnd() * 2.f * K64_PI, r = k64_sqrtf(rnd()) * spread;
        dir = k64_vec3_normalize(add(dir, add(mul(crt, k64_cosf(a) * r), mul(up, k64_sinf(a) * r))));
        player_shoot(view.eye, dir, hero.muzzle);
        cam.pitch = clampf(cam.pitch + 0.5f * DEG * (1.f - 0.5f * ads_k), cam.pitch_min, cam.pitch_max);
        play_at(V_SHOT0 + (int)(shot_alt++ & 1), shot_s, SHOT_N, 0x10000, 22000.f, hero.muzzle);
      } else play(V_CLICK, click_s, CLICK_N, 0x10000, 6000.f, 6000.f);
    }
    if (mag == 0 && reserve > 0 && reload_t <= 0.f && fire) reload_t = 1.6f;

    // ---- world update (frozen while paused)
    if (fe_state() != FE_PAUSE) {
      p_hurt_t += dt;
      if (p_hurt_t > 4.f && p_dead_t <= 0.f) p_hp = minf(p_hp + 20.f * dt, 100.f);
      dmg_flash = sat(dmg_flash - dt * 1.5f);
      hitmark_t -= dt;
      k64_vec3_t peye = player_eye();
      for (int k = 0; k < NENEMY; k++) enemy_update(&enemy[k], k, dt, peye);
      for (int i = 0; i < NBARREL; i++) {
        barrel_t *b = &barrel[i];
        if (b->alive && b->fuse >= 0.f && (b->fuse -= dt) < 0.f) explode(i);
        if (!b->alive && (b->respawn -= dt) <= 0.f && hdist(b->pos, pmv.pos) > 3.f) { b->alive = true; b->hits = 0; b->fuse = -1.f; }
      }
      for (int i = 0; i < NTRACER; i++) tracer[i].age += dt;
      if (tracer_next == 0) for (int i = 0; i < NTRACER; i++) tracer[i].age = 1.f;
    }

    k64_weather_update(&wx, dt, view.eye);
    {   // motion blur follows how fast the camera turns
      static k64_vec3_t fwd0;
      k64_vec3_t fwd = V(vmx.m[0][2], vmx.m[1][2], vmx.m[2][2]);
      sc.mblur = sat((1.f - dot(fwd, fwd0)) * 400.f) * 0.5f;
      fwd0 = fwd;
    }
    // ---- finish the previous frame (its list ran while the CPU did the work above)
    u32 t1 = k64_count();
    if (prev_fb) {
      u32 st = k64_kgfx_wait();
      rsp_us = K64_US(k64_count() - t1);     // RSP / RDP time not hidden behind the CPU
      if (prev_abuf) k64_audio_submit(prev_abuf);
      k64_tex_tmem_forget();
      k64_rmode_forget();
      if (st) k64_printf("[103] kgfx status %x\n", st);
      if (frame == 1) {   // the first scene, before the post chain
        k64_surface_t scr = *prev_fb;
        scr.pixels = prev_tgt;
        k64_rdp_wait_idle();
        k64_dcache_invalidate(prev_tgt, prev_fb->stride * prev_fb->height);
        if (prev_day > 0.5f) check_frame(&scr, prev_clear);
        else k64_printf("[103] frame check skipped (night)\n");
        k64_printf("[103] self-test %s (%u failures / %u checks)\n", fails ? "FAIL" : "PASS", fails, checks);
      }

      sc_post(prev_fb);
      if (sc_on(SC_FLARE)) k64_flare_draw(&flare, &glow, prev_flare, W, H);
      k64_tex_tmem_forget();
      // ---- HUD: damage flash, crosshair, hit marker, health, radar
      k64_rdp_set_other_modes(K64_OM_1C_XLU);
      k64_rdp_set_combine(K64_CC_PRIM);
      bool hud = fe_state() == FE_PLAY || fe_state() == FE_PAUSE;   // none behind the title and menus
      if (hud) {
        if (dmg_flash > 0.01f || p_dead_t > 0.f) {
          k64_rdp_set_prim_color(rgba(0.7f, 0.f, 0.f, p_dead_t > 0.f ? 0.55f : dmg_flash * 0.45f));
          k64_rdp_fill_rect(0, 0, W, H);
        }
        if (p_dead_t <= 0.f) {
          int g = 2 + (int)((bloom * 2.f + 3.f) * (1.f - 0.5f * ads_k));
          k64_rdp_set_prim_color(ads_k > 0.5f ? 0xFFFFFFE0 : 0xFFFFFFA0);
          k64_rdp_fill_rect(160 - g - 5, 119, 160 - g, 121);
          k64_rdp_fill_rect(160 + g, 119, 160 + g + 5, 121);
          k64_rdp_fill_rect(159, 120 - g - 5, 161, 120 - g);
          k64_rdp_fill_rect(159, 120 + g, 161, 120 + g + 5);
        }
        if (hitmark_t > 0.f) {
          k64_rdp_set_prim_color(0xFF4030FF);
          for (int i = 0; i < 4; i++) {
            int dx = i & 1 ? 1 : -1, dy = i & 2 ? 1 : -1;
            k64_rdp_fill_rect(160 + dx * 6 - 1, 120 + dy * 6 - 1, 160 + dx * 6 + 2, 120 + dy * 6 + 2);
          }
        }
        k64_rdp_set_prim_color(0x00000080);
        k64_rdp_fill_rect(8, 222, 90, 230);
        k64_rdp_set_prim_color(p_hp > 30.f ? 0x60E060E0 : 0xFF3020E0);
        k64_rdp_fill_rect(9, 223, 9 + (int)(p_hp * 0.8f), 229);
        const int rx = 290, ry = 110, rr = 24;                  // radar: 30 m, camera forward up
        k64_rdp_set_prim_color(0x00000090);
        k64_rdp_fill_rect(rx - rr, ry - rr, rx + rr, ry + rr);
        k64_rdp_set_prim_color(0x6080FFFF);
        k64_rdp_fill_rect(rx - 1, ry - 1, rx + 2, ry + 2);
        float cy_ = k64_cosf(cam.yaw), sy_ = k64_sinf(cam.yaw);
        for (int k = 0; k < NENEMY; k++) {
          if (enemy[k].state == S_DIE) continue;
          float dx = enemy[k].pos.x - pmv.pos.x, dz = enemy[k].pos.z - pmv.pos.z;
          float sx = dx * cy_ + dz * sy_, sz = -dx * sy_ + dz * cy_;   // view space: x right, z back
          int px_ = rx + (int)(sx * 0.8f), py_ = ry + (int)(sz * 0.8f);
          if (px_ < rx - rr + 1 || px_ > rx + rr - 2 || py_ < ry - rr + 1 || py_ > ry + rr - 2) continue;
          k64_rdp_set_prim_color(enemy[k].state == S_COMBAT ? 0xFF3020FF : 0xFFB040FF);
          k64_rdp_fill_rect(px_ - 1, py_ - 1, px_ + 2, py_ + 2);
        }
      }
      k64_rmode_forget();
      int hh = (int)hour, mm = (int)((hour - (float)hh) * 60.f);
      if (sc.show_fps) {
        k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  103 tps  %s", fails ? "FAIL" : "PASS");
        k64_text_printf(8, 20, 0xFFE040FF, "%02d:%02d %s%s  kills %d", hh, mm, k64_wx_names[wx.type], wx.random ? " (rnd)" : "", kills);
        k64_text_printf(8, 32, 0xC0E0FFFF, "q %4u cpu %5u us rsp %5u us", drawn_q, cpu_us, rsp_us);
      }
      if (hud) {
        k64_text_printf(236, 222, reload_t > 0.f ? 0xFFE040FF : 0xFFFFFFFF, reload_t > 0.f ? "RELOAD" : "%2d / %3d", mag, reserve);
        if (p_dead_t > 0.f) k64_text_printf(132, 110, 0xFFFFFFFF, "YOU DIED");
        if (play_kind == PLAY_MISSION)
          k64_text_printf(8, 208, 0xFFE040FF, "%s  %d/%d  LIVES %d", missions[mission].name, kills, missions[mission].target, 3 - deaths);
        else if (play_kind == PLAY_SURVIVAL) {
          int left = (int)(dur_secs[fe_dur] - play_t);
          k64_text_printf(8, 208, 0xFFE040FF, "KILLS %d  %d:%02d  LIVES %d", kills, left / 60, left % 60, 3 - deaths);
        }
        if (over_t > 0.f) {
          const char *s = play_kind == PLAY_MISSION ? (won ? "MISSION COMPLETE" : "MISSION FAILED")
                                                    : (won ? "TIME UP" : "GAME OVER");
          k64_text_printf(W / 2 - 4 * (int)__builtin_strlen(s), 70, won ? 0x80FF80FF : 0xFF6040FF, "%s", s);
        }
      }
      fe_draw();
      sc.cpu_us = cpu_us;
      sc.rsp_us = rsp_us;
      sc_overlay();
      if ((frame & 63) == 0)
        k64_printf("[103] frame %u pos %d,%d,%d hp %d kills %d deaths %d %s q %u cpu %u us rsp %u us post %u us fps %d\n", frame - 1, (int)pmv.pos.x,
                   (int)pmv.pos.y, (int)pmv.pos.z, (int)p_hp, kills, deaths, k64_wx_names[wx.type], drawn_q, cpu_us, rsp_us, sc.post_us, (int)sc.fps);
    }
    // Triple buffering: this frame's target is known before frame N is shown, so the CPU prepares
    // and builds this frame while the RDP still draws frame N (k64_display_next). Not with the lens
    // flare (reads frame N's depth) or reflections (rewrite a texture frame N samples).
    bool late = prev_fb && (sc_on(SC_FLARE) || sc_on(SC_REFLECT));
    const k64_surface_t *fb = prev_fb && !late ? k64_display_next(prev_fb) : NULL;
    u16 *tgt = NULL;
    if (fb) {
      tgt = sc_target(fb);
      k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, tgt, zbuf);
    }
    k64_rdp_flush();
    if (prev_fb && !fb) {   // frame N done on the RDP: show it
      k64_rdp_wait_idle();
      k64_display_show(prev_fb);
    }
    k64_pad_poll_end();
    u32 t2 = k64_count();
    // ---- what this frame's list reads (the previous list is done)
    // the previous frame's depth is in zbuf: test the sun against it before the clear
    if (prev_fb && sc_on(SC_FLARE)) k64_flare_update(&flare, &prev_vp, sky.sun, zbuf, W, H, dt);
    for (int i = 0; i < 3; i++)                              // fountain spray: drops out of the bowl
      part_add(V(rnds() * 0.15f, 2.3f, rnds() * 0.15f), V(rnds() * 1.1f, 2.2f + rnd() * 1.2f, rnds() * 1.1f), 0.8f, 0.06f,
               0xB0D0F0A0, K64_GLOW_STAR);
    part_update(dt);
    k64_decal_update(&decals, dt);
    {   // blob shadows under the soldiers and the player, fainter at night
      u32 a = (u32)(50.f + 100.f * sky.day);
      k64_decal_reset(&shadows);
      for (int k = 0; k <= NENEMY; k++) {
        const enemy_t *e = k < NENEMY ? &enemy[k] : &hero;
        if (e->drawn || k == NENEMY) k64_decal_add(&shadows, e->pos, V(0, 1, 0), V(0, 0, 1), 0.42f, 0.42f, a);
      }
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
      k64_mixer_build(&mixer, recs, MAXREC, abuf, FRAMES);
    }

    u16 clear16 = k64_rgba16(sky.fog[0], sky.fog[1], sky.fog[2], 255);
    k64_kgfx_list_t vl;
    if (fb) {   // clear behind frame N, build, then show frame N once the RDP is idle
      k64_rdp_clear_z();   // the sky dome and the ground cover every pixel: no colour clear
      k64_rdp_flush();
      draw(&vl, &viewproj, view.eye, fog0, fog1, abuf != 0, recs);
      k64_rdp_wait_idle();
      k64_display_show(prev_fb);
      const k64_surface_t *a = k64_display_acquire();
      K64_ASSERT(a == fb);
      (void)a;
    } else {
      fb = k64_display_acquire();
      tgt = sc_target(fb);
      k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, tgt, zbuf);
      k64_rdp_clear_z();   // the sky dome and the ground cover every pixel: no colour clear
      draw(&vl, &viewproj, view.eye, fog0, fog1, abuf != 0, recs);
    }
    k64_rdp_set_fog_color(k64_sky_fog_rgba(&sky));
    draw_kick(&vl);   // finished next frame
    cpu_us = K64_US(t1 - t0) + K64_US(k64_count() - t2);
    prev_fb = fb;
    prev_tgt = tgt;
    prev_abuf = abuf;
    prev_clear = clear16;
    prev_day = sky.day;
    prev_vp = viewproj;
    prev_flare = flare_str;
  }
}
