// kestrel64-sdk — dialogue text box: see k64/textbox.h and docs/TEXTBOX.md.
#include <k64/k64.h>
#include <k64/textbox.h>
#include "glyphs.h"

enum { DEF_PAD_X = 10, DEF_PAD_Y = 8, DEF_SPEED = 16, FAST = 4, CHOICE_ROW_EXTRA = 3 };

// A string is UTF-8 or (idx) END-terminated u16 glyph indices: the same token reader serves both.
static u32 str_bytes(const void *s, bool idx) {
  return idx ? k64__idx_bytes(s) : (u32)__builtin_strlen(s);
}
static bool str_empty(const void *s, bool idx) {
  return !s || (idx ? *(const u16 *)s == K64_TOK_END : *(const char *)s == 0);
}
static int str_width(const k64_font_t *f, const void *s, bool idx) {
  return k64__font_width_tok(f, s, str_bytes(s, idx), idx);
}
static void str_draw(const k64_font_t *f, int x, int y, u32 rgba, const void *s, bool idx) {
  k64__font_draw_tok(f, x, y, rgba, s, str_bytes(s, idx), idx, 0);
}
static bool str_has_color(const k64_font_t *f, const void *s, bool idx) {
  k64__tcur_t c = { s, (const u8 *)s + str_bytes(s, idx), idx };
  while (c.p < c.e)
    if (k64__tok(f, &c) - K64_TOK_COLOR < 8u) return true;
  return false;
}

void k64_textbox_init(k64_textbox_t *tb, const k64_textbox_cfg_t *cfg) {
  *tb = (k64_textbox_t){ .c = *cfg, .state = K64_TB_DONE, .picked = -1 };
  k64_textbox_cfg_t *c = &tb->c;
  if (!c->pad_x) c->pad_x = DEF_PAD_X;
  if (!c->pad_y) c->pad_y = DEF_PAD_Y;
  if (!c->speed) c->speed = DEF_SPEED;
  if (!c->col_text) c->col_text = 0xFFFFFFFF;
  if (!c->col_name) c->col_name = 0xFFFFFFFF;
  if (!c->col_choice) c->col_choice = 0xFFFFFFFF;
  if (!c->col_select) c->col_select = 0xFFE060FF;
  int lines = c->lines ? c->lines : (c->h - 2 * c->pad_y) / c->font->line_height;
  tb->lines = (u8)(lines < 1 ? 1 : lines > K64_TB_MAX_LINES ? K64_TB_MAX_LINES : lines);
  k64_ui_repeat_init(&tb->rep);
}

void k64_textbox_set_speaker(k64_textbox_t *tb, const char *name) { tb->speaker = name; tb->sp_idx = false; }
void k64_textbox_set_speaker_idx(k64_textbox_t *tb, const u16 *name) { tb->speaker = name; tb->sp_idx = true; }

void k64_textbox_set_portrait(k64_textbox_t *tb, const k64_tex_t *t, const k64_texrect_t *r) {
  tb->ptex = r ? t : NULL;
  if (r) tb->prect = *r;
}

static void set_choices(k64_textbox_t *tb, const void *const *labels, u32 n, bool idx) {
  if (n > K64_TB_MAX_CHOICES) n = K64_TB_MAX_CHOICES;
  tb->nchoices = (u8)n;
  tb->ch_idx = idx;
  tb->choice_w = 0;
  for (u32 i = 0; i < n; i++) {
    tb->choice[i] = labels[i];
    int w = str_width(tb->c.font, labels[i], idx);
    if (w > tb->choice_w) tb->choice_w = (u16)w;
  }
}

void k64_textbox_set_choices(k64_textbox_t *tb, const char *const *labels, u32 n) {
  set_choices(tb, (const void *const *)labels, n, false);
}
void k64_textbox_set_choices_idx(k64_textbox_t *tb, const u16 *const *labels, u32 n) {
  set_choices(tb, (const void *const *)labels, n, true);
}

// Wraps the text into tb->line[] and groups the lines in pages (tb->lines each, or up to a '\f').
// Same breaking rules as k64_font_box: at spaces, inside a word only when it is wider than the
// box; colour codes take no width. Each line remembers the colour code active at its start and
// its number of typed characters.
static void layout(k64_textbox_t *tb, const void *text) {
  const k64_font_t *f = tb->c.font;
  bool idx = tb->itext;
  const u8 *p = text, *e = p + str_bytes(text, idx);
  int w4 = tb->text_w * 4;
  u8 color = 0;
  bool force = true;                      // the next line starts a page
  u32 in_page = 0;
  tb->nlines = 0;
  tb->npages = 0;
  while (p < e && tb->nlines < K64_TB_MAX_LINES) {
    k64__tcur_t q = { p, e, idx };
    const u8 *brk = 0, *brk_next = 0, *end, *next;
    int pen = 0;
    u32 prev = 0xFFFF;
    bool page_break = false;
    for (;;) {
      if (q.p == e) { end = q.p; next = q.p; break; }
      const u8 *c0 = q.p;
      u32 t = k64__tok(f, &q);
      if (t == K64_TOK_NL) { end = c0; next = q.p; break; }
      if (t == K64_TOK_PAGE) { end = c0; next = q.p; page_break = true; break; }
      if (t - K64_TOK_COLOR < 8u) continue;
      if (t == K64_TOK_BREAK || t == K64_TOK_SPACE) { brk = c0; brk_next = q.p; }
      if (t == K64_TOK_BREAK) continue;
      u32 gi = k64__tok_glyph(f, t);
      int adv = (prev != 0xFFFF && f->nkern ? k64_font_kern(f, prev, gi) : 0) + f->glyphs[gi].advance;
      prev = gi;
      if (t != K64_TOK_SPACE && pen + adv > w4 && c0 != p) {
        if (brk) { end = brk; next = brk_next; }
        else { end = c0; next = c0; }
        break;
      }
      pen += adv;
    }
    if (page_break && end == p) {         // a page token alone: only closes the page
      force = true;
      p = next;
      continue;
    }
    if (force || in_page == tb->lines) {
      if (tb->npages == K64_TB_MAX_PAGES) break;
      tb->page_first[tb->npages++] = tb->nlines;
      in_page = 0;
      force = false;
    }
    k64_tb_line_t *L = &tb->line[tb->nlines++];
    L->start = (u16)(p - (const u8 *)text);
    L->len = (u16)(end - p);
    L->color = color;
    L->nchars = 0;
    for (k64__tcur_t c = { p, end, idx }; c.p < c.e;) {
      u32 t = k64__tok(f, &c);
      if (t - K64_TOK_COLOR < 8u) color = (u8)(t - K64_TOK_COLOR);
      else if (t != K64_TOK_BREAK) L->nchars++;
    }
    in_page++;
    if (page_break) force = true;
    p = next;
  }
  if (!tb->npages) tb->page_first[tb->npages++] = 0;    // empty text: one empty page
  tb->page_first[tb->npages] = tb->nlines;
}

static void begin_page(k64_textbox_t *tb, u32 page);
static void build_cache(k64_textbox_t *tb);
static void build_choice_cache(k64_textbox_t *tb);

static void arrive(k64_textbox_t *tb) {
  tb->state = tb->page + 1 == tb->npages && tb->nchoices ? K64_TB_CHOICE : K64_TB_WAIT;
  if (tb->state == K64_TB_CHOICE) build_choice_cache(tb);
}

static void begin_page(k64_textbox_t *tb, u32 page) {
  tb->page = (u8)page;
  tb->pos = 0;
  tb->page_chars = 0;
  for (u32 i = tb->page_first[page]; i < tb->page_first[page + 1]; i++) tb->page_chars += tb->line[i].nchars;
  tb->ff_ok = 0;
  tb->state = K64_TB_TYPING;
  tb->ccached = false;
  build_cache(tb);
  if (!tb->page_chars) arrive(tb);
}

static void open_any(k64_textbox_t *tb, const void *text, bool idx) {
  int w = tb->c.w - 2 * tb->c.pad_x - (tb->ptex ? tb->prect.w + tb->c.pad_x : 0);
  tb->text_w = (u16)(w > 8 ? w : 8);
  tb->text = text;
  tb->itext = idx;
  tb->picked = -1;
  tb->cursor = 0;
  layout(tb, text);
  k64_ui_repeat_init(&tb->rep);
  begin_page(tb, 0);
}

void k64_textbox_open(k64_textbox_t *tb, const char *text) { open_any(tb, text, false); }
void k64_textbox_open_idx(k64_textbox_t *tb, const u16 *text) { open_any(tb, text, true); }

void k64_textbox_open_node(k64_textbox_t *tb, const k64_dlg_t *d, const k64_dlg_node_t *n) {
  const void *labels[K64_TB_MAX_CHOICES];
  bool idx = d->indexed;
  u32 nc = n->nchoices < K64_TB_MAX_CHOICES ? n->nchoices : K64_TB_MAX_CHOICES;
  for (u32 i = 0; i < nc; i++) {
    u32 o = k64_dlg_choice(d, n, i)->text;
    labels[i] = idx ? (const void *)k64_dlg_idx(d, o) : (const void *)k64_dlg_str(d, o);
  }
  set_choices(tb, labels, nc, idx);
  if (idx) k64_textbox_set_speaker_idx(tb, n->speaker ? k64_dlg_idx(d, n->speaker) : NULL);
  else k64_textbox_set_speaker(tb, n->speaker ? k64_dlg_str(d, n->speaker) : NULL);
  open_any(tb, idx ? (const void *)k64_dlg_idx(d, n->text) : (const void *)k64_dlg_str(d, n->text), idx);
}

void k64_textbox_close(k64_textbox_t *tb) {
  tb->state = K64_TB_DONE;
  tb->picked = -1;
}

// Rows of the choice list: the highlighted one uses palette slot 1 (col_select), the others slot 0.
static void choice_hilite(k64_textbox_t *tb) {
  if (!tb->ccached || tb->chl == tb->cursor) return;
  tb->chl = tb->cursor;
  for (u32 sh = 0; sh < tb->c.font->nsheets; sh++) {
    k64_kgfx_sprites_t *h = tb->ch_glyph[sh];
    if (!h) continue;
    for (u32 i = 0; i < tb->nchoices; i++)
      for (u32 k = tb->crow[sh][i]; k < tb->crow[sh][i + 1u]; k++)
        h->spr[k].s = (u16)((h->spr[k].s & ~(15u << 10)) | (u32)(i == tb->cursor) << 10);
    k64_dcache_writeback(h->spr, tb->crow[sh][tb->nchoices] * sizeof(k64_kgfx_sprite_t));
  }
}

k64_textbox_state_t k64_textbox_update(k64_textbox_t *tb, u16 pressed, u16 held) {
  tb->tick++;
  if (!(held & K64_PAD_A)) tb->ff_ok = 1;
  switch (tb->state) {
    case K64_TB_TYPING: {
      u32 full = tb->page_chars << 4;
      if (pressed & K64_PAD_A) {                       // A completes the page at once
        tb->pos = full;
        arrive(tb);
        break;
      }
      tb->pos += tb->c.speed * ((held & K64_PAD_A) && tb->ff_ok ? FAST : 1);
      if (tb->pos >= full) {
        tb->pos = full;
        arrive(tb);
      }
      break;
    }
    case K64_TB_WAIT:
      if (pressed & K64_PAD_A) {
        if (tb->page + 1 < tb->npages) begin_page(tb, tb->page + 1u);
        else tb->state = K64_TB_DONE;
      }
      break;
    case K64_TB_CHOICE: {
      k64_pad_t p = { .pressed = pressed, .held = held };
      u16 fire = k64_ui_repeat(&tb->rep, &p, K64_PAD_UP | K64_PAD_DOWN);
      if (fire & K64_PAD_UP) tb->cursor = (u8)((tb->cursor + tb->nchoices - 1) % tb->nchoices);
      if (fire & K64_PAD_DOWN) tb->cursor = (u8)((tb->cursor + 1) % tb->nchoices);
      choice_hilite(tb);
      if (pressed & K64_PAD_A) {
        tb->picked = (s8)tb->cursor;
        tb->state = K64_TB_DONE;
      }
      break;
    }
    default: break;
  }
  return tb->state;
}

// Bytes of line `L` holding its first n typed characters.
static u32 prefix_bytes(const k64_textbox_t *tb, const k64_tb_line_t *L, u32 n) {
  if (n >= L->nchars) return L->len;
  const u8 *s = (const u8 *)tb->text + L->start;
  k64__tcur_t c = { s, s + L->len, tb->itext };
  while (c.p < c.e && n) {
    u32 t = k64__tok(tb->c.font, &c);
    if (!k64__tok_ctl(t)) n--;
  }
  return (u32)(c.p - s);
}

// A line (or its first `len` bytes) in `color`: the font starts in that palette slot.
static void draw_line(const k64_textbox_t *tb, int x, int y, u32 rgba, const u8 *s, u32 len, u8 color) {
  k64__font_draw_tok(tb->c.font, x, y, rgba, s, len, tb->itext, color);
}

typedef struct { int tab_w, tab_h, tab_x, tab_y, tx, ty; bool has_name; } geom_t;

static geom_t geom(const k64_textbox_t *tb) {
  const k64_textbox_cfg_t *c = &tb->c;
  const k64_textbox_skin_t *sk = &c->skin;
  geom_t g;
  g.has_name = !str_empty(tb->speaker, tb->sp_idx);
  g.tab_w = 0; g.tab_h = sk->tab.h; g.tab_x = c->x + 8; g.tab_y = c->y - g.tab_h;
  if (g.has_name) {
    g.tab_w = str_width(c->font, tb->speaker, tb->sp_idx) + 2 * sk->tab_corner + 8;
    if (g.tab_w < sk->tab.w) g.tab_w = sk->tab.w;
  }
  g.tx = c->x + c->pad_x + (tb->ptex ? tb->prect.w + c->pad_x : 0);
  g.ty = c->y + c->pad_y;
  return g;
}

// Skin, portrait and speaker of the page.
static void draw_static(const k64_textbox_t *tb, const geom_t *g) {
  const k64_textbox_cfg_t *c = &tb->c;
  const k64_textbox_skin_t *sk = &c->skin;
  const k64_font_t *f = c->font;
  k64_ui_panel9_r(sk->tex, &sk->panel, sk->corner, c->x, c->y, c->w, c->h);
  if (g->has_name) k64_ui_panel9_r(sk->tex, &sk->tab, sk->tab_corner, g->tab_x, g->tab_y, g->tab_w, g->tab_h);
  if (tb->ptex)
    k64_ui_icons_r(tb->ptex, &tb->prect, tb->prect.w, c->x + c->pad_x, c->y + (c->h - tb->prect.h) / 2, 0, 1, 1);
  if (g->has_name)
    str_draw(f, g->tab_x + (g->tab_w - str_width(f, tb->speaker, tb->sp_idx)) / 2,
             g->tab_y + (g->tab_h - (int)f->line_height) / 2, c->col_name, tb->speaker, tb->sp_idx);
}

// All the text of the page, typed completely, shifted by (dx, dy), in `rgba` for slot 0.
static void draw_page_text(const k64_textbox_t *tb, const geom_t *g, int dx, int dy, u32 rgba) {
  int lh = tb->c.font->line_height;
  u32 first = tb->page_first[tb->page];
  for (u32 i = first; i < tb->page_first[tb->page + 1u]; i++) {
    const k64_tb_line_t *L = &tb->line[i];
    draw_line(tb, g->tx + dx, g->ty + dy + (int)(i - first) * lh, rgba, (const u8 *)tb->text + L->start, L->len, L->color);
  }
}

// Records the page into the box's own sublist: skin, portrait, speaker, then the text as batches
// (shadows, glyphs) per font sheet in typing order, so that showing the first n characters is just a
// record count per sheet. A page is drawn between k64__font_hold and release, so every sheet gets ONE
// batch (TMEM loaded once per sheet) however the sheets alternate in the text. Falls back to the plain
// path (cached = false) when the page does not fit.
static void build_cache(k64_textbox_t *tb) {
  tb->cached = false;
  const k64_font_t *f = tb->c.font;
  for (u32 i = 0; i < K64_FONT_MAX_SHEETS; i++) tb->h_shadow[i] = tb->h_glyph[i] = NULL;
  if (tb->page_chars > K64_TB_MAX_PAGE_CHARS) return;
  // Sheet of the record of each typed character (a glyph with no width, such as a space, has none).
  u32 c = 0, rec = 0, exp[K64_FONT_MAX_SHEETS] = { 0 };
  for (u32 i = tb->page_first[tb->page]; i < tb->page_first[tb->page + 1u]; i++) {
    const k64_tb_line_t *L = &tb->line[i];
    const u8 *s = (const u8 *)tb->text + L->start;
    for (k64__tcur_t q = { s, s + L->len, tb->itext }; q.p < q.e;) {
      u32 t = k64__tok(f, &q);
      if (k64__tok_ctl(t)) continue;
      const k64_glyph_t *gl = &f->glyphs[k64__tok_glyph(f, t)];
      if (gl->w) { tb->tsheet[c++] = gl->sheet; exp[gl->sheet]++; rec++; }
      else tb->tsheet[c++] = 0xFF;
    }
  }
  geom_t g = geom(tb);
  int sdx, sdy;
  u32 srgba, pal[8];
  k64_font_get_shadow(&sdx, &sdy, &srgba);
  for (u32 i = 1; i < 8; i++) pal[i] = k64_font_get_palette(i);

  k64_kgfx_list_t sl;
  k64_kgfx_begin(&sl, tb->sub, K64_ARRAY_LEN(tb->sub));
  k64_textbuf_init(&tb->tbuf, tb->mem, sizeof tb->mem);
  k64_font_target(&sl, &tb->tbuf);
  draw_static(tb, &g);
  k64_font_set_shadow(0, 0, 0);
  if (rec) {
    if (srgba & 0xFF) {                                  // shadow pass: one colour for every slot
      for (u32 i = 1; i < 8; i++) k64_font_set_palette(i, srgba);
      tb->tbuf.open = NULL;
      k64__font_hold(true);
      draw_page_text(tb, &g, sdx, sdy, srgba);
      k64__font_release(f, tb->h_shadow);
      for (u32 i = 1; i < 8; i++) k64_font_set_palette(i, pal[i]);
    }
    tb->tbuf.open = NULL;
    k64__font_hold(true);
    draw_page_text(tb, &g, 0, 0, tb->c.col_text);
    k64__font_release(f, tb->h_glyph);
  }
  k64_font_set_shadow(sdx, sdy, srgba);
  k64_font_target(NULL, NULL);
  k64_kgfx_ret(&sl);
  k64_dcache_writeback(tb->sub, sizeof tb->sub);
  bool ok = true;
  for (u32 sh = 0; sh < f->nsheets; sh++) {
    if (!exp[sh]) continue;
    if (!tb->h_glyph[sh] || tb->h_glyph[sh]->count != exp[sh]) ok = false;
    if ((srgba & 0xFF) && (!tb->h_shadow[sh] || tb->h_shadow[sh]->count != exp[sh])) ok = false;
  }
  tb->cached = ok;
  tb->cnt_n = 0xFFFF;                                    // counts are set by the first draw
}

// Choice list rectangle (panel) and row height.
static void choice_rect(const k64_textbox_t *tb, int *cx, int *cy, int *cw, int *ch, int *row) {
  const k64_textbox_cfg_t *c = &tb->c;
  *row = (int)c->font->line_height + CHOICE_ROW_EXTRA;
  *cw = tb->choice_w + c->skin.cursor.w + 2 * c->pad_x - 2;
  *ch = tb->nchoices * *row + 2 * (c->pad_y > 4 ? c->pad_y - 2 : c->pad_y);
  *cx = c->x + c->w - *cw - 4;
  *cy = c->y - *ch - 3;
  if (*cy < 2) *cy = c->y + c->h + 3;                        // box at the top of the screen: the list goes below it
}

// Records the choice panel and all the choice texts (shadows, then glyphs in the normal colour) into
// the box's own sublist, with col_select in palette slot 1 of every sheet's glyph batch. Called when the
// choices appear (RSP idle). cached = false (drawn the long way) when it does not fit or a label has colour codes.
static void build_choice_cache(k64_textbox_t *tb) {
  tb->ccached = false;
  const k64_textbox_cfg_t *c = &tb->c;
  const k64_textbox_skin_t *sk = &c->skin;
  const k64_font_t *f = c->font;
  for (u32 i = 0; i < K64_FONT_MAX_SHEETS; i++) tb->ch_glyph[i] = NULL;
  if (!tb->nchoices) return;
  for (u32 i = 0; i < tb->nchoices; i++)
    if (str_has_color(f, tb->choice[i], tb->ch_idx)) return;
  int cx, cy, cw, ch, row;
  choice_rect(tb, &cx, &cy, &cw, &ch, &row);
  int sdx, sdy;
  u32 srgba;
  k64_font_get_shadow(&sdx, &sdy, &srgba);
  k64_kgfx_list_t sl;
  k64_kgfx_begin(&sl, tb->csub, K64_ARRAY_LEN(tb->csub));
  k64_textbuf_init(&tb->cbuf, tb->cmem, sizeof tb->cmem);
  k64_font_target(&sl, &tb->cbuf);
  k64_font_set_shadow(0, 0, 0);
  k64_ui_panel9_r(sk->tex, &sk->panel, sk->corner, cx, cy, cw, ch);
  int ry = cy + (ch - tb->nchoices * row) / 2 + CHOICE_ROW_EXTRA / 2;
  int tx = cx + c->pad_x + sk->cursor.w;
  if (srgba & 0xFF) {
    k64__font_hold(true);
    for (u32 i = 0; i < tb->nchoices; i++)
      str_draw(f, tx + sdx, ry + (int)i * row + sdy, srgba, tb->choice[i], tb->ch_idx);
    k64__font_release(f, NULL);
  }
  tb->cbuf.open = NULL;                                    // the glyphs start their own batches
  k64__font_hold(true);
  for (u32 i = 0; i < tb->nchoices; i++) {
    for (u32 sh = 0; sh < f->nsheets; sh++) tb->crow[sh][i] = (u16)k64__font_queued(sh);
    str_draw(f, tx, ry + (int)i * row, c->col_choice, tb->choice[i], tb->ch_idx);
  }
  u32 q[K64_FONT_MAX_SHEETS];
  for (u32 sh = 0; sh < f->nsheets; sh++) tb->crow[sh][tb->nchoices] = (u16)(q[sh] = k64__font_queued(sh));
  k64__font_release(f, tb->ch_glyph);
  bool ok = true;
  for (u32 sh = 0; sh < f->nsheets; sh++) {
    k64_kgfx_sprites_t *h = tb->ch_glyph[sh];
    if (!q[sh]) continue;
    if (!h || h->count != q[sh]) { ok = false; continue; }
    h->pal[1] = c->col_select;
    k64_dcache_writeback(h, sizeof *h);
  }
  k64_font_set_shadow(sdx, sdy, srgba);
  k64_font_target(NULL, NULL);
  k64_kgfx_ret(&sl);
  k64_dcache_writeback(tb->csub, sizeof tb->csub);
  tb->chl = 0;
  tb->ccached = ok;
  choice_hilite(tb);
}

void k64_textbox_draw(k64_textbox_t *tb) {
  if (tb->state == K64_TB_DONE) return;
  const k64_textbox_cfg_t *c = &tb->c;
  const k64_textbox_skin_t *sk = &c->skin;
  const k64_font_t *f = c->font;
  int lh = f->line_height;
  bool choosing = tb->state == K64_TB_CHOICE;
  geom_t g = geom(tb);
  u32 rem = tb->pos >> 4;
  if (rem > tb->page_chars) rem = tb->page_chars;

  // Page: the cached sublist (skin, portrait, speaker, the first `rem` characters of text), or the
  // same drawn directly.
  if (tb->cached) {
    if (rem != tb->cnt_n) {                              // typing advanced: records per sheet of the first rem characters
      u32 from = tb->cnt_n;
      if (from == 0xFFFF || rem < from) { from = 0; for (u32 i = 0; i < K64_FONT_MAX_SHEETS; i++) tb->cnt[i] = 0; }
      for (u32 k = from; k < rem; k++) if (tb->tsheet[k] != 0xFF) tb->cnt[tb->tsheet[k]]++;
      tb->cnt_n = (u16)rem;
      for (u32 sh = 0; sh < f->nsheets; sh++) {
        if (tb->h_shadow[sh]) { tb->h_shadow[sh]->count = tb->cnt[sh]; k64_dcache_writeback(tb->h_shadow[sh], sizeof(k64_kgfx_sprites_t)); }
        if (tb->h_glyph[sh]) { tb->h_glyph[sh]->count = tb->cnt[sh]; k64_dcache_writeback(tb->h_glyph[sh], sizeof(k64_kgfx_sprites_t)); }
      }
    }
    k64_kgfx_call(k64__glyphs_list(), tb->sub);
  } else {
    draw_static(tb, &g);
    u32 left = rem;
    u32 first = tb->page_first[tb->page];
    for (u32 i = first; i < tb->page_first[tb->page + 1u] && left; i++) {
      const k64_tb_line_t *L = &tb->line[i];
      u32 n = left < L->nchars ? left : L->nchars;
      const u8 *s = (const u8 *)tb->text + L->start;
      draw_line(tb, g.tx, g.ty + (int)(i - first) * lh, c->col_text, s, prefix_bytes(tb, L, n), L->color);
      left -= n;
    }
  }

  int row = lh + CHOICE_ROW_EXTRA;
  if (choosing) {
    int cx, cy, cw, ch, row2;
    choice_rect(tb, &cx, &cy, &cw, &ch, &row2);
    int ry = cy + (ch - tb->nchoices * row) / 2 + (row - sk->cursor.h) / 2;
    if (tb->ccached) k64_kgfx_call(k64__glyphs_list(), tb->csub);   // panel + all choice texts
    else k64_ui_panel9_r(sk->tex, &sk->panel, sk->corner, cx, cy, cw, ch);
    k64_ui_icons_r(sk->tex, &sk->cursor, sk->cursor.w, cx + c->pad_x - 2, ry + tb->cursor * row, 0, 1, 1);
    if (!tb->ccached) {
      ry = cy + (ch - tb->nchoices * row) / 2 + CHOICE_ROW_EXTRA / 2;
      for (u32 i = 0; i < tb->nchoices; i++)
        str_draw(f, cx + c->pad_x + sk->cursor.w, ry + (int)i * row, i == tb->cursor ? c->col_select : c->col_choice, tb->choice[i], tb->ch_idx);
    }
  } else if (tb->state == K64_TB_WAIT && (tb->tick >> 4 & 1)) {
    k64_ui_icons_r(sk->tex, &sk->arrow, sk->arrow.w, c->x + c->w - sk->corner - sk->arrow.w - 3,
                   c->y + c->h - sk->corner - sk->arrow.h - 1, 0, 1, 1);
  }
}
