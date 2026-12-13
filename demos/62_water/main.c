// Demo 62 — open sea (k64/fx/water.h): a camera-centred grid displaced by six Gerstner waves,
// shaded per vertex on the CPU (water body, Fresnel sky reflection, sun glint, light through the
// crests, foam where the waves pinch, haze to the horizon), under the fx sky and weather.
// A motor boat circles and rides the swell: its height, pitch and roll come from the water
// height query at bow, stern and both sides; it leaves a foam wake (additive glows on the
// water). Buoys bob around it and blink at night; the boat shows its running lights.
//
// Controls: stick orbits / zooms the camera, L / R scrub the time, A changes the sea state
// (calm / moderate / rough / storm, which brings the storm sky), C up / down raise / lower the
// waves, B the weather (random, then each preset).
//
// Self-test (CPU): the surface stays within the wave amplitudes and averages around sea level,
// its normals point up, it moves with time, the height query lands on the displaced surface;
// on the first frame rows behind the camera are skipped and the water below the horizon is
// drawn (blue-green, not the clear colour).
#include <k64/k64.h>
#include <k64/camera.h>
#include <k64/geo.h>
#include <k64/mat.h>
#include <k64/fx.h>

#define W      320
#define H      240
#define UNIT   64.f                        // model units per metre (sea radius 260 m)
#define NEAR   0.5f
#define FAR    320.f
#define SEA_R  260.f
#define FOG0   120                         // haze to the horizon, metres
#define FOG1   255
#ifndef START_HOUR
#define START_HOUR 16.8f
#endif
#ifndef START_SEA
#define START_SEA 1
#endif
#ifndef START_WX
#define START_WX K64_WX_CLEAR
#endif
#define NBUOY  5
#define NWAKE  56

static k64_sky_t sky;
static k64_weather_t wx;
static k64_water_t sea;
static k64_glow_t glow;
static k64_glow_batch_t glows;
static k64_mat_t solid;
static k64_geo_t boat_g, buoy_g;
static k64_vtx_t boat_v[4 * 96] K64_ALIGN(16), buoy_v[4 * 40] K64_ALIGN(16);
static k64_mtxfx_t mtx_sky, mtx_sea, mtx_boat, mtx_world, mtx_buoy[NBUOY] K64_ALIGN(16);
static k64_kgfx_lights_t lt_boat, lt_buoy[NBUOY];
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[8192] K64_ALIGN(16);

#define V(x, y, z) ((k64_vec3_t){ x, y, z })
static float sat(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }
static u32 rgba(float r, float g, float b, float a) {
  return (u32)(sat(r) * 255.f) << 24 | (u32)(sat(g) * 255.f) << 16 | (u32)(sat(b) * 255.f) << 8 | (u32)(sat(a) * 255.f);
}
static k64_vec3_t add(k64_vec3_t a, k64_vec3_t b) { return V(a.x + b.x, a.y + b.y, a.z + b.z); }
static k64_vec3_t mul(k64_vec3_t a, float k) { return V(a.x * k, a.y * k, a.z * k); }

// ---- models ------------------------------------------------------------------------------------
// Motor boat along +x (bow at +x): hull sections from the stern, a cabin, a mast.
static void build_boat(void) {
  static const float sx[5] = { -3.0f, -1.5f, 0.5f, 2.2f, 3.4f };
  static const float sw[5] = { 1.15f, 1.25f, 1.2f, 0.85f, 0.06f };   // deck half width
  static const float sd[5] = { 0.55f, 0.55f, 0.6f, 0.75f, 0.95f };   // deck height
  static const float sk[5] = { -0.45f, -0.55f, -0.55f, -0.35f, 0.3f };   // keel height
  k64_geo_t *g = &boat_g;
  k64_geo_init(g, boat_v, 96, UNIT);
  k64_geo_place(g, V(0, 0, 0), 0.f);
  for (int i = 0; i < 4; i++) {
    float x0 = sx[i], x1 = sx[i + 1], w0 = sw[i], w1 = sw[i + 1], c0 = w0 * 0.85f, c1 = w1 * 0.85f;
    float d0 = sd[i], d1 = sd[i + 1], k0 = sk[i], k1 = sk[i + 1], h0 = k0 + 0.3f, h1 = k1 + 0.3f;
    k64_geo_color(g, 236, 238, 240);                              // topsides: white, red stripe below
    k64_geo_quad(g, V(x0, h0 + 0.35f, c0), V(x1, h1 + 0.35f, c1), V(x1, d1, w1), V(x0, d0, w0), 0, 0);
    k64_geo_quad(g, V(x1, h1 + 0.35f, -c1), V(x0, h0 + 0.35f, -c0), V(x0, d0, -w0), V(x1, d1, -w1), 0, 0);
    k64_geo_color(g, 170, 30, 30);
    k64_geo_quad(g, V(x0, h0, c0), V(x1, h1, c1), V(x1, h1 + 0.35f, c1), V(x0, h0 + 0.35f, c0), 0, 0);
    k64_geo_quad(g, V(x1, h1, -c1), V(x0, h0, -c0), V(x0, h0 + 0.35f, -c0), V(x1, h1 + 0.35f, -c1), 0, 0);
    k64_geo_color(g, 60, 40, 40);                                 // bottom
    k64_geo_quad(g, V(x0, k0, 0), V(x1, k1, 0), V(x1, h1, c1), V(x0, h0, c0), 0, 0);
    k64_geo_quad(g, V(x0, h0, -c0), V(x1, h1, -c1), V(x1, k1, 0), V(x0, k0, 0), 0, 0);
    k64_geo_color(g, 176, 132, 86);                               // teak deck
    k64_geo_quad(g, V(x0, d0, w0), V(x1, d1, w1), V(x1, d1, -w1), V(x0, d0, -w0), 0, 0);
  }
  // transom
  float w0 = sw[0], c0 = w0 * 0.85f, h0 = sk[0] + 0.3f;
  k64_geo_color(g, 236, 238, 240);
  k64_geo_quad(g, V(sx[0], h0, -c0), V(sx[0], h0, c0), V(sx[0], sd[0], w0), V(sx[0], sd[0], -w0), 0, 0);
  k64_geo_color(g, 60, 40, 40);
  k64_geo_quad(g, V(sx[0], h0, -c0), V(sx[0], sk[0], 0), V(sx[0], h0, c0), V(sx[0], h0, c0), 0, 0);
  // cabin, windscreen, roof, mast
  k64_geo_color(g, 245, 245, 240);
  k64_geo_box(g, V(-1.7f, 0.55f, -0.85f), V(0.3f, 1.55f, 0.85f), 0, 0, K64_GEO_SIDES);
  k64_geo_color(g, 30, 50, 70);
  k64_geo_box(g, V(-1.6f, 1.05f, -0.87f), V(0.32f, 1.4f, 0.87f), 0, 0, K64_GEO_SIDES);
  k64_geo_color(g, 40, 60, 110);
  k64_geo_box(g, V(-1.85f, 1.55f, -0.95f), V(0.45f, 1.65f, 0.95f), 0, 0, K64_GEO_ALL);
  k64_geo_color(g, 200, 200, 200);
  k64_geo_cyl(g, V(-1.0f, 1.65f, 0), 0.05f, 0.04f, 1.6f, 5, 0, 0, false);
  k64_dcache_writeback(boat_v, sizeof boat_v);
}

static void build_buoy(void) {
  k64_geo_t *g = &buoy_g;
  k64_geo_init(g, buoy_v, 40, UNIT);
  k64_geo_place(g, V(0, 0, 0), 0.f);
  k64_geo_color(g, 220, 70, 20);
  k64_geo_cyl(g, V(0, -0.6f, 0), 0.45f, 0.45f, 0.9f, 8, 0, 0, false);
  k64_geo_color(g, 240, 230, 220);
  k64_geo_cyl(g, V(0, 0.3f, 0), 0.45f, 0.08f, 0.9f, 8, 0, 0, false);
  k64_geo_color(g, 40, 40, 40);
  k64_geo_cyl(g, V(0, 1.2f, 0), 0.05f, 0.05f, 0.5f, 4, 0, 0, false);
  k64_dcache_writeback(buoy_v, sizeof buoy_v);
}

// ---- floating ----------------------------------------------------------------------------------
typedef struct { k64_vec3_t pos, ax, ay, az; } frame_t;   // placement: origin + basis (local x, y, z)

// Floats a body of half length `hl`, half width `hw` heading along `fwd` (unit, horizontal) at
// (x, z): heights at bow, stern and both sides give its height, pitch and roll; `k` smooths it.
static void ride(frame_t *f, float x, float z, k64_vec3_t fwd, float hl, float hw, float k) {
  k64_vec3_t side = V(-fwd.z, 0, fwd.x);                 // local +z (convention: (s, 0, c) for x = (c, 0, -s))
  float hb = k64_water_height(&sea, x + fwd.x * hl, z + fwd.z * hl, 0);
  float hs = k64_water_height(&sea, x - fwd.x * hl, z - fwd.z * hl, 0);
  float hp = k64_water_height(&sea, x + side.x * hw, z + side.z * hw, 0);
  float hn = k64_water_height(&sea, x - side.x * hw, z - side.z * hw, 0);
  float y = (hb + hs + hp + hn) * 0.25f;
  k64_vec3_t ax = k64_vec3_normalize(V(fwd.x * 2.f * hl, hb - hs, fwd.z * 2.f * hl));
  k64_vec3_t az = k64_vec3_normalize(V(side.x * 2.f * hw, hp - hn, side.z * 2.f * hw));
  k64_vec3_t ay = k64_vec3_normalize(k64_vec3_cross(az, ax));
  az = k64_vec3_cross(ax, ay);
  f->pos = V(x, f->pos.y + (y - f->pos.y) * k, z);
  f->ax = k64_vec3_normalize(add(f->ax, mul(add(ax, mul(f->ax, -1.f)), k)));
  f->ay = k64_vec3_normalize(add(f->ay, mul(add(ay, mul(f->ay, -1.f)), k)));
  f->az = k64_vec3_cross(f->ax, f->ay);
}

static void frame_mtx(k64_mat4_t *rot, k64_mat4_t *mvp, const k64_mat4_t *viewproj, const frame_t *f) {
  k64_mat4_identity(rot);
  rot->m[0][0] = f->ax.x; rot->m[0][1] = f->ax.y; rot->m[0][2] = f->ax.z;
  rot->m[1][0] = f->ay.x; rot->m[1][1] = f->ay.y; rot->m[1][2] = f->ay.z;
  rot->m[2][0] = f->az.x; rot->m[2][1] = f->az.y; rot->m[2][2] = f->az.z;
  k64_mat4_t m = *rot;
  for (int c = 0; c < 3; c++)
    for (int r = 0; r < 3; r++) m.m[c][r] /= UNIT;
  m.m[3][0] = f->pos.x; m.m[3][1] = f->pos.y; m.m[3][2] = f->pos.z;
  k64_mat4_mul(mvp, viewproj, &m);
}

static k64_vec3_t frame_point(const frame_t *f, k64_vec3_t l) {
  return add(f->pos, add(mul(f->ax, l.x), add(mul(f->ay, l.y), mul(f->az, l.z))));
}

// ---- scene state -------------------------------------------------------------------------------
static frame_t boat = { .ax = { 1, 0, 0 }, .ay = { 0, 1, 0 }, .az = { 0, 0, 1 } };
static frame_t buoy[NBUOY];
static const k64_vec3_t buoy_at[NBUOY] = { { 22, 0, 8 }, { -14, 0, 26 }, { -30, 0, -10 }, { 6, 0, -34 }, { 40, 0, -22 } };
static float boat_a;                       // angle on its circle
static struct { k64_vec3_t p; float age; } wake[NWAKE];
static u32 wake_next;
static float wake_timer;
static int sea_state = START_SEA, wx_sel = START_WX;
static const float sea_rough[4] = { 0.1f, 0.4f, 0.7f, 1.f };
static const char *const sea_names[4] = { "CALM", "MODERATE", "ROUGH", "STORM" };
static float sea_h, sea_target;            // sea state 0..1 (wave height), glides to the target

static void scene_update(float dt) {
  const float R = 30.f, speed = 7.f;
  boat_a += speed / R * dt;
  float x = R * k64_cosf(boat_a), z = R * k64_sinf(boat_a);
  k64_vec3_t fwd = V(-k64_sinf(boat_a), 0, k64_cosf(boat_a));
  ride(&boat, x, z, fwd, 2.6f, 1.0f, sat(dt * 5.f));
  for (int i = 0; i < NBUOY; i++) {
    if (buoy[i].ax.x == 0.f && buoy[i].ax.z == 0.f) buoy[i] = (frame_t){ .ax = { 1, 0, 0 }, .ay = { 0, 1, 0 }, .az = { 0, 0, 1 } };
    ride(&buoy[i], buoy_at[i].x, buoy_at[i].z, V(1, 0, 0), 0.45f, 0.45f, sat(dt * 8.f));
  }
  // wake: foam spots dropped at the stern, spreading and fading
  wake_timer -= dt;
  if (wake_timer <= 0.f) {
    wake_timer = 0.1f;
    float s = (wake_next & 1) ? 0.8f : -0.8f;
    k64_vec3_t p = frame_point(&boat, V(-3.2f, 0, s));
    wake[wake_next].p = p;
    wake[wake_next].age = 0.f;
    wake_next = (wake_next + 1) % NWAKE;
  }
  for (int i = 0; i < NWAKE; i++) wake[i].age += dt;
}

static float lights_k;                     // running lights / buoy lamps 0..1

static void build_glows(void) {
  k64_glow_batch_clear(&glows);
  float day = sky.day, lum = 0.35f + 0.65f * day;
  for (int i = 0; i < NWAKE; i++) {
    float a = wake[i].age;
    if (a > 5.6f) continue;
    k64_vec3_t p = wake[i].p;
    p.y = k64_water_height_approx(&sea, p.x, p.z) + 0.15f;
    float fade = 1.f - a / 5.6f;
    k64_glow_add(&glows, &glow, p, 0.7f + a * 0.45f, rgba(lum, lum, lum, fade * fade * 0.55f), K64_GLOW_SOFT);
  }
  // bow spray
  k64_glow_add(&glows, &glow, frame_point(&boat, V(3.1f, 0.2f, 0)), 1.0f, rgba(lum, lum, lum, 0.35f), K64_GLOW_SOFT);
  if (lights_k > 0.01f) {
    float k = lights_k;
    k64_glow_add(&glows, &glow, frame_point(&boat, V(-1.0f, 3.3f, 0)), 0.35f, rgba(1, 1, 0.95f, k), K64_GLOW_SOFT);
    k64_glow_add(&glows, &glow, frame_point(&boat, V(2.0f, 0.95f, 0.85f)), 0.25f, rgba(0.1f, 1, 0.2f, k), K64_GLOW_SOFT);
    k64_glow_add(&glows, &glow, frame_point(&boat, V(2.0f, 0.95f, -0.85f)), 0.25f, rgba(1, 0.1f, 0.05f, k), K64_GLOW_SOFT);
    k64_glow_add(&glows, &glow, frame_point(&boat, V(-3.0f, 0.8f, 0)), 0.2f, rgba(1, 1, 0.95f, k), K64_GLOW_SOFT);
    for (int i = 0; i < NBUOY; i++) {
      float ph = sea.t * 1.3f + (float)i * 0.7f;
      float blink = (ph - k64_floorf(ph)) < 0.3f ? 1.f : 0.f;
      if (blink > 0.f) {
        k64_vec3_t p = frame_point(&buoy[i], V(0, 1.8f, 0));
        k64_glow_add(&glows, &glow, p, 0.6f, rgba(1, 0.8f, 0.3f, k), K64_GLOW_SOFT);
        k64_glow_add(&glows, &glow, p, 2.0f, rgba(1, 0.6f, 0.2f, k * 0.3f), K64_GLOW_SOFT);
      }
    }
  }
}

// ---- drawing -----------------------------------------------------------------------------------
static void draw(const k64_mat4_t *viewproj, k64_vec3_t eye) {
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  k64_mat4_t m, rot;
  // sky around the eye (the sky kit's dome is in its own units: place it at the eye, scale 1 / UNIT)
  k64_mat4_t place;
  k64_mat4_identity(&place);
  place.m[0][0] = place.m[1][1] = place.m[2][2] = 1.f / UNIT;
  place.m[3][0] = eye.x; place.m[3][2] = eye.z;
  k64_mat4_mul(&m, viewproj, &place);
  k64_mtx_to_fixed(&mtx_sky, &m);
  k64_sky_stars_scale(&sky, &m, &vp);
  k64_kgfx_mtx(&l, &mtx_sky);
  k64_sky_draw(&l, &sky);
  // sea
  place.m[3][0] = sea.origin.x; place.m[3][2] = sea.origin.z;
  k64_mat4_mul(&m, viewproj, &place);
  k64_mtx_to_fixed(&mtx_sea, &m);
  k64_kgfx_mtx(&l, &mtx_sea);
  k64_water_draw(&l, &sea);
  // boat and buoys, lit by the sky
  k64_kgfx_light_t lt[2] = {
    { sky.key_dir, sky.key[0], sky.key[1], sky.key[2] },
    { sky.fill_dir, sky.fill[0], sky.fill[1], sky.fill[2] },
  };
  frame_mtx(&rot, &m, viewproj, &boat);
  k64_mtx_to_fixed(&mtx_boat, &m);
  k64_kgfx_lights_set(&lt_boat, lt, 2, sky.amb[0], sky.amb[1], sky.amb[2], &rot);
  k64_kgfx_mtx(&l, &mtx_boat);
  k64_kgfx_lights(&l, &lt_boat);
  k64_mat_bind(&l, &solid);
  k64_geo_draw(&l, boat_g.v, boat_g.nq);
  for (int i = 0; i < NBUOY; i++) {
    frame_mtx(&rot, &m, viewproj, &buoy[i]);
    k64_mtx_to_fixed(&mtx_buoy[i], &m);
    k64_kgfx_lights_set(&lt_buoy[i], lt, 2, sky.amb[0], sky.amb[1], sky.amb[2], &rot);
    k64_kgfx_mtx(&l, &mtx_buoy[i]);
    k64_kgfx_lights(&l, &lt_buoy[i]);
    k64_geo_draw(&l, buoy_g.v, buoy_g.nq);
  }
  // additive: wake foam, lights; then the rain / snow
  place.m[3][0] = 0; place.m[3][2] = 0;
  k64_mat4_mul(&m, viewproj, &place);
  k64_mtx_to_fixed(&mtx_world, &m);
  k64_kgfx_mtx(&l, &mtx_world);
  k64_glow_draw(&l, &glow, &glows, &m, &vp, true);
  k64_weather_draw(&l, &wx, &glow, &m, &vp);
  k64_kgfx_end(&l);
  k64_dcache_writeback(&mtx_sky, sizeof mtx_sky);
  k64_dcache_writeback(&mtx_sea, sizeof mtx_sea);
  k64_dcache_writeback(&mtx_boat, sizeof mtx_boat);
  k64_dcache_writeback(mtx_buoy, sizeof mtx_buoy);
  k64_dcache_writeback(&mtx_world, sizeof mtx_world);
  k64_dcache_writeback(&lt_boat, sizeof lt_boat);
  k64_dcache_writeback(lt_buoy, sizeof lt_buoy);
  k64_kgfx_run(&l);
}

// ---- self-test ---------------------------------------------------------------------------------
static u32 fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; k64_printf("[62] FAIL " __VA_ARGS__); } } while (0)

static void selftest_cpu(void) {
  float amp = 0.f;
  for (u32 i = 0; i < sea.nwave; i++) amp += sea.wave[i].amp;
  float sum = 0.f, lo = 1e9f, hi = -1e9f, ny = 1.f;
  int n = 0;
  for (int j = 0; j < 12; j++)
    for (int i = 0; i < 12; i++) {
      k64_vec3_t nr;
      float h = k64_water_height(&sea, (float)i * 3.7f - 20.f, (float)j * 4.3f - 25.f, &nr);
      sum += h; n++;
      if (h < lo) lo = h;
      if (h > hi) hi = h;
      if (nr.y < ny) ny = nr.y;
    }
  float mean = sum / (float)n;
  CHECK(lo >= -amp - 0.01f && hi <= amp + 0.01f, "height %d..%d cm, amp %d cm\n", (int)(lo * 100), (int)(hi * 100),
        (int)(amp * 100));
  CHECK(hi - lo > amp * 0.4f, "flat sea: %d cm\n", (int)((hi - lo) * 100));
  CHECK(mean > -amp * 0.35f && mean < amp * 0.35f, "mean %d cm\n", (int)(mean * 100));
  CHECK(ny > 0.5f, "normal y %d\n", (int)(ny * 100));
  // it moves
  float h0 = k64_water_height(&sea, 3.f, 5.f, 0);
  k64_mat4_t idm;
  k64_mat4_identity(&idm);
  k64_water_update(&sea, 0.7f, V(0, 5, 0), &idm, &sky, FOG0, FOG1);
  float h1 = k64_water_height(&sea, 3.f, 5.f, 0);
  CHECK(h1 - h0 > 0.01f || h0 - h1 > 0.01f, "still water %d %d cm\n", (int)(h0 * 100), (int)(h1 * 100));
  // the query lands on the displaced grid: the vertex next to the centre (all waves kept near it)
  u32 c = sea.n / 2, idx = c * sea.n + c + 1;
  const k64_vtx_t *v = &sea.v[idx];
  float vx = sea.origin.x + (float)v->x / UNIT, vz = sea.origin.z + (float)v->z / UNIT, vy = (float)v->y / UNIT;
  float q = k64_water_height(&sea, vx, vz, 0);
  CHECK(q - vy < 0.05f && vy - q < 0.05f, "query %d cm vs grid %d cm\n", (int)(q * 100), (int)(vy * 100));
}

static int first_drawn_q;
static void check_frame(const k64_surface_t *fb) {
  CHECK(first_drawn_q > 0 && first_drawn_q < (int)((sea.n - 1) * (sea.n - 1) * 3 / 4), "rows drawn %d\n",
        first_drawn_q);
  int water = 0;
  for (int x = 8; x < W; x += 16) {
    u16 p = ((const u16 *)fb->pixels)[(H - 40) * fb->width + x];
    int r = ((p >> 11) & 31) * 8, g = ((p >> 6) & 31) * 8, b = ((p >> 1) & 31) * 8;
    if (b + g > r * 2 && b + g > 40) water++;
  }
  CHECK(water > 12, "water samples %d\n", water);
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
  k64_weather_init(&wx, UNIT, 500, 0xBEEFu);
  k64_glow_init(&glow, UNIT);
  k64_glow_batch_init(&glows, NWAKE + 32);
  k64_water_init(&sea, UNIT, 46, 1.5f, SEA_R);
  sea_h = sea_target = sea_rough[sea_state];
  k64_water_waves(&sea, 0.6f, sea_h);
  k64_mat_init(&solid, 0, 0);
  build_boat();
  build_buoy();
  k64_sky_update(&sky, 12.f, 0);
  selftest_cpu();
  k64_printf("[62] self-test cpu: %u failures / %u checks\n", fails, checks);
  if (wx_sel >= 0) k64_weather_set(&wx, (u32)wx_sel, true);
  if (sea_state == 3) k64_weather_set(&wx, K64_WX_STORM, true);
  wx.random = wx_sel < 0;

  const float dt = 1.f / 30;
  float hour = START_HOUR, orbit = 2.2f, dist = 22.f;
  u32 cpu_us = 0, rsp_us = 0, sea_us = 0;
  k64_view_t view = { 0 };
  const k64_surface_t *prev_fb = 0;   // frame in flight on the RSP / RDP
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_pad_t *pad = &k64_pads[0];
    u32 t0 = k64_count();
    float sx = (float)pad->x / 80.f, sy = (float)pad->y / 80.f;
    orbit += (sx * sx + sy * sy > 0.01f) ? sx * 2.f * dt : 0.1f * dt;
    dist -= sy * 25.f * dt;
    if (dist < 9.f) dist = 9.f;
    if (dist > 70.f) dist = 70.f;
    if (pad->held & K64_PAD_R) hour += 2.f * dt;
    if (pad->held & K64_PAD_L) hour -= 2.f * dt;
    hour += 0.02f * dt;
    while (hour >= 24.f) hour -= 24.f;
    while (hour < 0.f) hour += 24.f;
    if (pad->pressed & K64_PAD_A) {
      // presets; the storm also brings the storm sky, leaving it restores the chosen weather
      sea_state = (sea_state + 1) % 4;
      sea_target = sea_rough[sea_state];
      if (sea_state == 3) k64_weather_set(&wx, K64_WX_STORM, false);
      else if (sea_state == 0) {
        wx.random = wx_sel < 0;
        k64_weather_set(&wx, wx_sel >= 0 ? (u32)wx_sel : K64_WX_CLEAR, false);
      }
    }
    if (pad->held & K64_PAD_CUP) sea_target = sat(sea_target + 0.3f * dt);
    if (pad->held & K64_PAD_CDOWN) sea_target = sat(sea_target - 0.3f * dt);
    if (sea_h != sea_target) {
      float step = 0.15f * dt;
      sea_h = sea_h < sea_target ? (sea_target - sea_h < step ? sea_target : sea_h + step)
                                 : (sea_h - sea_target < step ? sea_target : sea_h - step);
      k64_water_waves(&sea, 0.6f, sea_h);
    }
    if (sea_state == 3) wx.random = false;
    if (pad->pressed & K64_PAD_B) {
      wx_sel = wx_sel + 1 >= K64_WX_COUNT ? -1 : wx_sel + 1;
      wx.random = wx_sel < 0;
      if (wx_sel >= 0) k64_weather_set(&wx, (u32)wx_sel, false);
    }

    k64_vec3_t focus = add(boat.pos, V(0, 1.2f, 0));
    view.eye = V(focus.x + dist * k64_cosf(orbit), 2.f + dist * 0.12f, focus.z + dist * k64_sinf(orbit));
    view.at = focus;
    view.up = V(0, 1, 0);
    view.fov = 60.f * K64_PI / 180.f;
    k64_mat4_t proj, vmx, viewproj;
    k64_mat4_perspective(&proj, view.fov, (float)W / H, NEAR, FAR);
    k64_view_matrix(&view, &vmx);
    k64_mat4_mul(&viewproj, &proj, &vmx);

    k64_weather_update(&wx, dt, view.eye);
    k64_sky_update(&sky, hour, &wx.cur);
    lights_k = sat((1.f - sky.day) * 2.f - 0.4f + wx.cur.fog);
    int fog0, fog1;
    k64_weather_fog(&wx, FOG0, FOG1, &fog0, &fog1);
    // pipelined: the update above ran while the RSP / RDP drew the previous frame; finish it
    u32 t1 = k64_count();
    if (prev_fb) {
      u32 st = k64_kgfx_wait();
      rsp_us = K64_US(k64_count() - t1);   // RSP / RDP time not hidden
      k64_tex_tmem_forget();
      k64_rmode_forget();
      if (st) k64_printf("[62] kgfx status %x\n", st);
      if (frame == 1) {
        first_drawn_q = (int)sea.drawn_q;
        k64_rdp_wait_idle();
        k64_dcache_invalidate(prev_fb->pixels, prev_fb->stride * prev_fb->height);
        check_frame(prev_fb);
        k64_printf("[62] self-test %s (%u failures / %u checks)\n", fails ? "FAIL" : "PASS", fails, checks);
      }
      int hh = (int)hour, mm = (int)((hour - (float)hh) * 60.f);
      k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  62 water  %s", fails ? "FAIL" : "PASS");
      k64_text_printf(8, 20, 0xFFE040FF, "%02d:%02d  %s%s  sea %s %d%%", hh, mm, k64_wx_names[wx.type], wx.random ? " (rnd)" : "",
                      sea_names[sea_state], (int)(sea_h * 100.f));
      k64_text_printf(8, 208, 0xFFE040FF, "sea quads %4u  sea cpu %5u us", sea.drawn_q, sea_us);
      k64_text_printf(8, 220, 0xFFE040FF, "cpu %5u us  rsp %5u us", cpu_us, rsp_us);
      k64_rdp_wait_idle();
      k64_display_show(prev_fb);
      if ((frame & 63) == 63)
        k64_printf("[62] frame %u %02d:%02d %s sea %s quads %u sea %u us cpu %u us rsp %u us\n", frame, hh, mm,
                   k64_wx_names[wx.type], sea_names[sea_state], sea.drawn_q, sea_us, cpu_us, rsp_us);
    }
    k64_pad_poll_end();
    u32 t2 = k64_count();
    // the previous list is done: the grid can be rewritten
    u32 ts = k64_count();
    k64_water_update(&sea, dt, view.eye, &viewproj, &sky, fog0, fog1);
    sea_us = K64_US(k64_count() - ts);
    scene_update(dt);
    build_glows();

    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(sky.fog[0], sky.fog[1], sky.fog[2], 255) * 0x10001u, true);
    draw(&viewproj, view.eye);
    cpu_us = K64_US(t1 - t0) + K64_US(k64_count() - t2);   // list N kicked, finished next frame
    prev_fb = fb;
  }
}
