// kestrel64-sdk — 3D rigid bodies: one world step (see k64/phys/body3d.h).
//
// Order: kinematic wake-up -> sort and sweep + narrowphase (bodies, then level mesh) -> contacts
// matched to last step's for warm starting -> integrate velocities -> solve (accumulated impulses,
// friction then normal) -> integrate poses -> sleeping islands -> callbacks. Normals a -> b.
#include <k64/phys/body3d.h>
#include "body3d_int.h"

#define QUIET_D 0.002f                  // m: drift allowed while contacts are reused
#define QUIET_Q 0.99997f                // cos^2(half angle): ~0.6 deg
// |q|^2 |q_ref|^2: the pose quaternions are only normalized to k64_rsqrtf accuracy (~0.2 %)
static inline float k64_b3_qq(const k64_b3body_t *b) {
  return (b->q.x * b->q.x + b->q.y * b->q.y + b->q.z * b->q.z + b->q.w * b->q.w) *
         (b->q_ref.x * b->q_ref.x + b->q_ref.y * b->q_ref.y + b->q_ref.z * b->q_ref.z + b->q_ref.w * b->q_ref.w);
}
#define MAX_BIAS 3.f                   // cap of the position correction speed, m/s
#define V3(x, y, z) ((k64_vec3_t){ x, y, z })
#define V3_MID(a, b) V3(((a).x + (b).x) * 0.5f, ((a).y + (b).y) * 0.5f, ((a).z + (b).z) * 0.5f)
#define V3_HALF(a, b) V3(((b).x - (a).x) * 0.5f, ((b).y - (a).y) * 0.5f, ((b).z - (a).z) * 0.5f)

static k64_vec3_t madd3(k64_vec3_t a, k64_vec3_t d, float s) { return V3(a.x + d.x * s, a.y + d.y * s, a.z + d.z * s); }

static k64_b3body_t *bp(k64_b3world_t *w, u16 i) { return i == K64_B3_STATIC ? &w->sbody : &w->bodies[i]; }

// ---- broadphase -------------------------------------------------------------------------------------
static void wake_if_asleep(k64_b3world_t *w, u16 i) {
  k64_b3body_t *b = &w->bodies[i];
  if (b->asleep && b->inv_m > 0.f) k64_b3_wake(w, i);
}

static void broadphase(k64_b3world_t *w) {
  k64_b3body_t *B = w->bodies;
  u16 *sw = w->sweep;
  int n = w->nsweep;
  for (int i = 1; i < n; i++) {        // insertion sort by min x (near sorted from step to step)
    u16 key = sw[i];
    float kx = B[key].box.lo.x;
    int j = i - 1;
    while (j >= 0 && B[sw[j]].box.lo.x > kx) {
      sw[j + 1] = sw[j];
      j--;
    }
    sw[j + 1] = key;
  }
  k64_b3_hash_prev(w);
  for (int i = 0; i < n; i++) {
    u16 ia = sw[i];
    const k64_b3body_t *a = &B[ia];
    bool dorm_a = a->inv_m == 0.f || a->asleep;
    for (int j = i + 1; j < n; j++) {
      u16 ib = sw[j];
      const k64_b3body_t *b = &B[ib];
      if (b->box.lo.x > a->box.hi.x) break;
      if (b->box.lo.y > a->box.hi.y || b->box.hi.y < a->box.lo.y) continue;
      if (b->box.lo.z > a->box.hi.z || b->box.hi.z < a->box.lo.z) continue;
      if (!(a->layers & b->layers)) continue;
      if (dorm_a && (b->inv_m == 0.f || b->asleep)) continue;
      if (w->ncontacts >= w->max_contacts) return;
      u16 lo = ia < ib ? ia : ib, hi = ia < ib ? ib : ia;
      if (k64_b3_pair(w, lo, hi)) {
        wake_if_asleep(w, lo);
        wake_if_asleep(w, hi);
      }
    }
  }
}

// Wakes sleeping props near a kinematic body that moved this tick.
static void kin_wake(k64_b3world_t *w) {
  k64_colmesh_t *m = w->mesh;
  if (!m) return;
  for (u16 k = 0; k < m->nkin; k++) {
    const k64_colkin_t *kin = &m->kin[k];
    if (!kin->on || !kin->mesh) continue;
    if (kin->pos.x == kin->prev_pos.x && kin->pos.y == kin->prev_pos.y && kin->pos.z == kin->prev_pos.z &&
        kin->yaw == kin->prev_yaw)
      continue;
    k64_vec3_t lc = V3_MID(kin->mesh->bounds.lo, kin->mesh->bounds.hi);
    k64_vec3_t hf = V3_HALF(kin->mesh->bounds.lo, kin->mesh->bounds.hi);
    float r = k64_vec3_len(hf) + 0.1f;
    k64_vec3_t c = k64_colkin_to_world(kin, lc);
    k64_aabb_t box = { { c.x - r, c.y - r, c.z - r }, { c.x + r, c.y + r, c.z + r } };
    for (int i = 0; i < w->nbodies; i++) {
      k64_b3body_t *b = &w->bodies[i];
      if (!b->active || b->inv_m == 0.f || !k64_aabb_overlap(&box, &b->box)) continue;
      b->quiet = 0;                    // the surface moved under it: no reused contacts
      if (b->asleep) k64_b3_wake(w, i);
    }
  }
}

// ---- solver -----------------------------------------------------------------------------------------
// The three impulses of a contact (normal, tangent 1, tangent 2) are applied in one pass. Side a is
// skipped for level / kinematic geometry (K64_B3_STATIC: no velocity of its own, sv is the surface's).
static inline __attribute__((always_inline)) void apply3(k64_b3body_t *a, k64_b3body_t *b, const k64_b3contact_t *c, float j0, float j1, float j2) {
  const k64_vec3_t *d = c->d;
  float lx = d[0].x * j0 + d[1].x * j1 + d[2].x * j2;
  float ly = d[0].y * j0 + d[1].y * j1 + d[2].y * j2;
  float lz = d[0].z * j0 + d[1].z * j1 + d[2].z * j2;
  float sb = b->inv_m;
  b->v.x += lx * sb;
  b->v.y += ly * sb;
  b->v.z += lz * sb;
  b->w.x += c->wb[0].x * j0 + c->wb[1].x * j1 + c->wb[2].x * j2;
  b->w.y += c->wb[0].y * j0 + c->wb[1].y * j1 + c->wb[2].y * j2;
  b->w.z += c->wb[0].z * j0 + c->wb[1].z * j1 + c->wb[2].z * j2;
  if (!a) return;
  float sa = a->inv_m;
  a->v.x -= lx * sa;
  a->v.y -= ly * sa;
  a->v.z -= lz * sa;
  a->w.x -= c->wa[0].x * j0 + c->wa[1].x * j1 + c->wa[2].x * j2;
  a->w.y -= c->wa[0].y * j0 + c->wa[1].y * j1 + c->wa[2].y * j2;
  a->w.z -= c->wa[0].z * j0 + c->wa[1].z * j1 + c->wa[2].z * j2;
}

static inline __attribute__((always_inline)) k64_vec3_t iw_mul(const float *m, k64_vec3_t x) {
  return V3(m[0] * x.x + m[1] * x.y + m[2] * x.z, m[1] * x.x + m[3] * x.y + m[4] * x.z, m[2] * x.x + m[4] * x.y + m[5] * x.z);
}

static void prestep(k64_b3world_t *w, k64_b3contact_t *c, float inv_dt) {
  bool st = c->a == K64_B3_STATIC;
  k64_b3body_t *a = st ? NULL : &w->bodies[c->a], *b = &w->bodies[c->b];
  k64_vec3_t n = c->n, t1;
  if (k64_fabsf(n.x) >= 0.57735f) t1 = V3(n.y, -n.x, 0.f);
  else t1 = V3(0.f, n.z, -n.y);
  t1 = k64_vec3_scale(t1, k64_rsqrtf(k64_vec3_dot(t1, t1)));
  c->d[0] = n;
  c->d[1] = t1;
  c->d[2] = k64_vec3_cross(n, t1);
  c->rb = k64_vec3_sub(c->pos, b->p);
  float km = b->inv_m;
  k64_vec3_t rna[3], rnb[3];
  for (int k = 0; k < 3; k++) {
    rnb[k] = k64_vec3_cross(c->rb, c->d[k]);
    c->wb[k] = iw_mul(b->iw, rnb[k]);
  }
  if (a) {
    c->ra = k64_vec3_sub(c->pos, a->p);
    km += a->inv_m;
    for (int k = 0; k < 3; k++) {
      rna[k] = k64_vec3_cross(c->ra, c->d[k]);
      c->wa[k] = iw_mul(a->iw, rna[k]);
    }
  } else {
    c->ra = k64_vec3_sub(c->pos, w->sbody.p);
    for (int k = 0; k < 3; k++) rna[k] = c->wa[k] = V3(0.f, 0.f, 0.f);
  }
  for (int k = 0; k < 3; k++) {
    float kk = km + k64_vec3_dot(rna[k], c->wa[k]) + k64_vec3_dot(rnb[k], c->wb[k]);
    c->m[k] = kk > 0.f ? 1.f / kk : 0.f;
  }
  // normal velocity change per unit tangent impulse (lets solve() skip a second relative velocity)
  c->kn[0] = k64_vec3_dot(rna[0], c->wa[1]) + k64_vec3_dot(rnb[0], c->wb[1]);
  c->kn[1] = k64_vec3_dot(rna[0], c->wa[2]) + k64_vec3_dot(rnb[0], c->wb[2]);
  // relative normal velocity
  k64_vec3_t rb = c->rb;
  float vx = b->v.x + b->w.y * rb.z - b->w.z * rb.y - c->sv.x;
  float vy = b->v.y + b->w.z * rb.x - b->w.x * rb.z - c->sv.y;
  float vz = b->v.z + b->w.x * rb.y - b->w.y * rb.x - c->sv.z;
  if (a) {
    k64_vec3_t ra = c->ra;
    vx -= a->v.x + a->w.y * ra.z - a->w.z * ra.y;
    vy -= a->v.y + a->w.z * ra.x - a->w.x * ra.z;
    vz -= a->v.z + a->w.x * ra.y - a->w.y * ra.x;
  }
  float vn = vx * n.x + vy * n.y + vz * n.z;
  float depth = c->depth;
  float want;
  float bounce = vn < -w->rest_threshold ? -c->restitution * vn : 0.f;
  if (depth < 0.f) {                   // speculative: may close the gap, no more
    want = depth * inv_dt;
    if (bounce > 0.f && vn * (1.f / inv_dt) < depth) want = -1e9f;   // reaches it this step: let it hit, bounce next
  } else {
    float over = depth - w->slop;
    float push = over > 0.f ? w->baumgarte * inv_dt * over : 0.f;
    if (push > MAX_BIAS) push = MAX_BIAS;
    want = push > bounce ? push : bounce;
  }
  c->bias = want;
  c->mw = 0.f;
  apply3(a, b, c, c->jn, c->jt1, c->jt2);   // warm start
  if (w->torsion > 0.f) {                    // torsional friction row: spin about the normal
    c->twb = iw_mul(b->iw, n);
    float kk = k64_vec3_dot(n, c->twb);
    if (a) {
      c->twa = iw_mul(a->iw, n);
      kk += k64_vec3_dot(n, c->twa);
    } else {
      c->twa = V3(0.f, 0.f, 0.f);
    }
    c->mw = kk > 0.f ? 1.f / kk : 0.f;
    float j = c->jtw;
    b->w.x += c->twb.x * j, b->w.y += c->twb.y * j, b->w.z += c->twb.z * j;
    if (a) a->w.x -= c->twa.x * j, a->w.y -= c->twa.y * j, a->w.z -= c->twa.z * j;
  } else {
    c->jtw = 0.f;
  }
}

// Friction (both tangents from the same velocity, projected onto the circular cone) then normal; the normal
// velocity after the friction impulses comes from the coupling terms kn, not from a second relative velocity.
static void solve(k64_b3world_t *w, k64_b3contact_t *c) {
  k64_b3body_t *a = c->a == K64_B3_STATIC ? NULL : &w->bodies[c->a], *b = &w->bodies[c->b];
  k64_vec3_t rb = c->rb;
  float vx = b->v.x + b->w.y * rb.z - b->w.z * rb.y - c->sv.x;
  float vy = b->v.y + b->w.z * rb.x - b->w.x * rb.z - c->sv.y;
  float vz = b->v.z + b->w.x * rb.y - b->w.y * rb.x - c->sv.z;
  if (a) {
    k64_vec3_t ra = c->ra;
    vx -= a->v.x + a->w.y * ra.z - a->w.z * ra.y;
    vy -= a->v.y + a->w.z * ra.x - a->w.x * ra.z;
    vz -= a->v.z + a->w.x * ra.y - a->w.y * ra.x;
  }
  const k64_vec3_t *d = c->d;
  float vn = vx * d[0].x + vy * d[0].y + vz * d[0].z;
  float dj1 = -(vx * d[1].x + vy * d[1].y + vz * d[1].z) * c->m[1];
  float dj2 = -(vx * d[2].x + vy * d[2].y + vz * d[2].z) * c->m[2];
  float n1 = c->jt1 + dj1, n2 = c->jt2 + dj2, lim = c->friction * c->jn, l2 = n1 * n1 + n2 * n2;
  if (l2 > lim * lim) {
    float s = lim > 0.f ? lim * k64_rsqrtf(l2) : 0.f;
    n1 *= s;
    n2 *= s;
  }
  dj1 = n1 - c->jt1;
  dj2 = n2 - c->jt2;
  c->jt1 = n1;
  c->jt2 = n2;
  vn += dj1 * c->kn[0] + dj2 * c->kn[1];
  float nj = c->jn + (c->bias - vn) * c->m[0];
  if (nj < 0.f) nj = 0.f;
  float dj = nj - c->jn;
  c->jn = nj;
  apply3(a, b, c, dj, dj1, dj2);
  if (c->mw > 0.f) {                   // torsional friction: limited by friction * normal impulse * patch radius
    float wr = (b->w.x - (a ? a->w.x : 0.f)) * d[0].x + (b->w.y - (a ? a->w.y : 0.f)) * d[0].y + (b->w.z - (a ? a->w.z : 0.f)) * d[0].z;
    float tl = c->friction * c->jn * w->torsion, nt = c->jtw - wr * c->mw;
    nt = nt > tl ? tl : (nt < -tl ? -tl : nt);
    float dt_ = nt - c->jtw;
    c->jtw = nt;
    b->w.x += c->twb.x * dt_, b->w.y += c->twb.y * dt_, b->w.z += c->twb.z * dt_;
    if (a) a->w.x -= c->twa.x * dt_, a->w.y -= c->twa.y * dt_, a->w.z -= c->twa.z * dt_;
  }
}

// ---- sleeping ---------------------------------------------------------------------------------------
static u16 uf_find(k64_b3body_t *B, u16 i) {
  while (B[i].uf != i) {
    B[i].uf = B[B[i].uf].uf;
    i = B[i].uf;
  }
  return i;
}

static void sleep_islands(k64_b3world_t *w, float dt) {
  k64_b3body_t *B = w->bodies;
  float lin2 = w->sleep_lin * w->sleep_lin, ang2 = w->sleep_ang * w->sleep_ang;
  for (int i = 0; i < w->nbodies; i++) {
    k64_b3body_t *b = &B[i];
    if (!b->active || b->inv_m == 0.f || b->asleep) continue;
    b->uf = (u16)i;
    b->isl_t = 1e30f;
    if (k64_vec3_dot(b->v, b->v) < lin2 && k64_vec3_dot(b->w, b->w) < ang2) b->sleep_t += dt;
    else b->sleep_t = 0.f;
  }
  for (int i = 0; i < w->ncontacts; i++) {
    const k64_b3contact_t *c = &w->contacts[i];
    if (c->a == K64_B3_STATIC || B[c->a].inv_m == 0.f || B[c->b].inv_m == 0.f) continue;
    if (B[c->a].asleep || B[c->b].asleep) continue;
    u16 ra = uf_find(B, c->a), rb = uf_find(B, c->b);
    if (ra != rb) B[ra].uf = rb;
  }
  for (int i = 0; i < w->nbodies; i++) {
    k64_b3body_t *b = &B[i];
    if (!b->active || b->inv_m == 0.f || b->asleep) continue;
    k64_b3body_t *r = &B[uf_find(B, (u16)i)];
    if (b->sleep_t < r->isl_t) r->isl_t = b->sleep_t;
  }
  for (int i = 0; i < w->nbodies; i++) {
    k64_b3body_t *b = &B[i];
    if (!b->active || b->inv_m == 0.f || b->asleep) continue;
    if (B[uf_find(B, (u16)i)].isl_t >= w->sleep_time) {
      b->asleep = 1;
      b->v = V3(0.f, 0.f, 0.f);
      b->w = V3(0.f, 0.f, 0.f);
    }
  }
}

// Continuous collision: awake ccd bodies sweep their core sphere along this step's displacement; the body stops at the
// first hit (centre at the contact), the normal contact of the narrowphase then takes the velocity out.
static void ccd_sweep(k64_b3world_t *w, float dt) {
  for (int i = 0; i < w->nbodies; i++) {
    k64_b3body_t *b = &w->bodies[i];
    if (!b->active || !b->ccd || b->inv_m == 0.f || b->asleep) continue;
    k64_vec3_t v = V3(b->v.x + w->g.x * dt, b->v.y + w->g.y * dt, b->v.z + w->g.z * dt);
    float r = b->shape == K64_B3_BOX ? (b->half.x < b->half.y ? (b->half.x < b->half.z ? b->half.x : b->half.z) : (b->half.y < b->half.z ? b->half.y : b->half.z))
                                      : b->radius;
    float len2 = (v.x * v.x + v.y * v.y + v.z * v.z) * dt * dt;
    if (len2 < r * r * 0.25f) continue;      // moves less than half its core radius: discrete contacts see it
    k64_vec3_t to = V3(b->p.x + v.x * dt, b->p.y + v.y * dt, b->p.z + v.z * dt);
    k64_col_hit_t h;
    if (!k64_colmesh_sweep_sphere(w->mesh, b->p, to, r, &h)) continue;
    float t = h.t > 0.f ? h.t : 0.f;
    b->p = V3(b->p.x + (to.x - b->p.x) * t, b->p.y + (to.y - b->p.y) * t, b->p.z + (to.z - b->p.z) * t);
    k64_b3_refresh(b, w->margin);
    b->quiet = 0;
  }
}

// ---- step -------------------------------------------------------------------------------------------
void k64_b3_step(k64_b3world_t *w, float dt) {
  k64_b3body_t *B = w->bodies;
  w->dt = dt;
  k64_b3contact_t *t = w->prev;        // last step's contacts become `prev`
  w->prev = w->contacts;
  w->nprev = w->ncontacts;
  w->contacts = t;
  w->ncontacts = 0;
  kin_wake(w);
  int nawake = 0;
  for (int i = 0; i < w->nbodies; i++) nawake += B[i].active && B[i].inv_m > 0.f && !B[i].asleep;
  if (!nawake) {                      // every dynamic body asleep: no contacts (sleeping pairs are skipped), nothing moves
    for (int i = 0; i < w->nbodies; i++) B[i].f = B[i].tq = V3(0.f, 0.f, 0.f);
    return;
  }
  if (w->mesh) ccd_sweep(w, dt);
  broadphase(w);
  if (w->mesh)
    for (int i = 0; i < w->nbodies; i++) {
      const k64_b3body_t *b = &B[i];
      if (b->active && b->inv_m > 0.f && !b->asleep) k64_b3_mesh_contacts(w, (u16)i);
    }

  float damp_l = 1.f / (1.f + dt * w->lin_damp), damp_a = 1.f / (1.f + dt * w->ang_damp);
  float vmax2 = w->max_speed * w->max_speed, wmax2 = w->max_ang * w->max_ang;
  for (int i = 0; i < w->nbodies; i++) {
    k64_b3body_t *b = &B[i];
    if (!b->active || b->inv_m == 0.f) continue;
    if (!b->asleep) {
      b->v.x = (b->v.x + (w->g.x + b->f.x * b->inv_m) * dt) * damp_l;
      b->v.y = (b->v.y + (w->g.y + b->f.y * b->inv_m) * dt) * damp_l;
      b->v.z = (b->v.z + (w->g.z + b->f.z * b->inv_m) * dt) * damp_l;
      k64_vec3_t dw = iw_mul(b->iw, b->tq);
      b->w.x = (b->w.x + dw.x * dt) * damp_a;
      b->w.y = (b->w.y + dw.y * dt) * damp_a;
      b->w.z = (b->w.z + dw.z * dt) * damp_a;
      float v2 = k64_vec3_dot(b->v, b->v), w2 = k64_vec3_dot(b->w, b->w);
      if (v2 > vmax2) b->v = k64_vec3_scale(b->v, w->max_speed * k64_rsqrtf(v2));
      if (w2 > wmax2) b->w = k64_vec3_scale(b->w, w->max_ang * k64_rsqrtf(w2));
    }
    b->f = V3(0.f, 0.f, 0.f);
    b->tq = V3(0.f, 0.f, 0.f);
  }

  float inv_dt = 1.f / dt;
  for (int i = 0; i < w->ncontacts; i++) prestep(w, &w->contacts[i], inv_dt);
  for (int it = 0; it < w->iterations; it++)
    for (int i = 0; i < w->ncontacts; i++) solve(w, &w->contacts[i]);

  for (int i = 0; i < w->nbodies; i++) {
    k64_b3body_t *b = &B[i];
    if (!b->active || b->inv_m == 0.f || b->asleep) continue;
    b->p = madd3(b->p, b->v, dt);
    k64_quat_t q = b->q;
    float hx = b->w.x * dt * 0.5f, hy = b->w.y * dt * 0.5f, hz = b->w.z * dt * 0.5f;
    k64_quat_t n = { q.x + hx * q.w + hy * q.z - hz * q.y, q.y + hy * q.w + hz * q.x - hx * q.z,
                     q.z + hz * q.w + hx * q.y - hy * q.x, q.w - hx * q.x - hy * q.y - hz * q.z };
    float s = k64_rsqrtf(n.x * n.x + n.y * n.y + n.z * n.z + n.w * n.w);
    b->q = (k64_quat_t){ n.x * s, n.y * s, n.z * s, n.w * s };
    k64_b3_refresh(b, w->margin);
    // quiet: still near the pose its contacts were last built at, so next step reuses them (k64_b3_pair /
    // k64_b3_mesh_contacts); otherwise that pose becomes the new reference and they are rebuilt
    k64_vec3_t dp = k64_vec3_sub(b->p, b->p_ref);
    float qd = b->q.x * b->q_ref.x + b->q.y * b->q_ref.y + b->q.z * b->q_ref.z + b->q.w * b->q_ref.w;
    if (k64_vec3_dot(dp, dp) < QUIET_D * QUIET_D && qd * qd > QUIET_Q * k64_b3_qq(b)) {
      b->quiet = 1;
    } else {
      b->quiet = 0;
      b->p_ref = b->p;
      b->q_ref = b->q;
    }
  }
  sleep_islands(w, dt);
  if (w->on_contact)
    for (int i = 0; i < w->ncontacts; i++) w->on_contact(w, &w->contacts[i], w->on_contact_ctx);
}
