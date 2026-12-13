// Demo 96 — wide raster layers. A CI8 layer wider than 1024 texels cannot be one image for the
// RDP (texture image / tile width fields: 10 bits, texture coordinates s10.5), so the baker cuts
// it in vertical strips (`k64bake.py tex --format ci8 --strips W`) and k64_raster_layer_wide
// draws each line's span as one record per strip. This test scrolls a 2048 x 64 layer (4 strips
// of 512) and a 1600 x 64 one (its lines wrap vertically) (1024 + 576, the second not a power of two) across the strip
// boundaries and the wrap, with per-line offsets, and compares every pixel of the frame with the
// strip data (a CPU reference through the palette). Prints PASS / FAIL, then keeps scrolling.
#include <k64/k64.h>
#include <k64/raster.h>

#define W 320
#define H 240

extern u8 t_w2048[], t_w1600[];

static k64_raster_wide_t wide[2];
static k64_raster_t rs;
static k64_k2d_blit_t recs[512] K64_ALIGN(16);
static u64 rlist[16384] K64_ALIGN(16);
static k64_raster_line_t ln[H];

// Texel (x, y) of a wide layer through its palette (RGBA5551), x, y already wrapped.
static u16 ref_px(const k64_raster_wide_t *s, int x, int y) {
  const k64_raster_src_t *st = &s->strip[x / s->strip_w];
  return st->tlut[0][st->texels[y * st->pitch + x % s->strip_w]];
}

static void draw(const k64_raster_wide_t *s, const k64_surface_t *fb) {
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, NULL);
  k64_raster_begin(&rs);
  k64_raster_layer_wide(&rs, s, ln, 0, H, 255);
  k64_raster_flush(&rs);
  k64_rdp_wait_idle();
}

// Compares the frame with the reference; returns the wrong pixels.
static u32 check(const k64_raster_wide_t *s, const k64_surface_t *fb) {
  k64_dcache_invalidate(fb->pixels, W * H * 2);
  const u16 *p = fb->pixels;
  u32 bad = 0;
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      int sx = ((ln[y].sx + x) % s->w + s->w) % s->w, sy = ((ln[y].sy % s->h) + s->h) % s->h;
      if (p[y * W + x] != ref_px(s, sx, sy)) bad++;
    }
  return bad;
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  if (!k64_raster_wide_blob(&wide[0], t_w2048) || !k64_raster_wide_blob(&wide[1], t_w1600))
    k64_panic("96: bad .k64st");
  k64_raster_init(&rs, recs, 512, rlist, 16384, 0, 0, W, H);
  k64_printf("[96] 2048: %u strips of %u, 1600: %u strips of %u\n", wide[0].n, wide[0].strip_w,
             wide[1].n, wide[1].strip_w);

  // Scroll positions: left edge on each side of a boundary, boundary mid-view, wrap point.
  static const int sxs[] = { 0, 100, 352, 500, 700, 1000, 1024 - 160, 1024, 1300, 1500, 1700, 2000, 2047, 1590, 1599 };
  u32 bad_total = 0, cases = 0;
  for (u32 li = 0; li < 2; li++) {
    for (u32 i = 0; i < sizeof sxs / sizeof sxs[0]; i++) {
      for (u32 mode = 0; mode < 2; mode++) {
        k64_raster_lines_set(ln, H, sxs[i], (int)(i * 7));
        if (mode) k64_raster_wave_x(ln, H, 40.f, 60.f, 0.1f * (float)i);   // each line its own offset
        const k64_surface_t *fb = k64_display_acquire();
        draw(&wide[li], fb);
        u32 bad = check(&wide[li], fb);
        k64_display_show(fb);
        cases++;
        bad_total += bad;
        if (bad) k64_printf("[96] layer %u sx %d mode %u: %u bad pixels\n", li, sxs[i], mode, bad);
      }
    }
  }
  k64_printf("[96] %u cases, %u bad pixels -> %s\n", cases, bad_total, bad_total ? "FAIL" : "PASS");

  for (u32 f = 0;; f++) {                  // keep scrolling the 2048 layer (screenshots)
    k64_raster_lines_set(ln, H, (int)(f * 3), 0);
    const k64_surface_t *fb = k64_display_acquire();
    draw(&wide[0], fb);
    k64_display_show(fb);
  }
}
