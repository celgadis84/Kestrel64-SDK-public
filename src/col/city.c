// kestrel64-sdk — city: boxes in a sector grid over a ground plane (see k64/col/city.h).
#include <k64/col/city.h>

#define MAXQ 64                            // boxes gathered per sphere push
#define INF  3.4e38f

typedef struct { s32 x0, z0, x1, z1; } span_t;

static s32 clampi(s32 v, s32 lo, s32 hi) { return v < lo ? lo : v > hi ? hi : v; }

static span_t cells_of(const k64_city_t *c, float lx, float lz, float hx, float hz) {
  span_t s;
  s.x0 = clampi(k64_floori((lx - c->bounds.lo.x) * c->inv_cell), 0, c->gw - 1);
  s.z0 = clampi(k64_floori((lz - c->bounds.lo.z) * c->inv_cell), 0, c->gd - 1);
  s.x1 = clampi(k64_floori((hx - c->bounds.lo.x) * c->inv_cell), 0, c->gw - 1);
  s.z1 = clampi(k64_floori((hz - c->bounds.lo.z) * c->inv_cell), 0, c->gd - 1);
  return s;
}

static u32 layout(k64_city_t *c, const k64_aabb_t *boxes, u16 nbox, float cell) {
  c->boxes = boxes;
  c->nbox = nbox;
  c->cell = cell;
  c->inv_cell = 1.f / cell;
  k64_aabb_t b = { { INF, INF, INF }, { -INF, -INF, -INF } };
  for (u32 i = 0; i < nbox; i++) b = k64_aabb_union(&b, &boxes[i]);
  if (!nbox) b = (k64_aabb_t){ { 0 }, { 0 } };
  c->bounds = b;
  c->gw = (u16)(k64_floori((b.hi.x - b.lo.x) * c->inv_cell) + 1);
  c->gd = (u16)(k64_floori((b.hi.z - b.lo.z) * c->inv_cell) + 1);
  u32 refs = 0;
  for (u32 i = 0; i < nbox; i++) {
    span_t s = cells_of(c, boxes[i].lo.x, boxes[i].lo.z, boxes[i].hi.x, boxes[i].hi.z);
    refs += (u32)((s.x1 - s.x0 + 1) * (s.z1 - s.z0 + 1));
  }
  return refs;
}

static u32 mem_bytes(u32 nbox, u32 cells, u32 refs) { return nbox * 2 + (cells + 1) * 2 + refs * 2; }

u32 k64_city_mem_size(const k64_aabb_t *boxes, u16 nbox, float cell) {
  k64_city_t c;
  u32 refs = layout(&c, boxes, nbox, cell);
  return mem_bytes(nbox, (u32)c.gw * c.gd, refs);
}

bool k64_city_build(k64_city_t *c, const k64_aabb_t *boxes, u16 nbox, float cell, float ground_y, void *mem,
                    u32 mem_size) {
  u32 refs = layout(c, boxes, nbox, cell), cells = (u32)c->gw * c->gd;
  if (refs > 0xFFFF || mem_bytes(nbox, cells, refs) > mem_size) return false;
  c->ground_y = ground_y;
  u8 *p = mem;
  c->stamp = (u16 *)p;      p += nbox * 2;
  c->cell_start = (u16 *)p; p += (cells + 1) * 2;
  c->cell_boxes = (u16 *)p;
  c->tick = 0;
  for (u32 i = 0; i <= cells; i++) c->cell_start[i] = 0;
  for (u32 i = 0; i < nbox; i++) {         // per-cell counts
    c->stamp[i] = 0;
    span_t s = cells_of(c, boxes[i].lo.x, boxes[i].lo.z, boxes[i].hi.x, boxes[i].hi.z);
    for (s32 z = s.z0; z <= s.z1; z++)
      for (s32 x = s.x0; x <= s.x1; x++) c->cell_start[z * c->gw + x + 1]++;
  }
  for (u32 i = 0; i < cells; i++) c->cell_start[i + 1] += c->cell_start[i];
  for (u32 i = 0; i < nbox; i++) {         // fill with cell_start as the cursor, then shift back
    span_t s = cells_of(c, boxes[i].lo.x, boxes[i].lo.z, boxes[i].hi.x, boxes[i].hi.z);
    for (s32 z = s.z0; z <= s.z1; z++)
      for (s32 x = s.x0; x <= s.x1; x++) c->cell_boxes[c->cell_start[z * c->gw + x]++] = (u16)i;
  }
  for (u32 i = cells; i > 0; i--) c->cell_start[i] = c->cell_start[i - 1];
  c->cell_start[0] = 0;
  return true;
}

static u16 next_tick(k64_city_t *c) {
  if (++c->tick == 0) {
    for (u32 i = 0; i < c->nbox; i++) c->stamp[i] = 0;
    c->tick = 1;
  }
  return c->tick;
}

u32 k64_city_query(k64_city_t *c, const k64_aabb_t *box, u16 *out, u32 max) {
  if (!c->nbox || !k64_aabb_overlap(box, &c->bounds)) return 0;
  u16 tk = next_tick(c);
  span_t s = cells_of(c, box->lo.x, box->lo.z, box->hi.x, box->hi.z);
  u32 n = 0;
  for (s32 z = s.z0; z <= s.z1; z++)
    for (s32 x = s.x0; x <= s.x1; x++) {
      u32 cc = (u32)(z * c->gw + x);
      for (u32 i = c->cell_start[cc]; i < c->cell_start[cc + 1]; i++) {
        u16 b = c->cell_boxes[i];
        if (c->stamp[b] == tk) continue;
        c->stamp[b] = tk;
        if (k64_aabb_overlap(box, &c->boxes[b]) && n < max) out[n++] = b;
      }
    }
  return n;
}

bool k64_city_ray(k64_city_t *c, k64_vec3_t from, k64_vec3_t to, k64_col_hit_t *hit) {
  k64_vec3_t d = k64_vec3_sub(to, from);
  float best = INF;
  u32 best_id = K64_CITY_GROUND;
  k64_vec3_t best_n = { 0.f, 1.f, 0.f };
  if (from.y >= c->ground_y && to.y < c->ground_y) best = (from.y - c->ground_y) / (from.y - to.y);
  // clip to the box bounds, then walk the grid over x / z
  float t0 = 0.f, t1 = best < 1.f ? best : 1.f;
  bool in = c->nbox != 0;
  const float *pf = &from.x, *pd = &d.x, *pl = &c->bounds.lo.x, *ph = &c->bounds.hi.x;
  for (int a = 0; a < 3 && in; a++) {
    if (k64_fabsf(pd[a]) < 1e-9f) {
      if (pf[a] < pl[a] || pf[a] > ph[a]) in = false;
      continue;
    }
    float inv = 1.f / pd[a], ta = (pl[a] - pf[a]) * inv, tb = (ph[a] - pf[a]) * inv;
    if (ta > tb) { float x = ta; ta = tb; tb = x; }
    if (ta > t0) t0 = ta;
    if (tb < t1) t1 = tb;
    if (t0 > t1) in = false;
  }
  if (in) {
    float ex = from.x + d.x * t0 - c->bounds.lo.x, ez = from.z + d.z * t0 - c->bounds.lo.z;
    s32 cx = clampi(k64_floori(ex * c->inv_cell), 0, c->gw - 1), cz = clampi(k64_floori(ez * c->inv_cell), 0, c->gd - 1);
    s32 sx = d.x > 0.f ? 1 : -1, sz = d.z > 0.f ? 1 : -1;
    float ox = from.x - c->bounds.lo.x, oz = from.z - c->bounds.lo.z;
    float tmx = INF, tmz = INF, tdx = INF, tdz = INF;
    if (k64_fabsf(d.x) > 1e-9f) {
      tmx = (((sx > 0 ? cx + 1 : cx) * c->cell) - ox) / d.x;
      tdx = c->cell / k64_fabsf(d.x);
    }
    if (k64_fabsf(d.z) > 1e-9f) {
      tmz = (((sz > 0 ? cz + 1 : cz) * c->cell) - oz) / d.z;
      tdz = c->cell / k64_fabsf(d.z);
    }
    u16 tk = next_tick(c);
    for (;;) {
      u32 cc = (u32)(cz * c->gw + cx);
      for (u32 i = c->cell_start[cc]; i < c->cell_start[cc + 1]; i++) {
        u16 b = c->cell_boxes[i];
        if (c->stamp[b] == tk) continue;
        c->stamp[b] = tk;
        float h;
        k64_vec3_t n;
        if (k64_col_seg_aabb(from, to, &c->boxes[b], &h, &n) && h < best) { best = h; best_id = b; best_n = n; }
      }
      float tex = tmx < tmz ? tmx : tmz;
      if (best <= tex || tex >= t1) break;
      if (tmx < tmz) { cx += sx; tmx += tdx; if (cx < 0 || cx >= c->gw) break; }
      else { cz += sz; tmz += tdz; if (cz < 0 || cz >= c->gd) break; }
    }
  }
  if (best > 1.f) return false;
  hit->t = best;
  hit->pos = k64_vec3_add(from, k64_vec3_scale(d, best));
  hit->normal = best_n;
  hit->id = best_id;
  return true;
}

bool k64_city_sphere_push(void *city, k64_vec3_t center, float radius, k64_vec3_t *push) {
  k64_city_t *c = city;
  u16 ids[MAXQ];
  k64_vec3_t p = center;
  for (int pass = 0; pass < 2; pass++) {
    k64_aabb_t box = { { p.x - radius, p.y - radius, p.z - radius }, { p.x + radius, p.y + radius, p.z + radius } };
    u32 n = k64_city_query(c, &box, ids, MAXQ);
    bool moved = false;
    for (u32 i = 0; i < n; i++) {
      k64_vec3_t d;
      if (k64_col_sphere_aabb(p, radius, &c->boxes[ids[i]], &d)) { p = k64_vec3_add(p, d); moved = true; }
    }
    if (!moved) break;
  }
  *push = k64_vec3_sub(p, center);
  return push->x != 0.f || push->y != 0.f || push->z != 0.f;
}

bool k64_city_cam_ray(void *city, k64_vec3_t from, k64_vec3_t to, float *t) {
  k64_col_hit_t h;
  if (!k64_city_ray(city, from, to, &h)) return false;
  *t = h.t;
  return true;
}

bool k64_city_hit_ray(void *city, k64_vec3_t from, k64_vec3_t to, k64_col_hit_t *hit) {
  return k64_city_ray(city, from, to, hit);
}
