// kestrel64-sdk — transformed background planes: CPU quadtree walk, kgfx geometry (k64/plane.h,
// docs/K2D.md "Planes").
#include <k64/plane.h>
#include <k64/tri.h>
#include <k64/kgfx.h>
#include <k64/fmath.h>
#include <k64/cpu.h>
#include <k64/heap.h>

k64_plane_stats_t k64_plane_stats;

// ---- blob (tools/k64plane.py) ----
// 0 'K64P' | 4 w, h (u16) | 8 nlod, over (u8), ntiles (u16) | 12 over_tile[4] (u16)
// 20 tlut offset | 24 tiles offset | 28 map offsets[4] (u32, from the blob start, 8-aligned)
bool k64_plane_from_blob(k64_plane_t *p, const void *blob) {
  const u8 *b = blob;
  if (b[0] != 'K' || b[1] != '6' || b[2] != '4' || b[3] != 'P') return false;
  const u16 *h = (const u16 *)(b + 4);
  const u32 *o = (const u32 *)(b + 20);
  p->w = h[0]; p->h = h[1];
  p->nlod = b[8]; p->over = b[9];
  p->ntiles = h[3];
  for (u32 k = 0; k < K64_PLANE_LODS; k++) p->over_tile[k] = h[4 + k];
  p->tlut = (const u16 *)(b + o[0]);
  p->tiles = b + o[1];
  for (u32 k = 0; k < K64_PLANE_LODS; k++) p->map[k] = k < p->nlod ? (const u16 *)(b + o[2 + k]) : 0;
  return p->nlod >= 1 && p->nlod <= K64_PLANE_LODS;
}

// ---- views ----
static void view_init(k64_plane_view_t *v, const s16 clip[4]) {
  for (u32 i = 0; i < 4; i++) v->clip[i] = clip[i];
  v->detail = 1.5f;
  v->flags = 0;
  v->cue = NULL;
  v->ncue = 0;
  v->cue_w = 1.f;
  v->vis = NULL;
  v->vis_bits = 0;
  v->swell = NULL;
  v->fog_color = 0;
}

// ---- swell (heightfield) ----
#define SW_ZS 8.f   // vertex z units per texel of height (s16: sub-texel steps)
typedef struct { float kx[K64_SWELL_WAVES], ky[K64_SWELL_WAVES], ph[K64_SWELL_WAVES]; } sw_pre_t;

static void sw_prepare(const k64_swell_t *s, sw_pre_t *p) {
  for (u32 i = 0; i < s->nwaves; i++) {
    float sn, co;
    k64_sincosf(s->wave[i].dir, &sn, &co);
    float k = 2.f * K64_PI / s->wave[i].wavelen;
    p->kx[i] = k * sn;
    p->ky[i] = -k * co;
    p->ph[i] = -k * s->wave[i].speed * s->t;
  }
}

static float sw_eval(const k64_swell_t *s, const sw_pre_t *p, float u, float v) {
  float h = 0.f;
  for (u32 i = 0; i < s->nwaves; i++) h += s->wave[i].amp * k64_sinf(p->kx[i] * u + p->ky[i] * v + p->ph[i]);
  for (u32 i = 0; i < s->nbumps; i++) {
    const k64_swell_bump_t *b = &s->bump[i];
    float du = u - b->u, dv = v - b->v, r2 = b->radius * b->radius, d2 = du * du + dv * dv;
    if (d2 < r2) {
      float c = 1.f - d2 / r2;
      h += b->amp * c * c;
    }
  }
  return h;
}

// Lattice evaluation: the waves are separable on the 32-texel lattice,
// sin(a_i + b_j) = sin a_i cos b_j + cos a_i sin b_j, so per frame one sin/cos table per wave and
// axis (built by rotation, no sin per entry) and per corner only products. The tables and the
// height cache are shared by every view of a frame (rebuilt when the swell or the map changes).
#define SW_MAXL 256
typedef struct { float sa, ca, sb, cb; } sw_lat_t;
static sw_lat_t sw_ax[K64_SWELL_WAVES][SW_MAXL + 1], sw_ay[K64_SWELL_WAVES][SW_MAXL + 1];
static k64_swell_t sw_last;
static u32 sw_last_w, sw_last_h;
static bool sw_valid;
static sw_pre_t sw_pre;
static float sw_ir2[K64_SWELL_BUMPS];   // 1 / radius^2 per bump (this frame)

static void sw_table(sw_lat_t *t, u32 n, float step, float ph0, bool is_a) {
  float s0, c0, ds, dc;
  k64_sincosf(ph0, &s0, &c0);
  k64_sincosf(step, &ds, &dc);
  for (u32 i = 0; i <= n; i++) {
    if (is_a) { t[i].sa = s0; t[i].ca = c0; } else { t[i].sb = s0; t[i].cb = c0; }
    float sn = s0 * dc + c0 * ds, cn = c0 * dc - s0 * ds;
    s0 = sn; c0 = cn;
  }
}

static float sw_eval_lat(const k64_swell_t *s, int li, int lj) {
  float h = 0.f;
  for (u32 i = 0; i < s->nwaves; i++) {
    const sw_lat_t *a = &sw_ax[i][li], *b = &sw_ay[i][lj];
    h += s->wave[i].amp * (a->sa * b->cb + a->ca * b->sb);
  }
  float u = (float)(li * 32), v = (float)(lj * 32);
  for (u32 i = 0; i < s->nbumps; i++) {
    const k64_swell_bump_t *b = &s->bump[i];
    float du = u - b->u, dv = v - b->v, r = b->radius;
    if (du >= r || du <= -r || dv >= r || dv <= -r) continue;   // outside the square: no multiplies
    float d2 = du * du + dv * dv;
    if (d2 < r * r) {
      float c = 1.f - d2 * sw_ir2[i];
      h += b->amp * c * c;
    }
  }
  return h;
}

// Per frame (and per swell / map): tables and cache; the same state keeps them for the next view.
static u16 sw_stamp;
static void sw_update(const k64_swell_t *s, const k64_plane_t *p) {
  u32 w = p->w < SW_MAXL ? p->w : SW_MAXL, h = p->h < SW_MAXL ? p->h : SW_MAXL;
  bool same = sw_valid && w == sw_last_w && h == sw_last_h;
  if (same) {
    const u32 *x = (const u32 *)s, *y = (const u32 *)&sw_last;
    for (u32 i = 0; i < sizeof *s / 4; i++) if (x[i] != y[i]) { same = false; break; }
  }
  if (same) return;
  sw_last = *s; sw_last_w = w; sw_last_h = h; sw_valid = true;
  sw_prepare(s, &sw_pre);
  for (u32 i = 0; i < s->nbumps; i++) sw_ir2[i] = 1.f / (s->bump[i].radius * s->bump[i].radius);
  for (u32 i = 0; i < s->nwaves; i++) {
    sw_table(sw_ax[i], w, sw_pre.kx[i] * 32.f, sw_pre.ph[i], true);
    sw_table(sw_ay[i], h, sw_pre.ky[i] * 32.f, 0.f, false);
  }
  sw_stamp++;
}

float k64_swell_height(const k64_swell_t *s, float u, float v) {
  sw_pre_t p;
  sw_prepare(s, &p);
  return sw_eval(s, &p, u, v);
}

// Largest |height| the swell can reach (shading range, culling guard).
static float sw_range(const k64_swell_t *s) {
  float a = 0.f;
  for (u32 i = 0; i < s->nwaves; i++) a += k64_fabsf(s->wave[i].amp);
  for (u32 i = 0; i < s->nbumps; i++) a += k64_fabsf(s->bump[i].amp);
  return a;
}

// Heights of the lattice points (32-texel pitch: every cell corner of every level is one),
// direct mapped, valid for one draw.
#define SW_CACHE 1024
typedef struct { s16 i, j; u16 stamp; s16 z; u8 m; } sw_ent_t;   // z: lifted vertex z, m: shade 0..255
static sw_ent_t sw_cache[SW_CACHE];

// Visibility pyramid of a draw with v->vis: level k (k >= 1) cell = any of its 2^k x 2^k
// level-0 cells marked (built once per draw, one load per quadtree node then).
static u8 *vis_lv[K64_PLANE_LODS];
static u32 vis_cap;

static void vis_build(const k64_plane_t *p, const k64_plane_view_t *v) {
  u32 need = 0;
  for (u32 k = 1; k < p->nlod; k++) need += (u32)(p->w >> k) * (p->h >> k);
  if (need > vis_cap) {
    if (vis_lv[1]) k64_free(vis_lv[1]);
    vis_lv[1] = k64_malloc(need);
    vis_cap = need;
  }
  for (u32 k = 1; k < p->nlod; k++) {
    if (k > 1) vis_lv[k] = vis_lv[k - 1] + (u32)(p->w >> (k - 1)) * (p->h >> (k - 1));
    const int w = p->w >> k, h = p->h >> k, sw = p->w >> (k - 1);
    const u8 *s = k == 1 ? v->vis : vis_lv[k - 1];
    const u8 m = k == 1 ? v->vis_bits : 1;
    u8 *d = vis_lv[k];
    for (int y = 0; y < h; y++, s += 2 * sw)
      for (int x = 0; x < w; x++)
        *d++ = ((s[2 * x] | s[2 * x + 1] | s[sw + 2 * x] | s[sw + 2 * x + 1]) & m) != 0;
  }
}

// Whether any level-0 cell under cell (cx, cy) of `level` is marked in v->vis.
static inline bool vis_any(const k64_plane_t *p, const k64_plane_view_t *v, int level, int cx, int cy) {
  const int w = p->w >> level, h = p->h >> level;
  if ((unsigned)cx >= (unsigned)w || (unsigned)cy >= (unsigned)h) return false;
  return level ? vis_lv[level][cy * w + cx] : (v->vis[cy * w + cx] & v->vis_bits);
}

void k64_plane_view_affine(k64_plane_view_t *v, float cu, float cv, float angle, float sx, float sy,
                           float ox, float oy, const s16 clip[4]) {
  float s, c;
  k64_sincosf(angle, &s, &c);
  // screen = R(angle) * diag(sx, sy) * (map - centre) + origin
  float a = c * sx, b = -s * sy, d = s * sx, e = c * sy;
  v->m[0][0] = a; v->m[0][1] = b; v->m[0][2] = ox - a * cu - b * cv;
  v->m[1][0] = d; v->m[1][1] = e; v->m[1][2] = oy - d * cu - e * cv;
  v->m[2][0] = 0; v->m[2][1] = 0; v->m[2][2] = 1;
  v->near = 0.5f; v->far = 2.f;
  v->up[0] = 0; v->up[1] = -(sy < 0 ? -sy : sy);
  v->unit = sx < 0 ? -sx : sx;
  view_init(v, clip);
}

void k64_plane_view_floor(k64_plane_view_t *v, const k64_plane_cam_t *c, const s16 clip[4]) {
  float s, co, rs, rc;
  k64_sincosf(c->yaw, &s, &co);
  k64_sincosf(c->roll, &rs, &rc);
  // forward (s, -co), right (co, s) on the map; d = p - eye
  // W = depth = f . d; lateral = r . d; X = focal * lateral, Y = focal * height (relative to
  // (cx, horizon) * W), then the roll about that point.
  float wr[3] = { s, -co, -(s * c->x - co * c->y) };
  float lr[3] = { co, s, -(co * c->x + s * c->y) };
  for (u32 i = 0; i < 3; i++) {
    float xr = c->focal * lr[i];
    float yr = (i == 2) ? c->focal * c->height : 0.f;
    v->m[0][i] = c->cx * wr[i] + rc * xr - rs * yr;
    v->m[1][i] = c->horizon * wr[i] + rs * xr + rc * yr;
    v->m[2][i] = wr[i];
  }
  v->near = c->near > 0 ? c->near : 8.f;
  v->far = c->far;
  // a texel of height: Y - focal before the roll
  v->up[0] = rs * c->focal;
  v->up[1] = -rc * c->focal;
  v->unit = c->focal;
  view_init(v, clip);
}

bool k64_plane_project(const k64_plane_view_t *v, float u, float vv, float z, float *sx, float *sy,
                       float *scale) {
  float W = v->m[2][0] * u + v->m[2][1] * vv + v->m[2][2];
  if (W < v->near) return false;
  float X = v->m[0][0] * u + v->m[0][1] * vv + v->m[0][2] + z * v->up[0];
  float Y = v->m[1][0] * u + v->m[1][1] * vv + v->m[1][2] + z * v->up[1];
  float r = 1.f / W;
  *sx = X * r; *sy = Y * r;
  if (scale) *scale = v->unit * r;
  return true;
}

bool k64_plane_unproject(const k64_plane_view_t *v, float x, float y, float *u, float *vv) {
  const float (*m)[3] = v->m;
  // adjugate of m times (x, y, 1)
  float a0 = m[1][1] * m[2][2] - m[1][2] * m[2][1], a1 = m[0][2] * m[2][1] - m[0][1] * m[2][2], a2 = m[0][1] * m[1][2] - m[0][2] * m[1][1];
  float b0 = m[1][2] * m[2][0] - m[1][0] * m[2][2], b1 = m[0][0] * m[2][2] - m[0][2] * m[2][0], b2 = m[0][2] * m[1][0] - m[0][0] * m[1][2];
  float c0 = m[1][0] * m[2][1] - m[1][1] * m[2][0], c1 = m[0][1] * m[2][0] - m[0][0] * m[2][1], c2 = m[0][0] * m[1][1] - m[0][1] * m[1][0];
  float qu = a0 * x + a1 * y + a2, qv = b0 * x + b1 * y + b2, qw = c0 * x + c1 * y + c2;
  if (qw == 0.f) return false;
  float pu = qu / qw, pv = qv / qw;
  float W = m[2][0] * pu + m[2][1] * pv + m[2][2];
  if (W <= 0.f) return false;
  *u = pu; *vv = pv;
  return true;
}

int k64_plane_cell(const k64_plane_t *p, int level, int cx, int cy) {
  int w = p->w >> level, h = p->h >> level;
  if ((unsigned)cx >= (unsigned)w || (unsigned)cy >= (unsigned)h) {
    if (p->over == K64_PLANE_OVER_NONE) return -1;
    if (p->over == K64_PLANE_OVER_TILE) return p->over_tile[level];
    cx %= w; if (cx < 0) cx += w;
    cy %= h; if (cy < 0) cy += h;
  }
  return p->map[level][cy * w + cx];
}

// ---- drawing ----
// The CPU walks the quadtree and picks the cells; kgfx (RSP) transforms their corners through
// the view (the homography as a 4 x 4 matrix), clips them (near plane, guard band) and sets up
// the perspective-correct triangles. Per cell the CPU writes 4 vertices and, when the tile
// changes, a 3-command load (raw RDP in the list).
// Half-plane a u + b v + c >= 0 in map space.
typedef struct { float a, b, c; } hp_t;
typedef struct { float u, v; } pt_t;

#define MAXP 12
// Sutherland-Hodgman against one half-plane; returns the new count.
static int clip_poly(pt_t *out, const pt_t *in, int n, const hp_t *h) {
  int m = 0;
  for (int i = 0; i < n; i++) {
    const pt_t *p = &in[i], *q = &in[(i + 1) % n];
    float dp = h->a * p->u + h->b * p->v + h->c, dq = h->a * q->u + h->b * q->v + h->c;
    if (dp >= 0) out[m++] = *p;
    if ((dp >= 0) != (dq >= 0) && m < MAXP) {
      float t = dp / (dp - dq);
      out[m].u = p->u + (q->u - p->u) * t;
      out[m].v = p->v + (q->v - p->v) * t;
      m++;
    }
    if (m >= MAXP) break;
  }
  return m;
}

#define PL_CELLS 192    // cells per kgfx list (more: the list is run and a new one started)
#define PL_GROUP 4      // cells per VTX command (16 vertices: slots 0..15 under every TRI variant)
// Two buffer sets: the CPU fills one while the RSP runs the list of the other.
typedef struct {
  k64_vtx_t vtx[PL_CELLS * 4] K64_ALIGN(16);
  k64_mtxfx_t mtx K64_ALIGN(16);
  k64_viewport_t vp K64_ALIGN(16);
  u64 load[PL_CELLS * 3];
  u64 list[PL_CELLS * 3 + 32];
  u64 rdp[16];      // the draw's RDP state (first list) or the scissor back (last list)
} pl_buf_t;
static pl_buf_t pl_buf[2] K64_ALIGN(16);
static u32 pl_set;      // the set being filled (the other one may be in flight)
static bool pl_busy;    // a list is in flight
#define PB (&pl_buf[pl_set])
static u16 pl_tile[PL_GROUP];

void k64_plane_wait(void) {
  if (!pl_busy) return;
  u32 t0 = k64_count();
  k64_kgfx_wait();
  k64_plane_stats.wait_us += K64_US(k64_count() - t0);
  pl_busy = false;
}

typedef struct {
  const k64_plane_t *p;
  const k64_plane_view_t *v;
  hp_t cull[6];     // near, far, x0, x1, y0, y1 (the visible region)
  int cur_tile;     // tile in TMEM (-1 none)
  s32 ou, ov;       // map origin of the vertex coordinates (s16 range around it)
  const k64_swell_t *sw;   // the view's swell (NULL: flat)
  float range;      // sw_range
  u32 ncell, nload, group;
  u32 mset;         // the set holding this draw's matrix / viewport
  k64_kgfx_list_t l;
} pctx_t;

static void hp_row(hp_t *h, const float r[3], float k, const float w[3]) {   // r - k w
  h->a = r[0] - k * w[0]; h->b = r[1] - k * w[1]; h->c = r[2] - k * w[2];
}
static void hp_neg(hp_t *h, const float r[3], float k, const float w[3]) {   // k w - r
  h->a = k * w[0] - r[0]; h->b = k * w[1] - r[1]; h->c = k * w[2] - r[2];
}
static void make_planes(hp_t *h, const k64_plane_view_t *v, float g) {
  const float one[3] = { 0, 0, 1 };
  hp_row(&h[0], v->m[2], v->near, one);                 // W - near
  hp_neg(&h[1], v->m[2], v->far, one);                  // far - W
  hp_row(&h[2], v->m[0], v->clip[0] - g, v->m[2]);      // X - x0 W
  hp_neg(&h[3], v->m[0], v->clip[2] + g, v->m[2]);      // x1 W - X
  hp_row(&h[4], v->m[1], v->clip[1] - g, v->m[2]);      // Y - y0 W
  hp_neg(&h[5], v->m[1], v->clip[3] + g, v->m[2]);      // y1 W - Y
}

static inline float hp_eval(const hp_t *h, float u, float v) { return h->a * u + h->b * v + h->c; }

// Vertex colours in use (depth cue or swell shading).
static inline bool shaded(const k64_plane_view_t *v) {
  return (v->flags & K64_PLANE_CUE) || (v->swell && v->swell->shade > 0.f);
}

static void list_start(pctx_t *c) {
  pl_buf_t *b = PB;
  if (c->mset != pl_set) {   // a new set in the middle of a draw: the view goes with it
    b->mtx = pl_buf[c->mset].mtx;
    b->vp = pl_buf[c->mset].vp;
    k64_dcache_writeback(&b->mtx, sizeof b->mtx);
    k64_dcache_writeback(&b->vp, sizeof b->vp);
    c->mset = pl_set;
  }
  k64_kgfx_begin(&c->l, b->list, K64_ARRAY_LEN(b->list));
  k64_kgfx_viewport(&c->l, &b->vp);
  k64_kgfx_mtx(&c->l, &b->mtx);
  k64_kgfx_geommode(&c->l, shaded(c->v) ? K64_TRI_TEX | K64_TRI_SHADE : K64_TRI_TEX, 0,
                    K64_KGFX_NO_FAR_CLIP);
  c->ncell = c->nload = c->group = 0;
}

// The pending group: one VTX for its vertices, then per cell the tile load (if another tile)
// and its two triangles.
static void group_flush(pctx_t *c) {
  if (!c->group) return;
  u32 first = c->ncell - c->group;
  k64_kgfx_vtx(&c->l, &PB->vtx[first * 4], c->group * 4, 0);
  for (u32 i = 0; i < c->group; i++) {
    int tile = pl_tile[i];
    if (tile != c->cur_tile) {
      c->cur_tile = tile;
      u64 *ld = &PB->load[c->nload];
      ld[0] = k64_rdpc_sync_load();
      // 32 x 32 CI8 = 512 16-bit texels in one LOAD_BLOCK; 4 TMEM words per row
      ld[1] = k64_rdpc_tex_image(K64_FMT_RGBA, K64_SIZ_16, 1, K64_PHYS(c->p->tiles + (u32)tile * K64_PLANE_TILE_BYTES));
      ld[2] = k64_rdpc_load_block(7, 0, 0, 512, 2048 / 4);
      k64_kgfx_rdp(&c->l, ld, 24);
      c->nload += 3;
      k64_plane_stats.loads++;
    }
    u32 s = i * 4;
    k64_kgfx_tri2(&c->l, s, s + 1, s + 2, s, s + 2, s + 3);
    k64_plane_stats.tris += 2;
  }
  c->group = 0;
}

// Runs the list without waiting for it (after the one in flight, which used the other set),
// then goes on in the other set. last: the draw's end, the full-surface scissor goes in too.
static void list_run(pctx_t *c, bool last) {
  group_flush(c);
  pl_buf_t *b = PB;
  if (last) {
    b->rdp[14] = k64_rdpc_sync_pipe();
    b->rdp[15] = k64_rdpc_scissor(0, 0, k64_rdps.att_w * 4, k64_rdps.att_h * 4);
    k64_dcache_writeback(&b->rdp[14], 16);
    k64_kgfx_rdp(&c->l, &b->rdp[14], 16);
  }
  k64_kgfx_end(&c->l);
  k64_dcache_writeback(b->vtx, c->ncell * 4 * sizeof b->vtx[0]);
  if (c->nload) k64_dcache_writeback(b->load, c->nload * 8);
  k64_plane_wait();
  k64_kgfx_run(&c->l);
  pl_busy = true;
  k64_plane_stats.lists++;
  pl_set ^= 1;
  if (!last) list_start(c);
}

// Depth cue colour of the vertex at map point (u, v): cue[] at W / cue_w, linearly.
static void cue_vtx(const k64_plane_view_t *v, k64_vtx_t *q, float u, float vv) {
  float W = v->m[2][0] * u + v->m[2][1] * vv + v->m[2][2];
  float t = W / v->cue_w;
  u32 c;
  if (t <= 0.f) c = v->cue[0];
  else if (t >= (float)(v->ncue - 1)) c = v->cue[v->ncue - 1];
  else {
    int i = (int)t;
    u32 f = (u32)((t - (float)i) * 256.f), a = v->cue[i], b = v->cue[i + 1];
    c = 0;
    for (int k = 0; k < 32; k += 8) {
      u32 x = (a >> k) & 255, y = (b >> k) & 255;
      c |= ((x * (256 - f) + y * f) >> 8) << k;
    }
  }
  q->r = (u8)(c >> 24); q->g = (u8)(c >> 16); q->b = (u8)(c >> 8); q->a = (u8)c;
}

static void draw_cell(pctx_t *c, int level, int cx, int cy) {
  int tile = k64_plane_cell(c->p, level, cx, cy);
  if (tile < 0) return;
  s32 sz = K64_PLANE_TILE << level;
  s32 x0 = cx * sz - c->ou, y0 = cy * sz - c->ov;
  if (x0 < -32000 || y0 < -32000 || x0 + sz > 32000 || y0 + sz > 32000) return;   // past the s16 range
  if (c->ncell == PL_CELLS) list_run(c, false);
  k64_vtx_t *q = &PB->vtx[c->ncell * 4];
  const s16 e = K64_PLANE_TILE << 5;   // s10.5
  q[0] = (k64_vtx_t){ .x = (s16)x0,        .y = (s16)y0,        .s = 0, .t = 0 };
  q[1] = (k64_vtx_t){ .x = (s16)(x0 + sz), .y = (s16)y0,        .s = e, .t = 0 };
  q[2] = (k64_vtx_t){ .x = (s16)(x0 + sz), .y = (s16)(y0 + sz), .s = e, .t = e };
  q[3] = (k64_vtx_t){ .x = (s16)x0,        .y = (s16)(y0 + sz), .s = 0, .t = e };
  if (c->v->flags & K64_PLANE_CUE)
    for (int i = 0; i < 4; i++) cue_vtx(c->v, &q[i], (float)(q[i].x + c->ou), (float)(q[i].y + c->ov));
  else if (shaded(c->v))
    for (int i = 0; i < 4; i++) q[i].r = q[i].g = q[i].b = q[i].a = 255;
  if (c->sw) {   // lift the corners (lattice index of corner i: (cx + dx) << level)
    const float sh = c->sw->shade;
    for (int i = 0; i < 4; i++) {
      int li = (cx + (i == 1 || i == 2)) << level, lj = (cy + (i >= 2)) << level;
      sw_ent_t *e = &sw_cache[(u32)(li * 7 + lj * 131 + (li >> 5) * 29) & (SW_CACHE - 1)];
      if (e->stamp != sw_stamp || e->i != li || e->j != lj) {
        e->stamp = sw_stamp; e->i = (s16)li; e->j = (s16)lj;
        float h = (li >= 0 && lj >= 0 && li <= (int)sw_last_w && lj <= (int)sw_last_h)
                    ? sw_eval_lat(c->sw, li, lj)
                    : sw_eval(c->sw, &sw_pre, (float)(li * 32), (float)(lj * 32));
        e->z = (s16)k64_floori(h * SW_ZS + 0.5f);
        if (sh > 0.f) {   // crests keep the texture's colour, troughs go darker
          float t = (h + c->range) * (0.5f / c->range);
          t = t < 0.f ? 0.f : t > 1.f ? 1.f : t;
          e->m = (u8)(u32)((1.f - sh * 0.5f * (1.f - t)) * 255.f);
        }
      }
      q[i].z = e->z;
      if (sh > 0.f) {
        u32 m = e->m;
        if (c->v->flags & K64_PLANE_CUE) {
          q[i].r = (u8)(q[i].r * m >> 8); q[i].g = (u8)(q[i].g * m >> 8); q[i].b = (u8)(q[i].b * m >> 8);
        } else q[i].r = q[i].g = q[i].b = (u8)m;
      }
    }
  }
  pl_tile[c->group++] = (u16)tile;
  c->ncell++;
  k64_plane_stats.cells++;
  if (c->group == PL_GROUP) group_flush(c);
}

// Quadtree: cell (cx, cy) of `level` (its size 32 << level texels).
static void walk(pctx_t *c, int level, int cx, int cy) {
  const k64_plane_view_t *v = c->v;
  float sz = (float)(K64_PLANE_TILE << level);
  float cu[4] = { cx * sz, (cx + 1) * sz, (cx + 1) * sz, cx * sz };
  float cv[4] = { cy * sz, cy * sz, (cy + 1) * sz, (cy + 1) * sz };
  // with vis: marked cells are in view already (e.g. crossed by the rays), no half-plane test
  if (v->vis) {
    if (!vis_any(c->p, v, level, cx, cy)) return;
  } else for (int k = 0; k < 6; k++) {   // outside one of the culling half-planes at all four corners
    const hp_t *h = &c->cull[k];
    if (hp_eval(h, cu[0], cv[0]) < 0 && hp_eval(h, cu[1], cv[1]) < 0 && hp_eval(h, cu[2], cv[2]) < 0 &&
        hp_eval(h, cu[3], cv[3]) < 0) return;
  }
  if (c->p->over == K64_PLANE_OVER_NONE) {
    int w = c->p->w >> level, h = c->p->h >> level;
    if (cx < 0 || cy < 0 || cx >= w || cy >= h) return;
  }
  if (level > 0) {
    bool split = false;
    float sx[4], sy[4];
    for (int i = 0; i < 4 && !split; i++) {
      float W = v->m[2][0] * cu[i] + v->m[2][1] * cv[i] + v->m[2][2];
      if (W < v->near) { split = true; break; }
      float r = 1.f / W;
      sx[i] = (v->m[0][0] * cu[i] + v->m[0][1] * cv[i] + v->m[0][2]) * r;
      sy[i] = (v->m[1][0] * cu[i] + v->m[1][1] * cv[i] + v->m[1][2]) * r;
    }
    if (!split) {
      // the longest edge on screen, in pixels per tile texel
      float lim = v->detail * K64_PLANE_TILE;
      lim *= lim;
      for (int i = 0; i < 4 && !split; i++) {
        int j = (i + 1) & 3;
        float dx = sx[j] - sx[i], dy = sy[j] - sy[i];
        if (dx * dx + dy * dy > lim) split = true;
      }
    }
    if (split) {
      walk(c, level - 1, cx * 2, cy * 2);
      walk(c, level - 1, cx * 2 + 1, cy * 2);
      walk(c, level - 1, cx * 2, cy * 2 + 1);
      walk(c, level - 1, cx * 2 + 1, cy * 2 + 1);
      return;
    }
  }
  draw_cell(c, level, cx, cy);
}

// The view as kgfx's matrix: vertex (u - ou, v - ov, 0, 1) -> clip (x, y, z, w) with
// screen = viewport(x / w, y / w) equal to the plane's (X / W, Y / W), z = W - 2 near (inside
// -w..w exactly when W >= near: kgfx's near clip is the plane's), w = W. Everything is scaled by
// one factor (a homography is up to scale) so that the fixed-point matrix keeps its precision.
static void view_matrix(const k64_plane_view_t *v, s32 ou, s32 ov) {
  float hw = k64_rdps.att_w * 0.5f, hh = k64_rdps.att_h * 0.5f;
  float row[4][3];
  for (u32 i = 0; i < 3; i++) {
    float w = v->m[2][i], X = v->m[0][i], Y = v->m[1][i];
    row[0][i] = (X - hw * w) / hw;
    row[1][i] = (hh * w - Y) / hh;
    row[2][i] = w;
    row[3][i] = w;
  }
  row[2][2] -= 2.f * v->near;
  float big = 0;
  float r[4][3];
  for (u32 k = 0; k < 4; k++) {
    r[k][0] = row[k][0];
    r[k][1] = row[k][1];
    r[k][2] = row[k][0] * ou + row[k][1] * ov + row[k][2];
    for (u32 i = 0; i < 3; i++) {
      float a = k64_fabsf(r[k][i]);
      if (a > big) big = a;
    }
  }
  float f = big > 0 ? 4096.f / big : 1.f;
  k64_mat4_t m = { 0 };
  for (u32 k = 0; k < 4; k++) {
    m.m[0][k] = r[k][0] * f;
    m.m[1][k] = r[k][1] * f;
    m.m[2][k] = 0;
    m.m[3][k] = r[k][2] * f;
  }
  if (v->swell) {   // height z (SW_ZS units per texel) moves the screen point by up, W unchanged
    m.m[2][0] = v->up[0] / hw * f * (1.f / SW_ZS);
    m.m[2][1] = -v->up[1] / hh * f * (1.f / SW_ZS);
  }
  pl_buf_t *b = PB;
  k64_mtx_to_fixed(&b->mtx, &m);
  k64_viewport_set(&b->vp, k64_rdps.att_w, k64_rdps.att_h);
  // W of the visible part runs from near to far (times f): its normalisation
  float n = v->near * f, fa = v->far * f;
  if (fa <= n) fa = n * 2.f;
  k64_viewport_wnorm(&b->vp, n, fa);
  k64_dcache_writeback(&b->mtx, sizeof b->mtx);
  k64_dcache_writeback(&b->vp, sizeof b->vp);
}

void k64_plane_draw(const k64_plane_t *p, const k64_plane_view_t *v) {
  pctx_t c;
  c.p = p;
  c.v = v;
  c.cur_tile = -1;
  c.sw = v->swell;
  float guard = 1.f;
  if (c.sw) {   // lifted corners move on screen: widen the culling by the largest lift (at the bottom edge)
    c.range = sw_range(c.sw);
    if (c.range < 0.01f) c.range = 0.01f;
    sw_update(c.sw, p);
    float u, vv, wb = v->near;
    if (k64_plane_unproject(v, (v->clip[0] + v->clip[2]) * 0.5f, (float)v->clip[3] - 1.f, &u, &vv)) {
      wb = v->m[2][0] * u + v->m[2][1] * vv + v->m[2][2];
      if (wb < v->near) wb = v->near;
    }
    guard += c.range * (k64_fabsf(v->up[0]) + k64_fabsf(v->up[1])) / wb;
    if (guard > 96.f) guard = 96.f;
  }
  make_planes(c.cull, v, guard);
  k64_plane_stats = (k64_plane_stats_t){ 0 };

  // the visible region: a big square (the map with OVER_NONE) cut by the six half-planes
  pt_t a[MAXP], b[MAXP];
  float big = 1.0e6f;
  float x0 = -big, y0 = -big, x1 = big, y1 = big;
  if (p->over == K64_PLANE_OVER_NONE || v->vis) { x0 = 0; y0 = 0; x1 = p->w * 32.f; y1 = p->h * 32.f; }
  a[0] = (pt_t){ x0, y0 }; a[1] = (pt_t){ x1, y0 }; a[2] = (pt_t){ x1, y1 }; a[3] = (pt_t){ x0, y1 };
  int n = 4;
  pt_t *q = a;
  for (int k = 0; k < 6 && n >= 3; k++) {
    n = clip_poly(q == a ? b : a, q, n, &c.cull[k]);
    q = q == a ? b : a;
  }
  if (n < 3) return;
  float bu0 = q[0].u, bv0 = q[0].v, bu1 = bu0, bv1 = bv0;
  for (int i = 1; i < n; i++) {
    if (q[i].u < bu0) bu0 = q[i].u;
    if (q[i].u > bu1) bu1 = q[i].u;
    if (q[i].v < bv0) bv0 = q[i].v;
    if (q[i].v > bv1) bv1 = q[i].v;
  }
  c.ou = k64_floori((bu0 + bu1) * (0.5f / 32.f)) * 32;
  c.ov = k64_floori((bv0 + bv1) * (0.5f / 32.f)) * 32;
  c.mset = pl_set;
  view_matrix(v, c.ou, c.ov);
  list_start(&c);

  // RDP state, first in the list (the CPU stream is not touched: a list may be in flight):
  // 1-cycle textured, perspective, TLUT at TMEM 0x800, tile 0 = the 32 x 32 CI8 tile at TMEM 0
  // (clamped), tile 7 = the load descriptor.
  const bool fog = (v->flags & K64_PLANE_FOG) && (v->flags & K64_PLANE_CUE);
  u64 om = (fog ? K64_OM_1C_FOG_SHADE : K64_OM_1C_OPAQUE) | K64_OM_PERSP_TEX | K64_OM_TLUT;
  if (v->flags & K64_PLANE_FILTER) om |= K64_OM_SAMPLE_BILINEAR;
  u64 cc = fog ? K64_CC_FOG_TEX_SHADE : shaded(v) ? K64_CC_TEX_SHADE : K64_CC_TEX;
  u64 *r = PB->rdp;
  *r++ = k64_rdpc_sync_pipe();
  *r++ = k64_rdpc_other_modes(om);
  *r++ = k64_rdpc_combine(cc);
  *r++ = k64_rdpc_scissor(v->clip[0] * 4, v->clip[1] * 4, v->clip[2] * 4, v->clip[3] * 4);
  *r++ = k64_rdpc_sync_tile();
  *r++ = k64_rdpc_sync_load();
  *r++ = k64_rdpc_tex_image(K64_FMT_RGBA, K64_SIZ_16, 1, K64_PHYS(p->tlut));
  *r++ = k64_rdpc_set_tile(K64_FMT_RGBA, K64_SIZ_4, 0, 0x100, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0);
  *r++ = k64_rdpc_load_tlut(7, 0, 255);
  *r++ = k64_rdpc_sync_tile();
  *r++ = k64_rdpc_set_tile(K64_FMT_RGBA, K64_SIZ_16, 0, 0, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0);
  *r++ = k64_rdpc_set_tile(K64_FMT_CI, K64_SIZ_8, 4, 0, 0, 0, 1, 0, 5, 0, 1, 0, 5, 0);
  *r++ = k64_rdpc_tile_size(0, 0, 0, 31 * 4, 31 * 4);
  if (fog) *r++ = k64_rdpc_fog_color(v->fog_color);
  u32 nb = (u32)((u8 *)r - (u8 *)PB->rdp);
  k64_dcache_writeback(PB->rdp, nb);
  k64_kgfx_rdp(&c.l, PB->rdp, nb);
  k64_rdps.other_modes = om;
  k64_rdps.combine = cc;

  if (v->vis) vis_build(p, v);
  const int top = p->nlod - 1;
  const float tsz = (float)(K64_PLANE_TILE << top);
  int cx0 = k64_floori(bu0 / tsz), cx1 = k64_floori(bu1 / tsz);
  int cy0 = k64_floori(bv0 / tsz), cy1 = k64_floori(bv1 / tsz);
  for (int cy = cy0; cy <= cy1; cy++)
    for (int cx = cx0; cx <= cx1; cx++) walk(&c, top, cx, cy);
  list_run(&c, true);   // ends with the scissor back to the full surface
  k64_rdps.prim_pending = k64_rdps.tile_pending = k64_rdps.load_pending = true;
  if (!(v->flags & K64_PLANE_ASYNC)) k64_plane_wait();
}

void k64_pal_cycle(u16 *tlut, u32 first, u32 count, int step) {
  if (count < 2) return;
  step %= (int)count;
  if (step < 0) step += count;
  if (!step) return;
  u16 tmp[256];
  for (u32 i = 0; i < count; i++) tmp[(i + step) % count] = tlut[first + i];
  for (u32 i = 0; i < count; i++) tlut[first + i] = tmp[i];
  k64_dcache_writeback(tlut + first, count * 2);
}
