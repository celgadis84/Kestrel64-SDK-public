// kestrel64-sdk — procedural geometry (see k64/geo.h).
#include <k64/geo.h>
#include <k64/cpu.h>

#define GEO_BATCH 7                       // quads per VTX load (28 cache slots)

void k64_geo_init(k64_geo_t *g, k64_vtx_t *buf, u32 cap_quads, float unit) {
  g->v = buf;
  g->nq = 0;
  g->cap = cap_quads;
  g->unit = unit;
  g->tw = g->th = 0.f;
  g->org = (k64_vec3_t){ 0, 0, 0 };
  g->ax = (k64_vec3_t){ 1, 0, 0 };
  g->ay = (k64_vec3_t){ 0, 1, 0 };
  g->az = (k64_vec3_t){ 0, 0, 1 };
  g->r = g->g = g->b = g->a = 255;
  g->full = false;
}

void k64_geo_place_basis(k64_geo_t *g, k64_vec3_t org, k64_vec3_t ax, k64_vec3_t ay, k64_vec3_t az) {
  g->org = org;
  g->ax = ax;
  g->ay = ay;
  g->az = az;
}

void k64_geo_place(k64_geo_t *g, k64_vec3_t org, float yaw) {
  float c = k64_cosf(yaw), s = k64_sinf(yaw);
  k64_geo_place_basis(g, org, (k64_vec3_t){ c, 0, -s }, (k64_vec3_t){ 0, 1, 0 }, (k64_vec3_t){ s, 0, c });
}

static k64_vec3_t rot(const k64_geo_t *g, k64_vec3_t p) {
  return (k64_vec3_t){ p.x * g->ax.x + p.y * g->ay.x + p.z * g->az.x, p.x * g->ax.y + p.y * g->ay.y + p.z * g->az.y,
                       p.x * g->ax.z + p.y * g->ay.z + p.z * g->az.z };
}

static s16 to_s16(float f) {
  s32 i = k64_floori(f + 0.5f);
  return (s16)(i < -32768 ? -32768 : i > 32767 ? 32767 : i);
}

// s10.5 texels, clamped to the coordinate range
static s16 to_st(float rep, float size) {
  float t = rep * size * 32.f;
  return (s16)(t < -32767.f ? -32767 : t > 32767.f ? 32767 : k64_floori(t + 0.5f));
}

void k64_geo_quad_ex(k64_geo_t *g, const k64_vec3_t p[4], const float uv[4][2], const u8 (*col)[4],
                     const k64_vec3_t *n) {
  if (g->nq >= g->cap) { g->full = true; return; }
  k64_vec3_t fn;
  if (!n) {
    // face normal: the larger of the two corner crosses (a collapsed edge leaves the other)
    k64_vec3_t a = k64_vec3_cross(k64_vec3_sub(p[1], p[0]), k64_vec3_sub(p[3], p[0]));
    k64_vec3_t b = k64_vec3_cross(k64_vec3_sub(p[2], p[1]), k64_vec3_sub(p[0], p[1]));
    fn = k64_vec3_dot(a, a) >= k64_vec3_dot(b, b) ? a : b;
    float l = k64_vec3_len(fn);
    fn = l > 1e-9f ? k64_vec3_scale(fn, 1.f / l) : (k64_vec3_t){ 0, 1, 0 };
  }
  k64_vtx_t *v = &g->v[g->nq++ * 4];
  for (u32 i = 0; i < 4; i++) {
    k64_vec3_t q = k64_vec3_add(rot(g, p[i]), g->org);
    k64_vec3_t nn = rot(g, n ? n[i] : fn);
    v[i].x = to_s16(q.x * g->unit);
    v[i].y = to_s16(q.y * g->unit);
    v[i].z = to_s16(q.z * g->unit);
    v[i].norm = k64_kgfx_pack_normal(nn.x, nn.y, nn.z);
    if (col) { v[i].r = col[i][0]; v[i].g = col[i][1]; v[i].b = col[i][2]; v[i].a = col[i][3]; }
    else { v[i].r = g->r; v[i].g = g->g; v[i].b = g->b; v[i].a = g->a; }
    v[i].s = uv ? to_st(uv[i][0], g->tw) : 0;
    v[i].t = uv ? to_st(uv[i][1], g->th) : 0;
  }
}

static float rep(float len, float tile) { return tile > 0.f ? len / tile : 1.f; }

void k64_geo_quad(k64_geo_t *g, k64_vec3_t p0, k64_vec3_t p1, k64_vec3_t p2, k64_vec3_t p3, float tu, float tv) {
  k64_vec3_t p[4] = { p0, p1, p2, p3 };
  float u0 = rep(k64_vec3_len(k64_vec3_sub(p1, p0)), tu), u1 = rep(k64_vec3_len(k64_vec3_sub(p2, p3)), tu);
  float v0 = rep(k64_vec3_len(k64_vec3_sub(p3, p0)), tv), v1 = rep(k64_vec3_len(k64_vec3_sub(p2, p1)), tv);
  float uv[4][2] = { { 0, v0 }, { u0, v1 }, { u1, 0 }, { 0, 0 } };
  k64_geo_quad_ex(g, p, uv, 0, 0);
}

void k64_geo_box(k64_geo_t *g, k64_vec3_t lo, k64_vec3_t hi, float tu, float tv, u32 faces) {
  float x0 = lo.x, y0 = lo.y, z0 = lo.z, x1 = hi.x, y1 = hi.y, z1 = hi.z;
#define V(x, y, z) ((k64_vec3_t){ x, y, z })
  if (faces & K64_GEO_PZ) k64_geo_quad(g, V(x0, y0, z1), V(x1, y0, z1), V(x1, y1, z1), V(x0, y1, z1), tu, tv);
  if (faces & K64_GEO_NZ) k64_geo_quad(g, V(x1, y0, z0), V(x0, y0, z0), V(x0, y1, z0), V(x1, y1, z0), tu, tv);
  if (faces & K64_GEO_PX) k64_geo_quad(g, V(x1, y0, z1), V(x1, y0, z0), V(x1, y1, z0), V(x1, y1, z1), tu, tv);
  if (faces & K64_GEO_NX) k64_geo_quad(g, V(x0, y0, z0), V(x0, y0, z1), V(x0, y1, z1), V(x0, y1, z0), tu, tv);
  if (faces & K64_GEO_PY) k64_geo_quad(g, V(x0, y1, z1), V(x1, y1, z1), V(x1, y1, z0), V(x0, y1, z0), tu, tu);
  if (faces & K64_GEO_NY) k64_geo_quad(g, V(x0, y0, z0), V(x1, y0, z0), V(x1, y0, z1), V(x0, y0, z1), tu, tu);
}

void k64_geo_gable(k64_geo_t *g, k64_vec3_t lo, k64_vec3_t hi, float h, float ov, bool along_x, float tu, float tv) {
  float y0 = lo.y, y1 = lo.y + h;
  if (along_x) {
    float x0 = lo.x - ov, x1 = hi.x + ov, z0 = lo.z - ov, z1 = hi.z + ov, zm = (lo.z + hi.z) * 0.5f;
    k64_geo_quad(g, V(x0, y0, z1), V(x1, y0, z1), V(x1, y1, zm), V(x0, y1, zm), tu, tv);
    k64_geo_quad(g, V(x1, y0, z0), V(x0, y0, z0), V(x0, y1, zm), V(x1, y1, zm), tu, tv);
    k64_geo_quad(g, V(hi.x, y0, hi.z), V(hi.x, y0, lo.z), V(hi.x, y1, zm), V(hi.x, y1, zm), tu, tv);
    k64_geo_quad(g, V(lo.x, y0, lo.z), V(lo.x, y0, hi.z), V(lo.x, y1, zm), V(lo.x, y1, zm), tu, tv);
  } else {
    float x0 = lo.x - ov, x1 = hi.x + ov, z0 = lo.z - ov, z1 = hi.z + ov, xm = (lo.x + hi.x) * 0.5f;
    k64_geo_quad(g, V(x1, y0, z1), V(x1, y0, z0), V(xm, y1, z0), V(xm, y1, z1), tu, tv);
    k64_geo_quad(g, V(x0, y0, z0), V(x0, y0, z1), V(xm, y1, z1), V(xm, y1, z0), tu, tv);
    k64_geo_quad(g, V(lo.x, y0, hi.z), V(hi.x, y0, hi.z), V(xm, y1, hi.z), V(xm, y1, hi.z), tu, tv);
    k64_geo_quad(g, V(hi.x, y0, lo.z), V(lo.x, y0, lo.z), V(xm, y1, lo.z), V(xm, y1, lo.z), tu, tv);
  }
}

void k64_geo_cyl(k64_geo_t *g, k64_vec3_t c, float r0, float r1, float h, u32 sides, float tu, float tv, bool caps) {
  if (sides < 3) sides = 3;
  if (sides > 32) sides = 32;
  float slope = (r0 - r1) / (h > 1e-6f ? h : 1e-6f);   // normal tilt of a frustum
  float vr = tv > 0.f ? h / tv : 1.f;
  float ca = 1.f, sa = 0.f;
  for (u32 i = 0; i < sides; i++) {
    float a1 = 2.f * K64_PI * (float)(i + 1) / (float)sides;
    float cb = k64_cosf(a1), sb = k64_sinf(a1);
    k64_vec3_t p[4] = { { c.x + r0 * ca, c.y, c.z - r0 * sa }, { c.x + r0 * cb, c.y, c.z - r0 * sb },
                        { c.x + r1 * cb, c.y + h, c.z - r1 * sb }, { c.x + r1 * ca, c.y + h, c.z - r1 * sa } };
    k64_vec3_t na = k64_vec3_normalize((k64_vec3_t){ ca, slope, -sa });
    k64_vec3_t nb = k64_vec3_normalize((k64_vec3_t){ cb, slope, -sb });
    k64_vec3_t n[4] = { na, nb, nb, na };
    float u0 = tu * (float)i / (float)sides, u1 = tu * (float)(i + 1) / (float)sides;
    float uv[4][2] = { { u0, vr }, { u1, vr }, { u1, 0 }, { u0, 0 } };
    k64_geo_quad_ex(g, p, uv, 0, n);
    if (caps) {
      // fan as quads with the centre twice (the second triangle collapses)
      float cuv[4][2] = { { 0.5f + 0.5f * ca, 0.5f + 0.5f * sa }, { 0.5f + 0.5f * cb, 0.5f + 0.5f * sb },
                          { 0.5f, 0.5f }, { 0.5f, 0.5f } };
      if (r1 > 0.f) {
        k64_vec3_t t[4] = { p[3], p[2], { c.x, c.y + h, c.z }, { c.x, c.y + h, c.z } };
        k64_vec3_t up[4] = { { 0, 1, 0 }, { 0, 1, 0 }, { 0, 1, 0 }, { 0, 1, 0 } };
        k64_geo_quad_ex(g, t, cuv, 0, up);
      }
      if (r0 > 0.f) {
        k64_vec3_t b[4] = { p[1], p[0], { c.x, c.y, c.z }, { c.x, c.y, c.z } };
        k64_vec3_t dn[4] = { { 0, -1, 0 }, { 0, -1, 0 }, { 0, -1, 0 }, { 0, -1, 0 } };
        k64_geo_quad_ex(g, b, cuv, 0, dn);
      }
    }
    ca = cb;
    sa = sb;
  }
}

void k64_geo_disc(k64_geo_t *g, k64_vec3_t c, float r, u32 sides, bool up) {
  if (sides < 3) sides = 3;
  if (sides > 32) sides = 32;
  k64_vec3_t n = { 0, up ? 1.f : -1.f, 0 };
  k64_vec3_t nn[4] = { n, n, n, n };
  float ca = 1.f, sa = 0.f;
  for (u32 i = 0; i < sides; i++) {
    float a1 = 2.f * K64_PI * (float)(i + 1) / (float)sides;
    float cb = k64_cosf(a1), sb = k64_sinf(a1);
    k64_vec3_t pa = { c.x + r * ca, c.y, c.z - r * sa }, pb = { c.x + r * cb, c.y, c.z - r * sb };
    float uva[2] = { 0.5f + 0.5f * ca, 0.5f + 0.5f * sa }, uvb[2] = { 0.5f + 0.5f * cb, 0.5f + 0.5f * sb };
    // a triangle as a quad with the centre twice (the second triangle collapses)
    k64_vec3_t p[4] = { up ? pa : pb, up ? pb : pa, c, c };
    float uv[4][2] = { { up ? uva[0] : uvb[0], up ? uva[1] : uvb[1] }, { up ? uvb[0] : uva[0], up ? uvb[1] : uva[1] },
                       { 0.5f, 0.5f }, { 0.5f, 0.5f } };
    k64_geo_quad_ex(g, p, uv, 0, nn);
    ca = cb;
    sa = sb;
  }
}

void k64_geo_cross(k64_geo_t *g, k64_vec3_t c, float w, float h) {
  float d = w * 0.5f;
  static const float uv[4][2] = { { 0, 1 }, { 1, 1 }, { 1, 0 }, { 0, 0 } };
  k64_vec3_t up[4] = { { 0, 1, 0 }, { 0, 1, 0 }, { 0, 1, 0 }, { 0, 1, 0 } };   // lit like the canopy top
  k64_vec3_t a[4] = { { c.x - d, c.y, c.z }, { c.x + d, c.y, c.z }, { c.x + d, c.y + h, c.z }, { c.x - d, c.y + h, c.z } };
  k64_vec3_t b[4] = { { c.x, c.y, c.z + d }, { c.x, c.y, c.z - d }, { c.x, c.y + h, c.z - d }, { c.x, c.y + h, c.z + d } };
  k64_geo_quad_ex(g, a, uv, 0, up);
  k64_geo_quad_ex(g, b, uv, 0, up);
}

void k64_geo_dome(k64_geo_t *g, k64_vec3_t c, float r, float drop, u32 rings, u32 segs, const u8 horizon[3],
                  const u8 zenith[3]) {
  if (segs > 32) segs = 32;
  for (u32 j = 0; j < rings + 1; j++) {
    // ring 0: a skirt from `drop` below the horizon up to it, same colour
    float e0 = j == 0 ? 0.f : 0.5f * K64_PI * (float)(j - 1) / (float)rings;
    float e1 = 0.5f * K64_PI * (float)j / (float)rings;
    float y0 = j == 0 ? -drop : r * k64_sinf(e0), y1 = r * k64_sinf(e1);
    float q0 = j == 0 ? r : r * k64_cosf(e0), q1 = r * k64_cosf(e1);
    float t0 = j == 0 ? 0.f : (float)(j - 1) / (float)rings, t1 = (float)j / (float)rings;
    t0 *= t0 * (2.f - t0); t1 *= t1 * (2.f - t1);      // quicker to the zenith colour
    u8 c0[4], c1[4];
    for (u32 k = 0; k < 3; k++) {
      c0[k] = (u8)(horizon[k] + (zenith[k] - horizon[k]) * t0);
      c1[k] = (u8)(horizon[k] + (zenith[k] - horizon[k]) * t1);
    }
    c0[3] = c1[3] = 255;
    const u8 col[4][4] = { { c0[0], c0[1], c0[2], 255 }, { c0[0], c0[1], c0[2], 255 },
                           { c1[0], c1[1], c1[2], 255 }, { c1[0], c1[1], c1[2], 255 } };
    for (u32 i = 0; i < segs; i++) {
      float a0 = 2.f * K64_PI * (float)i / (float)segs, a1 = 2.f * K64_PI * (float)(i + 1) / (float)segs;
      // seen from inside: walk clockwise around +y
      k64_vec3_t p[4] = { { c.x + q0 * k64_cosf(a1), c.y + y0, c.z - q0 * k64_sinf(a1) },
                          { c.x + q0 * k64_cosf(a0), c.y + y0, c.z - q0 * k64_sinf(a0) },
                          { c.x + q1 * k64_cosf(a0), c.y + y1, c.z - q1 * k64_sinf(a0) },
                          { c.x + q1 * k64_cosf(a1), c.y + y1, c.z - q1 * k64_sinf(a1) } };
      k64_geo_quad_ex(g, p, 0, col, 0);
    }
  }
}

void k64_geo_hull(k64_geo_t *g, k64_geo_t *glass, const k64_geo_prof_t *p, u32 n, float hw, u32 top_glass,
                  u32 side_glass) {
  for (u32 i = 0; i + 1 < n; i++) {
    const k64_geo_prof_t *a = &p[i], *b = &p[i + 1];
    k64_geo_t *top = (top_glass >> i) & 1 ? glass : g, *side = (side_glass >> i) & 1 ? glass : g;
    // lower sides (body), +z then -z
    k64_geo_quad(g, V(a->x, a->y0, hw), V(b->x, b->y0, hw), V(b->x, b->y1, hw), V(a->x, a->y1, hw), 0, 0);
    k64_geo_quad(g, V(b->x, b->y0, -hw), V(a->x, a->y0, -hw), V(a->x, a->y1, -hw), V(b->x, b->y1, -hw), 0, 0);
    // upper sides, tapering to the top's half width
    if (a->y2 > a->y1 + 1e-3f || b->y2 > b->y1 + 1e-3f) {
      k64_geo_quad(side, V(a->x, a->y1, hw), V(b->x, b->y1, hw), V(b->x, b->y2, b->w2), V(a->x, a->y2, a->w2), 0, 0);
      k64_geo_quad(side, V(b->x, b->y1, -hw), V(a->x, a->y1, -hw), V(a->x, a->y2, -a->w2), V(b->x, b->y2, -b->w2), 0, 0);
    }
    // top: from a to b across the width
    k64_geo_quad(top, V(a->x, a->y2, a->w2), V(b->x, b->y2, b->w2), V(b->x, b->y2, -b->w2), V(a->x, a->y2, -a->w2), 0, 0);
    // bottom
    k64_geo_quad(g, V(a->x, a->y0, -hw), V(b->x, b->y0, -hw), V(b->x, b->y0, hw), V(a->x, a->y0, hw), 0, 0);
  }
  // back (-x) and front (+x) caps: body part up to the belt line, then the cabin part
  const k64_geo_prof_t *a = &p[0], *b = &p[n - 1];
  k64_geo_quad(g, V(a->x, a->y0, -hw), V(a->x, a->y0, hw), V(a->x, a->y1, hw), V(a->x, a->y1, -hw), 0, 0);
  if (a->y2 > a->y1 + 1e-3f)
    k64_geo_quad(g, V(a->x, a->y1, -hw), V(a->x, a->y1, hw), V(a->x, a->y2, a->w2), V(a->x, a->y2, -a->w2), 0, 0);
  k64_geo_quad(g, V(b->x, b->y0, hw), V(b->x, b->y0, -hw), V(b->x, b->y1, -hw), V(b->x, b->y1, hw), 0, 0);
  if (b->y2 > b->y1 + 1e-3f)
    k64_geo_quad(g, V(b->x, b->y1, hw), V(b->x, b->y1, -hw), V(b->x, b->y2, -b->w2), V(b->x, b->y2, b->w2), 0, 0);
}
#undef V

// Facing group of a quad: 2 * axis + (normal negative), or 6 when the face is not flat on an
// axis plane (all four corners must share the coordinate).
static u32 face_group(const k64_vtx_t *v) {
  s32 ex = v[1].x - v[0].x, ey = v[1].y - v[0].y, ez = v[1].z - v[0].z;
  s32 fx = v[2].x - v[0].x, fy = v[2].y - v[0].y, fz = v[2].z - v[0].z;
  s32 hx = v[3].x - v[0].x, hy = v[3].y - v[0].y, hz = v[3].z - v[0].z;
  // corner crosses (s16 differences: products fit s32, sums in float)
  float n[3] = { (float)(ey * fz - ez * fy) + (float)(fy * hz - fz * hy),
                 (float)(ez * fx - ex * fz) + (float)(fz * hx - fx * hz),
                 (float)(ex * fy - ey * fx) + (float)(fx * hy - fy * hx) };
  for (u32 a = 0; a < 3; a++) {
    const s16 *c = &v[0].x + a;   // x, y, z of corner 0; the stride is one vertex
    u32 st = sizeof(k64_vtx_t) / sizeof(s16);
    if (n[a] == 0.f || c[st] != c[0] || c[2 * st] != c[0] || c[3 * st] != c[0]) continue;
    return 2 * a + (n[a] < 0.f);
  }
  return 6;
}

void k64_geo_faces_build(k64_geo_t *g, u32 first, u32 n, k64_geo_faces_t *f) {
  k64_vtx_t *v = g->v + first * 4;
  u32 at = 0;
  for (u32 k = 0; k < K64_GEO_NFACE; k++) {
    f->start[k] = (u16)(first + at);
    float d = k & 1 ? -1e30f : 1e30f;
    for (u32 q = at; q < n; q++) {
      if (face_group(v + q * 4) != k) continue;
      if (q != at)   // swap whole quads (opaque or additive ranges: order does not matter)
        for (u32 i = 0; i < 4; i++) { k64_vtx_t t = v[at * 4 + i]; v[at * 4 + i] = v[q * 4 + i]; v[q * 4 + i] = t; }
      if (k < 6) {
        float p = (float)(&v[at * 4].x)[k >> 1] / g->unit;
        d = k & 1 ? (p > d ? p : d) : (p < d ? p : d);
      }
      at++;
    }
    if (k < 6) f->d[k] = d;
  }
  f->start[K64_GEO_NFACE] = (u16)(first + n);
  k64_dcache_writeback(v, n * 4 * sizeof(k64_vtx_t));
}

u32 k64_geo_faces_mask(const k64_geo_faces_t *f, k64_vec3_t eye) {
  // Unrolled: the eye stays in registers (an indexed array would go through the stack).
  const u16 *s = f->start;
  const float *d = f->d;
  u32 m = 1u << 6;
  if (s[1] > s[0] && eye.x > d[0]) m |= 1u << 0;
  if (s[2] > s[1] && eye.x < d[1]) m |= 1u << 1;
  if (s[3] > s[2] && eye.y > d[2]) m |= 1u << 2;
  if (s[4] > s[3] && eye.y < d[3]) m |= 1u << 3;
  if (s[5] > s[4] && eye.z > d[4]) m |= 1u << 4;
  if (s[6] > s[5] && eye.z < d[5]) m |= 1u << 5;
  return m;
}

void k64_geo_draw(k64_kgfx_list_t *l, const k64_vtx_t *v, u32 nq) {
  // The quad commands of a batch never change: built once by the builder itself, then copied
  // (one bounds check per batch instead of packing and checking each command).
  static u64 quads[GEO_BATCH + 1];   // +1: the list builder keeps its last word for the terminator
  if (!quads[0]) {
    k64_kgfx_list_t t;
    k64_kgfx_begin(&t, quads, GEO_BATCH + 1);
    for (u32 b = 0; b < GEO_BATCH * 4; b += 4) k64_kgfx_tri2(&t, b, b + 1, b + 2, b, b + 2, b + 3);
  }
  for (u32 q = 0; q < nq; q += GEO_BATCH) {
    u32 k = nq - q < GEO_BATCH ? nq - q : GEO_BATCH;
    if (K64_UNLIKELY(l->cur + 1 + k > l->end)) { k64_kgfx_overflow(); break; }   // list full: drop the rest (VTX + quads together)
    k64_kgfx_vtx(l, v + q * 4, k * 4, 0);
    u64 *o = l->cur;
    for (u32 i = 0; i < k; i++) o[i] = quads[i];
    l->cur = o + k;
  }
}

#include <k64/frustum.h>

void k64_geo_cells_init(k64_geo_cells_t *c, const k64_vtx_t *v, u32 nq, u32 per) {
  if (!per) per = 1;
  if ((nq + per - 1) / per > K64_GEO_MAXCELLS) per = (nq + K64_GEO_MAXCELLS - 1) / K64_GEO_MAXCELLS;
  c->per = (u16)per;
  c->n = (u16)((nq + per - 1) / per);
  for (u32 k = 0; k < c->n; k++) {
    u32 a = k * per * 4, b = (k + 1) * per * 4 > nq * 4 ? nq * 4 : (k + 1) * per * 4;
    float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
    for (u32 i = a; i < b; i++) {
      float p[3] = { (float)v[i].x, (float)v[i].y, (float)v[i].z };
      for (int j = 0; j < 3; j++) {
        if (p[j] < lo[j]) lo[j] = p[j];
        if (p[j] > hi[j]) hi[j] = p[j];
      }
    }
    for (int j = 0; j < 3; j++) { c->lo[k][j] = lo[j]; c->hi[k][j] = hi[j]; }
  }
}

u32 k64_geo_cells_draw(k64_kgfx_list_t *l, const k64_vtx_t *v, u32 nq, const k64_geo_cells_t *c,
                       const k64_frustum_t *f, u32 planes) {
  u32 per = c->per, a = 0, b = 0, sent = 0;   // pending run [a, b) in quads
  for (u32 k = 0; k <= c->n; k++) {
    bool in = false;
    if (k < c->n) {
      u32 m = planes;
      in = k64_frustum_aabb_mask(f, (k64_vec3_t){ c->lo[k][0], c->lo[k][1], c->lo[k][2] },
                                 (k64_vec3_t){ c->hi[k][0], c->hi[k][1], c->hi[k][2] }, &m);
    }
    u32 q0 = k * per, q1 = q0 + per > nq ? nq : q0 + per;
    if (in && q0 == b) { b = q1; continue; }   // extends the run
    if (b > a) { k64_geo_draw(l, v + a * 4, b - a); sent += b - a; }
    a = b = in ? q0 : 0;
    if (in) b = q1;
  }
  return sent;
}
