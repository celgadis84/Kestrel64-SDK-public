// kestrel64-sdk — fx kit: screen distortion (see k64/fx/distort.h).
#include <k64/fx/distort.h>
#include <k64/fmath.h>
#include <k64/rdp.h>
#include <k64/tex.h>
#include <k64/debug.h>

void k64_distort_clear(k64_distort_off_t *off, u32 cols, u32 rows) {
  for (u32 i = 0; i < cols * rows; i++) off[i] = (k64_distort_off_t){ 0, 0 };
}

static s16 add16(s16 a, float b) {
  float v = a + b * 32.f;
  v += v < 0.f ? -0.5f : 0.5f;
  return (s16)k64_clampf(v, -32768.f, 32767.f);
}

void k64_distort_add_haze(k64_distort_off_t *off, u32 cols, u32 rows, u32 cw, u32 ch, int y0, int y1,
                          float amp, float wavelen, float phase) {
  (void)cw;
  if (y1 <= y0 || wavelen <= 0.f) return;
  float k = 2.f * K64_PI / wavelen, ik = K64_PI / (float)(y1 - y0);
  for (u32 r = 0; r < rows; r++) {
    float y = r * ch + ch * 0.5f;
    if (y < y0 || y >= y1) continue;
    float a = amp * k64_sinf((y - y0) * ik);                  // fades in and out over the band
    float dx = a * k64_sinf(y * k + phase);
    float dy = a * 0.35f * k64_sinf(y * k * 0.6f - phase * 1.3f);
    k64_distort_off_t *o = &off[r * cols];
    for (u32 c = 0; c < cols; c++) { o[c].dx = add16(o[c].dx, dx); o[c].dy = add16(o[c].dy, dy); }
  }
}

void k64_distort_add_shock(k64_distort_off_t *off, u32 cols, u32 rows, u32 cw, u32 ch, float cx, float cy,
                           float r, float width, float amp) {
  if (width <= 0.f) return;
  float ro = r + width, ri = r - width;
  // cell rows / columns the ring's bounding box touches
  int r0 = (int)k64_floorf((cy - ro) / ch), r1 = (int)k64_floorf((cy + ro) / ch);
  int c0 = (int)k64_floorf((cx - ro) / cw), c1 = (int)k64_floorf((cx + ro) / cw);
  if (r0 < 0) r0 = 0;
  if (c0 < 0) c0 = 0;
  if (r1 >= (int)rows) r1 = rows - 1;
  if (c1 >= (int)cols) c1 = cols - 1;
  float iw = 1.f / width, ri2 = ri > 0.f ? ri * ri : 0.f, ro2 = ro * ro;
  for (int y = r0; y <= r1; y++) {
    float py = y * (float)ch + ch * 0.5f - cy;
    for (int x = c0; x <= c1; x++) {
      float px = x * (float)cw + cw * 0.5f - cx, d2 = px * px + py * py;
      if (d2 >= ro2 || d2 <= ri2 || d2 < 1e-6f) continue;
      float id = k64_rsqrtf(d2), u = (d2 * id - r) * iw, b = 1.f - u * u;
      // sample towards the centre: the content seems pushed out through the ring
      float s = -amp * b * b * id;
      k64_distort_off_t *o = &off[y * cols + x];
      o->dx = add16(o->dx, px * s);
      o->dy = add16(o->dy, py * s);
    }
  }
}

static k64_tex_t tex16(const u16 *px, u32 w, u32 h) {
  return (k64_tex_t){ .width = (u16)w, .height = (u16)h, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_16,
                      .line_bytes = (u16)(w * 2), .tmem_line = (u16)(w * 2 / 8), .pixels = (void *)px };
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// A rectangle of the frame, x .. x + rw on the current cell row, sampling src at sx, sy
// (pixels s10.5: its own position plus the cell's offset).
typedef struct { s32 sx, sy; u16 x, rw; } piece_t;

// The texels a piece reads: columns aligned to 16, plus one row / column for the bilinear
// neighbour when filtered, clamped to the image (the render tile clamps to the load, i.e. to
// the image edge).
typedef struct { int x0, x1, y0, y1; } box_t;
static box_t need(const piece_t *p, u32 w, u32 h, u32 hh, bool copy) {
  int xi = p->sx >> 5, yi = p->sy >> 5, e = copy ? 0 : 1;
  box_t b;
  b.x0 = clampi(xi & ~15, 0, (int)w - 16);
  b.x1 = clampi((xi + p->rw + e + 15) & ~15, b.x0 + 16, (int)w);
  b.y0 = clampi(yi, 0, (int)h - 1);
  b.y1 = clampi(yi + (int)hh + e, b.y0 + 1, (int)h);
  return b;
}

static void draw(const piece_t *p, int n, const box_t *u, const k64_tex_t *t, u32 y, u32 hh, bool copy) {
  k64_rdp_load_tex_sub(0, 0, t, (u32)u->x0, (u32)u->y0, (u32)(u->x1 - u->x0), (u32)(u->y1 - u->y0));
  for (int i = 0; i < n; i++) {
    s16 s0 = (s16)(p[i].sx - u->x0 * 32), t0 = (s16)(p[i].sy - u->y0 * 32);
    u32 x = p[i].x, rw = p[i].rw;
    if (copy)   // inclusive end, 4 texels per clock
      k64_rdp_put2(k64_rdpc_tex_rect0(0, x * 4, y * 4, (x + rw) * 4 - 4, (y + hh) * 4 - 4),
                   k64_rdpc_tex_rect1(s0, t0, 4 << 10, 1 << 10));
    else
      k64_rdp_put2(k64_rdpc_tex_rect0(0, x * 4, y * 4, (x + rw) * 4, (y + hh) * 4),
                   k64_rdpc_tex_rect1(s0, t0, 1 << 10, 1 << 10));
  }
}

// 0: zero offset, 1: whole pixels (copy mode), 2: sub-pixel (filtered)
static int cls(k64_distort_off_t o) { return !(o.dx | o.dy) ? 0 : ((o.dx | o.dy) & 31) ? 2 : 1; }

static void set_mode(bool copy) {
  k64_rdp_set_other_modes(copy ? K64_OM_COPY : K64_OM_1C_OPAQUE | K64_OM_SAMPLE_BILINEAR);
  if (!copy) k64_rdp_set_combine(K64_CC_TEX);
}

#define MAXP 64

// Draws the cells (zero-offset ones only when `zero`) from t into the attached image. Two
// passes: whole-pixel offsets in copy mode (4 px per clock), sub-pixel ones filtered in
// one-cycle mode. Within a cell row, runs of equal offsets become one piece (split so that
// each fits TMEM alone), and consecutive pieces share one load while the union of what they
// read fits TMEM (4 KB): a load per few cells, not per cell. With bb, only accumulates the
// box everything reads (no RDP output).
static void cells(const k64_tex_t *t, u32 w, u32 h, u32 cw, u32 ch, const k64_distort_off_t *off, bool zero,
                  box_t *bb) {
  u32 cols = w / cw, rows = (h + ch - 1) / ch;
  for (int pass = 0; pass < 2; pass++) {
    bool copy = pass == 0, any = false;
    for (u32 r = 0; r < rows; r++) {
      const k64_distort_off_t *o = &off[r * cols];
      u32 y = r * ch, hh = h - y < ch ? h - y : ch;
      u32 pw = (4096 / ((hh + 1) * 2) & ~15u) - 32;   // a piece's load is <= its width + 32
      K64_ASSERT(pw >= 16 && pw < 4096);
      piece_t p[MAXP];
      box_t u = { 0, 0, 0, 0 };
      int n = 0;
      for (u32 i = 0; i < cols;) {
        u32 j = i + 1;
        while (j < cols && o[j].dx == o[i].dx && o[j].dy == o[i].dy) j++;
        int c = cls(o[i]);
        if ((c == 2) != copy && (zero || c)) {
          if (!any && !bb) { set_mode(copy); any = true; }
          for (u32 x = i * cw; x < j * cw; x += pw) {
            u32 rw = j * cw - x < pw ? j * cw - x : pw;
            piece_t q = { (s32)x * 32 + o[i].dx, (s32)y * 32 + o[i].dy, (u16)x, (u16)rw };
            box_t b = need(&q, w, h, hh, copy);
            if (bb) {
              if (bb->x1 <= bb->x0) *bb = b;
              else {
                if (b.x0 < bb->x0) bb->x0 = b.x0;
                if (b.x1 > bb->x1) bb->x1 = b.x1;
                if (b.y0 < bb->y0) bb->y0 = b.y0;
                if (b.y1 > bb->y1) bb->y1 = b.y1;
              }
              continue;
            }
            if (n) {
              box_t m = { b.x0 < u.x0 ? b.x0 : u.x0, b.x1 > u.x1 ? b.x1 : u.x1,
                          b.y0 < u.y0 ? b.y0 : u.y0, b.y1 > u.y1 ? b.y1 : u.y1 };
              if (n < MAXP && (m.x1 - m.x0) * 2 * (m.y1 - m.y0) <= 4096) { u = m; p[n++] = q; continue; }
              draw(p, n, &u, t, y, hh, copy);
            }
            u = b; p[0] = q; n = 1;
          }
        }
        i = j;
      }
      if (n) draw(p, n, &u, t, y, hh, copy);
    }
  }
}

void k64_distort_grid(u16 *dst, const u16 *src, u32 w, u32 h, u32 cw, u32 ch, const k64_distort_off_t *off) {
  K64_ASSERT(dst != src && w % 16 == 0 && cw && ch && w % cw == 0);
  k64_tex_t t = tex16(src, w, h);
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, w, h, dst, NULL);
  cells(&t, w, h, cw, ch, off, true, NULL);
  k64_rdps.prim_pending = k64_rdps.tile_pending = k64_rdps.load_pending = true;
}

bool k64_distort_apply(u16 *fb, u16 *scratch, u32 w, u32 h, u32 cw, u32 ch, const k64_distort_off_t *off) {
  K64_ASSERT(fb != scratch && w % 16 == 0 && cw && ch && w % cw == 0);
  box_t bb = { 0, 0, 0, 0 };
  k64_tex_t t = tex16(fb, w, h);
  cells(&t, w, h, cw, ch, off, false, &bb);
  if (bb.x1 <= bb.x0) return false;
  // what the shifted cells read: fb -> scratch at the same place, copy mode, as many rows per
  // load as fit TMEM
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, w, h, scratch, NULL);
  set_mode(true);
  u32 bw = (u32)(bb.x1 - bb.x0), k = 4096 / (bw * 2);
  for (u32 y = (u32)bb.y0; y < (u32)bb.y1; y += k) {
    u32 hh = (u32)bb.y1 - y < k ? (u32)bb.y1 - y : k;
    piece_t q = { bb.x0 * 32, (s32)y * 32, (u16)bb.x0, (u16)bw };
    box_t u = { bb.x0, bb.x1, (int)y, (int)(y + hh) };
    draw(&q, 1, &u, &t, y, hh, true);
  }
  t = tex16(scratch, w, h);
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, w, h, fb, NULL);
  cells(&t, w, h, cw, ch, off, false, NULL);
  k64_rdps.prim_pending = k64_rdps.tile_pending = k64_rdps.load_pending = true;
  return true;
}
