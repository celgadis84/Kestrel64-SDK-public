// kestrel64-sdk — Verlet particles, distance constraints, PBD joints to rigid bodies (see k64/phys/verlet.h).
#include <k64/phys/verlet.h>

#define V3(x, y, z) ((k64_vec3_t){ x, y, z })

void k64_vl_init(k64_vworld_t *w, k64_vparticle_t *parts, u16 max_parts, k64_vlink_t *links, u16 max_links,
                 k64_vattach_t *att, u16 max_att) {
  *w = (k64_vworld_t){ 0 };
  w->parts = parts;
  w->max_parts = max_parts;
  w->links = links;
  w->max_links = max_links;
  w->att = att;
  w->max_att = max_att;
  w->g = V3(0.f, -9.81f, 0.f);
  w->damp = 0.995f;
  w->iterations = 10;
  w->radius = 0.03f;
  w->friction = 0.3f;
}

void k64_vl_clear(k64_vworld_t *w) { w->nparts = w->nlinks = w->natt = 0; }

int k64_vl_add(k64_vworld_t *w, k64_vec3_t pos, float inv_m) {
  if (w->nparts >= w->max_parts) return -1;
  k64_vparticle_t *p = &w->parts[w->nparts];
  p->p = p->prev = pos;
  p->inv_m = inv_m;
  return w->nparts++;
}

int k64_vl_link(k64_vworld_t *w, int a, int b, float len, int type) {
  if (w->nlinks >= w->max_links) return -1;
  if (len <= 0.f) len = k64_vec3_len(k64_vec3_sub(w->parts[b].p, w->parts[a].p));
  k64_vlink_t *l = &w->links[w->nlinks];
  l->a = (u16)a;
  l->b = (u16)b;
  l->type = (u8)type;
  l->len = len;
  return w->nlinks++;
}

void k64_vl_pin(k64_vworld_t *w, int i, k64_vec3_t pos) {
  k64_vparticle_t *p = &w->parts[i];
  p->p = p->prev = pos;
  p->inv_m = 0.f;
}

void k64_vl_unpin(k64_vworld_t *w, int i, float inv_m) { w->parts[i].inv_m = inv_m; }

int k64_vl_chain(k64_vworld_t *w, k64_vec3_t a, k64_vec3_t b, int n, float inv_m, float inv_m_end, int type) {
  if (w->nparts + n + 1 > w->max_parts || w->nlinks + n > w->max_links) return -1;
  int first = w->nparts;
  for (int i = 0; i <= n; i++) {
    float t = (float)i / (float)n;
    k64_vec3_t p = k64_vec3_lerp(a, b, t);
    k64_vl_add(w, p, (i == 0 || i == n) ? inv_m_end : inv_m);
  }
  for (int i = 0; i < n; i++) k64_vl_link(w, first + i, first + i + 1, 0.f, type);
  return first;
}

int k64_vl_grid(k64_vworld_t *w, k64_vec3_t origin, k64_vec3_t du, k64_vec3_t dv, int nu, int nv, float inv_m) {
  int links = (nu - 1) * nv + nu * (nv - 1) + 2 * (nu - 1) * (nv - 1);
  if (w->nparts + nu * nv > w->max_parts || w->nlinks + links > w->max_links) return -1;
  int first = w->nparts;
  for (int v = 0; v < nv; v++)
    for (int u = 0; u < nu; u++) {
      k64_vec3_t p = k64_vec3_add(origin, k64_vec3_add(k64_vec3_scale(du, (float)u), k64_vec3_scale(dv, (float)v)));
      k64_vl_add(w, p, inv_m);
    }
  for (int v = 0; v < nv; v++)
    for (int u = 0; u < nu; u++) {
      int i = first + v * nu + u;
      if (u + 1 < nu) k64_vl_link(w, i, i + 1, 0.f, K64_VL_RIGID);
      if (v + 1 < nv) k64_vl_link(w, i, i + nu, 0.f, K64_VL_RIGID);
      if (u + 1 < nu && v + 1 < nv) {
        k64_vl_link(w, i, i + nu + 1, 0.f, K64_VL_RIGID);
        k64_vl_link(w, i + 1, i + nu, 0.f, K64_VL_RIGID);
      }
    }
  return first;
}

bool k64_vl_attach(k64_vworld_t *w, int i, int body, k64_vec3_t local) {
  if (w->natt >= w->max_att || !w->rb) return false;
  k64_vattach_t *a = &w->att[w->natt++];
  a->particle = (u16)i;
  a->body = (u16)body;
  a->local = local;
  k64_vparticle_t *p = &w->parts[i];
  p->p = p->prev = k64_b3_local_to_world(&w->rb->bodies[body], local);
  return true;
}

float k64_vl_chain_length(const k64_vworld_t *w, int first, int n) {
  float s = 0.f;
  for (int i = 0; i < n; i++)
    s += k64_vec3_len(k64_vec3_sub(w->parts[first + i + 1].p, w->parts[first + i].p));
  return s;
}

// ---- solver -----------------------------------------------------------------------------------------
static void solve_link(k64_vparticle_t *P, const k64_vlink_t *l) {
  k64_vparticle_t *a = &P[l->a], *b = &P[l->b];
  float wsum = a->inv_m + b->inv_m;
  if (wsum <= 0.f) return;
  k64_vec3_t d = k64_vec3_sub(b->p, a->p);
  float d2 = k64_vec3_dot(d, d);
  if (d2 < 1e-12f) return;
  float dist = k64_sqrtf(d2), diff = dist - l->len;
  if (l->type == K64_VL_ROPE && diff <= 0.f) return;
  float s = diff / (dist * wsum);
  a->p = k64_vec3_add(a->p, k64_vec3_scale(d, s * a->inv_m));
  b->p = k64_vec3_sub(b->p, k64_vec3_scale(d, s * b->inv_m));
}

static k64_vec3_t iw_mul(const float *m, k64_vec3_t x) {
  return V3(m[0] * x.x + m[1] * x.y + m[2] * x.z, m[1] * x.x + m[3] * x.y + m[4] * x.z, m[2] * x.x + m[4] * x.y + m[5] * x.z);
}

// PBD joint: particle p onto the body point; the correction is shared by inverse (effective) mass.
static void solve_attach(k64_vworld_t *w, const k64_vattach_t *at, float inv_dt) {
  k64_b3body_t *b = &w->rb->bodies[at->body];
  k64_vparticle_t *pt = &w->parts[at->particle];
  if (!b->active) return;
  k64_vec3_t P = k64_b3_local_to_world(b, at->local), C = k64_vec3_sub(pt->p, P);
  float d2 = k64_vec3_dot(C, C);
  if (d2 < 1e-12f) return;
  float dist = k64_sqrtf(d2);
  k64_vec3_t n = k64_vec3_scale(C, 1.f / dist), r = k64_vec3_sub(P, b->p);
  k64_vec3_t rxn = k64_vec3_cross(r, n), wr = iw_mul(b->iw, rxn);
  float wk = b->inv_m + k64_vec3_dot(rxn, wr), sum = pt->inv_m + wk;
  if (sum <= 0.f) return;
  float lam = dist / sum;
  pt->p = k64_vec3_sub(pt->p, k64_vec3_scale(n, lam * pt->inv_m));
  if (b->inv_m <= 0.f) return;
  k64_vec3_t dp = k64_vec3_scale(n, lam * b->inv_m), dth = k64_vec3_scale(wr, lam);
  b->p = k64_vec3_add(b->p, dp);
  float hx = dth.x * 0.5f, hy = dth.y * 0.5f, hz = dth.z * 0.5f;
  k64_quat_t q = b->q;
  k64_quat_t nq = { q.x + hx * q.w + hy * q.z - hz * q.y, q.y + hy * q.w + hz * q.x - hx * q.z,
                    q.z + hz * q.w + hx * q.y - hy * q.x, q.w - hx * q.x - hy * q.y - hz * q.z };
  float s = k64_rsqrtf(nq.x * nq.x + nq.y * nq.y + nq.z * nq.z + nq.w * nq.w);
  b->q = (k64_quat_t){ nq.x * s, nq.y * s, nq.z * s, nq.w * s };
  b->v = k64_vec3_add(b->v, k64_vec3_scale(dp, inv_dt));
  b->w = k64_vec3_add(b->w, k64_vec3_scale(dth, inv_dt));
  k64_b3_refresh(b, w->rb->margin);
}

// Particles as small spheres against the level triangles (one-sided, like the rest of col/mesh).
static void collide_mesh(k64_vworld_t *w) {
  k64_colmesh_t *m = w->mesh;
  float r = w->radius;
  for (int i = 0; i < w->nparts; i++) {
    k64_vparticle_t *p = &w->parts[i];
    if (p->inv_m <= 0.f) continue;
    k64_aabb_t box = { V3(p->p.x - r, p->p.y - r, p->p.z - r), V3(p->p.x + r, p->p.y + r, p->p.z + r) };
    u16 tris[16];
    u32 nt = k64_colmesh_query(m, &box, tris, 16);
    for (u32 k = 0; k < nt; k++) {
      u16 t = tris[k];
      k64_vec3_t tn = m->normals[t];
      k64_vec3_t a = m->verts[m->idx[3 * t]], b = m->verts[m->idx[3 * t + 1]], c = m->verts[m->idx[3 * t + 2]];
      float pd = k64_vec3_dot(k64_vec3_sub(p->p, a), tn);
      if (pd < 0.f || pd >= r) continue;
      k64_vec3_t q = k64_col_closest_tri(p->p, a, b, c), dv = k64_vec3_sub(p->p, q);
      float d2 = k64_vec3_dot(dv, dv);
      if (d2 >= r * r) continue;
      float d = k64_sqrtf(d2);
      k64_vec3_t n = d > 1e-5f ? k64_vec3_scale(dv, 1.f / d) : tn;
      p->p = k64_vec3_add(p->p, k64_vec3_scale(n, r - d));
      k64_vec3_t v = k64_vec3_sub(p->p, p->prev);
      float vn = k64_vec3_dot(v, n);
      k64_vec3_t vt = k64_vec3_sub(v, k64_vec3_scale(n, vn));
      if (vn < 0.f) vn = 0.f;                    // inelastic: the part going into the surface is lost
      v = k64_vec3_add(k64_vec3_scale(vt, 1.f - w->friction), k64_vec3_scale(n, vn));
      p->prev = k64_vec3_sub(p->p, v);
    }
  }
}

void k64_vl_step(k64_vworld_t *w, float dt) {
  float dt2 = dt * dt, inv_dt = 1.f / dt;
  for (int i = 0; i < w->nparts; i++) {
    k64_vparticle_t *p = &w->parts[i];
    if (p->inv_m <= 0.f) {
      p->prev = p->p;
      continue;
    }
    k64_vec3_t v = k64_vec3_scale(k64_vec3_sub(p->p, p->prev), w->damp);
    p->prev = p->p;
    p->p = k64_vec3_add(k64_vec3_add(p->p, v), k64_vec3_scale(w->g, dt2));
  }
  for (int i = 0; i < w->natt; i++) {          // bodies tied to the rope do not sleep
    k64_b3body_t *b = &w->rb->bodies[w->att[i].body];
    b->asleep = 0;
    b->sleep_t = 0.f;
  }
  for (int it = 0; it < w->iterations; it++) {
    if (it & 1)
      for (int i = w->nlinks - 1; i >= 0; i--) solve_link(w->parts, &w->links[i]);
    else
      for (int i = 0; i < w->nlinks; i++) solve_link(w->parts, &w->links[i]);
    for (int i = 0; i < w->natt; i++) solve_attach(w, &w->att[i], inv_dt);
    if (w->mesh && (it == 0 || it == w->iterations - 1)) collide_mesh(w);
  }
}

// ---- fast step (k64_vfast_t) ----------------------------------------------------------------------------------------------------
#define VF_PT(P, off) ((k64_vparticle_t *)((u8 *)(P) + (off)))

void k64_vf_init(k64_vfast_t *vf, k64_vflink_t *lk, float *im) {
  __builtin_memset(vf, 0, sizeof *vf);
  vf->lk = lk, vf->im = im;
  for (int i = 0; i < K64_VF_GROUPS; i++) vf->col[i].nt = 0xFFFFu;
}

bool k64_vf_group(k64_vfast_t *vf, int l0, int nl, int p0, int np, int type) {
  if (vf->ngrp >= K64_VF_GROUPS) return false;
  vf->grp[vf->ngrp++] = (k64_vfgroup_t){ (u16)l0, (u16)nl, (u16)p0, (u16)np, (u8)(type == K64_VL_ROPE) };
  return true;
}

static void vf_shares(k64_vfast_t *vf, const k64_vworld_t *w) {
  const k64_vparticle_t *P = w->parts;
  for (u32 i = 0; i < w->nparts; i++) vf->im[i] = P[i].inv_m;
  for (u32 l = 0; l < w->nlinks; l++) {
    k64_vflink_t *k = &vf->lk[l];
    float ia = VF_PT(P, k->oa)->inv_m, ib = VF_PT(P, k->ob)->inv_m, ws = ia + ib, r0 = k->l2 > 0.f ? 0.5f / k->l2 : 0.f;
    k->ka = ws > 0.f ? r0 * ia / ws : 0.f, k->kb = ws > 0.f ? r0 * ib / ws : 0.f;
  }
}

void k64_vf_build(k64_vfast_t *vf, const k64_vworld_t *w) {
  for (u32 l = 0; l < w->nlinks; l++) {
    const k64_vlink_t *s = &w->links[l];
    k64_vflink_t *k = &vf->lk[l];
    k->oa = s->a * (u32)sizeof(k64_vparticle_t), k->ob = s->b * (u32)sizeof(k64_vparticle_t);
    k->l2 = s->len * s->len, k->hi = 1.21f * k->l2;
  }
  for (int i = 0; i < K64_VF_GROUPS; i++) vf->col[i].nt = 0xFFFFu;
  vf_shares(vf, w);
}

// Relaxes one link (Jakobsen form up to 10 % stretch, exact beyond; a rope link under its length is left alone). `rope` is a
// constant per group, the test folds away.
K64_INLINE void vf_link(k64_vparticle_t *P, const k64_vflink_t *k, bool rope) {
  k64_vparticle_t *a = VF_PT(P, k->oa), *b = VF_PT(P, k->ob);
  float ax = a->p.x, ay = a->p.y, az = a->p.z, bx = b->p.x, by = b->p.y, bz = b->p.z;   // locals: no reload after the stores to a
  float dx = bx - ax, dy = by - ay, dz = bz - az;
  float d2 = dx * dx + dy * dy + dz * dz, e = d2 - k->l2;
  if (rope && e <= 0.f) return;
  if (!(d2 < k->hi)) e *= (k->l2 + k->l2) / (d2 + k->l2);
  float fa = e * k->ka, fb = e * k->kb;
  a->p.x = ax + dx * fa, a->p.y = ay + dy * fa, a->p.z = az + dz * fa;
  b->p.x = bx - dx * fb, b->p.y = by - dy * fb, b->p.z = bz - dz * fb;
}
static void vf_sweep_rigid(k64_vparticle_t *P, const k64_vflink_t *L, int n, bool back) {
  if (back)
    for (int i = n - 1; i >= 0; i--) vf_link(P, &L[i], false);
  else
    for (int i = 0; i < n; i++) vf_link(P, &L[i], false);
}
static void vf_sweep_rope(k64_vparticle_t *P, const k64_vflink_t *L, int n, bool back) {
  if (back)
    for (int i = n - 1; i >= 0; i--) vf_link(P, &L[i], true);
  else
    for (int i = 0; i < n; i++) vf_link(P, &L[i], true);
}

// PBD joint particle -> body point, effective-mass weighted; the body turn is one inline quaternion update (half angles, one Newton
// renormalisation).
static void vf_attach(k64_vworld_t *w, const k64_vattach_t *at, float inv_dt) {
  k64_b3body_t *b = &w->rb->bodies[at->body];
  k64_vparticle_t *pt = &w->parts[at->particle];
  if (!b->active) return;
  k64_vec3_t P = k64_b3_local_to_world(b, at->local), C = k64_vec3_sub(pt->p, P);
  float d2 = k64_vec3_dot(C, C);
  if (d2 < 1e-12f) return;
  float dist = k64_sqrtf(d2);
  k64_vec3_t n = k64_vec3_scale(C, 1.f / dist), r = k64_vec3_sub(P, b->p);
  k64_vec3_t rxn = k64_vec3_cross(r, n), wr = iw_mul(b->iw, rxn);
  float wk = b->inv_m + k64_vec3_dot(rxn, wr), sum = pt->inv_m + wk;
  if (sum <= 0.f) return;
  float lam = dist / sum;
  pt->p = k64_vec3_sub(pt->p, k64_vec3_scale(n, lam * pt->inv_m));
  if (b->inv_m <= 0.f) return;
  k64_vec3_t dp = k64_vec3_scale(n, lam * b->inv_m), dth = k64_vec3_scale(wr, lam);
  b->p = k64_vec3_add(b->p, dp);
  float hx = dth.x * 0.5f, hy = dth.y * 0.5f, hz = dth.z * 0.5f;
  k64_quat_t q = b->q;
  k64_quat_t nq = { q.x + hx * q.w + hy * q.z - hz * q.y, q.y + hy * q.w + hz * q.x - hx * q.z,
                    q.z + hz * q.w + hx * q.y - hy * q.x, q.w - hx * q.x - hy * q.y - hz * q.z };
  float s = k64_rsqrtf(nq.x * nq.x + nq.y * nq.y + nq.z * nq.z + nq.w * nq.w);
  b->q = (k64_quat_t){ nq.x * s, nq.y * s, nq.z * s, nq.w * s };
  b->v = k64_vec3_add(b->v, k64_vec3_scale(dp, inv_dt));
  b->w = k64_vec3_add(b->w, k64_vec3_scale(dth, inv_dt));
  k64_b3_refresh(b, w->rb->margin);
}

// One particle (small sphere) against a triangle list (same contact as collide_mesh).
static void vf_collide_one(k64_vworld_t *w, k64_vparticle_t *p, const u16 *tris, u32 nt) {
  const k64_colmesh_t *m = w->mesh;
  float r = w->radius;
  for (u32 k = 0; k < nt; k++) {
    u16 t = tris[k];
    k64_vec3_t tn = m->normals[t];
    k64_vec3_t a = m->verts[m->idx[3 * t]];
    float pd = k64_vec3_dot(k64_vec3_sub(p->p, a), tn);
    if (pd < 0.f || pd >= r) continue;
    k64_vec3_t b = m->verts[m->idx[3 * t + 1]], c = m->verts[m->idx[3 * t + 2]];
    k64_vec3_t q = k64_col_closest_tri(p->p, a, b, c), dv = k64_vec3_sub(p->p, q);
    float d2 = k64_vec3_dot(dv, dv);
    if (d2 >= r * r) continue;
    float d = k64_sqrtf(d2);
    k64_vec3_t n = d > 1e-5f ? k64_vec3_scale(dv, 1.f / d) : tn;
    p->p = k64_vec3_add(p->p, k64_vec3_scale(n, r - d));
    k64_vec3_t v = k64_vec3_sub(p->p, p->prev);
    float vn = k64_vec3_dot(v, n);
    k64_vec3_t vt = k64_vec3_sub(v, k64_vec3_scale(n, vn));
    if (vn < 0.f) vn = 0.f;                                  // inelastic: the part going into the surface is lost
    v = k64_vec3_add(k64_vec3_scale(vt, 1.f - w->friction), k64_vec3_scale(n, vn));
    p->prev = k64_vec3_sub(p->p, v);
  }
}

// Particles of group gi: ONE mesh query for the box around all of them (instead of one per particle), reused while the group stays
// inside the queried box (+0.1 m), triangles prefiltered by plane against the group box; a list cut at the cap falls back to the
// per-particle query.
#define VF_CMARGIN 0.1f
static void vf_collide_group(k64_vfast_t *vf, k64_vworld_t *w, u32 gi) {
  k64_colmesh_t *m = w->mesh;
  float r = w->radius;
  u32 first = vf->grp[gi].p0, n = vf->grp[gi].np;
  k64_vec3_t lo = V3(1e30f, 1e30f, 1e30f), hi = V3(-1e30f, -1e30f, -1e30f);
  u32 nfree = 0;
  for (u32 i = first; i < first + n; i++) {
    const k64_vparticle_t *p = &w->parts[i];
    if (p->inv_m <= 0.f) continue;
    nfree++;
    lo.x = p->p.x < lo.x ? p->p.x : lo.x, lo.y = p->p.y < lo.y ? p->p.y : lo.y, lo.z = p->p.z < lo.z ? p->p.z : lo.z;
    hi.x = p->p.x > hi.x ? p->p.x : hi.x, hi.y = p->p.y > hi.y ? p->p.y : hi.y, hi.z = p->p.z > hi.z ? p->p.z : hi.z;
  }
  if (!nfree) return;
  __typeof__(vf->col[0]) *cc = &vf->col[gi];
  const k64_aabb_t *cb = &cc->box;
  if (cc->nt == 0xFFFFu || lo.x - r < cb->lo.x || lo.y - r < cb->lo.y || lo.z - r < cb->lo.z || hi.x + r > cb->hi.x ||
      hi.y + r > cb->hi.y || hi.z + r > cb->hi.z) {
    float g = r + VF_CMARGIN;
    cc->box = (k64_aabb_t){ V3(lo.x - g, lo.y - g, lo.z - g), V3(hi.x + g, hi.y + g, hi.z + g) };
    u32 q = k64_colmesh_query(m, &cc->box, cc->tri, K64_VF_CTRIS);
    cc->nt = q < K64_VF_CTRIS ? (u16)q : 0xFFFFu;           // cut at the cap: not complete, per-particle queries below
  }
  u16 tris[K64_VF_CTRIS];
  u32 nt = 0;
  if (cc->nt != 0xFFFFu) {                                  // keep only triangles whose plane crosses the slab [0, r) somewhere in the box
    k64_vec3_t c = V3((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f);
    k64_vec3_t e = V3((hi.x - lo.x) * 0.5f, (hi.y - lo.y) * 0.5f, (hi.z - lo.z) * 0.5f);
    for (u32 k = 0; k < cc->nt; k++) {
      u16 t = cc->tri[k];
      k64_vec3_t tn = m->normals[t];
      float dc = k64_vec3_dot(k64_vec3_sub(c, m->verts[m->idx[3 * t]]), tn);
      float ext = k64_fabsf(tn.x) * e.x + k64_fabsf(tn.y) * e.y + k64_fabsf(tn.z) * e.z;
      if (dc + ext >= 0.f && dc - ext < r) tris[nt++] = t;
    }
    if (!nt) return;
  }
  for (u32 i = first; i < first + n; i++) {
    k64_vparticle_t *p = &w->parts[i];
    if (p->inv_m <= 0.f) continue;
    if (cc->nt != 0xFFFFu) {
      vf_collide_one(w, p, tris, nt);
    } else {
      k64_aabb_t pb = { V3(p->p.x - r, p->p.y - r, p->p.z - r), V3(p->p.x + r, p->p.y + r, p->p.z + r) };
      u16 pt[16];
      vf_collide_one(w, p, pt, k64_colmesh_query(m, &pb, pt, 16));
    }
  }
}

void k64_vf_step(k64_vfast_t *vf, k64_vworld_t *w, float dt) {
  float inv_dt = 1.f / dt, damp = w->damp;
  k64_vec3_t g = k64_vec3_scale(w->g, dt * dt);
  bool dirty = false;
  for (u32 i = 0; i < w->nparts; i++) {
    k64_vparticle_t *p = &w->parts[i];
    dirty |= p->inv_m != vf->im[i];
    if (p->inv_m <= 0.f) {
      p->prev = p->p;
      continue;
    }
    float vx = (p->p.x - p->prev.x) * damp, vy = (p->p.y - p->prev.y) * damp, vz = (p->p.z - p->prev.z) * damp;
    p->prev = p->p;
    p->p.x += vx + g.x, p->p.y += vy + g.y, p->p.z += vz + g.z;
  }
  if (dirty) vf_shares(vf, w);
  for (u32 i = 0; i < w->natt; i++) {                       // bodies tied to the rope do not sleep
    k64_b3body_t *b = &w->rb->bodies[w->att[i].body];
    b->asleep = 0;
    b->sleep_t = 0.f;
  }
  k64_vparticle_t *P = w->parts;
  for (int it = 0; it < w->iterations; it++) {
    bool back = it & 1;                                     // same link order as k64_vl_step: all of them forwards, then backwards
    for (int gi = 0; gi < vf->ngrp; gi++) {
      const k64_vfgroup_t *gr = &vf->grp[back ? vf->ngrp - 1 - gi : gi];
      (gr->rope ? vf_sweep_rope : vf_sweep_rigid)(P, vf->lk + gr->l0, gr->nl, back);
    }
    for (u32 i = 0; i < w->natt; i++) vf_attach(w, &w->att[i], inv_dt);
    if (w->mesh && (it == 0 || it == w->iterations - 1))
      for (u32 gi = 0; gi < vf->ngrp; gi++) vf_collide_group(vf, w, gi);
  }
}
