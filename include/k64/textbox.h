// kestrel64-sdk — dialogue text box (docs/TEXTBOX.md): typewriter text with word wrap and pages,
// a skin of textured widgets, speaker tab, portrait, "more" arrow and a choice list. Built on
// k64/ui.h and k64/font.h; the data of a conversation comes from k64/dlg.h.
//
//   k64_textbox_t tb;
//   k64_textbox_init(&tb, &cfg);
//   k64_textbox_open(&tb, "Hello there.\nHow are you?\fSecond page.");
//   // every frame:
//   k64_textbox_state_t s = k64_textbox_update(&tb, pad->pressed, pad->held);
//   k64_font_target(&list, &buf);              // record into the kgfx list, drawn by the RSP
//   k64_textbox_draw(&tb);
//   k64_font_target(NULL, NULL);
//
// Markup in the text: '\n' new line, '\f' page break, bytes 0x01..0x08 select a font palette
// colour (k64_font_set_palette; they take no width and no typing time). Lines that do not fit
// the box width wrap at spaces, and more lines than the box shows continue on the next page.
// The wrapping is done once when the text is opened, from the font's advance widths.
//
// Baked text: every text / speaker / choice also comes as a u16 glyph-index string of the box's font
// (k64/font.h, K64_TOK_*; the `_idx` functions and k64_textbox_open_node of a dialogue made with a font). Nothing is
// decoded at run time then: line breaks are the K64_TOK_SPACE / K64_TOK_BREAK tokens the baker put in.
//
// Draw order inside k64_textbox_draw: every skin widget first (one texture load for all of
// them: panel, tab, choice list, arrows), then the portrait, then all the text (one font
// batch). There are no flat rectangles.
#pragma once
#include "dlg.h"
#include "ui.h"

enum { K64_TB_MAX_LINES = 48, K64_TB_MAX_PAGES = 24, K64_TB_MAX_CHOICES = 6 };
// Page cache: the skin, portrait, speaker and text of a page are recorded once, when it begins, into
// a sublist the box keeps (K64_TB_CACHE_BYTES of records, pages up to K64_TB_MAX_PAGE_CHARS typed
// characters; a page that does not fit is drawn the long way). Per frame the typewriter only sets
// the record count of two batches (shadow, glyphs) and CALLs the sublist.
// A font of several sheets (CJK) records ONE batch per sheet for the whole page (so TMEM is loaded once per sheet
// and pass), the typewriter sets the record count of each.
enum { K64_TB_CACHE_BYTES = 16384, K64_TB_MAX_PAGE_CHARS = 384, K64_TB_CHOICE_CACHE_BYTES = 6144 };

// The skin: widgets cut from ONE texture (an atlas that fits TMEM, e.g. RGBA16 64x32).
typedef struct {
  const k64_tex_t *tex;
  k64_texrect_t panel;          // the box, cut in 9 parts
  u8 corner;                    // panel corner, texels
  k64_texrect_t tab;            // speaker name tab, cut in 9 parts (its height is the tab height)
  u8 tab_corner;
  k64_texrect_t arrow;          // "more" arrow, one frame
  k64_texrect_t cursor;         // choice cursor, one frame
} k64_textbox_skin_t;

// Configuration, copied into the box by k64_textbox_init (the skin and the font must outlive it).
typedef struct {
  const k64_font_t *font;
  k64_textbox_skin_t skin;
  s16 x, y, w, h;               // the box rectangle in pixels
  u8 pad_x, pad_y;              // space between the box edge and the text (0 = 10 and 8)
  u8 lines;                     // lines shown at once (0 = as many as fit the height)
  u8 speed;                     // typing speed, 1/16 characters per update (0 = 16, one a frame)
  u32 col_text, col_name, col_choice, col_select;   // RGBA8888 (0 = white, white, white, yellow)
} k64_textbox_cfg_t;

typedef enum {
  K64_TB_TYPING,                // the page is being typed (A: complete it, held: fast)
  K64_TB_WAIT,                  // page typed, arrow blinking (A: next page, or done)
  K64_TB_CHOICE,                // last page typed, choices shown (up/down, A picks)
  K64_TB_DONE,                  // closed (also the state before the first open)
} k64_textbox_state_t;

typedef struct { u16 start, len, nchars; u8 color; } k64_tb_line_t;

typedef struct {
  k64_textbox_cfg_t c;
  k64_textbox_state_t state;
  const void *text;             // the opened text: UTF-8 or (itext) u16 glyph indices (must stay valid while open)
  const void *speaker;          // NULL or empty = no tab (sp_idx: glyph indices)
  const k64_tex_t *ptex;        // portrait: sub-rectangle of a texture, drawn inside the box
  k64_texrect_t prect;
  const void *choice[K64_TB_MAX_CHOICES];
  bool itext, sp_idx, ch_idx;   // which of the above are glyph-index strings
  u8 nchoices, cursor;
  s8 picked;                    // choice made (-1 = none)
  u8 nlines, npages, page, lines;
  u8 ff_ok;                     // A was released since the page began: holding it may fast-forward
  u16 text_w;                   // width of the text area in pixels
  u16 choice_w;                 // width of the widest choice
  u32 pos;                      // characters typed so far, 1/16 each
  u32 page_chars;               // characters of the current page
  u32 tick;
  k64_ui_repeat_t rep;
  u8 page_first[K64_TB_MAX_PAGES + 1];   // first line of each page (+ end)
  k64_tb_line_t line[K64_TB_MAX_LINES];
  // page cache (see K64_TB_CACHE_BYTES)
  bool cached;
  k64_kgfx_sprites_t *h_shadow[K64_FONT_MAX_SHEETS], *h_glyph[K64_FONT_MAX_SHEETS];   // text batches per sheet (shadow may be NULL)
  u8 tsheet[K64_TB_MAX_PAGE_CHARS];         // sheet of the record of each typed character (0xFF: none)
  u16 cnt[K64_FONT_MAX_SHEETS], cnt_n;      // records shown per sheet, for the first cnt_n typed characters
  u64 sub[96] K64_ALIGN(8);
  k64_textbuf_t tbuf;
  u8 mem[K64_TB_CACHE_BYTES] K64_ALIGN(16);
  // choice cache: panel + every choice text in one sublist, built when the choices appear; the highlighted
  // row is a palette index change of its records (K64_TB_CHOICE_CACHE_BYTES)
  bool ccached;
  u8 chl;                                   // row highlighted in the cached batch
  k64_kgfx_sprites_t *ch_glyph[K64_FONT_MAX_SHEETS];
  u16 crow[K64_FONT_MAX_SHEETS][K64_TB_MAX_CHOICES + 1];   // records before each row in the glyph batch of a sheet (+ end)
  u64 csub[64] K64_ALIGN(8);
  k64_textbuf_t cbuf;
  u8 cmem[K64_TB_CHOICE_CACHE_BYTES] K64_ALIGN(16);
} k64_textbox_t;

// Sets the box up from `cfg` (closed). Call again to change the skin or the rectangle.
void k64_textbox_init(k64_textbox_t *tb, const k64_textbox_cfg_t *cfg);
// Speaker tab text (NULL = no tab). Set it before k64_textbox_open; the pointer must stay valid.
void k64_textbox_set_speaker(k64_textbox_t *tb, const char *name);
// Portrait: region `r` of `t` drawn at the left inside the box; the text moves right. NULL clears
// it. Set it before k64_textbox_open (the wrapping depends on the width left).
void k64_textbox_set_portrait(k64_textbox_t *tb, const k64_tex_t *t, const k64_texrect_t *r);
// Choices shown after the last page (up to K64_TB_MAX_CHOICES; the strings must stay valid).
// Set them before k64_textbox_open; 0 clears.
void k64_textbox_set_choices(k64_textbox_t *tb, const char *const *labels, u32 n);
// The same with glyph-index strings (END terminated u16, see k64/font.h): speaker, choices, text.
void k64_textbox_set_speaker_idx(k64_textbox_t *tb, const u16 *name);
void k64_textbox_set_choices_idx(k64_textbox_t *tb, const u16 *const *labels, u32 n);
void k64_textbox_open_idx(k64_textbox_t *tb, const u16 *text);
// Lays the text out (wrap + pages) and starts typing page 0. Keeps the speaker / portrait /
// choices set before; the choice cursor goes back to 0.
void k64_textbox_open(k64_textbox_t *tb, const char *text);
// Opens a baked node: its speaker and choices, and its text (glyph indices when the dialogue was baked with a font). The portrait name is left to the game
// (set it with k64_textbox_set_portrait before this call).
void k64_textbox_open_node(k64_textbox_t *tb, const k64_dlg_t *d, const k64_dlg_node_t *n);
// One update (60 per second): `pressed` / `held` are k64_pad_t masks. Returns the state. A page
// change (and k64_textbox_open) records the page cache: call them with the RSP idle (after
// k64_kgfx_wait) and outside a k64_font_target pair, which they leave cleared.
k64_textbox_state_t k64_textbox_update(k64_textbox_t *tb, u16 pressed, u16 held);
// Records the box into the kgfx list of k64_font_target (see the order above). Nothing is drawn
// when the box is DONE. Call after k64_ui_begin has run for the frame, as for any widget.
void k64_textbox_draw(k64_textbox_t *tb);
// Index of the choice picked when the state became DONE (-1 when there were no choices).
K64_INLINE int k64_textbox_choice(const k64_textbox_t *tb) { return tb->picked; }
// Stops the box without waiting for the player (state DONE, no choice).
void k64_textbox_close(k64_textbox_t *tb);
