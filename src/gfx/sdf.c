// kestrel64-sdk — 2D SDF fonts and shapes (see k64/sdf.h, tools/k64sdf.py, docs/SDF.md).
#include <k64/sdf.h>
#include <k64/rdp.h>
#include <k64/tex.h>
#include <k64/kgfx.h>
#include <k64/cpu.h>
#include <k64/fmath.h>

#define BATCH   96               // glyphs queued before a flush
#define MAXPASS 4                // glow, shadow, outline, fill

k64_sdf_stats_t k64_sdf_stats;
void k64_sdf_stats_reset(void) { k64_sdf_stats = (k64_sdf_stats_t){ 0 }; }

// 'K6S1' blob header (tools/k64sdf.py).
typedef struct {
  char fourcc[4];
  u8 bits, nsheets;
  u16 nglyphs, line_height, ascent, nkern, fallback;
  u32 off_cp, off_glyph, off_kern, off_sheet;
  u16 spread16, size, flags, reserved;
} blob_hdr_t;

bool k64_sdf_font_from_blob(k64_sdf_font_t *f, const void *blob) {
  const blob_hdr_t *h = blob;
  const u8 *b = blob;
  if (__builtin_memcmp(h->fourcc, "K6S1", 4) || h->nsheets > K64_SDF_MAX_SHEETS ||
      (h->bits != 8 && h->bits != 4) || !h->spread16 || !h->nglyphs)   // spread16 divides, an empty font has no fallback
    return false;
  f->codepoints = (const u16 *)(b + h->off_cp);
  f->glyphs = (const k64_sdf_glyph_t *)(b + h->off_glyph);
  f->kern = (const u32 *)(b + h->off_kern);
  f->kern_first = (const u16 *)(f->kern + h->nkern);
  f->nglyphs = h->nglyphs; f->nkern = h->nkern;
  f->line_height = h->line_height; f->ascent = h->ascent; f->fallback = h->fallback;
  f->size = h->size; f->spread16 = h->spread16;
  f->nsheets = h->nsheets; f->bits = h->bits;
  f->coverage = h->flags & 1;
  f->ascii = h->nglyphs >= 95;
  for (u32 i = 0; i < 95 && f->ascii; i++) f->ascii = f->codepoints[i] == 32 + i;
  for (u32 i = 0; i < h->nsheets; i++) {
    // Sheet entry: u16 w, u16 h, u32 texel offset. Rows are 64 bytes (I8 64 wide, I4 128 wide).
    const u8 *s = b + h->off_sheet + 8 * i;
    u16 w = (u16)(s[0] << 8 | s[1]), ht = (u16)(s[2] << 8 | s[3]);
    u32 off = (u32)s[4] << 24 | (u32)s[5] << 16 | (u32)s[6] << 8 | s[7];
    f->sheets[i] = (k64_tex_t){ .width = w, .height = ht, .fmt = K64_FMT_I,
                                .siz = h->bits == 8 ? K64_SIZ_8 : K64_SIZ_4,
                                .line_bytes = 64, .tmem_line = 8, .pixels = b + off };
  }
  return true;
}

u32 k64_sdf_glyph(const k64_sdf_font_t *f, u32 cp) {
  if (f->ascii && cp - 32 < 95) return cp - 32;
  u32 lo = 0, hi = f->nglyphs;
  while (lo < hi) {
    u32 mid = (lo + hi) / 2;
    if (f->codepoints[mid] < cp) lo = mid + 1; else hi = mid;
  }
  return lo < f->nglyphs && f->codepoints[lo] == cp ? lo : f->fallback;
}

// Kerning adjust (signed quarter texels) for the pair a, b; same table as .k64f.
static int kern(const k64_sdf_font_t *f, u32 a, u32 b) {
  u32 key = a << 12 | b, lo = f->kern_first[a], hi = f->kern_first[a + 1];
  while (lo < hi) {
    u32 mid = (lo + hi) / 2;
    if (f->kern[mid] >> 8 < key) lo = mid + 1; else hi = mid;
  }
  return lo < f->kern_first[a + 1] && f->kern[lo] >> 8 == key ? (s8)f->kern[lo] : 0;
}

static u32 utf8(const u8 **ps, const u8 *e) {
  const u8 *s = *ps;
  u32 c = *s++;
  *ps = s;
  if (c < 0x80) return c;
  u32 n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
  if (!n || s + n > e) return 0xFFFD;
  c &= 0x3F >> n;
  for (; n; n--, s++) {
    if ((*s & 0xC0) != 0x80) { *ps = s; return 0xFFFD; }
    c = c << 6 | (*s & 0x3F);
  }
  *ps = s;
  return c;
}

// ---- passes ----------------------------------------------------------------------------
enum { P_HARD, P_SMOOTH, P_SHARP, P_SOFT, P_GLOW, P_COVER, P_HARD2 };

// The RDP's "bilinear" filter is 3-point: it interpolates over the texel triangle the sample
// falls in, so a thresholded field magnified a lot shows notches and blobs along diagonal
// strokes. HARD2 averages two such samples half a texel apart along the diagonal (TEX0 and
// TEX1 = the same sheet on the next tile, origin +0.5): the triangle errors mostly cancel
// (close to true bilinear) for one more cycle per pixel. Used by HARD from this zoom up.
#define HARD2_MIN_K 3.f

typedef struct {
  u64 om, cc;                   // other modes, combiner
  u32 prim;                     // PRIM_COLOR: rgb, threshold in the alpha byte
  u8 lodfrac;                   // PRIM_LOD_FRAC (opacity of SOFT / GLOW)
  s8 dx, dy;                    // pixels
  s8 q;                         // HARD2: quarter texel in pixels (the quads move back by it)
  u8 kind;
} pass_t;

// RGB is the primitive colour in every pass; alpha is where the effects differ. With
// ENV_A = 255 (about 1.0) and PRIM_A = threshold T, (TEX0_A - PRIM_A) * ENV_A is texel - T.
#define RGB_PRIM CC_ZERO, CC_ZERO, CC_C_ZERO, CC_PRIM
static u64 cc_of(u32 kind) {
  switch (kind) {
  case P_HARD:   return K64_CC_1CYC(CC_ZERO,CC_ZERO,CC_C_ZERO,CC_PRIM, CA_TEX0,CA_PRIM,CA_ENV,CA_ZERO);
  case P_HARD2:  return K64_CC(CC_ZERO,CC_ZERO,CC_C_ZERO,CC_PRIM, CA_TEX0,CA_TEX1,CA_PRIM_LOD_FRAC,CA_TEX1,
                               CC_ZERO,CC_ZERO,CC_C_ZERO,CC_PRIM, CA_COMB,CA_PRIM,CA_ENV,CA_ZERO);
  case P_SMOOTH: return K64_CC_1CYC(CC_ZERO,CC_ZERO,CC_C_ZERO,CC_PRIM, CA_TEX0,CA_PRIM,CA_ENV,CA_TEX0);
  case P_SHARP:  return K64_CC(CC_ZERO,CC_ZERO,CC_C_ZERO,CC_PRIM, CA_TEX0,CA_PRIM,CA_ENV,CA_TEX0,
                               CC_ZERO,CC_ZERO,CC_C_ZERO,CC_PRIM, CA_COMB,CA_ZERO,CA_ENV,CA_COMB);
  case P_SOFT:   return K64_CC(CC_ZERO,CC_ZERO,CC_C_ZERO,CC_PRIM, CA_TEX0,CA_PRIM,CA_ENV,CA_TEX0,
                               CC_ZERO,CC_ZERO,CC_C_ZERO,CC_PRIM, CA_COMB,CA_ZERO,CA_PRIM_LOD_FRAC,CA_ZERO);
  case P_GLOW:   return K64_CC_1CYC(CC_ZERO,CC_ZERO,CC_C_ZERO,CC_PRIM, CA_TEX0,CA_PRIM,CA_PRIM_LOD_FRAC,CA_ZERO);
  default:       return K64_CC_1CYC(CC_ZERO,CC_ZERO,CC_C_ZERO,CC_PRIM, CA_TEX0,CA_ZERO,CA_PRIM,CA_ZERO);
  }
}
static u64 om_of(u32 kind) {
  switch (kind) {
  case P_HARD:   return K64_OM_1C_OPAQUE | K64_OM_ALPHA_COMPARE | K64_OM_SAMPLE_BILINEAR;
  case P_HARD2:  return K64_OM_BASE | K64_OM_CYCLE_2 | K64_OM_ALPHA_COMPARE | K64_OM_SAMPLE_BILINEAR |
                        K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_IN, K64_BL_B_1MA,
                                     K64_BL_IN, K64_BL_A_IN, K64_BL_IN, K64_BL_B_1MA);
  case P_SMOOTH: case P_GLOW: case P_COVER:
                 return K64_OM_1C_XLU | K64_OM_SAMPLE_BILINEAR;
  default:       return K64_OM_BASE | K64_OM_CYCLE_2 | K64_OM_FORCE_BLEND | K64_OM_IMAGE_READ | K64_OM_SAMPLE_BILINEAR |
                        K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_IN, K64_BL_B_1MA,
                                     K64_BL_IN, K64_BL_A_IN, K64_BL_MEM, K64_BL_B_1MA);
  }
}

static u32 clamp255(float v) { return v < 0.f ? 0 : v > 255.f ? 255 : (u32)(v + 0.5f); }

// Pass for the edge `w` texels outside the glyph outline (negative: inside), colour `rgba`.
static void make_pass(pass_t *p, const k64_sdf_font_t *f, u32 rgba, float w, u32 kind, s8 dx, s8 dy) {
  float spread = f->spread16 * (1.f / 16.f);
  float c = 127.5f * (1.f - w / spread);                    // texel value on that edge
  float t;
  switch (kind) {
  case P_HARD: case P_HARD2: t = (float)(u32)(c < 0.f ? 0.f : c > 255.f ? 255.f : c); break;
  case P_SMOOTH: case P_SOFT: t = 2.f * c - 128.f; break;   // edge at alpha 128 after gain 2
  case P_SHARP:  t = 2.f * c - 64.f; break;                 // 64 after cycle 0, 128 after cycle 1
  case P_GLOW:   t = c; break;                              // alpha = (texel - c) * opacity
  default:       t = 0.f; break;
  }
  u32 a = rgba & 255;
  p->kind = (u8)kind; p->om = om_of(kind); p->cc = cc_of(kind);
  p->prim = (rgba & 0xFFFFFF00u) | (kind == P_COVER ? a : clamp255(t));
  p->lodfrac = kind == P_HARD2 ? 128 : (u8)a;              // HARD2: (TEX0 + TEX1) / 2
  p->dx = dx; p->dy = dy; p->q = 0;
}

// Effects in drawing order. Opaque colours take the style's mode, translucent ones are SOFT.
static u32 build_passes(const k64_sdf_font_t *f, const k64_sdf_style_t *st, float k, pass_t *ps) {
  u32 n = 0, solid;
  float spread = f->spread16 * (1.f / 16.f);
  if (f->coverage) {                                        // bitmap atlas: coverage x colour
    if (st->shadow & 255) make_pass(&ps[n++], f, st->shadow, 0.f, P_COVER, st->shadow_dx, st->shadow_dy);
    if (st->fill & 255) make_pass(&ps[n++], f, st->fill, 0.f, P_COVER, 0, 0);
    return n;
  }
  switch (st->mode) {
  case K64_SDF_HARD: solid = P_HARD; break;
  case K64_SDF_SMOOTH: solid = P_SMOOTH; break;
  case K64_SDF_SHARP: solid = P_SHARP; break;
  default: {                                                // gain needed ~ 2 * spread * scale
    float g = 2.f * spread * k;
    solid = g <= 3.f ? P_SMOOTH : g <= 6.f ? P_SHARP : P_HARD;
  }
  }
  #define KIND(rgba) (((rgba) & 255) == 255 ? solid : P_SOFT)
  if (st->glow & 255) make_pass(&ps[n++], f, st->glow, st->glow_r, P_GLOW, 0, 0);
  if (st->shadow & 255) make_pass(&ps[n++], f, st->shadow, 0.f, KIND(st->shadow), st->shadow_dx, st->shadow_dy);
  if (st->outline & 255) make_pass(&ps[n++], f, st->outline, st->outline_w, KIND(st->outline), 0, 0);
  if (st->fill & 255) make_pass(&ps[n++], f, st->fill, 0.f, KIND(st->fill), 0, 0);
  #undef KIND
  // HARD2 samples centre on texel - 1/4: the quads move back a quarter texel (rotated
  // quads move their texture coordinates instead).
  for (u32 i = 0; i < n; i++)
    if (ps[i].kind == P_HARD && k >= HARD2_MIN_K) {
      ps[i].kind = P_HARD2; ps[i].om = om_of(P_HARD2); ps[i].cc = cc_of(P_HARD2); ps[i].lodfrac = 128;
      ps[i].q = (s8)(k * 0.25f + 0.5f);
    }
  return n;
}

// ---- queue and flush ---------------------------------------------------------------------
typedef struct { float x, y; u16 g; } item_t;       // quad top-left before any turn

static item_t items[BATCH];
static u32 nitems, sheet_mask;
static float rot_a, rot_c, rot_s, rot_x, rot_y;         // style angle, its cos / sin, pivot
static bool rotated;

static s32 iround(float v) { return (s32)(v < 0.f ? v - 0.5f : v + 0.5f); }

// RSP path memory (untouched until the task is done): sprite batches, texture loads, pass setup
// and the kgfx list. 16 sheets x 4 passes x 80-byte headers + 96 glyphs x 4 passes x 40 bytes
// (rotated records; axis-aligned ones are 16).
static u8 pool[20480] K64_ALIGN(16);
static u64 load_cmds[K64_SDF_MAX_SHEETS][14] K64_ALIGN(16);

// The sheet's render tile (the last two load commands) copied to the next tile with its origin
// moved +0.5 texel: TEX1 of HARD2. Two commands at o.
static void tile1_cmds(u64 *o, const u64 *tile0) {
  const u64 tf = 7ull << 24, half = 2ull << 44 | 2ull << 32 | 2ull << 12 | 2ull;
  o[0] = (tile0[0] & ~tf) | (u64)(K64_SPRITE_TILE + 1) << 24;
  o[1] = ((tile0[1] & ~tf) | (u64)(K64_SPRITE_TILE + 1) << 24) + half;
}
static u64 pass_cmds[MAXPASS][6] K64_ALIGN(16);
static u64 list_buf[256] K64_ALIGN(16);

// Sprite batch of the items on `sheet` for pass p, built at `mem`; NULL when it has none.
static k64_kgfx_sprites_t *build(void *mem, const k64_sdf_font_t *f, u32 sheet, const pass_t *p,
                                 u32 scale_q, float k, u32 *bytes) {
  k64_kgfx_sprites_t *b = mem;
  s32 fw = (s32)k64_rdps.att_w, fh = (s32)k64_rdps.att_h;
  u32 n = 0;
  b->clip[0] = 0; b->clip[1] = 0;
  b->clip[2] = (s16)(fw > 1023 ? 1023 : fw); b->clip[3] = (s16)(fh > 1023 ? 1023 : fh);
  if (rotated) {                                            // centre turned about the pivot
    k64_kgfx_sprite_rot_t *r = k64_kgfx_sprites_rot(b);
    for (u32 i = 0; i < nitems; i++) {
      const k64_sdf_glyph_t *g = &f->glyphs[items[i].g];
      if (g->sheet != sheet) continue;
      float cx = items[i].x + 0.5f * k * g->w - rot_x, cy = items[i].y + 0.5f * k * g->h - rot_y;
      float x = rot_x + rot_c * cx - rot_s * cy + p->dx, y = rot_y + rot_s * cx + rot_c * cy + p->dy;
      if (!k64_kgfx_sprite_rot(&r[n], x, y, k, k, rot_a, g->sx, g->sy, g->w, g->h, 0, b->clip)) continue;
      if (p->q)
        for (u32 c = 0; c < 4; c++) { r[n].c[c].s += 8; r[n].c[c].t += 8; }   // + 1/4 texel
      n++;
      k64_sdf_stats.pixels += (u32)(k * k * g->w * g->h);
    }
    if (!n) return NULL;
    b->count = (u16)n; b->tile = K64_SPRITE_TILE; b->flags = K64_SPR_ROT;
    *bytes = 80 + n * 40;
    k64_sdf_stats.quads += n;
    return b;
  }
  for (u32 i = 0; i < nitems; i++) {
    const k64_sdf_glyph_t *g = &f->glyphs[items[i].g];
    if (g->sheet != sheet) continue;
    s32 x = iround(items[i].x) + p->dx - p->q, y = iround(items[i].y) + p->dy - p->q;
    s32 W = ((s32)scale_q * g->w + 128) >> 8, H = ((s32)scale_q * g->h + 128) >> 8;
    if (x >= fw || y >= fh || x + W <= 0 || y + H <= 0) continue;
    b->spr[n++] = k64_kgfx_sprite(x, y, scale_q, g->sx, g->sy, g->w, g->h, 0, 0);
    k64_sdf_stats.pixels += (u32)(W * H);
  }
  if (!n) return NULL;
  b->count = (u16)n; b->tile = K64_SPRITE_TILE; b->flags = 0;
  *bytes = 80 + n * 16;
  k64_sdf_stats.quads += n;
  return b;
}

static void pass_setup_cpu(const pass_t *p) {
  k64_rdp_set_other_modes(p->om);
  k64_rdp_set_combine(p->cc);
  k64_rdp_set_env_color(0x000000FF);                        // ENV_A = 255: the combiner's "1.0"
  k64_rdp_set_blend_color(0x00000001);                      // alpha compare threshold (HARD)
  k64_rdp_put(k64_rdpc_prim_color(p->prim, 0, p->lodfrac));
  k64_rdps.prim_color = 0xDEADBEEFu;                        // PRIM_LOD_FRAC is not tracked
}

static void pass_cmds_of(u64 *c, const pass_t *p) {
  c[0] = k64_rdpc_sync_pipe();
  c[1] = k64_rdpc_other_modes(p->om);
  c[2] = k64_rdpc_combine(p->cc);
  c[3] = k64_rdpc_env_color(0x000000FF);
  c[4] = k64_rdpc_blend_color(0x00000001);
  c[5] = k64_rdpc_prim_color(p->prim, 0, p->lodfrac);
}

// Batches in drawing order. One sheet: its passes in turn (one load). Several sheets with
// effects: pass by pass over all sheets (a load per sheet per pass), so no glyph's glow,
// shadow or outline lands on another sheet's fill.
static void flush(const k64_sdf_font_t *f, const k64_sdf_style_t *st, float k) {
  if (!nitems) return;
  pass_t ps[MAXPASS];
  u32 np = build_passes(f, st, k, ps);
  float sq = k * 256.f + 0.5f;
  u32 scale_q = sq < 9.f ? 9 : sq > 16383.f ? 16383 : (u32)sq;
  const bool by_pass = (sheet_mask & (sheet_mask - 1)) && np > 1;
  const u32 n_out = by_pass ? np : f->nsheets, n_in = by_pass ? f->nsheets : np;
  u32 cur = ~0u;                                            // sheet in TMEM
  if (!st->rsp) {
    for (u32 a = 0; a < n_out; a++)
      for (u32 c = 0; c < n_in; c++) {
        u32 i = by_pass ? a : c, sh = by_pass ? c : a, bytes;
        if (!(sheet_mask >> sh & 1)) continue;
        k64_kgfx_sprites_t *b = build(pool, f, sh, &ps[i], scale_q, k, &bytes);
        if (!b) continue;
        if (sh != cur) {
          k64_rdp_load_tex(K64_SPRITE_TILE, 0, &f->sheets[sh], K64_TEX_CLAMP, K64_TEX_CLAMP);
          u64 c[2], lc[14];
          u32 n = k64_tex_load_cmds(lc, K64_SPRITE_TILE, 0, &f->sheets[sh], K64_TEX_CLAMP, K64_TEX_CLAMP);
          tile1_cmds(c, &lc[n - 2]);
          k64_rdp_put2(c[0], c[1]);
          k64_sdf_stats.loads++; cur = sh;
        }
        pass_setup_cpu(&ps[i]);
        k64_2d_sprites(b);
        k64_sdf_stats.batches++;
      }
  } else {
    k64_kgfx_list_t l;
    k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
    for (u32 i = 0; i < np; i++) pass_cmds_of(pass_cmds[i], &ps[i]);
    u8 *mem = pool;
    u32 set = ~0u;                                          // pass whose setup is current
    for (u32 a = 0; a < n_out; a++)
      for (u32 c = 0; c < n_in; c++) {
        u32 i = by_pass ? a : c, sh = by_pass ? c : a, bytes;
        if (!(sheet_mask >> sh & 1)) continue;
        k64_kgfx_sprites_t *b = build(mem, f, sh, &ps[i], scale_q, k, &bytes);
        if (!b) continue;
        mem += (bytes + 15) & ~15u;
        if (sh != cur) {
          u32 n = k64_tex_load_cmds(load_cmds[sh], K64_SPRITE_TILE, 0, &f->sheets[sh], K64_TEX_CLAMP, K64_TEX_CLAMP);
          tile1_cmds(&load_cmds[sh][n], &load_cmds[sh][n - 2]);
          k64_kgfx_rdp(&l, load_cmds[sh], (n + 2) * 8);
          k64_sdf_stats.loads++; cur = sh;
        }
        if (i != set) {
          k64_kgfx_rdp(&l, pass_cmds[i], sizeof pass_cmds[i]);
          set = i;
        }
        k64_kgfx_sprites(&l, b);
        k64_sdf_stats.batches++;
      }
    if (mem != pool) {
      k64_kgfx_end(&l);
      k64_dcache_writeback(pool, (u32)(mem - pool));
      k64_dcache_writeback(load_cmds, sizeof load_cmds);
      k64_dcache_writeback(pass_cmds, sizeof pass_cmds);
      u32 t0 = k64_count();
      k64_kgfx_run(&l);
      k64_kgfx_wait();
      k64_sdf_stats.rsp_ticks += k64_count() - t0;
      k64_sdf_stats.tasks++;
      // The list changed the RDP state behind the CPU's back.
      k64_tex_tmem_forget();
      k64_rdps.other_modes = ~0ull; k64_rdps.combine = ~0ull;
      k64_rdps.prim_color = k64_rdps.env_color = k64_rdps.blend_color = 0xDEADBEEFu;
      k64_rdps.prim_pending = k64_rdps.tile_pending = k64_rdps.load_pending = true;
    }
  }
  nitems = 0; sheet_mask = 0;
}

static void turn(const k64_sdf_style_t *st, float x, float y) {
  rotated = st->angle != 0.f;
  rot_a = st->angle; rot_c = k64_cosf(st->angle); rot_s = k64_sinf(st->angle); rot_x = x; rot_y = y;
}

static void add(const k64_sdf_font_t *f, u32 g, float px, float py, float k, const k64_sdf_style_t *st) {
  const k64_sdf_glyph_t *gl = &f->glyphs[g];
  if (!gl->w) return;
  float fw = (float)k64_rdps.att_w + 64.f, fh = (float)k64_rdps.att_h + 64.f;
  if (!rotated && (px > fw || py > fh || px + gl->w * k < -64.f || py + gl->h * k < -64.f)) return;
  if (nitems == BATCH) flush(f, st, k);
  items[nitems++] = (item_t){ px, py, (u16)g };
  sheet_mask |= 1u << gl->sheet;
}

float k64_sdf_text(const k64_sdf_font_t *f, float x, float y, float k, const char *s,
                   const k64_sdf_style_t *st) {
  const u8 *p = (const u8 *)s, *e = p;
  while (*e) e++;
  float widest = 0.f;
  int pen = 0, line = 0;                 // pen: 1/16 texel from x
  u32 prev = ~0u;
  nitems = 0; sheet_mask = 0;
  turn(st, x, y);
  while (p < e) {
    u32 cp = utf8(&p, e);
    if (cp == '\n') {
      if (pen * (1.f / 16.f) * k > widest) widest = pen * (1.f / 16.f) * k;
      pen = 0; line++; prev = ~0u;
      continue;
    }
    u32 g = k64_sdf_glyph(f, cp);
    if (prev != ~0u) pen += kern(f, prev, g) * 4;
    // The cell moves half a texel on: the RDP's bilinear filter puts texel centres on whole
    // texture coordinates (a texel is centred at s = i, not i + 0.5), so the image would sit half
    // a texel to the left of the quad.
    float px = x + ((float)pen * (1.f / 16.f) + f->glyphs[g].xoff + 0.5f) * k;
    float py = y + ((float)(line * f->line_height) + f->glyphs[g].yoff + 0.5f) * k;
    add(f, g, px, py, k, st);
    pen += f->glyphs[g].advance;
    prev = g;
  }
  if (pen * (1.f / 16.f) * k > widest) widest = pen * (1.f / 16.f) * k;
  flush(f, st, k);
  return widest;
}

float k64_sdf_text_width(const k64_sdf_font_t *f, float k, const char *s) {
  const u8 *p = (const u8 *)s, *e = p;
  while (*e) e++;
  int pen = 0;
  float widest = 0.f;
  u32 prev = ~0u;
  while (p < e) {
    u32 cp = utf8(&p, e);
    if (cp == '\n') {
      if (pen * (1.f / 16.f) * k > widest) widest = pen * (1.f / 16.f) * k;
      pen = 0; prev = ~0u;
      continue;
    }
    u32 g = k64_sdf_glyph(f, cp);
    if (prev != ~0u) pen += kern(f, prev, g) * 4;
    pen += f->glyphs[g].advance;
    prev = g;
  }
  return pen * (1.f / 16.f) * k > widest ? pen * (1.f / 16.f) * k : widest;
}

void k64_sdf_shape(const k64_sdf_font_t *f, u32 glyph, float cx, float cy, float k,
                   const k64_sdf_style_t *st) {
  if (glyph >= f->nglyphs) return;
  const k64_sdf_glyph_t *g = &f->glyphs[glyph];
  nitems = 0; sheet_mask = 0;
  turn(st, cx, cy);
  add(f, glyph, cx - (g->w * 0.5f - 0.5f) * k, cy - (g->h * 0.5f - 0.5f) * k, k, st);   // + the half texel
  flush(f, st, k);
}
