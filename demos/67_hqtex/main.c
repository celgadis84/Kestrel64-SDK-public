// Demo 67 — high-resolution textures on a 4 KB TMEM, shown as an equation (docs/TEXTURE-HQ.md).
//
// Each page is one HQ mode: the two parts the RDP recombines, the result, and the source:
//
//   [ part 1 ]  op  [ part 2 ]  =  [ HQ result ]      [ source 64x64 ]
//                                                      (8 KB RGBA16: does not fit TMEM)
//   [ HQ result 2x ]            [ plain RGBA16 32x32, 2x: what fits without the trick ]
//
// Parts: SUB  I4 64x64 - RGBA16 32x32 offset, x K5 (2-cycle)
//        DETAIL  I4 64x64 lerped over RGBA16 32x16 by PRIM_LOD_FRAC (2-cycle)
//        CI4R  CI4 indices (drawn as grey) + 16 palettes of 16 (one per 16x16 region)
//        LUM8  I8 64x64 x vertex colours (9x9 grid, drawn untextured)
//        LUM4P I4 64x64 x one PRIM colour (single-colour materials only)
// Two source images (sign, board) chosen so the half-res baseline visibly fails: one-texel lines
// and small text over strong colour. The bottom labels give the PSNR measured on the screen:
// the 2x quads against the source drawn 2x by the RDP (same bilinear sampling).
//
// Pad: L / R or D-pad = mode, A = image. Without input it cycles every 90 frames; the first pass
// goes fast (4 frames a page), measures every page and logs "[67] self-test PASS" if SUB and
// CI4R beat the baseline.
#include <k64/k64.h>

#define W 320
#define H 240
#define NMODE 5
#define NIMG 2
#define PAGE_FRAMES 90
#define TOP_Y 22                                   // equation row (64x64 boxes)
#define BIG_Y 108                                  // comparison row (128x128 quads)
#define BIG_HQ_X 24
#define BIG_BASE_X 168
enum { P_SUB, P_DETAIL, P_CI4R, P_LUM8, P_LUM4P };
enum { G_RES, G_BIG, G_BASE, G_VC, G_COUNT };      // the four kgfx quads

extern const u8 sign_sub[], sign_det[], sign_ci4[], sign_lum[], sign_lump[], sign_src[], sign_half[];
extern const u8 board_sub[], board_det[], board_ci4[], board_lum[], board_lump[], board_src[], board_half[];
static const u8 *const blobs[NIMG][NMODE] = { { sign_sub, sign_det, sign_ci4, sign_lum, sign_lump },
                                               { board_sub, board_det, board_ci4, board_lum, board_lump } };
static const u8 *const srcs[NIMG] = { sign_src, board_src }, *const halfs[NIMG] = { sign_half, board_half };
static const char *const img_name[NIMG] = { "sign", "board" };
static const char *const mode_name[NMODE] = { "SUB", "DETAIL", "CI4 REGIONS", "LUM x VERTEX", "LUM x PRIM" };
static const char *const formula[NMODE] = {
  "(I4 64x64 - RGBA16 32x32) x K5, 2-cycle", "lerp(RGBA16 32x16, I4 64x64), 2-cycle",
  "CI4 64x64 + 16 palettes, 1-cycle", "I8 64x64 x vertex colours, 1-cycle", "I4 64x64 x PRIM colour, 1-cycle" };
static const char *const part1[NMODE] = { "I4", "I4", "indices", "I8", "I4" };
static const char *const part2[NMODE] = { "offset", "colour", "palettes", "vertices", "PRIM" };
static const char op[NMODE] = { '-', '+', '+', 'x', 'x' };

static k64_hq_t hq[NIMG][NMODE], base[NIMG];
static k64_tex_t src[NIMG];
static k64_vtx_t grid[G_COUNT][81] K64_ALIGN(8);
static u64 hq_cmds[G_COUNT][K64_HQ_ALL_CMDS] K64_ALIGN(16);
static u64 hq_reg[16 * K64_HQ_REGION_CMDS] K64_ALIGN(16);
static u64 list_buf[4096] K64_ALIGN(16);
static k64_mtxfx_t ortho_mtx K64_ALIGN(16);
static k64_viewport_t vp K64_ALIGN(16);
static u8 white_i4[64 * 64 / 2] K64_ALIGN(8);
static float psnr_hq[NIMG][NMODE], psnr_base[NIMG][NMODE];  // measured on screen, 0 = not yet
#define BG16 (k64_rgba16(0x18, 0x1C, 0x2C, 255) * 0x10001u)

static void init(void) {
  for (u32 i = 0; i < NIMG; i++) {
    for (u32 m = 0; m < NMODE; m++) K64_ASSERT(k64_hq_from_blob(&hq[i][m], blobs[i][m]));
    K64_ASSERT(k64_tex_from_blob(&src[i], srcs[i]));
    // baseline: the half-res RGBA16 as a one-texture LUM page with white vertices (tex * shade)
    k64_hq_t *b = &base[i];
    b->mode = K64_HQ_LUM; b->ntex = 1; b->param = 1; b->width = b->height = 32; b->tmem_bytes = 2048;
    K64_ASSERT(k64_tex_from_blob(&b->tex[0], halfs[i]));
  }
  for (u32 i = 0; i < sizeof white_i4; i++) white_i4[i] = 0xFF;
  k64_dcache_writeback(white_i4, sizeof white_i4);
  k64_mat4_t m;
  k64_mat4_ortho(&m, 0, W, H, 0, -1, 1);                         // pixel coordinates, y down
  k64_mtx_to_fixed(&ortho_mtx, &m);
  k64_dcache_writeback(&ortho_mtx, sizeof ortho_mtx);
}

// 9x9 vertices over a size x size square at (x, y); colours from the blob (LUM x vertex) or white.
static void grid_build(k64_vtx_t *g, int x, int y, int size, const k64_hq_t *h) {
  for (u32 j = 0; j < 9; j++)
    for (u32 i = 0; i < 9; i++) {
      u8 r = 255, gr = 255, bl = 255;
      if (h->mode == K64_HQ_LUM && h->param && h->extra_len >= 81 * 4) {
        const u8 *c = h->extra + (j * 9 + i) * 4;
        r = c[0]; gr = c[1]; bl = c[2];
      }
      g[j * 9 + i] = (k64_vtx_t){ (s16)(x + (int)i * size / 8), (s16)(y + (int)j * size / 8), 0, 0, r, gr, bl, 255,
                                  (s16)(i * h->width / 8 * 32), (s16)(j * h->height / 8 * 32) };
    }
}

// One quad: load + mode + 8x8 cells (CI4R: one batch per region with its palette).
static void quad(k64_kgfx_list_t *l, u64 *cmds, const k64_hq_t *h, const k64_vtx_t *g) {
  k64_hq_kgfx(l, cmds, h, 0, 0, K64_TEX_CLAMP, 0);
  if (h->mode == K64_HQ_CI4R) {
    for (u32 r = 0; r < (u32)h->cols * h->rows; r++) {
      u32 rx = r % h->cols, ry = r / h->cols, cw = 8 / h->cols, ch = 8 / h->rows;
      k64_kgfx_rdp(l, hq_reg + r * K64_HQ_REGION_CMDS, K64_HQ_REGION_CMDS * 8);
      for (u32 j = 0; j <= ch; j++) k64_kgfx_vtx(l, &g[(ry * ch + j) * 9 + rx * cw], cw + 1, j * (cw + 1));
      for (u32 j = 0; j < ch; j++)
        for (u32 i = 0; i < cw; i++) {
          u32 tl = j * (cw + 1) + i, bl = tl + cw + 1;
          k64_kgfx_tri2(l, tl, bl, bl + 1, tl, bl + 1, tl + 1);
        }
    }
    return;
  }
  k64_kgfx_vtx(l, &g[0], 9, 0);
  for (u32 j = 1; j < 9; j++) {
    u32 cur = (j & 1) * 16, prev = 16 - cur;
    k64_kgfx_vtx(l, &g[j * 9], 9, cur);
    for (u32 i = 0; i < 8; i++) k64_kgfx_tri2(l, prev + i, cur + i, cur + i + 1, prev + i, cur + i + 1, prev + i + 1);
  }
}

// A texture drawn with a 1-cycle rect into a 64x64 box (magnified to fill it).
static void tex_box(const k64_tex_t *t, int x, int y) {
  k64_rdp_load_tex(4, 0, t, K64_TEX_CLAMP, K64_TEX_CLAMP);
  k64_rdp_tex_rect(4, x, y, 64, 64, 0, 0, t->width * 1024 / 64, t->height * 1024 / 64);
}

// Page set-up that changes only when the page changes: grids, region commands, the parts' textures.
static k64_hq_t vc_hq;                             // LUM8 with a white I4: the vertex colours alone
static k64_tex_t idx_tex, pal_tex;
static void page_build(u32 img, u32 mode) {
  const k64_hq_t *h = &hq[img][mode];
  grid_build(grid[G_RES], 176, TOP_Y, 64, h);
  grid_build(grid[G_BIG], BIG_HQ_X, BIG_Y, 128, h);
  grid_build(grid[G_BASE], BIG_BASE_X, BIG_Y, 128, &base[img]);
  if (mode == P_LUM8) {
    vc_hq = *h;
    vc_hq.tex[0] = (k64_tex_t){ .width = 64, .height = 64, .fmt = K64_FMT_I, .siz = K64_SIZ_4,
                                .line_bytes = 32, .tmem_line = 4, .pixels = white_i4 };
    grid_build(grid[G_VC], 92, TOP_Y, 64, &vc_hq);
  }
  if (mode == P_CI4R) {
    for (u32 r = 0; r < (u32)h->cols * h->rows; r++) k64_hq_region_cmds(hq_reg + r * K64_HQ_REGION_CMDS, 0, 0, h, r);
    k64_dcache_writeback(hq_reg, sizeof hq_reg);
    idx_tex = h->tex[0];                           // the indices read as I4: same bits, no palette
    idx_tex.fmt = K64_FMT_I; idx_tex.tlut_count = 0; idx_tex.tlut = NULL; idx_tex.flags = 0;
    pal_tex = (k64_tex_t){ .width = 16, .height = 16, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_16,
                           .line_bytes = 32, .tmem_line = 4, .pixels = h->tex[0].tlut };
  }
  k64_dcache_writeback(grid, sizeof grid);
}

static void draw_parts(u32 img, u32 mode) {
  const k64_hq_t *h = &hq[img][mode];
  k64_rdp_set_other_modes(K64_OM_1C_OPAQUE | K64_OM_SAMPLE_BILINEAR);
  k64_rdp_set_combine(K64_CC_TEX);
  if (mode == P_CI4R) {
    tex_box(&idx_tex, 8, TOP_Y);
    k64_rdp_set_other_modes(K64_OM_1C_OPAQUE);                    // palettes: sharp swatches
    tex_box(&pal_tex, 92, TOP_Y);
    k64_rdp_set_other_modes(K64_OM_1C_OPAQUE | K64_OM_SAMPLE_BILINEAR);
  } else {
    tex_box(&h->tex[0], 8, TOP_Y);
    if (h->ntex > 1) tex_box(&h->tex[1], 92, TOP_Y);
  }
  for (u32 c = 0; c < 2; c++) {                                   // source: two 64x32 halves (4 KB each)
    k64_rdp_load_tex_sub(4, 0, &src[img], 0, c * 32, 64, 32);
    k64_rdp_tex_rect(4, 248, TOP_Y + (int)c * 32, 64, 32, 0, 0, 1024, 1024);
  }
  if (mode == P_LUM4P) {
    u32 p = h->prim_rgba;
    k64_rdp_set_other_modes(K64_OM_FILL);
    k64_rdp_set_fill_color(k64_fill_color(p >> 24, p >> 16, p >> 8));
    k64_rdp_fill_rect(92, TOP_Y, 156, TOP_Y + 64);
  }
}

// PSNR of two 128x128 screen quads against the source drawn 2x by the RDP (four 64x32 rects at
// 2x, 4 KB loads) over the first quad after both were copied out.
static u16 quad_px[2][128 * 128];
static u16 rgb8(u16 v, u32 sh) { u32 q = (v >> sh) & 31; return (u16)((q << 3) | (q >> 2)); }
static void quad_copy(const k64_surface_t *fb, int x0, int y0, u16 *out) {
  const u16 *p = fb->pixels;
  for (int y = 0; y < 128; y++)
    for (int x = 0; x < 128; x++) out[y * 128 + x] = p[(y0 + y) * (fb->stride / 2) + x0 + x];
}
static float quad_psnr(const k64_surface_t *fb, int x0, int y0, const u16 *q) {
  const u16 *p = fb->pixels;
  u32 se = 0;
  for (int y = 0; y < 128; y++)
    for (int x = 0; x < 128; x++) {
      u16 a = q[y * 128 + x], b = p[(y0 + y) * (fb->stride / 2) + x0 + x];
      for (u32 sh = 1; sh <= 11; sh += 5) { int d = rgb8(a, sh) - rgb8(b, sh); se += (u32)(d * d); }
    }
  float mse = (float)se / (128.f * 128.f * 3.f);
  return mse < 1e-6f ? 99.f : 10.f * k64_log2f(65025.f / mse) * 0.30103f;
}
static void measure(const k64_surface_t *fb, u32 img, float *hq_db, float *base_db) {
  k64_dcache_invalidate(fb->pixels, fb->stride * fb->height);
  quad_copy(fb, BIG_HQ_X, BIG_Y, quad_px[0]);
  quad_copy(fb, BIG_BASE_X, BIG_Y, quad_px[1]);
  k64_rdp_set_other_modes(K64_OM_1C_OPAQUE | K64_OM_SAMPLE_BILINEAR);
  k64_rdp_set_combine(K64_CC_TEX);
  for (u32 c = 0; c < 2; c++) {
    k64_rdp_load_tex_sub(4, 0, &src[img], 0, c * 32, 64, 32);
    k64_rdp_tex_rect(4, BIG_HQ_X, BIG_Y + (int)c * 64, 128, 64, 0, 0, 512, 512);
  }
  k64_rdp_wait_idle();
  k64_dcache_invalidate(fb->pixels, fb->stride * fb->height);
  *hq_db = quad_psnr(fb, BIG_HQ_X, BIG_Y, quad_px[0]);
  *base_db = quad_psnr(fb, BIG_HQ_X, BIG_Y, quad_px[1]);
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  k64_viewport_set(&vp, W, H);
  k64_dcache_writeback(&vp, sizeof vp);
  init();

  bool autoplay = true, reported = false;
  u32 img = 0, mode = 0, built = ~0u, page_frame = 0;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_surface_t *fb = k64_display_acquire();
    if (autoplay && page_frame == (reported ? PAGE_FRAMES : 4)) {
      page_frame = 0;
      mode = (mode + 1) % NMODE;
      if (!mode) img = (img + 1) % NIMG;
    }
    if (img * NMODE + mode != built) { page_build(img, mode); built = img * NMODE + mode; }
    const k64_hq_t *h = &hq[img][mode];
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, NULL);
    k64_rdp_clear(BG16, false);
    draw_parts(img, mode);
    k64_rdp_wait_idle();
    k64_kgfx_list_t l;
    k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
    k64_kgfx_viewport(&l, &vp);
    k64_kgfx_mtx(&l, &ortho_mtx);
    quad(&l, hq_cmds[G_RES], h, grid[G_RES]);
    quad(&l, hq_cmds[G_BIG], h, grid[G_BIG]);
    quad(&l, hq_cmds[G_BASE], &base[img], grid[G_BASE]);
    if (mode == P_LUM8) quad(&l, hq_cmds[G_VC], &vc_hq, grid[G_VC]);
    k64_kgfx_end(&l);
    k64_kgfx_run(&l);
    u32 st = k64_kgfx_wait();
    k64_rmode_forget();
    k64_tex_tmem_forget();
    if (st) k64_printf("[67] kgfx status %x\n", st);
    k64_rdp_wait_idle();
    if (page_frame == 2 && psnr_hq[img][mode] == 0.f) {          // measure once per page
      measure(fb, img, &psnr_hq[img][mode], &psnr_base[img][mode]);
      k64_printf("[67] %-6s %-13s HQ %5.2f dB (model %u.%02u)  RGBA16 32x32 %5.2f dB  tmem %u B\n", img_name[img],
                 mode_name[mode], (double)psnr_hq[img][mode], h->psnr_x100 / 100, h->psnr_x100 % 100,
                 (double)psnr_base[img][mode], h->tmem_bytes);
    }
    if (!reported) {
      bool all = true;
      for (u32 i = 0; i < NIMG; i++)
        for (u32 m = 0; m < NMODE; m++) all &= psnr_hq[i][m] != 0.f;
      if (all) {
        bool ok = true;
        for (u32 i = 0; i < NIMG; i++) {
          ok &= psnr_hq[i][P_SUB] > psnr_base[i][P_SUB] + 3.f;
          ok &= psnr_hq[i][P_CI4R] > psnr_base[i][P_CI4R] + 6.f;
        }
        k64_printf("[67] self-test %s\n", ok ? "PASS" : "FAIL");
        reported = true;
      }
    }

    // labels
    k64_text_printf(8, 2, 0xFFFFFFFF, "67 HQ TEXTURES  %s  (%s)", mode_name[mode], img_name[img]);
    k64_text_printf(8, 12, 0xFFE040FF, "%s", formula[mode]);
    k64_text_printf(78, TOP_Y + 28, 0xFFFFFFFF, "%c", op[mode]);
    k64_text_printf(162, TOP_Y + 28, 0xFFFFFFFF, "=");
    k64_text_printf(8, TOP_Y + 66, 0xC0C0C0FF, "%s", part1[mode]);
    k64_text_printf(92, TOP_Y + 66, 0xC0C0C0FF, "%s", part2[mode]);
    k64_text_printf(176, TOP_Y + 66, 0x80FF80FF, "%u B", h->tmem_bytes);
    k64_text_printf(248, TOP_Y + 66, 0xFF9060FF, "8192 B");
    k64_text_printf(BIG_HQ_X, BIG_Y - 10, 0x80FF80FF, "HQ x2  %.1f dB", (double)psnr_hq[img][mode]);
    k64_text_printf(BIG_BASE_X, BIG_Y - 10, 0xFF9060FF, "half-res %.1f dB", (double)psnr_base[img][mode]);
    k64_rdp_wait_idle();
    k64_display_show(fb);

    k64_pad_poll_end();
    u16 p = k64_pads[0].pressed;
    if (p & (K64_PAD_R | K64_PAD_RIGHT)) { autoplay = false; mode = (mode + 1) % NMODE; }
    if (p & (K64_PAD_L | K64_PAD_LEFT)) { autoplay = false; mode = (mode + NMODE - 1) % NMODE; }
    if (p & K64_PAD_A) { autoplay = false; img = (img + 1) % NIMG; }
    page_frame++;
    if (p) page_frame = 0;
  }
}
