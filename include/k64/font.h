// kestrel64-sdk — proportional fonts (.k64f, baked by `k64bake.py font` / k64_add_rom FONTS).
//
// Glyphs are I4 (16 alpha levels) on sheets of up to 128x64 = all of TMEM. A draw call lays
// the string out once, then per sheet it uses: one TMEM load (skipped when already resident)
// and one textured rectangle per glyph. Antialiased fonts blend with the framebuffer;
// 1-bit fonts use alpha compare (no framebuffer read). Advances and kerning are in quarter
// pixels, glyphs land on whole pixels.
//
// Strings are UTF-8. '\n' starts a new line at the starting x. Bytes 0x01..0x08 switch the
// color to palette entry 0..7 (entry 0 = the color passed to the call), e.g.
// "Press \x02A\x01 to start" with k64_font_set_palette(2 -> green).
// U+200B (zero width space) is a line-break opportunity that draws nothing and takes no width: a baker
// puts it between CJK characters (kinsoku applied) so that text without spaces wraps where it may
// (k64_font_box, k64_textbox). It needs no glyph in the font.
#pragma once
#include "hw.h"
#include "tex.h"
#include "kgfx.h"

#define K64_FONT_MAX_SHEETS 16

typedef struct {
  u8 sx, sy, w, h;              // on the sheet
  s8 xoff, yoff;                // from the pen and from the line top
  u8 advance;                   // quarter pixels
  u8 sheet;
} k64_glyph_t;

typedef struct {
  const u16 *codepoints;        // ascending
  const k64_glyph_t *glyphs;
  const u32 *kern;              // left << 20 | right << 8 | (s8 adjust, quarter px), ascending
  const u16 *kern_first;        // [glyph]: first pair with that left glyph (nglyphs + 1)
  u16 nglyphs, nkern, line_height, ascent, fallback, space;   // space: glyph of U+0020 (K64_TOK_SPACE)
  u8 nsheets;
  bool mono, ascii;             // ascii: codepoints[i] == 32 + i for 32..126
  k64_tex_t sheets[K64_FONT_MAX_SHEETS];
} k64_font_t;

enum { K64_ALIGN_LEFT = 0, K64_ALIGN_CENTER = 1, K64_ALIGN_RIGHT = 2 };

// Parse a resident .k64f blob (8-byte aligned). Returns false on a bad header.
bool k64_font_from_blob(k64_font_t *f, const void *blob);

// Glyph index for a codepoint (the font's '?' when missing).
u32 k64_font_glyph(const k64_font_t *f, u32 cp);

// Kerning adjust in quarter pixels between glyph indices a and b (0 when the font has none).
int k64_font_kern(const k64_font_t *f, u32 a, u32 b);

// Width in pixels of the first line of `s` (up to '\n' or the end).
int k64_font_width(const k64_font_t *f, const char *s);

// Palette for the 0x02..0x08 color codes (entries 1..7). Colors are RGBA8888.
void k64_font_set_palette(u32 index, u32 rgba);

// Draws at (x, y) = top-left of the first line, 1-cycle mode, color = prim * glyph alpha.
// Changes other-modes/combine/prim. Returns the pen x after the last glyph.
int k64_font_draw(const k64_font_t *f, int x, int y, u32 rgba, const char *s);
// Same with up to `len` bytes of s.
int k64_font_draw_n(const k64_font_t *f, int x, int y, u32 rgba, const char *s, u32 len);
int k64_font_printf(const k64_font_t *f, int x, int y, u32 rgba, const char *fmt, ...)
    __attribute__((format(printf, 5, 6)));

// ---- baked text: glyph-index strings ------------------------------------------------------
// A baker that knows the font (tools/k64font.py encode_text, the engine's i18n baker) turns a UTF-8 text into
// an array of u16 glyph indices of THIS font, so that nothing is decoded at run time. Values below
// K64_TOK_COLOR are glyph indices; the reserved ones at the top are:
//   K64_TOK_COLOR + n (n = 0..7)  palette slot n (like byte 0x01 + n), draws nothing
//   K64_TOK_SPACE                 the space glyph, and a line-break opportunity (the break eats it)
//   K64_TOK_BREAK                 zero width break opportunity (CJK text without spaces, kinsoku applied)
//   K64_TOK_PAGE                  page break (k64_textbox)
//   K64_TOK_NL                    new line
//   K64_TOK_END                   end of the string
// The k64_font_*_i / k64_textbox_*_idx functions take such strings and behave like their UTF-8 twins.
enum { K64_TOK_COLOR = 0xFFF0, K64_TOK_SPACE = 0xFFFB, K64_TOK_BREAK = 0xFFFC, K64_TOK_PAGE = 0xFFFD,
       K64_TOK_NL = 0xFFFE, K64_TOK_END = 0xFFFF };
int k64_font_width_i(const k64_font_t *f, const u16 *s);
int k64_font_draw_i(const k64_font_t *f, int x, int y, u32 rgba, const u16 *s);
int k64_font_box_i(const k64_font_t *f, int x, int y, int w, u32 align, u32 rgba, const u16 *s, bool draw);
// Writes the decimal digits of `value` (a minus sign when negative, glyphs of the font) as an END-terminated
// glyph-index string into out[] (at least 12 entries); returns the number of glyphs. For formatted numbers
// inside baked text (HUD values): draw the pieces one after the other with k64_font_draw_i.
u32 k64_font_num_i(const k64_font_t *f, u16 *out, int value);

// Word-wrapped paragraph in a box `w` pixels wide, each line aligned. Breaks at spaces
// (a word wider than the box is split), honours '\n'. Returns the height used.
// With draw = false only measures.
int k64_font_box(const k64_font_t *f, int x, int y, int w, u32 align, u32 rgba, const char *s, bool draw);

// Drop shadow for the following draws: offset in pixels and color (alpha 0 = off).
void k64_font_set_shadow(int dx, int dy, u32 rgba);
// The current palette slot (0 = the last draw colour) and shadow, to save and restore them.
u32 k64_font_get_palette(u32 index);
void k64_font_get_shadow(int *dx, int *dy, u32 *rgba);

// ---- text through the RSP ---------------------------------------------------------------
// Between k64_font_target(&list, &buf) and k64_font_target(NULL, NULL) every k64_font_* and
// k64_text_* draw records into the kgfx list instead of writing the RDP ring: the CPU only packs
// 16-byte records and the RSP makes the rectangles (a SPRITES batch per sheet; strings drawn in a
// row with the same font share one batch, with its single texture load). The text keeps its
// place in the list's order, the other modes, combiner and TMEM are replaced (set yours again
// after it), and after the list's k64_kgfx_wait call k64_rdp_forget, k64_rmode_forget and
// k64_tex_tmem_forget. Text that does not change is the big win: record it once into a sublist
// ending in k64_kgfx_ret (written back, with a buffer you do not reset) and k64_kgfx_call it every
// frame, which leaves the CPU no layout and no records at all (demos/20_fonts: 2.0 -> 0.02 ms a
// field). Text that changes costs about the same CPU as drawing it directly.
typedef struct {
  u8 *mem;
  u32 cap, used;
  k64_kgfx_sprites_t *open;     // batch the next glyphs can join, its palette size and modes
  u32 npal;
  k64_kgfx_list_t *list;
  const u64 *after;             // list position right after that batch
  const k64_tex_t *tex;
  u64 om, cc;
  u32 blend;
  bool rot;                     // the open batch holds rotated records (ui.h needles, dials)
} k64_textbuf_t;
// `mem`: 16-byte aligned KSEG0 memory, about 16 bytes per glyph + 220 per batch. Text that does
// not fit is left out. It is read by the RSP: keep it untouched until k64_kgfx_wait.
void k64_textbuf_init(k64_textbuf_t *b, void *mem, u32 bytes);
// Empties the buffer: once per list, after its wait and before recording the next.
void k64_textbuf_reset(k64_textbuf_t *b);
// Sends the text to `l`, using `b`; NULL returns it to the RDP ring.
void k64_font_target(k64_kgfx_list_t *l, k64_textbuf_t *b);
// Horizontal scale of everything recorded into the list from now on (text, digits, icons, ui.h textured
// pieces; xs = 1 is off): x' = pivot_x + (x - pivot_x) * xs, widths * xs, heights unchanged. For anamorphic 16:9
// (xs = 0.75 compensates the TV's stretch). The records become rotated ones (angle 0, 40 bytes, two triangles by
// the RSP, the same path as k64_ui_needle); nothing is drawn by the CPU. Only under k64_font_target.
// Set it before the draw and back to 1 after; flat rectangles (k64_ui_rect, bars) should be drawn at xs = 1.
void k64_font_set_xscale(float xs, int pivot_x);
// Same for both axes: x' = pivot_x + (x - pivot_x) * xs, y' = pivot_y + (y - pivot_y) * ys, sizes scaled. Used for text of
// another size than the baked one (HUD text widgets); k64_font_set_scale(1, 1, 0, 0) is off. set_xscale = ys 1.
void k64_font_set_scale(float xs, float ys, int pivot_x, int pivot_y);
