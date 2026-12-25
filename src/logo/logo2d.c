// kestrel64-sdk — the 2D boot logo: a dark enamel plate with the kestrel and the title struck in
// gold relief, lit per pixel by a light that flies over it. No assets, no microcode: the relief
// is computed at boot (logo_fx.c) and drawn with prebuilt RDP lists.
//
//   relief       CI8 texel = surface normal; the TLUT is the lighting of each normal, rewritten
//                once per frame: every pixel gets its own diffuse + specular
//   light        a CI4 light map (16 screen pixels per texel, bilinear) on the second tile, through
//                the same TLUT: a point light with falloff, moved by the tile offset alone and
//                widened by its 16 palette entries
//   passes       plate; shadow (the relief's mask, away from the light); gold; highlights (white,
//                alpha = specular x light map); glow and star sprites
#include <k64/k64.h>
#include <k64/logo.h>
#include "logo_fx.h"
#include "logo2d_data.h"

#define W 320
#define H 240
#define CW 64                        // a chunk: 64 x 24 CI8 = 1.5 KB, + 512 B of light map
#define CH 24
#define NCX (W / CW)
#define NCY (H / CH)
#define TMEM_LMAP (CW * CH / 8)
#define BASE 512                     // texture space origin (keeps tile offsets positive)
#define BIRD 146
#define BX 87
#define BY 14
#define CX 160.f                     // centre of the rays
#define CY 88.f
#define TY 188

#define T_HIT 1.55f                  // the light is over the bird
#define T_OUT 4.1f
#define T_END 4.7f
#define SKIP_FADE 0.3f

static const u8 GOLD[3] = { 255, 178, 48 }, GOLD_DK[3] = { 44, 14, 6 }, PLATE[3] = { 70, 124, 214 },
                PLATE_DK[3] = { 3, 5, 14 }, SPEC[3] = { 255, 246, 214 }, GLOW[3] = { 255, 214, 140 };
// D major, rising; the last chord lands with the title
static const lfx_note_t NOTES[] = {
  { 0.35f, 146.83f, 0.10f }, { 1.50f, 587.33f, 0.20f }, { 1.53f, 293.66f, 0.16f }, { 1.95f, 880.f, 0.12f },
  { 2.30f, 1174.7f, 0.11f }, { 2.62f, 1480.f, 0.09f }, { 2.64f, 440.f, 0.09f },
};

static lfx_map_t plate, relief;
static u16 *tl_plate, *tl_gold, *tl_spec;
static u8 *lmap, *glow, *star;
typedef struct { u8 cx, cy, x0, x1, y0, y1; } chunk_t;     // x, y: the used part, in the chunk
static chunk_t gold[NCX * NCY];
static u32 ngold;
static u64 *l_plate, *l_gold, *l_shadow;
static u32 n_plate, n_gold, n_shadow;

// Plate: sun rays as alternating facets around the bird, engraved rings, hammered grain.
static void make_plate(void) {
  u32 rng = 0x4B36u;
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      float dx = x + 0.5f - CX, dy = y + 0.5f - CY, r = k64_sqrtf(dx * dx + dy * dy) + 0.01f;
      float a = k64_atan2f(dy, dx) * (24.f / K64_PI) + 48.f, f = a - (int)a;
      float t = ((int)a & 1) ? 0.34f : -0.34f, n = 0.f;     // slope across the ray
      (void)f;
      if (r < 84.f) t = 0.f;
      if (r > 84.f && r < 90.f) { n = r < 87.f ? 0.9f : -0.9f; t = 0.f; }
      else if (r > 92.f && r < 95.f) { n = r < 93.5f ? -0.6f : 0.6f; t = 0.f; }
      rng = rng * 1664525u + 1013904223u;
      float g1 = ((rng >> 24) - 128.f) * 0.0007f, g2 = (((rng >> 16) & 255) - 128.f) * 0.0007f;
      dx /= r; dy /= r;
      plate.px[y * W + x] = lfx_normal(dx * n - dy * t + g1, dy * n + dx * t + g2, (u32)x, (u32)y);
    }
}

static u64 *mode(u64 *p, const u16 *tlut) {                // tiles and TLUT shared by the passes
  *p++ = k64_rdpc_sync_pipe();
  *p++ = k64_rdpc_sync_tile();
  *p++ = k64_rdpc_sync_load();
  *p++ = k64_rdpc_tex_image(K64_FMT_RGBA, K64_SIZ_16, 1, K64_PHYS(tlut));
  *p++ = k64_rdpc_set_tile(0, 0, 0, 0x100, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0);
  *p++ = k64_rdpc_load_tlut(7, 0, 255);
  *p++ = k64_rdpc_sync_tile();
  return p;
}

// Load + rectangle of one chunk of `m`: s, t = screen position + BASE on both tiles.
static u64 *chunk(u64 *p, const chunk_t *c) {
  u32 x = c->cx * CW, y = c->cy * CH;
  *p++ = k64_rdpc_sync_load();
  *p++ = k64_rdpc_load_tile(7, x << 2, y << 2, (x + CW - 1) << 2, (y + CH - 1) << 2);
  *p++ = k64_rdpc_sync_tile();
  *p++ = k64_rdpc_tile_size(0, (BASE + x) << 2, (BASE + y) << 2, (BASE + x + CW - 1) << 2, (BASE + y + CH - 1) << 2);
  *p++ = k64_rdpc_tex_rect0(0, (x + c->x0) << 2, (y + c->y0) << 2, (x + c->x1) << 2, (y + c->y1) << 2);
  *p++ = k64_rdpc_tex_rect1((s16)((BASE + x + c->x0) << 5), (s16)((BASE + y + c->y0) << 5), 1 << 10, 1 << 10);
  *p++ = k64_rdpc_sync_pipe();
  return p;
}

static u64 *map_head(u64 *p, const lfx_map_t *m) {
  *p++ = k64_rdpc_tex_image(K64_FMT_CI, K64_SIZ_8, W, K64_PHYS(m->px));
  *p++ = k64_rdpc_set_tile(K64_FMT_CI, K64_SIZ_8, CW / 8, 0, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0);
  *p++ = k64_rdpc_set_tile(K64_FMT_CI, K64_SIZ_8, CW / 8, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0);
  return p;
}

static void make_lists(void) {
  u64 *p = l_plate = k64_mem_alloc(K64_ZONE_HEAP, (NCX * NCY * 7 + 4) * 8 * 3, 16);
  p = map_head(p, &plate);
  for (u8 cy = 0; cy < NCY; cy++)
    for (u8 cx = 0; cx < NCX; cx++) p = chunk(p, &(chunk_t){ cx, cy, 0, CW, 0, CH });
  n_plate = (u32)(p - l_plate);
  p += n_plate & 1;
  l_gold = p;
  p = map_head(p, &relief);
  for (u8 cy = 0; cy < NCY; cy++)
    for (u8 cx = 0; cx < NCX; cx++) {
      chunk_t c = { cx, cy, CW, 0, CH, 0 };
      for (u8 y = 0; y < CH; y++)
        for (u8 x = 0; x < CW; x++)
          if (relief.px[(cy * CH + y) * W + cx * CW + x] != LFX_NONE) {
            if (x < c.x0) c.x0 = x;
            if (x >= c.x1) c.x1 = (u8)(x + 1);
            if (y < c.y0) c.y0 = y;
            if (y >= c.y1) c.y1 = (u8)(y + 1);
          }
      if (!c.x1) continue;
      gold[ngold++] = c;
      p = chunk(p, &c);
    }
  n_gold = (u32)(p - l_gold);
  p += n_gold & 1;
  l_shadow = p;                                            // a copy: its rectangles move
  for (u32 i = 0; i < n_gold; i++) p[i] = l_gold[i];
  n_shadow = n_gold;
  k64_dcache_writeback(l_plate, (u32)((u8 *)(p + n_shadow) - (u8 *)l_plate));
}

static void shadow_at(int dx, int dy) {
  for (u32 i = 0; i < ngold; i++) {
    const chunk_t *c = &gold[i];
    int x0 = c->cx * CW + c->x0 + dx, y0 = c->cy * CH + c->y0 + dy;
    l_shadow[3 + i * 7 + 4] = k64_rdpc_tex_rect0(0, (u32)x0 << 2, (u32)y0 << 2, (u32)(x0 + c->x1 - c->x0) << 2,
                                                 (u32)(y0 + c->y1 - c->y0) << 2);
  }
  k64_dcache_writeback(l_shadow, n_shadow * 8);
}

// The light: across the plate, over the bird, down and along the title, up to its rest place.
static void light_at(float t, float *x, float *y, float *z) {
  static const float key[][4] = {                          // t, x, y, height
    { 0.f, -70, 40, 40 }, { 0.8f, 60, 30, 45 }, { T_HIT, 178, 62, 70 }, { 2.1f, 40, 178, 60 }, { 2.9f, 290, 170, 60 },
    { 3.6f, 214, 30, 110 }, { 9.f, 214, 30, 110 },
  };
  u32 i = 1;
  while (i < K64_ARRAY_LEN(key) - 1 && t > key[i][0]) i++;
  float u = lfx_smooth((t - key[i - 1][0]) / (key[i][0] - key[i - 1][0]));
  *x = key[i - 1][1] + (key[i][1] - key[i - 1][1]) * u;
  *y = key[i - 1][2] + (key[i][2] - key[i - 1][2]) * u;
  *z = key[i - 1][3] + (key[i][3] - key[i - 1][3]) * u;
}

void k64_logo2d_play(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2,
                                         .dither_filter = true });
  k64_rdp_init();
  lfx_audio_start(NOTES, K64_ARRAY_LEN(NOTES), 0.1f, T_HIT + 0.15f);
  u32 t_make = k64_count();
  plate = (lfx_map_t){ k64_mem_alloc(K64_ZONE_TEX, W * H, 16), W, H };
  relief = (lfx_map_t){ k64_mem_alloc(K64_ZONE_TEX, W * H, 16), W, H };
  u8 *cov = k64_mem_alloc(K64_ZONE_HEAP, W * H, 16);
  for (u32 i = 0; i < W * H; i++) { cov[i] = 0; relief.px[i] = LFX_NONE; }
  lfx_bird(cov, W, H, BX, BY, BIRD);
  lfx_title(cov, W, (W - LOGO2D_TITLE_W) / 2, TY);
  lfx_emboss(&relief, cov, 0, TY - 6, 13.f, 0.75f);
  lfx_emboss(&relief, cov, TY - 6, H, 3.f, 1.f);
  make_plate();
  // the light map: distance to the light, 16 levels, 16 px per texel
  lmap = k64_mem_alloc(K64_ZONE_TEX, 512, 16);
  for (int y = 0; y < 32; y++)
    for (int x = 0; x < 32; x++) {
      float d = 1.f - k64_sqrtf((x - 16.f) * (x - 16.f) + (y - 16.f) * (y - 16.f)) / 15.f;
      u8 v = (u8)(lfx_sat(d) * 15.f + 0.5f), *o = &lmap[y * 16 + x / 2];
      *o = (u8)((x & 1) ? (*o & 0xF0) | v : v << 4);
    }
  glow = k64_mem_alloc(K64_ZONE_TEX, 2048, 16);
  star = glow + 1024;
  lfx_glow(glow, star);
  tl_plate = k64_mem_alloc(K64_ZONE_TEX, 512 * 3, 16);
  tl_gold = tl_plate + 256;
  tl_spec = tl_gold + 256;
  ngold = 0;
  make_lists();
  k64_dcache_writeback(plate.px, W * H);
  k64_dcache_writeback(relief.px, W * H);
  k64_dcache_writeback(lmap, 512);
  k64_dcache_writeback(glow, 2048);
  u64 *cmd = k64_mem_alloc(K64_ZONE_HEAP, 128 * 8, 16);
  k64_debugf("[logo2d] made in %u us\n", (unsigned)K64_US(k64_count() - t_make));

  u32 start = k64_count(), frames = 0, busy = 0;
  float skip_at = -1.f;
  for (;;) {
    u32 now = k64_count();
    float t = (float)(u32)(now - start) / K64_COUNT_HZ;
    if (t >= T_END) break;
    float fade = 1.f - lfx_smooth((t - T_OUT) / (T_END - T_OUT));
    if (skip_at >= 0.f) {
      float k = 1.f - (t - skip_at) / SKIP_FADE;
      if (k <= 0.f) break;
      if (k < fade) fade = k;
    }
    k64_pad_poll_start();
    lfx_audio(fade);

    // light: position, direction at the middle of the bird / title, reach
    float lx, ly, lz;
    light_at(t, &lx, &ly, &lz);
    float hit = t - T_HIT, flash = hit > 0.f ? lfx_sat(1.f - hit / 0.5f) : 0.f;
    float open = lfx_smooth((t - 2.7f) / 0.9f);            // the whole plate lights up at the end
    float fy = CY + 40.f * lfx_smooth((ly - CY) / 60.f);
    k64_vec3_t l = k64_vec3_normalize((k64_vec3_t){ lx - CX, fy - ly, lz });
    static const lfx_axes_t ax = { { 1, 0, 0 }, { 0, -1, 0 }, { 0, 0, 1 } };
    lfx_light(tl_plate, NULL, &(lfx_light_t){ ax, l, 0.05f, 0.62f, 0.f, 0.f, 0 });
    lfx_light(tl_gold, tl_spec, &(lfx_light_t){ ax, l, 0.f, 0.62f, 0.7f, 0.9f, 4 });
    float gain = lfx_smooth(t / 0.5f) * fade * (1.f + 0.8f * flash * flash);
    for (u32 k = 0; k < 16; k++) {
      float v = k / 15.f, a = lfx_sat((v * v * (1.f - open) + open * (0.35f + 0.65f * v)) * gain * 1.25f);
      u32 i = (u32)(a * 255.f);
      tl_plate[LFX_LMAP + k] = tl_gold[LFX_LMAP + k] = tl_spec[LFX_LMAP + k] = (u16)(i << 8 | i);
    }
    k64_dcache_writeback(tl_plate, 512 * 3);
    shadow_at((int)(-l.x * 9.f), (int)(5.f + l.y * 6.f));

    const k64_surface_t *fb = k64_display_acquire();
    u32 t_draw = k64_count();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, NULL);
    u64 om = K64_OM_CYCLE_2 | K64_OM_TLUT | K64_OM_TLUT_IA | K64_OM_SAMPLE_BILINEAR | K64_OM_BILERP0 | K64_OM_BILERP1
             | K64_OM_RGB_DITHER(1) | K64_OM_ALPHA_DITHER(3) | K64_OM_FORCE_BLEND;
    u64 xlu = K64_OM_IMAGE_READ | K64_OM_BLEND(K64_BL_IN, K64_BL_A_ZERO, K64_BL_IN, K64_BL_B_ONE,
                                               K64_BL_IN, K64_BL_A_IN, K64_BL_MEM, K64_BL_B_1MA);
    // tone = relief x light map; colour = dark + (bright - dark) * tone
// alpha = the texel's (coverage), or that times PRIM / the light map
#define CC_TONE_(aa, ac, ad) K64_CC(CC_TEX0, CC_ZERO, CC_TEX1, CC_D_ZERO, aa, CA_ZERO, ac, ad, \
                                   CC_PRIM, CC_ENV, CC_COMB, CC_ENV, CA_ZERO, CA_ZERO, CA_ZERO, CA_COMB)
#define CC_TONE(...) CC_TONE_(__VA_ARGS__)
#define A_TEX CA_ZERO, CA_ZERO, CA_TEX0
    u64 *p = cmd;
    // light map in TMEM once; its tile offset puts it on the light
    *p++ = k64_rdpc_sync_pipe();
    *p++ = k64_rdpc_sync_load();
    *p++ = k64_rdpc_tex_image(K64_FMT_CI, K64_SIZ_8, 16, K64_PHYS(lmap));
    *p++ = k64_rdpc_set_tile(K64_FMT_CI, K64_SIZ_8, 2, TMEM_LMAP, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    *p++ = k64_rdpc_load_tile(7, 0, 0, 15 << 2, 31 << 2);
    *p++ = k64_rdpc_sync_tile();
    *p++ = k64_rdpc_set_tile(K64_FMT_CI, K64_SIZ_4, 2, TMEM_LMAP, 1, 15, 1, 0, 0, 4, 1, 0, 0, 4);
    u32 sl = (u32)(((lx + BASE) / 16.f - 16.f) * 4.f), tl = (u32)(((ly + BASE) / 16.f - 16.f) * 4.f);
    *p++ = k64_rdpc_tile_size(1, sl, tl, sl + 31 * 4, tl + 31 * 4);
    p = mode(p, tl_plate);
    *p++ = k64_rdpc_other_modes(om | K64_OM_BLEND(K64_BL_IN, K64_BL_A_ZERO, K64_BL_IN, K64_BL_B_ONE,
                                                  K64_BL_IN, K64_BL_A_ZERO, K64_BL_IN, K64_BL_B_ONE));
    *p++ = k64_rdpc_combine(CC_TONE(A_TEX));
    *p++ = k64_rdpc_prim_color(lfx_rgba(PLATE, 1.f, 1.f), 0, 0);
    *p++ = k64_rdpc_env_color(lfx_rgba(PLATE_DK, gain > 1.f ? 1.f : gain, 1.f));
    u32 n0 = (u32)(p - cmd);
    p += n0 & 1;
    // shadow: the mask, black
    u64 *c1 = p;
    p = mode(p, tl_gold);
    *p++ = k64_rdpc_other_modes(om | xlu);
    *p++ = k64_rdpc_combine(CC_TONE(CA_TEX0, CA_PRIM, CA_ZERO));
    static const u8 black[3];
    *p++ = k64_rdpc_prim_color(lfx_rgba(black, 0.f, 0.6f), 0, 0);
    *p++ = k64_rdpc_env_color(0);
    u32 n1 = (u32)(p - c1);
    p += n1 & 1;
    u64 *c2 = p;
    *p++ = k64_rdpc_sync_pipe();
    *p++ = k64_rdpc_combine(CC_TONE(A_TEX));
    *p++ = k64_rdpc_prim_color(lfx_rgba(GOLD, 1.f, 1.f), 0, 0);
    *p++ = k64_rdpc_env_color(lfx_rgba(GOLD_DK, gain > 1.f ? 1.f : gain, 1.f));
    u32 n2 = (u32)(p - c2);
    u64 *c3 = p;
    p = mode(p, tl_spec);
    *p++ = k64_rdpc_combine(CC_TONE(CA_TEX0, CA_TEX1, CA_ZERO));
    *p++ = k64_rdpc_prim_color(lfx_rgba(SPEC, 1.f, 1.f), 0, 0);
    *p++ = k64_rdpc_env_color(lfx_rgba(SPEC, 1.f, 1.f));
    u32 n3 = (u32)(p - c3);
    p += (u32)(p - cmd) & 1;
    // sprites: glow on tile 0, star on tile 1
    u64 *c4 = p;
    p = lfx_sprite_mode(p, glow);
    float on = lfx_smooth(t / 0.4f) * fade * (1.f - 0.75f * open), fl = flash * flash * fade;
    p = lfx_sprite(p, W, H, 0, lx, ly, 150.f, GLOW, 0.30f * on);
    p = lfx_sprite(p, W, H, 0, lx, ly, 34.f, SPEC, 0.8f * on * (1.f - open));
    p = lfx_sprite(p, W, H, 1, lx, ly, 60.f + 200.f * fl, SPEC, (0.55f + fl) * on);
    // glints left on the metal as the light passes
    static const float glint[][3] = { { 203, 60, 1.62f }, { 96, 22, 1.2f }, { 71, 191, 2.2f }, { 176, 206, 2.55f },
                                      { 252, 190, 2.85f }, { 203, 60, 3.3f } };
    for (u32 k = 0; k < K64_ARRAY_LEN(glint); k++) {
      float u = (t - glint[k][2]) / 0.55f;
      if (u > 0.f && u < 1.f) { u = k64_sinf(u * K64_PI); p = lfx_sprite(p, W, H, 1, glint[k][0], glint[k][1], 12.f + 34.f * u, SPEC, u * fade); }
    }
    k64_dcache_writeback(cmd, 128 * 8);
    u32 n4 = (u32)(p - c4);
    K64_ASSERT((u32)(p - cmd) <= 128);

    k64_rdp_exec(cmd, n0);
    k64_rdp_exec(l_plate, n_plate);
    k64_rdp_exec(c1, n1);
    k64_rdp_exec(l_shadow, n_shadow);
    k64_rdp_exec(c2, n2);
    k64_rdp_exec(l_gold, n_gold);
    k64_rdp_exec(c3, n3);
    k64_rdp_exec(l_gold, n_gold);
    k64_rdp_exec(c4, n4);
    k64_rdp_forget();
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    busy += k64_count() - t_draw;
    frames++;
    k64_display_show(fb);
    if (skip_at < 0.f && (k64_pads[0].pressed & (K64_PAD_START | K64_PAD_A | K64_PAD_B))) skip_at = t;
  }
  k64_debugf("[logo2d] %u frames, draw avg %u us\n", (unsigned)frames, (unsigned)(K64_US(busy) / (frames ? frames : 1)));
  k64_rdp_wait_idle();
  k64_audio_stop();
  k64_tex_tmem_forget();
  k64_rmode_forget();
  k64_mem_init();
}
