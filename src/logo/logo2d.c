// kestrel64-sdk — the 2D boot logo: a showcase of the k2d microcode (k64/k2d.h) in a few KB of
// ROM. Everything is made at boot from tools/k64logo.py c2d data (logo2d_data.h): the kestrel
// silhouette is rasterized into 32 x 32 CI8 tiles, the title is an I4 glyph atlas.
//
//   background   k2d blit list: one dithered FILL rect per row (FILLCOLOR + FILL records)
//   stars        k2d sprites, additive, palette twinkle (K64_SPR_COLOR), parallax drift
//   bird         k2d blit list: the tiles fly in from off screen (clipped by the RSP), each a
//                few rects from one TMEM load (COPY); an XLU shadow of the same tiles under
//                them; a TLUT animated per frame (light, outline, glint sweep, flash, fade)
//   sparkles     k2d sprites, tinted, burst from the outline
//   title        k2d sprites from the I4 atlas: the letters scale in (3x -> 1x), tinted
//
// Audio: a whoosh while the tiles fly and a chime when the bird is whole (CPU synth).
#include <k64/k64.h>
#include <k64/logo.h>
#include <k64/k2d.h>
#include "logo2d_data.h"

#define W 320
#define H 240
#define ARATE 22050
#define AFRAMES 1472
#define BW 128                       // bird bitmap: 4 x 4 tiles of 32 x 32
#define NT ((BW / 32) * (BW / 32))
#define BX ((W - BW) / 2)            // bird home (top-left)
#define BY 30
#define TY 172                       // title top
#define NSTAR 120
#define NSPARK 40
#define MAXREC 512
#define LISTW 4096                   // RDP words of the two blit lists
#define TMEM_TLUT 0x100              // TMEM word address of the TLUT (upper half)
#define TILE_TLUT 6

#define T_ASM 2.2f                   // the bird is whole
#define T_OUT 4.7f                   // fade out
#define T_END 5.3f
#define SKIP_FADE 0.3f

typedef struct { u8 *tex; u32 halves; u16 c[8]; u8 n, split, tx, ty; float delay, ang; } tile_t;
typedef struct { float x, y, v; u16 scale; u8 cell, ph; } star_t;
typedef struct { float x, y, vx, vy, life; } spark_t;

static tile_t tiles[NT];
static u32 ntiles;
static u16 *tlut, *tlut_shadow;
static k64_k2d_blit_t *recs;
static u64 *list;
static k64_k2d_blitjob_t job;
static k64_kgfx_sprites_t *batch;
static k64_tex_t star_tex, title_tex;
static star_t stars[NSTAR];
static spark_t sparks[NSPARK];
static s16 rim_xy[256][2];
static u32 nrim;
static u32 rng = 0x4B455354u;

static u32 rnd(u32 n) { rng = rng * 1664525u + 1013904223u; return (rng >> 8) % n; }
static float frnd(void) { return (float)rnd(65536) / 65536.f; }
static float smooth(float x) { x = k64_clampf(x, 0.f, 1.f); return x * x * (3.f - 2.f * x); }
static u8 c8(float v) { return (u8)(v < 0 ? 0 : v > 255 ? 255 : v); }
static u32 rgba32(float r, float g, float b, float a) {
  return (u32)c8(r) << 24 | (u32)c8(g) << 16 | (u32)c8(b) << 8 | c8(a);
}
static void put64(u32 *w, u64 v) { w[0] = (u32)(v >> 32); w[1] = (u32)v; }

// ---- bird: polygon -> CI8 tiles -------------------------------------------------------------
// Index 0 transparent, 1..201 interior (by diagonal: the light and the glint run along it),
// 224..254 outline, 255 eye.
static void make_bird(void) {
  u8 *cnt = k64_mem_alloc(K64_ZONE_HEAP, BW * BW, 16);
  u8 *pix = k64_mem_alloc(K64_ZONE_HEAP, BW * BW, 16);
  for (u32 i = 0; i < BW * BW; i++) cnt[i] = 0;
  const float bw = LOGO2D_BOX_X1 - LOGO2D_BOX_X0, bh = LOGO2D_BOX_Y1 - LOGO2D_BOX_Y0;
  const float s = (BW - 4) / (bw > bh ? bw : bh);
  const float ox = (BW - bw * s) * 0.5f, oy = (BW - bh * s) * 0.5f;
  // 2 x 2 samples per pixel, even-odd scanline fill
  for (u32 sy = 0; sy < 2 * BW; sy++) {
    float Y = LOGO2D_BOX_Y0 + ((sy + 0.5f) * 0.5f - oy) / s;
    float xs[48];
    u32 nx = 0;
    for (u32 i = 0; i < LOGO2D_NPTS; i++) {
      const u16 *p = logo2d_shape[i], *q = logo2d_shape[i + 1 == LOGO2D_NPTS ? 0 : i + 1];
      float x0 = p[0] * 0.5f, y0 = p[1] * 0.5f, x1 = q[0] * 0.5f, y1 = q[1] * 0.5f;
      if ((y0 <= Y) == (y1 <= Y) || nx == 48) continue;
      float X = x0 + (Y - y0) * (x1 - x0) / (y1 - y0);
      float sx = ((X - LOGO2D_BOX_X0) * s + ox) * 2.f;
      u32 k = nx++;
      while (k && xs[k - 1] > sx) { xs[k] = xs[k - 1]; k--; }
      xs[k] = sx;
    }
    for (u32 i = 0; i + 1 < nx; i += 2) {
      int a = (int)k64_floorf(xs[i] + 0.5f), b = (int)k64_floorf(xs[i + 1] + 0.5f);
      if (a < 0) a = 0;
      if (b > 2 * BW) b = 2 * BW;
      for (int x = a; x < b; x++) cnt[(sy >> 1) * BW + (x >> 1)]++;
    }
  }
  const float ex = (LOGO2D_EYE_X - LOGO2D_BOX_X0) * s + ox, ey = (LOGO2D_EYE_Y - LOGO2D_BOX_Y0) * s + oy;
  const float er = LOGO2D_EYE_R * s + 0.4f;
#define IN(xx, yy) ((xx) >= 0 && (xx) < BW && (yy) >= 0 && (yy) < BW && cnt[(yy) * BW + (xx)] >= 2)
  nrim = 0;
  for (int y = 0; y < BW; y++)
    for (int x = 0; x < BW; x++) {
      u8 *o = &pix[y * BW + x];
      if (!IN(x, y)) { *o = 0; continue; }
      u32 d = (u32)(x + y);
      float dx = x + 0.5f - ex, dy = y + 0.5f - ey;
      if (dx * dx + dy * dy <= er * er) *o = 255;
      else if (!IN(x - 1, y) || !IN(x + 1, y) || !IN(x, y - 1) || !IN(x, y + 1)) {
        *o = (u8)(224 + d * 30 / (2 * BW - 2));
        if (nrim < 256 && (x * 7 + y * 3) % 5 == 0) { rim_xy[nrim][0] = (s16)x; rim_xy[nrim][1] = (s16)y; nrim++; }
      } else *o = (u8)(1 + d * 200 / (2 * BW - 2));
    }
#undef IN
  // tiles: 32 x 32 texels each, empty ones dropped; per 4-row band one rect over the texels
  // used (4-px cells), equal neighbours merged, never across row 16
  u8 *tex = k64_mem_alloc(K64_ZONE_TEX, NT * 1024, 16);
  ntiles = 0;
  for (u32 ty = 0; ty < BW / 32; ty++)
    for (u32 tx = 0; tx < BW / 32; tx++) {
      tile_t *t = &tiles[ntiles];
      u8 *d = tex + ntiles * 1024;
      t->n = t->split = 0;
      t->halves = 0;
      for (u32 band = 0; band < 8; band++) {
        int x0 = 32, x1 = -1;
        for (u32 r = band * 4; r < band * 4 + 4; r++)
          for (u32 c = 0; c < 32; c++) {
            u8 v = pix[(ty * 32 + r) * BW + tx * 32 + c];
            d[r * 32 + c] = v;
            if (v) {
              if ((int)c < x0) x0 = (int)c;
              if ((int)c > x1) x1 = (int)c;
            }
          }
        if (x1 < 0) continue;
        u16 rc = (u16)(band | band << 4 | (u32)(x0 >> 2) << 8 | (u32)(x1 >> 2) << 12);
        u16 *prev = t->n ? &t->c[t->n - 1] : 0;
        if (prev && band != 4 && (*prev & 0xFF00) == (rc & 0xFF00) && ((*prev >> 4) & 15) == band - 1)
          *prev = (u16)((*prev & ~0xF0u) | band << 4);
        else
          t->c[t->n++] = rc;
        if (band < 4) t->split = t->n;
        t->halves |= band < 4 ? 1u : 2u;
      }
      if (!t->n) continue;
      t->tex = d;
      t->tx = (u8)tx; t->ty = (u8)ty;
      ntiles++;
    }
  k64_dcache_writeback(tex, NT * 1024);
  // flight order: shuffled, alternate swirl
  u8 ord[NT];
  for (u32 i = 0; i < ntiles; i++) ord[i] = (u8)i;
  for (u32 i = ntiles; i > 1; i--) { u32 j = rnd(i); u8 x = ord[i - 1]; ord[i - 1] = ord[j]; ord[j] = x; }
  for (u32 i = 0; i < ntiles; i++) {
    tiles[ord[i]].delay = 0.2f + 1.05f * i / (ntiles > 1 ? ntiles - 1 : 1);
    tiles[ord[i]].ang = (i & 1) ? 1.2f : -1.2f;
  }
}

// ---- small textures ------------------------------------------------------------------------
// 16 x 8 RGBA16: a soft dot (cell 0) and a four-point sparkle (cell 1).
static void make_star_tex(void) {
  u16 *px = k64_mem_alloc(K64_ZONE_TEX, 16 * 8 * 2, 16);
  for (u32 y = 0; y < 8; y++)
    for (u32 x = 0; x < 16; x++) {
      float dx = (float)(x & 7) - 3.5f, dy = (float)y - 3.5f, b;
      if (x < 8) {
        b = 1.f - k64_sqrtf(dx * dx + dy * dy) / 3.8f;
        b = b > 0 ? b * b : 0;
      } else {
        float ax = k64_fabsf(dx), ay = k64_fabsf(dy);
        float h = ay < 1.f ? 1.f - ax / 4.2f : 0, v = ax < 1.f ? 1.f - ay / 4.2f : 0;
        b = h > v ? h : v;
      }
      px[y * 16 + x] = b > 0.06f ? k64_rgba16(c8(255 * b), c8(255 * b), c8(255 * b), 255) : 0;
    }
  k64_dcache_writeback(px, 16 * 8 * 2);
  star_tex = (k64_tex_t){ .width = 16, .height = 8, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_16,
                          .line_bytes = 32, .tmem_line = 4, .pixels = px };
  title_tex = (k64_tex_t){ .width = LOGO2D_ATLAS_W, .height = LOGO2D_ATLAS_H, .fmt = K64_FMT_I,
                           .siz = K64_SIZ_4, .line_bytes = LOGO2D_ATLAS_W / 2,
                           .tmem_line = LOGO2D_ATLAS_W / 16, .pixels = logo2d_atlas };
}

static void make_stars(void) {
  for (u32 i = 0; i < NSTAR; i++) {
    star_t *s = &stars[i];
    float z = frnd();                                  // depth: far stars small, slow, dim
    s->x = (float)rnd(W + 16) - 8; s->y = (float)rnd(H);
    s->v = 2.f + 14.f * z * z;
    s->scale = (u16)(96 + z * 200);
    s->cell = (u8)(rnd(9) == 0);
    s->ph = (u8)rnd(256);
  }
}

// ---- TLUTs ---------------------------------------------------------------------------------
static void make_tluts(void) {
  tlut = k64_mem_alloc(K64_ZONE_TEX, 512, 16);
  tlut_shadow = k64_mem_alloc(K64_ZONE_TEX, 512, 16);
  for (u32 i = 0; i < 256; i++) tlut_shadow[i] = i ? k64_rgba16(0, 0, 0, 255) : 0;
  k64_dcache_writeback(tlut_shadow, 512);
}

static void update_tlut(float t, float fade, float flash) {
  const float gpos = -0.25f + 1.5f * smooth((t - (T_ASM + 0.3f)) / 0.9f);
  const float sil[3] = { LOGO2D_SIL[0], LOGO2D_SIL[1], LOGO2D_SIL[2] };
  const float gold[3] = { 242, 178, 51 };
  tlut[0] = 0;
  for (u32 k = 1; k < 256; k++) {
    float c[3], d;
    if (k <= 201) {
      d = (k - 1) / 200.f;
      float l = 1.06f - 0.26f * d;
      for (u32 j = 0; j < 3; j++) c[j] = sil[j] * l;
    } else if (k >= 224 && k < 255) {
      d = (k - 224) / 30.f;
      float g = 0.45f + 0.25f * k64_sinf(t * 3.f - d * 7.f);
      for (u32 j = 0; j < 3; j++) c[j] = sil[j] * (1 - g) + gold[j] * g;
    } else if (k == 255) {
      tlut[k] = k64_rgba16(c8(18 * fade), c8(22 * fade), c8(40 * fade), 255);
      continue;
    } else {
      tlut[k] = 0;
      continue;
    }
    float gl = 1.f - k64_fabsf(d - gpos) / 0.09f;
    gl = gl > 0 ? gl * gl : 0;
    for (u32 j = 0; j < 3; j++) {
      c[j] += (255.f - c[j]) * (gl * 0.85f + flash);
      c[j] *= fade;
    }
    tlut[k] = k64_rgba16(c8(c[0]), c8(c[1]), c8(c[2]), 255);
  }
  k64_dcache_writeback(tlut, 512);
}

// ---- blit lists ----------------------------------------------------------------------------
static void job_reset(u64 *dst) {
  job.dst = K64_PHYS(dst);
  job.dend = K64_PHYS(list + LISTW);
  job.state[0] = 0;
  job.state[1] = job.state[2] = job.state[3] = ~0u;
}

static void job_init(void) {
  job.view[0] = 0; job.view[1] = 0; job.view[2] = W; job.view[3] = H;
  job.org[0] = job.org[1] = 0;
  for (u32 m = 0; m < 4; m++)
    for (u32 k = 0; k < 4; k++) job.modes[m][k] = 0;
  put64(&job.modes[0][0], k64_rdpc_other_modes(K64_OM_BASE | K64_OM_COPY_ALPHA | K64_OM_TLUT));
  put64(&job.modes[1][0], k64_rdpc_other_modes(K64_OM_1C_XLU | K64_OM_TLUT));
  put64(&job.modes[1][2], k64_rdpc_combine(K64_CC_1CYC(CC_ZERO, CC_ZERO, CC_C_ZERO, CC_TEX0,
                                                         CA_TEX0, CA_ZERO, CA_PRIM, CA_ZERO)));
  put64(&job.modes[2][0], k64_rdpc_other_modes(K64_OM_FILL));
}

// Runs n records into the list at dst on the RSP and hands the list to the RDP. Returns the
// end of the list.
static u64 *blit_run(u64 *dst, u32 n) {
  job_reset(dst);
  k64_k2d_blits(&job, recs, n);
  k64_k2d_blits_wait(&job);
  u64 *end = (u64 *)K64_KSEG0(job.dst);
  k64_rdp_exec(dst, (u32)(end - dst));
  k64_rdps.prim_pending = k64_rdps.tile_pending = k64_rdps.load_pending = true;
  k64_rmode_forget();
  k64_tex_tmem_forget();
  return end;
}

static u16 dith5(float v, float th) {
  float q = v * (31.f / 255.f);
  int lo = (int)q;
  if (q - lo > th) lo++;
  return (u16)(lo > 31 ? 31 : lo < 0 ? 0 : lo);
}

// Vertical gradient (with a glow band behind the bird), 2 x 2 ordered dither: one FILL per row.
static u32 bg_records(float fade, float flash) {
  static const float th[2][2] = { { 0.125f, 0.625f }, { 0.875f, 0.375f } };
  u32 n = 0, last = ~0u;
  for (u32 y = 0; y < H; y++) {
    float f = y / (float)(H - 1), gy = ((float)y - 96.f) / 64.f, g = 0.8f / (1.f + gy * gy);
    float c[3];
    for (u32 j = 0; j < 3; j++) {
      c[j] = LOGO2D_BG[0][j] + (LOGO2D_BG[1][j] - LOGO2D_BG[0][j]) * f;
      c[j] += (LOGO2D_BG[2][j] - c[j]) * g;
      c[j] = (c[j] + 90.f * flash) * fade;
    }
    u16 px[2];
    for (u32 k = 0; k < 2; k++) {
      float t0 = th[y & 1][k];
      px[k] = (u16)(dith5(c[0], t0) << 11 | dith5(c[1], t0) << 6 | dith5(c[2], t0) << 1 | 1);
    }
    u32 fc = (u32)px[0] << 16 | px[1];
    if (fc != last) {
      k64_k2d_blit_t *r = &recs[n++];
      r->tex = K64_K2D_FILLCOLOR; r->tlut = fc;
      last = fc;
    }
    k64_k2d_blit_t *r = &recs[n++];
    r->tex = K64_K2D_FILL; r->tlut = 0;
    r->x = 0; r->y = (s16)y; r->a = W - 1; r->b = (u16)y;
  }
  return n;
}

static float ease_back(float u) {
  if (u <= 0) return 0;
  if (u >= 1) return 1;
  float v = u - 1.f, c1 = 1.5f;
  return 1.f + (c1 + 1.f) * v * v * v + c1 * v * v;
}

// The tiles (and their shadows first) at time t.
static u32 bird_records(float t) {
  u32 n = 0;
  for (u32 pass = 0; pass < 2; pass++)
    for (u32 i = 0; i < ntiles; i++) {
      const tile_t *tl = &tiles[i];
      float e = ease_back((t - tl->delay) / 0.95f), r = 1.f - e;
      // start off screen, outwards from the bird centre, swirling in
      float hx = (float)(BX + tl->tx * 32), hy = (float)(BY + tl->ty * 32);
      float dx = hx + 16 - (BX + BW / 2), dy = hy + 16 - (BY + BW / 2);
      float l = k64_sqrtf(dx * dx + dy * dy);
      if (l < 1) { dx = 0; dy = -1; l = 1; }
      float a = tl->ang * r, ca = k64_cosf(a), sa = k64_sinf(a);
      float ox = (dx * ca - dy * sa) / l * 300.f * r, oy = (dx * sa + dy * ca) / l * 300.f * r;
      float x = hx + ox, y = hy + oy;
      if (pass == 0) { x += 5 + 18 * r; y += 7 + 26 * r; }
      k64_k2d_blit_t *rc = &recs[n++];
      rc->tex = K64_PHYS(tl->tex) | K64_K2D_TILE | (pass == 0 ? K64_K2D_XLU : 0);
      rc->tlut = K64_PHYS(pass == 0 ? tlut_shadow : tlut) | tl->halves;
      rc->x = (s16)k64_floorf(x + 0.5f); rc->y = (s16)k64_floorf(y + 0.5f);
      rc->a = tl->n; rc->b = tl->split;
      for (u32 k = 0; k < 8; k++) rc->c[k] = tl->c[k];
    }
  return n;
}

// ---- sprite batches ------------------------------------------------------------------------
static void batch_head(u32 n, u32 flags) {
  batch->count = (u16)n; batch->tile = K64_SPRITE_TILE; batch->flags = (u8)flags;
  batch->clip[0] = 0; batch->clip[1] = 0; batch->clip[2] = W; batch->clip[3] = H;
}

static void sprites_run(const k64_tex_t *tex, bool additive) {
  k64_rmode_forget();
  k64_tex_tmem_forget();
  if (additive) k64_2d_mode_additive(255);
  else k64_2d_mode_tint(0xFFFFFFFF);
  k64_2d_sprites_begin(tex);
  k64_k2d_sprites(batch);
  k64_k2d_wait();
}

static void draw_stars(float t, float dt, float fade) {
  for (u32 k = 0; k < 16; k++) {
    float b = k / 15.f * fade;
    batch->pal[k] = rgba32(200 * b, 215 * b, 255 * b, 255);
  }
  for (u32 i = 0; i < NSTAR; i++) {
    star_t *s = &stars[i];
    s->x -= s->v * dt;
    if (s->x < -8) { s->x += W + 16; s->y = (float)rnd(H); }
    float tw = 0.55f + 0.45f * k64_sinf(s->ph * 0.0245f + t * (1.5f + (s->ph & 7) * 0.4f));
    u32 c = (u32)(tw * (s->scale - 60) / 236.f * 15.f + 0.5f);
    batch->spr[i] = k64_kgfx_sprite((int)s->x, (int)s->y, s->scale, s->cell * 8, 0, 8, 8, 0, c > 15 ? 15 : c);
  }
  batch_head(NSTAR, K64_SPR_COLOR);
  sprites_run(&star_tex, true);
}

static void draw_sparks(float t, float fade) {
  float st = t - T_ASM;
  if (st < 0 || st > 1.2f || !nrim) return;
  static bool made;
  if (!made) {
    made = true;
    for (u32 i = 0; i < NSPARK; i++) {
      spark_t *p = &sparks[i];
      const s16 *r = rim_xy[rnd(nrim)];
      p->x = (float)(BX + r[0]); p->y = (float)(BY + r[1]);
      float dx = p->x - (BX + BW / 2), dy = p->y - (BY + BW / 2), l = k64_sqrtf(dx * dx + dy * dy) + 1.f;
      float v = 25.f + 70.f * frnd();
      p->vx = dx / l * v; p->vy = dy / l * v - 10.f;
      p->life = 0.5f + 0.7f * frnd();
    }
  }
  for (u32 k = 0; k < 16; k++) batch->pal[k] = rgba32(255, 236, 190, k * 17 * fade);
  u32 n = 0;
  for (u32 i = 0; i < NSPARK; i++) {
    const spark_t *p = &sparks[i];
    float u = st / p->life;
    if (u >= 1) continue;
    float sc = 0.5f + 0.9f * k64_sinf(u * 3.14159f);
    float x = p->x + p->vx * st, y = p->y + p->vy * st + 20.f * st * st;
    u32 s8 = (u32)(sc * 256.f), w = (8 * s8 + 128) >> 8;
    u32 c = (u32)((1.f - u) * 15.f + 0.5f);
    batch->spr[n++] = k64_kgfx_sprite((int)x - (int)w / 2, (int)y - (int)w / 2, s8, 8, 0, 8, 8, 0, c);
  }
  if (!n) return;
  batch_head(n, K64_SPR_COLOR);
  sprites_run(&star_tex, false);
}

static void draw_title(float t, float fade) {
  const u32 rgb[2] = { LOGO2D_TITLE_RGBA[0], LOGO2D_TITLE_RGBA[1] };
  for (u32 k = 0; k < 16; k++) {
    u32 c = rgb[k >> 3], a = (k & 7) * 255 / 7;
    batch->pal[k] = (c & 0xFFFFFF00u) | (u32)c8(a * fade);
  }
  const int tx = (W - LOGO2D_TITLE_W) / 2;
  u32 n = 0;
  for (u32 i = 0; i < LOGO2D_NLETTER; i++) {
    const s16 *L = logo2d_letter[i];
    float u = (t - (T_ASM + 0.35f + 0.06f * i)) / 0.45f;
    if (u <= 0) continue;
    float e = smooth(u), r = 1.f - e;
    u32 gw = logo2d_glyph[L[1]][1], s8 = (u32)(256.f * (1.f + 2.f * r * r));
    u32 dw = (s8 * gw + 128) >> 8, dh = (s8 * LOGO2D_ATLAS_H + 128) >> 8;
    int cx = tx + L[0] + (int)gw / 2, cy = TY + LOGO2D_ATLAS_H / 2;
    u32 c = (u32)(L[2] * 8) + (u32)(e * 7.f + 0.5f);
    batch->spr[n++] = k64_kgfx_sprite(cx - (int)dw / 2, cy - (int)dh / 2, s8, logo2d_glyph[L[1]][0], 0, gw,
                                      LOGO2D_ATLAS_H, 0, c);
  }
  if (!n) return;
  batch_head(n, K64_SPR_COLOR);
  sprites_run(&title_tex, false);
}

// ---- audio ---------------------------------------------------------------------------------
static float *sintab;
static u32 aud_n, nseed = 0x1234567u, ph[3];
static float nlp, chime;

static void audio_fill(float master) {
  static const float fr[3] = { 880.f, 1318.5f, 1760.f }, wv[3] = { 0.5f, 0.32f, 0.2f };
  s16 *b;
  while ((b = k64_audio_next())) {
    for (u32 k = 0; k < AFRAMES; k++) {
      float ts = (float)aud_n++ / ARATE;
      // whoosh: band-limited noise while the tiles fly
      float env = 0;
      if (ts > 0.2f && ts < 2.3f) { env = k64_sinf((ts - 0.2f) / 2.1f * 3.14159f); env *= env; }
      nseed = nseed * 1664525u + 1013904223u;
      float nz = (float)(s32)nseed * (1.f / 2147483648.f);
      nlp += (nz - nlp) * (0.04f + 0.3f * env);
      float l = nlp * env * 7000.f, r = l;
      // chime when the bird is whole
      if (ts >= T_ASM) {
        if (chime == 0 && ts < T_ASM + 0.05f) chime = 1.f;
        chime *= 0.99986f;
        float v[3];
        for (u32 j = 0; j < 3; j++) {
          ph[j] += (u32)(fr[j] * (4294967296.f / ARATE));
          v[j] = sintab[ph[j] >> 22] * wv[j] * chime * 9000.f;
        }
        l += v[0] + v[1] * 1.3f + v[2] * 0.5f;
        r += v[0] + v[1] * 0.5f + v[2] * 1.3f;
      }
      l *= master; r *= master;
      b[2 * k] = (s16)(l > 32767 ? 32767 : l < -32767 ? -32767 : l);
      b[2 * k + 1] = (s16)(r > 32767 ? 32767 : r < -32767 ? -32767 : r);
    }
    k64_dcache_writeback(b, AFRAMES * 4);
    k64_audio_submit(b);
  }
}

// ---- play ----------------------------------------------------------------------------------
void k64_logo2d_play(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2,
                                         .dither_filter = true });
  k64_rdp_init();
  recs = k64_mem_alloc(K64_ZONE_HEAP, MAXREC * sizeof(k64_k2d_blit_t), 16);
  list = k64_mem_alloc(K64_ZONE_HEAP, LISTW * 8, 16);
  k64_dcache_writeback_invalidate(list, LISTW * 8);       // the RSP writes it
  batch = k64_mem_alloc(K64_ZONE_HEAP, 80 + 64 * 16 + NSTAR * 16, 16);
  sintab = k64_mem_alloc(K64_ZONE_HEAP, 1024 * 4, 16);
  for (u32 i = 0; i < 1024; i++) sintab[i] = k64_sinf(i * (6.2831853f / 1024.f));
  make_bird();
  make_star_tex();
  make_stars();
  make_tluts();
  job_init();
  k64_audio_init(ARATE, AFRAMES);

  u32 start = k64_count(), prev = start;
  float skip_at = -1;
  for (;;) {
    u32 now = k64_count();
    float t = (float)(u32)(now - start) / K64_COUNT_HZ, dt = (float)(u32)(now - prev) / K64_COUNT_HZ;
    prev = now;
    if (t >= T_END) break;
    float fade = smooth(t / 0.6f) * (1.f - smooth((t - T_OUT) / (T_END - T_OUT)));
    if (skip_at >= 0) {
      float k = 1.f - (t - skip_at) / SKIP_FADE;
      if (k <= 0) break;
      if (k < fade) fade = k;
    }
    float fl = t - T_ASM, flash = fl >= 0 && fl < 0.4f ? 0.55f * (1.f - fl / 0.4f) * (1.f - fl / 0.4f) : 0;
    k64_pad_poll_start();
    audio_fill(fade);
    update_tlut(t, fade, flash);

    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, NULL);
    // background (blit list), stars (sprites)
    u64 *p = blit_run(list, bg_records(fade, flash * 0.5f));
    draw_stars(t, dt, fade);
    // bird: the TLUT tile and the shadow alpha go first, then the RSP's list
    p += (((u32)p >> 3) & 1);                            // 16-aligned (one cache line)
    p[0] = k64_rdpc_sync_pipe();
    p[1] = k64_rdpc_sync_tile();
    p[2] = k64_rdpc_set_tile(0, 0, 0, TMEM_TLUT, TILE_TLUT, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    p[3] = k64_rdpc_prim_color(c8(110 * fade), 0, 0);
    k64_dcache_writeback_invalidate(p, 32);
    k64_rdp_exec(p, 4);
    blit_run(p + 4, bird_records(t));
    draw_sparks(t, fade);
    draw_title(t, fade);
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    k64_display_show(fb);
    if (skip_at < 0 && (k64_pads[0].pressed & (K64_PAD_START | K64_PAD_A | K64_PAD_B))) skip_at = t;
  }
  k64_rdp_wait_idle();
  k64_audio_stop();
  k64_tex_tmem_forget();
  k64_rmode_forget();
  k64_mem_init();
}
