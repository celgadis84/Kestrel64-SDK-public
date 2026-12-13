// kestrel64-sdk — internal: glyph records for a kgfx list (font.c, shared with tex.c's HUD text).
#pragma once
#include <k64/font.h>

// True while k64_font_target has a list.
bool k64__glyphs_active(void);
// Makes a batch of texture t with these modes current (joins the open one when it can). t NULL:
// no texture load (flat rectangles whose combiner does not read the texel, ui.c).
void k64__glyphs_open(const k64_tex_t *t, u64 om, u64 cc, u32 blend);
// Adds a 1:1 glyph: screen rectangle, sheet position, colour.
void k64__glyphs_add(int x, int y, u32 w, u32 h, u32 s, u32 t, u32 rgba);
// Same for rotated records (K64_SPR_ROT batches, triangles made by the RSP): centre (x, y) in pixels,
// scales sx, sy (negative flips), angle in radians clockwise, source rectangle s, t, w, h of the sheet.
void k64__glyphs_add_rot(float x, float y, float sx, float sy, float angle, u32 s, u32 t, u32 w, u32 h, u32 rgba);
// Like k64__glyphs_open for rotated records. A batch of the same texture right after the open one
// (plain or rotated) skips the texture load.
void k64__glyphs_open_rot(const k64_tex_t *t, u64 om, u64 cc, u32 blend);
// The list k64_font_target set (NULL outside).
k64_kgfx_list_t *k64__glyphs_list(void);
// Writes the new records back from D$, for the RSP.
void k64__glyphs_flush(void);

// ---- token reader shared by font.c and textbox.c --------------------------------------------
// A text is either UTF-8 (decoded here into the same tokens a baker would have written) or a baked
// u16 glyph-index string (read as it is). A token is a glyph index or one of the K64_TOK_* codes.
typedef struct { const u8 *p, *e; bool idx; } k64__tcur_t;

// Next codepoint; malformed sequences decode as U+FFFD (drawn as the fallback glyph).
static inline u32 k64__utf8(const u8 **ps, const u8 *e) {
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

// Next token, advancing c->p (2 bytes of an index string, one UTF-8 character otherwise).
static inline u32 k64__tok(const k64_font_t *f, k64__tcur_t *c) {
  if (c->idx) {
    u32 t = *(const u16 *)c->p;
    c->p += 2;
    return t;
  }
  u32 cp = k64__utf8(&c->p, c->e);
  if (cp == ' ') return K64_TOK_SPACE;
  if (cp - 1 < 8) return K64_TOK_COLOR + cp - 1;
  if (cp == '\n') return K64_TOK_NL;
  if (cp == '\f') return K64_TOK_PAGE;
  if (cp == 0x200B) return K64_TOK_BREAK;
  return k64_font_glyph(f, cp);
}

// Glyph index to draw for a glyph / space token (an index past the font falls back to its '?').
static inline u32 k64__tok_glyph(const k64_font_t *f, u32 t) {
  return t == K64_TOK_SPACE ? f->space : t < f->nglyphs ? t : f->fallback;
}
// Tokens that take no width and no typing time.
static inline bool k64__tok_ctl(u32 t) { return t - K64_TOK_COLOR < 8u || t == K64_TOK_BREAK; }
// Bytes of an END-terminated index string (without the END).
static inline u32 k64__idx_bytes(const u16 *s) {
  const u16 *p = s;
  while (*p != K64_TOK_END) p++;
  return (u32)((const u8 *)p - (const u8 *)s);
}

// Draws bytes [s, s + bytes) of a UTF-8 (idx = false) or index text; the font starts in palette slot `color`
// (0 = rgba). With k64__font_hold the glyphs are only queued.
int k64__font_draw_tok(const k64_font_t *f, int x, int y, u32 rgba, const void *s, u32 bytes, bool idx, u8 color);
int k64__font_width_tok(const k64_font_t *f, const void *s, u32 bytes, bool idx);
// Whole page in one go: between hold(true) and release the draws of any line queue their glyphs (up to the
// queue size) instead of flushing, so that a kgfx target gets ONE batch per sheet for the whole page.
// release flushes and reports the batch of each sheet (NULL for a sheet with no glyphs) in out[K64_FONT_MAX_SHEETS].
void k64__font_hold(bool on);
void k64__font_release(const k64_font_t *f, k64_kgfx_sprites_t **out);
// Glyphs queued so far on a sheet.
u32 k64__font_queued(u32 sheet);
