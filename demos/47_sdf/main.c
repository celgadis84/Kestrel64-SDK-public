// Demo 47 — 2D signed-distance-field fonts and shapes (k64/sdf.h, docs/SDF.md).
// One 16-texel Lato atlas (and a 4-shape atlas) is scaled 0.5x..8x with the RDP's bilinear filter
// and cut by the combiner: the edge stays sharp at any zoom, and outline / shadow / glow are
// other thresholds of the same texels. Next to it, the same font baked as a plain antialiased
// bitmap (--coverage), scaled the same way.
//   LEFT/RIGHT page (text zoom / shapes / sizes)     A outline   B shadow   C-left glow
//   C-right mode (auto / hard / smooth / sharp)      START cpu / rsp quads
//   Z pause the zoom, U/D zoom while paused   R spin (style.angle: two triangles per glyph)
// At start it checks: atlas sanity, CPU and RSP framebuffers equal (turned: within 0.5 % of
// the pixels, float CPU setup vs fixed-point RSP), circle area and centre at three scales,
// upright and turned; then it prints a cost table (one line per effect and scale) to the log.
#include <k64/k64.h>

#define W 320
#define H 240
#define BG16 (k64_rgba16(16, 20, 40, 1) * 0x10001u)

extern const u8 sdf_lato[], sdf_lato_bmp[], sdf_shapes[];
static k64_sdf_font_t lato, bmp, shapes;

typedef struct { bool outline, shadow, glow, rsp, pause, spin; u8 mode, page; float angle; } ui_t;

static k64_sdf_style_t style_sdf(const ui_t *u, float k, bool shape) {
  float sp = shape ? 4.f : 2.f;                       // the atlas' spread
  k64_sdf_style_t s = k64_sdf_style(0xFFE070FF);
  if (u->outline) { s.outline = 0x2040C0FF; s.outline_w = sp * 0.45f; }
  if (u->shadow) { s.shadow = 0x000000A0; s.shadow_dx = s.shadow_dy = (s8)(1.f + k * 0.6f); }
  if (u->glow) { s.glow = 0x40C0FFC0; s.glow_r = sp * 0.9f; }
  s.mode = u->mode; s.rsp = u->rsp; s.angle = u->angle;
  return s;
}
static k64_sdf_style_t style_bmp(const ui_t *u, float k) {
  k64_sdf_style_t s = k64_sdf_style(0xFFE070FF);
  if (u->shadow) { s.shadow = 0x000000A0; s.shadow_dx = s.shadow_dy = (s8)(1.f + k * 0.6f); }
  s.rsp = u->rsp; s.angle = u->angle;
  return s;
}

// 2^x for x in 0..4 (polynomial of the fraction, then the integer part as a shift).
static float exp2_0_4(float x) {
  int n = (int)x;
  float f = x - (float)n;
  float p = 1.f + f * (0.6931472f + f * (0.2402265f + f * (0.0555041f + f * (0.0096181f + f * 0.0013333f))));
  return p * (float)(1 << n);
}

static const float sizes[] = { 0.5f, 0.75f, 1.f, 1.5f, 2.f, 3.f };

static void scene(const ui_t *u, float z, u32 page) {
  if (page == 0) {
    k64_sdf_style_t a = style_sdf(u, z, false), b = style_bmp(u, z);
    k64_sdf_text(&lato, 4, 24, z, "Rg", &a);
    k64_sdf_text(&bmp, 164, 24, z, "Rg", &b);
  } else if (page == 1) {
    k64_sdf_style_t a = style_sdf(u, z, true);
    k64_sdf_shape(&shapes, (u32)(z * 1000.f) % 4, 160.f, 120.f, z, &a);
  } else {
    float y = 14.f;
    for (u32 i = 0; i < K64_ARRAY_LEN(sizes); i++) {
      k64_sdf_style_t a = style_sdf(u, sizes[i], false), b = style_bmp(u, sizes[i]);
      k64_sdf_text(&lato, 4, y, sizes[i], "Fox 9", &a);
      k64_sdf_text(&bmp, 170, y, sizes[i], "Fox 9", &b);
      y += lato.line_height * sizes[i] + 1.f;
    }
  }
}

// ---- cost and checks ---------------------------------------------------------------------
typedef struct { u32 cpu_us, rsp_us, rdp_us; } cost_t;

static cost_t timed(const ui_t *u, float z, u32 page) {
  cost_t c;
  k64_rdp_wait_idle();
  u32 pb0 = DPC_PIPEBUSY & 0xFFFFFF;
  k64_sdf_stats_reset();
  u32 t0 = k64_count();
  scene(u, z, page);
  u32 t1 = k64_count();
  k64_rdp_wait_idle();
  c.rdp_us = (((DPC_PIPEBUSY & 0xFFFFFF) - pb0) & 0xFFFFFF) * 2 / 125;     // 62.5 MHz GCLK
  c.rsp_us = K64_US(k64_sdf_stats.rsp_ticks);
  c.cpu_us = K64_US(t1 - t0) - c.rsp_us;
  return c;
}

static u16 ref[W * H] K64_ALIGN(16);

static u32 fb_sum(const k64_surface_t *fb) {
  k64_dcache_invalidate(fb->pixels, fb->stride * fb->height);
  const u32 *p = fb->pixels;
  u32 h = 2166136261u;
  for (u32 i = 0; i < fb->stride * fb->height / 4; i++) h = (h ^ p[i]) * 16777619u;
  return h;
}

// Lit pixels (non-zero) of the framebuffer and the centre of their bounding box, x2.
static u32 lit(const k64_surface_t *fb, int *cx2, int *cy2) {
  k64_dcache_invalidate(fb->pixels, fb->stride * fb->height);
  const u16 *p = fb->pixels;
  u32 n = 0;
  int x0 = W, x1 = -1, y0 = H, y1 = -1;
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++)
      if (p[y * (fb->stride / 2) + x]) {
        n++;
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
        if (y < y0) y0 = y;
        if (y > y1) y1 = y;
      }
  *cx2 = x0 + x1 + 1; *cy2 = y0 + y1 + 1;
  return n;
}

static bool check_all(const k64_surface_t *fb) {
  bool ok = true;
  // 1. atlases
  bool atlas = lato.nglyphs >= 95 && lato.spread16 == 32 && lato.bits == 8 && !lato.coverage &&
               bmp.coverage && shapes.nglyphs == 4 && shapes.glyphs[0].w == 32 &&
               lato.glyphs[k64_sdf_glyph(&lato, 'A')].w > 0 && lato.size == 14;
  k64_printf("[47] atlases: lato %u glyphs %u sheets, shapes %u, bitmap %u: %s\n", lato.nglyphs, lato.nsheets,
             shapes.nglyphs, bmp.nglyphs, atlas ? "PASS" : "FAIL");
  ok &= atlas;
  // 2. CPU and RSP quads give the same picture, with every effect on
  ui_t u = { .outline = true, .shadow = true, .glow = true, .mode = K64_SDF_AUTO };
  static const float zs[] = { 1.3f, 5.f };
  for (u32 i = 0; i < 2; i++) {
    u32 sum[2];
    for (u32 r = 0; r < 2; r++) {
      u.rsp = r;
      k64_rdp_clear(BG16, false);
      scene(&u, zs[i], 0);
      scene(&u, zs[i] * 0.5f, 2);
      k64_rdp_wait_idle();
      sum[r] = fb_sum(fb);
    }
    bool same = sum[0] == sum[1];
    k64_printf("[47] zoom %.1f: framebuffer CPU %08x RSP %08x: %s\n", (double)zs[i], sum[0], sum[1], same ? "PASS" : "FAIL");
    ok &= same;
  }
  // 2b. turned: CPU (float setup) and RSP (fixed point) differ only on a few edge pixels
  u.angle = 0.6f;
  for (u32 i = 0; i < 2; i++) {
    u32 diff = 0;
    for (u32 r = 0; r < 2; r++) {
      u.rsp = r;
      k64_rdp_clear(BG16, false);
      scene(&u, zs[i], 0);
      k64_rdp_wait_idle();
      k64_dcache_invalidate(fb->pixels, fb->stride * fb->height);
      const u16 *p = fb->pixels;
      for (u32 y = 0; y < H; y++)
        for (u32 x = 0; x < W; x++) {
          u16 v = p[y * (fb->stride / 2) + x];
          if (!r) ref[y * W + x] = v; else diff += v != ref[y * W + x];
        }
    }
    bool same = diff * 200 < W * H;
    k64_printf("[47] zoom %.1f turned: %u pixels differ CPU / RSP: %s\n", (double)zs[i], diff, same ? "PASS" : "FAIL");
    ok &= same;
  }
  // 3. the circle (radius 11 texels in the shapes atlas) at scale k covers pi (11 k)^2 pixels,
  //    centred on the requested point (HARD mode: exact edge, no blending); also turned
  static const float ks[] = { 1.f, 4.f, 8.f, 4.f, 8.f };
  for (u32 i = 0; i < 5; i++) {
    float k = ks[i];
    ui_t h = { .mode = K64_SDF_HARD, .angle = i >= 3 ? 0.6f : 0.f, .rsp = i == 4 };
    k64_sdf_style_t st = style_sdf(&h, k, true);
    k64_rdp_clear(0, false);
    k64_rdp_wait_idle();
    k64_sdf_shape(&shapes, 0, 160.f, 120.f, k, &st);
    k64_rdp_wait_idle();
    int cx2, cy2;
    u32 n = lit(fb, &cx2, &cy2);
    float want = 3.14159265f * 11.f * 11.f * k * k;
    float err = ((float)n - want) / want * 100.f;
    bool good = err > -2.5f && err < 2.5f && cx2 >= 2 * 160 - 2 && cx2 <= 2 * 160 + 2 && cy2 >= 2 * 120 - 2 && cy2 <= 2 * 120 + 2;
    k64_printf("[47] circle x%.0f%s: %u px (ideal %u, %.1f%%), centre %.1f,%.1f: %s\n", (double)k,
               i == 3 ? " turned" : i == 4 ? " turned rsp" : "", n, (u32)want,
               (double)err, (double)cx2 / 2.0, (double)cy2 / 2.0, good ? "PASS" : "FAIL");
    ok &= good;
  }
  return ok;
}

// One line per effect combination: CPU path time, RSP path time (CPU issue + RSP task), RDP busy.
static void bench(const k64_surface_t *fb, const char *name, const ui_t *u, float k, bool bitmap) {
  cost_t c[2];
  k64_sdf_stats_t st[2];
  for (u32 r = 0; r < 2; r++) {
    ui_t v = *u;
    v.rsp = r;
    k64_rdp_clear(BG16, false);
    k64_rdp_wait_idle();
    k64_sdf_stats_reset();
    u32 pb0 = DPC_PIPEBUSY & 0xFFFFFF;
    u32 t0 = k64_count();
    k64_sdf_style_t s = bitmap ? style_bmp(&v, k) : style_sdf(&v, k, false);
    k64_sdf_text(bitmap ? &bmp : &lato, 4, 20, k, "Rg", &s);
    u32 t1 = k64_count();
    k64_rdp_wait_idle();
    c[r].rdp_us = (((DPC_PIPEBUSY & 0xFFFFFF) - pb0) & 0xFFFFFF) * 2 / 125;
    c[r].rsp_us = K64_US(k64_sdf_stats.rsp_ticks);
    c[r].cpu_us = K64_US(t1 - t0) - c[r].rsp_us;
    st[r] = k64_sdf_stats;
  }
  u32 px = st[0].pixels;
  u32 cyc = c[0].rdp_us * 625 / 10;                      // GCLK cycles busy
  k64_printf("[47] bench k=%.1f %-9s px %5u quads %3u batches %2u loads %u | cpu %4u us | rsp: cpu %4u rsp %4u | rdp %4u us = %u.%02u cyc/px\n",
             (double)k, name, px, st[0].quads, st[0].batches, st[0].loads, c[0].cpu_us, c[1].cpu_us, c[1].rsp_us,
             c[0].rdp_us, px ? cyc / px : 0, px ? cyc * 100 / px % 100 : 0);
  (void)fb;
}

static void bench_all(const k64_surface_t *fb) {
  static const float ks[] = { 1.f, 4.f };
  for (u32 i = 0; i < 2; i++) {
    float k = ks[i];
    ui_t u = { 0 };
    u.mode = K64_SDF_HARD;   bench(fb, "hard", &u, k, false);
    u.mode = K64_SDF_SMOOTH; bench(fb, "smooth", &u, k, false);
    u.mode = K64_SDF_SHARP;  bench(fb, "sharp", &u, k, false);
    u.mode = K64_SDF_HARD;   u.outline = true;  bench(fb, "+outline", &u, k, false);
    u.outline = false;       u.shadow = true;   bench(fb, "+shadow", &u, k, false);
    u.shadow = false;        u.glow = true;     bench(fb, "+glow", &u, k, false);
    u.outline = u.shadow = true;                bench(fb, "all", &u, k, false);
    u = (ui_t){ 0 };                            bench(fb, "bitmap", &u, k, true);
  }
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  bool loaded = k64_sdf_font_from_blob(&lato, sdf_lato) && k64_sdf_font_from_blob(&bmp, sdf_lato_bmp) &&
                k64_sdf_font_from_blob(&shapes, sdf_shapes);
  if (!loaded) k64_panic("47: bad .k64s blob");

  ui_t ui = { .mode = K64_SDF_AUTO, .outline = true, .shadow = true };
  cost_t cost = { 0, 0, 0 };
  u32 avg_cpu = 0, avg_rsp = 0, avg_rdp = 0;
  float phase = 0.f;
  bool verdict = false;
  static const char *const modes[] = { "auto", "hard", "smooth", "sharp" };
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, NULL);
    if (frame == 2 && !verdict) {
      bool ok = check_all(fb);
      bench_all(fb);
      k64_printf("[47] self-check: %s\n", ok ? "PASS" : "FAIL");
      verdict = true;
    }
    k64_rdp_clear(BG16, false);
    // zoom 0.5 .. 8 on a log scale, one cycle in about 10 s
    float z = 0.5f * exp2_0_4(4.f * (0.5f - 0.5f * k64_cosf(phase)));
    cost = timed(&ui, z, ui.page);
    if ((frame & 15) == 0) { avg_cpu = cost.cpu_us; avg_rsp = cost.rsp_us; avg_rdp = cost.rdp_us; }

    k64_text_printf(8, 4, 0xFFFFFFFF, "47 sdf  %s  zoom %.2fx  mode %s", ui.rsp ? "RSP" : "CPU", (double)z, modes[ui.mode]);
    if (ui.page == 0) { k64_text_printf(8, 14, 0x90B0FFFF, "SDF"); k64_text_printf(168, 14, 0x90B0FFFF, "bitmap"); }
    k64_text_printf(8, 196, 0xFFE040FF, "cpu %u  rsp %u  rdp %u us   passes %u quads %u", avg_cpu, avg_rsp, avg_rdp,
                    k64_sdf_stats.batches, k64_sdf_stats.quads);
    k64_text_printf(8, 208, 0x90B0FFFF, "A outl %c  B shad %c  C< glow %c", ui.outline ? '*' : '-', ui.shadow ? '*' : '-', ui.glow ? '*' : '-');
    k64_text_printf(8, 220, 0x90B0FFFF, "<> page  C> mode  START cpu/rsp  Z pause");
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    k64_display_show(fb);

    u16 p = k64_pads[0].pressed;
    if (p & K64_PAD_A) ui.outline = !ui.outline;
    if (p & K64_PAD_B) ui.shadow = !ui.shadow;
    if (p & K64_PAD_CLEFT) ui.glow = !ui.glow;
    if (p & K64_PAD_CRIGHT) ui.mode = (ui.mode + 1) & 3;
    if (p & K64_PAD_START) ui.rsp = !ui.rsp;
    if (p & K64_PAD_Z) ui.pause = !ui.pause;
    if (p & K64_PAD_R) ui.spin = !ui.spin;
    if (ui.spin) ui.angle += 0.01f;
    if (p & K64_PAD_RIGHT) ui.page = (ui.page + 1) % 3;
    if (p & K64_PAD_LEFT) ui.page = (ui.page + 2) % 3;
    if (!ui.pause) phase += 0.02f;
    else {
      u16 h = k64_pads[0].held;
      if (h & K64_PAD_UP) phase += 0.03f;
      if (h & K64_PAD_DOWN) phase -= 0.03f;
    }
  }
}
