// Demo 63 — toon shading and wind (k64/fx/toon.h, k64/fx/wind.h): a meadow under the fx sky
// with smooth round shapes and a box drawn cel shaded (a CPU-made matcap picked by kgfx texgen
// from the view-space normal: lit tone, cool shadow, highlight spot, lit rim) and outlined with
// inverted hulls; grass blades leaning and fluttering in the wind, two flags rippling downwind
// and wind lines streaking past (some curl into a loop).
//
// Controls: stick orbits / zooms the camera, A toon / Gouraud, B outlines on / off, C up / down
// wind speed, C left / right turn the wind, L / R scrub the time.
//
// Self-test (CPU): matcap bands face the light, normal pack / unpack round trip, hulls grow
// outwards, wind push grows with the speed, bending keeps roots and moves tips downwind, flags
// stay on the pole, wind lines appear only in moving air; on the first frame the outlines show
// (dark pixels on screen).
#include <k64/k64.h>
#include <k64/camera.h>
#include <k64/geo.h>
#include <k64/mat.h>
#include <k64/fx.h>

#define W       320
#define H       240
#define UNIT    64.f                       // model units per metre
#define NEAR    0.3f
#define FAR     200.f
#define NOBJ    4
#define NBLADE  420
#define NFLAG   2
#define FCOLS   8                          // flag strip quads
#define FLAG_L  1.6f                       // flag length, metres
#define INK     0.045f                     // outline thickness, metres
#ifndef START_HOUR
#define START_HOUR 15.5f
#endif

static k64_sky_t sky;
static k64_toon_t toon;
static k64_wind_t wind;
static k64_mat_t solid, grass_m, flag_m;
static k64_geo_t ground_g, pole_g;
static k64_vtx_t ground_v[4 * 4] K64_ALIGN(16), pole_v[4 * 16] K64_ALIGN(16);
static k64_vtx_t blade_src[4 * NBLADE], blade_v[4 * NBLADE] K64_ALIGN(16);
static k64_vtx_t flag_src[4 * FCOLS], flag_v[NFLAG][4 * FCOLS] K64_ALIGN(16);
static k64_mtxfx_t mtx_sky, mtx_world, mtx_obj[NOBJ], mtx_flag[NFLAG] K64_ALIGN(16);
static k64_kgfx_lights_t lt_world, lt_obj[NOBJ], lt_flag[NFLAG];
static k64_kgfx_texgen_t tg_obj[NOBJ];
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[4096] K64_ALIGN(16);

#define V(x, y, z) ((k64_vec3_t){ x, y, z })

// ---- models ------------------------------------------------------------------------------------
typedef struct {
  k64_geo_t g;
  k64_vtx_t *hull;
  k64_vec3_t pos;
  float spin, rate;
} obj_t;
static obj_t obj[NOBJ];
static k64_vtx_t obj_v[NOBJ][4 * 200] K64_ALIGN(16), hull_v[NOBJ][4 * 200] K64_ALIGN(16);
static const k64_vec3_t pole_at[NFLAG] = { { -7.f, 0.f, -5.f }, { 6.5f, 0.f, 5.5f } };

// UV sphere with smooth normals: rings from the top, quads counter-clockwise from outside.
static void sphere(k64_geo_t *g, k64_vec3_t c, float r, int rings, int segs) {
  for (int i = 0; i < rings; i++)
    for (int j = 0; j < segs; j++) {
      if (g->nq >= g->cap) { g->full = true; return; }
      k64_vtx_t *v = &g->v[g->nq++ * 4];
      static const int di[4] = { 1, 1, 0, 0 }, dj[4] = { 0, 1, 1, 0 };   // BL BR TR TL
      for (int k = 0; k < 4; k++) {
        float th = K64_PI * (float)(i + di[k]) / (float)rings, ph = 2.f * K64_PI * (float)(j + dj[k]) / (float)segs;
        float st = k64_sinf(th);
        k64_vec3_t n = V(st * k64_cosf(ph), k64_cosf(th), -st * k64_sinf(ph));
        v[k] = (k64_vtx_t){ (s16)((c.x + n.x * r) * g->unit), (s16)((c.y + n.y * r) * g->unit),
                            (s16)((c.z + n.z * r) * g->unit), k64_kgfx_pack_normal(n.x, n.y, n.z),
                            g->r, g->g, g->b, 255, 0, 0 };
      }
    }
}

static void build_objects(void) {
  static const k64_vec3_t at[NOBJ] = { { 0, 0, 0 }, { -4.f, 0, 2.5f }, { 4.f, 0, -1.f }, { 2.f, 0, 4.f } };
  static const float rate[NOBJ] = { 0.3f, -0.2f, 0.25f, 0.5f };
  for (int o = 0; o < NOBJ; o++) {
    obj_t *b = &obj[o];
    k64_geo_t *g = &b->g;
    k64_geo_init(g, obj_v[o], 200, UNIT);
    k64_geo_place(g, V(0, 0, 0), 0.f);
    switch (o) {
    case 0:   // snowman: two spheres and a carrot nose
      k64_geo_color(g, 240, 240, 245); sphere(g, V(0, 1.0f, 0), 1.0f, 8, 12);
      sphere(g, V(0, 2.3f, 0), 0.6f, 6, 10);
      k64_geo_color(g, 250, 120, 30);
      k64_geo_place_basis(g, V(0.55f, 2.35f, 0), V(0, 1, 0), V(1, 0, 0), V(0, 0, -1));
      k64_geo_cyl(g, V(0, 0, 0), 0.09f, 0.01f, 0.4f, 5, 0, 0, false);
      break;
    case 1:   // red ball
      k64_geo_color(g, 220, 50, 45); sphere(g, V(0, 1.2f, 0), 1.2f, 10, 14);
      break;
    case 2:   // yellow cylinder with a cone hat
      k64_geo_color(g, 245, 200, 40); k64_geo_cyl(g, V(0, 0, 0), 0.7f, 0.7f, 1.8f, 12, 0, 0, true);
      k64_geo_color(g, 60, 170, 90); k64_geo_cyl(g, V(0, 1.8f, 0), 0.9f, 0.02f, 1.0f, 12, 0, 0, true);
      break;
    case 3:   // blue box (flat faces: one band per face)
      k64_geo_color(g, 60, 110, 220); k64_geo_box(g, V(-0.8f, 0, -0.8f), V(0.8f, 1.6f, 0.8f), 0, 0, K64_GEO_ALL);
      break;
    }
    b->pos = at[o];
    b->rate = rate[o];
    b->hull = hull_v[o];
    k64_toon_hull(b->hull, g->v, g->nq * 4, INK * UNIT, 18, 16, 28);
    k64_dcache_writeback(g->v, g->nq * 4 * sizeof(k64_vtx_t));
    k64_dcache_writeback(b->hull, g->nq * 4 * sizeof(k64_vtx_t));
  }
}

static u32 rng = 0x1234567u;
static float rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return (float)(rng & 0xFFFF) / 65536.f; }
static k64_vec3_t blade_root[NBLADE];
static float blade_h[NBLADE];

static void build_world(void) {
  k64_geo_t *g = &ground_g;
  k64_geo_init(g, ground_v, 4, UNIT);
  k64_geo_place(g, V(0, 0, 0), 0.f);
  k64_geo_color(g, 110, 170, 70);
  for (int i = 0; i < 4; i++) {
    float x0 = (i & 1) ? 0.f : -60.f, z0 = (i & 2) ? 0.f : -60.f;
    k64_geo_quad(g, V(x0, 0, z0 + 60.f), V(x0 + 60.f, 0, z0 + 60.f), V(x0 + 60.f, 0, z0), V(x0, 0, z0), 0, 0);
  }
  k64_geo_init(&pole_g, pole_v, 16, UNIT);
  k64_geo_color(&pole_g, 200, 200, 205);
  for (int f = 0; f < NFLAG; f++) {
    k64_geo_place(&pole_g, pole_at[f], 0.f);
    k64_geo_cyl(&pole_g, V(0, 0, 0), 0.06f, 0.05f, 4.2f, 6, 0, 0, true);
  }
  k64_dcache_writeback(ground_v, sizeof ground_v);
  k64_dcache_writeback(pole_v, sizeof pole_v);
  // grass blades in a ring around the shapes: tapering quads, dark at the root
  for (int i = 0; i < NBLADE; i++) {
    float a = rnd() * 2.f * K64_PI, d = 1.6f + rnd() * 7.f, yaw = rnd() * K64_PI, h = 0.45f + 0.45f * rnd();
    k64_vec3_t c = V(d * k64_cosf(a), 0, d * k64_sinf(a));
    float bx = 0.07f * k64_cosf(yaw), bz = 0.07f * k64_sinf(yaw), tx = bx * 0.15f, tz = bz * 0.15f;
    k64_vec3_t p[4] = { V(c.x - bx, 0, c.z - bz), V(c.x + bx, 0, c.z + bz), V(c.x + tx, h, c.z + tz), V(c.x - tx, h, c.z - tz) };
    for (int k = 0; k < 4; k++) {
      bool tip = k >= 2;
      blade_src[i * 4 + k] = (k64_vtx_t){ (s16)(p[k].x * UNIT), (s16)(p[k].y * UNIT), (s16)(p[k].z * UNIT), 0,
                                          (u8)(tip ? 170 : 50), (u8)(tip ? 215 : 110), (u8)(tip ? 90 : 35), 255, 0, 0 };
    }
    blade_root[i] = c;
    blade_h[i] = h;
  }
  // flag strip: local x from the pole, y 3.0 .. 4.0 m, two coloured halves
  for (int q = 0; q < FCOLS; q++) {
    float x0 = FLAG_L * (float)q / FCOLS, x1 = FLAG_L * (float)(q + 1) / FCOLS;
    u16 n = k64_kgfx_pack_normal(0, 0, 1);
    u8 r = q < FCOLS / 2 ? 230 : 250, gg = q < FCOLS / 2 ? 40 : 250, b = q < FCOLS / 2 ? 50 : 250;
    const float px[4] = { x0, x1, x1, x0 }, py[4] = { 3.0f, 3.0f, 4.0f, 4.0f };
    for (int k = 0; k < 4; k++)
      flag_src[q * 4 + k] = (k64_vtx_t){ (s16)(px[k] * UNIT), (s16)(py[k] * UNIT), 0, n, r, gg, b, 255, 0, 0 };
  }
}

// ---- per frame ---------------------------------------------------------------------------------
static void scene_update(float dt) {
  for (int o = 0; o < NOBJ; o++) obj[o].spin += obj[o].rate * dt;
  for (int i = 0; i < NBLADE; i++) {
    k64_vec3_t push = k64_wind_push(&wind, blade_root[i]);
    k64_wind_bend(&blade_v[i * 4], &blade_src[i * 4], 4, push, 0, blade_h[i] * UNIT);
  }
  k64_dcache_writeback(blade_v, sizeof blade_v);
  for (int f = 0; f < NFLAG; f++) {
    k64_wind_flag(flag_v[f], flag_src, 4 * FCOLS, &wind, FLAG_L * UNIT, 0.22f * UNIT, (float)f * 2.1f);
    k64_dcache_writeback(flag_v[f], sizeof flag_v[f]);
  }
}

// model: local x, y, z to ax, ay, az, then pos (metres)
static void basis(k64_mat4_t *m, k64_vec3_t pos, k64_vec3_t ax, k64_vec3_t ay, k64_vec3_t az) {
  k64_mat4_identity(m);
  m->m[0][0] = ax.x; m->m[0][1] = ax.y; m->m[0][2] = ax.z;
  m->m[1][0] = ay.x; m->m[1][1] = ay.y; m->m[1][2] = ay.z;
  m->m[2][0] = az.x; m->m[2][1] = az.y; m->m[2][2] = az.z;
  m->m[3][0] = pos.x; m->m[3][1] = pos.y; m->m[3][2] = pos.z;
}
// viewproj x model x (1 / UNIT) to fixed point
static void load_mtx(k64_kgfx_list_t *l, k64_mtxfx_t *out, const k64_mat4_t *viewproj, const k64_mat4_t *model) {
  k64_mat4_t sc, m, mvp;
  k64_mat4_scale(&sc, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
  k64_mat4_mul(&m, model, &sc);
  k64_mat4_mul(&mvp, viewproj, &m);
  k64_mtx_to_fixed(out, &mvp);
  k64_kgfx_mtx(l, out);
}

static bool toon_on = true, ink_on = true;

static void draw(const k64_mat4_t *viewproj, const k64_mat4_t *view, k64_vec3_t eye) {
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  k64_kgfx_light_t lt[2] = {
    { sky.key_dir, sky.key[0], sky.key[1], sky.key[2] },
    { sky.fill_dir, sky.fill[0], sky.fill[1], sky.fill[2] },
  };
  // sky around the eye (dome in its own units)
  k64_mat4_t place, m;
  k64_mat4_identity(&place);
  place.m[0][0] = place.m[1][1] = place.m[2][2] = 1.f / UNIT;
  place.m[3][0] = eye.x; place.m[3][2] = eye.z;
  k64_mat4_mul(&m, viewproj, &place);
  k64_mtx_to_fixed(&mtx_sky, &m);
  k64_sky_stars_scale(&sky, &m, &vp);
  k64_kgfx_mtx(&l, &mtx_sky);
  k64_sky_draw(&l, &sky);
  // ground and poles
  k64_mat4_t id;
  k64_mat4_identity(&id);
  load_mtx(&l, &mtx_world, viewproj, &id);
  k64_kgfx_lights_set(&lt_world, lt, 2, sky.amb[0], sky.amb[1], sky.amb[2], &id);
  k64_kgfx_lights(&l, &lt_world);
  k64_mat_bind(&l, &solid);
  k64_geo_draw(&l, ground_g.v, ground_g.nq);
  k64_geo_draw(&l, pole_g.v, pole_g.nq);
  // shapes: toon (matcap by texgen) or Gouraud, then their outlines
  for (int o = 0; o < NOBJ; o++) {
    obj_t *b = &obj[o];
    k64_mat4_t model, mv;
    float c = k64_cosf(b->spin), s = k64_sinf(b->spin);
    basis(&model, b->pos, V(c, 0, -s), V(0, 1, 0), V(s, 0, c));
    load_mtx(&l, &mtx_obj[o], viewproj, &model);
    if (toon_on) {
      k64_mat4_mul(&mv, view, &model);
      // after the first object only the ink went in between: the matcap is still in TMEM
      if (o) k64_toon_rebind(&l, &toon, &tg_obj[o], &mv);
      else k64_toon_bind(&l, &toon, &tg_obj[o], &mv);
    } else {
      k64_kgfx_lights_set(&lt_obj[o], lt, 2, sky.amb[0], sky.amb[1], sky.amb[2], &model);
      k64_kgfx_lights(&l, &lt_obj[o]);
      k64_mat_bind(&l, &solid);
    }
    k64_geo_draw(&l, b->g.v, b->g.nq);
    if (ink_on) {
      k64_toon_ink(&l, &toon);
      k64_geo_draw(&l, b->hull, b->g.nq);
    }
  }
  // flags: local x downwind
  k64_vec3_t d = wind.dir, side = V(-d.z, 0, d.x);
  for (int f = 0; f < NFLAG; f++) {
    k64_mat4_t model;
    basis(&model, pole_at[f], d, V(0, 1, 0), side);
    load_mtx(&l, &mtx_flag[f], viewproj, &model);
    k64_kgfx_lights_set(&lt_flag[f], lt, 2, sky.amb[0], sky.amb[1], sky.amb[2], &model);
    k64_kgfx_lights(&l, &lt_flag[f]);
    k64_mat_bind(&l, &flag_m);
    k64_geo_draw(&l, flag_v[f], FCOLS);
  }
  // grass and wind lines in world space
  k64_kgfx_mtx(&l, &mtx_world);
  k64_mat_bind(&l, &grass_m);
  k64_geo_draw(&l, blade_v, NBLADE);
  k64_wind_draw(&l, &wind);
  k64_kgfx_end(&l);
  k64_dcache_writeback(&mtx_sky, sizeof mtx_sky);
  k64_dcache_writeback(&mtx_world, sizeof mtx_world);
  k64_dcache_writeback(mtx_obj, sizeof mtx_obj);
  k64_dcache_writeback(mtx_flag, sizeof mtx_flag);
  k64_dcache_writeback(&lt_world, sizeof lt_world);
  k64_dcache_writeback(lt_obj, sizeof lt_obj);
  k64_dcache_writeback(lt_flag, sizeof lt_flag);
  k64_kgfx_run(&l);
}

// ---- self-test ---------------------------------------------------------------------------------
static u32 fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; k64_printf("[63] FAIL " __VA_ARGS__); } } while (0)

static void selftest_cpu(void) {
  // matcap: light from view-space +x -> right edge lit, left edge in shadow
  k64_mat4_t idm;
  k64_mat4_identity(&idm);
  k64_toon_update(&toon, &idm, V(1, 0, 0));
  const u16 *px = toon.pix[toon.cur];
  u16 sh = px[16 * K64_TOON_TEX + 1], lit = px[16 * K64_TOON_TEX + K64_TOON_TEX - 4];
  CHECK(sh != lit, "matcap one band %04x\n", sh);
  int shb = (sh >> 1) & 31, shr = (sh >> 11) & 31;
  CHECK(shb > shr, "shadow not cool %04x\n", sh);
  // round trip of the packed normal
  float worst = 0.f;
  for (int i = 0; i < 16; i++) {
    k64_vec3_t n = k64_vec3_normalize(V(k64_cosf(i * 0.7f), k64_sinf(i * 1.3f), 0.4f - i * 0.05f));
    k64_vec3_t u = k64_kgfx_unpack_normal(k64_kgfx_pack_normal(n.x, n.y, n.z));
    float e = k64_vec3_dot(n, u);
    if (1.f - e > worst) worst = 1.f - e;
  }
  CHECK(worst < 0.04f, "normal round trip %d/1000\n", (int)(worst * 1000));
  // hulls grow outwards around the ball (centre 0, 1.2, 0)
  const obj_t *b = &obj[1];
  int bad = 0;
  for (u32 i = 0; i < b->g.nq * 4; i++) {
    const k64_vtx_t *a = &b->g.v[i], *h = &b->hull[i];
    float ra = k64_vec3_len(V(a->x, a->y - 1.2f * UNIT, a->z)), rh = k64_vec3_len(V(h->x, h->y - 1.2f * UNIT, h->z));
    float grow = rh - ra;
    if (grow < INK * UNIT - 1.5f || grow > INK * UNIT + 1.5f) bad++;   // +-1.5: s16 rounding
  }
  CHECK(bad == 0, "hull %d vertices off\n", bad);
  // wind: push grows with speed, none in still air
  float sp = wind.speed;
  wind.speed = 0.f;
  k64_vec3_t p0 = k64_wind_push(&wind, V(1, 0, 2));
  wind.speed = 10.f;
  k64_vec3_t p1 = k64_wind_push(&wind, V(1, 0, 2));
  CHECK(k64_vec3_len(p0) < 0.001f && k64_vec3_dot(p1, wind.dir) > 0.15f, "push %d %d\n",
        (int)(k64_vec3_len(p0) * 1000), (int)(k64_vec3_dot(p1, wind.dir) * 1000));
  // bending: root stays, tip moves downwind
  k64_vtx_t bent[4];
  k64_wind_bend(bent, blade_src, 4, p1, 0, blade_h[0] * UNIT);
  float mv = (float)(bent[2].x - blade_src[2].x) * wind.dir.x + (float)(bent[2].z - blade_src[2].z) * wind.dir.z;
  CHECK(bent[0].x == blade_src[0].x && bent[0].z == blade_src[0].z && mv > 0.1f * UNIT, "bend tip %d\n", (int)mv);
  // flag: pole edge fixed, free end ripples
  k64_vtx_t fl[4 * FCOLS];
  wind.t = 0.4f;
  k64_wind_flag(fl, flag_src, 4 * FCOLS, &wind, FLAG_L * UNIT, 0.22f * UNIT, 0.f);
  int moved = 0;
  for (int i = 0; i < 4 * FCOLS; i++) moved += fl[i].z != 0;
  CHECK(fl[0].z == 0 && fl[3].z == 0 && moved > 8, "flag pole %d %d moved %d\n", fl[0].z, fl[3].z, moved);
  // wind lines only in moving air
  wind.speed = 0.f;
  k64_wind_update(&wind, 0.1f, V(0, 2, 8));
  u32 still = wind.nq;
  wind.speed = 6.f;
  k64_wind_update(&wind, 0.1f, V(0, 2, 8));
  CHECK(still == 0 && wind.nq > 0, "wind lines still %u moving %u\n", still, wind.nq);
  wind.speed = sp;
  toon.valid = false;
}

static void check_frame(const k64_surface_t *fb) {
  int ink = 0;
  for (int y = 40; y < 200; y++)
    for (int x = 40; x < W - 40; x++) {
      u16 p = ((const u16 *)fb->pixels)[y * fb->width + x];
      if (((p >> 11) & 31) < 5 && ((p >> 6) & 31) < 5 && ((p >> 1) & 31) < 6) ink++;
    }
  CHECK(ink > 150, "outline pixels %d\n", ink);
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);
  k64_viewport_set(&vp, W, H);
  k64_viewport_wnorm(&vp, NEAR, FAR);
  k64_dcache_writeback(&vp, sizeof vp);

  k64_sky_init(&sky, UNIT, 150.f, 200);
  k64_toon_init(&toon, 0);
  k64_wind_init(&wind, UNIT, 28, 0xC0FFEEu);
  wind.dir = V(0.8f, 0, -0.6f);
  wind.speed = 6.f;
  k64_mat_init(&solid, 0, 0);
  k64_mat_init(&grass_m, 0, K64_MAT_UNLIT | K64_MAT_TWO);
  k64_mat_init(&flag_m, 0, K64_MAT_TWO);
  build_objects();
  build_world();
  k64_sky_update(&sky, START_HOUR, 0);
  selftest_cpu();
  k64_printf("[63] self-test cpu: %u failures / %u checks\n", fails, checks);

  const float dt = 1.f / 30;
  float hour = START_HOUR, orbit = 1.1f, dist = 13.f, wind_a = k64_atan2f(wind.dir.z, wind.dir.x);
  u32 cpu_us = 0, rsp_us = 0;
  k64_view_t view = { 0 };
  const k64_surface_t *prev_fb = 0;   // frame in flight on the RSP / RDP
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_pad_t *pad = &k64_pads[0];
    u32 t0 = k64_count();
    float sx = (float)pad->x / 80.f, sy = (float)pad->y / 80.f;
    orbit += (sx * sx + sy * sy > 0.01f) ? sx * 2.f * dt : 0.08f * dt;
    dist -= sy * 15.f * dt;
    if (dist < 5.f) dist = 5.f;
    if (dist > 40.f) dist = 40.f;
    if (pad->held & K64_PAD_R) hour += 2.f * dt;
    if (pad->held & K64_PAD_L) hour -= 2.f * dt;
    while (hour >= 24.f) hour -= 24.f;
    while (hour < 0.f) hour += 24.f;
    if (pad->pressed & K64_PAD_A) toon_on = !toon_on;
    if (pad->pressed & K64_PAD_B) ink_on = !ink_on;
    if (pad->held & K64_PAD_CUP) wind.speed += 4.f * dt;
    if (pad->held & K64_PAD_CDOWN) wind.speed -= 4.f * dt;
    if (wind.speed < 0.f) wind.speed = 0.f;
    if (wind.speed > 16.f) wind.speed = 16.f;
    if (pad->held & K64_PAD_CLEFT) wind_a -= 0.8f * dt;
    if (pad->held & K64_PAD_CRIGHT) wind_a += 0.8f * dt;
    wind.dir = V(k64_cosf(wind_a), 0, k64_sinf(wind_a));

    view.eye = V(dist * k64_cosf(orbit), 1.6f + dist * 0.22f, dist * k64_sinf(orbit));
    view.at = V(0, 1.2f, 0);
    view.up = V(0, 1, 0);
    view.fov = 60.f * K64_PI / 180.f;
    k64_mat4_t proj, vmx, viewproj;
    k64_mat4_perspective(&proj, view.fov, (float)W / H, NEAR, FAR);
    k64_view_matrix(&view, &vmx);
    k64_mat4_mul(&viewproj, &proj, &vmx);

    // pipelined: the update above ran while the RSP / RDP drew the previous frame; finish it
    u32 t1 = k64_count();
    if (prev_fb) {
      u32 st = k64_kgfx_wait();
      rsp_us = K64_US(k64_count() - t1);   // RSP / RDP time not hidden
      k64_tex_tmem_forget();
      k64_rmode_forget();
      if (st) k64_printf("[63] kgfx status %x\n", st);
      if (frame == 1) {
        k64_rdp_wait_idle();
        k64_dcache_invalidate(prev_fb->pixels, prev_fb->stride * prev_fb->height);
        check_frame(prev_fb);
        k64_printf("[63] self-test %s (%u failures / %u checks)\n", fails ? "FAIL" : "PASS", fails, checks);
      }
      int hh = (int)hour, mm = (int)((hour - (float)hh) * 60.f);
      k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  63 toon + wind  %s", fails ? "FAIL" : "PASS");
      k64_text_printf(8, 20, 0xFFE040FF, "%02d:%02d  %s  ink %s  wind %d m/s", hh, mm, toon_on ? "TOON" : "GOURAUD",
                      ink_on ? "on" : "off", (int)(wind.speed + 0.5f));
      k64_text_printf(8, 220, 0xFFE040FF, "cpu %5u us  rsp %5u us  lines %u", cpu_us, rsp_us, wind.nq);
      k64_rdp_wait_idle();
      k64_display_show(prev_fb);
      if ((frame & 63) == 63)
        k64_printf("[63] frame %u %s ink %d wind %d cpu %u us rsp %u us lines %u\n", frame, toon_on ? "toon" : "gouraud",
                   ink_on, (int)wind.speed, cpu_us, rsp_us, wind.nq);
    }
    k64_pad_poll_end();
    u32 t2 = k64_count();
    k64_sky_update(&sky, hour, 0);
    // the previous list is done: vertices and the matcap can be rewritten
    k64_wind_update(&wind, dt, view.eye);
    k64_toon_tint(&toon, sky.key, sky.amb);
    k64_toon_update(&toon, &vmx, sky.key_dir);
    scene_update(dt);

    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(sky.fog[0], sky.fog[1], sky.fog[2], 255) * 0x10001u, true);
    draw(&viewproj, &vmx, view.eye);
    cpu_us = K64_US(t1 - t0) + K64_US(k64_count() - t2);   // list N kicked, finished next frame
    prev_fb = fb;
  }
}
