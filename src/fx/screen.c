// kestrel64-sdk — fx kit: full-screen RDP passes (k64/fx/screen.h).
#include <k64/fx/screen.h>
#include <k64/fmath.h>
#include <k64/rdp.h>
#include <k64/tex.h>
#include <k64/debug.h>

#define VIG 32

static u8 vig_px[VIG * VIG] K64_ALIGN(16);
static bool vig_ready;

// alpha + PRIM colour, blended over the frame by alpha
#define CC_PRIM_TEXA K64_CC_1CYC(CC_ZERO,CC_ZERO,CC_C_ZERO,CC_PRIM, CA_TEX0,CA_ZERO,CA_PRIM,CA_ZERO)

// Blended passes dither (magic square): a 16-bit frame shows rings on smooth ramps otherwise.
static void xlu_prim(u64 extra, u64 cc, u32 rgba) {
  k64_rdp_set_other_modes((K64_OM_1C_XLU & ~K64_OM_RGB_DITHER(3)) | K64_OM_RGB_DITHER(0) | extra);
  k64_rdp_set_combine(cc);
  k64_rdp_set_prim_color(rgba);
}

void k64_screen_tint(u32 w, u32 h, u32 rgba) {
  if (!(rgba & 0xFF)) return;
  xlu_prim(0, K64_CC_PRIM, rgba);
  k64_rdp_fill_rect(0, 0, (int)w, (int)h);
}

void k64_screen_scanlines(u32 w, u32 h, u32 rgba) {
  if (!(rgba & 0xFF)) return;
  xlu_prim(0, K64_CC_PRIM, rgba);
  for (u32 y = 1; y < h; y += 2) k64_rdp_fill_rect(0, (int)y, (int)w, (int)y + 1);
}

// 0 inside 45 % of the radius, then a smooth rise to 255 at the corners (r = sqrt 2).
static void vig_build(void) {
  for (u32 y = 0; y < VIG; y++)
    for (u32 x = 0; x < VIG; x++) {
      float u = ((float)x + 0.5f) * (2.f / VIG) - 1.f, v = ((float)y + 0.5f) * (2.f / VIG) - 1.f;
      float r = k64_sqrtf(u * u + v * v) * 0.70710678f, a = (r - 0.45f) * (1.f / 0.55f);
      a = a < 0.f ? 0.f : a > 1.f ? 1.f : a;
      vig_px[y * VIG + x] = (u8)(a * a * (3.f - 2.f * a) * 255.f + 0.5f);
    }
  k64_dcache_writeback(vig_px, sizeof vig_px);
  vig_ready = true;
}

void k64_screen_vignette(u32 w, u32 h, u32 rgba) {
  if (!(rgba & 0xFF)) return;
  if (!vig_ready) vig_build();
  k64_tex_t t = { .width = VIG, .height = VIG, .fmt = K64_FMT_I, .siz = K64_SIZ_8, .line_bytes = VIG,
                  .tmem_line = VIG / 8, .pixels = vig_px };
  xlu_prim(K64_OM_SAMPLE_BILINEAR, CC_PRIM_TEXA, rgba);
  k64_rdp_load_tex(0, 0, &t, K64_TEX_CLAMP, K64_TEX_CLAMP);
  // texel centres: s = (x + 0.5) * VIG / w - 0.5
  s32 dsdx = (s32)(VIG * 1024 / w), dtdy = (s32)(VIG * 1024 / h);
  s16 s0 = (s16)(dsdx / 64 - 16), t0 = (s16)(dtdy / 64 - 16);
  k64_rdp_put2(k64_rdpc_tex_rect0(0, 0, 0, w * 4, h * 4), k64_rdpc_tex_rect1(s0, t0, (s16)dsdx, (s16)dtdy));
  k64_rdps.prim_pending = k64_rdps.tile_pending = k64_rdps.load_pending = true;
}

void k64_screen_mosaic(u16 *fb, u32 w, u32 h, u32 n) {
  K64_ASSERT(w % 16 == 0 && n >= 2 && n <= 64);
  k64_tex_t t = { .width = (u16)w, .height = (u16)h, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_16,
                  .line_bytes = (u16)(w * 2), .tmem_line = (u16)(w * 2 / 8), .pixels = fb };
  k64_rdp_set_other_modes(K64_OM_1C_OPAQUE);
  k64_rdp_set_combine(K64_CC_TEX);
  for (u32 y = 0; y < h; y += n) {
    u32 ys = y + n / 2 < h ? y + n / 2 : h - 1, y1 = y + n < h ? y + n : h;
    k64_rdp_load_tex_sub(0, 0, &t, 0, ys, w, 1);         // the block row's sample row
    for (u32 x = 0; x < w; x += n) {
      u32 xs = x + n / 2 < w ? x + n / 2 : w - 1, x1 = x + n < w ? x + n : w;
      k64_rdp_put2(k64_rdpc_tex_rect0(0, x * 4, y * 4, x1 * 4, y1 * 4), k64_rdpc_tex_rect1((s16)(xs * 32), 0, 0, 0));
    }
    k64_rdps.prim_pending = k64_rdps.tile_pending = k64_rdps.load_pending = true;
  }
}
