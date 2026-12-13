// Demo 60 — procedural assets: textured world built at load time with k64/geo.h, drawn with
// per-material RDP blocks (k64/mat.h) in one kgfx list, under a sky dome with distance fog.
//
// Textures come from tools/k64texgen.py (own, deterministic; assets/*.png): road with a dashed
// centre line, asphalt, pavement slabs, grass, brick, window facade, glass curtain wall, clay roof
// tiles, flat roof gravel, concrete, leaves (alpha cut-out), tyre tread and wheel hub. A crossing
// of two roads splits the ground in four blocks: brick houses with gable roofs, apartment blocks,
// a glass tower on a plaza and a park with trees; kerbs, lamp posts. Three cars (k64_geo_hull
// side profile + cylinder wheels with hub discs) drive the roads. The world is the shared demo
// city (demos/common/city.c); the sky is the fx kit's (k64/fx/sky.h) at 15:00. The camera orbits
// the crossing (stick: turn / zoom; hands off = auto).
//
// Self-test: every geo fits its buffer, the sky at the top of the first frame is blue, the road
// in front of the camera is not the fog colour.
#include <k64/k64.h>
#include <k64/camera.h>
#include <k64/rdpmode.h>
#include <k64/fx.h>
#include "../common/city.h"

#define W      320
#define H      240
#define UNIT   CITY_UNIT
#define FOG0   80                          // fog ramp, metres from the eye
#define FOG1   195

static k64_sky_t sky;
static k64_mtxfx_t mtx_sky K64_ALIGN(16);
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[8192] K64_ALIGN(16);

#define V(x, y, z) ((k64_vec3_t){ x, y, z })

static void draw(const k64_mat4_t *viewproj, const k64_view_t *view) {
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  k64_mat4_t m;
  // sky first, around the eye, no depth, no fog
  city_place_mtx(&m, viewproj, V(view->eye.x, 0, view->eye.z), 0.f);
  k64_mtx_to_fixed(&mtx_sky, &m);
  k64_kgfx_mtx(&l, &mtx_sky);
  k64_sky_draw(&l, &sky);
  city_draw(&l, viewproj, FOG0, FOG1);
  k64_kgfx_end(&l);
  k64_dcache_writeback(&mtx_sky, sizeof mtx_sky);
  k64_kgfx_run(&l);
}

// ---- self-test -----------------------------------------------------------------------------------
static u32 fails, checks;

static void pix(const k64_surface_t *fb, int x, int y, int *r, int *g, int *b) {
  u16 v = ((const u16 *)fb->pixels)[y * fb->width + x];
  *r = ((v >> 11) & 31) * 8; *g = ((v >> 6) & 31) * 8; *b = ((v >> 1) & 31) * 8;
}

static void check_frame(const k64_surface_t *fb) {
  int r, g, b, blue = 0;
  for (int x = 0; x < W; x += 8) {                     // some of the top row is blue sky
    pix(fb, x, 4, &r, &g, &b);
    if (b > r + 16 && b > 140) blue++;
  }
  checks++;
  if (blue < 4) { fails++; k64_printf("[60] FAIL sky top: %d blue samples\n", blue); }
  pix(fb, W / 2, H - 20, &r, &g, &b);
  int dr = r - sky.fog[0], dg = g - sky.fog[1], db = b - sky.fog[2];
  checks++;
  if (dr * dr + dg * dg + db * db < 40 * 40) { fails++; k64_printf("[60] FAIL ground is fog %d,%d,%d\n", r, g, b); }
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);
  k64_viewport_set(&vp, W, H);
  k64_dcache_writeback(&vp, sizeof vp);

  city_init(3, "60");
  city_finish();
  fails += city_fails; checks += city_checks;
  k64_sky_init(&sky, UNIT, 100.f, 0);
  k64_sky_update(&sky, 15.f, 0);                        // mid afternoon: slanted sun on the walls
  k64_kgfx_light_t sun[2] = {
    { sky.key_dir, sky.key[0], sky.key[1], sky.key[2] },
    { sky.fill_dir, sky.fill[0], sky.fill[1], sky.fill[2] },
  };
  city_set_lights(sun, 2, sky.amb[0], sky.amb[1], sky.amb[2]);
  k64_rdp_set_fog_color(k64_sky_fog_rgba(&sky));

  const float dt = 1.f / 30;
  float orbit = 0.7f, dist = 48.f;
  u32 cpu_us = 0, rsp_us = 0;
  k64_view_t view = { 0 };
  const k64_surface_t *prev_fb = 0;   // frame in flight on the RSP / RDP
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_pad_t *pad = &k64_pads[0];
    u32 t0 = k64_count();
    float sx = (float)pad->x / 80.f, sy = (float)pad->y / 80.f;
    orbit += (sx * sx + sy * sy > 0.01f) ? sx * 2.f * dt : 0.12f * dt;
    dist -= sy * 30.f * dt;
    if (dist < 15.f) dist = 15.f;
    if (dist > 90.f) dist = 90.f;
    city_update(dt);

    view.eye = V(dist * k64_cosf(orbit), 6.f + dist * 0.28f, dist * k64_sinf(orbit));
    view.at = V(0, 5.f, 0);
    view.up = V(0, 1, 0);
    view.fov = 60.f * K64_PI / 180.f;
    k64_mat4_t proj, vmx, viewproj;
    k64_mat4_perspective(&proj, view.fov, (float)W / H, 0.5f, 200.f);
    k64_view_matrix(&view, &vmx);
    k64_mat4_mul(&viewproj, &proj, &vmx);

    // pipelined: the update above ran while the RSP / RDP drew the previous frame; finish it
    u32 t1 = k64_count();
    if (prev_fb) {
      u32 st = k64_kgfx_wait();
      rsp_us = K64_US(k64_count() - t1);   // RSP / RDP time not hidden
      k64_tex_tmem_forget();
      k64_rmode_forget();                                  // material blocks changed the RDP modes
      if (st) k64_printf("[60] kgfx status %x\n", st);
      if (frame == 1) {
        k64_rdp_wait_idle();
        k64_dcache_invalidate(prev_fb->pixels, prev_fb->stride * prev_fb->height);
        check_frame(prev_fb);
        k64_printf("[60] self-test %s (%u failures / %u checks)\n", fails ? "FAIL" : "PASS", fails, checks);
      }
      k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  60 assets  %s", fails ? "FAIL" : "PASS");
      k64_text_printf(8, 220, 0xFFE040FF, "quads %4u  cpu %5u us  rsp %5u us", city_drawn_q, cpu_us, rsp_us);
      k64_rdp_wait_idle();
      k64_display_show(prev_fb);
      if ((frame & 63) == 63)
        k64_printf("[60] frame %u quads %u cpu %u us rsp %u us\n", frame, city_drawn_q, cpu_us, rsp_us);
    }
    k64_pad_poll_end();
    u32 t2 = k64_count();
    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(sky.fog[0], sky.fog[1], sky.fog[2], 255) * 0x10001u, true);
    draw(&viewproj, &view);
    cpu_us = K64_US(t1 - t0) + K64_US(k64_count() - t2);   // list N kicked, finished next frame
    prev_fb = fb;
  }
}
