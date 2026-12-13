// Demo 61 — fx kit: day-night cycle, weather, lens flare and night lights over the demo city.
//
// The sky (k64/fx/sky.h) runs through the 24 hours: horizon / zenith gradient, a sun halo that
// turns orange at dawn and dusk, stars at night, and the lights it gives the world (sun or moon
// key light, sky fill, ambient, fog colour). The weather (k64/fx/weather.h) glides between clear,
// cloudy, fog, rain, storm (lightning) and snow, at random or fixed: overcast greys the sky and
// dims the sun, fog pulls the fog ramp in, rain and snow fall as particles around the camera.
// Looking towards the sun gives a lens flare (k64/fx/flare.h) that hides behind buildings.
// At night (or in fog / rain) the cars light up: white headlights with a beam pool on the road,
// red tail lights; street lamps glow and light a pool under them (k64/fx/glow.h: additive
// camera-facing glows + additive ground decals). On a wet road the lights leave streaks.
//
// Controls: stick orbits / zooms the camera, L / R scrub the time. START opens the menu:
// up / down pick a line, left / right change it (time cycle or fixed, hour, cycle speed,
// weather random or a fixed preset).
//
// Self-test (CPU): noon sky is blue, midnight sky is dark with stars, the sun is up at noon and
// down at midnight, the flare finds the sun in the screen centre when looking at it, a storm
// set at once has full rain and pulls the fog in; the first frame's top row is not black.
#include <k64/k64.h>
#include <k64/camera.h>
#include <k64/rdpmode.h>
#include <k64/fx.h>
#include "../common/city.h"

#define W      320
#define H      240
#define UNIT   CITY_UNIT
#define NCAR   6
#define FOG0   80                          // clear-weather fog ramp, metres from the eye
#define FOG1   195
#define NEAR   0.5f
#define FAR    200.f
#ifndef START_HOUR
#define START_HOUR 17.5f
#endif
#ifndef START_WX
#define START_WX -1                        // -1: random
#endif

static k64_sky_t sky;
static k64_weather_t wx;
static k64_glow_t glow;
static k64_glow_batch_t halos;
static k64_flare_t flare;
static k64_mat_t pool_mat;
static k64_geo_t lamp_pool, car_pool;
static u8 car_pool_col[2][3] = { { 255, 244, 214 }, { 200, 20, 10 } };   // beam, tail
static k64_mtxfx_t mtx_sky K64_ALIGN(16);
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[8192] K64_ALIGN(16);

#define V(x, y, z) ((k64_vec3_t){ x, y, z })

static float sat(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }
static u32 rgba(float r, float g, float b, float a) {
  return (u32)(sat(r) * 255.f) << 24 | (u32)(sat(g) * 255.f) << 16 | (u32)(sat(b) * 255.f) << 8 | (u32)(sat(a) * 255.f);
}

// ---- settings (START menu) ---------------------------------------------------------------------
static struct {
  bool cycle;          // time runs
  float hour;          // current time of day
  float speed;         // hours per second while cycling
  int weather;         // -1 random, else K64_WX_*
} cfg = { true, START_HOUR, 0.05f, START_WX };
static bool menu;
static int menu_row;
enum { ROW_TIME, ROW_HOUR, ROW_SPEED, ROW_WEATHER, ROW_COUNT };

static void apply_weather(bool now) {
  wx.random = cfg.weather < 0;
  if (cfg.weather >= 0) k64_weather_set(&wx, (u32)cfg.weather, now);
}

static void menu_input(const k64_pad_t *pad) {
  u16 p = pad->pressed;
  if (p & K64_PAD_UP) menu_row = (menu_row + ROW_COUNT - 1) % ROW_COUNT;
  if (p & K64_PAD_DOWN) menu_row = (menu_row + 1) % ROW_COUNT;
  int d = (p & K64_PAD_RIGHT) ? 1 : (p & K64_PAD_LEFT) ? -1 : 0;
  if (!d) return;
  switch (menu_row) {
    case ROW_TIME: cfg.cycle = !cfg.cycle; break;
    case ROW_HOUR: cfg.hour += 0.5f * (float)d; while (cfg.hour >= 24.f) cfg.hour -= 24.f; while (cfg.hour < 0.f) cfg.hour += 24.f; break;
    case ROW_SPEED: {
      static const float sp[] = { 0.01f, 0.02f, 0.05f, 0.1f, 0.25f, 0.5f };
      int i = 0;
      while (i < 5 && sp[i] < cfg.speed - 0.001f) i++;
      i += d;
      if (i < 0) i = 0;
      if (i > 5) i = 5;
      cfg.speed = sp[i];
      break;
    }
    case ROW_WEATHER:
      cfg.weather += d;
      if (cfg.weather < -1) cfg.weather = K64_WX_COUNT - 1;
      if (cfg.weather >= K64_WX_COUNT) cfg.weather = -1;
      apply_weather(false);
      break;
  }
}

static void menu_draw(void) {
  k64_rdp_set_other_modes(K64_OM_1C_XLU);
  k64_rdp_set_combine(K64_CC_PRIM);
  k64_rdp_set_prim_color(0x101830C0u);
  k64_rdp_fill_rect(60, 70, 260, 170);
  k64_text_draw(76, 78, 0xFFE040FF, "FX SETTINGS");
  int h = (int)cfg.hour, m = (int)((cfg.hour - (float)h) * 60.f);
  char line[ROW_COUNT][32];
  k64_snprintf(line[ROW_TIME], 32, "TIME     %s", cfg.cycle ? "CYCLE" : "FIXED");
  k64_snprintf(line[ROW_HOUR], 32, "HOUR     %02d:%02d", h, m);
  k64_snprintf(line[ROW_SPEED], 32, "SPEED    %d min/s", (int)(cfg.speed * 60.f + 0.5f));
  k64_snprintf(line[ROW_WEATHER], 32, "WEATHER  %s", cfg.weather < 0 ? "RANDOM" : k64_wx_names[cfg.weather]);
  for (int i = 0; i < ROW_COUNT; i++) {
    bool sel = i == menu_row;
    k64_text_draw(76, 98 + i * 14, sel ? 0xFFFFFFFF : 0xA0A8B8FF, line[i]);
    if (sel) k64_text_draw(66, 98 + i * 14, 0xFFE040FF, ">");
  }
  k64_text_draw(76, 156, 0x8088A0FF, "START: back");
}

// ---- lights ------------------------------------------------------------------------------------
static float lamp_k, car_k;        // street lamp / car light strength 0..1

static void build_pools(void) {
  k64_mat_init(&pool_mat, &glow.pool, K64_MAT_ADD | K64_MAT_UNLIT);
  city_geo_new(&lamp_pool, CITY_MAX_LAMP);
  k64_geo_tex(&lamp_pool, 32, 32);
  k64_geo_place(&lamp_pool, V(0, 0, 0), 0.f);
  for (u32 i = 0; i < city_nlamps; i++) {
    k64_vec3_t c = city_lamps[i];
    float h = 5.f, y = 0.17f;
    k64_geo_quad(&lamp_pool, V(c.x - h, y, c.z + h), V(c.x + h, y, c.z + h), V(c.x + h, y, c.z - h),
                 V(c.x - h, y, c.z - h), 0.f, 0.f);
  }
  city_geo_new(&car_pool, 2);
  k64_geo_tex(&car_pool, 32, 32);
  k64_geo_place(&car_pool, V(0, 0, 0), 0.f);
  const float y = 0.06f;
  k64_geo_quad(&car_pool, V(2.3f, y, 3.4f), V(14.f, y, 3.4f), V(14.f, y, -3.4f), V(2.3f, y, -3.4f), 0.f, 0.f);
  k64_geo_quad(&car_pool, V(-4.2f, y, 1.3f), V(-2.1f, y, 1.3f), V(-2.1f, y, -1.3f), V(-4.2f, y, -1.3f), 0.f, 0.f);
}

static void pool_colors(void) {
  static const float warm[3] = { 255.f, 196.f, 120.f };
  float k = lamp_k * 0.9f;
  for (u32 i = 0; i < lamp_pool.nq * 4; i++) {
    k64_vtx_t *v = &lamp_pool.v[i];
    v->r = (u8)(warm[0] * k); v->g = (u8)(warm[1] * k); v->b = (u8)(warm[2] * k);
  }
  for (u32 q = 0; q < 2; q++)
    for (u32 i = 0; i < 4; i++) {
      k64_vtx_t *v = &car_pool.v[q * 4 + i];
      float s = car_k * (q ? 0.6f : 0.95f);
      v->r = (u8)(car_pool_col[q][0] * s); v->g = (u8)(car_pool_col[q][1] * s); v->b = (u8)(car_pool_col[q][2] * s);
    }
  k64_dcache_writeback(lamp_pool.v, lamp_pool.nq * 4 * sizeof(k64_vtx_t));
  k64_dcache_writeback(car_pool.v, car_pool.nq * 4 * sizeof(k64_vtx_t));
}

// Glows for this frame: lamp heads, head / tail lights, and their streaks on a wet road.
static void build_glows(k64_vec3_t eye) {
  k64_glow_batch_clear(&halos);
  float wet = wx.cur.wet, haze = sat(wx.cur.fog + wx.cur.rain * 0.5f);
  if (lamp_k > 0.01f)
    for (u32 i = 0; i < city_nlamps; i++) {
      k64_vec3_t c = city_lamps[i];
      k64_glow_add(&halos, &glow, c, 0.8f, rgba(1.f, 0.9f, 0.7f, lamp_k), K64_GLOW_SOFT);
      k64_glow_add(&halos, &glow, c, 1.6f + 1.4f * haze, rgba(1.f, 0.75f, 0.45f, lamp_k * (0.25f + 0.25f * haze)),
                   K64_GLOW_SOFT);
      if (wet > 0.05f) {
        // a streak on the road under the lamp, pulled towards the camera so its depth clears the road
        float dx = eye.x - c.x, dz = eye.z - c.z, d = k64_sqrtf(dx * dx + dz * dz) + 0.01f;
        k64_vec3_t r = V(c.x + dx / d * 1.5f, 0.6f, c.z + dz / d * 1.5f);
        k64_glow_add(&halos, &glow, r, 1.6f, rgba(1.f, 0.8f, 0.5f, lamp_k * wet * 0.6f), K64_GLOW_STREAK);
      }
    }
  if (car_k > 0.01f)
    for (u32 k = 0; k < city_ncar; k++) {
      const city_car_t *c = &city_cars[k];
      for (int s = -1; s <= 1; s += 2) {
        k64_vec3_t hl = city_local_to_world(c->p, c->yaw, V(2.3f, 0.62f, 0.62f * (float)s));
        k64_vec3_t tl = city_local_to_world(c->p, c->yaw, V(-2.25f, 0.7f, 0.66f * (float)s));
        k64_glow_add(&halos, &glow, hl, 0.45f + 0.4f * haze, rgba(1.f, 0.98f, 0.9f, car_k), K64_GLOW_SOFT);
        k64_glow_add(&halos, &glow, tl, 0.22f, rgba(1.f, 0.1f, 0.05f, car_k), K64_GLOW_SOFT);
        if (wet > 0.05f) {
          k64_vec3_t r = city_local_to_world(c->p, c->yaw, V(4.f, 0.4f, 0.62f * (float)s));
          k64_glow_add(&halos, &glow, r, 1.2f, rgba(0.9f, 0.9f, 0.8f, car_k * wet * 0.45f), K64_GLOW_STREAK);
        }
      }
      // the star twinkle of a headlight seen from the front
      k64_vec3_t f = city_local_to_world(c->p, c->yaw, V(2.35f, 0.62f, 0));
      k64_glow_add(&halos, &glow, f, 1.3f, rgba(0.7f, 0.7f, 0.65f, car_k * 0.35f), K64_GLOW_STAR);
    }
}

// ---- drawing -----------------------------------------------------------------------------------
static void draw(const k64_mat4_t *viewproj, k64_vec3_t eye, int fog0, int fog1) {
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  k64_mat4_t m, world;
  // sky first, around the eye, no depth, no fog
  city_place_mtx(&m, viewproj, V(eye.x, 0, eye.z), 0.f);
  k64_mtx_to_fixed(&mtx_sky, &m);
  k64_sky_stars_scale(&sky, &m, &vp);
  k64_kgfx_mtx(&l, &mtx_sky);
  k64_sky_draw(&l, &sky);
  city_draw(&l, viewproj, fog0, fog1);
  // translucent passes: no fog (it would replace the vertex alpha)
  k64_kgfx_fog_off(&l);
  if (lamp_k > 0.01f) {
    k64_kgfx_mtx(&l, &city_mtx_world);
    k64_mat_bind(&l, &pool_mat);
    k64_geo_draw(&l, lamp_pool.v, lamp_pool.nq);
  }
  if (car_k > 0.01f)
    for (u32 k = 0; k < city_ncar; k++) {
      k64_kgfx_mtx(&l, &city_mtx_car[k]);
      k64_mat_bind(&l, &pool_mat);
      k64_geo_draw(&l, car_pool.v, car_pool.nq);
    }
  city_place_mtx(&world, viewproj, V(0, 0, 0), 0.f);
  k64_kgfx_mtx(&l, &city_mtx_world);
  k64_glow_draw(&l, &glow, &halos, &world, &vp, true);
  k64_weather_draw(&l, &wx, &glow, &world, &vp);
  k64_kgfx_end(&l);
  k64_dcache_writeback(&mtx_sky, sizeof mtx_sky);
  k64_kgfx_run(&l);
}

// ---- self-test ---------------------------------------------------------------------------------
static u32 fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; k64_printf("[61] FAIL " __VA_ARGS__); } } while (0)

static void selftest_cpu(void) {
  k64_sky_update(&sky, 12.f, 0);
  CHECK(sky.zenith[2] > sky.zenith[0] + 80, "noon zenith %u,%u,%u\n", sky.zenith[0], sky.zenith[1], sky.zenith[2]);
  CHECK(sky.sun.y > 0.8f && sky.day > 0.9f, "noon sun y %d\n", (int)(sky.sun.y * 100));
  k64_sky_update(&sky, 0.f, 0);
  CHECK(sky.zenith[0] + sky.zenith[1] + sky.zenith[2] < 60, "midnight zenith %u,%u,%u\n", sky.zenith[0],
        sky.zenith[1], sky.zenith[2]);
  CHECK(sky.sun.y < -0.8f && sky.stars > 0.5f, "midnight sun y %d stars %d\n", (int)(sky.sun.y * 100),
        (int)(sky.stars * 100));
  // flare: looking straight at the sun puts it in the screen centre
  k64_sky_update(&sky, 9.f, 0);
  k64_view_t v = { .eye = V(0, 0, 0), .at = sky.sun, .up = V(0, 1, 0), .fov = 1.f };
  k64_mat4_t proj, vm, vpm;
  k64_mat4_perspective(&proj, v.fov, (float)W / H, NEAR, FAR);
  k64_view_matrix(&v, &vm);
  k64_mat4_mul(&vpm, &proj, &vm);
  k64_flare_t f = { 0 };
  k64_flare_update(&f, &vpm, sky.sun, 0, W, H, 1.f);
  float ex = f.sx - W / 2, ey = f.sy - H / 2;
  CHECK(f.on && ex * ex + ey * ey < 4.f && f.vis > 0.9f, "flare at %d,%d vis %d\n", (int)f.sx, (int)f.sy,
        (int)(f.vis * 100));
  // and behind the camera it is off
  k64_flare_update(&f, &vpm, V(-sky.sun.x, -sky.sun.y, -sky.sun.z), 0, W, H, 1.f);
  CHECK(!f.on && f.vis < 0.01f, "flare behind on=%d\n", f.on);
  // a storm set at once rains fully and pulls the fog in
  k64_weather_set(&wx, K64_WX_STORM, true);
  int f0, f1;
  k64_weather_fog(&wx, FOG0, FOG1, &f0, &f1);
  CHECK(wx.cur.rain > 0.99f && f1 < FOG1 - 30, "storm rain %d fog end %d\n", (int)(wx.cur.rain * 100), f1);
  k64_weather_set(&wx, K64_WX_CLEAR, true);
}

static void check_frame(const k64_surface_t *fb) {
  int lit = 0;
  for (int x = 0; x < W; x += 8) {
    u16 v = ((const u16 *)fb->pixels)[4 * fb->width + x];
    if (((v >> 11) & 31) + ((v >> 6) & 31) + ((v >> 1) & 31) > 2) lit++;
  }
  CHECK(lit > 20, "first frame top row black (%d lit)\n", lit);
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);
  k64_viewport_set(&vp, W, H);
  k64_viewport_wnorm(&vp, NEAR, FAR);
  k64_dcache_writeback(&vp, sizeof vp);

  city_init(NCAR, "61");
  fails += city_fails; checks += city_checks;
  k64_glow_init(&glow, UNIT);
  k64_glow_batch_init(&halos, 160);
  build_pools();
  city_finish();
  k64_sky_init(&sky, UNIT, 100.f, 200);
  k64_weather_init(&wx, UNIT, 500, 0xC0FFEEu);
  selftest_cpu();
  apply_weather(true);
  k64_printf("[61] self-test cpu: %u failures / %u checks\n", fails, checks);

  const float dt = 1.f / 30;
  float orbit = 2.6f, dist = 34.f;
  u32 cpu_us = 0, rsp_us = 0;
  k64_view_t view = { 0 };
  k64_mat4_t viewproj;
  const k64_surface_t *prev_fb = 0;   // frame in flight on the RSP / RDP
  float prev_flare = 0.f;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_pad_t *pad = &k64_pads[0];
    u32 t0 = k64_count();
    if (pad->pressed & K64_PAD_START) menu = !menu;
    if (menu) {
      menu_input(pad);
    } else {
      float sx = (float)pad->x / 80.f, sy = (float)pad->y / 80.f;
      orbit += (sx * sx + sy * sy > 0.01f) ? sx * 2.f * dt : 0.08f * dt;
      dist -= sy * 30.f * dt;
      if (dist < 12.f) dist = 12.f;
      if (dist > 90.f) dist = 90.f;
      if (pad->held & K64_PAD_R) cfg.hour += 2.f * dt;
      if (pad->held & K64_PAD_L) cfg.hour -= 2.f * dt;
      if (cfg.cycle) cfg.hour += cfg.speed * dt;
      while (cfg.hour >= 24.f) cfg.hour -= 24.f;
      while (cfg.hour < 0.f) cfg.hour += 24.f;
      city_update(dt);
    }

    view.eye = V(dist * k64_cosf(orbit), 3.f + dist * 0.16f, dist * k64_sinf(orbit));
    view.at = V(0, 4.f, 0);
    view.up = V(0, 1, 0);
    view.fov = 60.f * K64_PI / 180.f;

    // pipelined: the update above ran while the RSP / RDP drew the previous frame; finish it
    u32 t1 = k64_count();
    if (prev_fb) {
      u32 st = k64_kgfx_wait();
      rsp_us = K64_US(k64_count() - t1);   // RSP / RDP time not hidden
      k64_tex_tmem_forget();
      k64_rmode_forget();                                  // material blocks changed the RDP modes
      if (st) k64_printf("[61] kgfx status %x\n", st);
      k64_flare_draw(&flare, &glow, prev_flare, W, H);
      k64_tex_tmem_forget();
      if (frame == 1) {
        k64_rdp_wait_idle();
        k64_dcache_invalidate(prev_fb->pixels, prev_fb->stride * prev_fb->height);
        check_frame(prev_fb);
        k64_printf("[61] self-test %s (%u failures / %u checks)\n", fails ? "FAIL" : "PASS", fails, checks);
      }
      int hh = (int)cfg.hour, mm = (int)((cfg.hour - (float)hh) * 60.f);
      k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  61 fx  %s", fails ? "FAIL" : "PASS");
      k64_text_printf(8, 20, 0xFFE040FF, "%02d:%02d  %s%s", hh, mm, k64_wx_names[wx.type], wx.random ? " (rnd)" : "");
      k64_text_printf(8, 220, 0xFFE040FF, "quads %4u  cpu %5u us  rsp %5u us", city_drawn_q, cpu_us, rsp_us);
      if (menu) menu_draw();
      else k64_text_draw(200, 20, 0x8088A0FF, "START: menu");
      k64_rdp_wait_idle();
      k64_display_show(prev_fb);
      if ((frame & 63) == 0)
        k64_printf("[61] frame %u %02d:%02d %s quads %u glows %u drops %u flare %d cpu %u us rsp %u us\n", frame - 1, hh, mm,
                   k64_wx_names[wx.type], city_drawn_q, halos.blk->count, wx.drawn, (int)(flare.vis * 100), cpu_us,
                   rsp_us);
    }
    k64_pad_poll_end();
    u32 t2 = k64_count();
    // the previous frame's depth is in zbuf: test the sun against it before the clear
    float flare_str = sat(sky.sun.y * 4.f) * (1.f - wx.cur.overcast) * (menu ? 0.f : 1.f);
    if (prev_fb) k64_flare_update(&flare, &viewproj, sky.sun, zbuf, W, H, dt);

    k64_weather_update(&wx, menu ? 0.f : dt, view.eye);
    k64_sky_update(&sky, cfg.hour, &wx.cur);
    k64_kgfx_light_t lt[2] = {
      { sky.key_dir, sky.key[0], sky.key[1], sky.key[2] },
      { sky.fill_dir, sky.fill[0], sky.fill[1], sky.fill[2] },
    };
    city_set_lights(lt, 2, sky.amb[0], sky.amb[1], sky.amb[2]);
    float night = 1.f - sky.day;
    lamp_k = sat(night * 1.6f - 0.2f + wx.cur.fog * 0.4f);
    car_k = sat(night * 2.f - 0.3f + wx.cur.fog * 0.8f + wx.cur.rain * 0.8f);
    pool_colors();
    build_glows(view.eye);
    int fog0, fog1;
    k64_weather_fog(&wx, FOG0, FOG1, &fog0, &fog1);

    k64_mat4_t proj, vmx;
    k64_mat4_perspective(&proj, view.fov, (float)W / H, NEAR, FAR);
    k64_view_matrix(&view, &vmx);
    k64_mat4_mul(&viewproj, &proj, &vmx);

    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(sky.fog[0], sky.fog[1], sky.fog[2], 255) * 0x10001u, true);
    k64_rdp_set_fog_color(k64_sky_fog_rgba(&sky));
    draw(&viewproj, view.eye, fog0, fog1);   // kicked; finished next frame
    cpu_us = K64_US(t1 - t0) + K64_US(k64_count() - t2);
    prev_fb = fb;
    prev_flare = flare_str;
  }
}
