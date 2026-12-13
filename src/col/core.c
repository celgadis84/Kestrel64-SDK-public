// kestrel64-sdk — collision primitives (see k64/col/core.h).
#include <k64/col/core.h>

static float minf(float a, float b) { return a < b ? a : b; }
static float maxf(float a, float b) { return a > b ? a : b; }

k64_aabb_t k64_aabb_union(const k64_aabb_t *a, const k64_aabb_t *b) {
  return (k64_aabb_t){ { minf(a->lo.x, b->lo.x), minf(a->lo.y, b->lo.y), minf(a->lo.z, b->lo.z) },
                       { maxf(a->hi.x, b->hi.x), maxf(a->hi.y, b->hi.y), maxf(a->hi.z, b->hi.z) } };
}

k64_aabb_t k64_aabb_tri(k64_vec3_t a, k64_vec3_t b, k64_vec3_t c, float r) {
  return (k64_aabb_t){ { minf(a.x, minf(b.x, c.x)) - r, minf(a.y, minf(b.y, c.y)) - r, minf(a.z, minf(b.z, c.z)) - r },
                       { maxf(a.x, maxf(b.x, c.x)) + r, maxf(a.y, maxf(b.y, c.y)) + r, maxf(a.z, maxf(b.z, c.z)) + r } };
}

bool k64_col_seg_aabb(k64_vec3_t from, k64_vec3_t to, const k64_aabb_t *b, float *t, k64_vec3_t *normal) {
  k64_vec3_t d = k64_vec3_sub(to, from);
  const float *pf = &from.x, *pd = &d.x, *pl = &b->lo.x, *ph = &b->hi.x;
  float t0 = 0.f, t1 = 1.f;
  int axis = -1;
  float side = 0.f;
  for (int a = 0; a < 3; a++) {
    if (k64_fabsf(pd[a]) < 1e-9f) {
      if (pf[a] < pl[a] || pf[a] > ph[a]) return false;
      continue;
    }
    float inv = 1.f / pd[a], ta = (pl[a] - pf[a]) * inv, tb = (ph[a] - pf[a]) * inv, s = -1.f;
    if (ta > tb) { float x = ta; ta = tb; tb = x; s = 1.f; }
    if (ta > t0) { t0 = ta; axis = a; side = s; }
    if (tb < t1) t1 = tb;
    if (t0 > t1) return false;
  }
  if (axis < 0) return false;              // started inside
  *t = t0;
  if (normal) {
    *normal = (k64_vec3_t){ 0 };
    (&normal->x)[axis] = side;
  }
  return true;
}

bool k64_col_seg_tri(k64_vec3_t from, k64_vec3_t to, k64_vec3_t a, k64_vec3_t b, k64_vec3_t c, float *t) {
  k64_vec3_t d = k64_vec3_sub(to, from), e1 = k64_vec3_sub(b, a), e2 = k64_vec3_sub(c, a);
  k64_vec3_t p = k64_vec3_cross(d, e2);
  float det = k64_vec3_dot(e1, p);
  if (k64_fabsf(det) < 1e-12f) return false;
  float inv = 1.f / det;
  k64_vec3_t s = k64_vec3_sub(from, a);
  float u = k64_vec3_dot(s, p) * inv;
  if (u < 0.f || u > 1.f) return false;
  k64_vec3_t q = k64_vec3_cross(s, e1);
  float v = k64_vec3_dot(d, q) * inv;
  if (v < 0.f || u + v > 1.f) return false;
  float h = k64_vec3_dot(e2, q) * inv;
  if (h < 0.f || h > 1.f) return false;
  *t = h;
  return true;
}

bool k64_col_seg_sphere(k64_vec3_t from, k64_vec3_t to, k64_vec3_t center, float r, float *t) {
  k64_vec3_t d = k64_vec3_sub(to, from), m = k64_vec3_sub(from, center);
  float c = k64_vec3_dot(m, m) - r * r;
  if (c <= 0.f) return false;              // started inside
  float a = k64_vec3_dot(d, d), b = k64_vec3_dot(m, d);
  if (b >= 0.f || a < 1e-12f) return false;
  float disc = b * b - a * c;
  if (disc < 0.f) return false;
  float h = (-b - k64_sqrtf(disc)) / a;
  if (h > 1.f) return false;
  *t = h;
  return true;
}

k64_vec3_t k64_col_closest_tri(k64_vec3_t p, k64_vec3_t a, k64_vec3_t b, k64_vec3_t c) {
  k64_vec3_t ab = k64_vec3_sub(b, a), ac = k64_vec3_sub(c, a), ap = k64_vec3_sub(p, a);
  float d1 = k64_vec3_dot(ab, ap), d2 = k64_vec3_dot(ac, ap);
  if (d1 <= 0.f && d2 <= 0.f) return a;
  k64_vec3_t bp = k64_vec3_sub(p, b);
  float d3 = k64_vec3_dot(ab, bp), d4 = k64_vec3_dot(ac, bp);
  if (d3 >= 0.f && d4 <= d3) return b;
  float vc = d1 * d4 - d3 * d2;
  if (vc <= 0.f && d1 >= 0.f && d3 <= 0.f) return k64_vec3_add(a, k64_vec3_scale(ab, d1 / (d1 - d3)));
  k64_vec3_t cp = k64_vec3_sub(p, c);
  float d5 = k64_vec3_dot(ab, cp), d6 = k64_vec3_dot(ac, cp);
  if (d6 >= 0.f && d5 <= d6) return c;
  float vb = d5 * d2 - d1 * d6;
  if (vb <= 0.f && d2 >= 0.f && d6 <= 0.f) return k64_vec3_add(a, k64_vec3_scale(ac, d2 / (d2 - d6)));
  float va = d3 * d6 - d5 * d4;
  if (va <= 0.f && (d4 - d3) >= 0.f && (d5 - d6) >= 0.f)
    return k64_vec3_add(b, k64_vec3_scale(k64_vec3_sub(c, b), (d4 - d3) / ((d4 - d3) + (d5 - d6))));
  float den = 1.f / (va + vb + vc);
  return k64_vec3_add(a, k64_vec3_add(k64_vec3_scale(ab, vb * den), k64_vec3_scale(ac, vc * den)));
}

k64_vec3_t k64_col_closest_aabb(k64_vec3_t p, const k64_aabb_t *b) {
  return (k64_vec3_t){ k64_clampf(p.x, b->lo.x, b->hi.x), k64_clampf(p.y, b->lo.y, b->hi.y),
                       k64_clampf(p.z, b->lo.z, b->hi.z) };
}

bool k64_col_sphere_sphere(k64_vec3_t c0, float r0, k64_vec3_t c1, float r1, k64_vec3_t *push) {
  k64_vec3_t d = k64_vec3_sub(c0, c1);
  float r = r0 + r1, l2 = k64_vec3_dot(d, d);
  if (l2 >= r * r) return false;
  float l = k64_sqrtf(l2);
  *push = l > 1e-6f ? k64_vec3_scale(d, (r - l) / l) : (k64_vec3_t){ 0.f, r, 0.f };
  return true;
}

bool k64_col_sphere_aabb(k64_vec3_t c, float r, const k64_aabb_t *b, k64_vec3_t *push) {
  k64_vec3_t q = k64_col_closest_aabb(c, b), d = k64_vec3_sub(c, q);
  float l2 = k64_vec3_dot(d, d);
  if (l2 >= r * r) return false;
  if (l2 > 1e-12f) {
    float l = k64_sqrtf(l2);
    *push = k64_vec3_scale(d, (r - l) / l);
    return true;
  }
  // centre inside the box: leave by the nearest face
  float e[6] = { c.x - b->lo.x, b->hi.x - c.x, c.y - b->lo.y, b->hi.y - c.y, c.z - b->lo.z, b->hi.z - c.z };
  int k = 0;
  for (int i = 1; i < 6; i++)
    if (e[i] < e[k]) k = i;
  *push = (k64_vec3_t){ 0 };
  (&push->x)[k >> 1] = (k & 1) ? e[k] + r : -(e[k] + r);
  return true;
}
