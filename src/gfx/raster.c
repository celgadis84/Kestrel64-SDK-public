// kestrel64-sdk — raster effects (k64/raster.h): line / column scroll, line select, palette
// split, windows and gradients as k2d blit-list records; the RSP writes the RDP commands.
#include <k64/raster.h>
#include <k64/rdp.h>
#include <k64/rdpmode.h>
#include <k64/fmath.h>
#include <k64/cpu.h>
#include <k64/vi.h>
#include <k64/debug.h>

#define TMEM_TLUT 0x100   // TMEM word address of the TLUT (k2d loads it on tile 6)
#define TILE_TLUT 6
#define M_COPY 0          // job.modes index: kind 1 COPY, 2 1-cycle texture, 3 FILL, 4 1-cycle rect
#define M_XLU  1
#define M_FILL 2
#define M_RECT 3

static void put64(u32 *w, u64 v) { w[0] = (u32)(v >> 32); w[1] = (u32)v; }
static inline int imod(int a, int m) { a %= m; return a < 0 ? a + m : a; }

void k64_raster_view(k64_raster_t *r, int x0, int y0, int x1, int y1) {
  if (r->n) k64_raster_flush(r);
  r->job.view[0] = (s16)x0; r->job.view[1] = (s16)y0;
  r->job.view[2] = (s16)x1; r->job.view[3] = (s16)y1;
}

void k64_raster_init(k64_raster_t *r, k64_k2d_blit_t *rec, u32 cap, u64 *list, u32 words,
                     int x0, int y0, int x1, int y1) {
  K64_ASSERT(((u32)rec & 15) == 0 && ((u32)list & 15) == 0 && cap >= 8 && words >= 64);
  *r = (k64_raster_t){ 0 };
  r->rec = rec; r->cap = cap;
  r->list = r->lp = list; r->lend = list + words;
  r->prim = 0xFFFFFFFFu;
  k64_dcache_writeback_invalidate(list, words * 8);
  k64_k2d_blitjob_t *j = &r->job;
  for (u32 m = 0; m < 4; m++)
    for (u32 k = 0; k < 4; k++) j->modes[m][k] = 0;
  put64(&j->modes[M_COPY][0], k64_rdpc_other_modes(K64_OM_BASE | K64_OM_COPY_ALPHA | K64_OM_TLUT));
  put64(&j->modes[M_XLU][0], k64_rdpc_other_modes(K64_OM_1C_XLU | K64_OM_TLUT));
  put64(&j->modes[M_XLU][2], k64_rdpc_combine(K64_CC_1CYC(CC_ZERO, CC_ZERO, CC_C_ZERO, CC_TEX0,
                                                          CA_TEX0, CA_ZERO, CA_PRIM, CA_ZERO)));
  put64(&j->modes[M_FILL][0], k64_rdpc_other_modes(K64_OM_FILL));
  put64(&j->modes[M_RECT][0], k64_rdpc_other_modes(K64_OM_1C_XLU));
  put64(&j->modes[M_RECT][2], k64_rdpc_combine(K64_CC_PRIM));
  j->org[0] = j->org[1] = 0;
  k64_raster_view(r, x0, y0, x1, y1);
}

void k64_raster_begin(k64_raster_t *r) {
  r->n = 0;
  r->lp = r->list;
  r->over = false;
  r->flushes = 0;
}

// Mitad 1 del flush: lanza el job k2d en el RSP y vuelve sin esperar (la CPU puede trabajar).
static u64 *raster_dst;
static bool raster_kicked;

void k64_raster_flush_kick(k64_raster_t *r) {
  if (!r->n) return;
  // Preamble (CPU, a few words): TLUT tile, prim colour (translucency), copy-mode alpha threshold.
  u64 *p = r->lp;
  p += ((u32)p >> 3) & 1;                       // 16-aligned
  if (p + 8 + 64 > r->lend) { r->over = true; r->n = 0; return; }
  p[0] = k64_rdpc_sync_pipe();
  p[1] = k64_rdpc_sync_tile();
  p[2] = k64_rdpc_set_tile(0, 0, 0, TMEM_TLUT, TILE_TLUT, 0, 0, 0, 0, 0, 0, 0, 0, 0);
  p[3] = k64_rdpc_prim_color(r->prim, 0, 0);
  p[4] = k64_rdpc_blend_color(0x00000001);
  p[5] = k64_rdpc_sync_pipe();
  k64_dcache_writeback_invalidate(p, 48);
  k64_rdp_exec(p, 6);
  u64 *dst = p + 6;
  dst += ((u32)dst >> 3) & 1;
  k64_k2d_blitjob_t *j = &r->job;
  j->dst = K64_PHYS(dst);
  j->dend = K64_PHYS(r->lend);
  j->state[0] = 0;
  j->state[1] = j->state[2] = j->state[3] = ~0u;
  k64_k2d_blits(j, r->rec, r->n);
  raster_dst = dst;
  raster_kicked = true;
}

// Mitad 2: espera al RSP, manda la lista expandida al RDP y deja el estado como el flush normal.
void k64_raster_flush_finish(k64_raster_t *r) {
  if (!raster_kicked) return;
  raster_kicked = false;
  k64_k2d_blitjob_t *j = &r->job;
  u64 *dst = raster_dst;
  if (!k64_k2d_blits_wait(j)) r->over = true;
  u64 *end = (u64 *)K64_KSEG0(j->dst);
  if (end > dst) k64_rdp_exec(dst, (u32)(end - dst));
  r->lp = end;
  r->n = 0;
  r->flushes++;
  k64_rdps.prim_pending = k64_rdps.tile_pending = k64_rdps.load_pending = true;
  k64_rdps.prim_color = 0xDEADBEEF;
  k64_rmode_forget();
  k64_tex_tmem_forget();
}

void k64_raster_flush_discard(k64_raster_t *r) {
  if (!raster_kicked) return;
  raster_kicked = false;
  k64_k2d_blits_wait(&r->job);
  r->n = 0;
  k64_rdps.prim_pending = k64_rdps.tile_pending = k64_rdps.load_pending = true;
  k64_rdps.prim_color = 0xDEADBEEF;
  k64_rmode_forget();
  k64_tex_tmem_forget();
}

void k64_raster_flush(k64_raster_t *r) {
  k64_raster_flush_kick(r);
  k64_raster_flush_finish(r);
}

// Next free record (flushes when full).
k64_k2d_blit_t *k64_raster_rec(k64_raster_t *r) {
  if (r->n == r->cap) k64_raster_flush(r);
  k64_k2d_blit_t *b = &r->rec[r->n++];
  return b;
}
#define rec_new k64_raster_rec

// Prim colour for translucent records: a change flushes what is pending under the old one.
void k64_raster_prim(k64_raster_t *r, u32 rgba) {
  if (rgba == r->prim) return;
  if (r->n) k64_raster_flush(r);
  r->prim = rgba;
}
#define use_prim k64_raster_prim

bool k64_raster_src_tex(k64_raster_src_t *s, const k64_tex_t *t) {
  if (t->fmt != K64_FMT_CI || t->siz != K64_SIZ_8 || (t->line_bytes & 15) || t->line_bytes > 1024 ||
      ((u32)t->pixels & 15) || ((u32)t->tlut & 7))
    return false;
  *s = (k64_raster_src_t){ .texels = t->pixels, .w = t->width, .h = t->height, .pitch = t->line_bytes };
  for (u32 i = 0; i < 4; i++) s->tlut[i] = t->tlut;
  return true;
}

// One TEX record: rows [row, row + n) of s from texel column col (16-byte aligned), cols wide,
// texel (0, 0) at (x, y).
static u32 tex_rec(k64_raster_t *r, const k64_raster_src_t *s, u32 row, u32 col, u32 cols, int x,
                   int y, u32 n, u32 pal, bool xlu) {
  // The RDP's texture image / tile width fields (10 bits) and texture coordinates (s10.5) hold 1024
  // texels: a wider image has to be cut in strips (k64_raster_wide_t).
  K64_ASSERT(s->pitch >= 16 && s->pitch <= 1024 && (s->pitch & 15) == 0);
  k64_k2d_blit_t *b = rec_new(r);
  b->tex = K64_PHYS(s->texels + row * s->pitch + col) | K64_K2D_TEX | (xlu ? K64_K2D_XLU : 0);
  b->tlut = K64_PHYS(s->tlut[pal & 3]);
  b->x = (s16)x; b->y = (s16)y;
  b->a = (u16)cols; b->b = (u16)n;
  b->c[0] = s->pitch;
  b->c[1] = (u16)(2048 / s->pitch);
  K64_ASSERT(b->c[1] >= 1);   // 0 filas por banda: el RSP no termina (k2d.S bt_band)
  // Power-of-two pitch: log2 (the RSP loads each band with one LOAD_BLOCK), else 0 (LOAD_TILE).
  u32 lg = 0;
  if (!(s->pitch & (s->pitch - 1)))
    while ((1u << lg) < s->pitch) lg++;
  b->c[2] = (u16)lg;
  return 1;
}

// Layer over n strips (n = 1: the plain image): strip k holds source columns [k * sw, ...).
static u32 layer_strips(k64_raster_t *r, const k64_raster_src_t *st, u32 n, u32 sw, u32 W, u32 H,
                        const u16 *const *tl, const k64_raster_line_t *ln, int y0, int y1, u8 alpha) {
  const bool xlu = alpha != 255;
  if (xlu) use_prim(r, 0xFFFFFF00u | alpha);
  const int vx0 = r->job.view[0], vx1 = r->job.view[2];
  if (y0 < r->job.view[1]) { ln += r->job.view[1] - y0; y0 = r->job.view[1]; }
  if (y1 > r->job.view[3]) y1 = r->job.view[3];
  u32 out = 0;
  int y = y0;
  while (y < y1) {
    const k64_raster_line_t *a = &ln[y - y0];
    if (a->skip) { y++; continue; }
    const int ox = imod(a->sx, (int)W), oy = imod(a->sy, (int)H);
    int m = 1;
    while (y + m < y1 && oy + m < (int)H) {
      const k64_raster_line_t *c = &ln[y + m - y0];
      if (c->skip || c->pal != a->pal || imod(c->sx, (int)W) != ox || imod(c->sy, (int)H) != oy + m) break;
      m++;
    }
    for (int dx = vx0 - ox; dx < vx1; dx += (int)W) {
      for (u32 k = 0; k < n; k++) {
        const int x0 = dx + (int)(k * sw);      // strip k's left edge on the surface
        if (x0 >= vx1) break;
        const int wk = st[k].w;
        if (x0 + wk <= vx0) continue;
        const int cols = vx1 - x0 < wk ? vx1 - x0 : wk;
        k64_raster_src_t one = st[k];           // the palettes of the layer, not the strip's own
        if (tl) for (u32 p = 0; p < 4; p++) one.tlut[p] = tl[p];
        out += tex_rec(r, &one, (u32)oy, 0, (u32)cols, x0, y, (u32)m, a->pal, xlu);
      }
    }
    y += m;
  }
  return out;
}

u32 k64_raster_layer(k64_raster_t *r, const k64_raster_src_t *s, const k64_raster_line_t *ln,
                     int y0, int y1, u8 alpha) {
  K64_ASSERT((s->pitch & 15) == 0 && s->pitch <= 1024 && s->w <= s->pitch);
  return layer_strips(r, s, 1, s->w, s->w, s->h, 0, ln, y0, y1, alpha);
}

bool k64_raster_wide_blob(k64_raster_wide_t *s, const void *blob) {
  const u8 *b = blob;
  if (b[0] != 'K' || b[1] != '6' || b[2] != 'S' || b[3] != 'P') return false;
  s->w = (u16)(b[4] << 8 | b[5]); s->h = (u16)(b[6] << 8 | b[7]);
  s->strip_w = (u16)(b[8] << 8 | b[9]); s->n = (u16)(b[10] << 8 | b[11]);
  if (!s->n || s->n > K64_RASTER_MAX_STRIPS) return false;
  for (u32 k = 0; k < s->n; k++) {
    const u8 *o = b + 16 + 4 * k;
    u32 off = (u32)o[0] << 24 | (u32)o[1] << 16 | (u32)o[2] << 8 | o[3];
    k64_tex_t t;
    if (!k64_tex_from_blob(&t, b + off) || !k64_raster_src_tex(&s->strip[k], &t)) return false;
  }
  for (u32 p = 0; p < 4; p++) s->tlut[p] = s->strip[0].tlut[0];
  return true;
}

u32 k64_raster_layer_wide(k64_raster_t *r, const k64_raster_wide_t *s, const k64_raster_line_t *ln,
                          int y0, int y1, u8 alpha) {
  return layer_strips(r, s->strip, s->n, s->strip_w, s->w, s->h, s->tlut, ln, y0, y1, alpha);
}

u32 k64_raster_columns(k64_raster_t *r, const k64_raster_src_t *s, int sx, int sy, const s16 *dy,
                       u32 colw, int y0, int y1, u32 pal, u8 alpha) {
  K64_ASSERT(colw && (colw & 15) == 0 && s->w % colw == 0 && s->pitch <= 1024);
  const bool xlu = alpha != 255;
  if (xlu) use_prim(r, 0xFFFFFF00u | alpha);
  const int vx0 = r->job.view[0], vx1 = r->job.view[2];
  if (y0 < r->job.view[1]) y0 = r->job.view[1];
  if (y1 > r->job.view[3]) y1 = r->job.view[3];
  if (y0 >= y1) return 0;
  const int ox = imod(sx, s->w);
  int col = ox - ox % (int)colw;                // source column of the leftmost screen column
  int dx = vx0 - (ox - col);
  u32 out = 0;
  for (u32 j = 0; dx < vx1; j++, dx += (int)colw, col = (col + (int)colw) % s->w) {
    int row = imod(sy + (dy ? dy[j] : 0), s->h), y = y0;
    while (y < y1) {
      int n = y1 - y < s->h - row ? y1 - y : s->h - row;
      out += tex_rec(r, s, (u32)row, (u32)col, colw, dx, y, (u32)n, pal, xlu);
      y += n;
      row = 0;
    }
  }
  return out;
}

// Rectangle [x0, x1) x [y0, y1) in the current fill / rect mode.
static u32 rect_rec(k64_raster_t *r, bool fill, int x0, int x1, int y0, int y1) {
  if (x0 >= x1 || y0 >= y1) return 0;
  k64_k2d_blit_t *b = rec_new(r);
  b->tex = fill ? K64_K2D_FILL : K64_K2D_RECT;
  b->tlut = 0;
  b->x = (s16)x0; b->y = (s16)y0;
  b->a = (u16)(fill ? x1 - 1 : x1); b->b = (u16)(fill ? y1 - 1 : y1);   // 1-cycle: exclusive ends
  return 1;
}

static u32 fill_color(k64_raster_t *r, u32 fc) {
  k64_k2d_blit_t *b = rec_new(r);
  b->tex = K64_K2D_FILLCOLOR;
  b->tlut = fc;
  return 1;
}

static u16 to16(u32 rgba) { return k64_rgba16((u8)(rgba >> 24), (u8)(rgba >> 16), (u8)(rgba >> 8), 255); }

u32 k64_raster_window(k64_raster_t *r, const k64_raster_span_t *sp, int y0, int y1, u32 rgba,
                      bool outside) {
  const bool fill = (rgba & 255) == 255;
  u32 out = 0;
  if (fill) out += fill_color(r, (u32)to16(rgba) * 0x10001u);
  else use_prim(r, rgba);
  const int vx0 = r->job.view[0], vx1 = r->job.view[2];
  int y = y0;
  while (y < y1) {
    int l = sp[y - y0].l, rr = sp[y - y0].r, n = 1;
    if (l < vx0) l = vx0;
    if (rr > vx1) rr = vx1;
    if (l > rr) l = rr;
    while (y + n < y1) {
      int l2 = sp[y + n - y0].l, r2 = sp[y + n - y0].r;
      if (l2 < vx0) l2 = vx0;
      if (r2 > vx1) r2 = vx1;
      if (l2 > r2) l2 = r2;
      if ((l2 != l || r2 != rr) && !(l == rr && l2 == r2)) break;   // empty spans all merge
      n++;
    }
    if (outside) {
      if (l >= rr) out += rect_rec(r, fill, vx0, vx1, y, y + n);
      else {
        out += rect_rec(r, fill, vx0, l, y, y + n);
        out += rect_rec(r, fill, rr, vx1, y, y + n);
      }
    } else {
      out += rect_rec(r, fill, l, rr, y, y + n);
    }
    y += n;
  }
  return out;
}

static u16 dith5(int v8, u32 th) {   // th 0..3 (2 x 2 Bayer)
  int q = v8 * 31 * 4 / 255;          // quarters of a 5-bit step
  int lo = q >> 2;
  if ((int)(q & 3) > (int)th) lo++;
  return (u16)(lo > 31 ? 31 : lo);
}

u32 k64_raster_gradient(k64_raster_t *r, int y0, int y1, const u32 *rgba, u32 n) {
  static const u8 bayer[2][2] = { { 0, 2 }, { 3, 1 } };
  const int vx0 = r->job.view[0], vx1 = r->job.view[2];
  u32 out = 0, last = ~0u;
  for (int y = y0; y < y1; y++) {
    float f = y1 - y0 > 1 ? (float)(y - y0) / (float)(y1 - y0 - 1) * (float)(n - 1) : 0.f;
    u32 i = (u32)f;
    if (i >= n - 1) i = n > 1 ? n - 2 : 0;
    float t = n > 1 ? f - (float)i : 0.f;
    u32 a = rgba[i], b = rgba[n > 1 ? i + 1 : 0];
    int c[3];
    for (u32 k = 0; k < 3; k++) {
      int ca = (int)(a >> (24 - 8 * k)) & 255, cb = (int)(b >> (24 - 8 * k)) & 255;
      c[k] = ca + (int)((float)(cb - ca) * t + 0.5f);
    }
    u16 px[2];
    for (u32 k = 0; k < 2; k++) {
      u32 th = bayer[y & 1][k];
      px[k] = (u16)(dith5(c[0], th) << 11 | dith5(c[1], th) << 6 | dith5(c[2], th) << 1 | 1);
    }
    u32 fc = (u32)px[0] << 16 | px[1];
    if (fc != last) { out += fill_color(r, fc); last = fc; }
    out += rect_rec(r, true, vx0, vx1, y, y + 1);
  }
  return out;
}

// ---- line tables ----
void k64_raster_lines_set(k64_raster_line_t *ln, u32 n, int sx, int sy) {
  for (u32 i = 0; i < n; i++) ln[i] = (k64_raster_line_t){ (s16)sx, (s16)(sy + (int)i), 0, 0, 0 };
}

void k64_raster_wave_x(k64_raster_line_t *ln, u32 n, float amp, float period, float phase) {
  for (u32 i = 0; i < n; i++)
    ln[i].sx += (s16)k64_floori(amp * k64_sinf(6.2831853f * ((float)i / period + phase)) + 0.5f);
}

void k64_raster_wave_y(k64_raster_line_t *ln, u32 n, float amp, float period, float phase) {
  for (u32 i = 0; i < n; i++)
    ln[i].sy += (s16)k64_floori(amp * k64_sinf(6.2831853f * ((float)i / period + phase)) + 0.5f);
}

void k64_raster_mirror(k64_raster_line_t *ln, u32 n, int top, float step) {
  for (u32 i = 0; i < n; i++) ln[i].sy = (s16)(top - k64_floori((float)i * step));
}

void k64_raster_floor(k64_raster_line_t *ln, u32 n, float cam_x, float far, float near) {
  for (u32 i = 0; i < n; i++) {
    float f = n > 1 ? far + (near - far) * (float)i / (float)(n - 1) : near;
    ln[i].sx = (s16)k64_floori(cam_x * f + 0.5f);
  }
}

void k64_raster_pal_from(k64_raster_line_t *ln, u32 n, u32 first, u8 pal) {
  for (u32 i = first; i < n; i++) ln[i].pal = pal;
}

// ---- window shapes ----
void k64_raster_iris(k64_raster_span_t *sp, int y0, u32 n, float cx, float cy, float rad) {
  for (u32 i = 0; i < n; i++) {
    float dy = (float)(y0 + (int)i) + 0.5f - cy, h = rad * rad - dy * dy;
    if (h <= 0) { sp[i] = (k64_raster_span_t){ 0, 0 }; continue; }
    float w = k64_sqrtf(h);
    sp[i].l = (s16)k64_floori(cx - w + 0.5f);
    sp[i].r = (s16)k64_floori(cx + w + 0.5f);
  }
}

void k64_raster_diamond(k64_raster_span_t *sp, int y0, u32 n, float cx, float cy, float rad) {
  for (u32 i = 0; i < n; i++) {
    float dy = (float)(y0 + (int)i) + 0.5f - cy, w = rad - (dy < 0 ? -dy : dy);
    if (w <= 0) { sp[i] = (k64_raster_span_t){ 0, 0 }; continue; }
    sp[i].l = (s16)k64_floori(cx - w + 0.5f);
    sp[i].r = (s16)k64_floori(cx + w + 0.5f);
  }
}

void k64_raster_band(k64_raster_span_t *sp, u32 n, int l, int r) {
  for (u32 i = 0; i < n; i++) sp[i] = (k64_raster_span_t){ (s16)l, (s16)r };
}

// ---- palettes ----
void k64_pal_fade(u16 *dst, const u16 *src, u32 n, u32 rgba, u32 amount) {
  if (amount > 256) amount = 256;
  const int tr = (int)(rgba >> 27), tg = (int)(rgba >> 19) & 31, tb = (int)(rgba >> 11) & 31;
  const int a = (int)amount;
  for (u32 i = 0; i < n; i++) {
    u16 c = src[i];
    int r = c >> 11, g = (c >> 6) & 31, b = (c >> 1) & 31;
    r += ((tr - r) * a + 128) >> 8;
    g += ((tg - g) * a + 128) >> 8;
    b += ((tb - b) * a + 128) >> 8;
    dst[i] = (u16)(r << 11 | g << 6 | b << 1 | (c & 1));
  }
  k64_dcache_writeback(dst, n * 2);
}

// Blender de los registros translucidos: normal (P*a + M*(1-a)) o aditivo (P*a + M, sin divide).
void k64_raster_additive(k64_raster_t *r, bool on) {
  if (r->n) k64_raster_flush(r);
  const u64 b = on ? K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_MEM, K64_BL_B_ONE, 0, 0, 0, 0)
                   : K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_MEM, K64_BL_B_1MA, 0, 0, 0, 0);
  const u64 base = K64_OM_BASE | K64_OM_CYCLE_1 | K64_OM_FORCE_BLEND | K64_OM_IMAGE_READ | b;
  put64(&r->job.modes[M_XLU][0], k64_rdpc_other_modes(base | K64_OM_TLUT));
  put64(&r->job.modes[M_RECT][0], k64_rdpc_other_modes(base));
}

u32 k64_raster_rect(k64_raster_t *r, int x0, int y0, int x1, int y1, u32 rgba) {
  if (x0 < r->job.view[0]) x0 = r->job.view[0];
  if (y0 < r->job.view[1]) y0 = r->job.view[1];
  if (x1 > r->job.view[2]) x1 = r->job.view[2];
  if (y1 > r->job.view[3]) y1 = r->job.view[3];
  const bool fill = (rgba & 255) == 255;
  u32 out = 0;
  if (fill) out += fill_color(r, (u32)to16(rgba) * 0x10001u);
  else use_prim(r, rgba);
  return out + rect_rec(r, fill, x0, x1, y0, y1);
}
