// kestrel64-sdk — the 3D boot logo: a gold and enamel coin spins down onto a polished floor and
// the title folds up in front of it. No assets: relief maps are computed at boot (logo_fx.c),
// geometry is a few quads and a rim, and everything goes through kgfx.
//
//   relief       CI8 texel = normal. Each frame the TLUTs hold the lighting of every normal of
//                each object in its current pose: diffuse, highlight and a reflected studio, so
//                bump mapping + environment mapping per pixel in one texture fetch
//   mirror       coin and title drawn again upside down, under a translucent bump-mapped floor
//   light        a point light orbits the coin: light pool on the floor (vertex colours), glow,
//                star and rays
#include <k64/k64.h>
#include <k64/logo.h>
#include "logo_fx.h"
#include "logo2d_data.h"

#define W 320
#define H 240
#define TW 64                        // a chunk of a map: 64 x 32 CI8, a quad of 63 x 31 texels
#define TH 32
#define CU 8                         // coin: model units per texel
#define CRAD 61.f                    // its radius in texels = 1 world unit
#define CHALF 6                      // half its thickness, texels
#define RIM 48
#define FU 256.f                     // floor: model units per world unit
#define FN 9
#define TITLE_PX (1.f / 78.f)        // world size of a title texel

#define T_HIT 2.2f
#ifndef T_OUT                         // a longer hold can be built with -DT_OUT= -DT_END= (video outro, docs/LOGO.md)
#define T_OUT 5.0f
#define T_END 5.6f
#endif
#define SKIP_FADE 0.3f

static const u8 GOLD[3] = { 255, 184, 56 }, GOLD_DK[3] = { 40, 13, 5 }, ENAMEL[3] = { 64, 128, 235 },
                ENAMEL_DK[3] = { 2, 4, 16 }, SPEC[3] = { 255, 247, 220 }, GLOW[3] = { 255, 214, 140 },
                HALO[3] = { 34, 74, 170 }, STONE[3] = { 120, 150, 205 }, STONE_DK[3] = { 3, 4, 9 };
static const lfx_note_t NOTES[] = {
  { 0.10f, 73.42f, 0.10f }, { 0.55f, 587.33f, 0.05f }, { 0.85f, 440.f, 0.05f }, { 1.25f, 587.33f, 0.06f },
  { 1.72f, 880.f, 0.07f }, { T_HIT, 146.83f, 0.20f }, { T_HIT, 587.33f, 0.17f }, { T_HIT + 0.04f, 739.99f, 0.12f },
  { T_HIT + 0.35f, 880.f, 0.12f }, { T_HIT + 0.62f, 1174.7f, 0.11f }, { T_HIT + 0.9f, 1480.f, 0.07f },
};
static const s8 QC[5] = { 0, 1, 2, 3, 4 };

enum { P_ENAMEL, P_GOLD, P_SPEC, P_TITLE, P_TSPEC, P_FLOOR, PASSES };
typedef struct { u64 w[12]; } pass_t;
typedef struct { u8 cols, rows; u64 *load; } map_t;       // load: 5 words per chunk
enum { M_COIN, M_COIN_R, M_TITLE, M_TITLE_R, M_WORLD, MTXS };

typedef struct {                     // everything the RSP / RDP reads
  k64_mtxfx_t mtx[MTXS];
  k64_viewport_t vp;
  u16 tlut[PASSES][256];
  pass_t pass[PASSES];
  k64_vtx_t face[2][15], title[10], rim[RIM * 2 + 2], floor[FN * FN], ray[36];
  u64 setup[8], shade[4], rays[4], sprites[96], veil[8];
  u64 list[1024];
} K64_ALIGN(16) bufs_t;

static u8 *coin_cov(void) {
  u8 *c = k64_mem_alloc(K64_ZONE_HEAP, 128 * 128, 16);
  for (u32 i = 0; i < 128 * 128; i++) c[i] = 0;
  return c;
}

// Cuts a map into chunks that share their edge texels, each contiguous in memory, with its load.
static map_t cut(const lfx_map_t *m, u8 cols, u8 rows, int step_t) {
  map_t o = { cols, rows, k64_mem_alloc(K64_ZONE_HEAP, cols * rows * 5u * 8, 16) };
  u8 *px = k64_mem_alloc(K64_ZONE_TEX, cols * rows * (u32)(TW * TH), 16), *q = px;
  u64 *l = o.load;
  for (int j = 0; j < rows; j++)
    for (int i = 0; i < cols; i++) {
      int s0 = i * (TW - 1), t0 = j * step_t;
      *l++ = k64_rdpc_sync_load();
      *l++ = k64_rdpc_tex_image(K64_FMT_CI, K64_SIZ_8, TW, K64_PHYS(q));
      *l++ = k64_rdpc_load_tile(7, 0, 0, (TW - 1) << 2, (TH - 1) << 2);
      *l++ = k64_rdpc_sync_tile();
      *l++ = k64_rdpc_tile_size(0, (u32)s0 << 2, (u32)t0 << 2, (u32)(s0 + TW - 1) << 2, (u32)(t0 + TH - 1) << 2);
      for (int t = 0; t < TH; t++)
        for (int s = 0; s < TW; s++) {
          int x = s0 + s, y = t0 + t;
          *q++ = x < m->w && y < m->h ? m->px[y * m->w + x] : LFX_NONE;
        }
    }
  k64_dcache_writeback(px, cols * rows * (u32)(TW * TH));
  k64_dcache_writeback(o.load, cols * rows * 5u * 8);
  return o;
}

static lfx_map_t new_map(int w, int h) {
  lfx_map_t m = { k64_mem_alloc(K64_ZONE_HEAP, (u32)(w * h), 16), (s16)w, (s16)h };
  for (int i = 0; i < w * h; i++) m.px[i] = LFX_NONE;
  return m;
}

// Vertices of a cols x rows chunk map: texel centre (cx, cy) at the origin.
static void grid(k64_vtx_t *v, int cols, int rows, float cx, float cy, int unit, int z, int flip) {
  for (int j = 0; j <= rows; j++)
    for (int i = 0; i <= cols; i++) {
      int s = i * (TW - 1), t = j * (TH - 1);
      *v++ = (k64_vtx_t){ (s16)((s + 0.5f - cx) * (float)(unit * flip)), (s16)((cy - t - 0.5f) * unit), (s16)z, 0,
                          255, 255, 255, 255, (s16)(s * 32), (s16)(t * 32) };
    }
}

// Enamel: sun rays in shallow relief inside the rim. Gold: rim, beads and the emblem.
static void make_coin(map_t *enamel, map_t *gold_f, map_t *gold_b) {
  const float cx = 63.5f, cy = 62.5f;
  lfx_map_t m = new_map(128, 128);
  for (int y = 0; y < 126; y++)
    for (int x = 0; x < 128; x++) {
      float dx = x + 0.5f - cx, dy = y + 0.5f - cy, r = k64_sqrtf(dx * dx + dy * dy) + 0.01f;
      if (r > CRAD - 1.f) continue;
      float a = k64_atan2f(dy, dx) * (16.f / K64_PI) + 32.f, f = (a - (int)a - 0.5f) * 1.3f;
      if (r < 14.f) f *= r / 14.f;
      float ring = r > 44.f && r < 47.f ? (r < 45.5f ? 0.8f : -0.8f) : 0.f;
      dx /= r; dy /= r;
      m.px[y * 128 + x] = lfx_normal(dx * ring - dy * f, dy * ring + dx * f, (u32)x, (u32)y);
    }
  *enamel = cut(&m, 2, 4, TH - 1);
  for (u32 side = 0; side < 2; side++) {
    u8 *c = coin_cov();
    if (side == 0) lfx_bird(c, 128, 128, cx - 39.f, cy - 39.f, 78.f);
    else {
      lfx_glyph(c, 128, cx - 44.f, cy - 27.f, 2.6f, 1);    // 6
      lfx_glyph(c, 128, cx + 1.f, cy - 27.f, 2.6f, 0);     // 4
    }
    lfx_ring(c, 128, 128, cx, cy, 53.5f, CRAD);
    for (u32 k = 0; k < 40; k++) {
      float a = k * (K64_PI / 20.f);
      int bx = (int)(cx + 49.5f * k64_cosf(a)), by = (int)(cy + 49.5f * k64_sinf(a));
      for (int j = -2; j <= 2; j++)
        for (int i = -2; i <= 2; i++) {
          float ddx = bx + i + 0.5f - (cx + 49.5f * k64_cosf(a)), ddy = by + j + 0.5f - (cy + 49.5f * k64_sinf(a));
          float v = lfx_sat(2.1f - k64_sqrtf(ddx * ddx + ddy * ddy)) * 16.f;
          u8 *o = &c[(by + j) * 128 + bx + i];
          if (v > *o) *o = (u8)v;
        }
    }
    for (int i = 0; i < 128 * 128; i++) m.px[i] = LFX_NONE;
    lfx_emboss(&m, c, 0, 128, 7.f, 0.8f);
    *(side ? gold_b : gold_f) = cut(&m, 2, 4, TH - 1);
  }
}

// Polished slabs, 32 texels each: bevelled joints, faint waves.
static u8 *make_floor(void) {
  u8 *px = k64_mem_alloc(K64_ZONE_TEX, TW * TH, 16);
  for (int y = 0; y < TH; y++)
    for (int x = 0; x < TW; x++) {
      int u = x & 31, v = y & 31;
      float gx = u == 0 ? 0.8f : u == 31 ? -0.8f : 0.05f * k64_sinf(x * (K64_PI / 16.f) + 2.f * k64_sinf(y * (K64_PI / 16.f)));
      float gy = v == 0 ? 0.8f : v == 31 ? -0.8f : 0.05f * k64_sinf(y * (K64_PI / 8.f) + k64_sinf(x * (K64_PI / 16.f)));
      px[y * TW + x] = lfx_normal(gx, gy, (u32)x, (u32)y);
    }
  k64_dcache_writeback(px, TW * TH);
  return px;
}

#define OM2 (K64_OM_CYCLE_2 | K64_OM_PERSP_TEX | K64_OM_BILERP0 | K64_OM_BILERP1 | K64_OM_RGB_DITHER(1) \
             | K64_OM_ALPHA_DITHER(3) | K64_OM_FORCE_BLEND | K64_OM_IMAGE_READ \
             | K64_OM_BLEND(K64_BL_IN, K64_BL_A_ZERO, K64_BL_IN, K64_BL_B_ONE, K64_BL_IN, K64_BL_A_IN, K64_BL_MEM, K64_BL_B_1MA))
// tone = relief x vertex; colour = ENV + (PRIM - ENV) * tone; alpha = coverage or vertex
#define CC_RELIEF(ad) K64_CC(CC_TEX0, CC_ZERO, CC_SHADE, CC_D_ZERO, CA_ZERO, CA_ZERO, CA_ZERO, ad, \
                             CC_PRIM, CC_ENV, CC_COMB, CC_ENV, CA_ZERO, CA_ZERO, CA_ZERO, CA_COMB)

static void set_pass(bufs_t *b, u32 i, const u8 hi[3], const u8 lo[3], bool shade_alpha) {
  u64 *p = b->pass[i].w;
  *p++ = k64_rdpc_sync_pipe();
  *p++ = k64_rdpc_sync_tile();
  *p++ = k64_rdpc_sync_load();
  *p++ = k64_rdpc_tex_image(K64_FMT_RGBA, K64_SIZ_16, 1, K64_PHYS(b->tlut[i]));
  *p++ = k64_rdpc_set_tile(0, 0, 0, 0x100, 6, 0, 0, 0, 0, 0, 0, 0, 0, 0);
  *p++ = k64_rdpc_load_tlut(6, 0, 255);
  *p++ = k64_rdpc_sync_tile();
  *p++ = k64_rdpc_other_modes(OM2 | K64_OM_TLUT | K64_OM_TLUT_IA | K64_OM_SAMPLE_BILINEAR);
  *p++ = shade_alpha ? k64_rdpc_combine(CC_RELIEF(CA_SHADE)) : k64_rdpc_combine(CC_RELIEF(CA_TEX0));
  *p++ = k64_rdpc_prim_color(lfx_rgba(hi, 1.f, 1.f), 0, 0);
  *p++ = k64_rdpc_env_color(lfx_rgba(lo, 1.f, 1.f));
  *p = k64_rdpc_sync_pipe();
}

// One pass over a chunk map whose vertices are in slots 0..
static void draw_map(k64_kgfx_list_t *l, const pass_t *ps, const map_t *m) {
  k64_kgfx_rdp8(l, ps, sizeof *ps);
  u32 row = m->cols + 1u;
  for (u32 j = 0; j < m->rows; j++)
    for (u32 i = 0; i < m->cols; i++) {
      u32 a = j * row + (u32)QC[i];
      k64_kgfx_rdp8(l, m->load + (j * m->cols + i) * 5, 40);
      k64_kgfx_tri2(l, a, a + row, a + row + 1, a, a + row + 1, a + 1);
    }
}

static k64_vec3_t col(const k64_mat4_t *m, u32 c, float s) {
  return k64_vec3_normalize((k64_vec3_t){ m->m[c][0] * s, m->m[c][1] * s, m->m[c][2] * s });
}

static void finish(const k64_surface_t *fb) {
  u32 st = k64_kgfx_wait();
  if (st) k64_debugf("[logo3d] kgfx status %x\n", (unsigned)st);
  k64_rdp_wait_idle();
  k64_rdp_forget();
  k64_display_show(fb);
}

void k64_logo3d_play(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2,
                                         .dither_filter = true });
  k64_rdp_init();
  lfx_audio_start(NOTES, K64_ARRAY_LEN(NOTES), 0.f, T_HIT + 0.1f);
  u32 t_make = k64_count();
  u8 *glow = k64_mem_alloc(K64_ZONE_TEX, 2048, 16);
  lfx_glow(glow, glow + 1024);
  k64_dcache_writeback(glow, 2048);
  map_t enamel, gold[2], title;
  make_coin(&enamel, &gold[0], &gold[1]);
  {
    lfx_map_t m = new_map(256, 32);
    u8 *c = k64_mem_alloc(K64_ZONE_HEAP, 256 * 32, 16);
    for (u32 i = 0; i < 256 * 32; i++) c[i] = 0;
    lfx_title(c, 256, (253 - LOGO2D_TITLE_W) / 2, 5);
    lfx_emboss(&m, c, 0, 32, 3.f, 1.f);
    title = cut(&m, 4, 1, TH - 1);
  }
  u8 *slab = make_floor();

  static const float fx[FN] = { -8, -4, -2, -0.9f, 0, 0.9f, 2, 4, 8 }, fz[FN] = { 3.4f, 2.2f, 1.4f, 0.7f, 0, -1, -2.5f, -5, -11 };
  // the floor: a wrapping tile over the chunk area, loaded when its turn comes
  u64 *fl = k64_mem_alloc(K64_ZONE_HEAP, 64, 16);
  fl[0] = k64_rdpc_sync_load();
  fl[1] = k64_rdpc_tex_image(K64_FMT_CI, K64_SIZ_8, TW, K64_PHYS(slab));
  fl[2] = k64_rdpc_load_tile(7, 0, 0, (TW - 1) << 2, (TH - 1) << 2);
  fl[3] = k64_rdpc_sync_tile();
  fl[4] = k64_rdpc_set_tile(K64_FMT_CI, K64_SIZ_8, TW / 8, 0, 0, 0, 0, 0, 5, 0, 0, 0, 6, 0);
  fl[5] = k64_rdpc_tile_size(0, 0, 0, (TW - 1) << 2, (TH - 1) << 2);
  k64_dcache_writeback(fl, 64);
  bufs_t *bufs = k64_mem_alloc(K64_ZONE_HEAP, 2 * sizeof *bufs, 16);     // one drawn, one being written
  for (bufs_t *b = bufs; b < bufs + 2; b++) {
    k64_viewport_set(&b->vp, W, H);
    k64_viewport_wnorm(&b->vp, 0.3f, 30.f);
    grid(b->face[0], 2, 4, 63.5f, 62.5f, CU, CHALF * CU, 1);
    grid(b->face[1], 2, 4, 63.5f, 62.5f, CU, -CHALF * CU, -1);
    grid(b->title, 4, 1, 127.f, 27.f, CU, 0, 1);
    for (u32 j = 0; j < FN; j++)
      for (u32 i = 0; i < FN; i++)
        b->floor[j * FN + i] = (k64_vtx_t){ (s16)(fx[i] * FU), 0, (s16)(fz[j] * FU), 0, 0, 0, 0, 0,
                                            (s16)(fx[i] * 1024.f), (s16)(fz[j] * 1024.f) };
    set_pass(b, P_ENAMEL, ENAMEL, ENAMEL_DK, false);
    set_pass(b, P_GOLD, GOLD, GOLD_DK, false);
    set_pass(b, P_SPEC, SPEC, SPEC, false);
    set_pass(b, P_TITLE, GOLD, GOLD_DK, false);
    set_pass(b, P_TSPEC, SPEC, SPEC, false);
    set_pass(b, P_FLOOR, STONE, STONE_DK, true);
    b->setup[0] = k64_rdpc_sync_pipe();
    b->setup[1] = k64_rdpc_sync_tile();
    b->setup[2] = k64_rdpc_set_tile(K64_FMT_CI, K64_SIZ_8, TW / 8, 0, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    b->setup[3] = k64_rdpc_set_tile(K64_FMT_CI, K64_SIZ_8, TW / 8, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0);
    b->shade[0] = k64_rdpc_sync_pipe();
    b->shade[1] = k64_rdpc_other_modes(OM2);
    b->shade[2] = k64_rdpc_combine(K64_CC_2C_SHADE);
    b->rays[0] = k64_rdpc_sync_pipe();
    b->rays[1] = k64_rdpc_other_modes(K64_OM_1C_XLU | K64_OM_RGB_DITHER(1));
    b->rays[2] = k64_rdpc_combine(K64_CC_SHADE);
    b->veil[0] = k64_rdpc_sync_pipe();
    b->veil[1] = k64_rdpc_other_modes(K64_OM_1C_XLU);
    b->veil[2] = k64_rdpc_combine(K64_CC_PRIM);
    b->veil[4] = k64_rdpc_fill_rect(0, 0, W << 2, H << 2);
  }
  k64_debugf("[logo3d] made in %u us\n", (unsigned)K64_US(k64_count() - t_make));

  k64_mat4_t proj, view, vpm, m, r, tr;
  k64_mat4_perspective(&proj, 40.f * K64_PI / 180.f, (float)W / H, 0.3f, 30.f);
  u32 start = k64_count(), frames = 0, cpu = 0;
  const k64_surface_t *shown = NULL;
  float skip_at = -1.f;
  for (;;) {
    u32 now = k64_count();
    bufs_t *b = &bufs[frames & 1];
    float t = (float)(u32)(now - start) / K64_COUNT_HZ;
    if (t >= T_END) break;
    float fade = (1.f - lfx_smooth((t - T_OUT) / (T_END - T_OUT))) * lfx_smooth(t / 0.5f);
    if (skip_at >= 0.f) {
      float k = 1.f - (t - skip_at) / SKIP_FADE;
      if (k <= 0.f) break;
      if (k < fade) fade = k;
    }
    k64_pad_poll_start();
    lfx_audio(fade);

    // camera: close and low beside the spinning coin, then back to the front
    float e = lfx_smooth(t / (T_HIT + 0.3f)), hit = t - T_HIT;
    float flash = hit > 0.f ? lfx_sat(1.f - hit / 0.6f) : 0.f;
    flash *= flash;
    k64_vec3_t eye = { -1.7f * (1.f - e), 0.55f + 0.8f * e, 2.7f + 2.5f * e };
    k64_mat4_lookat(&view, eye, (k64_vec3_t){ 0.f, 1.2f - 0.35f * e, 0.f }, (k64_vec3_t){ 0, 1, 0 });
    k64_mat4_mul(&vpm, &proj, &view);

    // coin: spins down to a sway
    float u = 1.f - lfx_sat(t / T_HIT), spin = -15.7f * u * u * (0.4f + 0.6f * u);
    if (hit > 0.f) spin = 0.42f * k64_sinf(hit * 1.9f) * lfx_sat(hit * 2.f);
    k64_vec3_t cp = { 0.f, 1.36f + 0.03f * k64_sinf(t * 2.f), 0.f };
    k64_mat4_t coin, fold;
    k64_mat4_rotate_y(&r, spin);
    k64_mat4_rotate_x(&m, -0.05f - 0.25f * u);
    k64_mat4_mul(&r, &r, &m);
    k64_mat4_translate(&tr, cp.x, cp.y, cp.z);
    k64_mat4_mul(&coin, &tr, &r);
    k64_vec3_t cz = { coin.m[2][0], coin.m[2][1], coin.m[2][2] };
    u32 back = k64_vec3_dot(cz, k64_vec3_sub(eye, cp)) < 0.f;
    // title: folds up from the floor
    float up = lfx_sat((hit + 0.1f) / 0.75f), over = 1.f - (1.f - up) * (1.f - up) * (1.f - 2.2f * up);
    k64_mat4_rotate_x(&r, -(1.f - over) * 0.5f * K64_PI);
    k64_mat4_translate(&tr, 0.f, 0.01f, 1.1f);
    k64_mat4_mul(&fold, &tr, &r);

    // matrices: object, and the same mirrored in the floor
    k64_mat4_t mirror, sc;
    k64_mat4_scale(&mirror, 1.f, -1.f, 1.f);
    k64_mat4_scale(&sc, 1.f / (CRAD * CU), 1.f / (CRAD * CU), 1.f / (CRAD * CU));
    k64_mat4_mul(&m, &coin, &sc);
    for (u32 k = 0; k < 4; k++) {
      if (k == 2) {
        k64_mat4_scale(&sc, TITLE_PX / CU, TITLE_PX / CU, TITLE_PX / CU);
        k64_mat4_mul(&m, &fold, &sc);
      }
      if (k & 1) k64_mat4_mul(&m, &mirror, &m);
      k64_mat4_mul(&r, &vpm, &m);
      k64_mtx_to_fixed(&b->mtx[k], &r);
    }
    k64_mat4_scale(&sc, 1.f / FU, 1.f / FU, 1.f / FU);
    k64_mat4_mul(&r, &vpm, &sc);
    k64_mtx_to_fixed(&b->mtx[M_WORLD], &r);

    // the light, and the palettes of every object in its pose
    float la = 0.7f - 1.75f * t;
    k64_vec3_t lp = { 1.75f * k64_sinf(la), 1.75f + 0.45f * k64_sinf(t * 1.6f), 1.75f * k64_cosf(la) };
    k64_vec3_t key = { -0.35f, 0.6f, 0.75f };                  // a dim fixed light keeps the shapes readable
    k64_vec3_t lc = k64_vec3_normalize(k64_vec3_sub(lp, cp));
    lc = k64_vec3_normalize((k64_vec3_t){ lc.x + key.x * 0.7f, lc.y + key.y * 0.7f, lc.z + key.z * 0.7f });
    lc = k64_mat4_mul_dir(&view, lc);
    k64_mat4_t cv, tv;
    k64_mat4_mul(&cv, &view, &coin);
    k64_mat4_mul(&tv, &view, &fold);
    float side = back ? -1.f : 1.f;
    lfx_light_t lt = { { col(&cv, 0, side), col(&cv, 1, -1.f), col(&cv, 2, side) }, lc, 0.03f, 0.5f, 0.55f, 0.f, 4 };
    lfx_light(b->tlut[P_ENAMEL], NULL, &lt);
    lt.amb = 0.02f + 0.3f * flash; lt.dif = 0.55f; lt.env = 0.85f; lt.spec = 1.f;
    lfx_light(b->tlut[P_GOLD], b->tlut[P_SPEC], &lt);
    for (u32 k = 0; k <= RIM; k++) {                           // reeded rim: normals lean left / right
      float a = k * (2.f * K64_PI / RIM), n = a + ((k & 1) ? 0.6f : -0.6f), sp;
      k64_vec3_t cx = col(&cv, 0, 1.f), cy = col(&cv, 1, 1.f);
      float c = k64_cosf(n), s = k64_sinf(n);
      float v = lfx_sat(lfx_tone(&lt, (k64_vec3_t){ cx.x * c + cy.x * s, cx.y * c + cy.y * s, cx.z * c + cy.z * s }, &sp));
      u8 rgb[3];
      for (u32 q = 0; q < 3; q++) {
        float g = GOLD_DK[q] + (GOLD[q] - GOLD_DK[q]) * v;
        rgb[q] = (u8)(g + (SPEC[q] - g) * lfx_sat(sp));
      }
      s16 x = (s16)((CRAD - 0.7f) * CU * k64_cosf(a)), y = (s16)((CRAD - 0.7f) * CU * k64_sinf(a));
      b->rim[2 * k] = (k64_vtx_t){ x, y, CHALF * CU, 0, rgb[0], rgb[1], rgb[2], 255, 0, 0 };
      b->rim[2 * k + 1] = (k64_vtx_t){ x, y, -CHALF * CU, 0, rgb[0], rgb[1], rgb[2], 255, 0, 0 };
    }
    lt.ax = (lfx_axes_t){ col(&tv, 0, 1.f), col(&tv, 1, -1.f), col(&tv, 2, 1.f) };
    lt.l = k64_vec3_normalize(k64_mat4_mul_dir(&view, k64_vec3_sub(lp, (k64_vec3_t){ 0.f, 0.2f, 0.4f })));
    lt.amb = 0.12f + 0.3f * flash;
    lfx_light(b->tlut[P_TITLE], b->tlut[P_TSPEC], &lt);
    lt.ax = (lfx_axes_t){ col(&view, 0, 1.f), col(&view, 2, 1.f), col(&view, 1, 1.f) };
    lt.l = k64_vec3_normalize(k64_mat4_mul_dir(&view, (k64_vec3_t){ lp.x, lp.y, lp.z - 0.5f }));
    lt.amb = 0.05f; lt.dif = 0.6f; lt.env = 0.3f;
    lfx_light(b->tlut[P_FLOOR], NULL, &lt);
    for (u32 k = 0; k < FN * FN; k++) {                        // light pool; alpha: how matt the floor is
      float dx = fx[k % FN] - lp.x, dz = fz[k / FN] - lp.z, d2 = dx * dx + dz * dz, far = lfx_sat((3.f - fz[k / FN]) / 14.f);
      u8 c = (u8)(255.f * lfx_sat(1.1f / (1.f + 0.42f * d2) + 0.35f * flash) * (1.f - far));
      b->floor[k].r = b->floor[k].g = b->floor[k].b = c;
      b->floor[k].a = (u8)(166.f - 60.f * far);
    }
    for (u32 k = 0; k < 12; k++) {                             // rays from behind the coin
      float a = k * (K64_PI / 6.f) + t * 0.22f, w = 0.10f + 0.05f * k64_sinf(k * 2.4f + t * 1.3f);
      float al = (0.16f + 0.10f * k64_sinf(k * 1.7f + t * 2.1f)) * e + 0.4f * flash;
      k64_vtx_t *v = &b->ray[k * 3];
      v[0] = (k64_vtx_t){ 0, (s16)(cp.y * FU), (s16)(-0.8f * FU), 0, 150, 190, 255, (u8)(255.f * lfx_sat(al)), 0, 0 };
      for (u32 q = 0; q < 2; q++) {
        float aa = a + (q ? w : -w);
        v[1 + q] = (k64_vtx_t){ (s16)(3.6f * FU * k64_cosf(aa)), (s16)((cp.y + 3.6f * k64_sinf(aa)) * FU), (s16)(-0.8f * FU), 0,
                                60, 110, 255, 0, 0, 0 };
      }
    }

    k64_vec3_t cs = { W / 2, H / 2, 0 }, ls = { -99, -99, 0 };
    k64_project(&cs, &vpm, cp, 0, 0, W, H);
    int seen = k64_project(&ls, &vpm, lp, 0, 0, W, H);
    float near = lfx_sat(1.7f - 0.16f * k64_vec3_len(k64_vec3_sub(eye, lp)));
    bool behind = lp.z < 0.f;
    u64 *sp = b->sprites;                                      // before the scene: halo (and the light, if behind)
    sp = lfx_sprite_mode(sp, glow);
    sp = lfx_sprite(sp, W, H, 0, cs.x, cs.y, 420.f, HALO, 0.75f + 0.25f * flash);
#define LIGHT_SPRITES if (seen) { \
      sp = lfx_sprite(sp, W, H, 0, ls.x, ls.y, 110.f * near, GLOW, 0.45f); \
      sp = lfx_sprite(sp, W, H, 0, ls.x, ls.y, 26.f * near, SPEC, 0.95f); \
      sp = lfx_sprite(sp, W, H, 1, ls.x, ls.y, 74.f * near, SPEC, 0.8f); }
    if (behind) LIGHT_SPRITES
    u32 n1 = (u32)(sp - b->sprites);
    u64 *s2 = sp;                                              // after it: light, flash, glints
    sp = lfx_sprite_mode(sp, glow);
    if (!behind) LIGHT_SPRITES
    if (flash > 0.f) {
      sp = lfx_sprite(sp, W, H, 0, cs.x, cs.y, 330.f, GLOW, 0.6f * flash);
      sp = lfx_sprite(sp, W, H, 1, cs.x + 26.f, cs.y - 34.f, 40.f + 210.f * flash, SPEC, lfx_sat(flash * 1.6f));
    }
    float gl = (hit - 0.9f) / 1.1f;                            // a glint runs along the title
    if (gl > 0.f && gl < 1.f)
      sp = lfx_sprite(sp, W, H, 1, 62.f + 196.f * gl, 178.f, 46.f * k64_sinf(gl * K64_PI), SPEC, 0.9f);
    u32 n2 = (u32)(sp - s2);
    K64_ASSERT((u32)(sp - b->sprites) <= K64_ARRAY_LEN(b->sprites));
    b->veil[3] = k64_rdpc_prim_color((u32)(255.f * (1.f - fade)), 0, 0);

    k64_kgfx_list_t l;
    k64_kgfx_begin(&l, b->list, K64_ARRAY_LEN(b->list));
    k64_kgfx_rdp(&l, b->sprites, n1 * 8);
    k64_kgfx_viewport(&l, &b->vp);
    k64_kgfx_mtx(&l, &b->mtx[M_WORLD]);
    k64_kgfx_rdp8(&l, b->rays, 24);
    k64_kgfx_geommode(&l, K64_TRI_SHADE, 0, 0);
    for (u32 k = 0; k < 36; k += 18) {
      k64_kgfx_vtx(&l, &b->ray[k], 18, 0);
      for (u32 q = 0; q < 18; q += 6) k64_kgfx_tri2(&l, q, q + 1, q + 2, q + 3, q + 4, q + 5);
    }
    for (u32 pass = 0; pass < 2; pass++) {                     // the mirror image, the floor, the objects
      bool mir = pass == 0;
      if (!mir) {
        k64_kgfx_mtx(&l, &b->mtx[M_WORLD]);
        k64_kgfx_rdp8(&l, &b->pass[P_FLOOR], sizeof(pass_t));
        k64_kgfx_rdp8(&l, fl, 48);
        k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_TEX, 0, 0);
        for (u32 j = 0; j + 1 < FN; j++) {
          k64_kgfx_vtx(&l, &b->floor[j * FN], 2 * FN, 0);
          for (u32 i = 0; i + 1 < FN; i++) k64_kgfx_tri2(&l, i, i + 1, i + FN + 1, i, i + FN + 1, i + FN);
        }
      }
      k64_kgfx_mtx(&l, &b->mtx[mir ? M_COIN_R : M_COIN]);
      k64_kgfx_rdp8(&l, b->shade, 24);
      k64_kgfx_geommode(&l, K64_TRI_SHADE, 0, mir ? K64_KGFX_CULL_FRONT : K64_KGFX_CULL_BACK);
      for (u32 k = 0; k < RIM; k += 12) {
        k64_kgfx_vtx(&l, &b->rim[2 * k], 26, 0);
        for (u32 q = 0; q < 24; q += 2) k64_kgfx_tri2(&l, q, q + 1, q + 3, q, q + 3, q + 2);
      }
      k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_TEX, 0, 0);
      k64_kgfx_rdp8(&l, b->setup, 32);
      k64_kgfx_vtx(&l, b->face[back], 15, 0);
      draw_map(&l, &b->pass[P_ENAMEL], &enamel);
      draw_map(&l, &b->pass[P_GOLD], &gold[back]);
      draw_map(&l, &b->pass[P_SPEC], &gold[back]);
      if (up > 0.f) {
        k64_kgfx_mtx(&l, &b->mtx[mir ? M_TITLE_R : M_TITLE]);
        k64_kgfx_vtx(&l, b->title, 10, 0);
        draw_map(&l, &b->pass[P_TITLE], &title);
        draw_map(&l, &b->pass[P_TSPEC], &title);
      }
    }
    k64_kgfx_rdp(&l, s2, n2 * 8);
    if (fade < 0.999f) k64_kgfx_rdp8(&l, b->veil, 40);
    k64_kgfx_end(&l);
    k64_dcache_writeback(b, sizeof *b);
    k64_pad_poll_end();
    cpu += k64_count() - now;
    if (shown) finish(shown);                                  // the previous frame, drawn meanwhile
    shown = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, shown->width, shown->height, shown->pixels, NULL);
    k64_rdp_clear(k64_rgba16(0, 0, 8, 255) * 0x10001u, false);
    k64_kgfx_run(&l);
    frames++;
    if (skip_at < 0.f && (k64_pads[0].pressed & (K64_PAD_START | K64_PAD_A | K64_PAD_B))) skip_at = t;
  }
  if (shown) finish(shown);
  if (!frames) frames = 1;
  k64_debugf("[logo3d] %u frames, cpu avg %u us, list overflow %u\n", (unsigned)frames,
             (unsigned)(K64_US(cpu) / frames), (unsigned)k64_kgfx_overflow_count());
  k64_rdp_wait_idle();
  k64_audio_stop();
  k64_tex_tmem_forget();
  k64_rmode_forget();
  k64_mem_init();
}
