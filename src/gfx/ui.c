// kestrel64-sdk — menus and HUD helpers: see k64/ui.h.
#include <k64/k64.h>
#include <k64/rdpmode.h>
#include <k64/ui.h>
#include <k64/fmath.h>
#include "glyphs.h"

void k64_ui_begin(void) {
  k64_rdp_forget();
  k64_rmode_forget();
  k64_tex_tmem_forget();
}

u16 k64_ui_repeat(k64_ui_repeat_t *r, const k64_pad_t *pad, u16 mask) {
  u16 fire = pad->pressed & mask;
  if (fire) {
    r->button = fire & (u16)-fire;
    r->timer = r->delay;
    return fire;
  }
  if (!r->button || !(pad->held & r->button)) {
    r->button = 0;
    return 0;
  }
  if (r->timer > 1) {
    r->timer--;
    return 0;
  }
  r->timer = r->rate;
  return r->button;
}

void k64_ui_menu_init(k64_ui_menu_t *m, const k64_ui_item_t *items, u32 count, u32 visible) {
  *m = (k64_ui_menu_t){ .items = items, .count = (u16)count, .visible = (u16)(visible && visible < count ? visible : count),
                        .changed = -1, .col_text = 0xE8E8F0FF, .col_value = 0xFFD860FF, .col_cursor = 0x3868C0C0,
                        .col_panel = 0x101828D0, .col_border = 0x90A8D0FF };
  k64_ui_repeat_init(&m->rep);
}

static void edit(k64_ui_menu_t *m, u32 i, int dir) {
  const k64_ui_item_t *it = &m->items[i];
  int v = *it->value;
  switch (it->kind) {
    case K64_UI_TOGGLE: v = !v; break;
    case K64_UI_CHOICE: v = (v + dir + it->max) % it->max; break;
    case K64_UI_INT:
      v += dir * it->step;
      if (v < it->min) v = it->min;
      if (v > it->max) v = it->max;
      break;
    default: return;
  }
  if (v != *it->value) {
    *it->value = v;
    m->changed = (s16)i;
  }
}

int k64_ui_menu_update(k64_ui_menu_t *m, const k64_pad_t *pad) {
  k64_pad_t p = *pad;
  u16 s = (pad->y > 40 ? K64_PAD_UP : 0) | (pad->y < -40 ? K64_PAD_DOWN : 0) |
          (pad->x < -40 ? K64_PAD_LEFT : 0) | (pad->x > 40 ? K64_PAD_RIGHT : 0);
  p.held |= s;
  p.pressed |= s & ~m->stick;
  m->stick = s;
  m->changed = -1;
  if (!m->count) return K64_UI_NONE;
  u16 fire = k64_ui_repeat(&m->rep, &p, K64_PAD_UP | K64_PAD_DOWN | K64_PAD_LEFT | K64_PAD_RIGHT);
  if (fire & K64_PAD_UP) m->cursor = (u16)((m->cursor + m->count - 1) % m->count);
  if (fire & K64_PAD_DOWN) m->cursor = (u16)((m->cursor + 1) % m->count);
  if (m->cursor < m->top) m->top = m->cursor;
  if (m->cursor >= m->top + m->visible) m->top = (u16)(m->cursor - m->visible + 1);
  if (fire & K64_PAD_LEFT) edit(m, m->cursor, -1);
  if (fire & K64_PAD_RIGHT) edit(m, m->cursor, 1);
  if (pad->pressed & K64_PAD_B) return K64_UI_BACK;
  if (pad->pressed & K64_PAD_A) {
    if (m->items[m->cursor].kind == K64_UI_ACTION) return m->cursor;
    edit(m, m->cursor, 1);
  }
  return K64_UI_NONE;
}

enum { PAD = 6, ROW_EXTRA = 3 };

int k64_ui_menu_height(const k64_ui_menu_t *m, const k64_font_t *f) {
  return m->visible * (f->line_height + ROW_EXTRA) + 2 * PAD;
}

void k64_ui_menu_draw(const k64_ui_menu_t *m, const k64_font_t *f, int x, int y, int w) {
  int row = f->line_height + ROW_EXTRA;
  k64_ui_panel(x, y, w, k64_ui_menu_height(m, f), m->col_panel, m->col_border);
  for (u32 i = 0; i < m->visible; i++) {
    u32 id = m->top + i;
    const k64_ui_item_t *it = &m->items[id];
    int ry = y + PAD + (int)i * row;
    if (id == m->cursor) k64_ui_rect(x + 3, ry - 1, w - 6, row, m->col_cursor);
    k64_font_draw(f, x + PAD + 2, ry, m->col_text, it->label);
    char num[16];
    const char *val = 0;
    switch (it->kind) {
      case K64_UI_TOGGLE: val = *it->value ? "On" : "Off"; break;
      case K64_UI_CHOICE: val = it->choices[*it->value]; break;
      case K64_UI_INT: k64_snprintf(num, sizeof num, "%d", *it->value); val = num; break;
      default: break;
    }
    if (val) k64_font_draw(f, x + w - PAD - 2 - k64_font_width(f, val), ry, m->col_value, val);
  }
  // Scroll marks when rows are hidden.
  if (m->top) k64_ui_rect(x + w / 2 - 6, y + 2, 12, 2, m->col_value);
  if (m->top + m->visible < m->count) k64_ui_rect(x + w / 2 - 6, y + k64_ui_menu_height(m, f) - 4, 12, 2, m->col_value);
}

void k64_ui_rect(int x, int y, int w, int h, u32 rgba) {
  int x1 = x + w, y1 = y + h;
  if (x < 0) x = 0;
  if (y < 0) y = 0;
  if (x1 <= x || y1 <= y) return;
  if (k64__glyphs_active()) {          // k64_font_target: a flat SPRITES batch in the list (RSP)
    k64__glyphs_open(NULL, K64_OM_1C_XLU, K64_CC_PRIM, 0);
    for (int ry = y; ry < y1; ry += 255)
      for (int rx = x; rx < x1; rx += 255)   // a record is at most 255 x 255
        k64__glyphs_add(rx, ry, (u32)(x1 - rx < 255 ? x1 - rx : 255), (u32)(y1 - ry < 255 ? y1 - ry : 255), 0, 0, rgba);
    return;
  }
  k64_rdp_set_other_modes(K64_OM_1C_XLU);
  k64_rdp_set_combine(K64_CC_PRIM);
  k64_rdp_set_prim_color(rgba);
  k64_rdp_fill_rect(x, y, x1, y1);
}

void k64_ui_panel(int x, int y, int w, int h, u32 fill, u32 border) {
  k64_ui_rect(x, y, w, h, fill);
  if (!(border & 0xFF)) return;
  k64_ui_rect(x, y, w, 1, border);
  k64_ui_rect(x, y + h - 1, w, 1, border);
  k64_ui_rect(x, y + 1, 1, h - 2, border);
  k64_ui_rect(x + w - 1, y + 1, 1, h - 2, border);
}

static void part(const k64_tex_t *t, int sx, int sy, int sw, int sh, int x, int y, int w, int h) {
  if (w <= 0 || h <= 0) return;
  k64_blit_t b = k64_blit_init((float)x, (float)y);
  b.rx = (s16)sx; b.ry = (s16)sy; b.rw = (s16)sw; b.rh = (s16)sh;
  b.sx = (float)w / (float)sw;
  b.sy = (float)h / (float)sh;
  k64_2d_blit(t, &b);
}

// Textured records (k64_font_target): the sprite batch scale is uniform, so a stretched part is
// tiled at 1:1 instead (the source part repeated over the destination, the last copy cut).
// Consecutive widgets of one texture join the open batch (k64__glyphs_open keeps it), so a skin
// atlas drawn through the *_r variants costs one texture load for all its widgets.
#define UI_TEX_CC K64_CC_TEX_PRIM
static void rec_open(const k64_tex_t *t) { k64__glyphs_open(t, K64_OM_1C_XLU | k64_tex_tlut_mode(t), UI_TEX_CC, 0); }

static void rec_tile(int sx, int sy, int sw, int sh, int x, int y, int w, int h) {
  if (sw <= 0 || sh <= 0 || w <= 0 || h <= 0) return;
  if (sw > 255) sw = 255;
  if (sh > 255) sh = 255;
  for (int ry = 0; ry < h; ry += sh)
    for (int rx = 0; rx < w; rx += sw)
      k64__glyphs_add(x + rx, y + ry, (u32)(w - rx < sw ? w - rx : sw), (u32)(h - ry < sh ? h - ry : sh),
                      (u32)sx, (u32)sy, 0xFFFFFFFF);
}

void k64_ui_panel9_r(const k64_tex_t *t, const k64_texrect_t *r, int c, int x, int y, int w, int h) {
  int ox = r->x, oy = r->y, tw = r->w, th = r->h, mw = tw - 2 * c, mh = th - 2 * c, dw = w - 2 * c, dh = h - 2 * c;
  if (k64__glyphs_active()) {
    rec_open(t);
    rec_tile(ox, oy, c, c, x, y, c, c);
    rec_tile(ox + c, oy, mw, c, x + c, y, dw, c);
    rec_tile(ox + tw - c, oy, c, c, x + w - c, y, c, c);
    rec_tile(ox, oy + c, c, mh, x, y + c, c, dh);
    rec_tile(ox + c, oy + c, mw, mh, x + c, y + c, dw, dh);
    rec_tile(ox + tw - c, oy + c, c, mh, x + w - c, y + c, c, dh);
    rec_tile(ox, oy + th - c, c, c, x, y + h - c, c, c);
    rec_tile(ox + c, oy + th - c, mw, c, x + c, y + h - c, dw, c);
    rec_tile(ox + tw - c, oy + th - c, c, c, x + w - c, y + h - c, c, c);
    return;
  }
  part(t, ox, oy, c, c, x, y, c, c);
  part(t, ox + c, oy, mw, c, x + c, y, dw, c);
  part(t, ox + tw - c, oy, c, c, x + w - c, y, c, c);
  part(t, ox, oy + c, c, mh, x, y + c, c, dh);
  part(t, ox + c, oy + c, mw, mh, x + c, y + c, dw, dh);
  part(t, ox + tw - c, oy + c, c, mh, x + w - c, y + c, c, dh);
  part(t, ox, oy + th - c, c, c, x, y + h - c, c, c);
  part(t, ox + c, oy + th - c, mw, c, x + c, y + h - c, dw, c);
  part(t, ox + tw - c, oy + th - c, c, c, x + w - c, y + h - c, c, c);
}

void k64_ui_panel9(const k64_tex_t *t, int c, int x, int y, int w, int h) {
  k64_texrect_t r = { 0, 0, (s16)t->width, (s16)t->height };
  k64_ui_panel9_r(t, &r, c, x, y, w, h);
}

// One band of a bar texture region (rows by..by+bh, columns ox..ox+tw) over `len` pixels from x:
// caps at both ends, the middle tiled. Recorded only.
static void band_rec(int ox, int tw, int by, int bh, int cap, int x, int y, int len) {
  if (len <= 0) return;
  if (len < 2 * cap) cap = len / 2;
  rec_tile(ox, by, cap, bh, x, y, cap, bh);
  rec_tile(ox + cap, by, tw - 2 * cap, bh, x + cap, y, len - 2 * cap, bh);
  rec_tile(ox + tw - cap, by, cap, bh, x + len - cap, y, cap, bh);
}

static void band_blit(const k64_tex_t *t, int ox, int tw, int by, int bh, int x, int y, int len) {
  if (len > 0) part(t, ox, by, tw, bh, x, y, len, bh);
}

void k64_ui_bar_tex_r(const k64_tex_t *t, const k64_texrect_t *r, int x, int y, int w, int h, int value, int max) {
  if (value < 0) value = 0;
  if (value > max) value = max;
  int ox = r->x, oy = r->y, tw = r->w, bh = r->h / 2, fill = max > 0 ? w * value / max : 0;
  if (h > bh) h = bh;
  int cap = h / 2;
  if (cap * 2 + 1 > tw) cap = 0;
  if (k64__glyphs_active()) {
    rec_open(t);
    // track beyond the fill, then the fill with its caps (rows cut to h)
    if (fill < w) {
      band_rec(ox, tw, oy + bh, h, cap, x, y, w);   // whole track first; the fill covers its start
    }
    band_rec(ox, tw, oy, h, cap, x, y, fill);
    return;
  }
  band_blit(t, ox, tw, oy + bh, h, x, y, w);
  band_blit(t, ox, tw, oy, h, x, y, fill);
}

void k64_ui_bar_tex(const k64_tex_t *t, int x, int y, int w, int h, int value, int max) {
  k64_texrect_t r = { 0, 0, (s16)t->width, (s16)t->height };
  k64_ui_bar_tex_r(t, &r, x, y, w, h, value, max);
}

void k64_ui_icons_r(const k64_tex_t *t, const k64_texrect_t *r, int fw, int x, int y, int gap, u32 n, u32 max) {
  int th = r->h;
  bool rec = k64__glyphs_active();
  if (rec) rec_open(t);
  for (u32 i = 0; i < max; i++) {
    int sx = r->x + (i < n ? 0 : fw), ix = x + (int)i * (fw + gap);
    if (rec) k64__glyphs_add(ix, y, (u32)fw, (u32)th, (u32)sx, (u32)r->y, 0xFFFFFFFF);
    else part(t, sx, r->y, fw, th, ix, y, fw, th);
  }
}

void k64_ui_icons(const k64_tex_t *t, int fw, int x, int y, int gap, u32 n, u32 max) {
  k64_texrect_t r = { 0, 0, (s16)t->width, (s16)t->height };
  k64_ui_icons_r(t, &r, fw, x, y, gap, n, max);
}

void k64_ui_bar(int x, int y, int w, int h, int value, int max, u32 rgba, u32 track) {
  if (value < 0) value = 0;
  if (value > max) value = max;
  int fill = max > 0 ? w * value / max : 0;
  if (fill < w) k64_ui_rect(x + fill, y, w - fill, h, track);
  k64_ui_rect(x, y, fill, h, rgba);
}

static void sprite_rot(const k64_tex_t *t, const k64_texrect_t *r, int px, int py, float x, float y, float sx, float sy,
                       float angle, u32 rgba);

void k64_ui_needle(const k64_tex_t *t, k64_blit_t *b, float value, float max, float angle0, float angle1) {
  float f = max > 0 ? value / max : 0;
  if (f < 0) f = 0;
  if (f > 1) f = 1;
  b->angle = angle0 + (angle1 - angle0) * f;
  if (k64__glyphs_active()) {          // recorded: a rotated record turned by the RSP, not the CPU's RDP path
    k64_texrect_t r = { b->rx, b->ry, b->rw ? b->rw : (s16)t->width, b->rh ? b->rh : (s16)t->height };
    sprite_rot(t, &r, (int)b->ox, (int)b->oy, b->x, b->y, b->sx, b->sy, b->angle, 0xFFFFFFFF);
    return;
  }
  k64_2d_blit(t, b);
}

void k64_ui_number(const k64_font_t *f, int right_x, int y, u32 rgba, int value) {
  char s[16];
  k64_snprintf(s, sizeof s, "%d", value);
  k64_font_draw(f, right_x - k64_font_width(f, s), y, rgba, s);
}

// ---- time text, digit counters, rotated dials (see k64/ui.h) -----------------------------------------
u32 k64_ui_time_fmt(char *out, u32 cap, u32 ms, int fmt) {
  char tmp[16];
  u32 n = 0;
  u32 sec = ms / 1000, sub = ms % 1000;
  if (fmt == K64_UI_TIME_SS_MMM) {
    if (sec > 99) { sec = 99; sub = 999; }
    tmp[n++] = (char)('0' + sec / 10); tmp[n++] = (char)('0' + sec % 10); tmp[n++] = '.';
    tmp[n++] = (char)('0' + sub / 100); tmp[n++] = (char)('0' + sub / 10 % 10); tmp[n++] = (char)('0' + sub % 10);
  } else {
    u32 min = sec / 60;
    sec %= 60;
    if (min > 99) { min = 99; sec = 59; sub = 999; }
    if (min >= 10) tmp[n++] = (char)('0' + min / 10);
    tmp[n++] = (char)('0' + min % 10);
    tmp[n++] = ':';
    tmp[n++] = (char)('0' + sec / 10); tmp[n++] = (char)('0' + sec % 10);
    if (fmt == K64_UI_TIME_MSS_CC) {
      tmp[n++] = '.'; tmp[n++] = (char)('0' + sub / 100); tmp[n++] = (char)('0' + sub / 10 % 10);
    }
  }
  if (!cap) return 0;
  if (n > cap - 1) n = cap - 1;
  for (u32 i = 0; i < n; i++) out[i] = tmp[i];
  out[n] = 0;
  return n;
}

int k64_ui_digits_frame(const k64_ui_digits_t *d, char ch) {
  if (ch >= '0' && ch <= '9') return d->r.x + (ch - '0') * d->dw;
  if (ch == ':') return d->r.x + 10 * d->dw;
  if (ch == '.') return d->r.x + 10 * d->dw + d->sw;
  if (ch == '-') return d->r.x + 10 * d->dw + 2 * d->sw;
  if (ch == '/') return d->r.x + 10 * d->dw + 3 * d->sw;
  return -1;
}

static int digit_adv(const k64_ui_digits_t *d, char ch) { return ch == ':' || ch == '.' || ch == '-' || ch == '/' ? d->sw : d->dw; }

int k64_ui_digits_width(const k64_ui_digits_t *d, const char *s) {
  int w = 0;
  for (; *s; s++) w += digit_adv(d, *s);
  return w;
}

// One frame (or the part of it from row `r0` for `rh` rows) at (x, y).
static void digit_put(const k64_ui_digits_t *d, int sx, int fw, int r0, int rh, int x, int y, u32 rgba) {
  if (rh <= 0) return;
  if (k64__glyphs_active()) k64__glyphs_add(x, y, (u32)fw, (u32)rh, (u32)sx, (u32)(d->r.y + r0), rgba);
  else part(d->tex, sx, d->r.y + r0, fw, rh, x, y, fw, rh);
}

int k64_ui_digits(const k64_ui_digits_t *d, int x, int y, u32 rgba, const char *s) {
  if (k64__glyphs_active()) rec_open(d->tex);
  for (; *s; s++) {
    int sx = k64_ui_digits_frame(d, *s), adv = digit_adv(d, *s);
    if (sx >= 0) digit_put(d, sx, adv, 0, d->r.h, x, y, rgba);
    x += adv;
  }
  return x;
}

void k64_ui_counter(const k64_ui_digits_t *d, int right_x, int y, u32 rgba, int value, int digits, u32 flags, int roll) {
  if (digits < 1) return;
  if (digits > 10) digits = 10;
  u32 max = 1;
  for (int i = 0; i < digits; i++) max *= 10;
  u32 v = value < 0 ? 0 : (u32)value;
  if (v >= max) v = max - 1;
  if (roll < 0) roll = 0;
  if (roll > 255) roll = 255;
  if (k64__glyphs_active()) rec_open(d->tex);
  int h = d->r.h, off = roll * h / 256;     // rows the rolling digits have scrolled up
  bool carry = true;                        // every digit to the right is a 9 (it rolls too)
  u32 p = 1;
  for (int i = 0; i < digits; i++, p *= 10) {
    u32 dg = v / p % 10;
    int x = right_x - (i + 1) * d->dw;
    bool lead = !(flags & K64_UI_ZEROS) && i > 0 && v < p;     // blank, not a zero
    if (lead) { carry = false; continue; }
    if (roll && carry && off > 0) {
      u32 nx = (dg + 1) % 10;
      digit_put(d, d->r.x + (int)dg * d->dw, d->dw, off, h - off, x, y, rgba);                     // leaves upwards
      digit_put(d, d->r.x + (int)nx * d->dw, d->dw, 0, off, x, y + h - off, rgba);                 // enters from below
    } else {
      digit_put(d, d->r.x + (int)dg * d->dw, d->dw, 0, h, x, y, rgba);
    }
    if (dg != 9) carry = false;
  }
}

void k64_ui_timer(const k64_ui_digits_t *d, int x, int y, u32 rgba, u32 ms, int fmt) {
  char s[16];
  k64_ui_time_fmt(s, sizeof s, ms, fmt);
  k64_ui_digits(d, x, y, rgba, s);
}

#define ROT_OM(t) (K64_OM_1C_XLU | K64_OM_SAMPLE_BILINEAR | k64_tex_tlut_mode(t))

static void sprite_rot(const k64_tex_t *t, const k64_texrect_t *r, int px, int py, float x, float y, float sx, float sy,
                       float angle, u32 rgba) {
  if (k64__glyphs_active()) {
    k64__glyphs_open_rot(t, ROT_OM(t), UI_TEX_CC, 0);
    // the records turn the quad around its centre: move the centre so the pivot lands on (x, y)
    float c = k64_cosf(angle), s = k64_sinf(angle);
    float dx = ((float)r->w * 0.5f - (float)px) * sx, dy = ((float)r->h * 0.5f - (float)py) * sy;
    k64__glyphs_add_rot(x + c * dx - s * dy, y + s * dx + c * dy, sx, sy, angle, (u32)r->x, (u32)r->y, (u32)r->w, (u32)r->h, rgba);
    return;
  }
  k64_blit_t b = k64_blit_init(x, y);       // CPU fallback (not tinted)
  b.rx = r->x; b.ry = r->y; b.rw = r->w; b.rh = r->h;
  b.ox = (float)px; b.oy = (float)py; b.sx = sx; b.sy = sy; b.angle = angle; b.flags = K64_BLIT_FILTER;
  k64_2d_blit(t, &b);
}

void k64_ui_sprite_rot_r(const k64_tex_t *t, const k64_texrect_t *r, int px, int py, float x, float y,
                         float sx, float sy, float angle, u32 rgba) {
  sprite_rot(t, r, px, py, x, y, sx, sy, angle, rgba);
}

void k64_ui_gauge(const k64_ui_gauge_t *g, int cx, int cy, float value, float max) {
  float f = max > 0 ? value / max : 0;
  if (f < 0) f = 0;
  if (f > 1) f = 1;
  float ang = g->angle0 + (g->angle1 - g->angle0) * f, sc = g->scale;
  sprite_rot(g->tex, &g->dial, g->dial.w / 2, g->dial.h / 2, (float)cx, (float)cy, sc, sc, 0.f, 0xFFFFFFFF);
  sprite_rot(g->tex, &g->needle, g->npx, g->npy, (float)cx, (float)cy, sc, sc, ang, 0xFFFFFFFF);
  if (g->hub.w) sprite_rot(g->tex, &g->hub, g->hub.w / 2, g->hub.h / 2, (float)cx, (float)cy, sc, sc, 0.f, 0xFFFFFFFF);
}

void k64_ui_seg_arc_r(const k64_tex_t *t, const k64_texrect_t *r, int fw, float cx, float cy, float radius,
                      float a0, float a1, u32 n, u32 lit, u32 rgba_on, u32 rgba_off) {
  for (u32 i = 0; i < n; i++) {
    float a = n > 1 ? a0 + (a1 - a0) * (float)i / (float)(n - 1) : a0;
    k64_texrect_t fr = { (s16)(r->x + (i < lit ? 0 : fw)), r->y, (s16)fw, r->h };
    // pivot at the segment's centre: the centre sits on the circle
    sprite_rot(t, &fr, fw / 2, r->h / 2, cx + k64_sinf(a) * radius, cy - k64_cosf(a) * radius, 1.f, 1.f, a, i < lit ? rgba_on : rgba_off);
  }
}
