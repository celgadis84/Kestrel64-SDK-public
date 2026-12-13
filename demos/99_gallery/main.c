// Demo 99 — technique gallery: a night courtyard where the SDK's advanced techniques are shown
// together, one labelled camera station each. New techniques are added here as new stations.
//
// Stations (the camera glides between them; D-pad left / right picks one, A: auto tour on / off):
//   1 planar mirror floor (k64/fx/mirror.h): the courtyard drawn a second time from the camera
//     mirrored in the floor into a 160x120 image, laid on the polished stone as a Fresnel layer
//   2 RSP point lights (K64_KGFX_POINTLIGHTS): two flickering braziers and two wandering wisps
//     light the floor, walls, columns and statue per vertex on top of a dim moonlight
//   3 projected shadow (k64/shadow.h): the statue drawn from the slowly turning moon into a
//     44x44 map, which the floor samples (bilinear) and multiplies into its lighting
//   4 emboss walls (k64/rdpmode.h): procedural bricks, 2-cycle RDP bump on top of the vertex
//     lighting, each wall's bump offset following the nearest wisp
//   5 toon + wind (k64/fx/toon.h, k64/fx/wind.h): the statue's ball cel-shaded with an ink
//     hull; banners and the grass ring sway in the gusts, wind lines drift across
//   6 heat haze (k64/fx/distort.h): the air over both flames re-sampled by the RDP in wavy cells
//   7 the whole courtyard with the post chain (showcase layer: bloom, colour grade, vignette,
//     motion blur; L opens the graphics options)
//
// Frame-0 self-test: kgfx status of the three passes, a non-empty mirror layer, a shadow map
// with shadowed texels.
#include <k64/k64.h>
#include <k64/fx/mirror.h>
#include <k64/fx/toon.h>
#include <k64/fx/wind.h>
#include <k64/fx/distort.h>
#include "../common/showcase.h"

#define W      320
#define H      240
#define UNIT   256                    // model units per world unit
#define E      6.f                    // courtyard half size (world units)
#define GRID   16                     // floor vertices per side
#define WALL_H 1.4f
#define COL_N  6
#define COL_R  5.1f                   // column ring radius
#define SEGS   15                     // sphere segments around
#define RINGS  11
#define NPL    4
#define NOBJ   48
#define SMAP   44                     // shadow map side (44 x 44 RGBA16: one TMEM load)
#define BRICK  64                     // brick height texture side (I8: all TMEM)
#define TPU    40.f                   // brick texels per world unit
#define BALL_Q (8 * 12)               // toon ball quads
#define NBLADE 120
#define NFLAG  2
#define FCOLS  8                      // banner strip quads
#define FLAG_L 1.3f
#define CW     16                     // heat haze cells
#define CH     4
#define ST_TOON 4                     // station index with the toon ball

static k64_vtx_t floor_v[GRID][GRID] K64_ALIGN(16);
static k64_vtx_t wall_v[4][3][GRID] K64_ALIGN(16);
static k64_vtx_t col_v[2][9] K64_ALIGN(16);
static k64_vtx_t sphere_v[RINGS][SEGS + 1] K64_ALIGN(16);
static k64_vtx_t stone_cube[24] K64_ALIGN(16);
static k64_vtx_t bowl_cube[24] K64_ALIGN(16);
static k64_vtx_t mark_cube[NPL][24] K64_ALIGN(16);
static k64_vtx_t ball_v[4 * BALL_Q] K64_ALIGN(16), ball_hull[4 * BALL_Q] K64_ALIGN(16);
static k64_vtx_t blade_src[4 * NBLADE], blade_v[4 * NBLADE] K64_ALIGN(16);
static k64_vtx_t flag_src[4 * FCOLS], flag_v[NFLAG][4 * FCOLS] K64_ALIGN(16);
static k64_vec3_t blade_root[NBLADE];
static float blade_h[NBLADE];
static k64_mtxfx_t mtx[NOBJ] K64_ALIGN(16);
static k64_mtxfx_t sh_mtx[2] K64_ALIGN(16);
static k64_kgfx_lights_t lights[NOBJ] K64_ALIGN(16);
static k64_kgfx_plights_t plights[NOBJ];
static k64_kgfx_texgen_t ball_tg;
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[4096] K64_ALIGN(16);
static u64 sh_list[256] K64_ALIGN(16);
static u64 rdp_cmds[256] K64_ALIGN(16);
static u16 shadow_buf[SMAP * SMAP] K64_ALIGN(64);
static u8 brick_px[BRICK * BRICK] K64_ALIGN(8);
static k64_distort_off_t haze_off[(W / CW) * (H / CH)];
static k64_shadow_t sh;
static k64_tex_t brick;
static k64_toon_t toon;
static k64_wind_t wind;
static k64_mat_t flag_m, grass_m;
static k64_geo_t ball_g;
static u32 nobj, ncmd;

static const u8 plcol[NPL][3] = { { 255, 140, 40 }, { 255, 120, 30 }, { 60, 140, 255 }, { 200, 70, 255 } };

typedef struct {
  const char *title, *line;
  float r, h, ty, spin;              // camera orbit radius, height, look-at height, orbit speed
} station_t;
static const station_t stations[] = {
  { "PLANAR MIRROR FLOOR", "scene redrawn mirrored, Fresnel layer", 3.9f, 0.55f, 0.9f, 0.10f },
  { "RSP POINT LIGHTS", "4 lights per vertex in a kgfx overlay", 4.3f, 3.6f, 0.2f, 0.07f },
  { "PROJECTED SHADOW", "statue seen from the moon, 44x44 map", 3.4f, 2.6f, 0.4f, 0.06f },
  { "EMBOSS BRICK WALLS", "2-cycle RDP bump, nearest wisp light", 4.8f, 0.9f, 1.0f, 0.05f },
  { "TOON + WIND", "cel bands + ink hull, grass in wind", 3.2f, 1.6f, 1.5f, 0.08f },
  { "HEAT HAZE", "RDP resamples the air over the flames", 4.2f, 1.2f, 1.3f, 0.06f },
  { "COURTYARD + POST FX", "bloom + vignette  (L: grade, blur)", 4.4f, 2.0f, 1.0f, 0.05f },
};
#define NST ((int)K64_ARRAY_LEN(stations))
#define ST_TIME 9.f

// ---- geometry ----------------------------------------------------------------------------------
static k64_vtx_t vtx(k64_vec3_t p, k64_vec3_t n, u8 r, u8 g, u8 b) {
  return (k64_vtx_t){ (s16)(p.x * UNIT), (s16)(p.y * UNIT), (s16)(p.z * UNIT), k64_kgfx_pack_normal(n.x, n.y, n.z),
                      r, g, b, 255, 0, 0 };
}

static void build_floor(void) {
  for (int z = 0; z < GRID; z++)
    for (int x = 0; x < GRID; x++) {
      int k = (x + z) & 1;
      k64_vec3_t p = { -E + 2 * E * x / (GRID - 1), 0, -E + 2 * E * z / (GRID - 1) };
      floor_v[z][x] = vtx(p, (k64_vec3_t){ 0, 1, 0 }, (u8)(70 + 26 * k), (u8)(74 + 24 * k), (u8)(88 + 20 * k));
    }
}

// Wall k faces the centre; rows go up, columns along n x up so that row x column = n (front).
// s runs along the wall, t down from the top (the brick texture's +t is the bitangent -y).
static void build_walls(void) {
  static const k64_vec3_t nrm[4] = { { 0, 0, 1 }, { -1, 0, 0 }, { 0, 0, -1 }, { 1, 0, 0 } };
  for (int k = 0; k < 4; k++) {
    k64_vec3_t n = nrm[k], c = k64_vec3_cross(n, (k64_vec3_t){ 0, 1, 0 });
    k64_vec3_t o = k64_vec3_sub(k64_vec3_scale(n, -E), k64_vec3_scale(c, E));
    for (int r = 0; r < 3; r++)
      for (int i = 0; i < GRID; i++) {
        float along = 2 * E * i / (GRID - 1);
        k64_vec3_t p = k64_vec3_add(o, k64_vec3_scale(c, along));
        p.y = WALL_H * r / 2;
        k64_vtx_t *v = &wall_v[k][r][i];
        *v = vtx(p, n, 150, 140, 124);
        v->s = (s16)(along * TPU * 32);
        v->t = (s16)((WALL_H - p.y) * TPU * 32);
      }
  }
}

static void build_column(void) {   // unit cylinder: radius 1, y 0..1, 8 sides
  for (int r = 0; r < 2; r++)
    for (int i = 0; i <= 8; i++) {
      float a = 2 * K64_PI * i / 8, c = k64_cosf(a), s = k64_sinf(a);
      col_v[r][i] = vtx((k64_vec3_t){ c, (float)r, s }, (k64_vec3_t){ c, 0, s }, 196, 188, 170);
    }
}

static void build_sphere(void) {
  for (int r = 0; r < RINGS; r++) {
    float th = K64_PI * r / (RINGS - 1), y = k64_cosf(th), s = k64_sinf(th);
    for (int i = 0; i <= SEGS; i++) {
      float ph = 2 * K64_PI * i / SEGS, x = s * k64_cosf(ph), z = s * k64_sinf(ph);
      sphere_v[r][i] = vtx((k64_vec3_t){ x, y, z }, (k64_vec3_t){ x, y, z }, 210, 214, 224);
    }
  }
}

static void build_cube(k64_vtx_t *v, u8 r, u8 g, u8 b) {   // -1..1
  static const s8 corner[8][3] = { {-1,-1,-1}, {1,-1,-1}, {1,1,-1}, {-1,1,-1}, {-1,-1,1}, {1,-1,1}, {1,1,1}, {-1,1,1} };
  static const u8 face[6][4] = { {0,3,2,1}, {4,5,6,7}, {0,1,5,4}, {3,7,6,2}, {0,4,7,3}, {1,2,6,5} };
  for (int f = 0; f < 6; f++) {
    const s8 *a = corner[face[f][0]], *b0 = corner[face[f][1]], *c = corner[face[f][2]];
    k64_vec3_t n = k64_vec3_normalize(k64_vec3_cross((k64_vec3_t){ b0[0] - a[0], b0[1] - a[1], b0[2] - a[2] },
                                                     (k64_vec3_t){ c[0] - a[0], c[1] - a[1], c[2] - a[2] }));
    for (int k = 0; k < 4; k++) {
      const s8 *p = corner[face[f][k]];
      v[f * 4 + k] = vtx((k64_vec3_t){ p[0], p[1], p[2] }, n, r, g, b);
    }
  }
}

// Toon ball: unit UV sphere as k64/geo.h quads (smooth normals), and its ink hull.
static void build_ball(void) {
  k64_geo_init(&ball_g, ball_v, BALL_Q, UNIT);
  k64_geo_color(&ball_g, 225, 205, 160);
  static const int di[4] = { 1, 1, 0, 0 }, dj[4] = { 0, 1, 1, 0 };   // BL BR TR TL
  for (int i = 0; i < 8; i++)
    for (int j = 0; j < 12; j++) {
      k64_vtx_t *v = &ball_v[ball_g.nq++ * 4];
      for (int k = 0; k < 4; k++) {
        float th = K64_PI * (i + di[k]) / 8, ph = 2 * K64_PI * (j + dj[k]) / 12, st = k64_sinf(th);
        k64_vec3_t n = { st * k64_cosf(ph), k64_cosf(th), -st * k64_sinf(ph) };
        v[k] = vtx(n, n, ball_g.r, ball_g.g, ball_g.b);
      }
    }
  k64_toon_hull(ball_hull, ball_v, ball_g.nq * 4, 0.05f * UNIT, 16, 14, 26);
}

static u32 rng = 0x99C0FFEEu;
static float rnd(void) {
  rng = rng * 1664525u + 1013904223u;
  return (float)(rng >> 8) / 16777216.f;
}

// Grass ring around the pedestal (thin quads, unlit, darker at the root) and the banner strip:
// local x from the pole, y 1.9 .. 2.5, two halves.
static void build_wind(void) {
  for (int i = 0; i < NBLADE; i++) {
    float a = rnd() * 2 * K64_PI, d = 0.85f + 0.8f * rnd(), yaw = rnd() * K64_PI, h = 0.22f + 0.25f * rnd();
    k64_vec3_t c = { d * k64_cosf(a), 0, d * k64_sinf(a) };
    float bx = 0.035f * k64_cosf(yaw), bz = 0.035f * k64_sinf(yaw);
    const k64_vec3_t p[4] = { { c.x - bx, 0, c.z - bz }, { c.x + bx, 0, c.z + bz },
                              { c.x + bx * 0.15f, h, c.z + bz * 0.15f }, { c.x - bx * 0.15f, h, c.z - bz * 0.15f } };
    for (int k = 0; k < 4; k++) {
      bool tip = k >= 2;
      blade_src[i * 4 + k] = vtx(p[k], (k64_vec3_t){ 0, 1, 0 }, tip ? 70 : 18, tip ? 120 : 42, tip ? 64 : 26);
    }
    blade_root[i] = c;
    blade_h[i] = h;
  }
  for (int q = 0; q < FCOLS; q++) {
    float x0 = FLAG_L * q / FCOLS, x1 = FLAG_L * (q + 1) / FCOLS;
    bool red = q < FCOLS / 2;
    const float px[4] = { x0, x1, x1, x0 }, py[4] = { 1.9f, 1.9f, 2.5f, 2.5f };
    for (int k = 0; k < 4; k++)
      flag_src[q * 4 + k] = vtx((k64_vec3_t){ px[k], py[k], 0 }, (k64_vec3_t){ 0, 0, 1 }, red ? 200 : 230,
                                red ? 40 : 180, red ? 50 : 60);
  }
}

// ---- drawing -----------------------------------------------------------------------------------
typedef struct {
  const k64_mat4_t *viewproj, *view;
  k64_kgfx_light_t moon;
  k64_kgfx_plight_t pl[NPL];
  bool lit;                           // lighting on (unlit = emissive markers / flames)
  bool toon;                          // toon ball instead of the lit sphere
} pass_t;

// Model matrix for the next object: MTX, and for lit objects its light + point light blocks.
static void object(k64_kgfx_list_t *l, const pass_t *ps, const k64_mat4_t *model) {
  k64_mat4_t sc, vm, m;
  u32 o = nobj++;
  k64_mat4_scale(&sc, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
  k64_mat4_mul(&vm, model, &sc);
  k64_mat4_mul(&m, ps->viewproj, &vm);
  k64_mtx_to_fixed(&mtx[o], &m);
  k64_kgfx_mtx(l, &mtx[o]);
  if (!ps->lit) return;
  k64_kgfx_lights_set(&lights[o], &ps->moon, 1, 30, 32, 46, model);
  k64_kgfx_plights_set(&plights[o], &lights[o], ps->pl, NPL, &vm);
  k64_kgfx_lights(l, &lights[o]);
}

// RDP block of n words just written at rdp_cmds + ncmd.
static void rdp_block(k64_kgfx_list_t *l, u32 n) {
  k64_kgfx_rdp(l, rdp_cmds + ncmd, n * 8);
  ncmd += n;
}

// Grid of rows x cols vertices (cols <= 16), front = row direction x column direction.
static void grid(k64_kgfx_list_t *l, const k64_vtx_t *v, u32 rows, u32 cols) {
  k64_kgfx_vtx(l, v, cols, 0);
  for (u32 z = 1; z < rows; z++) {
    u32 cur = (z & 1) * 16, prev = 16 - cur;
    k64_kgfx_vtx(l, v + z * cols, cols, cur);
    for (u32 i = 0; i + 1 < cols; i++) k64_kgfx_tri2(l, prev + i, cur + i, cur + i + 1, prev + i, cur + i + 1, prev + i + 1);
  }
}

static void cube(k64_kgfx_list_t *l, const k64_vtx_t *v) {
  k64_kgfx_vtx(l, v, 24, 0);
  for (u32 f = 0; f < 6; f++) k64_kgfx_tri2(l, f * 4, f * 4 + 1, f * 4 + 2, f * 4, f * 4 + 2, f * 4 + 3);
}

static void sphere(k64_kgfx_list_t *l) {
  for (int r = 0; r < RINGS; r++) {
    u32 cur = (u32)(r & 1) * 16, prev = 16 - cur;
    k64_kgfx_vtx(l, sphere_v[r], SEGS + 1, cur);
    if (r)
      for (u32 i = 0; i < SEGS; i++) k64_kgfx_tri2(l, prev + i, cur + i + 1, cur + i, prev + i, prev + i + 1, cur + i + 1);
  }
}

static void trs(k64_mat4_t *m, float x, float y, float z, float sx, float sy, float sz, float ry) {
  k64_mat4_t t, r, s, tr;
  k64_mat4_translate(&t, x, y, z);
  k64_mat4_rotate_y(&r, ry);
  k64_mat4_scale(&s, sx, sy, sz);
  k64_mat4_mul(&tr, &t, &r);
  k64_mat4_mul(m, &tr, &s);
}

// model: local x, y, z to ax, ay, az, then pos
static void basis(k64_mat4_t *m, k64_vec3_t pos, k64_vec3_t ax, k64_vec3_t ay, k64_vec3_t az) {
  k64_mat4_identity(m);
  m->m[0][0] = ax.x; m->m[0][1] = ax.y; m->m[0][2] = ax.z;
  m->m[1][0] = ay.x; m->m[1][1] = ay.y; m->m[1][2] = ay.z;
  m->m[2][0] = az.x; m->m[2][1] = az.y; m->m[2][2] = az.z;
  m->m[3][0] = pos.x; m->m[3][1] = pos.y; m->m[3][2] = pos.z;
}

static void statue_pedestal(k64_mat4_t *m) { trs(m, 0, 0.6f, 0, 0.55f, 0.6f, 0.55f, 0.3f); }
static void statue_ball(k64_mat4_t *m, float t) { trs(m, 0, 1.85f, 0, 0.62f, 0.62f, 0.62f, t * 0.4f); }

static const k64_vec3_t brazier[2] = { { -1.8f, 0, -1.6f }, { 1.8f, 0, 1.6f } };
static const int flag_col[NFLAG] = { 2, 3 };   // columns on the upwind side: the banners blow inwards

static k64_vec3_t column_at(int c) {
  float a = 2 * K64_PI * c / COL_N + K64_PI / COL_N;
  return (k64_vec3_t){ COL_R * k64_cosf(a), 0, COL_R * k64_sinf(a) };
}

// Shadow pass: the statue, flat, from the moon into the map. Waits for it.
static u32 shadow_pass(float t) {
  k64_kgfx_list_t l;
  k64_mat4_t model, sc, m;
  k64_shadow_begin(&sh, 0x343A4CFF);
  k64_kgfx_begin(&l, sh_list, K64_ARRAY_LEN(sh_list));
  k64_kgfx_viewport(&l, &sh.vp);
  k64_kgfx_geommode(&l, 0, 0, 0);
  k64_mat4_scale(&sc, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
  for (int k = 0; k < 2; k++) {
    if (k) statue_ball(&model, t);
    else statue_pedestal(&model);
    k64_mat4_mul(&m, &model, &sc);
    k64_mat4_mul(&model, &sh.viewproj, &m);
    k64_mtx_to_fixed(&sh_mtx[k], &model);
    k64_kgfx_mtx(&l, &sh_mtx[k]);
    if (k) sphere(&l);
    else cube(&l, stone_cube);
  }
  k64_kgfx_end(&l);
  k64_dcache_writeback(sh_mtx, sizeof sh_mtx);
  k64_kgfx_run(&l);
  u32 s = k64_kgfx_wait();
  k64_shadow_end();
  k64_rmode_forget();
  k64_tex_tmem_forget();
  return s;
}

// One pass of the courtyard. mirror: the reflection pass (no floor, plain walls, no toon / wind
// props, front faces culled).
static void scene_pass(const k64_mat4_t *viewproj, const k64_viewport_t *view, pass_t *ps, float t, bool mirror) {
  k64_kgfx_list_t l;
  k64_mat4_t m;
  nobj = 0;
  ncmd = 0;
  ps->viewproj = viewproj;
  ps->lit = true;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, view);
  u32 cull = mirror ? K64_KGFX_CULL_FRONT : K64_KGFX_CULL_BACK;
  if (!mirror) {
    // floor: lit shade x shadow map
    rdp_block(&l, k64_shadow_cmds(rdp_cmds + ncmd, &sh, 0, 0, K64_OM_ZBUF));
    k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_TEX | K64_TRI_Z, 0, cull | K64_KGFX_LIGHTING | K64_KGFX_POINTLIGHTS);
    k64_mat4_identity(&m);
    object(&l, ps, &m);
    grid(&l, floor_v[0], GRID, GRID);
    // walls: emboss bricks, the bump offset per wall towards the nearest wisp
    rdp_block(&l, k64_tex_load_cmds(rdp_cmds + ncmd, 0, 0, &brick, K64_TEX_WRAP, K64_TEX_WRAP));
    rdp_block(&l, k64_emboss_cmds(rdp_cmds + ncmd, &brick, 0, 0, K64_OM_ZBUF, 0xFFFFFFFF));
    k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_TEX | K64_TRI_Z, 0, cull | K64_KGFX_LIGHTING | K64_KGFX_POINTLIGHTS);
    k64_mat4_identity(&m);
    object(&l, ps, &m);
    for (int k = 0; k < 4; k++) {
      const k64_vtx_t *a = &wall_v[k][1][0], *b = &wall_v[k][1][GRID - 1];
      k64_vec3_t c = { (a->x + b->x) * (0.5f / UNIT), WALL_H / 2, (a->z + b->z) * (0.5f / UNIT) };
      k64_vec3_t n = k64_kgfx_unpack_normal(a->norm), tan = k64_vec3_normalize((k64_vec3_t){ b->x - a->x, 0, b->z - a->z });
      k64_vec3_t lp = ps->pl[2].pos, lq = ps->pl[3].pos;
      if (k64_vec3_len(k64_vec3_sub(lq, c)) < k64_vec3_len(k64_vec3_sub(lp, c))) lp = lq;
      k64_vec3_t ld = k64_vec3_normalize(k64_vec3_sub(lp, c));
      s32 ds4, dt4;
      k64_emboss_offset(ld, tan, (k64_vec3_t){ 0, -1, 0 }, 1.f, &ds4, &dt4);
      float nl = k64_vec3_dot(n, ld);
      rdp_block(&l, k64_emboss_face_cmds(rdp_cmds + ncmd, &brick, 0, ds4, dt4, nl > 0 ? (u8)(230.f * (nl < 1 ? nl : 1)) : 0));
      grid(&l, wall_v[k][0], 3, GRID);
    }
  }
  rdp_block(&l, k64_rmode_cmds(rdp_cmds + ncmd, K64_RM_GOURAUD, 0));
  k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_Z, 0, cull | K64_KGFX_LIGHTING | K64_KGFX_POINTLIGHTS);
  if (mirror) {
    k64_mat4_identity(&m);
    object(&l, ps, &m);
    for (int k = 0; k < 4; k++) grid(&l, wall_v[k][0], 3, GRID);
  }
  for (int c = 0; c < COL_N; c++) {
    k64_vec3_t p = column_at(c);
    float a = 2 * K64_PI * c / COL_N + K64_PI / COL_N;
    trs(&m, p.x, 0, p.z, 0.32f, 2.8f, 0.32f, 0);
    object(&l, ps, &m);
    grid(&l, col_v[0], 2, 9);
    trs(&m, p.x, 2.9f, p.z, 0.45f, 0.1f, 0.45f, a);   // capital and base
    object(&l, ps, &m);
    cube(&l, stone_cube);
    trs(&m, p.x, 0.08f, p.z, 0.42f, 0.08f, 0.42f, a);
    object(&l, ps, &m);
    cube(&l, stone_cube);
  }
  // statue: pedestal and a slowly turning sphere (the toon ball at the toon station)
  statue_pedestal(&m);
  object(&l, ps, &m);
  cube(&l, stone_cube);
  bool toon_ball = ps->toon && !mirror;
  if (!toon_ball) {
    statue_ball(&m, t);
    object(&l, ps, &m);
    sphere(&l);
  }
  // braziers: stand and bowl
  for (int b = 0; b < 2; b++) {
    trs(&m, brazier[b].x, 0.45f, brazier[b].z, 0.08f, 0.45f, 0.08f, 0);
    object(&l, ps, &m);
    cube(&l, bowl_cube);
    trs(&m, brazier[b].x, 0.98f, brazier[b].z, 0.3f, 0.1f, 0.3f, K64_PI / 4);
    object(&l, ps, &m);
    cube(&l, bowl_cube);
  }
  // emissive: flames (flickering size) and wisps
  ps->lit = false;
  k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_Z, 0, cull);
  for (int k = 0; k < NPL; k++) {
    float s = k < 2 ? 0.14f + 0.04f * k64_sinf(t * 13.f + k * 2.f) : 0.07f;
    k64_vec3_t p = ps->pl[k].pos;
    if (k < 2) p.y -= 0.18f;
    trs(&m, p.x, p.y, p.z, s, k < 2 ? s * 1.6f : s, s, t * 2.f + k);
    object(&l, ps, &m);
    cube(&l, mark_cube[k]);
  }
  if (!mirror) {
    if (toon_ball) {   // cel bands by texgen from the view-space normal, then the ink hull
      k64_mat4_t mv;
      statue_ball(&m, t);
      object(&l, ps, &m);
      k64_mat4_mul(&mv, ps->view, &m);
      k64_toon_bind(&l, &toon, &ball_tg, &mv);
      k64_geo_draw(&l, ball_v, ball_g.nq);
      k64_toon_ink(&l, &toon);
      k64_geo_draw(&l, ball_hull, ball_g.nq);
    }
    // banners off the upwind columns, local x downwind
    ps->lit = true;
    k64_vec3_t d = wind.dir, side = { -d.z, 0, d.x };
    for (int f = 0; f < NFLAG; f++) {
      k64_vec3_t p = k64_vec3_add(column_at(flag_col[f]), k64_vec3_scale(d, 0.3f));
      basis(&m, p, d, (k64_vec3_t){ 0, 1, 0 }, side);
      object(&l, ps, &m);
      k64_mat_bind(&l, &flag_m);
      k64_geo_draw(&l, flag_v[f], FCOLS);
    }
    // grass and wind lines in world space
    ps->lit = false;
    k64_mat4_identity(&m);
    object(&l, ps, &m);
    k64_mat_bind(&l, &grass_m);
    k64_geo_draw(&l, blade_v, NBLADE);
    k64_wind_draw(&l, &wind);
  }
  k64_kgfx_end(&l);
  k64_dcache_writeback(rdp_cmds, ncmd * 8);
  k64_dcache_writeback(mtx, sizeof mtx[0] * nobj);
  k64_dcache_writeback(lights, sizeof lights[0] * nobj);
  k64_dcache_writeback(plights, sizeof plights[0] * nobj);
  k64_kgfx_run(&l);
}

static void lights_at(pass_t *ps, float t) {
  float ma = 2.2f + t * 0.12f;   // the moon wheels slowly round: the statue's shadow turns
  ps->moon = (k64_kgfx_light_t){ k64_vec3_normalize((k64_vec3_t){ 0.8f * k64_cosf(ma), 0.75f, 0.8f * k64_sinf(ma) }),
                                 64, 76, 112 };
  for (int b = 0; b < 2; b++) {
    float fl = 0.85f + 0.1f * k64_sinf(t * 11.f + b * 3.f) + 0.05f * k64_sinf(t * 23.f + b);
    ps->pl[b] = (k64_kgfx_plight_t){ { brazier[b].x, 1.3f, brazier[b].z }, 1.9f * fl,
                                     (u8)(plcol[b][0] * fl), (u8)(plcol[b][1] * fl), (u8)(plcol[b][2] * fl), 0 };
  }
  for (int k = 2; k < NPL; k++) {
    float a = t * (k == 2 ? 0.45f : -0.33f) + k * 2.1f, r = 2.7f + 0.6f * k64_sinf(t * 0.3f + k);
    ps->pl[k] = (k64_kgfx_plight_t){ { r * k64_cosf(a), 0.9f + 0.4f * k64_sinf(t * 0.9f + k), r * k64_sinf(a) }, 1.6f,
                                     plcol[k][0], plcol[k][1], plcol[k][2], 0 };
  }
}

// Wind: grass bent by the local push, banners rippled. Written back for this frame's pass.
static void wind_props(float dt, k64_vec3_t eye) {
  k64_wind_update(&wind, dt, eye);
  for (int i = 0; i < NBLADE; i++)
    k64_wind_bend(&blade_v[i * 4], &blade_src[i * 4], 4, k64_wind_push(&wind, blade_root[i]), 0, blade_h[i] * UNIT);
  k64_dcache_writeback(blade_v, sizeof blade_v);
  for (int f = 0; f < NFLAG; f++)
    k64_wind_flag(flag_v[f], flag_src, 4 * FCOLS, &wind, FLAG_L * UNIT, 0.16f * UNIT, f * 2.1f);
  k64_dcache_writeback(flag_v, sizeof flag_v);
}

static bool project(const k64_mat4_t *m, k64_vec3_t p, float *sx, float *sy) {
  float cx = m->m[0][0] * p.x + m->m[1][0] * p.y + m->m[2][0] * p.z + m->m[3][0];
  float cy = m->m[0][1] * p.x + m->m[1][1] * p.y + m->m[2][1] * p.z + m->m[3][1];
  float cw = m->m[0][3] * p.x + m->m[1][3] * p.y + m->m[2][3] * p.z + m->m[3][3];
  if (cw <= 0.05f) return false;
  *sx = (cx / cw * 0.5f + 0.5f) * W;
  *sy = (0.5f - cy / cw * 0.5f) * H;
  return true;
}

// Heat haze: a column of wavy cell offsets over each flame (its screen size from the
// projection), strongest in the middle of the column, fading to its edges.
static void haze(const k64_mat4_t *viewproj, float t) {
  const int cols = W / CW, rows = H / CH;
  k64_distort_clear(haze_off, cols, rows);
  for (int b = 0; b < 2; b++) {
    float bx, by, tx, ty;
    if (!project(viewproj, (k64_vec3_t){ brazier[b].x, 1.15f, brazier[b].z }, &bx, &by) ||
        !project(viewproj, (k64_vec3_t){ brazier[b].x, 2.4f, brazier[b].z }, &tx, &ty))
      continue;
    float hgt = by - ty, half = hgt * 0.3f, amp = 1.2f + hgt * 0.012f;
    if (hgt < 6.f) continue;
    int r0 = (int)(ty / CH), r1 = (int)(by / CH);
    for (int r = r0 < 0 ? 0 : r0; r <= r1 && r < rows; r++) {
      float v = ((r + 0.5f) * CH - ty) / hgt, env = k64_sinf(K64_PI * (v < 0 ? 0 : v > 1 ? 1 : v));
      float cx = tx + (bx - tx) * v;
      for (int c = 0; c < cols; c++) {
        float u = ((c + 0.5f) * CW - cx) / half;
        if (u <= -1.f || u >= 1.f) continue;
        float e = env * (1.f - u * u) * amp * 32.f;
        k64_distort_off_t *o = &haze_off[r * cols + c];
        o->dx += (s16)(e * k64_sinf(r * 0.8f - t * 9.f + c * 0.6f));
        o->dy += (s16)(0.35f * e * k64_sinf(r * 0.5f + t * 7.f));
      }
    }
  }
}

static float smooth(float x) { return x <= 0.f ? 0.f : x >= 1.f ? 1.f : x * x * (3.f - 2.f * x); }

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);   // also the heat haze's scratch copy
  static k64_mirror_t mir;
  k64_mirror_init(&mir, W, H, 1);
  k64_viewport_set(&vp, W, H);
  k64_shadow_init(&sh, shadow_buf, SMAP, SMAP);
  k64_emboss_bricks(brick_px, &brick, BRICK, BRICK, 32, 16, 3, true, 777);
  build_floor();
  build_walls();
  build_column();
  build_sphere();
  build_cube(stone_cube, 186, 178, 160);
  build_cube(bowl_cube, 70, 60, 54);
  for (int k = 0; k < NPL; k++) {
    build_cube(mark_cube[k], (u8)(160 + plcol[k][0] * 3 / 8), (u8)(160 + plcol[k][1] * 3 / 8),
               (u8)(160 + plcol[k][2] * 3 / 8));
  }
  build_ball();
  build_wind();
  k64_dcache_writeback(&vp, sizeof vp);
  k64_dcache_writeback(brick_px, sizeof brick_px);
  k64_dcache_writeback(wall_v, sizeof wall_v);
  k64_dcache_writeback(col_v, sizeof col_v);
  k64_dcache_writeback(sphere_v, sizeof sphere_v);
  k64_dcache_writeback(stone_cube, sizeof stone_cube);
  k64_dcache_writeback(bowl_cube, sizeof bowl_cube);
  k64_dcache_writeback(mark_cube, sizeof mark_cube);
  k64_dcache_writeback(ball_v, sizeof ball_v);
  k64_dcache_writeback(ball_hull, sizeof ball_hull);
  k64_toon_init(&toon, 0);
  static const u8 key[3] = { 240, 214, 168 }, amb[3] = { 84, 78, 120 };   // warm key, violet shade
  k64_toon_tint(&toon, key, amb);
  k64_wind_init(&wind, UNIT, 12, 0x99u);
  wind.dir = k64_vec3_normalize((k64_vec3_t){ 1.f, 0, 0.15f });
  wind.speed = 5.f;
  wind.box = 6.f;
  wind.alpha = 0.3f;
  k64_mat_init(&flag_m, 0, K64_MAT_TWO);
  k64_mat_init(&grass_m, 0, K64_MAT_UNLIT | K64_MAT_TWO);
  sc_init(SC_MBLUR | SC_BLOOM | SC_GRADE | SC_VIGNETTE, W, H);
  sc_set_preset(SC_CUSTOM);
  sc.fx = SC_BLOOM | SC_VIGNETTE;   // glow on the flames; the rest from the L menu

  const k64_vec3_t floor_q[4] = { { -E, 0, -E }, { E, 0, -E }, { E, 0, E }, { -E, 0, E } };
  const u32 clear = k64_rgba16(8, 10, 22, 255) * 0x10001u;
  k64_mat4_t proj, view, viewproj;
  k64_mat4_perspective(&proj, 60.f * K64_PI / 180.f, (float)W / H, 0.2f, 40.f);
  pass_t ps = { .view = &view };
  int st = 0, prev_st = 0, fails = 0;
  bool tour = true;
  float t = 0.f, st_t = 0.f, orbit = 0.6f;
  u32 cpu_us = 0, rsp_us = 0;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    sc_frame();
    const k64_pad_t *pad = sc_pad(&k64_pads[0]);
    u32 t0 = k64_count();
    float dt = sc.dt;
    t += dt;
    st_t += dt;
    int want = st;
    if (pad->pressed & K64_PAD_A) tour = !tour;
    if (pad->pressed & K64_PAD_RIGHT) want = (st + 1) % NST;
    if (pad->pressed & K64_PAD_LEFT) want = (st + NST - 1) % NST;
    if (tour && st_t > ST_TIME) want = (st + 1) % NST;
    if (want != st) {
      prev_st = st;
      st = want;
      st_t = 0.f;
    }
    // camera: orbit, radius / height / target blended from the previous station over 2.5 s
    const station_t *a = &stations[prev_st], *b = &stations[st];
    float k = smooth(st_t / 2.5f);
    float r = a->r + (b->r - a->r) * k, h = a->h + (b->h - a->h) * k, ty = a->ty + (b->ty - a->ty) * k;
    orbit += dt * (a->spin + (b->spin - a->spin) * k);
    k64_vec3_t eye = { r * k64_cosf(orbit), h, r * k64_sinf(orbit) };
    k64_mat4_lookat(&view, eye, (k64_vec3_t){ 0, ty, 0 }, (k64_vec3_t){ 0, 1, 0 });
    k64_mat4_mul(&viewproj, &proj, &view);
    lights_at(&ps, t);
    ps.toon = st == ST_TOON;
    if (ps.toon) {   // key light from over the camera's shoulder: the bands face the viewer
      k64_vec3_t kd = k64_vec3_normalize(k64_vec3_add(k64_vec3_normalize(eye), (k64_vec3_t){ -0.5f * eye.z / r, 0.9f, 0.5f * eye.x / r }));
      k64_toon_update(&toon, &view, kd);
    }
    wind_props(dt, eye);

    // shadow pass, then the floor's map coordinates from the moon's projection
    k64_shadow_aim(&sh, ps.moon.dir, (k64_vec3_t){ 0, 1.2f, 0 }, 1.35f);
    u32 s0 = shadow_pass(t);
    for (int z = 0; z < GRID; z++)
      for (int x = 0; x < GRID; x++) {
        k64_vtx_t *v = &floor_v[z][x];
        k64_shadow_st(&sh, (k64_vec3_t){ (float)v->x / UNIT, 0, (float)v->z / UNIT }, &v->s, &v->t);
      }
    k64_dcache_writeback(floor_v, sizeof floor_v);
    // reflection pass
    k64_mirror_begin(&mir, &viewproj, (k64_vec3_t){ 0, 1, 0 }, 0.f, clear);
    scene_pass(&mir.viewproj, &mir.vp, &ps, t, true);
    u32 s1 = k64_kgfx_wait();
    k64_rdp_wait_idle();
    k64_rmode_forget();
    k64_tex_tmem_forget();
    // main pass + mirror layer
    const k64_surface_t *fb = k64_display_acquire();
    u16 *tgt = sc_target(fb);
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, tgt, zbuf);
    k64_rdp_clear(clear, true);
    scene_pass(&viewproj, &vp, &ps, t, false);
    u32 t1 = k64_count();
    u32 s2 = k64_kgfx_wait();
    rsp_us = K64_US(k64_count() - t1);
    cpu_us = K64_US(t1 - t0);
    k64_rmode_forget();
    k64_tex_tmem_forget();
    k64_mirror_draw(&mir, &viewproj, eye, floor_q, 4, 0.3f, 0.9f, 255, 255, 255);
    k64_rdp_wait_idle();
    k64_tex_tmem_forget();
    k64_rmode_forget();
    // heat haze over the flames (zbuf is free now: the scratch copy)
    haze(&viewproj, t);
    if (k64_distort_apply(tgt, zbuf, W, H, CW, CH, haze_off)) {
      k64_rdp_wait_idle();
      k64_tex_tmem_forget();
      k64_rmode_forget();
    }
    if (frame == 0) {
      u32 dark = 0;
      k64_dcache_invalidate(shadow_buf, sizeof shadow_buf);
      for (u32 i = 0; i < SMAP * SMAP; i++) dark += shadow_buf[i] != 0xFFFF;
      fails = (s0 != 0) + (s1 != 0) + (s2 != 0) + (mir.tris == 0) + (dark == 0);
      k64_printf("[99] self-test %s (kgfx %x %x %x, mirror tris %u, shadow texels %u)\n", fails ? "FAIL" : "PASS", s0, s1,
                 s2, mir.tris, dark);
    }
    sc_post(fb);
    k64_tex_tmem_forget();

    // station label
    if (!sc.menu) {
      k64_rdp_set_other_modes(K64_OM_1C_XLU);
      k64_rdp_set_combine(K64_CC_PRIM);
      k64_rdp_set_prim_color(0x0B111DC0);
      k64_rdp_fill_rect(12, 192, 268, 226);
      k64_rdp_set_prim_color(0xFFB040FF);
      k64_rdp_fill_rect(12, 192, 15, 226);
      k64_rmode_forget();
      k64_text_printf(22, 197, 0xFFE040FF, "%d/%d  %s", st + 1, NST, b->title);
      k64_text_printf(22, 211, 0xC0D0E8FF, "%s", b->line);
    }
    if (sc.show_fps) {
      k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  99 gallery  %s", fails ? "FAIL" : "PASS");
      k64_text_printf(8, 20, 0xC0E0FFFF, "cpu %5u us rsp %5u us  %s", cpu_us, rsp_us, tour ? "tour" : "manual");
    }
    sc.cpu_us = cpu_us;
    sc.rsp_us = rsp_us;
    sc_overlay();
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    k64_display_show(fb);
    if ((frame & 127) == 127)
      k64_printf("[99] frame %u station %d fps %d cpu %u rsp %u us\n", frame, st + 1, (int)sc.fps, cpu_us, rsp_us);
  }
}
