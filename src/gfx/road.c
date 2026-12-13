// kestrel64-sdk — road: pseudo-3D segment road + scaled roadside sprites (include/k64/road.h, docs/ROAD.md).
#include <k64/road.h>
#include <k64/fmath.h>
#include <k64/mem.h>
#include <k64/debug.h>
#include <k64/cpu.h>

#define OBJ_MAX 1024

// Per object scratch of one gather: kept flag data in object order.
static struct { int x, y; u32 scale, rows; float dz; u8 n; u8 keep; } tmp[OBJ_MAX];

static float ease_in(float p) { return p * p; }
static float ease_io(float p) { return 0.5f - 0.5f * k64_cosf(p * K64_PI); }
static inline s16 sat16(int v) { return (s16)(v < -32000 ? -32000 : v > 32000 ? 32000 : v); }

void k64_road_init(k64_road_t *r, const k64_road_cfg_t *cfg) {
  r->c = *cfg;
  k64_road_cfg_t *c = &r->c;
  if (c->seg_len <= 0.f) c->seg_len = 200.f;
  if (c->road_w <= 0.f) c->road_w = 1000.f;
  if (c->cam_h <= 0.f) c->cam_h = 750.f;
  if (c->cam_depth <= 0.f) c->cam_depth = 0.84f;
  if (!c->draw || c->draw > K64_ROAD_MAXDRAW) c->draw = 100;
  if (c->rumble <= 0.f) c->rumble = 0.16f;
  if (!c->lanes) c->lanes = 3;
  if (!c->w) c->w = 320;
  if (!c->h) c->h = 240;
  if (c->max_objs > OBJ_MAX) c->max_objs = OBJ_MAX;
  r->seg = k64_mem_alloc(K64_ZONE_HEAP, c->max_segs * sizeof(k64_road_seg_t), 16);
  r->obj = k64_mem_alloc(K64_ZONE_HEAP, c->max_objs * sizeof(k64_road_obj_t), 16);
  r->pool_size = K64_ROAD_MAXRUNS * (80 + 128) + OBJ_MAX * 16;
  r->pool = k64_mem_alloc(K64_ZONE_HEAP, r->pool_size, 16);
  r->nseg = r->nobj = 0;
  r->last_y = 0.f;
  r->bg_x = 0.f;
  u32 recs = 512, words = 8192;
  k64_k2d_blit_t *rec = k64_mem_alloc(K64_ZONE_TEX, recs * sizeof(k64_k2d_blit_t), 16);
  u64 *list = k64_mem_alloc(K64_ZONE_TEX, words * 8, 16);
  k64_raster_init(&r->rs, rec, recs, list, words, 0, 0, c->w, c->h);
}

bool k64_road_add(k64_road_t *r, u32 enter, u32 hold, u32 leave, float curve, float dy) {
  u32 total = enter + hold + leave;
  if (r->nseg + total > r->c.max_segs || !total) return false;
  float y0 = r->last_y;
  for (u32 k = 0; k < total; k++) {
    float cv;
    if (k < enter) cv = curve * ease_in((float)k / (float)enter);
    else if (k < enter + hold) cv = curve;
    else cv = curve * (1.f - ease_io((float)(k - enter - hold) / (float)leave));
    k64_road_seg_t *s = &r->seg[r->nseg++];
    s->curve = cv;
    s->y = y0 + dy * ease_io((float)k / (float)total);
    s->flags = 0;
  }
  r->last_y = y0 + dy;
  return true;
}

void k64_road_flags(k64_road_t *r, u32 first, u32 n, u8 flags) {
  for (u32 i = first; i < first + n && i < r->nseg; i++) r->seg[i].flags |= flags;
}

void k64_road_finish(k64_road_t *r) {
  for (u32 i = 0; i < r->nseg; i++) {
    if ((i / 3) & 1) r->seg[i].flags |= K64_ROAD_ALT;
    if (((i / 3) & 1) == 0) r->seg[i].flags |= K64_ROAD_LANES;
  }
  r->length = (float)r->nseg * r->c.seg_len;
}

float k64_road_height(const k64_road_t *r, float z) {
  float f = z / r->c.seg_len;
  s32 i = k64_floori(f);
  float p = f - (float)i;
  u32 a = (u32)i % r->nseg, b = (a + 1) % r->nseg;
  return r->seg[a].y + (r->seg[b].y - r->seg[a].y) * p;
}

float k64_road_curve(const k64_road_t *r, float z) {
  return r->seg[(u32)k64_floori(z / r->c.seg_len) % r->nseg].curve;
}

static inline int Y(float v) { return k64_floori(v + 0.5f); }

u32 k64_road_project(k64_road_t *r, const k64_road_cam_t *cam) {
  const k64_road_cfg_t *c = &r->c;
  float len = c->seg_len, hw2 = (float)c->w * 0.5f, hh2 = (float)c->h * 0.5f;
  float f = cam->z / len;
  s32 bi = k64_floori(f);
  float pct = f - (float)bi;
  u32 base = (u32)bi % r->nseg;
  r->base = base;
  r->base_pct = pct;
  float camy = k64_road_height(r, cam->z) + c->cam_h + cam->y;
  float x = 0.f, dx = -r->seg[base].curve * pct;
  float camx0 = -cam->x * c->road_w;
  float maxy = (float)c->h;
  u32 nvis = 0;
  r->top = (s16)c->h;
  for (u32 n = 0; n < c->draw; n++) {
    u32 i = (base + n) % r->nseg, j = (i + 1) % r->nseg;
    const k64_road_seg_t *s = &r->seg[i];
    k64_road_proj_t *p = &r->proj[n];
    float z1 = ((float)n - pct) * len, z2 = z1 + len;
    p->cx1 = camx0 + x; p->cx2 = camx0 + x + dx;
    x += dx; dx += s->curve;
    p->cy1 = s->y - camy; p->cy2 = r->seg[j].y - camy;
    p->cz1 = z1; p->cz2 = z2;
    p->clip = (s16)Y(maxy);
    p->vis = 0;
    p->valid = z1 > 1.f;
    if (!p->valid || z2 <= 1.f) continue;
    float sc1 = c->cam_depth / z1, sc2 = c->cam_depth / z2;
    p->sx1 = hw2 + sc1 * p->cx1 * hw2; p->sy1 = hh2 - sc1 * p->cy1 * hh2; p->sw1 = sc1 * c->road_w * hw2;
    p->sx2 = hw2 + sc2 * p->cx2 * hw2; p->sy2 = hh2 - sc2 * p->cy2 * hh2; p->sw2 = sc2 * c->road_w * hw2;
    if (p->sy2 >= p->sy1 || p->sy2 >= maxy) continue;
    p->vis = 1;
    nvis++;
    maxy = p->sy2;
    int t = Y(p->sy2);
    if (t < r->top) r->top = (s16)(t < 0 ? 0 : t);
  }
  return nvis;
}

void k64_road_lines(k64_road_t *r) {
  const int h = r->c.h;
  for (int y = 0; y < h; y++) r->line[y].hw = -1;
  for (u32 n = 0; n < r->c.draw; n++) {
    const k64_road_proj_t *p = &r->proj[n];
    if (!p->vis) continue;
    int y0 = Y(p->sy2), y1 = Y(p->sy1), cl = p->clip;
    if (y0 < 0) y0 = 0;
    if (y1 > cl) y1 = cl;
    if (y1 > h) y1 = h;
    u8 fl = r->seg[(r->base + n) % r->nseg].flags;
    float inv = 1.f / (p->sy1 - p->sy2);
    for (int y = y0; y < y1; y++) {
      float t = ((float)y + 0.5f - p->sy2) * inv;
      k64_road_line_t *l = &r->line[y];
      l->xc = sat16(Y(p->sx2 + (p->sx1 - p->sx2) * t));
      l->hw = sat16(Y(p->sw2 + (p->sw1 - p->sw2) * t));
      l->cls = fl;
    }
  }
}

bool k64_road_object_rect(const k64_road_t *r, const k64_road_obj_t *o, const k64_road_cam_t *cam,
                          int *dst_x, int *dst_y, u32 *scale_out, u32 *rows_out) {
  const k64_road_cfg_t *c = &r->c;
  float dz = o->z - cam->z;
  if (dz < 0.f) dz += r->length;
  if (dz <= 1.f || o->def >= c->ndefs) return false;
  float off = dz + r->base_pct * c->seg_len;
  u32 n = (u32)(off / c->seg_len);
  if (n >= c->draw) return false;
  float fr = off / c->seg_len - (float)n;
  const k64_road_proj_t *p = &r->proj[n];
  const k64_road_def_t *d = &c->defs[o->def];
  float cx = p->cx1 + (p->cx2 - p->cx1) * fr + o->x * c->road_w;
  float cy = p->cy1 + (p->cy2 - p->cy1) * fr;
  float sc = c->cam_depth / dz, hw2 = (float)c->w * 0.5f, hh2 = (float)c->h * 0.5f;
  float sx = hw2 + sc * cx * hw2, sy = hh2 - sc * cy * hh2;
  float dw = d->ww * sc * hw2;
  float sc88 = dw / (float)d->w * 256.f;
  if (sc88 < 16.f || sc88 > 16000.f) return false;
  u32 scale = (u32)sc88, rows = d->h;
  int W = (int)((scale * d->w + 128) >> 8), H = (int)((scale * rows + 128) >> 8);
  int x = Y(sx - (float)W * 0.5f), y = Y(sy - (float)H);
  if (x + W <= 0 || x >= c->w || x < -16000 || x > 16000 || y + H <= 0 || y >= p->clip) return false;
  if (y + H > p->clip) {                        // cut at the hill: fewer source rows
    int vis = p->clip - y;
    u32 rr = (u32)(vis * 256) / scale;
    if (rr > rows) rr = rows;
    while (rr > 1 && (int)((scale * rr + 128) >> 8) > vis) rr--;
    if (rr < 1) return false;
    rows = rr;
  }
  *dst_x = x; *dst_y = y; *scale_out = scale; *rows_out = rows;
  return true;
}

u32 k64_road_gather(k64_road_t *r, const k64_road_cam_t *cam) {
  const k64_road_cfg_t *c = &r->c;
  u32 cnt[K64_ROAD_MAXDRAW + 1];
  for (u32 n = 0; n <= c->draw; n++) cnt[n] = 0;
  u32 kept = 0;
  for (u32 i = 0; i < r->nobj; i++) {
    const k64_road_obj_t *o = &r->obj[i];
    tmp[i].keep = 0;
    if (o->hide) continue;
    if (!k64_road_object_rect(r, o, cam, &tmp[i].x, &tmp[i].y, &tmp[i].scale, &tmp[i].rows)) continue;
    float dz = o->z - cam->z;
    if (dz < 0.f) dz += r->length;
    u32 n = (u32)((dz + r->base_pct * c->seg_len) / c->seg_len);
    tmp[i].n = (u8)n; tmp[i].dz = dz; tmp[i].keep = 1;
    cnt[n]++;
    kept++;
  }
  // Far to near: bucket n = draw - 1 first.
  u32 pos[K64_ROAD_MAXDRAW + 1], acc = 0;
  for (int n = (int)c->draw - 1; n >= 0; n--) { pos[n] = acc; acc += cnt[n]; }
  u32 start[K64_ROAD_MAXDRAW + 1];
  for (u32 n = 0; n < c->draw; n++) start[n] = pos[n];
  for (u32 i = 0; i < r->nobj; i++)
    if (tmp[i].keep) r->order[pos[tmp[i].n]++] = (u16)i;
  for (u32 n = 0; n < c->draw; n++) {          // inside a segment: larger dz first
    for (u32 a = start[n] + 1; a < start[n] + cnt[n]; a++) {
      u16 v = r->order[a];
      u32 b = a;
      while (b > start[n] && tmp[r->order[b - 1]].dz < tmp[v].dz) { r->order[b] = r->order[b - 1]; b--; }
      r->order[b] = v;
    }
  }
  r->nsorted = kept;
  // Runs of one atlas, each with its own batch header + records in the pool.
  r->nrun = 0;
  u32 off = 0, used = 0;
  for (u32 k = 0; k < kept; k++) {
    u16 oi = r->order[k];
    const k64_road_obj_t *o = &r->obj[oi];
    const k64_road_def_t *d = &c->defs[o->def];
    if (!r->nrun || r->run[r->nrun - 1].atlas != d->atlas) {
      if (r->nrun >= K64_ROAD_MAXRUNS) { r->nsorted = used; break; }
      off = (off + 15) & ~15u;
      k64_kgfx_sprites_t *b = (k64_kgfx_sprites_t *)(void *)(r->pool + off);
      b->count = 0; b->tile = K64_SPRITE_TILE; b->flags = 0;
      b->clip[0] = 0; b->clip[1] = 0; b->clip[2] = (s16)c->w; b->clip[3] = (s16)c->h;
      b->pad[0] = b->pad[1] = b->pad[2] = b->pad[3] = 0;
      for (u32 q = 0; q < 16; q++) b->pal[q] = 0;
      r->run[r->nrun].atlas = d->atlas; r->run[r->nrun].count = 0; r->run[r->nrun].off = off;
      r->nrun++;
      off += 80;
    }
    k64_kgfx_sprites_t *b = (k64_kgfx_sprites_t *)(void *)(r->pool + r->run[r->nrun - 1].off);
    b->spr[b->count++] = k64_kgfx_sprite(tmp[oi].x, tmp[oi].y, tmp[oi].scale, d->s, d->t, d->w, tmp[oi].rows,
                                         o->flags & K64_SPR_FLIPX, 0);
    r->run[r->nrun - 1].count = b->count;
    off += 16;
    used++;
  }
  return r->nsorted;
}

// ---- drawing ----
static inline u32 fillw(u16 c) { return (u32)c * 0x10001u; }

enum { K_GROUND, K_RUMBLE, K_ROAD, K_LANE };

static u16 colour(const k64_road_style_t *s, int kind, u8 cls) {
  int a = cls & K64_ROAD_ALT ? 1 : 0;
  switch (kind) {
  case K_GROUND: return (cls & K64_ROAD_TUNNEL) ? s->wall[a] : (cls & K64_ROAD_BRIDGE) ? s->water[a] : s->ground[a];
  case K_RUMBLE: return (cls & K64_ROAD_BRIDGE) ? s->rail : s->rumble[a];
  case K_ROAD: return s->road[a];
  default: return s->lane;
  }
}

static inline void rect(k64_road_t *r, int x0, int y0, int x1, int y1) {
  if (x0 < 0) x0 = 0;
  if (x1 > r->c.w) x1 = r->c.w;
  if (x1 <= x0 || y1 <= y0) return;
  k64_rdp_fill_rect(x0, y0, x1, y1);
  r->st.rects++;
}

static void pass(k64_road_t *r, int kind, u16 col) {
  const k64_road_style_t *st = &r->c.style;
  const int h = r->c.h, w = r->c.w, lanes = (int)r->c.lanes;
  const float rum = r->c.rumble;
  k64_rdp_set_fill_color(fillw(col));
  int run0 = -1;
  for (int y = r->top; y <= h; y++) {
    const k64_road_line_t *l = &r->line[y < h ? y : 0];
    bool hit = y < h && l->hw >= 0 && colour(st, kind, l->cls) == col;
    if (kind == K_GROUND) {                      // full width, merge consecutive lines
      if (hit && run0 < 0) run0 = y;
      if (!hit && run0 >= 0) { rect(r, 0, run0, w, y); run0 = -1; }
      continue;
    }
    if (!hit) continue;
    int xc = l->xc, hw = l->hw;
    if (kind == K_ROAD) rect(r, xc - hw, y, xc + hw, y + 1);
    else if (kind == K_RUMBLE) {
      int rw = (int)((float)hw * rum);
      if (rw < 1) continue;
      rect(r, xc - hw - rw, y, xc - hw, y + 1);
      rect(r, xc + hw, y, xc + hw + rw, y + 1);
    } else if ((l->cls & K64_ROAD_LANES) && hw >= 6) {
      int lw = hw >> 5;
      if (lw < 1) lw = 1;
      for (int i = 1; i < lanes; i++) {
        int lx = xc - hw + (2 * hw * i) / lanes;
        rect(r, lx - lw, y, lx + lw, y + 1);
      }
    }
  }
}

static bool distinct(const u16 *v, int n, int i) {
  for (int k = 0; k < i; k++) if (v[k] == v[i]) return false;
  (void)n;
  return true;
}

static void draw_road(k64_road_t *r) {
  const k64_road_style_t *s = &r->c.style;
  k64_rdp_set_other_modes(K64_OM_FILL);
  u16 g[6] = { s->ground[0], s->ground[1], s->water[0], s->water[1], s->wall[0], s->wall[1] };
  u16 ru[3] = { s->rumble[0], s->rumble[1], s->rail };
  u16 ro[2] = { s->road[0], s->road[1] };
  // only the colours present among the lines are drawn (a bridge-less track skips the water passes)
  u8 present = 0;
  for (int y = r->top; y < r->c.h; y++)
    if (r->line[y].hw >= 0) present |= r->line[y].cls & (K64_ROAD_BRIDGE | K64_ROAD_TUNNEL);
  for (int i = 0; i < 6; i++) {
    if (!distinct(g, 6, i)) continue;
    if (i >= 2 && i < 4 && !(present & K64_ROAD_BRIDGE)) continue;
    if (i >= 4 && !(present & K64_ROAD_TUNNEL)) continue;
    pass(r, K_GROUND, g[i]);
  }
  for (int i = 0; i < 3; i++) if (distinct(ru, 3, i) && (i < 2 || (present & K64_ROAD_BRIDGE))) pass(r, K_RUMBLE, ru[i]);
  for (int i = 0; i < 2; i++) if (distinct(ro, 2, i)) pass(r, K_ROAD, ro[i]);
  pass(r, K_LANE, s->lane);
}

static void draw_bg(k64_road_t *r) {
  const k64_road_cfg_t *c = &r->c;
  int top = r->top;
  k64_raster_begin(&r->rs);
  if (top > 0) {
    u32 n = c->style.sky_n ? c->style.sky_n : 1;
    k64_raster_gradient(&r->rs, 0, top, c->style.sky, n);
    for (int k = 0; k < 2; k++) {
      const k64_raster_src_t *src = c->layer[k];
      if (!src) continue;
      int lh = src->h, y0 = top - lh;
      int skip = y0 < 0 ? -y0 : 0;
      if (y0 < 0) y0 = 0;
      int sx = (int)(r->bg_x * c->layer_par[k]) % (int)src->w;
      if (sx < 0) sx += src->w;
      u32 cntl = (u32)(top - y0);
      for (u32 i = 0; i < cntl; i++) r->ln[i] = (k64_raster_line_t){ (s16)sx, (s16)(skip + (int)i), 0, 0, 0 };
      k64_raster_layer(&r->rs, src, r->ln, y0, top, 255);
    }
  }
  k64_raster_flush(&r->rs);
}

static void draw_sprites(k64_road_t *r) {
  for (u32 i = 0; i < r->nrun; i++) {
    k64_kgfx_sprites_t *b = (k64_kgfx_sprites_t *)(void *)(r->pool + r->run[i].off);
    k64_2d_mode_copy();
    if (!k64_2d_sprites_begin(r->c.atlas[r->run[i].atlas])) continue;
    r->st.texloads++;
    k64_k2d_sprites(b);
    k64_k2d_wait();
  }
}

void k64_road_draw(k64_road_t *r, const k64_road_cam_t *cam) {
  k64_road_stats_t *st = &r->st;
  st->rects = st->texloads = 0;
  u32 t0 = k64_count();
  st->nvis = k64_road_project(r, cam);
  u32 t1 = k64_count();
  k64_road_lines(r);
  u32 t2 = k64_count();
  st->nspr = k64_road_gather(r, cam);
  st->nruns = r->nrun;
  u32 t3 = k64_count();
  draw_bg(r);
  u32 t4 = k64_count();
  draw_road(r);
  u32 t5 = k64_count();
  draw_sprites(r);
  u32 t6 = k64_count();
  st->proj_us = K64_US(t1 - t0); st->lines_us = K64_US(t2 - t1); st->gather_us = K64_US(t3 - t2);
  st->bg_us = K64_US(t4 - t3); st->emit_us = K64_US(t5 - t4); st->sprites_us = K64_US(t6 - t5);
}
