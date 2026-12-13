// Demo 105 — MODEL GALLERY: every own model of the showcase demos (100-104) on a turntable, to
// look at them and their levels of detail one by one.
//
// Front end (../common/front.h): the title and menus sit over the turntable turning by itself
// (it steps through the models). Menu: view all, category (vehicles / characters / weapons /
// props), level of detail and auto turn set-up, controls, credits. START in the viewer pauses.
//
//   L / R        previous / next model
//   stick        orbit the camera (yaw, pitch)
//   C up / down  zoom in / out (the automatic level of detail follows the distance)
//   C left/right turn the light
//   A            level of detail: auto (by distance, the demos' own thresholds) / 0 / 1 / 2
//   B            next animation clip (skinned models)
//   Z            auto turn on / off
//
// Models: the five cars of make_cars.py (near body + paint + glass + wheels / far body), the
// soldier and the hero (skinned, three levels), the rifle, the speedboat and the steel drum
// (demos/common/props.h). Shows the level drawn, the RSP triangle count and the distance.
//
// Self-test (frame 0): every model loads, the car slot builds, kgfx status clean.
#include <k64/k64.h>
#include <k64/model.h>
#include <k64/mat.h>
#include <k64/geo.h>
#include <k64/rdpmode.h>
#include "../common/owncars.h"
#include "../common/props.h"
#include "../common/front.h"
#include "../common/showcase.h"

#define W    320
#define H    240
#define UNIT 32.f                 // geo / car units per metre
#define NEAR 0.05f
#define FAR  160.f
#define CS   16.f                 // baked models: clip space scaled up (w precision)
#define DEG  (K64_PI / 180.f)

extern u8 soldier[], soldier_end[], hero_glb[], hero_glb_end[], gun[], gun_end[];
extern u8 boat_red[], boat_red_end[], t_metal[];
extern const u8 own_cars_rom[], own_cars_rom_end[];

enum { K_CAR, K_MODEL, K_DRUM };
enum { CAT_VEHICLES, CAT_CHARACTERS, CAT_WEAPONS, CAT_PROPS, CAT_ALL };
typedef struct {
  const char *name;
  u8 kind, idx;
  float size;       // metres of the reference extent (K_MODEL: axis `axis` of the box)
  u8 axis;          // 0 x length, 1 y height, 3 = -lo z (muzzle reach)
  float near1, near2;   // automatic LOD thresholds (m): level 1 from near1, 2 from near2
  u8 cat;           // CAT_* set it belongs to
} item_t;
static const item_t items[] = {
  { "saloon", K_CAR, OWNCAR_SALOON, 4.6f, 0, 25.f, 1e9f, CAT_VEHICLES },
  { "hatchback", K_CAR, OWNCAR_HATCH, 4.0f, 0, 25.f, 1e9f, CAT_VEHICLES },
  { "estate", K_CAR, OWNCAR_ESTATE, 4.7f, 0, 25.f, 1e9f, CAT_VEHICLES },
  { "coupe", K_CAR, OWNCAR_COUPE, 4.4f, 0, 25.f, 1e9f, CAT_VEHICLES },
  { "supercar", K_CAR, OWNCAR_SUPER, 4.5f, 0, 25.f, 1e9f, CAT_VEHICLES },
  { "formula", K_CAR, OWNCAR_FORMULA, 5.0f, 0, 25.f, 1e9f, CAT_VEHICLES },
  { "soldier", K_MODEL, 0, 1.8f, 1, 12.f, 30.f, CAT_CHARACTERS },
  { "hero", K_MODEL, 1, 1.8f, 1, 12.f, 30.f, CAT_CHARACTERS },
  { "rifle", K_MODEL, 2, 0.68f, 3, 1e9f, 1e9f, CAT_WEAPONS },
  { "speedboat", K_MODEL, 3, 6.2f, 0, 1e9f, 1e9f, CAT_VEHICLES },
  { "steel drum", K_DRUM, 0, 0.9f, 1, PROP_BARREL_NEAR, 1e9f, CAT_PROPS },
};
#define NITEM ((int)K64_ARRAY_LEN(items))

static k64_viewport_t vp K64_ALIGN(16), vp_u K64_ALIGN(16);
static u64 list_buf[512] K64_ALIGN(16);
static k64_mtxfx_t mtx_body, mtx_wheel[4] K64_ALIGN(16);
static k64_kgfx_lights_t lt_body K64_ALIGN(16), lt_wheel K64_ALIGN(16);
static k64_vtx_t wheel_v[24 * 4] K64_ALIGN(16), drum_v[PROP_BARREL_Q * 4] K64_ALIGN(16);
static k64_geo_t wheel_g, drum_g;
static u32 drum_nq;
static k64_mat_t flat_mat, drum_mat;
static k64_tex_t metal_tex;
static owncars_t own_cars;
static owncar_t car;
// Car shine: a studio env image added over the paint and the glass (sphere-map texgen pass).
static k64_kgfx_texgen_t tg_car K64_ALIGN(16);
static k64_mat4_t view_now;
static bool shine_on = true;
static k64_model_t mdl[4];
static float upm[4], ctr[4][3];   // model units per metre, box centre (model units)

static k64_vec3_t V(float x, float y, float z) { return (k64_vec3_t){ x, y, z }; }

static void basis(k64_mat4_t *m, k64_vec3_t o, k64_vec3_t ax, k64_vec3_t ay, k64_vec3_t az) {
  k64_mat4_identity(m);
  m->m[0][0] = ax.x; m->m[0][1] = ax.y; m->m[0][2] = ax.z;
  m->m[1][0] = ay.x; m->m[1][1] = ay.y; m->m[1][2] = ay.z;
  m->m[2][0] = az.x; m->m[2][1] = az.y; m->m[2][2] = az.z;
  m->m[3][0] = o.x; m->m[3][1] = o.y; m->m[3][2] = o.z;
}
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

static const u8 paint[3] = { 200, 30, 36 };
static int cur = 0, lod_force = -1, clip = 0;
static float yaw = 0.7f, pitch = 0.25f, dist = 7.f, light_a = 0.6f, anim = 0.f;
static bool spin = true;

// Size of the current item for the default distance and orbit centre height (m).
static float item_radius(int i) {
  const item_t *it = &items[i];
  return it->kind == K_CAR ? it->size * 0.55f : it->kind == K_DRUM ? 0.6f : it->size * 0.6f;
}
static float item_cy(int i) {
  const item_t *it = &items[i];
  if (it->kind == K_CAR) return 0.65f;
  if (it->kind == K_DRUM) return 0.45f;
  return 0.f;   // baked models are centred on their box
}

static void select_item(int i) {
  cur = (i + NITEM) % NITEM;
  const item_t *it = &items[cur];
  if (it->kind == K_CAR) owncar_build(&own_cars, &car, it->idx, 0, it->size, 1.86f, UNIT, paint);
  dist = item_radius(cur) * 3.2f;
  clip = 0;
}

// Level drawn: forced, or by distance with the demos' thresholds; clamped to what the item has.
static int levels(int i) {
  const item_t *it = &items[i];
  if (it->kind == K_CAR || it->kind == K_DRUM) return 2;
  return (int)mdl[it->idx].nlods;
}
static int lod_now(void) {
  const item_t *it = &items[cur];
  int n = levels(cur), l = lod_force >= 0 ? lod_force : dist < it->near1 ? 0 : dist < it->near2 ? 1 : 2;
  return l < n ? l : n - 1;
}

static void draw_car(k64_kgfx_list_t *l, const k64_mat4_t *viewproj, const k64_kgfx_light_t *lt, int lod) {
  k64_mat4_t model;
  k64_mat4_identity(&model);
  mvp_fixed(&mtx_body, viewproj, &model);
  k64_kgfx_lights_set(&lt_body, lt, 2, 64, 66, 74, &model);
  k64_kgfx_mtx(l, &mtx_body);
  k64_kgfx_lights(l, &lt_body);
  const k64_mat_t *body = car.textured ? &car.mat : &flat_mat;
  k64_mat_bind(l, body);
  k64_kgfx_call(l, car.list[lod ? OWNCAR_FAR : OWNCAR_NEAR]);
  if (!lod && car.split) {
    k64_kgfx_call(l, car.list[OWNCAR_PAINT]);
    k64_kgfx_call(l, car.list[OWNCAR_GLASS]);
    if (shine_on) {   // the same vertices again, texgen on: env * strength added on top
      k64_mat4_t mv;
      k64_mat4_mul(&mv, &view_now, &model);
      k64_kgfx_texgen_set(&tg_car, &mv, 32, 32);
      k64_dcache_writeback(&tg_car, sizeof tg_car);
      k64_kgfx_texgen(l, &tg_car);
      owncar_shine_draw(l, &car);
    }
  }
  // wheels on the axles: x forward, z right; the unit wheel's axle is y, outer face +y
  float sr = car.wr / 0.33f;
  for (int w = 0; w < 4; w++) {
    k64_vec3_t fw = V(1, 0, 0), out = V(0, 0, w & 1 ? 1.f : -1.f);
    k64_vec3_t up = k64_vec3_cross(fw, out);
    k64_vec3_t at = V(w < 2 ? car.hw : -car.hw, car.wr, (w & 1 ? 1.f : -1.f) * car.tx);
    k64_mat4_t wm;
    basis(&wm, at, V(sr, 0, 0), V(out.x * sr, out.y * sr, out.z * sr), V(up.x * sr, up.y * sr, up.z * sr));
    mvp_fixed(&mtx_wheel[w], viewproj, &wm);
  }
  k64_kgfx_lights_set(&lt_wheel, lt, 2, 64, 66, 74, &model);
  k64_kgfx_lights(l, &lt_wheel);
  if (!lod) {
    k64_mat_bind(l, body);
    for (int w = 0; w < 4; w++) { k64_kgfx_mtx(l, &mtx_wheel[w]); k64_kgfx_call(l, car.list[OWNCAR_WHEEL]); }
  } else {
    k64_mat_bind(l, &flat_mat);
    for (int w = 0; w < 4; w++) { k64_kgfx_mtx(l, &mtx_wheel[w]); k64_geo_draw(l, wheel_g.v, wheel_g.nq); }
  }
}

static void draw_drum(k64_kgfx_list_t *l, const k64_mat4_t *viewproj, const k64_kgfx_light_t *lt, int lod) {
  k64_mat4_t model;
  k64_mat4_identity(&model);
  mvp_fixed(&mtx_body, viewproj, &model);
  k64_kgfx_lights_set(&lt_body, lt, 2, 64, 66, 74, &model);
  k64_kgfx_mtx(l, &mtx_body);
  k64_kgfx_lights(l, &lt_body);
  k64_mat_bind(l, &drum_mat);
  if (!lod) k64_geo_draw(l, drum_g.v, drum_nq);
  else k64_geo_draw(l, drum_g.v + drum_nq * 4, drum_g.nq - drum_nq);
}

static void draw_model(k64_kgfx_list_t *l, const k64_mat4_t *viewproj, const k64_kgfx_light_t *lt, int lod) {
  int k = items[cur].idx;
  k64_model_t *m = &mdl[k];
  if (m->nclips > 1 || k < 2) k64_model_pose_clip(m, (u32)clip, anim);
  k64_mat4_t vpcs = *viewproj, s, t, world;
  mat_scale_all(&vpcs, CS);
  k64_mat4_scale(&s, 1.f / upm[k], 1.f / upm[k], 1.f / upm[k]);
  k64_mat4_translate(&t, -ctr[k][0], -ctr[k][1], -ctr[k][2]);
  k64_mat4_mul(&world, &s, &t);
  k64_model_prepare(m, &vpcs, &world, lt, 2, 64, 66, 74);
  k64_kgfx_viewport(l, &vp_u);
  k64_kgfx_fog(l, (s32)(FAR * 0.9f * CS), (s32)(FAR * CS));
  k64_model_draw_lod(l, m, (u32)lod);
  k64_kgfx_viewport(l, &vp);
  k64_kgfx_fog(l, (s32)(FAR * 0.9f), (s32)FAR);
}

static void load_model(int k, u8 *blob, u8 *end, float size, int axis) {
  u32 n = (u32)(end - blob);
  u8 *copy = k64_mem_alloc(K64_ZONE_HEAP, n, 16);
  __builtin_memcpy(copy, blob, n);
  K64_ASSERT(k64_model_load(&mdl[k], copy));
  k64_model_pose(&mdl[k], 0.f);
  const k64_model_hdr_t *h = mdl[k].hdr;
  for (int a = 0; a < 3; a++) ctr[k][a] = (h->lo[a] + h->hi[a]) * 0.5f;
  float ext = axis == 3 ? -h->lo[2] : h->hi[axis] - h->lo[axis];
  upm[k] = ext / size;
  if (axis == 3) ctr[k][0] = ctr[k][1] = ctr[k][2] = 0.f;   // the rifle: origin at the grip
}

// ---- front end ---------------------------------------------------------------------------------
// Title and menus over the turntable running by itself (attract: it steps through every model).
extern const u8 f_title[], f_menu[];
static k64_font_t font_title, font_menu;
enum { PAGE_MAIN, PAGE_CATEGORY, PAGE_COUNT };
enum { ACT_VIEW_ALL = FE_USER, ACT_VIEW, ACT_CONTROLS, ACT_CREDITS };
static const char *const cat_names[] = { "VEHICLES", "CHARACTERS", "WEAPONS", "PROPS", "ALL" };
static const char *const lod_names[] = { "AUTO", "0", "1", "2" };
static const char *const turn_names[] = { "OFF", "ON" };
static int fe_cat = CAT_ALL, fe_lod, fe_turn = 1;
static int view_cat = CAT_ALL;   // set L / R walks through
static bool attract = true;      // no viewer running: the turntable steps through the models

static const fe_item_t main_items[] = {
  { "VIEW ALL", .act = ACT_VIEW_ALL, .help = "Every model, L / R to switch" },
  { "CATEGORY", .act = FE_PAGE(PAGE_CATEGORY), .help = "Vehicles, characters, weapons, props" },
  { "LEVEL OF DETAIL", .opts = lod_names, .n = 4, .val = &fe_lod, .help = "Auto by distance, or force a level" },
  { "AUTO TURN", .opts = turn_names, .n = 2, .val = &fe_turn, .help = "The model turns by itself" },
  { "CONTROLS", .act = ACT_CONTROLS },
  { "CREDITS", .act = ACT_CREDITS },
};
static const fe_item_t category_items[] = {
  { "SET", .opts = cat_names, .n = 5, .val = &fe_cat, .help = "The models L / R walks through" },
  { "VIEW", .act = ACT_VIEW },
  { "BACK", .act = FE_BACK },
};
static const fe_page_t pages[PAGE_COUNT] = {
  { "MAIN MENU", main_items, 6 },
  { "CATEGORY", category_items, 3 },
};

static bool in_set(int i) { return view_cat == CAT_ALL || items[i].cat == view_cat; }
// Next model of the current set in direction d (the current one if it is the only one).
static void step_item(int d) {
  int i = cur;
  for (int n = 0; n < NITEM; n++) {
    i = (i + NITEM + d) % NITEM;
    if (in_set(i)) break;
  }
  select_item(i);
}

static void attract_start(void) {
  attract = true;
  view_cat = CAT_ALL;
  lod_force = -1;
  spin = true;
}

static void view_start(int cat) {
  attract = false;
  view_cat = cat;
  lod_force = fe_lod - 1;
  spin = fe_turn;
  pitch = 0.25f;
  light_a = 0.6f;
  if (!in_set(cur)) step_item(1); else select_item(cur);
  fe_play();
}

static void front_action(int act) {
  switch (act) {
  case ACT_VIEW_ALL: view_start(CAT_ALL); break;
  case ACT_VIEW: view_start(fe_cat); break;
  case FE_RESTART: view_start(view_cat); break;
  case FE_QUIT: attract_start(); break;
  case ACT_CONTROLS:
    fe_card("CONTROLS", "L / R: previous / next model\nStick: orbit     C up / down: zoom\nC left / right: light\n"
            "A: level of detail     B: clip\nZ: auto turn     START: pause", FE_NONE, FE_NONE);
    break;
  case ACT_CREDITS:
    fe_card("CREDITS", "A kestrel64-sdk showcase. Cars, soldiers, weapons, boat and props are the demos' own models, "
            "baked for the kgfx RSP microcode with levels of detail.", FE_NONE, FE_NONE);
    break;
  }
}

static void front_init(void) {
  K64_ASSERT(k64_font_from_blob(&font_title, f_title) && k64_font_from_blob(&font_menu, f_menu));
  fe_init(&(fe_cfg_t){ .title = "MODEL GALLERY", .tag = "KESTREL64 SDK SHOWCASE ASSETS", .big = &font_title,
                       .body = &font_menu, .pages = pages, .npages = PAGE_COUNT, .accent = 0x40C0E0FF, .w = W, .h = H });
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  sc_init(0, W, H);   // the pause menu opens the showcase options (no effects here)
  front_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);
  k64_viewport_set(&vp, W, H);
  k64_viewport_wnorm(&vp, NEAR, FAR);
  k64_viewport_set(&vp_u, W, H);
  k64_viewport_wnorm(&vp_u, NEAR * CS, FAR * CS);
  k64_dcache_writeback(&vp, sizeof vp);
  k64_dcache_writeback(&vp_u, sizeof vp_u);

  owncars_load(&own_cars, own_cars_rom, own_cars_rom_end);
  owncar_alloc(&own_cars, &car);
  load_model(0, soldier, soldier_end, 1.8f, 1);
  load_model(1, hero_glb, hero_glb_end, 1.8f, 1);
  load_model(2, gun, gun_end, 0.68f, 3);
  load_model(3, boat_red, boat_red_end, 6.2f, 0);
  k64_mat_init(&flat_mat, 0, K64_MAT_FOG);
  owncar_shine_init(true);
  K64_ASSERT(k64_tex_from_blob(&metal_tex, t_metal));
  k64_mat_init(&drum_mat, &metal_tex, K64_MAT_FOG | K64_MAT_WRAP);
  k64_geo_init(&wheel_g, wheel_v, 24, UNIT);
  k64_geo_color(&wheel_g, 26, 26, 28);
  k64_geo_cyl(&wheel_g, V(0, -0.12f, 0), 0.33f, 0.33f, 0.24f, 10, 1.f, 1.f, false);
  k64_geo_color(&wheel_g, 170, 170, 176);
  k64_geo_disc(&wheel_g, V(0, 0.12f, 0), 0.22f, 8, true);
  k64_geo_disc(&wheel_g, V(0, -0.12f, 0), 0.22f, 8, false);
  k64_dcache_writeback(wheel_v, sizeof wheel_v);
  k64_geo_init(&drum_g, drum_v, PROP_BARREL_Q, UNIT);
  k64_geo_tex(&drum_g, 32, 32);
  static const u8 drum_paint[3] = { 40, 90, 160 }, drum_band[3] = { 230, 200, 40 };
  prop_barrel(&drum_g, drum_paint, drum_band, &drum_nq);
  k64_dcache_writeback(drum_v, sizeof drum_v);
  select_item(0);
  k64_printf("[105] models: soldier %u lods, hero %u, rifle %u, boat %u; car %u tris near %u far\n",
             mdl[0].nlods, mdl[1].nlods, mdl[2].nlods, mdl[3].nlods, car.tris[OWNCAR_NEAR], car.tris[OWNCAR_FAR]);

  k64_mat4_t proj;
  k64_mat4_perspective(&proj, 50.f * DEG, (float)W / H, NEAR, FAR);
  u32 fails = 0, tris = 0, rsp_us = 0;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(58, 66, 80, 255) * 0x10001u, true);
    k64_rdp_set_fog_color(0x3A4250FFu);

    float cy = item_cy(cur);
    k64_vec3_t eye = V(dist * k64_cosf(pitch) * k64_sinf(yaw), cy + dist * k64_sinf(pitch), dist * k64_cosf(pitch) * k64_cosf(yaw));
    k64_mat4_t view, viewproj;
    k64_mat4_lookat(&view, eye, V(0, cy, 0), V(0, 1, 0));
    k64_mat4_mul(&viewproj, &proj, &view);
    view_now = view;
    k64_kgfx_light_t lt[2] = {
      { { k64_cosf(light_a) * 0.6f, 0.75f, k64_sinf(light_a) * 0.6f }, 235, 228, 212 },
      { { -k64_cosf(light_a) * 0.5f, 0.3f, -k64_sinf(light_a) * 0.5f }, 70, 84, 110 },
    };
    int lod = lod_now();
    u32 t0 = k64_count();
    k64_kgfx_list_t l;
    k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
    k64_kgfx_viewport(&l, &vp);
    k64_kgfx_fog(&l, (s32)(FAR * 0.9f), (s32)FAR);
    if (items[cur].kind == K_CAR) draw_car(&l, &viewproj, lt, lod);
    else if (items[cur].kind == K_DRUM) draw_drum(&l, &viewproj, lt, lod);
    else draw_model(&l, &viewproj, lt, lod);
    k64_kgfx_end(&l);
    k64_dcache_writeback(&mtx_body, sizeof mtx_body);
    k64_dcache_writeback(mtx_wheel, sizeof mtx_wheel);
    k64_dcache_writeback(&lt_body, sizeof lt_body);
    k64_dcache_writeback(&lt_wheel, sizeof lt_wheel);
    k64_kgfx_run(&l);
    u32 st = k64_kgfx_wait();
    rsp_us = K64_US(k64_count() - t0);
    tris = k64_kgfx_tri_count();
    k64_tex_tmem_forget();
    k64_rmode_forget();
    if (st) { k64_printf("[105] kgfx status %x (%s)\n", st, items[cur].name); fails++; }

    // self-test: walk every model once on the first frames
    if (frame < (u32)NITEM) {
      if (!tris) { k64_printf("[105] FAIL %s: no triangles\n", items[cur].name); fails++; }
      if (frame == (u32)NITEM - 1) k64_printf("[105_models] self-test %s (%u failures)\n", fails ? "FAIL" : "PASS", fails);
      select_item(cur + 1);
    }

    const item_t *it = &items[cur];
    if (fe_state() == FE_PLAY || fe_state() == FE_PAUSE) {   // no HUD behind the title and menus
      int pos = 0, cnt = 0;
      for (int i = 0; i < NITEM; i++) if (in_set(i)) { cnt++; if (i < cur) pos++; }
      k64_text_printf(8, 8, 0xFFFFFFFF, "%s  %d/%d  %s", cat_names[view_cat], pos + 1, cnt, it->name);
      k64_text_printf(8, 20, 0xFFE040FF, "LOD %d (%s)  tris %u", lod, lod_force < 0 ? "auto" : "forced", tris);
      k64_text_printf(8, 32, 0xFFE040FF, "dist %d.%d m  rsp %u us", (int)dist, (int)(dist * 10) % 10, rsp_us);
      k64_text_printf(8, H - 20, 0xC0C0C0FF, "L/R model C zoom A lod B clip Z turn");
    }
    fe_draw();
    sc_overlay();
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    k64_display_show(fb);

    // input
    const k64_pad_t *p = sc.menu ? sc_pad(&k64_pads[0]) : &k64_pads[0];   // L steps models, so sc_pad only drives its open menu
    front_action(fe_update(&p));
    if (p->pressed & K64_PAD_R) step_item(1);
    if (p->pressed & K64_PAD_L) step_item(-1);
    if (p->pressed & K64_PAD_A) lod_force = lod_force + 1 >= levels(cur) ? -1 : lod_force + 1;
    if (p->pressed & K64_PAD_B && it->kind == K_MODEL) {
      u32 n = k64_model_clip_count(&mdl[it->idx]);
      clip = n ? (clip + 1) % (int)n : 0;
    }
    if (p->pressed & K64_PAD_Z) spin = !spin;
    float sx = p->x / 80.f, sy = p->y / 80.f;
    if (k64_fabsf(sx) > 0.1f) yaw -= sx * 0.06f;
    else if (spin || attract) yaw += 0.008f;
    if (k64_fabsf(sy) > 0.1f) pitch += sy * 0.04f;
    if (pitch > 1.4f) pitch = 1.4f;
    if (pitch < -0.6f) pitch = -0.6f;
    if (p->held & K64_PAD_CUP) dist *= 0.97f;
    if (p->held & K64_PAD_CDOWN) dist *= 1.03f;
    float rmin = item_radius(cur) * 1.2f;
    if (dist < rmin) dist = rmin;
    if (dist > 120.f) dist = 120.f;
    if (p->held & K64_PAD_CLEFT) light_a -= 0.04f;
    if (p->held & K64_PAD_CRIGHT) light_a += 0.04f;
    anim += 0.5f;
    if (attract && frame > 300 && frame % 420 == 0) step_item(1);
  }
}
