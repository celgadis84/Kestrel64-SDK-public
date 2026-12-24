// kestrel64-sdk — 3D character vs static mesh (see k64/col/mesh.h).
#include <k64/col/mesh.h>
#include <k64/debug.h>

#define MAXQ 160                           // triangles gathered per sub-step
#define INF  3.4e38f

typedef struct { s32 x0, z0, x1, z1; } span_t;

static void tri_verts(const k64_colmesh_t *m, u32 t, k64_vec3_t *a, k64_vec3_t *b, k64_vec3_t *c) {
  const u16 *i = &m->idx[t * 3];
  *a = m->verts[i[0]];
  *b = m->verts[i[1]];
  *c = m->verts[i[2]];
}

static s32 clampi(s32 v, s32 lo, s32 hi) { return v < lo ? lo : v > hi ? hi : v; }

// ---- quantised triangle bounds (m->tbox) ------------------------------------------------------------
// A query box in the same u16 space: q[0..2] = lo (rounded down), q[3..5] = hi (rounded up).
static void qbox(const k64_colmesh_t *m, k64_vec3_t lo, k64_vec3_t hi, s32 *q) {
  const float *l = &lo.x, *h = &hi.x, *b = &m->bounds.lo.x;
  for (int a = 0; a < 3; a++) {
    q[a] = clampi(k64_floori((l[a] - b[a]) * m->qscale), 0, 0xFFFF);
    q[a + 3] = clampi(k64_floori((h[a] - b[a]) * m->qscale) + 1, 0, 0xFFFF);
  }
}

// Box of triangle t overlaps q (x and z first: they reject most of a cell for vertical rays).
static inline bool qover(const k64_colmesh_t *m, u32 t, const s32 *q) {
  const u16 *b = &m->tbox[t * 6];
  return (s32)b[0] <= q[3] && (s32)b[3] >= q[0] && (s32)b[2] <= q[5] && (s32)b[5] >= q[2] && (s32)b[1] <= q[4] &&
         (s32)b[4] >= q[1];
}

// Fills the quantised bounds of every triangle (same rounding as tools/k64level.py: lo - 1, hi + 2).
static void fill_tbox(const k64_colmesh_t *m, u16 *out) {
  const float *b = &m->bounds.lo.x;
  for (u32 t = 0; t < m->ntri; t++) {
    const u16 *i = &m->idx[t * 3];
    const float *p0 = &m->verts[i[0]].x, *p1 = &m->verts[i[1]].x, *p2 = &m->verts[i[2]].x;
    for (int a = 0; a < 3; a++) {
      float lo = p0[a], hi = p0[a];
      if (p1[a] < lo) lo = p1[a];
      if (p1[a] > hi) hi = p1[a];
      if (p2[a] < lo) lo = p2[a];
      if (p2[a] > hi) hi = p2[a];
      out[t * 6 + a] = (u16)clampi(k64_floori((lo - b[a]) * m->qscale) - 1, 0, 0xFFFF);
      out[t * 6 + a + 3] = (u16)clampi(k64_floori((hi - b[a]) * m->qscale) + 2, 0, 0xFFFF);
    }
  }
}

// u16 steps per unit for these bounds (some room left at the top for the margins).
static float qscale_of(const k64_aabb_t *b) {
  float e = b->hi.x - b->lo.x, ey = b->hi.y - b->lo.y, ez = b->hi.z - b->lo.z;
  if (ey > e) e = ey;
  if (ez > e) e = ez;
  return e > 1e-6f ? 65000.f / e : 1.f;
}

// Grid cells covered by [lo, hi] on x / z, clamped to the grid.
static span_t cells_of(const k64_colmesh_t *m, k64_vec3_t lo, k64_vec3_t hi) {
  span_t s;
  s.x0 = clampi(k64_floori((lo.x - m->bounds.lo.x) * m->inv_cell), 0, m->gw - 1);
  s.z0 = clampi(k64_floori((lo.z - m->bounds.lo.z) * m->inv_cell), 0, m->gd - 1);
  s.x1 = clampi(k64_floori((hi.x - m->bounds.lo.x) * m->inv_cell), 0, m->gw - 1);
  s.z1 = clampi(k64_floori((hi.z - m->bounds.lo.z) * m->inv_cell), 0, m->gd - 1);
  return s;
}

// Grid size and total references; fills m's grid fields (not the buffer pointers).
static u32 layout(k64_colmesh_t *m, const k64_vec3_t *v, const u16 *idx, u16 ntri, float cell) {
  m->verts = v;
  m->idx = idx;
  m->ntri = ntri;
  m->cell = cell;
  m->inv_cell = 1.f / cell;
  k64_aabb_t b = { { INF, INF, INF }, { -INF, -INF, -INF } };
  for (u32 t = 0; t < ntri; t++) {
    k64_vec3_t p0, p1, p2;
    tri_verts(m, t, &p0, &p1, &p2);
    k64_aabb_t tb = k64_aabb_tri(p0, p1, p2, 0.f);
    b = k64_aabb_union(&b, &tb);
  }
  if (!ntri) b = (k64_aabb_t){ { 0, 0, 0 }, { 0, 0, 0 } };   // empty mesh: no infinite bounds
  m->bounds = b;
  m->qscale = qscale_of(&b);
  s32 gw = k64_floori((b.hi.x - b.lo.x) * m->inv_cell) + 1, gd = k64_floori((b.hi.z - b.lo.z) * m->inv_cell) + 1;
  K64_ASSERT(cell > 0.f && gw <= 0xFFFF && gd <= 0xFFFF);   // the grid dimensions are u16
  m->gw = (u16)gw;
  m->gd = (u16)gd;
  u32 refs = 0;
  for (u32 t = 0; t < ntri; t++) {
    k64_vec3_t p0, p1, p2;
    tri_verts(m, t, &p0, &p1, &p2);
    k64_aabb_t tb = k64_aabb_tri(p0, p1, p2, 0.f);
    span_t s = cells_of(m, tb.lo, tb.hi);
    refs += (u32)((s.x1 - s.x0 + 1) * (s.z1 - s.z0 + 1));
  }
  return refs;
}

static u32 mem_bytes(u32 ntri, u32 cells, u32 refs) {
  return ntri * sizeof(k64_vec3_t) + ntri * 2 + (cells + 1) * 2 + refs * 2;
}

u32 k64_colmesh_mem_size(const k64_vec3_t *verts, const u16 *idx, u16 ntri, float cell) {
  k64_colmesh_t m;
  u32 refs = layout(&m, verts, idx, ntri, cell);
  return mem_bytes(ntri, (u32)m.gw * m.gd, refs) + ntri * 12u;
}

bool k64_colmesh_build(k64_colmesh_t *m, const k64_vec3_t *verts, const u16 *idx, u16 ntri, float cell, void *mem,
                       u32 mem_size) {
  u32 refs = layout(m, verts, idx, ntri, cell), cells = (u32)m->gw * m->gd;
  u32 need = mem_bytes(ntri, cells, refs);
  if (refs > 0xFFFF || need > mem_size) return false;
  bool boxes = need + ntri * 12u <= mem_size;    // older callers sized the buffer without them
  u8 *p = mem;
  m->normals = (k64_vec3_t *)p;  p += ntri * sizeof(k64_vec3_t);
  m->tbox = NULL;
  if (boxes) {
    fill_tbox(m, (u16 *)p);
    m->tbox = (const u16 *)p;
    p += ntri * 12u;
  }
  m->stamp = (u16 *)p;           p += ntri * 2;
  m->cell_start = (u16 *)p;      p += (cells + 1) * 2;
  m->cell_tris = (u16 *)p;
  m->tick = 0;
  m->kin = NULL;
  m->nkin = 0;
  for (u32 c = 0; c <= cells; c++) m->cell_start[c] = 0;
  for (u32 t = 0; t < ntri; t++) {         // normals + per-cell counts
    k64_vec3_t a, b, c;
    tri_verts(m, t, &a, &b, &c);
    k64_vec3_t n = k64_vec3_cross(k64_vec3_sub(b, a), k64_vec3_sub(c, a));
    float l = k64_vec3_len(n);
    m->normals[t] = l > 1e-9f ? k64_vec3_scale(n, 1.f / l) : (k64_vec3_t){ 0 };
    m->stamp[t] = 0;
    k64_aabb_t tb = k64_aabb_tri(a, b, c, 0.f);
    span_t s = cells_of(m, tb.lo, tb.hi);
    for (s32 z = s.z0; z <= s.z1; z++)
      for (s32 x = s.x0; x <= s.x1; x++) m->cell_start[z * m->gw + x + 1]++;
  }
  for (u32 c = 0; c < cells; c++) m->cell_start[c + 1] += m->cell_start[c];
  // fill, using cell_start[c] as the write cursor, then shift back
  for (u32 t = 0; t < ntri; t++) {
    k64_vec3_t a, b, c;
    tri_verts(m, t, &a, &b, &c);
    k64_aabb_t tb = k64_aabb_tri(a, b, c, 0.f);
    span_t s = cells_of(m, tb.lo, tb.hi);
    for (s32 z = s.z0; z <= s.z1; z++)
      for (s32 x = s.x0; x <= s.x1; x++) m->cell_tris[m->cell_start[z * m->gw + x]++] = (u16)t;
  }
  for (u32 c = cells; c > 0; c--) m->cell_start[c] = m->cell_start[c - 1];
  m->cell_start[0] = 0;
  return true;
}

static u16 next_tick(k64_colmesh_t *m) {
  if (++m->tick == 0) {                    // wrapped: clear the marks
    for (u32 t = 0; t < m->ntri; t++) m->stamp[t] = 0;
    m->tick = 1;
  }
  return m->tick;
}

u32 k64_colmesh_query(k64_colmesh_t *m, const k64_aabb_t *box, u16 *out, u32 max) {
  if (!k64_aabb_overlap(box, &m->bounds)) return 0;
  u16 tk = next_tick(m);
  span_t s = cells_of(m, box->lo, box->hi);
  s32 q[6];
  if (m->tbox) qbox(m, box->lo, box->hi, q);
  u32 n = 0;
  if (m->tbox && s.x0 == s.x1 && s.z0 == s.z1) {
    // Fast path (the usual body query: a box inside one cell): no triangle can repeat, so no stamps, and the quantised box test is the
    // filter (its bounds are 1..2 steps wider than the triangle: a few extra candidates at the border, never a missing one; every
    // consumer measures the real distance afterwards).
    u32 c = (u32)(s.z0 * m->gw + s.x0), e = m->cell_start[c + 1];
    for (u32 i = m->cell_start[c]; i < e; i++) {
      u16 t = m->cell_tris[i];
      if (!qover(m, t, q)) continue;
      if (n < max) out[n++] = t;
    }
    return n;
  }
  for (s32 z = s.z0; z <= s.z1; z++)
    for (s32 x = s.x0; x <= s.x1; x++) {
      u32 c = (u32)(z * m->gw + x);
      for (u32 i = m->cell_start[c]; i < m->cell_start[c + 1]; i++) {
        u16 t = m->cell_tris[i];
        if (m->tbox && !qover(m, t, q)) continue;   // the exact test below keeps the result as before
        if (m->stamp[t] == tk) continue;
        m->stamp[t] = tk;
        k64_vec3_t a, b, cc;
        tri_verts(m, t, &a, &b, &cc);
        k64_aabb_t tb = k64_aabb_tri(a, b, cc, 0.f);
        if (!k64_aabb_overlap(box, &tb)) continue;
        if (n < max) out[n++] = t;
      }
    }
  return n;
}

static bool ray_one(k64_colmesh_t *m, k64_vec3_t from, k64_vec3_t to, k64_col_hit_t *hit) {
  k64_vec3_t d = k64_vec3_sub(to, from);
  // clip to the mesh bounds
  float t0 = 0.f, t1 = 1.f;
  const float *pf = &from.x, *pd = &d.x, *pl = &m->bounds.lo.x, *ph = &m->bounds.hi.x;
  for (int a = 0; a < 3; a++) {
    if (k64_fabsf(pd[a]) < 1e-9f) {
      if (pf[a] < pl[a] || pf[a] > ph[a]) return false;
      continue;
    }
    float inv = 1.f / pd[a], ta = (pl[a] - pf[a]) * inv, tb = (ph[a] - pf[a]) * inv;
    if (ta > tb) { float x = ta; ta = tb; tb = x; }
    if (ta > t0) t0 = ta;
    if (tb < t1) t1 = tb;
    if (t0 > t1) return false;
  }
  // grid walk over x / z from the entry point
  float ex = from.x + d.x * t0 - m->bounds.lo.x, ez = from.z + d.z * t0 - m->bounds.lo.z;
  s32 cx = clampi(k64_floori(ex * m->inv_cell), 0, m->gw - 1), cz = clampi(k64_floori(ez * m->inv_cell), 0, m->gd - 1);
  s32 sx = d.x > 0.f ? 1 : -1, sz = d.z > 0.f ? 1 : -1;
  float ox = from.x - m->bounds.lo.x, oz = from.z - m->bounds.lo.z;
  float tmx = INF, tmz = INF, tdx = INF, tdz = INF;
  if (k64_fabsf(d.x) > 1e-9f) {
    tmx = (((sx > 0 ? cx + 1 : cx) * m->cell) - ox) / d.x;
    tdx = m->cell / k64_fabsf(d.x);
  }
  if (k64_fabsf(d.z) > 1e-9f) {
    tmz = (((sz > 0 ? cz + 1 : cz) * m->cell) - oz) / d.z;
    tdz = m->cell / k64_fabsf(d.z);
  }
  u16 tk = next_tick(m);
  float best = INF;
  u16 best_tri = 0;
  s32 q[6];                                // the clipped segment's box (a hit lies inside it)
  if (m->tbox) {
    k64_vec3_t p0 = k64_vec3_add(from, k64_vec3_scale(d, t0)), p1 = k64_vec3_add(from, k64_vec3_scale(d, t1));
    k64_vec3_t lo = { p0.x < p1.x ? p0.x : p1.x, p0.y < p1.y ? p0.y : p1.y, p0.z < p1.z ? p0.z : p1.z };
    k64_vec3_t hi = { p0.x > p1.x ? p0.x : p1.x, p0.y > p1.y ? p0.y : p1.y, p0.z > p1.z ? p0.z : p1.z };
    qbox(m, lo, hi, q);
  }
  for (;;) {
    u32 c = (u32)(cz * m->gw + cx);
    for (u32 i = m->cell_start[c]; i < m->cell_start[c + 1]; i++) {
      u16 t = m->cell_tris[i];
      if (m->tbox) {                       // no stamp needed: a rejected triangle is rejected in every cell
        if (!qover(m, t, q)) continue;
        if (m->stamp[t] == tk) continue;
      } else if (m->stamp[t] == tk) {
        continue;
      }
      m->stamp[t] = tk;
      if (k64_vec3_dot(m->normals[t], d) >= 0.f) continue;   // back face or degenerate
      k64_vec3_t a, b, cc;
      float h;
      tri_verts(m, t, &a, &b, &cc);
      if (k64_col_seg_tri(from, to, a, b, cc, &h) && h < best) { best = h; best_tri = t; }
    }
    float tex = tmx < tmz ? tmx : tmz;
    if (best <= tex || tex >= t1) break;
    if (tmx < tmz) { cx += sx; tmx += tdx; if (cx < 0 || cx >= m->gw) break; }
    else { cz += sz; tmz += tdz; if (cz < 0 || cz >= m->gd) break; }
  }
  if (best > 1.f) return false;
  hit->t = best;
  hit->pos = k64_vec3_add(from, k64_vec3_scale(d, best));
  hit->normal = m->normals[best_tri];
  hit->id = best_tri;
  return true;
}

// ---- kinematic bodies -------------------------------------------------------------------------------

void k64_colmesh_attach(k64_colmesh_t *m, k64_colkin_t *kin, u16 n) {
  m->kin = kin;
  m->nkin = n;
}

void k64_colkin_init(k64_colkin_t *k, k64_colmesh_t *local, k64_vec3_t pos, float yaw) {
  k->mesh = local;
  k->pos = k->prev_pos = pos;
  k->yaw = k->prev_yaw = yaw;
  k->on = true;
}

void k64_colkin_set(k64_colkin_t *k, k64_vec3_t pos, float yaw) {
  k->prev_pos = k->pos;
  k->prev_yaw = k->yaw;
  k->pos = pos;
  k->yaw = yaw;
}

// rotate_y(a): x' = c x + s z, z' = -s x + c z
static k64_vec3_t rot_y(k64_vec3_t v, float s, float c) { return (k64_vec3_t){ c * v.x + s * v.z, v.y, -s * v.x + c * v.z }; }

k64_vec3_t k64_colkin_to_world(const k64_colkin_t *k, k64_vec3_t local) {
  float s, c;
  k64_sincosf(k->yaw, &s, &c);
  return k64_vec3_add(k->pos, rot_y(local, s, c));
}

k64_vec3_t k64_colkin_to_local(const k64_colkin_t *k, k64_vec3_t world) {
  float s, c;
  k64_sincosf(k->yaw, &s, &c);
  return rot_y(k64_vec3_sub(world, k->pos), -s, c);
}

bool k64_colmesh_ray(k64_colmesh_t *m, k64_vec3_t from, k64_vec3_t to, k64_col_hit_t *hit) {
  bool any = ray_one(m, from, to, hit);
  for (u16 i = 0; i < m->nkin; i++) {
    const k64_colkin_t *k = &m->kin[i];
    if (!k->on) continue;
    k64_col_hit_t h;
    if (!ray_one(k->mesh, k64_colkin_to_local(k, from), k64_colkin_to_local(k, to), &h) || (any && h.t >= hit->t)) continue;
    float s, c;
    k64_sincosf(k->yaw, &s, &c);
    hit->t = h.t;
    hit->pos = k64_vec3_add(from, k64_vec3_scale(k64_vec3_sub(to, from), h.t));
    hit->normal = rot_y(h.normal, s, c);
    hit->id = h.id;
    any = true;
  }
  return any;
}

bool k64_colmesh_cam_ray(void *mesh, k64_vec3_t from, k64_vec3_t to, float *t) {
  k64_col_hit_t h;
  if (!k64_colmesh_ray(mesh, from, to, &h)) return false;
  *t = h.t;
  return true;
}

bool k64_colmesh_cam_sweep(void *mesh, k64_vec3_t from, k64_vec3_t to, float radius, float *t) {
  k64_col_hit_t h;
  if (!k64_colmesh_sweep_sphere(mesh, from, to, radius, &h)) return false;
  *t = h.t;
  return true;
}

bool k64_colmesh_hit_ray(void *mesh, k64_vec3_t from, k64_vec3_t to, k64_col_hit_t *hit) {
  return k64_colmesh_ray(mesh, from, to, hit);
}

bool k64_colmesh_sphere_push(void *mesh, k64_vec3_t center, float radius, k64_vec3_t *push) {
  k64_colmesh_t *m = mesh;
  u16 tris[MAXQ];
  k64_vec3_t c = center;
  float r2 = radius * radius;
  for (int pass = 0; pass < 2; pass++) {
    k64_aabb_t box = { { c.x - radius, c.y - radius, c.z - radius }, { c.x + radius, c.y + radius, c.z + radius } };
    u32 n = k64_colmesh_query(m, &box, tris, MAXQ);
    bool moved = false;
    for (u32 i = 0; i < n; i++) {
      u16 t = tris[i];
      k64_vec3_t tn = m->normals[t];
      if (tn.y > 0.7f || (tn.x == 0.f && tn.y == 0.f && tn.z == 0.f)) continue;
      k64_vec3_t a, b, cc;
      tri_verts(m, t, &a, &b, &cc);
      float pd = k64_vec3_dot(k64_vec3_sub(c, a), tn);
      if (pd < 0.f || pd >= radius) continue;
      k64_vec3_t q = k64_col_closest_tri(c, a, b, cc), dv = k64_vec3_sub(c, q);
      float d2 = k64_vec3_dot(dv, dv);
      if (d2 >= r2) continue;
      float d = k64_sqrtf(d2);
      k64_vec3_t nn = d > 1e-5f ? k64_vec3_scale(dv, 1.f / d) : tn;
      c = k64_vec3_add(c, k64_vec3_scale(nn, radius - d));
      moved = true;
    }
    if (!moved) break;
  }
  *push = k64_vec3_sub(c, center);
  return push->x != 0.f || push->y != 0.f || push->z != 0.f;
}

// ---- swept sphere ------------------------------------------------------------------------------------

// Is p (on the plane of abc) inside the triangle? Barycentric, a hair of tolerance for seams.
static bool point_in_tri(k64_vec3_t p, k64_vec3_t a, k64_vec3_t b, k64_vec3_t c) {
  k64_vec3_t v0 = k64_vec3_sub(b, a), v1 = k64_vec3_sub(c, a), v2 = k64_vec3_sub(p, a);
  float d00 = k64_vec3_dot(v0, v0), d01 = k64_vec3_dot(v0, v1), d11 = k64_vec3_dot(v1, v1);
  float d20 = k64_vec3_dot(v2, v0), d21 = k64_vec3_dot(v2, v1);
  float den = d00 * d11 - d01 * d01;
  if (den < 1e-12f) return false;
  float v = (d11 * d20 - d01 * d21) / den, w = (d00 * d21 - d01 * d20) / den;
  const float e = -1e-5f;
  return v >= e && w >= e && v + w <= 1.f - e;
}

// Sphere of radius r with centre going from -> from + d against one one-sided triangle (unit normal
// n). On a hit before *best: *best = fraction, *pt = contact point on the triangle, *nrm = normal.
static void sweep_tri(k64_vec3_t from, k64_vec3_t d, float r, k64_vec3_t a, k64_vec3_t b, k64_vec3_t c, k64_vec3_t n,
                      float *best, k64_vec3_t *pt, k64_vec3_t *nrm) {
  float d0 = k64_vec3_dot(n, k64_vec3_sub(from, a));
  if (d0 < 0.f) return;                                     // behind the triangle: one-sided
  float nd = k64_vec3_dot(n, d);
  // start already touching: a hit at 0 only if the sphere is moving into the surface
  k64_vec3_t q = k64_col_closest_tri(from, a, b, c), dv = k64_vec3_sub(from, q);
  float d2 = k64_vec3_dot(dv, dv);
  if (d2 < r * r) {
    if (k64_vec3_dot(dv, d) < 0.f && *best > 0.f) {
      float l = k64_sqrtf(d2);
      *best = 0.f;
      *pt = q;
      *nrm = l > 1e-6f ? k64_vec3_scale(dv, 1.f / l) : n;
    }
    return;
  }
  // face: the centre reaches the plane offset by r, and the touching point lies inside
  if (nd < 0.f) {
    float t = (r - d0) / nd;
    if (t >= 0.f && t <= 1.f && t < *best) {
      k64_vec3_t p = k64_vec3_sub(k64_vec3_add(from, k64_vec3_scale(d, t)), k64_vec3_scale(n, r));
      if (point_in_tri(p, a, b, c)) { *best = t; *pt = p; *nrm = n; }
    }
  }
  // edges (capsule of radius r around each) and vertices (spheres)
  k64_vec3_t vs[3] = { a, b, c };
  float dd = k64_vec3_dot(d, d);
  for (int i = 0; i < 3; i++) {
    k64_vec3_t p0 = vs[i], p1 = vs[(i + 1) % 3];
    float t;
    if (k64_col_seg_sphere(from, k64_vec3_add(from, d), p0, r, &t) && t < *best) {
      k64_vec3_t cen = k64_vec3_add(from, k64_vec3_scale(d, t)), nv = k64_vec3_scale(k64_vec3_sub(cen, p0), 1.f / r);
      if (k64_vec3_dot(nv, d) < 0.f && k64_vec3_dot(n, k64_vec3_sub(cen, a)) >= 0.f) { *best = t; *pt = p0; *nrm = nv; }
    }
    k64_vec3_t e = k64_vec3_sub(p1, p0), m = k64_vec3_sub(from, p0);
    float l2 = k64_vec3_dot(e, e), ed = k64_vec3_dot(e, d), em = k64_vec3_dot(e, m);
    float qa = l2 * dd - ed * ed;
    if (qa < 1e-9f * l2 * dd || l2 < 1e-12f) continue;      // parallel to the edge: its ends decide
    float qb = l2 * k64_vec3_dot(m, d) - em * ed, qc = l2 * (k64_vec3_dot(m, m) - r * r) - em * em;
    float disc = qb * qb - qa * qc;
    if (disc < 0.f) continue;
    t = (-qb - k64_sqrtf(disc)) / qa;
    if (t < 0.f || t > 1.f || t >= *best) continue;
    float s = em + t * ed;
    if (s < 0.f || s > l2) continue;
    k64_vec3_t cp = k64_vec3_add(p0, k64_vec3_scale(e, s / l2));
    k64_vec3_t cen = k64_vec3_add(from, k64_vec3_scale(d, t)), nv = k64_vec3_scale(k64_vec3_sub(cen, cp), 1.f / r);
    if (k64_vec3_dot(nv, d) < 0.f && k64_vec3_dot(n, k64_vec3_sub(cen, a)) >= 0.f) { *best = t; *pt = cp; *nrm = nv; }
  }
}

// One mesh (no bodies): nearest hit of the swept sphere over the grid cells of its bounding box.
static bool sweep_one(k64_colmesh_t *m, k64_vec3_t from, k64_vec3_t to, float r, k64_col_hit_t *hit) {
  k64_vec3_t d = k64_vec3_sub(to, from);
  k64_aabb_t box = { { (from.x < to.x ? from.x : to.x) - r, (from.y < to.y ? from.y : to.y) - r, (from.z < to.z ? from.z : to.z) - r },
                     { (from.x > to.x ? from.x : to.x) + r, (from.y > to.y ? from.y : to.y) + r, (from.z > to.z ? from.z : to.z) + r } };
  if (!k64_aabb_overlap(&box, &m->bounds)) return false;
  span_t s = cells_of(m, box.lo, box.hi);
  u16 tk = next_tick(m);
  s32 q[6];
  if (m->tbox) qbox(m, box.lo, box.hi, q);
  float best = 2.f;
  k64_vec3_t pt = { 0 }, nrm = { 0 };
  u16 best_tri = 0;
  for (s32 z = s.z0; z <= s.z1; z++)
    for (s32 x = s.x0; x <= s.x1; x++) {
      u32 c = (u32)(z * m->gw + x);
      for (u32 i = m->cell_start[c]; i < m->cell_start[c + 1]; i++) {
        u16 t = m->cell_tris[i];
        if (m->tbox && !qover(m, t, q)) continue;
        if (m->stamp[t] == tk) continue;
        m->stamp[t] = tk;
        k64_vec3_t tn = m->normals[t];
        if (tn.x == 0.f && tn.y == 0.f && tn.z == 0.f) continue;
        k64_vec3_t a, b, cc;
        tri_verts(m, t, &a, &b, &cc);
        k64_aabb_t tb = k64_aabb_tri(a, b, cc, 0.f);
        if (!k64_aabb_overlap(&box, &tb)) continue;
        float was = best;
        sweep_tri(from, d, r, a, b, cc, tn, &best, &pt, &nrm);
        if (best < was) best_tri = t;
      }
    }
  if (best > 1.f) return false;
  hit->t = best;
  hit->pos = pt;
  hit->normal = nrm;
  hit->id = best_tri;
  return true;
}

bool k64_colmesh_sweep_sphere(k64_colmesh_t *m, k64_vec3_t from, k64_vec3_t to, float r, k64_col_hit_t *hit) {
  bool any = sweep_one(m, from, to, r, hit);
  for (u16 i = 0; i < m->nkin; i++) {
    const k64_colkin_t *k = &m->kin[i];
    if (!k->on) continue;
    k64_col_hit_t h;
    if (!sweep_one(k->mesh, k64_colkin_to_local(k, from), k64_colkin_to_local(k, to), r, &h) || (any && h.t >= hit->t)) continue;
    float s, c;
    k64_sincosf(k->yaw, &s, &c);
    hit->t = h.t;
    hit->pos = k64_colkin_to_world(k, h.pos);
    hit->normal = rot_y(h.normal, s, c);
    hit->id = ((u32)(i + 1) << 16) | h.id;
    any = true;
  }
  return any;
}

void k64_colmesh_mover_init(k64_colmesh_mover_t *mv, k64_vec3_t feet, float radius, float height) {
  mv->pos = feet;
  mv->radius = radius;
  mv->height = height;
  mv->step = 0.3f;
  mv->snap = 0.35f;
  mv->slope_cos = 0.69f;
  mv->ride = -1;
}

// Pushes the capsule out of the gathered triangles once.
static void resolve(const k64_colmesh_t *m, k64_colmesh_mover_t *mv, const u16 *tris, u32 n, k64_colmesh_result_t *res) {
  float r = mv->radius, r2 = r * r;
  float span = mv->height - 2.f * r;
  s32 ns = span > 0.f ? (s32)(span / r) + 2 : 1;           // spheres, at most r apart
  for (s32 s = 0; s < ns; s++) {
    float cy_off = r + (ns > 1 ? span * (float)s / (float)(ns - 1) : 0.f);
    for (u32 i = 0; i < n; i++) {
      u16 t = tris[i];
      k64_vec3_t tn = m->normals[t];
      if (tn.x == 0.f && tn.y == 0.f && tn.z == 0.f) continue;
      k64_vec3_t a, b, c, ctr = { mv->pos.x, mv->pos.y + cy_off, mv->pos.z };
      tri_verts(m, t, &a, &b, &c);
      float pd = k64_vec3_dot(k64_vec3_sub(ctr, a), tn);
      if (pd < 0.f || pd >= r) continue;                    // behind (one-sided) or off the plane
      k64_vec3_t q = k64_col_closest_tri(ctr, a, b, c), dv = k64_vec3_sub(ctr, q);
      float d2 = k64_vec3_dot(dv, dv);
      if (d2 >= r2) continue;
      float dist = k64_sqrtf(d2);
      k64_vec3_t nn = dist > 1e-5f ? k64_vec3_scale(dv, 1.f / dist) : tn;
      bool face = k64_vec3_dot(nn, tn) > 0.999f;
      float hxz2 = dv.x * dv.x + dv.z * dv.z, lift = q.y - mv->pos.y;
      if (r - dist > 1e-4f) res->contacts++;               // resting contacts do not count as pushes
      if (nn.y >= mv->slope_cos) {                          // floor: straight up
        float up = face ? (r - dist) / nn.y : q.y + k64_sqrtf(r2 - hxz2) - ctr.y;
        if (up > 0.f) mv->pos.y += up;
        res->ground = true;
        res->ground_n = tn;
      } else if (s == 0 && lift <= mv->step && lift > -r && (tn.y >= mv->slope_cos || k64_fabsf(tn.y) < 0.3f)) {
        float up = q.y + k64_sqrtf(r2 - hxz2) - ctr.y;      // ledge / stair edge: climb it
        if (up > 0.f) mv->pos.y += up;
        res->ground = true;
        res->ground_n = (k64_vec3_t){ 0, 1, 0 };
      } else if (nn.y <= -0.3f) {                           // ceiling
        mv->pos = k64_vec3_add(mv->pos, k64_vec3_scale(nn, r - dist));
        res->ceiling = true;
      } else {                                              // wall: sideways only
        float hl = k64_sqrtf(hxz2);
        k64_vec3_t h = hl > 1e-5f ? (k64_vec3_t){ dv.x / hl, 0.f, dv.z / hl } : k64_vec3_normalize((k64_vec3_t){ tn.x, 0.f, tn.z });
        float dy = dv.y, need = k64_sqrtf(r2 - dy * dy) - hl;
        if (need > 0.f) mv->pos = k64_vec3_add(mv->pos, k64_vec3_scale(h, need));
        res->wall = true;
        res->wall_n = h;
      }
    }
  }
}

static u32 gather(k64_colmesh_t *m, const k64_colmesh_mover_t *mv, float below, u16 *tris) {
  float r = mv->radius + 0.05f;
  k64_aabb_t box = { { mv->pos.x - r, mv->pos.y - below - 0.05f, mv->pos.z - r },
                     { mv->pos.x + r, mv->pos.y + mv->height + 0.05f, mv->pos.z + r } };
  return k64_colmesh_query(m, &box, tris, MAXQ);
}

// Move + push-out against one mesh (no bodies); adds to *res.
static void move_one(k64_colmesh_t *m, k64_colmesh_mover_t *mv, k64_vec3_t delta, bool was_ground,
                     k64_colmesh_result_t *res) {
  u16 tris[MAXQ];
  float len = k64_vec3_len(delta), stepl = mv->radius * 0.5f;
  s32 n = (s32)(len / stepl) + 1;
  if (n > 32) n = 32;
  k64_vec3_t d = k64_vec3_scale(delta, 1.f / (float)n);
  for (s32 i = 0; i < n; i++) {
    mv->pos = k64_vec3_add(mv->pos, d);
    u32 nt = gather(m, mv, 0.f, tris);
    for (int it = 0; it < 3; it++) {       // a few passes: one push can cause another
      u16 before = res->contacts;
      resolve(m, mv, tris, nt, res);
      if (res->contacts == before) break;
    }
  }
  if (!res->ground && was_ground && delta.y <= 0.f && mv->snap > 0.f) {   // stay glued going down
    k64_col_hit_t h;
    k64_vec3_t from = { mv->pos.x, mv->pos.y + mv->radius, mv->pos.z };
    k64_vec3_t to = { mv->pos.x, mv->pos.y - mv->snap, mv->pos.z };
    if (ray_one(m, from, to, &h) && h.normal.y >= mv->slope_cos) {
      mv->pos.y = h.pos.y;
      res->ground = true;
      res->ground_n = h.normal;
    }
  }
}

void k64_colmesh_move(k64_colmesh_t *m, k64_colmesh_mover_t *mv, k64_vec3_t delta, bool was_ground,
                      k64_colmesh_result_t *res) {
  *res = (k64_colmesh_result_t){ 0 };
  res->ride = -1;
  s16 ride = was_ground && mv->ride >= 0 && mv->ride < (s16)m->nkin && m->kin[mv->ride].on ? mv->ride : -1;
  if (ride >= 0) {                         // carried by the body stood on: its motion since last tick
    const k64_colkin_t *k = &m->kin[ride];
    float s, c;
    k64_sincosf(k->prev_yaw, &s, &c);
    k64_vec3_t local = rot_y(k64_vec3_sub(mv->pos, k->prev_pos), -s, c);
    k64_vec3_t now = k64_colkin_to_world(k, local);
    res->carry = k64_vec3_sub(now, mv->pos);
    res->carry_yaw = k->yaw - k->prev_yaw;
    mv->pos = now;
  }
  // the level (no ground snap while riding: it could pull the feet through a thin platform)
  move_one(m, mv, delta, was_ground && ride < 0, res);
  // then out of every body, in its local space
  for (u16 i = 0; i < m->nkin; i++) {
    const k64_colkin_t *k = &m->kin[i];
    if (!k->on) continue;
    float s, c;
    k64_sincosf(k->yaw, &s, &c);
    k64_colmesh_mover_t lm = *mv;
    lm.pos = rot_y(k64_vec3_sub(mv->pos, k->pos), -s, c);
    k64_aabb_t b = k->mesh->bounds;           // cheap reject: capsule box vs the body's bounds
    float r = mv->radius + mv->snap;
    if (lm.pos.x + r < b.lo.x || lm.pos.x - r > b.hi.x || lm.pos.z + r < b.lo.z || lm.pos.z - r > b.hi.z ||
        lm.pos.y + mv->height < b.lo.y || lm.pos.y - mv->snap > b.hi.y)
      continue;
    k64_colmesh_result_t lr = { 0 };
    move_one(k->mesh, &lm, (k64_vec3_t){ 0.f, 0.f, 0.f }, ride == (s16)i && delta.y <= 0.f, &lr);
    mv->pos = k64_vec3_add(k->pos, rot_y(lm.pos, s, c));
    res->contacts += lr.contacts;
    if (lr.ground) {
      res->ground = true;
      res->ground_n = rot_y(lr.ground_n, s, c);
      res->ride = (s16)i;
    }
    if (lr.wall) {
      res->wall = true;
      res->wall_n = rot_y(lr.wall_n, s, c);
    }
    if (lr.ceiling) res->ceiling = true;
  }
  mv->ride = res->ride;
}
