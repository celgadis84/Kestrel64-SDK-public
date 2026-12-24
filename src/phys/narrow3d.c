// kestrel64-sdk — 3D rigid bodies: contact generation and contact bookkeeping (see k64/phys/body3d.h).
//
// Box / box: SAT over the 15 axes, then clipping of the incident face against the reference face
// (Sutherland-Hodgman) reduced to 4 points; edge / edge gives one point. Box / mesh: box corners
// against triangle planes. Sphere cases: closest point.
#include <k64/phys/body3d.h>
#include "body3d_int.h"

#define V3(x, y, z) ((k64_vec3_t){ x, y, z })
#define NOCONTACT 0xFFFFu
#define MAXC 12                        // candidate contacts per body and surface

typedef struct {
  k64_vec3_t n, pos;
  float depth;
  u32 id;
  u8 edge;                             // sphere / capsule: closest point on an edge or vertex of the triangle (not its face)
} cand_t;

static k64_vec3_t madd(k64_vec3_t a, k64_vec3_t d, float s) { return V3(a.x + d.x * s, a.y + d.y * s, a.z + d.z * s); }
static float dist2(k64_vec3_t a, k64_vec3_t b) {
  k64_vec3_t d = k64_vec3_sub(a, b);
  return k64_vec3_dot(d, d);
}
static k64_vec3_t neg(k64_vec3_t a) { return V3(-a.x, -a.y, -a.z); }

// ---- contact bookkeeping ----------------------------------------------------------------------------
static u32 pair_hash(u32 a, u32 b) { return (a * 131u + b * 7u) & 511u; }

void k64_b3_hash_prev(k64_b3world_t *w) {
  __builtin_memset(w->heads, 0xFF, sizeof w->heads);   // NOCONTACT = 0xFFFF
  int n = w->nprev > 512 ? 512 : w->nprev;
  for (int i = 0; i < n; i++) {
    u32 h = pair_hash(w->prev[i].a, w->prev[i].b);
    w->prev[i].next = w->heads[h];
    w->heads[h] = (u16)i;
  }
}

k64_b3contact_t *k64_b3_emit(k64_b3world_t *w, u16 a, u16 b, k64_vec3_t n, k64_vec3_t pos, float depth, u32 id,
                             const k64_vec3_t *sv) {
  if (w->ncontacts >= w->max_contacts) return NULL;
  k64_b3contact_t *c = &w->contacts[w->ncontacts++];
  c->a = a;
  c->b = b;
  c->n = n;
  c->pos = pos;
  c->depth = depth;
  c->id = id;
  c->sv = sv ? *sv : V3(0.f, 0.f, 0.f);
  c->is_new = 1;
  c->jn = c->jt1 = c->jt2 = c->jtw = 0.f;
  const k64_b3body_t *bb = &w->bodies[b];
  if (a == K64_B3_STATIC) {
    c->friction = k64_sqrtf(w->mesh_friction * bb->friction);
    c->restitution = w->mesh_restitution > bb->restitution ? w->mesh_restitution : bb->restitution;
  } else {
    const k64_b3body_t *ba = &w->bodies[a];
    c->friction = k64_sqrtf(ba->friction * bb->friction);
    c->restitution = ba->restitution > bb->restitution ? ba->restitution : bb->restitution;
  }
  // warm start: same pair, same feature id (or the nearest point for position matched ids)
  int best = -1;
  float bd = 0.05f * 0.05f;
  for (u16 i = w->heads[pair_hash(a, b)]; i != NOCONTACT; i = w->prev[i].next) {
    const k64_b3contact_t *o = &w->prev[i];
    if (o->a != a || o->b != b) continue;
    if (id & K64_B3_POSFLAG) {
      if (!(o->id & K64_B3_POSFLAG)) continue;
      float d2 = dist2(o->pos, pos);
      if (d2 < bd) {
        bd = d2;
        best = i;
      }
    } else if (o->id == id) {
      best = i;
      break;
    }
  }
  if (best >= 0) {
    c->is_new = 0;
    c->jn = w->prev[best].jn;
    c->jt1 = w->prev[best].jt1;
    c->jt2 = w->prev[best].jt2;
    c->jtw = w->prev[best].jtw;
  }
  return c;
}

// ---- sphere / sphere, sphere / box --------------------------------------------------------------------
// sphere of radius ra at pa (on body ia) against the one of rb at pb (on body ib); id = feature id for warm starting
static int sphere_sphere_at(k64_b3world_t *w, u16 ia, u16 ib, k64_vec3_t pa, float ra, k64_vec3_t pb, float rb, u32 id) {
  k64_vec3_t d = k64_vec3_sub(pb, pa);
  float rr = ra + rb, d2 = k64_vec3_dot(d, d), lim = rr + w->margin;
  if (d2 >= lim * lim) return 0;
  float dist = k64_sqrtf(d2);
  k64_vec3_t n = dist > 1e-6f ? k64_vec3_scale(d, 1.f / dist) : V3(0.f, 1.f, 0.f);
  float depth = rr - dist;
  return k64_b3_emit(w, ia, ib, n, madd(pa, n, ra - depth * 0.5f), depth, id, NULL) ? 1 : 0;
}

static int sphere_sphere(k64_b3world_t *w, u16 ia, u16 ib) {
  const k64_b3body_t *A = &w->bodies[ia], *B = &w->bodies[ib];
  return sphere_sphere_at(w, ia, ib, A->p, A->radius, B->p, B->radius, 0);
}

// closest point to p on the segment c +- ax * h
static k64_vec3_t seg_closest(k64_vec3_t c, k64_vec3_t ax, float h, k64_vec3_t p) {
  float t = k64_vec3_dot(k64_vec3_sub(p, c), ax);
  t = t < -h ? -h : (t > h ? h : t);
  return madd(c, ax, t);
}

// Samples along a capsule's segment: n points (2..4) at spacing <= radius; returns n.
static int cap_samples(const k64_b3body_t *C, k64_vec3_t *out) {
  float h = C->half.y;
  int n = (int)(2.f * h / (C->radius > 0.05f ? C->radius : 0.05f)) + 2;
  if (n > 4) n = 4;
  for (int i = 0; i < n; i++) out[i] = madd(C->p, C->ax[1], h * (2.f * i / (float)(n - 1) - 1.f));
  return n;
}

// Closest points of two segments (c1 +- u1 h1, c2 +- u2 h2).
static void seg_seg(k64_vec3_t c1, k64_vec3_t u1, float h1, k64_vec3_t c2, k64_vec3_t u2, float h2, k64_vec3_t *p1, k64_vec3_t *p2) {
  k64_vec3_t r = k64_vec3_sub(c1, c2);
  float b = k64_vec3_dot(u1, u2), d = k64_vec3_dot(u1, r), e = k64_vec3_dot(u2, r);
  float den = 1.f - b * b, s, t;
  s = den > 1e-6f ? (b * e - d) / den : 0.f;
  s = s < -h1 ? -h1 : (s > h1 ? h1 : s);
  t = e + b * s;
  if (t < -h2) {
    t = -h2;
    s = -d + b * t;
  } else if (t > h2) {
    t = h2;
    s = -d + b * t;
  }
  s = s < -h1 ? -h1 : (s > h1 ? h1 : s);
  *p1 = madd(c1, u1, s);
  *p2 = madd(c2, u2, t);
}

// capsule vs sphere / capsule: closest points of the segments, then sphere-sphere. Parallel capsules give two points (one
// per end of A's segment) so a capsule lying on another one does not rock.
static int capsule_round(k64_b3world_t *w, u16 ia, u16 ib) {
  const k64_b3body_t *A = &w->bodies[ia], *B = &w->bodies[ib];
  bool ac = A->shape == K64_B3_CAPSULE, bc = B->shape == K64_B3_CAPSULE;
  if (ac && bc) {
    float par = k64_fabsf(k64_vec3_dot(A->ax[1], B->ax[1]));
    if (par > 0.98f) {
      int n = 0;
      k64_vec3_t sa[2] = { madd(A->p, A->ax[1], -A->half.y), madd(A->p, A->ax[1], A->half.y) };
      for (int i = 0; i < 2; i++) {
        k64_vec3_t q = seg_closest(B->p, B->ax[1], B->half.y, sa[i]);
        n += sphere_sphere_at(w, ia, ib, sa[i], A->radius, q, B->radius, (u32)i);
      }
      return n;
    }
    k64_vec3_t p1, p2;
    seg_seg(A->p, A->ax[1], A->half.y, B->p, B->ax[1], B->half.y, &p1, &p2);
    return sphere_sphere_at(w, ia, ib, p1, A->radius, p2, B->radius, 2);
  }
  if (ac) return sphere_sphere_at(w, ia, ib, seg_closest(A->p, A->ax[1], A->half.y, B->p), A->radius, B->p, B->radius, 0);
  return sphere_sphere_at(w, ia, ib, A->p, A->radius, seg_closest(B->p, B->ax[1], B->half.y, A->p), B->radius, 0);
}

// sphere S against box X (any order of indices); the normal is made to point from ia to ib.
static int sphere_box_at(k64_b3world_t *w, u16 ia, u16 ib, u16 is, u16 ix, k64_vec3_t sp, float sr, u32 id) {
  const k64_b3body_t *X = &w->bodies[ix];
  k64_vec3_t d = k64_vec3_sub(sp, X->p);
  const float *h = &X->half.x;
  float cl[3], q[3];
  for (int i = 0; i < 3; i++) {
    cl[i] = k64_vec3_dot(d, X->ax[i]);
    q[i] = cl[i] > h[i] ? h[i] : cl[i] < -h[i] ? -h[i] : cl[i];
  }
  float dl[3] = { cl[0] - q[0], cl[1] - q[1], cl[2] - q[2] };
  float d2 = dl[0] * dl[0] + dl[1] * dl[1] + dl[2] * dl[2], r = sr, lim = r + w->margin;
  k64_vec3_t nl;                       // box -> sphere, in box space
  float depth;
  if (d2 > 1e-10f) {
    if (d2 >= lim * lim) return 0;
    float dist = k64_sqrtf(d2), inv = 1.f / dist;
    nl = V3(dl[0] * inv, dl[1] * inv, dl[2] * inv);
    depth = r - dist;
  } else {                             // centre inside: leave through the nearest face
    int k = 0;
    float best = 1e30f;
    for (int i = 0; i < 3; i++) {
      float s = h[i] - k64_fabsf(cl[i]);
      if (s < best) {
        best = s;
        k = i;
      }
    }
    float sg = cl[k] < 0.f ? -1.f : 1.f;
    nl = V3(0.f, 0.f, 0.f);
    (&nl.x)[k] = sg;
    q[k] = sg * h[k];
    depth = r + best;
  }
  k64_vec3_t n = V3(X->ax[0].x * nl.x + X->ax[1].x * nl.y + X->ax[2].x * nl.z,
                    X->ax[0].y * nl.x + X->ax[1].y * nl.y + X->ax[2].y * nl.z,
                    X->ax[0].z * nl.x + X->ax[1].z * nl.y + X->ax[2].z * nl.z);   // box -> sphere
  k64_vec3_t pos = k64_b3_local_to_world(X, V3(q[0], q[1], q[2]));
  if (ia == is) n = neg(n);            // a = sphere, b = box: normal sphere -> box
  return k64_b3_emit(w, ia, ib, n, pos, depth, id, NULL) ? 1 : 0;
}

static int sphere_box(k64_b3world_t *w, u16 ia, u16 ib, u16 is, u16 ix) {
  return sphere_box_at(w, ia, ib, is, ix, w->bodies[is].p, w->bodies[is].radius, 0);
}

// capsule vs box: spheres along the segment against the box
static int capsule_box(k64_b3world_t *w, u16 ia, u16 ib, u16 ic, u16 ix) {
  k64_vec3_t sp[4];
  int n = cap_samples(&w->bodies[ic], sp), cnt = 0;
  for (int i = 0; i < n; i++) cnt += sphere_box_at(w, ia, ib, ic, ix, sp[i], w->bodies[ic].radius, (u32)i);
  return cnt;
}

// ---- box / box ----------------------------------------------------------------------------------------
// Clips polygon `in` (n points, coordinates in the reference box frame) by sg * x[c] <= h; returns the new count.
static int clip_axis(const k64_vec3_t *in, int n, int c, float sg, float h, k64_vec3_t *out) {
  int m = 0;
  const float *pc = &in[n - 1].x;
  float dp = sg * pc[c] - h;
  for (int i = 0; i < n; i++) {
    const float *qc = &in[i].x;
    float dq = sg * qc[c] - h;
    if ((dp <= 0.f) != (dq <= 0.f) && m < 8) {      // edge prev -> cur crosses the plane
      float t = dp / (dp - dq);
      out[m++] = V3(pc[0] + (qc[0] - pc[0]) * t, pc[1] + (qc[1] - pc[1]) * t, pc[2] + (qc[2] - pc[2]) * t);
    }
    if (dq <= 0.f && m < 8) out[m++] = in[i];
    pc = qc;
    dp = dq;
  }
  return m;
}

// Keeps the 4 most useful of n (> 4) contact points: deepest, farthest from it, and the two that
// span the largest area on either side of that line.
static int reduce4(cand_t *p, int n, k64_vec3_t nref) {
  int i0 = 0;
  for (int i = 1; i < n; i++)
    if (p[i].depth > p[i0].depth) i0 = i;
  int i1 = -1;
  float fd = -1.f;
  for (int i = 0; i < n; i++) {
    float d2 = dist2(p[i].pos, p[i0].pos);
    if (i != i0 && d2 > fd) {
      fd = d2;
      i1 = i;
    }
  }
  k64_vec3_t e = k64_vec3_sub(p[i1].pos, p[i0].pos);
  int i2 = -1, i3 = -1;
  float amax = 0.f, amin = 0.f;
  for (int i = 0; i < n; i++) {
    if (i == i0 || i == i1) continue;
    float a = k64_vec3_dot(k64_vec3_cross(e, k64_vec3_sub(p[i].pos, p[i0].pos)), nref);
    if (a > amax) {
      amax = a;
      i2 = i;
    }
    if (a < amin) {
      amin = a;
      i3 = i;
    }
  }
  cand_t out[4];
  int m = 0;
  out[m++] = p[i0];
  out[m++] = p[i1];
  if (i2 >= 0) out[m++] = p[i2];
  if (i3 >= 0) out[m++] = p[i3];
  for (int i = 0; i < m; i++) p[i] = out[i];
  return m;
}

static int box_box(k64_b3world_t *w, u16 ia, u16 ib) {
  const k64_b3body_t *A = &w->bodies[ia], *B = &w->bodies[ib];
  k64_vec3_t d = k64_vec3_sub(B->p, A->p);
  const float *ea = &A->half.x, *eb = &B->half.x;
  const k64_vec3_t *ax = A->ax, *bx = B->ax;
  float Rm[3][3], ARm[3][3], ta[3], tb[3];   // Rm[i][j] = ax[i] . bx[j]: b's axes in a's frame
  for (int i = 0; i < 3; i++) {
    ta[i] = k64_vec3_dot(d, ax[i]);
    tb[i] = k64_vec3_dot(d, bx[i]);
    for (int j = 0; j < 3; j++) {
      Rm[i][j] = k64_vec3_dot(ax[i], bx[j]);
      ARm[i][j] = k64_fabsf(Rm[i][j]) + 1e-5f;
    }
  }
  float margin = w->margin, best = -1e30f;
  int kind = 0, idx = 0;
  for (int i = 0; i < 3; i++) {
    float s = k64_fabsf(ta[i]) - (ea[i] + eb[0] * ARm[i][0] + eb[1] * ARm[i][1] + eb[2] * ARm[i][2]);
    if (s > margin) return 0;
    if (s > best) {
      best = s;
      kind = 0;
      idx = i;
    }
  }
  for (int j = 0; j < 3; j++) {
    float s = k64_fabsf(tb[j]) - (ea[0] * ARm[0][j] + ea[1] * ARm[1][j] + ea[2] * ARm[2][j] + eb[j]);
    if (s > margin) return 0;
    if (s > best + 0.005f) {           // favour a as the reference: stable features
      best = s;
      kind = 1;
      idx = j;
    }
  }
  // edge axes L = ax[i] x bx[j] = Rm[i1][j] ax[i2] - Rm[i2][j] ax[i1], all terms from R (no cross products)
  float ebest = -1e30f, eil = 0.f, etl = 0.f;
  int ei = 0, ej = 0;
  for (int i = 0; i < 3; i++) {
    int i1 = i == 2 ? 0 : i + 1, i2 = i == 0 ? 2 : i - 1;
    for (int j = 0; j < 3; j++) {
      int j1 = j == 2 ? 0 : j + 1, j2 = j == 0 ? 2 : j - 1;
      float l2 = Rm[i1][j] * Rm[i1][j] + Rm[i2][j] * Rm[i2][j];
      if (l2 < 1e-4f) continue;        // parallel edges: the face axes cover them
      float tl = ta[i2] * Rm[i1][j] - ta[i1] * Rm[i2][j];
      float ra = ea[i1] * ARm[i2][j] + ea[i2] * ARm[i1][j];
      float rb = eb[j1] * ARm[i][j2] + eb[j2] * ARm[i][j1];
      float il = k64_rsqrtf(l2), s = (k64_fabsf(tl) - ra - rb) * il;
      if (s > margin) return 0;
      if (s > ebest) {
        ebest = s;
        ei = i;
        ej = j;
        eil = il;
        etl = tl;
      }
    }
  }
  k64_vec3_t en = V3(0.f, 1.f, 0.f);
  if (ebest > -1e29f) {
    int i1 = ei == 2 ? 0 : ei + 1, i2 = ei == 0 ? 2 : ei - 1;
    float s1 = Rm[i1][ej] * eil, s2 = -Rm[i2][ej] * eil;
    if (etl < 0.f) s1 = -s1, s2 = -s2;
    en = V3(ax[i2].x * s1 + ax[i1].x * s2, ax[i2].y * s1 + ax[i1].y * s2, ax[i2].z * s1 + ax[i1].z * s2);
  }

  if (ebest > best + 0.01f) {          // edge / edge: one point
    k64_vec3_t pa = A->p, pb = B->p;
    for (int k = 0; k < 3; k++) {
      if (k != ei) pa = madd(pa, ax[k], (k64_vec3_dot(ax[k], en) > 0.f ? 1.f : -1.f) * ea[k]);
      if (k != ej) pb = madd(pb, bx[k], (k64_vec3_dot(bx[k], en) > 0.f ? -1.f : 1.f) * eb[k]);
    }
    k64_vec3_t da = ax[ei], db = bx[ej], r = k64_vec3_sub(pa, pb);
    float b = k64_vec3_dot(da, db), fa = k64_vec3_dot(da, r), fb = k64_vec3_dot(db, r), den = 1.f - b * b;
    float t = (fb - b * fa) / den, s = t * b - fa;
    s = s > ea[ei] ? ea[ei] : s < -ea[ei] ? -ea[ei] : s;
    t = t > eb[ej] ? eb[ej] : t < -eb[ej] ? -eb[ej] : t;
    k64_vec3_t p1 = madd(pa, da, s), p2 = madd(pb, db, t);
    k64_vec3_t pos = V3((p1.x + p2.x) * 0.5f, (p1.y + p2.y) * 0.5f, (p1.z + p2.z) * 0.5f);
    return k64_b3_emit(w, ia, ib, en, pos, -ebest, K64_B3_POSFLAG | 0x100u, NULL) ? 1 : 0;
  }

  // face contact: R = reference box, I = incident box. Clipping runs in R's frame: M[r][c] is incident
  // axis c along reference axis r (a column or a row of Rm), pc the incident centre.
  const k64_b3body_t *R = kind == 0 ? A : B;
  const float *hr = &R->half.x, *hi = kind == 0 ? eb : ea;
  float M[3][3], pc[3];
  for (int r = 0; r < 3; r++) {
    pc[r] = kind == 0 ? ta[r] : -tb[r];
    for (int c = 0; c < 3; c++) M[r][c] = kind == 0 ? Rm[r][c] : Rm[c][r];
  }
  float sg = pc[idx] < 0.f ? -1.f : 1.f;          // nref = sg * R->ax[idx], towards I
  int m = 0;
  float md = 0.f;
  for (int k = 0; k < 3; k++) {
    float v = k64_fabsf(M[idx][k]);
    if (v > md) {
      md = v;
      m = k;
    }
  }
  int m1 = m == 2 ? 0 : m + 1, m2 = m == 0 ? 2 : m - 1;
  float so = M[idx][m] * sg > 0.f ? -hi[m] : hi[m];  // incident face facing R
  k64_vec3_t fc = V3(pc[0] + M[0][m] * so, pc[1] + M[1][m] * so, pc[2] + M[2][m] * so);
  k64_vec3_t u = V3(M[0][m1] * hi[m1], M[1][m1] * hi[m1], M[2][m1] * hi[m1]);
  k64_vec3_t v = V3(M[0][m2] * hi[m2], M[1][m2] * hi[m2], M[2][m2] * hi[m2]);
  k64_vec3_t pa[8], pb[8];
  pa[0] = V3(fc.x + u.x + v.x, fc.y + u.y + v.y, fc.z + u.z + v.z);
  pa[1] = V3(fc.x - u.x + v.x, fc.y - u.y + v.y, fc.z - u.z + v.z);
  pa[2] = V3(fc.x - u.x - v.x, fc.y - u.y - v.y, fc.z - u.z - v.z);
  pa[3] = V3(fc.x + u.x - v.x, fc.y + u.y - v.y, fc.z + u.z - v.z);
  int p1 = idx == 2 ? 0 : idx + 1, p2 = idx == 0 ? 2 : idx - 1;
  int n = clip_axis(pa, 4, p1, 1.f, hr[p1], pb);
  if (n) n = clip_axis(pb, n, p1, -1.f, hr[p1], pa);
  if (n) n = clip_axis(pa, n, p2, 1.f, hr[p2], pb);
  if (n) n = clip_axis(pb, n, p2, -1.f, hr[p2], pa);
  if (n == 0) return 0;
  cand_t c[8];
  int cn = 0;
  for (int i = 0; i < n; i++) {
    float *q = &pa[i].x;
    float sep = sg * q[idx] - hr[idx];
    if (sep > margin) continue;
    q[idx] -= sg * sep * 0.5f;                   // halfway between the faces
    c[cn].pos = pa[i];
    c[cn].depth = -sep;
    cn++;
  }
  if (cn == 0) return 0;
  if (cn > 4) {
    k64_vec3_t nl = V3(0.f, 0.f, 0.f);
    (&nl.x)[idx] = sg;
    cn = reduce4(c, cn, nl);
  }
  const k64_vec3_t *rx = R->ax;
  k64_vec3_t nref = k64_vec3_scale(rx[idx], sg);
  k64_vec3_t nab = kind == 0 ? nref : neg(nref);
  int cnt = 0;
  for (int i = 0; i < cn; i++) {
    k64_vec3_t q = c[i].pos, pw;                 // back to world
    pw.x = R->p.x + rx[0].x * q.x + rx[1].x * q.y + rx[2].x * q.z;
    pw.y = R->p.y + rx[0].y * q.x + rx[1].y * q.y + rx[2].y * q.z;
    pw.z = R->p.z + rx[0].z * q.x + rx[1].z * q.y + rx[2].z * q.z;
    if (k64_b3_emit(w, ia, ib, nab, pw, c[i].depth, K64_B3_POSFLAG | (u32)i, NULL)) cnt++;
  }
  return cnt;
}

// Copies last step's contacts of pair (a, b), impulses included; returns how many (0: none, rebuild).
// Surface-moving contacts (sv != 0) are never reused.
static int reuse(k64_b3world_t *w, u16 a, u16 b) {
  int n0 = w->ncontacts;
  for (u16 i = w->heads[pair_hash(a, b)]; i != NOCONTACT; i = w->prev[i].next) {
    const k64_b3contact_t *o = &w->prev[i];
    if (o->a != a || o->b != b) continue;
    if (o->sv.x != 0.f || o->sv.y != 0.f || o->sv.z != 0.f || w->ncontacts >= w->max_contacts) {
      w->ncontacts = n0;
      return 0;
    }
    k64_b3contact_t *c = &w->contacts[w->ncontacts++];
    *c = *o;
    c->is_new = 0;
  }
  return w->ncontacts - n0;
}

int k64_b3_pair(k64_b3world_t *w, u16 ia, u16 ib) {
  const k64_b3body_t *A = &w->bodies[ia], *B = &w->bodies[ib];
  if (A->quiet && B->quiet) {          // neither moved since their contacts were built
    int n = reuse(w, ia, ib);
    if (n) return n;
  }
  if (A->shape == K64_B3_CAPSULE || B->shape == K64_B3_CAPSULE) {
    if (A->shape == K64_B3_BOX) return capsule_box(w, ia, ib, ib, ia);
    if (B->shape == K64_B3_BOX) return capsule_box(w, ia, ib, ia, ib);
    return capsule_round(w, ia, ib);
  }
  if (A->shape == K64_B3_SPHERE) {
    if (B->shape == K64_B3_SPHERE) return sphere_sphere(w, ia, ib);
    return sphere_box(w, ia, ib, ia, ib);
  }
  if (B->shape == K64_B3_SPHERE) return sphere_box(w, ia, ib, ib, ia);
  return box_box(w, ia, ib);
}

// ---- body / level mesh ----------------------------------------------------------------------------------
// rotate_y(a): x' = c x + s z, z' = -s x + c z
static k64_vec3_t rot_y(k64_vec3_t v, float s, float c) { return V3(c * v.x + s * v.z, v.y, -s * v.x + c * v.z); }

static void cand_add(cand_t *L, int *cnt, k64_vec3_t n, k64_vec3_t pos, float depth, u32 id, bool by_id, u8 edge) {
  for (int i = 0; i < *cnt; i++) {
    if (k64_vec3_dot(L[i].n, n) < 0.85f) continue;
    bool same = by_id ? (L[i].id == id || dist2(L[i].pos, pos) < 0.0004f) : true;
    if (!same) continue;
    if (depth > L[i].depth) {
      L[i].n = n;
      L[i].pos = pos;
      L[i].depth = depth;
      L[i].id = id;
      L[i].edge = edge;
    }
    return;
  }
  if (*cnt < MAXC) {
    cand_t *c = &L[(*cnt)++];
    c->n = n;
    c->pos = pos;
    c->depth = depth;
    c->id = id;
    c->edge = edge;
    return;
  }
  int sh = 0;                          // full: replace the shallowest
  for (int i = 1; i < MAXC; i++)
    if (L[i].depth < L[sh].depth) sh = i;
  if (depth > L[sh].depth) {
    L[sh].n = n;
    L[sh].pos = pos;
    L[sh].depth = depth;
    L[sh].id = id;
    L[sh].edge = edge;
  }
}

// Surface velocity of a kinematic body at a world point.
static k64_vec3_t kin_vel(const k64_colkin_t *k, k64_vec3_t p, float inv_dt) {
  k64_vec3_t v = k64_vec3_scale(k64_vec3_sub(k->pos, k->prev_pos), inv_dt);
  float wy = (k->yaw - k->prev_yaw) * inv_dt;
  k64_vec3_t r = k64_vec3_sub(p, k->pos);
  return V3(v.x + wy * r.z, v.y, v.z - wy * r.x);      // w x r with w = (0, wy, 0)
}

static void sphere_tri(k64_vec3_t c, float r, float margin, k64_vec3_t ta, k64_vec3_t tb, k64_vec3_t tc, k64_vec3_t tn,
                       u32 tid, bool by_id, cand_t *L, int *cnt) {
  float pd = k64_vec3_dot(k64_vec3_sub(c, ta), tn);
  if (pd < 0.f || pd >= r + margin) return;
  k64_vec3_t q = k64_col_closest_tri(c, ta, tb, tc), dv = k64_vec3_sub(c, q);
  float d2 = k64_vec3_dot(dv, dv), lim = r + margin;
  if (d2 >= lim * lim) return;
  float d = k64_sqrtf(d2);
  k64_vec3_t n = d > 1e-5f ? k64_vec3_scale(dv, 1.f / d) : tn;
  // a closest point off the triangle's face (> 1 mm in the plane) is an edge / vertex contact: its normal leans over the seam
  cand_add(L, cnt, n, q, r - d, tid, by_id, d2 - pd * pd > 1e-6f);
}

typedef struct {
  k64_vec3_t cp[8];
} corners_t;

static void box_tri(const k64_b3body_t *b, const corners_t *cs, float margin, k64_vec3_t ta, k64_vec3_t tb, k64_vec3_t tc,
                    k64_vec3_t tn, u32 tid, bool edges, cand_t *L, int *cnt) {
  // corner distances to the plane first: the prism test (edge normals) only when some corner is in range
  float pd[8], toff = k64_vec3_dot(ta, tn);
  u32 near = 0;
  for (int k = 0; k < 8; k++) {
    pd[k] = k64_vec3_dot(cs->cp[k], tn) - toff;
    if (pd[k] <= margin && pd[k] >= -0.25f) near |= 1u << k;
  }
  if (near) {
    // inward edge normals (unit) for the prism test, 1 cm slack
    k64_vec3_t e0 = k64_vec3_sub(tb, ta), e1 = k64_vec3_sub(tc, tb), e2 = k64_vec3_sub(ta, tc);
    k64_vec3_t i0 = k64_vec3_cross(tn, e0), i1 = k64_vec3_cross(tn, e1), i2 = k64_vec3_cross(tn, e2);
    i0 = k64_vec3_scale(i0, k64_rsqrtf(k64_vec3_dot(i0, i0) + 1e-12f));
    i1 = k64_vec3_scale(i1, k64_rsqrtf(k64_vec3_dot(i1, i1) + 1e-12f));
    i2 = k64_vec3_scale(i2, k64_rsqrtf(k64_vec3_dot(i2, i2) + 1e-12f));
    for (int k = 0; k < 8; k++) {
      if (!(near >> k & 1u)) continue;
      k64_vec3_t cp = cs->cp[k];
      if (k64_vec3_dot(k64_vec3_sub(cp, ta), i0) < -0.01f || k64_vec3_dot(k64_vec3_sub(cp, tb), i1) < -0.01f ||
          k64_vec3_dot(k64_vec3_sub(cp, tc), i2) < -0.01f)
        continue;
      cand_add(L, cnt, tn, cp, -pd[k], (u32)k, true, 0);
    }
  }
  // triangle vertices inside the box: leave through the face of least penetration
  const k64_vec3_t tv[3] = { ta, tb, tc };
  const float *h = &b->half.x;
  for (int v = 0; v < 3; v++) {
    k64_vec3_t d = k64_vec3_sub(tv[v], b->p);
    float l[3], best = 1e30f;
    int bk = -1;
    for (int i = 0; i < 3; i++) {
      l[i] = k64_vec3_dot(d, b->ax[i]);
      float s = h[i] - k64_fabsf(l[i]);
      if (s <= 0.f) {
        bk = -2;
        break;
      }
      if (s < best) {
        best = s;
        bk = i;
      }
    }
    if (bk < 0) continue;
    k64_vec3_t n = b->ax[bk];
    if (l[bk] > 0.f) n = neg(n);       // push the box away from the vertex
    if (k64_vec3_dot(n, tn) < 0.3f) continue;
    cand_add(L, cnt, n, tv[v], best, 0x100000u | (tid << 2) | (u32)v, true, 0);
  }
  if (!edges) return;
  // box edge vs triangle edge (w->mesh_edges): a mesh ridge that slices a box face or edge without a corner / vertex inside the other
  // shape. Only box edges that straddle (or touch) the triangle's plane are tested; the closest points of the two segments must both be
  // inside the segments (the ends are the corner / vertex cases above) and the contact normal (box edge x triangle edge, on the
  // box's side of the plane, not the face normal: faces are covered above) must lean 0.05 .. 0.95 against the face (steeper than 18 deg off the face normal is not a face contact).
  const k64_vec3_t te[3][2] = { { ta, tb }, { tb, tc }, { tc, ta } };
  for (int a = 0; a < 3; a++) {
    int a1 = a == 2 ? 0 : a + 1, a2 = a == 0 ? 2 : a - 1;
    for (int q = 0; q < 4; q++) {
      int k0 = (q & 1 ? 1 << a1 : 0) | (q & 2 ? 1 << a2 : 0), k1 = k0 | (1 << a);
      float d0 = pd[k0], d1 = pd[k1];
      if ((d0 > margin && d1 > margin) || (d0 < -margin && d1 < -margin)) continue;   // the edge does not cross the plane
      if (d0 >= -margin && d0 <= margin && d1 >= -margin && d1 <= margin) continue;   // lies in the plane: its normal would be the face normal
      k64_vec3_t ec = k64_vec3_scale(k64_vec3_add(cs->cp[k0], cs->cp[k1]), 0.5f);
      for (int t = 0; t < 3; t++) {
        k64_vec3_t ev = k64_vec3_sub(te[t][1], te[t][0]);
        float el = k64_sqrtf(k64_vec3_dot(ev, ev));
        if (el < 1e-4f) continue;
        k64_vec3_t eu = k64_vec3_scale(ev, 1.f / el), tcn = k64_vec3_scale(k64_vec3_add(te[t][0], te[t][1]), 0.5f);
        k64_vec3_t n = k64_vec3_cross(b->ax[a], eu);
        float nl2 = k64_vec3_dot(n, n);
        if (nl2 < 1e-4f) continue;                     // parallel edges: the faces / corners handle them
        n = k64_vec3_scale(n, k64_rsqrtf(nl2));
        float dn = k64_vec3_dot(n, tn);
        if (dn < 0.f) n = neg(n), dn = -dn;
        if (dn < 0.05f || dn > 0.95f) continue;
        if (k64_vec3_dot(k64_vec3_sub(b->p, tcn), tn) <= 0.f) continue;   // the box centre is behind the triangle (one-sided)
        k64_vec3_t p1, p2;
        seg_seg(ec, b->ax[a], (&b->half.x)[a], tcn, eu, el * 0.5f, &p1, &p2);
        if (k64_fabsf(k64_vec3_dot(k64_vec3_sub(p1, ec), b->ax[a])) > (&b->half.x)[a] - 0.01f ||
            k64_fabsf(k64_vec3_dot(k64_vec3_sub(p2, tcn), eu)) > el * 0.5f - 0.01f)
          continue;                                    // an end point: corner / vertex case
        float sep = k64_vec3_dot(k64_vec3_sub(p1, p2), n);
        if (sep > margin || sep < -0.25f) continue;
        if (k64_vec3_dot(k64_vec3_sub(b->p, p2), n) <= 0.f) continue;   // the box is on the other side
        k64_vec3_t pos = k64_vec3_scale(k64_vec3_add(p1, p2), 0.5f);
        cand_add(L, cnt, n, pos, -sep, 0x800000u | (((tid * 3u + (u32)t) * 12u + (u32)(a * 4 + q)) & 0x3FFFFFu), true, 1);
      }
    }
  }
}

static void surface(k64_b3world_t *w, u16 ib, k64_colmesh_t *m, const k64_colkin_t *kin, u32 tag) {
  k64_b3body_t *b = &w->bodies[ib];
  float s = 0.f, c = 1.f;
  k64_aabb_t box = b->box;
  if (kin) {
    k64_sincosf(kin->yaw, &s, &c);
    k64_vec3_t ctr = V3((box.lo.x + box.hi.x) * 0.5f, (box.lo.y + box.hi.y) * 0.5f, (box.lo.z + box.hi.z) * 0.5f);
    k64_vec3_t ex = V3((box.hi.x - box.lo.x) * 0.5f, (box.hi.y - box.lo.y) * 0.5f, (box.hi.z - box.lo.z) * 0.5f);
    k64_vec3_t lc = rot_y(k64_vec3_sub(ctr, kin->pos), -s, c);
    float as = k64_fabsf(s), ac = k64_fabsf(c);
    k64_vec3_t e = V3(ac * ex.x + as * ex.z, ex.y, as * ex.x + ac * ex.z);
    box.lo = k64_vec3_sub(lc, e);
    box.hi = k64_vec3_add(lc, e);
  }
  u16 tris[48];
  u32 nt = k64_colmesh_query(m, &box, tris, 48);
  if (!nt) return;
  cand_t L[MAXC];
  int cnt = 0;
  corners_t cs;
  k64_vec3_t sp[4];
  int ns = b->shape == K64_B3_CAPSULE ? cap_samples(b, sp) : 0;
  if (b->shape == K64_B3_BOX)
    for (int k = 0; k < 8; k++) {
      k64_vec3_t p = b->p;
      p = madd(p, b->ax[0], (k & 1) ? b->half.x : -b->half.x);
      p = madd(p, b->ax[1], (k & 2) ? b->half.y : -b->half.y);
      p = madd(p, b->ax[2], (k & 4) ? b->half.z : -b->half.z);
      cs.cp[k] = p;
    }
  for (u32 i = 0; i < nt; i++) {
    u16 t = tris[i];
    k64_vec3_t tn = m->normals[t];
    if (tn.x == 0.f && tn.y == 0.f && tn.z == 0.f) continue;
    k64_vec3_t va = m->verts[m->idx[3 * t]], vb = m->verts[m->idx[3 * t + 1]], vc = m->verts[m->idx[3 * t + 2]];
    if (kin) {
      va = k64_vec3_add(kin->pos, rot_y(va, s, c));
      vb = k64_vec3_add(kin->pos, rot_y(vb, s, c));
      vc = k64_vec3_add(kin->pos, rot_y(vc, s, c));
      tn = rot_y(tn, s, c);
    }
    if (b->shape == K64_B3_SPHERE) sphere_tri(b->p, b->radius, w->margin, va, vb, vc, tn, t, false, L, &cnt);
    else if (b->shape == K64_B3_CAPSULE) {
      for (int k = 0; k < ns; k++) sphere_tri(sp[k], b->radius, w->margin, va, vb, vc, tn, (t & 0x3FFFu) | ((u32)k << 14), true, L, &cnt);
      // A ridge / edge thinner than the sample spacing can slip between two spheres: add the point of the segment closest to the
      // triangle's edges as one more sample (id sample 4). Triangles whose plane is farther than the radius from the whole segment
      // (both ends in front) are skipped, as are those entirely behind it.
      float d0 = k64_vec3_dot(k64_vec3_sub(sp[0], va), tn), d1 = k64_vec3_dot(k64_vec3_sub(sp[ns - 1], va), tn);
      float lim = b->radius + w->margin;
      if (ns > 2 && (d0 < lim || d1 < lim) && (d0 >= 0.f || d1 >= 0.f)) {
        const k64_vec3_t tv[3] = { va, vb, vc };
        float best = 1e30f;
        k64_vec3_t bp = sp[0];
        for (int e = 0; e < 3; e++) {
          k64_vec3_t ea = tv[e], eb = tv[e == 2 ? 0 : e + 1], ed = k64_vec3_sub(eb, ea);
          float el = k64_vec3_len(ed);
          if (el < 1e-5f) continue;
          ed = k64_vec3_scale(ed, 1.f / el);
          k64_vec3_t p1, p2;
          seg_seg(b->p, b->ax[1], b->half.y, madd(ea, ed, el * 0.5f), ed, el * 0.5f, &p1, &p2);
          float dd = dist2(p1, p2);
          if (dd < best) best = dd, bp = p1;
        }
        if (best < lim * lim) sphere_tri(bp, b->radius, w->margin, va, vb, vc, tn, (t & 0x3FFFu) | (4u << 14), true, L, &cnt);
      }
    } else box_tri(b, &cs, w->margin, va, vb, vc, tn, t, w->mesh_edges != 0, L, &cnt);
  }
  if (b->shape != K64_B3_BOX) {
    // Seams: a sphere over the diagonal of a quad touches the edge of one triangle (normal leaning over the seam, e.g. (.36 .86 .36)) and
    // the face of the other. Where the same sphere has a face contact at least as deep, the edge contact is not the closest feature of
    // the surface: drop it (a lone edge contact, e.g. over a convex corner, stays).
    int keep = 0;
    for (int i = 0; i < cnt; i++) {
      bool drop = false;
      if (L[i].edge) {
        u32 si = b->shape == K64_B3_CAPSULE ? (L[i].id >> 14) & 7u : 0u;
        for (int j = 0; j < cnt && !drop; j++)
          drop = !L[j].edge && L[j].depth >= L[i].depth &&
                 (b->shape == K64_B3_CAPSULE ? (si == 4u || ((L[j].id >> 14) & 7u) == si) : true);
      }
      if (!drop) L[keep++] = L[i];
    }
    cnt = keep;
  }
  float inv_dt = 1.f / w->dt;
  for (int i = 0; i < cnt; i++) {
    k64_vec3_t sv;
    if (kin) sv = kin_vel(kin, L[i].pos, inv_dt);
    u32 id = b->shape == K64_B3_SPHERE ? (L[i].id | (tag << 24)) : (L[i].id | (tag << 24));
    if (b->shape != K64_B3_BOX) id = (L[i].id & 0x1FFFFu) | (tag << 24);    // sphere: one point per triangle id
    if (!k64_b3_emit(w, K64_B3_STATIC, ib, L[i].n, L[i].pos, L[i].depth, id, kin ? &sv : NULL)) break;
  }
}

void k64_b3_mesh_contacts(k64_b3world_t *w, u16 ib) {
  k64_colmesh_t *m = w->mesh;
  if (!m || w->bodies[ib].nomesh) return;
  if (w->bodies[ib].quiet && reuse(w, K64_B3_STATIC, ib)) return;
  surface(w, ib, m, NULL, 0);
  for (u16 k = 0; k < m->nkin; k++) {
    const k64_colkin_t *kin = &m->kin[k];
    if (!kin->on || !kin->mesh) continue;
    surface(w, ib, kin->mesh, kin, (u32)k + 1u);
  }
}
