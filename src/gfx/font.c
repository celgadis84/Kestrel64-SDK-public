// kestrel64-sdk — proportional fonts (see k64/font.h, tools/k64font.py).
#include <k64/font.h>
#include <k64/rdp.h>
#include <k64/debug.h>
#include <k64/cpu.h>
#include <k64/sprite.h>
#include "glyphs.h"
#include <stdarg.h>

#define FONT_TILE 2
#define BATCH     384            // glyphs laid out before a flush (a whole text box page fits)
#define PAL_MAX   16             // colours of a sprite batch
#define BLOCK_CMDS (K64_TEX_LOAD_CMDS + 3)   // texture load, other modes, combiner, blend colour
#define HDR_BYTES ((u32)sizeof(k64_kgfx_sprites_t))

// One queued glyph: pen position in pixels, glyph index, palette slot and sheet.
typedef struct { s16 x, y; u16 g; u8 color, sheet; } item_t;

// Queued glyphs, the sheets they use (bit mask), the palette, and the shadow offset and colour.
static item_t batch[BATCH];
static u32 nbatch, sheet_mask;
static u32 palette[8];
static int shadow_dx, shadow_dy;
static u32 shadow_rgba;

// Where the text goes (k64_font_target): NULL = the RDP ring, from the CPU.
static k64_kgfx_list_t *glyph_list;
static k64_textbuf_t *glyph_buf;
static u32 glyph_clean;          // bytes of the buffer already written back from D$
static u32 glyph_color;          // palette slot of the last glyph
static float glyph_xs = 1.f;     // k64_font_set_xscale: horizontal scale of the recorded glyphs
static float glyph_px;           // ... about this x (the pivot)
static float glyph_ys = 1.f;     // k64_font_set_scale: vertical scale, about glyph_py
static float glyph_py;

// 'K6F1' blob: this header, then the codepoint, glyph, kern and sheet tables at the offsets below.
typedef struct {
  char fourcc[4];
  u8 flags, nsheets;
  u16 nglyphs, line_height, ascent, nkern, fallback;
  u32 off_cp, off_glyph, off_kern, off_sheet;
} blob_hdr_t;

bool k64_font_from_blob(k64_font_t *f, const void *blob) {
  const blob_hdr_t *h = blob;
  const u8 *b = blob;
  if (__builtin_memcmp(h->fourcc, "K6F1", 4) || h->nsheets > K64_FONT_MAX_SHEETS) return false;
  f->codepoints = (const u16 *)(b + h->off_cp);
  f->glyphs = (const k64_glyph_t *)(b + h->off_glyph);
  f->kern = (const u32 *)(b + h->off_kern);
  f->kern_first = (const u16 *)(f->kern + h->nkern);
  f->nglyphs = h->nglyphs; f->nkern = h->nkern;
  f->line_height = h->line_height; f->ascent = h->ascent; f->fallback = h->fallback;
  f->nsheets = h->nsheets;
  f->mono = h->flags & 1;
  // ASCII fast path when glyphs 0..94 are U+0020..U+007E in order: glyph = cp - 32.
  f->ascii = h->nglyphs >= 95;
  for (u32 i = 0; i < 95 && f->ascii; i++) f->ascii = f->codepoints[i] == 32 + i;
  f->space = (u16)k64_font_glyph(f, ' ');
  for (u32 i = 0; i < h->nsheets; i++) {
    // Sheet entry: w, h, pixel offset. I4 rows are w/2 bytes; tmem_line is the row in 8-byte words.
    const u8 *s = b + h->off_sheet + 8 * i;
    u16 w = (u16)(s[0] << 8 | s[1]), ht = (u16)(s[2] << 8 | s[3]);
    u32 off = (u32)s[4] << 24 | (u32)s[5] << 16 | (u32)s[6] << 8 | s[7];
    f->sheets[i] = (k64_tex_t){ .width = w, .height = ht, .fmt = K64_FMT_I, .siz = K64_SIZ_4,
                                .line_bytes = (u16)(w / 2), .tmem_line = (u16)(w / 16), .pixels = b + off };
  }
  return true;
}

// Glyph index for a codepoint: direct for ASCII fonts, else binary search; unknown maps to fallback.
u32 k64_font_glyph(const k64_font_t *f, u32 cp) {
  if (f->ascii && cp - 32 < 95) return cp - 32;
  u32 lo = 0, hi = f->nglyphs;
  while (lo < hi) {
    u32 mid = (lo + hi) / 2;
    if (f->codepoints[mid] < cp) lo = mid + 1; else hi = mid;
  }
  return lo < f->nglyphs && f->codepoints[lo] == cp ? lo : f->fallback;
}

// Kerning adjust (signed, quarter pixels) for the pair a, b. kern_first[a]..kern_first[a+1] bounds the
// entries for a; each entry holds the key a << 12 | b in bits 8..31 and the adjust in the low byte.
int k64_font_kern(const k64_font_t *f, u32 a, u32 b) {
  if (!f->nkern) return 0;
  u32 key = a << 12 | b, lo = f->kern_first[a], hi = f->kern_first[a + 1];
  while (lo < hi) {
    u32 mid = (lo + hi) / 2;
    if (f->kern[mid] >> 8 < key) lo = mid + 1; else hi = mid;
  }
  return lo < f->kern_first[a + 1] && f->kern[lo] >> 8 == key ? (s8)f->kern[lo] : 0;
}

// ---- text recorded into a kgfx list ---------------------------------------------------------
void k64_textbuf_init(k64_textbuf_t *b, void *mem, u32 bytes) {
  b->mem = mem;
  b->cap = bytes;
  k64_textbuf_reset(b);
}

void k64_textbuf_reset(k64_textbuf_t *b) {
  b->used = 0;
  b->open = NULL;
  if (b == glyph_buf) glyph_clean = 0;
}

void k64_font_target(k64_kgfx_list_t *l, k64_textbuf_t *b) {
  k64__glyphs_flush();
  glyph_list = b ? l : NULL;
  glyph_buf = l ? b : NULL;
  if (glyph_buf) glyph_clean = glyph_buf->used;
}

bool k64__glyphs_active(void) { return glyph_buf != NULL; }

// Writes back what the RSP will read: the batch header (count, palette) and the new records.
void k64__glyphs_flush(void) {
  k64_textbuf_t *b = glyph_buf;
  if (!b || !b->open) return;
  k64_dcache_writeback(b->open, HDR_BYTES);
  if (b->used > glyph_clean) k64_dcache_writeback(b->mem + glyph_clean, b->used - glyph_clean);
  glyph_clean = b->used;
}

// Starts a batch of texture t with these modes, unless the open one is the last thing in the list
// and already has them: then the next glyphs join it and cost no load or mode change.
// A batch of the same texture right after the open one (plain <-> rotated records, other modes) does
// not load the texture again: TMEM still holds it, only the modes are sent.
static void open_batch(const k64_tex_t *t, u64 om, u64 cc, u32 blend, bool rot) {
  k64_textbuf_t *b = glyph_buf;
  if (rot && t) om |= K64_OM_SAMPLE_BILINEAR;                        // triangles: the filter the needles use
  bool last = b->open && b->list == glyph_list && b->after == glyph_list->cur;
  if (last && b->tex == t && b->om == om && b->cc == cc && b->blend == blend && b->rot == rot) return;
  bool same_tex = last && t && b->tex == t;
  k64__glyphs_flush();
  b->open = NULL;
  u32 at = (b->used + 15) & ~15u;
  if (at + BLOCK_CMDS * 8 + 16 + HDR_BYTES + 16 > b->cap) return;     // full: the text is dropped
  u64 *c = (u64 *)(void *)(b->mem + at);
  u32 n = 0;
  if (t && !same_tex) n = k64_tex_load_cmds(c, K64_SPRITE_TILE, 0, t, K64_TEX_CLAMP, K64_TEX_CLAMP);
  else c[n++] = k64_rdpc_sync_pipe();                                 // flat (UI rectangles): no texture
  c[n++] = k64_rdpc_other_modes(om);                                  // the load began with SYNC_PIPE
  c[n++] = k64_rdpc_combine(cc);
  c[n++] = k64_rdpc_blend_color(blend);
  k64_dcache_writeback(c, n * 8);
  k64_kgfx_rdp(glyph_list, c, n * 8);
  at = (at + n * 8 + 15) & ~15u;
  k64_kgfx_sprites_t *h = (k64_kgfx_sprites_t *)(void *)(b->mem + at);
  h->count = 0;
  h->tile = K64_SPRITE_TILE;
  h->flags = (u8)(K64_SPR_COLOR | (rot ? K64_SPR_ROT : 0));
  h->clip[0] = h->clip[1] = 0;                                        // the RDP scissor does the rest
  h->clip[2] = h->clip[3] = 1023;
  k64_kgfx_sprites(glyph_list, h);
  b->used = at + HDR_BYTES;
  b->open = h;
  b->npal = 0;
  b->list = glyph_list;
  b->after = glyph_list->cur;
  b->tex = t; b->om = om; b->cc = cc; b->blend = blend; b->rot = rot;
  glyph_clean = b->used;
}

void k64_font_set_xscale(float xs, int pivot_x) { glyph_xs = xs; glyph_px = (float)pivot_x; glyph_ys = 1.f; glyph_py = 0.f; }
void k64_font_set_scale(float xs, float ys, int pivot_x, int pivot_y) {
  glyph_xs = xs; glyph_ys = ys; glyph_px = (float)pivot_x; glyph_py = (float)pivot_y;
}

// With an x scale set the batch holds rotated records (angle 0, sx = xs, sy = ys): the RSP draws them as two triangles.
void k64__glyphs_open(const k64_tex_t *t, u64 om, u64 cc, u32 blend) { open_batch(t, om, cc, blend, glyph_xs != 1.f || glyph_ys != 1.f); }
void k64__glyphs_open_rot(const k64_tex_t *t, u64 om, u64 cc, u32 blend) { open_batch(t, om, cc, blend, true); }

// Palette slot of rgba in the open batch (a new batch when the 16 slots are full); -1: no batch left.
static int pal_slot(u32 rgba) {
  k64_textbuf_t *b = glyph_buf;
  k64_kgfx_sprites_t *a = b->open;
  if (!a) return -1;
  u32 c = glyph_color;                                                // text comes in runs of one colour
  if (c >= b->npal || a->pal[c] != rgba) {
    c = 0;
    while (c < b->npal && a->pal[c] != rgba) c++;
    if (c == b->npal) {
      if (c == PAL_MAX) {                                             // palette full: a new batch
        b->after = NULL;
        open_batch(b->tex, b->om, b->cc, b->blend, b->rot);
        a = b->open;
        if (!a) return -1;
        c = 0;
      }
      a->pal[c] = rgba;
      b->npal = c + 1;
    }
    glyph_color = c;
  }
  return (int)c;
}

void k64__glyphs_add(int x, int y, u32 w, u32 h, u32 s, u32 t, u32 rgba) {
  k64_textbuf_t *b = glyph_buf;
  int c = pal_slot(rgba);
  if (c < 0) return;
  k64_kgfx_sprites_t *a = b->open;
  if (b->rot) {                                                       // x scale: a rotated record, same place
    float xs = glyph_xs, ys = glyph_ys, nx = glyph_px + ((float)x - glyph_px) * xs, nw = (float)w * xs;
    float ny = glyph_py + ((float)y - glyph_py) * ys, nh = (float)h * ys;
    k64__glyphs_add_rot(nx + nw * 0.5f, ny + nh * 0.5f, xs, ys, 0.f, s, t, w, h, rgba);
    return;
  }
  if (b->used + sizeof(k64_kgfx_sprite_t) > b->cap) return;
  k64_kgfx_sprite_t *r = &a->spr[a->count++];
  K64_CACHE_OP(K64_D_CREATE_DIRTY, r);                                // a record is a whole D$ line
  *r = k64_kgfx_sprite(x, y, 256, s, t, w, h, 0, (u32)c);
  b->used += sizeof(k64_kgfx_sprite_t);
}

void k64__glyphs_add_rot(float x, float y, float sx, float sy, float angle, u32 s, u32 t, u32 w, u32 h, u32 rgba) {
  k64_textbuf_t *b = glyph_buf;
  int c = pal_slot(rgba);
  if (c < 0) return;
  k64_kgfx_sprites_t *a = b->open;
  if (b->used + sizeof(k64_kgfx_sprite_rot_t) > b->cap) return;
  k64_kgfx_sprite_rot_t *r = &k64_kgfx_sprites_rot(a)[a->count];
  if (!k64_kgfx_sprite_rot(r, x, y, sx, sy, angle, s, t, w, h, (u32)c, NULL)) return;   // off screen
  a->count++;
  b->used += sizeof(k64_kgfx_sprite_rot_t);
}

// Text render mode: mono fonts alpha-compare and blend; the others force a blend that reads the
// framebuffer. Returns the other modes; *blend = the blend colour (alpha compare threshold).
static u64 font_modes(const k64_font_t *f, u32 *blend) {
  u64 om = K64_OM_BASE | K64_OM_CYCLE_1 | K64_OM_ALPHA_COMPARE;
  if (f->mono) {
    om |= K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_IN, K64_BL_B_1MA, 0,0,0,0);
    *blend = 0x00000080;
  } else {
    // Blend the glyph's coverage with the framebuffer; alpha compare still skips the
    // empty texels so they cost no framebuffer write.
    om |= K64_OM_FORCE_BLEND | K64_OM_IMAGE_READ
          | K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_MEM, K64_BL_B_1MA, 0, 0, 0, 0);
    *blend = 0x00000001;
  }
  return om;
}

// RGB is the primitive colour; alpha is the texel alpha times the primitive alpha (coverage).
#define FONT_CC K64_CC_1CYC(CC_ZERO,CC_ZERO,CC_C_ZERO,CC_PRIM, CA_TEX0,CA_ZERO,CA_PRIM,CA_ZERO)

static void set_modes(const k64_font_t *f) {
  if (glyph_buf) return;                                              // set per batch, in the list
  u32 blend;
  u64 om = font_modes(f, &blend);
  k64_rdp_set_blend_color(blend);
  k64_rdp_set_other_modes(om);
  k64_rdp_set_combine(FONT_CC);
}

// The queued glyphs into the kgfx list: a batch per sheet, shadow pass first.
static k64_kgfx_sprites_t **batch_out;   // k64__font_release: the batch of each sheet
static bool hold;                         // k64__font_hold: draws only queue

static void flush_list(const k64_font_t *f) {
  u32 blend;
  u64 om = font_modes(f, &blend);
  for (u32 sh = 0; sheet_mask >> sh; sh++) {
    if (!(sheet_mask >> sh & 1)) continue;
    k64__glyphs_open(&f->sheets[sh], om, FONT_CC, blend);
    if (batch_out) batch_out[sh] = glyph_buf->open;
    for (int pass = shadow_rgba & 0xFF ? 0 : 1; pass < 2; pass++) {
      int dx = pass ? 0 : shadow_dx, dy = pass ? 0 : shadow_dy;
      for (u32 i = 0; i < nbatch; i++) {
        const item_t *it = &batch[i];
        if (it->sheet != sh) continue;
        const k64_glyph_t *g = &f->glyphs[it->g];
        k64__glyphs_add(it->x + dx, it->y + dy, g->w, g->h, g->sx, g->sy, pass ? palette[it->color] : shadow_rgba);
      }
    }
  }
  k64__glyphs_flush();
  nbatch = 0;
  sheet_mask = 0;
}

// Draws the queued glyphs and empties the batch: one texture load per sheet, shadow pass first.
static void flush(const k64_font_t *f) {
  if (glyph_buf) { flush_list(f); return; }
  // Sheets in ascending order, each loaded once per flush.
  for (u32 sh = 0; sheet_mask >> sh; sh++) {
    if (!(sheet_mask >> sh & 1)) continue;
    k64_rdp_load_tex(FONT_TILE, 0, &f->sheets[sh], K64_TEX_CLAMP, K64_TEX_CLAMP);
    // Pass 0 is the shadow (offset by shadow_dx/dy, drawn first); pass 1 the glyphs. A zero shadow
    // alpha skips pass 0.
    for (int pass = shadow_rgba & 0xFF ? 0 : 1; pass < 2; pass++) {
      int dx = pass ? 0 : shadow_dx, dy = pass ? 0 : shadow_dy;
      if (!pass) k64_rdp_set_prim_color(shadow_rgba);
      for (u32 i = 0; i < nbatch; i++) {
        const item_t *it = &batch[i];
        if (it->sheet != sh) continue;
        const k64_glyph_t *g = &f->glyphs[it->g];
        if (pass) k64_rdp_set_prim_color(palette[it->color]);
        k64_rdp_tex_rect(FONT_TILE, it->x + dx, it->y + dy, g->w, g->h, g->sx, g->sy, 1 << 10, 1 << 10);
      }
    }
  }
  nbatch = 0;
  sheet_mask = 0;
}

// Lays out the text of cursor c from (x, y); draws when `draw`. *color carries the palette index across
// calls (box lines). Returns the pen x at the end.
static int run(const k64_font_t *f, int x, int y, k64__tcur_t c, u8 *color, bool draw) {
  int pen = 0;                   // quarter pixels from x
  int x0 = x;
  u32 prev = 0xFFFF;
  while (c.p < c.e) {
    u32 t = k64__tok(f, &c);
    if (t == K64_TOK_NL) { y += f->line_height; pen = 0; x = x0; prev = 0xFFFF; continue; }
    // Colour tokens select palette slot 0..7 (slot 0 is the draw colour) and draw nothing.
    if (t - K64_TOK_COLOR < 8u) { *color = (u8)(t - K64_TOK_COLOR); continue; }
    if (t == K64_TOK_BREAK || t == K64_TOK_PAGE) continue;      // zero width
    u32 gi = k64__tok_glyph(f, t);
    const k64_glyph_t *g = &f->glyphs[gi];
    // Pen is in quarter pixels; kerning applies between this glyph and the previous one.
    if (prev != 0xFFFF && f->nkern) pen += k64_font_kern(f, prev, gi);
    prev = gi;
    if (draw && g->w) {
      // Batch full: draw what is queued before adding this glyph.
      if (nbatch == BATCH) flush(f);
      batch[nbatch++] = (item_t){(s16)(x + ((pen + 2) >> 2) + g->xoff), (s16)(y + g->yoff), (u16)gi, *color, g->sheet};
      sheet_mask |= 1u << g->sheet;
    }
    pen += g->advance;
  }
  return x + ((pen + 2) >> 2);
}

// Slots 1..7 are settable; slot 0 is the colour passed to each draw call.
void k64_font_set_palette(u32 index, u32 rgba) {
  if (index - 1 < 7) palette[index] = rgba;
}

void k64_font_set_shadow(int dx, int dy, u32 rgba) {
  shadow_dx = dx; shadow_dy = dy; shadow_rgba = rgba;
}

u32 k64_font_get_palette(u32 index) { return index < 8 ? palette[index] : 0; }

void k64_font_get_shadow(int *dx, int *dy, u32 *rgba) {
  *dx = shadow_dx; *dy = shadow_dy; *rgba = shadow_rgba;
}

k64_kgfx_list_t *k64__glyphs_list(void) { return glyph_buf ? glyph_list : NULL; }

static k64__tcur_t cursor(const void *s, u32 bytes, bool idx) {
  return (k64__tcur_t){ (const u8 *)s, (const u8 *)s + bytes, idx };
}

void k64__font_hold(bool on) { hold = on; }

void k64__font_release(const k64_font_t *f, k64_kgfx_sprites_t **out) {
  hold = false;
  if (out) for (u32 i = 0; i < K64_FONT_MAX_SHEETS; i++) out[i] = NULL;
  if (!nbatch) return;
  batch_out = out;
  flush(f);
  batch_out = NULL;
}

u32 k64__font_queued(u32 sheet) {
  u32 n = 0;
  for (u32 i = 0; i < nbatch; i++) n += batch[i].sheet == sheet;
  return n;
}

// Width in pixels of the first line of the text (up to a new line token or the end).
int k64__font_width_tok(const k64_font_t *f, const void *s, u32 bytes, bool idx) {
  k64__tcur_t c = cursor(s, bytes, idx), l = c;
  while (c.p < c.e) {
    const u8 *at = c.p;
    if (k64__tok(f, &c) == K64_TOK_NL) { l.e = at; break; }
  }
  u8 col = 0;
  return run(f, 0, 0, l, &col, false);
}

int k64_font_width(const k64_font_t *f, const char *s) { return k64__font_width_tok(f, s, __builtin_strlen(s), false); }
int k64_font_width_i(const k64_font_t *f, const u16 *s) { return k64__font_width_tok(f, s, k64__idx_bytes(s), true); }

int k64__font_draw_tok(const k64_font_t *f, int x, int y, u32 rgba, const void *s, u32 bytes, bool idx, u8 color) {
  set_modes(f);
  palette[0] = rgba;
  int end = run(f, x, y, cursor(s, bytes, idx), &color, true);
  if (!hold) flush(f);
  return end;
}

int k64_font_draw_n(const k64_font_t *f, int x, int y, u32 rgba, const char *s, u32 len) {
  return k64__font_draw_tok(f, x, y, rgba, s, len, false, 0);
}

int k64_font_draw(const k64_font_t *f, int x, int y, u32 rgba, const char *s) {
  return k64__font_draw_tok(f, x, y, rgba, s, __builtin_strlen(s), false, 0);
}

int k64_font_draw_i(const k64_font_t *f, int x, int y, u32 rgba, const u16 *s) {
  return k64__font_draw_tok(f, x, y, rgba, s, k64__idx_bytes(s), true, 0);
}

int k64_font_printf(const k64_font_t *f, int x, int y, u32 rgba, const char *fmt, ...) {
  char buf[256];
  va_list ap; va_start(ap, fmt); k64_vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
  return k64_font_draw(f, x, y, rgba, buf);
}

u32 k64_font_num_i(const k64_font_t *f, u16 *out, int value) {
  char d[12];
  u32 n = 0, k = 0;
  u32 v = value < 0 ? 0u - (u32)value : (u32)value;
  do { d[k++] = (char)('0' + v % 10); v /= 10; } while (v);
  if (value < 0) out[n++] = (u16)k64_font_glyph(f, '-');
  while (k) out[n++] = (u16)k64_font_glyph(f, (u32)d[--k]);
  out[n] = K64_TOK_END;
  return n;
}

// Word wrap of a text: lines end at a space / break token (the break eats a space), inside a word only when it is
// wider than the box. Used by k64_font_box and k64_font_box_i.
static int box(const k64_font_t *f, int x, int y, int w, u32 align, u32 rgba, k64__tcur_t all, bool draw) {
  if (draw) set_modes(f);
  palette[0] = rgba;
  u8 color = 0;
  int y0 = y;
  const u8 *p = all.p, *e = all.e;
  while (p < e) {
    // Longest prefix that fits: break after the last space, or inside a too-long word.
    k64__tcur_t q = { p, e, all.idx };
    const u8 *brk = 0, *brk_next = 0, *end, *next;
    int pen = 0, brk_pen = 0, width;
    u32 prev = 0xFFFF;
    for (;;) {
      if (q.p == e) { end = q.p; next = q.p; width = pen; break; }
      const u8 *c0 = q.p;
      u32 t = k64__tok(f, &q);
      if (t == K64_TOK_NL) { end = c0; next = q.p; width = pen; break; }
      // Colour codes take no width.
      if (t - K64_TOK_COLOR < 8u || t == K64_TOK_PAGE) continue;
      if (t == K64_TOK_BREAK || t == K64_TOK_SPACE) { brk = c0; brk_next = q.p; brk_pen = pen; }
      if (t == K64_TOK_BREAK) continue;
      u32 gi = k64__tok_glyph(f, t);
      int adv = (prev != 0xFFFF && f->nkern ? k64_font_kern(f, prev, gi) : 0) + f->glyphs[gi].advance;
      prev = gi;
      // Overflow: break at the last space if there is one, else inside the word. The first glyph of
      // a line never breaks.
      if (t != K64_TOK_SPACE && pen + adv > w * 4 && c0 != p) {
        if (brk) { end = brk; next = brk_next; width = brk_pen; }
        else     { end = c0;  next = c0;       width = pen; }
        break;
      }
      pen += adv;
    }
    if (draw) {
      int px = (width + 2) >> 2;
      int lx = x + (align == K64_ALIGN_CENTER ? (w - px) / 2 : align == K64_ALIGN_RIGHT ? w - px : 0);
      run(f, lx, y, (k64__tcur_t){ p, end, all.idx }, &color, true);
    } else {
      k64__tcur_t c = { p, end, all.idx };
      while (c.p < c.e) {
        u32 t = k64__tok(f, &c);
        if (t - K64_TOK_COLOR < 8u) color = (u8)(t - K64_TOK_COLOR);
      }
    }
    y += f->line_height;
    p = next;
  }
  if (draw) flush(f);
  return y - y0;
}

int k64_font_box(const k64_font_t *f, int x, int y, int w, u32 align, u32 rgba, const char *str, bool draw) {
  return box(f, x, y, w, align, rgba, cursor(str, __builtin_strlen(str), false), draw);
}

int k64_font_box_i(const k64_font_t *f, int x, int y, int w, u32 align, u32 rgba, const u16 *s, bool draw) {
  return box(f, x, y, w, align, rgba, cursor(s, k64__idx_bytes(s), true), draw);
}
