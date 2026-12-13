// Demo 66 — full-screen RDP passes (k64/fx/screen.h) over a moving 2D scene:
//   0 off   1 vignette   2 scanlines   3 mosaic (block size breathes 2..16)
//   4 fade to black and back   5 red damage flash   6 vignette + scanlines + flash
// A cycles the modes (they also advance every 192 frames). Frame 1 self-test (CPU readback):
// mosaic blocks equal their centre pixel, a solid black tint and black scanlines clear what
// they cover and leave the rest, the vignette keeps the centre and darkens the corners; each
// pass's RDP time. Log `[66] ...`.
#include <k64/k64.h>
#include <k64/fx/screen.h>

#define W 320
#define H 240
#define NMODES 7

static u16 ref[W * H] K64_ALIGN(16);

static void scene(u32 frame) {
  k64_rdp_set_other_modes(K64_OM_1C_OPAQUE);
  k64_rdp_set_combine(K64_CC_PRIM);
  for (u32 i = 0; i < 8; i++) {                             // diagonal-ish colour bands
    u32 c = 0x204080FF + (i * 0x18100800u & 0xFFFFFF00u);
    k64_rdp_set_prim_color(c);
    k64_rdp_fill_rect(0, (int)(i * H / 8), W, (int)((i + 1) * H / 8));
  }
  static const u32 col[6] = { 0xFF4040FF, 0x40FF60FF, 0x4080FFFF, 0xFFE040FF, 0xFF60FFFF, 0xFFFFFFFF };
  for (u32 i = 0; i < 6; i++) {                             // bouncing squares
    float a = (float)frame * 0.03f + (float)i * 1.05f;
    int x = (int)(W / 2 + k64_cosf(a) * (110.f - (float)i * 8.f)) - 20;
    int y = (int)(H / 2 + k64_sinf(a * 1.3f) * 80.f) - 20;
    k64_rdp_set_prim_color(col[i]);
    k64_rdp_fill_rect(x, y, x + 40, y + 40);
    k64_rdp_set_prim_color(0x101010FF);
    k64_rdp_fill_rect(x + 14, y + 14, x + 26, y + 26);
  }
}

static u32 rdp_us_since(u32 pb0) {
  k64_rdp_wait_idle();
  return (((DPC_PIPEBUSY & 0xFFFFFF) - pb0) & 0xFFFFFF) * 2 / 125;   // 62.5 MHz GCLK
}

static u32 rgb_sum(u16 p) { return (p >> 11) + ((p >> 6) & 31) + ((p >> 1) & 31); }

// Draws the scene, keeps a CPU copy in ref, applies one pass (timed); returns the RDP us.
static u32 pass(u16 *fb, u32 which) {
  k64_rdp_clear(0, false);
  scene(0);
  k64_rdp_wait_idle();
  k64_dcache_invalidate(fb, W * H * 2);
  for (u32 i = 0; i < W * H; i++) ref[i] = fb[i];
  u32 pb0 = DPC_PIPEBUSY & 0xFFFFFF;
  switch (which) {
  case 0: k64_screen_mosaic(fb, W, H, 8); break;
  case 1: k64_screen_tint(W, H, 0x000000FF); break;
  case 2: k64_screen_scanlines(W, H, 0x000000FF); break;
  default: k64_screen_vignette(W, H, 0x000000FF); break;
  }
  u32 us = rdp_us_since(pb0);
  k64_dcache_invalidate(fb, W * H * 2);
  return us;
}

static bool self_test(u16 *fb) {
  bool ok = true;
  u32 bad = 0, us = pass(fb, 0);
  for (u32 y = 0; y < H; y++)
    for (u32 x = 0; x < W; x++) {
      u32 by = y / 8 * 8 + 4, bx = x / 8 * 8 + 4;
      bad += (fb[y * W + x] & 0xFFFE) != (ref[by * W + bx] & 0xFFFE);
    }
  k64_printf("[66] mosaic 8: %u pixels off, rdp %u us -> %s\n", bad, us, bad ? "FAIL" : "PASS");
  ok = ok && !bad;

  bad = 0; us = pass(fb, 1);
  for (u32 i = 0; i < W * H; i++) bad += (fb[i] & 0xFFFE) != 0;
  k64_printf("[66] tint black 255: %u pixels not black, rdp %u us -> %s\n", bad, us, bad ? "FAIL" : "PASS");
  ok = ok && !bad;

  bad = 0; us = pass(fb, 2);
  for (u32 y = 0; y < H; y++)
    for (u32 x = 0; x < W; x++)
      bad += (y & 1) ? (fb[y * W + x] & 0xFFFE) != 0 : fb[y * W + x] != ref[y * W + x];
  k64_printf("[66] scanlines: %u pixels wrong, rdp %u us -> %s\n", bad, us, bad ? "FAIL" : "PASS");
  ok = ok && !bad;

  us = pass(fb, 3);
  u32 c = (H / 2) * W + W / 2, k0 = 0, k1 = (H - 1) * W + W - 1;
  u32 cc = rgb_sum(fb[c]), rc = rgb_sum(ref[c]), corner = rgb_sum(fb[k0]) + rgb_sum(fb[k1]);
  u32 rcorner = rgb_sum(ref[k0]) + rgb_sum(ref[k1]);
  bool v = cc == rc && corner * 4 < rcorner;
  k64_printf("[66] vignette: centre %u/%u corners %u/%u, rdp %u us -> %s\n", cc, rc, corner, rcorner, us,
             v ? "PASS" : "FAIL");
  return ok && v;
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();

  static const char *const names[NMODES] = { "off", "vignette", "scanlines", "mosaic", "fade", "flash",
                                             "vignette+scanlines+flash" };
  u32 mode = 0, since = 0, fx_us = 0;
  bool tested = false, ok = true;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, NULL);
    if (frame == 1 && !tested) { ok = self_test(fb->pixels); tested = true; }
    k64_rdp_clear(0, false);
    scene(frame);
    u32 tri = since & 127, ramp = tri < 64 ? tri * 4 : (127 - tri) * 4;   // 0..252..0
    u32 flash = since % 48 < 24 ? 200 - since % 48 * 8 : 0;
    k64_rdp_wait_idle();
    u32 pb0 = DPC_PIPEBUSY & 0xFFFFFF;
    switch (mode) {
    case 1: k64_screen_vignette(W, H, 0x000000D0); break;
    case 2: k64_screen_scanlines(W, H, 0x00000070); break;
    case 3: {
      u32 n = 2 + (ramp * 14) / 252;
      k64_screen_mosaic(fb->pixels, W, H, n);
      break;
    }
    case 4: k64_screen_tint(W, H, ramp); break;
    case 5: k64_screen_tint(W, H, 0xFF200000 | flash); break;
    case 6:
      k64_screen_vignette(W, H, 0x000000C0);
      k64_screen_scanlines(W, H, 0x00000060);
      k64_screen_tint(W, H, 0xFF200000 | flash / 2);
      break;
    default: break;
    }
    u32 us = rdp_us_since(pb0);
    if ((frame & 15) == 0) fx_us = us;
    if ((frame & 127) == 64) k64_printf("[66] %s rdp %u us\n", names[mode], us);

    k64_text_printf(8, 8, 0xFFFFFFFF, "66 screen  %s%s", names[mode], ok ? "" : "  SELF-TEST FAIL");
    k64_text_printf(8, 208, 0xFFE040FF, "pass rdp %u us", fx_us);
    k64_text_printf(8, 220, 0x90B0FFFF, "A next mode");
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    k64_display_show(fb);

    since++;
    if ((k64_pads[0].pressed & K64_PAD_A) || since == 192) { mode = (mode + 1) % NMODES; since = 0; }
  }
}
