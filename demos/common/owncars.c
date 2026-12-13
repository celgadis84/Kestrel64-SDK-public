// The showcase demos' own car models: 'K6CC' blob (demos/101_drive/car_bake.py) to kgfx lists.
#include "owncars.h"

static u32 rd16(const u8 *p) { return (u32)p[0] << 8 | p[1]; }
static u32 rd32(const u8 *p) { return rd16(p) << 16 | rd16(p + 2); }
static const u8 *model_at(const owncars_t *s, int i) { return s->blob + rd32(s->blob + 8 + 4 * i); }
static int meshes(const u8 *m) { return (m[0] & 2) ? 5 : 3; }
// The meshes of a model: the first one, the next one after the mesh at p.
static const u8 *mesh0(const u8 *m) { return m + ((8 + 4 * m[1] + 15) & ~15u); }
static const u8 *mesh_next(const u8 *p) { return p + ((8 + rd16(p) * 18 + rd16(p + 2) * 4 + rd16(p + 4) * 3 + 15) & ~15u); }
// (a paged model may bind a page per chunk: one more word each)
static u32 mesh_words(const u8 *p) { return 2 * rd16(p + 2) + (rd16(p + 4) + rd16(p + 2)) / 2 + 1; }

// Vertices of mesh p scaled by sc (metres per model unit) at `unit`, painted col, and its call
// list (VTX per chunk, TRI2 pairs, RET) at *l; returns the triangles. A paged car (pc) binds the
// page of each chunk when it changes (the page in the top 4 bits of the chunk's first vertex)
// and scales s, t to that page's size.
static u32 build_mesh(const u8 *p, k64_vtx_t *v, u64 **l, u64 **list, u32 cap, k64_vec3_t sc, float unit, const u8 *col,
                      const owncar_t *car, bool bind) {
  u32 nv = rd16(p), nch = rd16(p + 2), ntri = rd16(p + 4);
  const u8 *pv = p + 8, *pc = pv + nv * 18, *pt = pc + nch * 4;
  float q = unit / 4096.f;
  for (u32 i = 0; i < nv; i++, pv += 18) {
    k64_vtx_t *o = &v[i];
    o->x = (s16)((float)(s16)rd16(pv) * sc.x * q);
    o->y = (s16)((float)(s16)rd16(pv + 2) * sc.y * q);
    o->z = (s16)((float)(s16)rd16(pv + 4) * sc.z * q);
    o->s = (s16)((s16)rd16(pv + 6) / 2);   // 64 x 64 texels, s10.5: uv * 4096 / 2
    o->t = (s16)((s16)rd16(pv + 8) / 2);
    o->norm = k64_kgfx_pack_normal((float)(s8)pv[10] / sc.x, (float)(s8)pv[11] / sc.y, (float)(s8)pv[12] / sc.z);
    u32 sh = pv[17];
    for (int c = 0; c < 3; c++) {
      u32 k = sh ? col[c] * sh / 128 : pv[14 + c];
      (&o->r)[c] = (u8)(k > 255 ? 255 : k);
    }
    o->a = 255;
  }
  k64_kgfx_list_t kl;
  k64_kgfx_begin(&kl, *l, cap);
  int cur = -1;
  for (u32 c = 0; c < nch; c++, pc += 4) {
    u32 n = pc[1], first = rd16(pc + 2);
    if (car) {
      int pg = (int)(first >> 12);
      first &= 0xfff;
      if (bind && pg != cur) { k64_mat_bind_tex(&kl, &car->pmat[pg]); cur = pg; }
      u32 w = car->ptex[pg].width, h = car->ptex[pg].height;
      for (u32 i = first; i < first + pc[0]; i++) {          // uv * 4096 -> s10.5 texels
        const u8 *q = p + 8 + i * 18;
        v[i].s = (s16)((s32)(s16)rd16(q + 6) * (s32)w / 128);
        v[i].t = (s16)((s32)(s16)rd16(q + 8) * (s32)h / 128);
      }
    }
    k64_kgfx_vtx(&kl, v + first, pc[0], 0);
    for (u32 t = 0; t + 1 < n; t += 2, pt += 6) k64_kgfx_tri2(&kl, pt[0], pt[1], pt[2], pt[3], pt[4], pt[5]);
    if (n & 1) { k64_kgfx_tri(&kl, pt[0], pt[1], pt[2]); pt += 3; }
  }
  k64_kgfx_ret(&kl);
  *list = *l;
  *l = kl.cur;
  return ntri;
}

static k64_tex_t shine_env;
static u16 shine_px[32 * 32] K64_ALIGN(8);
static k64_mat_t shine_paint, shine_glass;

void owncar_shine_init(bool studio) {
  k64_shine_env_ia(shine_px, &shine_env, studio);
  k64_dcache_writeback(shine_px, sizeof shine_px);
  k64_mat_init_shine(&shine_paint, &shine_env, 0, 0xFFFFFFA0);   // clear coat: white lights, 63 %
  k64_mat_init_shine(&shine_glass, &shine_env, 0, 0xE8F0FFD8);   // glass: strong mirror, 85 %
}

void owncar_shine_draw(k64_kgfx_list_t *l, const owncar_t *c) {
  if (!c->split) return;
  k64_mat_bind(l, &shine_paint);
  k64_kgfx_call(l, c->shine[0]);
  k64_mat_bind(l, &shine_glass);
  k64_kgfx_call(l, c->shine[1]);
}

void owncars_load(owncars_t *s, const u8 *rom, const u8 *end) {
  u32 n = ((u32)(end - rom) + 15) & ~15u;
  u8 *p = k64_mem_alloc(K64_ZONE_HEAP, n, 16);
  K64_ASSERT(p);
  k64_pi_read(p, (u32)(uintptr_t)rom, n);
  K64_ASSERT(p[0] == 'K' && p[3] == 'C');
  s->blob = p;
  s->n = rd16(p + 4);
  s->vmax = s->wmax = 0;
  for (u32 i = 0; i < s->n; i++) {
    const u8 *mo = model_at(s, (int)i), *q = mesh0(mo);
    u32 nv = 0, w = 0;
    for (int m = 0; m < meshes(mo); m++, q = mesh_next(q)) { nv += rd16(q); w += mesh_words(q); }
    if (nv > s->vmax) s->vmax = nv;
    if (w > s->wmax) s->wmax = w;
  }
}

void owncar_alloc(const owncars_t *s, owncar_t *c) {
  c->v = k64_mem_alloc(K64_ZONE_HEAP, s->vmax * sizeof(k64_vtx_t), 16);
  c->l = k64_mem_alloc(K64_ZONE_HEAP, s->wmax * 2 * 8, 16);   // 2x: the shine lists of paged cars
  K64_ASSERT(c->v && c->l);
}

// A page palette with its paint greys (entries < npaint) tinted by the car colour.
static void tint(u16 *dst, const u16 *src, u32 npaint, const u8 *rgb) {
  for (u32 e = 0; e < 16; e++) {
    u16 k = src[e];
    if (e < npaint) {
      u32 g = (k >> 11) & 31, r = rgb[0] * g / 255, gg = rgb[1] * g / 255, b = rgb[2] * g / 255;
      k = (u16)(r << 11 | gg << 6 | b << 1 | 1);
    }
    dst[e] = k;
  }
}

bool owncar_recolor(const owncars_t *s, owncar_t *c, const u8 *rgb) {
  if (!c->npages) return false;
  const u8 *m = c->model;
  for (u32 i = 0; i < c->npages && i < OWNCAR_PAGES; i++) {
    k64_tex_t t;
    k64_tex_from_blob(&t, s->blob + rd32(m + 8 + 4 * i));
    tint(c->tlut[i], t.tlut, m[2], rgb);
  }
  k64_dcache_writeback(c->tlut, sizeof c->tlut);
  return true;
}

void owncar_build(const owncars_t *s, owncar_t *c, int model, int col, float len_m, float wid_m, float unit, const u8 *rgb) {
  const u8 *m = model_at(s, model);
  k64_vtx_t *v = c->v;
  u64 *l = c->l;
  c->textured = m[0] & 1;
  c->split = (m[0] & 2) != 0;
  c->npages = (m[0] & 4) ? m[1] : 0;
  c->model = m;
  if (c->npages) {
    for (u32 i = 0; i < c->npages && i < OWNCAR_PAGES; i++) {
      k64_tex_t *t = &c->ptex[i];
      k64_tex_from_blob(t, s->blob + rd32(m + 8 + 4 * i));
      tint(c->tlut[i], t->tlut, m[2], rgb);
      t->tlut = c->tlut[i];
      k64_mat_init(&c->pmat[i], t, K64_MAT_FOG);
    }
    k64_dcache_writeback(c->tlut, sizeof c->tlut);
    c->tex = c->ptex[0];
    c->mat = c->pmat[0];
    c->textured = true;
  } else if (c->textured) {
    k64_tex_from_blob(&c->tex, s->blob + rd32(m + 8 + 4 * (col % m[1])));
    k64_mat_init(&c->mat, &c->tex, K64_MAT_FOG);
  }
  const u8 *p = mesh0(m), *pf = mesh_next(p);
  float wr = (float)rd16(m + 4) / 4096.f, tx = (float)rd16(m + 6) / 4096.f;
  // body length and width in half wheelbases (the far mesh: the whole body) -> one scale
  s16 lo[2] = {32767, 32767}, hi[2] = {-32768, -32768};
  for (u32 i = 0, nv = rd16(pf); i < nv; i++) {
    const u8 *pv = pf + 8 + i * 18;
    for (int a = 0; a < 2; a++) {
      s16 x = (s16)rd16(pv + a * 4);
      if (x < lo[a]) lo[a] = x;
      if (x > hi[a]) hi[a] = x;
    }
  }
  float len = (float)(hi[0] - lo[0]) / 4096.f, wid = (float)(hi[1] - lo[1]) / 4096.f * tx;
  float sl = len_m / len, sw = wid_m / wid, sc = sl < sw ? sl : sw;
  c->hw = sc;
  c->wr = sc * wr;
  c->tx = sc * tx;
  k64_vec3_t body = { sc, c->wr, c->tx }, one = { 1.f, 1.f, 1.f };
  for (int i = 0; i < meshes(m); i++, p = mesh_next(p)) {
    c->tris[i] = (u16)build_mesh(p, v, &l, &c->list[i], s->wmax, i != OWNCAR_WHEEL ? body : one, unit, rgb,
                                    c->npages ? c : 0, true);
    v += rd16(p);
  }
  for (int i = meshes(m); i < OWNCAR_MESHES; i++) { c->list[i] = 0; c->tris[i] = 0; }
  // paged paint / glass: the same chunks again without the page binds, for a texgen pass whose
  // own material (an env image) must stay bound
  c->shine[0] = c->list[OWNCAR_PAINT];
  c->shine[1] = c->list[OWNCAR_GLASS];
  if (c->npages && c->split) {
    p = mesh0(m);
    v = c->v;
    for (int i = 0; i < OWNCAR_GLASS + 1; i++, p = mesh_next(p)) {
      if (i >= OWNCAR_PAINT)
        build_mesh(p, v, &l, &c->shine[i - OWNCAR_PAINT], s->wmax, body, unit, rgb, c, false);
      v += rd16(p);
    }
  }
  k64_dcache_writeback(c->v, s->vmax * sizeof(k64_vtx_t));
  k64_dcache_writeback(c->l, s->wmax * 2 * 8);
}
