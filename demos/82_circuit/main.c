// Demo 82 — a world in sectors with baked visibility (k64/world.h), big textures cut in tiles at
// full resolution (`+split`, a 512x512 ground map) and a menu + HUD (k64/ui.h). All assets are
// procedural (make_world.py): an original three-lobed circuit around a central massif.
//
// The camera drives itself. START shows or hides the menu; D-pad or stick edit it.
// Self-test at start-up: from points around the lap, the frame drawn with the PVS against the
// frame drawn with frustum culling only must be the same image while drawing fewer sectors.
#include <k64/k64.h>
#include <k64/font.h>
#include <k64/ui.h>
#include <k64/world.h>

extern u8 circuit[], circuit_end[], lato12[], t_panel[], t_needle[];   // circuit: ROM-resident

// Same curve as make_world.py: r(th) = R (1 + LOBE cos 3 th).
#define R 200.f
#define LOBE 0.25f
#define TESTS 24

static u64 list_buf[32768] K64_ALIGN(16);
static k64_viewport_t vp;
static k64_world_t world;
static void *zbuf;
static u16 snap[320 * 240];

static k64_vec3_t path(float th, float y) {
  float r = R * (1.f + LOBE * k64_cosf(3.f * th));
  return (k64_vec3_t){ r * k64_cosf(th), y, r * k64_sinf(th) };
}

static void draw_world(const k64_surface_t *fb, float th, bool pvs, u32 sky) {
  k64_mat4_t proj, view, viewproj;
  k64_vec3_t eye = path(th, 2.f);
  k64_mat4_perspective(&proj, 1.05f, 320.f / 240.f, 1.f, 900.f);
  k64_mat4_lookat(&view, eye, path(th + 0.05f, 1.5f), (k64_vec3_t){ 0.f, 1.f, 0.f });
  k64_mat4_mul(&viewproj, &proj, &view);
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
  k64_rdp_clear(sky * 0x10001u, true);
  world.use_pvs = pvs;
  k64_world_view(&world, &viewproj, eye);
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  k64_world_draw(&world, &l);
  k64_kgfx_end(&l);
  k64_kgfx_run(&l);
}

static u32 finish_3d(void) {
  u32 st = k64_kgfx_wait();
  k64_ui_begin();
  return st;
}

static void self_test(const k64_surface_t *fb, u32 sky) {
  u32 fails = 0, worst = 0, total = 0, pvs_sum = 0, vis_on = 0, vis_off = 0;
  for (u32 k = 0; k < TESTS; k++) {
    float th = 2.f * K64_PI * k / TESTS;
    draw_world(fb, th, true, sky);
    if (finish_3d()) fails++;
    k64_rdp_wait_idle();
    const volatile u16 *px = K64_KSEG1(fb->pixels);
    for (u32 i = 0; i < 320 * 240; i++) snap[i] = px[i];
    pvs_sum += world.npvs;
    vis_on += world.nvisible;
    draw_world(fb, th, false, sky);
    if (finish_3d()) fails++;
    k64_rdp_wait_idle();
    vis_off += world.nvisible;
    u32 diff = 0;
    for (u32 i = 0; i < 320 * 240; i++) diff += px[i] != snap[i];
    total += diff;
    if (diff > worst) worst = diff;
  }
  k64_printf("[82_circuit] pvs %u.%u of %u sectors; on screen %u with PVS, %u without; "
             "image differs by %u px at worst, %u px average\n",
             pvs_sum / TESTS, (pvs_sum * 10 / TESTS) % 10, world.hdr->nsectors, vis_on / TESTS, vis_off / TESTS, worst, total / TESTS);
  if (worst * 100 > 320 * 240) fails++;       // over 1% of the screen: the PVS hid something real
  if (vis_on >= vis_off) fails++;
  k64_printf("[82_circuit] self-test %s (%u failures)\n", fails ? "FAIL" : "PASS", fails);
}

static int opt_pvs = 1, opt_speed = 50, opt_sky = 0;
static const char *const skies[] = { "Day", "Dusk" };
static const u16 sky_col[2][3] = { { 120, 170, 225 }, { 220, 130, 90 } };
enum { ITEM_RESTART = 3, ITEM_CLOSE = 4 };
static const k64_ui_item_t items[] = {
  { "Baked visibility", K64_UI_TOGGLE, &opt_pvs, 0, 0, 0, 0 },
  { "Speed", K64_UI_INT, &opt_speed, 0, 0, 100, 5 },
  { "Sky", K64_UI_CHOICE, &opt_sky, skies, 0, 2, 0 },
  { "Restart lap", K64_UI_ACTION, 0, 0, 0, 0, 0 },
  { "Close", K64_UI_ACTION, 0, 0, 0, 0, 0 },
};

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  zbuf = k64_mem_alloc(K64_ZONE_Z, 320 * 240 * 2, 64);
  k64_viewport_set(&vp, 320, 240);
  u32 world_size = (u32)(circuit_end - circuit + 1) & ~1u;
  void *blob = k64_memalign(16, world_size);
  if (!blob) k64_panic("82: no memory for the world");
  k64_pi_read(blob, (u32)(uintptr_t)circuit, world_size);
  if (!k64_world_load(&world, blob)) k64_panic("82: bad world");
  if (K64_WORLD_LIST_WORDS(&world) + 32 > K64_ARRAY_LEN(list_buf)) k64_panic("82: list too small");
  k64_font_t font;
  k64_tex_t panel, needle;
  if (!k64_font_from_blob(&font, lato12)) k64_panic("82: bad font");
  k64_tex_from_blob(&panel, t_panel);
  k64_tex_from_blob(&needle, t_needle);
  k64_font_set_shadow(1, 1, 0x000000C0);

  self_test(k64_display_acquire(), k64_rgba16(120, 170, 225, 255));

  k64_ui_menu_t menu;
  k64_ui_menu_init(&menu, items, K64_ARRAY_LEN(items), 0);
  bool menu_open = true, touched = false;
  float th = 0.f, speed = 0.f;
  u32 laps = 0, rsp_us = 0;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll();
    const k64_pad_t *pad = &k64_pads[0];
    if (pad->held) touched = true;
    if (!touched && frame == 120) menu_open = false;     // nobody at the pad: show the track
    if (pad->pressed & K64_PAD_START) menu_open = !menu_open;
    else if (menu_open) {
      int r = k64_ui_menu_update(&menu, pad);
      if (r == ITEM_RESTART) { th = 0.f; laps = 0; }
      if (r == ITEM_CLOSE || r == K64_UI_BACK) menu_open = false;
    }
    speed += (opt_speed - speed) * 0.05f;
    th += speed * 0.00008f;
    if (th > 2.f * K64_PI) { th -= 2.f * K64_PI; laps++; }

    const k64_surface_t *fb = k64_display_acquire();
    const u16 *sc = sky_col[opt_sky];
    u32 t0 = k64_count();
    draw_world(fb, th, opt_pvs != 0, k64_rgba16(sc[0], sc[1], sc[2], 255));
    u32 st = finish_3d();
    rsp_us = K64_US(k64_count() - t0);
    if (st) k64_printf("[82_circuit] kgfx status %x\n", st);

    k64_ui_bar(8, 8, 96, 6, world.nvisible, world.hdr->nsectors, 0x60D060FF, 0x20302080);
    k64_font_printf(&font, 8, 16, 0xFFFFFFFF, "sectors %u / %u  loads %u", world.nvisible, world.hdr->nsectors, world.nloads);
    k64_font_printf(&font, 8, 30, 0xFFE040FF, "3d %u.%u ms", rsp_us / 1000, rsp_us / 100 % 10);
    k64_ui_number(&font, 312, 8, 0xFFFFFFFF, (int)laps);

    k64_2d_mode_blend(255);
    k64_ui_panel9(&panel, 4, 244, 168, 68, 64);
    k64_blit_t nd = k64_blit_init(278.f, 214.f);
    nd.oy = 2.f;
    nd.flags = K64_BLIT_FILTER;
    k64_2d_mode_blend(255);
    k64_ui_needle(&needle, &nd, speed, 100.f, K64_PI * 0.9f, K64_PI * 2.1f);
    k64_ui_number(&font, 296, 216, 0xFFFFFFFF, (int)(speed * 3.f));

    if (menu_open) k64_ui_menu_draw(&menu, &font, 56, 60, 208);
    k64_rdp_wait_idle();
    k64_display_show(fb);
    if ((frame & 63) == 63)
      k64_printf("[82_circuit] f%u sector %u pvs %u on-screen %u draws %u loads %u 3d %u us\n", frame, world.sector,
                 world.npvs, world.nvisible, world.ndrawn, world.nloads, rsp_us);
  }
}
