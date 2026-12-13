// Demo 70 — the chapel of the N64 Megatextures Tech Demo on the SDK (k64/megatex.h surface
// mode, docs/MEGATEX.md).
//
// Scene and images: "N64 Megatextures Tech Demo" by James Lambert (youtube.com/@JamesLambert),
// stained glass by Caitlyn (caitlingcooke.art) and Jeff (jtn191); N64brew Game Jam 2023,
// https://github.com/lambertjamesd/n64brew2023 (MIT, (c) 2023 James D. Lambert),
// https://teamultrarare.itch.io/n64-megatextures-tech-demo. This demo reimplements the renderer
// on the SDK (no code of theirs); the assets are read at build time from a checkout of that
// repo (K64_CHAPEL_SRC) and never stored here.
//
// bake_chapel.py packs the scene's 18 images into a 4096^2 atlas (CI8 megatexture, 32x32-texel
// pages, 8 levels) and lists the 108 flat surfaces: texture-to-world map, convex polygons in
// atlas texels, sort group. Each frame k64_megatex_update_surfs picks the quadtree nodes of every
// front-facing surface; every node draws the surface's polygons clipped to its square with its
// page (or a coarser resident one while it streams). No Z buffer, as in the original: surfaces
// are drawn by sort group (negative groups in file order, the others far to near inside a group).
// The camera tours the nave; the stick takes over (stick: walk / turn, C: look up / down /
// strafe), A pauses, B tints nodes by page level, Z drops every page.
//
// Self-test: atlas format, a converged view of the altar (all pages resident, nothing left to
// load, the picture covers the screen).
#include <k64/k64.h>
#include <k64/megatex.h>

typedef struct {
  s16 group;              // sort group
  u16 first, count;       // polygons in chapel_poly
  k64_vec3_t lo, hi;      // world box
} chapel_surf_t;
typedef struct {
  u16 first, n;           // vertices in chapel_uv (atlas texels), convex
  float s0, t0, s1, t1;   // texel box
} chapel_poly_t;
#include "chapel_surfs.h"

#if defined(CHAPEL_SD)
// SD card (70_chapel_sd): the page pyramid is chapel.k64mt in any folder of the card (kestrel64:
// the ROM's folder is the card, the bake sits in assets/), read through the megatex read hook.
#include <k64/sd.h>
static k64_sdfile_t atlas;
static bool sd_page(void *ctx, void *dst, u32 off, u32 len) { return k64_sd_pread(ctx, dst, off, len) == len; }
// Copied into cart SDRAM at boot (k64_sd_load_cart): then the pages come by the PI queue like
// the ROM build. 0 = did not fit, read each page from the card through the hook instead.
static const void *chapel_sd;
#define chapel chapel_sd
#elif defined(CHAPEL_RGBA16)
extern u8 chapel16[];                   // ROM: page pyramid, RGBA16 (no TLUT per page)
#define chapel chapel16
#elif defined(CHAPEL_PACK)
extern u8 chapelz[];                    // ROM: page pyramid, LZ4 per page (~0.4x)
#define chapel chapelz
#else
extern u8 chapel[];                     // ROM: page pyramid (PI address)
#endif

// 320x240 (70_chapel) or 640x480 interlaced (70_chapel_hi, CHAPEL_HI: the original's Expansion Pak mode)
#ifdef CHAPEL_HI
#define W 640
#ifdef CHAPEL_FIELD
#define H 240                           // per-field rendering: one 640x240 field per frame, 480i shown
#define FIELDS 1
#else
#define H 480
#endif
#ifdef CHAPEL_RGBA16
#define SLOTS 1152                      // 2.7 MB of RGBA16 pages
#else
#define SLOTS 1536                      // 2.7 MB of CI8 pages (the original: 2048 x 2 KB)
#endif
#define MAXN 1024
#define VMAX 20480                      // vertices per frame
#define LMAX 40960                      // list words per frame
#else
#define W 320
#define H 240
#define SLOTS 384
#define MAXN 640
#define VMAX 12288                      // vertices per frame
#define LMAX 24576                      // list words per frame
#endif
#ifndef FIELDS
#define FIELDS 0
#define DH H                            // displayed lines (aspect, texture detail)
#else
#define DH 480
#endif
#define FOV (70.f * K64_PI / 180.f)
#define ZNEAR 5.f
#define ZFAR 4000.f
#define BATCH 32                        // kgfx vertex cache

static k64_megatex_t mt;
static k64_viewport_t vp[2] K64_ALIGN(16);  // per field (CHAPEL_FIELD), else both the same
// Two of each: the CPU records frame N+1 while the RCP draws frame N.
static k64_mtxfx_t mtx[2] K64_ALIGN(16);
static u64 (*list_buf)[LMAX];             // [2], heap (too big for bank 0 at 640x480)
static k64_vtx_t (*vbuf)[VMAX];         // [2], heap
static k64_kgfx_list_t lists[2];
// Per-node output of each list (CHAPEL_NOCACHE: off): a node that the last record also drew,
// with the same square in its page and the same colour, copies its vertices and commands
// from the other buffer (the RCP only reads it) instead of clipping its polygons again.
// The page bind is not part of it (emitted per frame).
typedef struct {
  u32 k0, k1;                           // x << 16 | y, surf << 8 | level
  s16 s0, t0, size; u16 ntri;
  u32 rgba;
  u16 v0, nv;                           // vertices in vbuf[b]
  u32 w0, nw;                           // command words in list_buf[b] (VTX + TRI)
} ncache_t;
#define NHASH 2048                      // power of two, > 2 x MAXN
static ncache_t ncache[2][MAXN];
static u16 nhash[2][NHASH];             // entry index + 1, 0 = empty
static u32 nhits;
static k64_mat4_t proj;
static u16 order[CHAPEL_SURFS];
// No Z buffer, as the original: its triangles carry Z but its other modes never compare or
// update it (no Z image is set). CHAPEL_ZBUF adds one (draw order still sorted).
#ifndef CHAPEL_ZBUF
#define CHAPEL_ZMAT K64_MAT_NOZ
static u16 *const zbuf = 0;
#else
#define CHAPEL_ZMAT 0
static u16 *zbuf;
#endif
static bool tint;
// Field the self-test draws (-1: the one the VI shows): its three records must see the same one.
static int test_field = -1;
static u32 ntris, nverts, nclipped;

static const u8 level_tint[8][3] = {
  { 255, 255, 255 }, { 255, 160, 160 }, { 160, 255, 160 }, { 160, 160, 255 },
  { 255, 255, 140 }, { 255, 140, 255 }, { 140, 255, 255 }, { 200, 200, 200 },
};

// Draw order: negative sort groups as baked (the table is sorted by group), the others by
// group, then far to near by the box corner furthest along the view direction (on the floor
// plane), like the original renderer.
static void sort_surfaces(k64_vec3_t fwd) {
  static float key[CHAPEL_SURFS];
  float fl = k64_sqrtf(fwd.x * fwd.x + fwd.z * fwd.z);
  float fx = fl > 0.f ? fwd.x / fl : 0.f, fz = fl > 0.f ? fwd.z / fl : 1.f;
  u32 n = 0;
  for (u32 i = 0; i < CHAPEL_SURFS; i++) {
    const chapel_surf_t *s = &chapel_surf[i];
    float x = fx > 0.f ? s->hi.x : s->lo.x, z = fz > 0.f ? s->hi.z : s->lo.z;
    key[i] = s->group < 0 ? (float)i - 1e9f : (float)s->group * 1e5f - (x * fx + z * fz);
    u32 j = n++;
    for (; j > 0 && key[order[j - 1]] > key[i]; j--) order[j] = order[j - 1];
    order[j] = (u16)i;
  }
}

typedef struct { float s, t; } st_t;

static s16 rnd(float f) { return (s16)(f < 0.f ? f - 0.5f : f + 0.5f); }

// The baked vertices in world space, rounded once (x << 16 | y, z << 16): unclipped polygons
// copy them.
static u32 wpos[CHAPEL_VERTS][2];
static bool poly_rect[CHAPEL_POLYS], poly_ccw[CHAPEL_POLYS];
static float edge[CHAPEL_VERTS][3];     // edge from vertex v to the next: inner half-plane

static void init_wpos(void) {
  for (u32 si = 0; si < CHAPEL_SURFS; si++) {
    const k64_megatex_surf_t *ms = &chapel_mt[si];
    const chapel_surf_t *cs = &chapel_surf[si];
    for (u32 pi = cs->first; pi < cs->first + cs->count; pi++)
      for (u32 v = chapel_poly[pi].first; v < chapel_poly[pi].first + chapel_poly[pi].n; v++) {
        float s = chapel_uv[v][0], t = chapel_uv[v][1];
        wpos[v][0] = (u32)(u16)rnd(ms->o.x + s * ms->ds.x + t * ms->dt.x) << 16 |
                     (u16)rnd(ms->o.y + s * ms->ds.y + t * ms->dt.y);
        wpos[v][1] = (u32)(u16)rnd(ms->o.z + s * ms->ds.z + t * ms->dt.z) << 16;
      }
  }
  // quads whose corners sit on their texel box (to 1/64 texel): clipping one to a node box
  // is clamping its corners, no edge intersections
  for (u32 pi = 0; pi < CHAPEL_POLYS; pi++) {
    const chapel_poly_t *p = &chapel_poly[pi];
    u32 corners = 0;
    for (u32 v = 0; p->n == 4 && v < 4; v++) {
      float s = chapel_uv[p->first + v][0], t = chapel_uv[p->first + v][1];
      bool sl = k64_fabsf(s - p->s0) < 1.f / 64, sh = k64_fabsf(s - p->s1) < 1.f / 64;
      bool tl = k64_fabsf(t - p->t0) < 1.f / 64, th = k64_fabsf(t - p->t1) < 1.f / 64;
      if ((sl || sh) && (tl || th)) corners |= 1u << ((sh ? 1 : 0) | (th ? 2 : 0));
    }
    poly_rect[pi] = corners == 15;
    // inner side of each edge (convex polygon): a * s + b * t + c >= 0, either winding
    float area = 0.f;
    for (u32 v = 0; v < p->n; v++) {
      const float *a = chapel_uv[p->first + v], *b = chapel_uv[p->first + (v + 1 == p->n ? 0 : v + 1)];
      area += a[0] * b[1] - b[0] * a[1];
    }
    poly_ccw[pi] = area > 0.f;
    for (u32 v = 0; v < p->n; v++) {
      const float *a = chapel_uv[p->first + v], *b = chapel_uv[p->first + (v + 1 == p->n ? 0 : v + 1)];
      float ea = a[1] - b[1], eb = b[0] - a[0];
      if (!poly_ccw[pi]) { ea = -ea; eb = -eb; }
      edge[p->first + v][0] = ea;
      edge[p->first + v][1] = eb;
      edge[p->first + v][2] = -(ea * a[0] + eb * a[1]);
    }
  }
}

// Whether convex polygon p holds the whole box [x0, x1] x [y0, y1].
static bool poly_holds(const chapel_poly_t *p, float x0, float y0, float x1, float y1) {
  for (u32 v = 0; v < p->n; v++) {
    const float *e = edge[p->first + v];
    // the box corner furthest outside this edge
    float s = e[0] > 0.f ? x0 : x1, t = e[1] > 0.f ? y0 : y1;
    if (e[0] * s + e[1] * t + e[2] < 0.f) return false;
  }
  return true;
}

// Clips polygon p (n points) against s >= c (sign 1) or s <= c (sign -1) on axis `ax`
// (inlined per call site: constant axis and sign).
static inline __attribute__((always_inline)) u32 clip_axis(const st_t *p, u32 n, st_t *o, int ax, float c, float sign) {
  u32 m = 0;
  for (u32 i = 0; i < n; i++) {
    const st_t *a = &p[i], *b = &p[i + 1 == n ? 0 : i + 1];
    float da = ((ax ? a->t : a->s) - c) * sign, db = ((ax ? b->t : b->s) - c) * sign;
    if (da >= 0.f) o[m++] = *a;
    if ((da >= 0.f) != (db >= 0.f)) {
      float f = da / (da - db);
      o[m].s = a->s + (b->s - a->s) * f;
      o[m].t = a->t + (b->t - a->t) * f;
      m++;
    }
  }
  return m;
}

// Records list `b` for the nodes of the last update. CPU only (no RDP commands), so it may
// run while the RCP still draws the other list.
static void record(u32 b, const k64_mat4_t *viewproj) {
  k64_tex_tmem_forget();
  k64_rmode_forget();
  k64_vtx_t *vb = vbuf[b];
  u32 nv = 0;
  k64_mtx_to_fixed(&mtx[b], viewproj);
  k64_dcache_writeback(&mtx[b], sizeof mtx[b]);
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf[b], LMAX);
  k64_kgfx_viewport(&l, &vp[FIELDS ? (test_field >= 0 ? (u32)test_field : k64_display_field()) : 0]);
  k64_kgfx_mtx(&l, &mtx[b]);
  ntris = nclipped = nhits = 0;
  u32 bound = K64_MEGATEX_NONE;
  ncache_t *nc = ncache[b];
  const ncache_t *pc = ncache[b ^ 1];
  const k64_vtx_t *pvb = vbuf[b ^ 1];
  const u64 *plw = list_buf[b ^ 1];
  u32 nn = 0;
  for (u32 h = 0; h < NHASH; h++) nhash[b][h] = 0;
  for (u32 i = 0; i < mt.nnodes; i++) {
    const k64_megatex_node_t *nd = &mt.nodes[i];
    const u8 *c = tint ? level_tint[nd->page_level & 7] : level_tint[0];
    const u32 rgba = (u32)c[0] << 24 | (u32)c[1] << 16 | (u32)c[2] << 8 | 255;
    bool bind = nd->slot != bound;
    const u32 k0 = (u32)nd->x << 16 | nd->y, k1 = (u32)nd->surf << 8 | nd->level;
    u32 hs = ((k0 * 0x9E3779B1u) ^ (k1 * 0x85EBCA77u)) >> 21;   // 11 bits: NHASH
#ifndef CHAPEL_NOCACHE
    {
      const ncache_t *e = 0;
      for (u32 h = hs, j; (j = nhash[b ^ 1][h]); h = (h + 1) & (NHASH - 1))
        if (pc[j - 1].k0 == k0 && pc[j - 1].k1 == k1) { e = &pc[j - 1]; break; }
      if (e && e->s0 == nd->s0 && e->t0 == nd->t0 && e->size == nd->size && e->rgba == rgba &&
          nv + e->nv <= VMAX && l.cur + e->nw + 64 <= l.end) {
        if (e->nv) {
          if (bind) { k64_megatex_bind_after(&l, &mt, nd, bound); bound = nd->slot; }
          u64 *w = l.cur;
          // VTX addresses move by the distance between the two copies of the vertices
          u32 d = ((u32)K64_PHYS(&vb[nv]) - (u32)K64_PHYS(&pvb[e->v0]));
          const u64 *src = &plw[e->w0];
          for (u32 q = 0; q < e->nw; q++) {
            u64 x = src[q];
            w[q] = (x >> 56) == K64_KGFX_OP_VTX ? (x & ~0xFFFFFFFFull) | (u32)((u32)x + d) : x;
          }
          const u64 *sv = (const u64 *)&pvb[e->v0];
          u64 *dv = (u64 *)&vb[nv];
          for (u32 q = 0; q < e->nv * 2u; q++) dv[q] = sv[q];
          l.cur += e->nw;
        }
        ncache_t *o = &nc[nn];
        *o = *e;
        o->v0 = (u16)nv;
        o->w0 = (u32)(l.cur - list_buf[b]) - e->nw;
        nv += e->nv;
        ntris += e->ntri;
        nhits++;
        for (u32 h = hs;; h = (h + 1) & (NHASH - 1))
          if (!nhash[b][h]) { nhash[b][h] = (u16)(++nn); break; }
        if (l.cur + 64 > l.end) break;
        continue;
      }
    }
#endif
    const k64_megatex_surf_t *ms = &chapel_mt[nd->surf];
    const chapel_surf_t *cs = &chapel_surf[nd->surf];
    float side = (float)((u32)mt.tile << nd->level);
    float x0 = side * nd->x, y0 = side * nd->y, x1 = x0 + side, y1 = y0 + side;
    // sides on the surface's rectangle are not clipped (polygons may poke a hair outside it)
    bool cl = x0 > ms->s0, cr = x1 < ms->s1, ct = y0 > ms->t0, cb = y1 < ms->t1;
    float k = (float)nd->size / side;   // s10.5 units of the bound page per level-0 texel
    u32 batch = nv, nb = 0;             // first vertex and size of the open VTX batch
    const u32 nv0 = nv, ntri0 = ntris;
    u64 *lw0 = l.cur;                   // the node's first command after the bind
    bool cut = false;

    static u64 tris[BATCH * 2 + 1];   // +1: word kept for the list terminator
    u32 ntw = 0;
    for (u32 pi = cs->first; pi < cs->first + cs->count; pi++) {
      const chapel_poly_t *p = &chapel_poly[pi];
      float bs0 = p->s0, bs1 = p->s1, bt0 = p->t0, bt1 = p->t1;
      if ((cl && bs1 <= x0) || (cr && bs0 >= x1) || (ct && bt1 <= y0) || (cb && bt0 >= y1)) continue;
      st_t a[16], o[16];
      u32 n = p->n;
      const float (*uv)[2] = &chapel_uv[p->first];
      bool whole = !((cl && bs0 < x0) || (cr && bs1 > x1) || (ct && bt0 < y0) || (cb && bt1 > y1));
      st_t *cur = a, *nxt = o;          // ping-pong: cur holds the latest polygon
      if (!whole && poly_rect[pi]) {
        for (u32 v = 0; v < 4; v++) {
          float s = uv[v][0], t = uv[v][1];
          a[v].s = cl && s < x0 ? x0 : cr && s > x1 ? x1 : s;
          a[v].t = ct && t < y0 ? y0 : cb && t > y1 ? y1 : t;
        }
        nclipped++;
      } else if (!whole && cl && cr && ct && cb && poly_holds(p, x0, y0, x1, y1)) {
        // the node box lies inside the polygon: the clipped polygon is the box, same winding
        a[0].s = x0; a[0].t = y0; a[2].s = x1; a[2].t = y1;
        if (poly_ccw[pi]) { a[1].s = x1; a[1].t = y0; a[3].s = x0; a[3].t = y1; }
        else { a[1].s = x0; a[1].t = y1; a[3].s = x1; a[3].t = y0; }
        n = 4;
        nclipped++;
      } else if (!whole) {
        for (u32 v = 0; v < n; v++) { a[v].s = uv[v][0]; a[v].t = uv[v][1]; }
        if (cl && bs0 < x0) { n = clip_axis(cur, n, nxt, 0, x0, 1.f); st_t *t = cur; cur = nxt; nxt = t; }
        if (n >= 3 && cr && bs1 > x1) { n = clip_axis(cur, n, nxt, 0, x1, -1.f); st_t *t = cur; cur = nxt; nxt = t; }
        if (n >= 3 && ct && bt0 < y0) { n = clip_axis(cur, n, nxt, 1, y0, 1.f); st_t *t = cur; cur = nxt; nxt = t; }
        if (n >= 3 && cb && bt1 > y1) { n = clip_axis(cur, n, nxt, 1, y1, -1.f); st_t *t = cur; cur = nxt; nxt = t; }
        if (n < 3) continue;
        nclipped++;
      }
      if (nb + n > BATCH || nv + n > VMAX) {                         // flush the batch
        if (nb) {
          if (bind) { k64_megatex_bind_after(&l, &mt, nd, bound); bound = nd->slot; bind = false; lw0 = l.cur; }
          k64_kgfx_vtx(&l, &vb[batch], nb, 0);
          K64_ASSERT(l.cur + ntw <= l.end);
          for (u32 w = 0; w < ntw; w++) *l.cur++ = tris[w];
        }
        batch = nv; nb = 0; ntw = 0;
        if (nv + n > VMAX) { cut = true; break; }
      }
      // texcoord = s0 + (s - x0) * k = s * k + (s0 - x0 * k)
      float ks = nd->s0 - x0 * k, kt = nd->t0 - y0 * k;
      if (whole) {
        const u32 (*wp)[2] = &wpos[p->first];
        for (u32 v = 0; v < n; v++) {
          u32 *w = (u32 *)&vb[nv++];                                 // x y | z norm | rgba | s t
          w[0] = wp[v][0];
          w[1] = wp[v][1];
          w[2] = rgba;
          w[3] = (u32)(u16)(s16)(s32)(uv[v][0] * k + ks) << 16 | (u16)(s16)(s32)(uv[v][1] * k + kt);
        }
      } else {
        for (u32 v = 0; v < n; v++) {
          float s = cur[v].s, t = cur[v].t;
          float wx = ms->o.x + s * ms->ds.x + t * ms->dt.x;
          float wy = ms->o.y + s * ms->ds.y + t * ms->dt.y;
          float wz = ms->o.z + s * ms->ds.z + t * ms->dt.z;
          u32 *w = (u32 *)&vb[nv++];
          w[0] = (u32)(u16)rnd(wx) << 16 | (u16)rnd(wy);
          w[1] = (u32)(u16)rnd(wz) << 16;
          w[2] = rgba;
          w[3] = (u32)(u16)(s16)(s32)(s * k + ks) << 16 | (u16)(s16)(s32)(t * k + kt);
        }
      }
      // fan, two triangles per TRI2 (a lone last one as TRI2 with a repeat)
      k64_kgfx_list_t tl;
      k64_kgfx_begin(&tl, &tris[ntw], K64_ARRAY_LEN(tris) - ntw);
      u32 f0 = nb;
      for (u32 v = 1; v + 1 < n; v += 2) {
        if (v + 2 < n) k64_kgfx_tri2(&tl, f0, f0 + v, f0 + v + 1, f0, f0 + v + 1, f0 + v + 2);
        else k64_kgfx_tri(&tl, f0, f0 + v, f0 + v + 1);
      }
      ntw = (u32)(tl.cur - tris);
      ntris += n - 2;
      nb += n;
    }
    if (nb) {
      if (bind) { k64_megatex_bind_after(&l, &mt, nd, bound); bound = nd->slot; lw0 = l.cur; }
      k64_kgfx_vtx(&l, &vb[batch], nb, 0);
      K64_ASSERT(l.cur + ntw <= l.end);
      for (u32 w = 0; w < ntw; w++) *l.cur++ = tris[w];
    }
    if (!cut) {
      nc[nn] = (ncache_t){ k0, k1, nd->s0, nd->t0, nd->size, (u16)(ntris - ntri0), rgba, (u16)nv0, (u16)(nv - nv0),
                           (u32)(lw0 - list_buf[b]), (u32)(l.cur - lw0) };
      for (u32 h = hs;; h = (h + 1) & (NHASH - 1))
        if (!nhash[b][h]) { nhash[b][h] = (u16)(++nn); break; }
    }
    if (l.cur + 64 > l.end) break;
  }
  k64_dcache_writeback(vb, nv * sizeof *vb);
  nverts = nv;
  k64_kgfx_end(&l);
  lists[b] = l;
}

// Clears the frame (and the Z buffer) and starts list `b` on the RSP.
static void submit(const k64_surface_t *fb, u32 b) {
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
  k64_rdp_clear(k64_fill_color(0, 0, 0), zbuf != 0);
  k64_kgfx_run(&lists[b]);
}

// Waits for the RSP while feeding the page queue; returns the kgfx status.
static u32 wait_rsp(void) {
  while (!k64_rsp_wait(256)) k64_megatex_poll(&mt);
  u32 st = k64_kgfx_wait();
  k64_tex_tmem_forget();
  k64_rmode_forget();
  return st;
}

static void camera(k64_vec3_t eye, k64_vec3_t at, k64_mat4_t *viewproj) {
  k64_mat4_t view;
  k64_mat4_lookat(&view, eye, at, (k64_vec3_t){ 0.f, 1.f, 0.f });
  k64_mat4_mul(viewproj, &proj, &view);
}

static void update(const k64_mat4_t *vpm, k64_vec3_t eye, k64_vec3_t at) {
  sort_surfaces((k64_vec3_t){ at.x - eye.x, at.y - eye.y, at.z - eye.z });
  k64_megatex_update_surfs(&mt, chapel_mt, order, CHAPEL_SURFS, vpm, eye, k64_megatex_focal(FOV, DH));
}

// ---- self-test --------------------------------------------------------------------------
static u32 fails, checks;

static void expect(bool ok, const char *what, u32 a, u32 b) {
  checks++;
  if (!ok) { fails++; k64_printf("[70] FAIL %s (%u, %u)\n", what, a, b); }
}

static void self_test(void) {
  test_field = (int)k64_display_field();
  expect(mt.width == CHAPEL_ATLAS && mt.tile == 32 && mt.stored == 33, "format", mt.width, mt.tile);
  expect(mt.levels == 8 && mt.npages == 21845, "pyramid", mt.levels, mt.npages);
#ifdef CHAPEL_RGBA16
  expect(mt.page_bytes == 2376 && mt.tlut_count == 0, "rgba16 page", mt.page_bytes, mt.tlut_count);
#else
  expect(mt.page_bytes == 1832 && mt.tlut_count == 256, "ci8 page", mt.page_bytes, mt.tlut_count);
#endif
  // mid-nave, looking at the altar
  k64_vec3_t eye = { 0.f, 170.f, 900.f }, at = { 0.f, 250.f, 0.f };
  k64_mat4_t vpm;
  camera(eye, at, &vpm);
  u32 it = 0, reads = 0;
  for (; it < 256; it++) {
    update(&vpm, eye, at);
    reads += mt.st.reads;
    if (!mt.st.requests) break;
    k64_megatex_flush(&mt);
  }
  k64_printf("[70] altar view: converged in %u updates, %u nodes, %u resident, %u KB read in %u reads\n", it + 1,
             mt.st.nodes, mt.st.resident, (u32)(mt.st.dma_total / 1024), reads);
  expect(it > 0 && it < 256, "convergence", it, 0);
  expect(mt.st.nodes > 8 && mt.st.nodes < MAXN, "node count", mt.st.nodes, MAXN);
  const k64_surface_t *fb = k64_display_acquire();
  record(0, &vpm);
  submit(fb, 0);
  u32 st = wait_rsp();
  expect(!st, "kgfx status", st, 0);
  k64_rdp_wait_idle();
  k64_dcache_invalidate(fb->pixels, fb->stride * fb->height);
  // the chapel closes the view: almost no black (cleared) pixel left
  u32 black = 0, hash = 2166136261u;   // FNV-1a of the picture, to compare builds
  for (u32 y = 0; y < H; y += 8)
    for (u32 x = 0; x < W; x += 8)
      if (!(((const u16 *)fb->pixels)[y * fb->width + x] >> 1)) black++;
  for (u32 y = 0; y < H; y++)
    for (u32 x = 0; x < W; x++) hash = (hash ^ ((const u16 *)fb->pixels)[y * fb->width + x]) * 16777619u;
  k64_printf("[70] %u tris, %u verts, %u clipped polygons, %u/%u black samples, picture %08x\n", ntris, nverts,
             nclipped, black, (W / 8) * (H / 8), hash);
  expect(black < (W / 8) * (H / 8) / 50, "picture covers the screen", black, 0);
  // same view twice more, every node copied from the other list (both directions): same picture
  u32 nt0 = ntris, nv0 = nverts;
  for (u32 b = 1; b < 3; b++) {
    record(b & 1, &vpm);
#ifndef CHAPEL_NOCACHE
    expect(nhits == mt.nnodes && ntris == nt0 && nverts == nv0, "node cache hits", nhits, mt.nnodes);
#endif
    submit(fb, b & 1);
    st = wait_rsp();
    k64_rdp_wait_idle();
    k64_dcache_invalidate(fb->pixels, fb->stride * fb->height);
    u32 hash2 = 2166136261u;
    for (u32 y = 0; y < H; y++)
      for (u32 x = 0; x < W; x++) hash2 = (hash2 ^ ((const u16 *)fb->pixels)[y * fb->width + x]) * 16777619u;
    expect(!st && hash2 == hash, "cached record", hash2, hash);
  }
  k64_display_show(fb);
  test_field = -1;
  k64_printf("[70] self-test %s (%u failures / %u checks)\n", fails ? "FAIL" : "PASS", fails, checks);
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = DH, .bpp = K64_BPP16, .buffers = 2, .per_field = FIELDS });
  k64_rdp_init();
  k64_text_init();
  list_buf = k64_mem_alloc(K64_ZONE_HEAP, 2 * sizeof *list_buf, 16);
  vbuf = k64_mem_alloc(K64_ZONE_HEAP, 2 * sizeof *vbuf, 16);
  K64_ASSERT(list_buf && vbuf);
#ifdef CHAPEL_ZBUF
  zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);
  K64_ASSERT(zbuf);
#endif
  k64_viewport_set(&vp[0], W, H);
  k64_viewport_wnorm(&vp[0], ZNEAR, ZFAR);
  vp[1] = vp[0];
  for (u32 i = 0; i < 2; i++) vp[i].trans[1] = vp[i].trans[5] = (s16)(vp[i].trans[1] + (FIELDS ? k64_display_field_dy(i) : 0));
  k64_dcache_writeback(&vp, sizeof vp);
  k64_mat4_perspective(&proj, FOV, (float)W / DH, ZNEAR, ZFAR);

  k64_megatex_cfg_t cfg = {
      .slots = SLOTS, .dma_budget = 16 * 1024, .max_nodes = MAXN, .pin_levels = 2, .lod_bias = 2.f, .lod_min = 1.f,
      .mat_flags = K64_MAT_UNLIT | CHAPEL_ZMAT | K64_MAT_TWO };
#ifdef CHAPEL_SD
  static char dir[96];
  u32 ts = k64_count();
  if (!k64_sd_init() || !k64_sd_find("70_chapel", "chapel.k64mt", 0, 0, dir, sizeof dir) || !k64_sd_chdir(dir) ||
      !k64_sd_open(&atlas, "chapel.k64mt")) {
    k64_printf("[70] FAIL no chapel.k64mt on the SD card (%s)\n", k64_sd_error());
    K64_ASSERT(0);
  }
  k64_printf("[70] SD: %s, chapel.k64mt in \"%s\" (%u KB), found in %u ms\n", k64_sd_cart_name(), dir,
             k64_sd_size(&atlas) / 1024, K64_US(k64_count() - ts) / 1000);
  ts = k64_count();
  chapel_sd = (const void *)k64_sd_load_cart(&atlas);
  if (chapel_sd) {
    k64_printf("[70] SD: chapel.k64mt copied to cart SDRAM at %08x in %u ms\n", (u32)chapel_sd,
               K64_US(k64_count() - ts) / 1000);
  } else {
    k64_printf("[70] SD: no room in cart SDRAM, pages read from the card\n");
    cfg.read = sd_page;
    cfg.read_ctx = &atlas;
  }
#endif
  bool ok = k64_megatex_init(&mt, chapel, &cfg);
  K64_ASSERT(ok);
  init_wpos();
  k64_printf("[70] chapel: %u surfaces, atlas %u^2 tile %u: %u levels, %u pages x %u B, %u slots = %u KB RDRAM\n",
             CHAPEL_SURFS, mt.width, mt.tile, mt.levels, mt.npages, mt.page_bytes, mt.nslots,
             mt.nslots * mt.page_bytes / 1024);
  self_test();

  float t = 0.f, yaw = 0.f, pitch = 0.f;
  k64_vec3_t me = { 0.f, 170.f, 1200.f };
  bool paused = false, manual = false, want_drop = false;
  const k64_surface_t *fb = NULL;       // frame on the RCP, NULL when none
  u32 cur = 0;
  u32 cpu_us = 0, rsp_us = 0, upd_us = 0, frame_us = 0, last = k64_count();
  u32 acc_dma = 0, acc_frames = 0, acc_us = 0;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_pad_t *pad = &k64_pads[0];
    u32 t0 = k64_count();
    k64_vec3_t eye, at;
    if (!manual) {
      if (!paused) t += 1.f / 60.f;
      // tour: up and down the nave, swaying, looking around at the walls and the windows
      float a = t * 0.11f;
      eye = (k64_vec3_t){ 180.f * k64_sinf(a * 1.7f), 165.f, 800.f + 450.f * k64_cosf(a) };
      float look = 0.9f * k64_sinf(t * 0.23f) + K64_PI * (k64_sinf(a) > 0.f ? 0.f : 0.f);
      float up = 0.35f + 0.3f * k64_sinf(t * 0.17f);
      float dir = k64_sinf(a) > 0.f ? 1.f : -1.f;            // walking toward -z, then back
      yaw = (dir > 0.f ? K64_PI : 0.f) + look;
      pitch = up;
      me = eye;
    } else {
      float sp = (float)pad->y * 0.06f, tr = (float)pad->x * -0.0008f;
      yaw += tr;
      if (pad->held & K64_PAD_CUP) pitch += 0.02f;
      if (pad->held & K64_PAD_CDOWN) pitch -= 0.02f;
      pitch = pitch > 1.2f ? 1.2f : pitch < -1.2f ? -1.2f : pitch;
      float st = (pad->held & K64_PAD_CLEFT ? -3.f : 0.f) + (pad->held & K64_PAD_CRIGHT ? 3.f : 0.f);
      me.x += k64_sinf(yaw) * sp + k64_cosf(yaw) * st;
      me.z += k64_cosf(yaw) * sp - k64_sinf(yaw) * st;
      me.x = me.x < -480.f ? -480.f : me.x > 480.f ? 480.f : me.x;
      me.z = me.z < -250.f ? -250.f : me.z > 1450.f ? 1450.f : me.z;
      eye = me;
    }
    at = (k64_vec3_t){ eye.x + k64_sinf(yaw) * k64_cosf(pitch) * 100.f, eye.y + k64_sinf(pitch) * 100.f,
                       eye.z + k64_cosf(yaw) * k64_cosf(pitch) * 100.f };
    k64_mat4_t vpm;
    camera(eye, at, &vpm);
    if (want_drop) {                    // freed slots must not be bound by a frame in flight
      if (fb) { wait_rsp(); k64_rdp_wait_idle(); k64_display_show(fb); fb = NULL; }
      k64_megatex_drop(&mt);
      want_drop = false;
    }
    u32 tu = k64_count();
    update(&vpm, eye, at);
    upd_us = K64_US(k64_count() - tu);
    record(cur, &vpm);
    u32 t1 = k64_count();
    cpu_us = K64_US(t1 - t0);
    const k64_megatex_stats_t *s = &mt.st;
    if (fb) {
      u32 st = wait_rsp();
      rsp_us = K64_US(k64_count() - t1);
      if (st) k64_printf("[70] kgfx status %x\n", st);
      k64_text_printf(8, 8, 0xFFFFFFFF, "70 chapel %s%s%s", fails ? "FAIL" : "PASS", tint ? "  level tint" : "",
                      manual ? "  manual" : "");
      k64_text_printf(8, H - 56, 0xC0C0C0FF, "scene: James Lambert, Caitlyn, Jeff");
      k64_text_printf(8, H - 44, 0xFFE040FF, "nodes %3u fb %3u res %3u/%u ld %2u", s->nodes, s->fallback, s->resident,
                      mt.nslots, s->loading);
      k64_text_printf(8, H - 32, 0xFFE040FF, "tris %4u dma %2u pg %5u B ev %u", ntris, s->issued, s->dma_bytes,
                      s->evictions);
      k64_text_printf(8, H - 20, 0xFFE040FF, "upd %4u cpu %5u wait %5u us %2u fps", upd_us, cpu_us, rsp_us,
                      frame_us ? 1000000u / frame_us : 0);
      k64_rdp_wait_idle();
      k64_display_show(fb);
    }
    fb = k64_display_acquire();
    submit(fb, cur);
    cur ^= 1;
    k64_pad_poll_end();
    if (pad->pressed & K64_PAD_A) paused = !paused;
    if (pad->pressed & K64_PAD_B) tint = !tint;
    if (pad->pressed & K64_PAD_Z) want_drop = true;
    if (pad->x > 20 || pad->x < -20 || pad->y > 20 || pad->y < -20) manual = true;
    if (pad->pressed & K64_PAD_START) manual = !manual;
    u32 now = k64_count();
    frame_us = K64_US(now - last);
    last = now;
    acc_dma += s->dma_bytes; acc_us += frame_us; acc_frames++;
    if ((frame & 63) == 63) {
      k64_printf("[70] frame %u nodes %u visited %u fallback %u resident %u tris %u verts %u dma %u B/frame evictions %u "
                 "update %u us cpu %u us wait %u us %u fps lod %u/100\n", frame, s->nodes, s->visited, s->fallback, s->resident, ntris, nverts,
                 acc_dma / acc_frames, s->evictions, upd_us, cpu_us, rsp_us, acc_us ? acc_frames * 1000000u / acc_us : 0, (u32)(s->lod * 100.f));
      acc_dma = acc_us = acc_frames = 0;
    }
  }
}
