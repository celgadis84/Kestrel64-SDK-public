// Front end of the 1xx showcase demos (see front.h).
#include "front.h"
#include "showcase.h"
#include <k64/rdp.h>
#include <k64/tex.h>
#include <k64/rdpmode.h>
#include <k64/debug.h>

const k64_pad_t fe_none;

static fe_cfg_t cfg;
static int state = FE_TITLE, page, sel, stack[8], sels[8], depth;
static int pause_sel;
static const fe_item_t *pause_x;      // extra choice rows of the pause menu
static int pause_xn;
static const char *card_head, *card_body;
static int card_a, card_b, card_from;
static u32 tick, idle;
static bool opts_open;

#define LINE 20                       // menu row height (16 px font)
#define IDLE_TITLE (60 * 40)          // frames without input in a menu before the title returns

static const fe_page_t *cur(void) { return &cfg.pages[page]; }
static bool item_on(const fe_item_t *it) { return !it->on || it->on(); }
static int item_n(const fe_item_t *it) { return it->count ? it->count() : it->n; }
static const char *item_val(const fe_item_t *it) {
  int v = *it->val;
  return it->name ? it->name(v) : it->opts[v];
}

void fe_init(const fe_cfg_t *c) {
  cfg = *c;
  if (!cfg.w) cfg.w = 320;
  if (!cfg.h) cfg.h = 240;
  k64_font_set_palette(1, cfg.accent);   // "\x02" in a card or label: accent colour, "\x01" back
  state = FE_TITLE;
}

int fe_state(void) { return state; }
void fe_play(void) { state = FE_PLAY; depth = 0; }
void fe_title(void) { state = FE_TITLE; depth = 0; idle = 0; }
void fe_page(int p) {
  page = p; sel = 0; state = FE_MENU; idle = 0;
  while (sel < cur()->n - 1 && !item_on(&cur()->items[sel])) sel++;
}

void fe_card(const char *head, const char *body, int act_a, int act_b) {
  card_head = head; card_body = body; card_a = act_a; card_b = act_b;
  card_from = state == FE_PLAY || state == FE_PAUSE ? FE_TITLE : state;
  state = FE_CARD;
}

static void push(int p) {
  if (depth < 8) { stack[depth] = page; sels[depth] = sel; depth++; }
  fe_page(p);
}

static void step_sel(int d) {
  int n = cur()->n;
  for (int i = 0; i < n; i++) {
    sel = (sel + n + d) % n;
    if (item_on(&cur()->items[sel])) return;
  }
}

static int menu_input(u16 pr) {
  const fe_item_t *it = &cur()->items[sel];
  if (pr & K64_PAD_DOWN) step_sel(1);
  if (pr & K64_PAD_UP) step_sel(-1);
  if (it->opts || it->name) {
    int d = (pr & (K64_PAD_RIGHT | K64_PAD_A)) ? 1 : (pr & K64_PAD_LEFT) ? -1 : 0;
    int n = item_n(it);
    if (d && n > 0) *it->val = (*it->val + n + d) % n;
  } else if (pr & (K64_PAD_A | K64_PAD_START)) {
    if (it->act & 0x1000 && it->act < FE_BACK) { push(it->act & 0xFFF); return FE_NONE; }
    if (it->act == FE_OPTIONS) { sc.menu = true; opts_open = true; return FE_NONE; }
    if (it->act != FE_BACK) return it->act;
    pr = K64_PAD_B;
  }
  if (pr & K64_PAD_B) {
    if (depth) { depth--; page = stack[depth]; sel = sels[depth]; }
    else fe_title();
  }
  return FE_NONE;
}

int fe_update(const k64_pad_t **pad) {
  tick++;
  if (opts_open) {                       // the showcase menu owns the pad until it closes
    if (sc.menu) { *pad = &fe_none; return FE_NONE; }
    opts_open = false;
    *pad = &fe_none;
    return FE_OPTIONS_CLOSED;
  }
  u16 pr = (*pad)->pressed;
  if (sc.menu) { if (state != FE_PLAY) *pad = &fe_none; return FE_NONE; }
  if (state == FE_PLAY) {
    if (!(pr & K64_PAD_START)) return FE_NONE;
    state = FE_PAUSE; pause_sel = 0;
    *pad = &fe_none;
    return FE_NONE;
  }
  *pad = &fe_none;
  idle = pr ? 0 : idle + 1;
  switch (state) {
  case FE_TITLE:
    if (pr & (K64_PAD_START | K64_PAD_A)) { depth = 0; fe_page(0); }
    return FE_NONE;
  case FE_MENU:
    if (idle > IDLE_TITLE) { fe_title(); return FE_NONE; }
    return menu_input(pr);
  case FE_CARD:
    if (pr & (K64_PAD_A | K64_PAD_START)) {
      state = card_from;
      if (card_a == FE_NONE && state == FE_TITLE) fe_title();
      return card_a;
    }
    if (pr & K64_PAD_B) { state = card_from; return card_b; }
    return FE_NONE;
  case FE_PAUSE:
    if (pr & K64_PAD_DOWN) pause_sel = (pause_sel + 1) % (4 + pause_xn);
    if (pr & K64_PAD_UP) pause_sel = (pause_sel + 3 + pause_xn) % (4 + pause_xn);
    if (pause_sel >= 1 && pause_sel <= pause_xn) {   // a choice row: left / right (A = right)
      const fe_item_t *it = &pause_x[pause_sel - 1];
      if (pr & (K64_PAD_RIGHT | K64_PAD_A)) *it->val = (*it->val + 1) % it->n;
      if (pr & K64_PAD_LEFT) *it->val = (*it->val + it->n - 1) % it->n;
      pr &= (u16)~K64_PAD_A;
    }
    if (pr & K64_PAD_B) { state = FE_PLAY; return FE_NONE; }
    if (pr & K64_PAD_START) { state = FE_PLAY; return FE_NONE; }
    if (pr & K64_PAD_A) switch (pause_sel ? pause_sel - pause_xn : 0) {
      case 0: state = FE_PLAY; return FE_NONE;
      case 1: state = FE_PLAY; return FE_RESTART;
      case 2: sc.menu = true; opts_open = true; return FE_NONE;
      default: fe_title(); return FE_QUIT;
    }
    return FE_NONE;
  }
  return FE_NONE;
}

// ---- drawing -------------------------------------------------------------------------------
static void rect(int x0, int y0, int x1, int y1, u32 rgba) {
  k64_rdp_set_prim_color(rgba);
  k64_rdp_fill_rect(x0, y0, x1, y1);
}

static void rects_begin(void) {
  k64_rdp_set_other_modes(K64_OM_1C_XLU);
  k64_rdp_set_combine(K64_CC_PRIM);
}

static int center(const k64_font_t *f, const char *s) { return ((int)cfg.w - k64_font_width(f, s)) / 2; }

static void title_block(int y, bool small) {
  const k64_font_t *f = small ? cfg.body : cfg.big;
  k64_font_set_shadow(2, 2, 0x000000C0);
  k64_font_draw(f, center(f, cfg.title), y, 0xFFFFFFFF, cfg.title);
  if (!small && cfg.tag) {
    k64_font_set_shadow(1, 1, 0x000000C0);
    k64_font_draw(cfg.body, center(cfg.body, cfg.tag), y + f->line_height + 6, cfg.accent, cfg.tag);
  }
  k64_font_set_shadow(0, 0, 0);
}

static void draw_title(void) {
  int W = (int)cfg.w, H = (int)cfg.h;
  int th = cfg.big->line_height, y = 34;
  rects_begin();
  rect(0, y - 10, W, y + th + cfg.body->line_height + 14, 0x00000090);   // band behind the name
  rect(0, y + th + 2, W, y + th + 3, cfg.accent);
  rect(0, H - 22, W, H, 0x000000A0);
  if ((tick >> 5) & 1) rect(W / 2 - 64, H - 62, W / 2 + 64, H - 40, 0x00000080);
  k64_rmode_forget();
  title_block(y, false);
  if ((tick >> 5) & 1) {
    k64_font_set_shadow(1, 1, 0x000000C0);
    k64_font_draw(cfg.body, center(cfg.body, "PRESS START"), H - 60, 0xFFFFFFFF, "PRESS START");
    k64_font_set_shadow(0, 0, 0);
  }
  const char *foot = cfg.footer ? cfg.footer : "(C) 2026 KESTREL64 SDK  -  DEMO BUILD";
  int n = 0;
  while (foot[n]) n++;
  k64_text_printf(((int)cfg.w - 8 * n) / 2, H - 15, 0xA0A8B8FF, "%s", foot);
}

static void draw_menu(void) {
  int W = (int)cfg.w, H = (int)cfg.h;
  const fe_page_t *pg = cur();
  int row = LINE, x0 = 20, x1 = W - 20, y = 50;
  if (y + 34 + pg->n * row > H - 34) row = 17;                 // tall page: tighter rows
  int ph = 26 + pg->n * row + 8;
  bool band = y + ph <= H - 34;                                // the title band if it fits
  if (!band) y = H - 34 - ph < 6 ? 6 : H - 34 - ph;
  rects_begin();
  rect(0, 0, W, H, 0x00000060);                                // dim the game a little
  if (band) rect(0, 6, W, 40, 0x000000A0);
  rect(x0 + 3, y + 3, x1 + 3, y + ph + 3, 0x00000080);
  rect(x0, y, x1, y + ph, 0x0A0E16D8);
  rect(x0, y, x1, y + 22, 0x18202EF0);
  rect(x0, y + 22, x1, y + 23, cfg.accent);
  int ys = y + 28 + sel * row;
  rect(x0 + 4, ys - 2, x1 - 4, ys + row - 3, (cfg.accent & 0xFFFFFF00) | 0x70);
  rect(x0 + 4, ys - 2, x0 + 7, ys + row - 3, cfg.accent);
  rect(0, H - 30, W, H - 8, 0x000000A0);
  k64_rmode_forget();
  if (band) title_block(10, true);
  k64_font_set_shadow(1, 1, 0x00000080);
  k64_font_draw(cfg.body, x0 + 10, y + 3, cfg.accent, pg->title);
  int yy = y + 28;
  for (int i = 0; i < pg->n; i++, yy += row) {
    const fe_item_t *it = &pg->items[i];
    bool on = item_on(it);
    u32 c = !on ? 0x707680FF : i == sel ? 0xFFFFFFFF : 0xC8CCD4FF;
    k64_font_draw(cfg.body, x0 + 14, yy, c, it->label);
    if (it->opts || it->name) {
      char buf[48];
      k64_snprintf(buf,sizeof buf, i == sel && on ? "<  %s  >" : "%s", item_val(it));
      k64_font_draw(cfg.body, x1 - 12 - k64_font_width(cfg.body, buf), yy, on ? (i == sel ? 0xFFFFFFFF : cfg.accent) : c, buf);
    } else if (it->act & 0x1000 && it->act < FE_BACK)
      k64_font_draw(cfg.body, x1 - 22, yy, c, ">");
  }
  k64_font_set_shadow(0, 0, 0);
  const char *help = pg->items[sel].help;
  if (help) k64_text_printf(x0, H - 23, 0xE0E4ECFF, "%s", help);
  else k64_text_printf(x0, H - 23, 0x9098A8FF, "A select   B back   L options");
}

static void draw_card(void) {
  int W = (int)cfg.w, H = (int)cfg.h;
  int x0 = 24, x1 = W - 24, w = x1 - x0 - 24;
  int bh = card_body ? k64_font_box(cfg.body, 0, 0, w, K64_ALIGN_LEFT, 0, card_body, false) : 0;
  int ph = 34 + bh + 26, y0 = (H - ph) / 2;
  bool band = y0 >= 44;                                        // the title band if it fits
  if (!band && y0 < 6) y0 = 6;
  rects_begin();
  rect(0, 0, W, H, 0x00000080);
  if (band) rect(0, 6, W, 40, 0x000000A0);
  rect(x0 + 3, y0 + 3, x1 + 3, y0 + ph + 3, 0x00000080);
  rect(x0, y0, x1, y0 + ph, 0x0A0E16E8);
  rect(x0, y0, x1, y0 + 26, 0x18202EF0);
  rect(x0, y0 + 26, x1, y0 + 27, cfg.accent);
  k64_rmode_forget();
  if (band) title_block(10, true);
  k64_font_set_shadow(1, 1, 0x00000080);
  k64_font_draw(cfg.body, x0 + 12, y0 + 5, cfg.accent, card_head);
  if (card_body) k64_font_box(cfg.body, x0 + 12, y0 + 34, w, K64_ALIGN_LEFT, 0xE8ECF2FF, card_body, true);
  k64_font_set_shadow(0, 0, 0);
  k64_text_printf(x0 + 12, y0 + ph - 16, 0x90FF90FF, card_b == FE_NONE && card_a != FE_NONE ? "A CONTINUE   B BACK" : "A CONTINUE");
}

static void draw_pause(void) {
  static const char *const items[4] = { "RESUME", "RESTART", "OPTIONS", "QUIT TO TITLE" };
  int W = (int)cfg.w, H = (int)cfg.h, rows = 4 + pause_xn;
  int pw = pause_xn ? 230 : 160, ph = 30 + rows * LINE + 6, x0 = (W - pw) / 2, y0 = (H - ph) / 2;
  rects_begin();
  rect(0, 0, W, H, pause_xn ? 0x00000030 : 0x00000090);   // choice rows: keep the scene visible
  rect(x0 + 3, y0 + 3, x0 + pw + 3, y0 + ph + 3, 0x00000080);
  rect(x0, y0, x0 + pw, y0 + ph, pause_xn ? 0x0A0E16C0 : 0x0A0E16E8);
  rect(x0, y0 + 24, x0 + pw, y0 + 25, cfg.accent);
  int ys = y0 + 30 + pause_sel * LINE;
  rect(x0 + 4, ys, x0 + pw - 4, ys + LINE - 1, (cfg.accent & 0xFFFFFF00) | 0x70);
  k64_rmode_forget();
  k64_font_set_shadow(1, 1, 0x00000080);
  k64_font_draw(cfg.body, x0 + (pw - k64_font_width(cfg.body, "PAUSED")) / 2, y0 + 4, cfg.accent, "PAUSED");
  for (int i = 0; i < rows; i++) {
    u32 col = i == pause_sel ? 0xFFFFFFFF : 0xC8CCD4FF;
    int y = y0 + 30 + i * LINE;
    if (i >= 1 && i <= pause_xn) {
      const fe_item_t *it = &pause_x[i - 1];
      const char *v = it->opts[*it->val];
      k64_font_draw(cfg.body, x0 + 12, y, col, it->label);
      k64_font_draw(cfg.body, x0 + pw - 12 - k64_font_width(cfg.body, v), y, i == pause_sel ? cfg.accent : col, v);
    } else {
      const char *s = items[i ? i - pause_xn : 0];
      k64_font_draw(cfg.body, x0 + (pw - k64_font_width(cfg.body, s)) / 2, y, col, s);
    }
  }
  k64_font_set_shadow(0, 0, 0);
}

void fe_pause_extra(const fe_item_t *items, int n) {
  pause_x = n > 0 ? items : 0;
  pause_xn = pause_x ? n : 0;
  pause_sel = 0;
}

void fe_draw(void) {
  if (sc.menu) return;                    // the showcase menu is on top
  switch (state) {
  case FE_TITLE: draw_title(); break;
  case FE_MENU: draw_menu(); sc.panel = true; break;
  case FE_CARD: draw_card(); sc.panel = true; break;
  case FE_PAUSE: draw_pause(); sc.panel = true; break;
  default: break;
  }
}
