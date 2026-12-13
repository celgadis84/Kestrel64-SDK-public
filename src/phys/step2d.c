// kestrel64-sdk — 2D rigid bodies: one world step (see k64/phys/body2d.h).
//
// Order: sort and sweep + narrowphase on the current poses -> contacts (matched to last step's
// for warm starting) -> integrate velocities -> solve (accumulated impulses) -> integrate poses
// -> sleeping islands -> callbacks. Normals point from body a to body b, a < b.
#include <k64/phys/body2d.h>
#include "body2d_int.h"

#define NOHASH 0xFFFFu
#define MAX_BIAS 3.f                   // cap of the position correction speed, m/s

static float dot2(float ax, float ay, float bx, float by) { return ax * bx + ay * by; }

// ---- narrowphase ----------------------------------------------------------------------------------
static void set_point(k64_b2contact_t *m, int k, float x, float y, float depth, u16 id) {
  k64_b2cpt_t *p = &m->p[k];
  p->x = x;
  p->y = y;
  p->depth = depth;
  p->id = id;
  p->jn = p->jt = 0.f;
}

static int circle_circle(const k64_b2body_t *a, const k64_b2body_t *b, k64_b2contact_t *m) {
  float dx = b->x - a->x, dy = b->y - a->y;
  float rr = a->radius + b->radius;
  float d2 = dx * dx + dy * dy;
  if (d2 >= rr * rr) return 0;
  float d = k64_sqrtf(d2), nx = 0.f, ny = 1.f;
  if (d > 1e-6f) {
    nx = dx / d;
    ny = dy / d;
  }
  float depth = rr - d;
  m->nx = nx;
  m->ny = ny;
  float t = a->radius - depth * 0.5f;
  set_point(m, 0, a->x + nx * t, a->y + ny * t, depth, 0);
  return 1;
}

// Polygon p against circle c: normal from the polygon to the circle.
static int poly_circle(const k64_b2body_t *p, const k64_b2body_t *c, k64_b2contact_t *m) {
  float r = c->radius, sep = -1e30f;
  int fi = 0;
  for (int i = 0; i < p->n; i++) {
    float s = dot2(p->wn[i].x, p->wn[i].y, c->x - p->wv[i].x, c->y - p->wv[i].y);
    if (s > sep) {
      sep = s;
      fi = i;
    }
  }
  if (sep > r) return 0;
  const k64_b2v_t *v1 = &p->wv[fi], *v2 = &p->wv[fi + 1 < p->n ? fi + 1 : 0];
  float nx = p->wn[fi].x, ny = p->wn[fi].y, depth = r - sep;
  if (sep > 0.f) {                     // centre outside: maybe in a vertex region
    float ex = v2->x - v1->x, ey = v2->y - v1->y;
    float u1 = dot2(c->x - v1->x, c->y - v1->y, ex, ey);
    float u2 = dot2(c->x - v2->x, c->y - v2->y, -ex, -ey);
    if (u1 <= 0.f || u2 <= 0.f) {
      const k64_b2v_t *v = u1 <= 0.f ? v1 : v2;
      float dx = c->x - v->x, dy = c->y - v->y;
      float d2 = dx * dx + dy * dy;
      if (d2 > r * r) return 0;
      float d = k64_sqrtf(d2);
      if (d > 1e-6f) {
        nx = dx / d;
        ny = dy / d;
      }
      depth = r - d;
    }
  }
  m->nx = nx;
  m->ny = ny;
  float t = r - depth * 0.5f;
  set_point(m, 0, c->x - nx * t, c->y - ny * t, depth, 0);
  return 1;
}

// Largest over the faces of a of (the smallest distance of b's vertices in front of the face).
static float find_sep(const k64_b2body_t *a, const k64_b2body_t *b, int *face) {
  float best = -1e30f;
  for (int i = 0; i < a->n; i++) {
    float nx = a->wn[i].x, ny = a->wn[i].y, vx = a->wv[i].x, vy = a->wv[i].y;
    float s = 1e30f;
    for (int j = 0; j < b->n; j++) {
      float d = nx * (b->wv[j].x - vx) + ny * (b->wv[j].y - vy);
      if (d < s) s = d;
    }
    if (s > best) {
      best = s;
      *face = i;
      if (s > 0.f) return s;           // separating axis found
    }
  }
  return best;
}

static int poly_poly(const k64_b2body_t *a, const k64_b2body_t *b, k64_b2contact_t *m) {
  int ia = 0, ib = 0;
  float sa = find_sep(a, b, &ia);
  if (sa > 0.f) return 0;
  float sb = find_sep(b, a, &ib);
  if (sb > 0.f) return 0;
  int flip = sb > sa + 0.001f;         // favour a as the reference: stable features
  const k64_b2body_t *R = flip ? b : a, *I = flip ? a : b;
  int ri = flip ? ib : ia;
  float nx = R->wn[ri].x, ny = R->wn[ri].y;
  const k64_b2v_t *r1 = &R->wv[ri], *r2 = &R->wv[ri + 1 < R->n ? ri + 1 : 0];
  // incident edge: the face of I most against the reference normal
  int ii = 0;
  float md = 1e30f;
  for (int k = 0; k < I->n; k++) {
    float d = dot2(I->wn[k].x, I->wn[k].y, nx, ny);
    if (d < md) {
      md = d;
      ii = k;
    }
  }
  float px[2] = { I->wv[ii].x, I->wv[ii + 1 < I->n ? ii + 1 : 0].x };
  float py[2] = { I->wv[ii].y, I->wv[ii + 1 < I->n ? ii + 1 : 0].y };
  // clip against the two side planes of the reference edge
  float tx = -ny, ty = nx;
  for (int side = 0; side < 2; side++) {
    float sx = side ? -tx : tx, sy = side ? -ty : ty;
    const k64_b2v_t *q = side ? r2 : r1;
    float d0 = dot2(sx, sy, px[0] - q->x, py[0] - q->y);
    float d1 = dot2(sx, sy, px[1] - q->x, py[1] - q->y);
    if (d0 < 0.f && d1 < 0.f) return 0;
    if (d0 < 0.f) {
      float f = d0 / (d0 - d1);
      px[0] += (px[1] - px[0]) * f;
      py[0] += (py[1] - py[0]) * f;
    } else if (d1 < 0.f) {
      float f = d0 / (d0 - d1);
      px[1] = px[0] + (px[1] - px[0]) * f;
      py[1] = py[0] + (py[1] - py[0]) * f;
    }
  }
  int n = 0;
  for (int k = 0; k < 2; k++) {
    float sep = dot2(nx, ny, px[k] - r1->x, py[k] - r1->y);
    if (sep > 0.f) continue;
    set_point(m, n++, px[k] - nx * sep * 0.5f, py[k] - ny * sep * 0.5f, -sep,
              (u16)((flip << 9) | (ri << 6) | (ii << 3) | k));
  }
  m->nx = flip ? -nx : nx;
  m->ny = flip ? -ny : ny;
  return n;
}

static int collide(const k64_b2body_t *a, const k64_b2body_t *b, k64_b2contact_t *m) {
  if (a->shape == K64_B2_CIRCLE) {
    if (b->shape == K64_B2_CIRCLE) return circle_circle(a, b, m);
    int n = poly_circle(b, a, m);
    m->nx = -m->nx;
    m->ny = -m->ny;
    return n;
  }
  return b->shape == K64_B2_CIRCLE ? poly_circle(a, b, m) : poly_poly(a, b, m);
}

// ---- contact bookkeeping --------------------------------------------------------------------------
static u32 pair_hash(u32 a, u32 b) { return (a * 131u + b * 7u) & 255u; }

static void hash_prev(k64_b2world_t *w) {
  for (int i = 0; i < 256; i++) w->hash[i] = NOHASH;
  int n = w->nprev > 200 ? 200 : w->nprev;
  for (int i = 0; i < n; i++) {
    u32 h = pair_hash(w->prev[i].a, w->prev[i].b);
    while (w->hash[h] != NOHASH) h = (h + 1) & 255u;
    w->hash[h] = (u16)i;
  }
}

// Copies the accumulated impulses of last step's manifold of the same pair, point by feature id.
static void warm_match(const k64_b2world_t *w, k64_b2contact_t *m) {
  u32 h = pair_hash(m->a, m->b);
  m->is_new = 1;
  while (w->hash[h] != NOHASH) {
    const k64_b2contact_t *o = &w->prev[w->hash[h]];
    if (o->a == m->a && o->b == m->b) {
      m->is_new = 0;
      for (int i = 0; i < m->n; i++)
        for (int j = 0; j < o->n; j++)
          if (o->p[j].id == m->p[i].id) {
            m->p[i].jn = o->p[j].jn;
            m->p[i].jt = o->p[j].jt;
          }
      return;
    }
    h = (h + 1) & 255u;
  }
}

static void broadphase(k64_b2world_t *w) {
  k64_b2body_t *B = w->bodies;
  u16 *sw = w->sweep;
  int n = w->nsweep;
  for (int i = 1; i < n; i++) {        // insertion sort by minx (near sorted from step to step)
    u16 key = sw[i];
    float kx = B[key].minx;
    int j = i - 1;
    while (j >= 0 && B[sw[j]].minx > kx) {
      sw[j + 1] = sw[j];
      j--;
    }
    sw[j + 1] = key;
  }
  hash_prev(w);
  for (int i = 0; i < n; i++) {
    u16 ia = sw[i];
    const k64_b2body_t *a = &B[ia];
    bool dorm_a = a->inv_m == 0.f || a->asleep;
    for (int j = i + 1; j < n; j++) {
      u16 ib = sw[j];
      const k64_b2body_t *b = &B[ib];
      if (b->minx > a->maxx) break;
      if (b->miny > a->maxy || b->maxy < a->miny) continue;
      if (!(a->layers & b->layers)) continue;
      if (dorm_a && (b->inv_m == 0.f || b->asleep)) continue;
      if (w->ncontacts >= w->max_contacts) return;
      k64_b2contact_t *m = &w->contacts[w->ncontacts];
      u16 lo = ia < ib ? ia : ib, hi = ia < ib ? ib : ia;
      int cnt = collide(&B[lo], &B[hi], m);
      if (!cnt) continue;
      m->a = lo;
      m->b = hi;
      m->n = (u8)cnt;
      m->friction = k64_sqrtf(B[lo].friction * B[hi].friction);
      m->restitution = B[lo].restitution > B[hi].restitution ? B[lo].restitution : B[hi].restitution;
      warm_match(w, m);
      w->ncontacts++;
      if (B[lo].asleep && B[lo].inv_m > 0.f) k64_b2_wake(w, lo);
      if (B[hi].asleep && B[hi].inv_m > 0.f) k64_b2_wake(w, hi);
    }
  }
}

// ---- solver ---------------------------------------------------------------------------------------
static void apply(k64_b2body_t *a, k64_b2body_t *b, const k64_b2cpt_t *p, float jx, float jy) {
  a->vx -= jx * a->inv_m;
  a->vy -= jy * a->inv_m;
  a->w -= a->inv_i * (p->rax * jy - p->ray * jx);
  b->vx += jx * b->inv_m;
  b->vy += jy * b->inv_m;
  b->w += b->inv_i * (p->rbx * jy - p->rby * jx);
}

static void prestep(k64_b2world_t *w, k64_b2contact_t *c, float inv_dt) {
  k64_b2body_t *a = &w->bodies[c->a], *b = &w->bodies[c->b];
  float tx = c->ny, ty = -c->nx;
  for (int i = 0; i < c->n; i++) {
    k64_b2cpt_t *p = &c->p[i];
    p->rax = p->x - a->x;
    p->ray = p->y - a->y;
    p->rbx = p->x - b->x;
    p->rby = p->y - b->y;
    float rna = p->rax * c->ny - p->ray * c->nx, rnb = p->rbx * c->ny - p->rby * c->nx;   // r x n
    float rta = p->rax * ty - p->ray * tx, rtb = p->rbx * ty - p->rby * tx;               // r x t
    float kn = a->inv_m + b->inv_m + a->inv_i * rna * rna + b->inv_i * rnb * rnb;
    float kt = a->inv_m + b->inv_m + a->inv_i * rta * rta + b->inv_i * rtb * rtb;
    p->mn = kn > 0.f ? 1.f / kn : 0.f;
    p->mt = kt > 0.f ? 1.f / kt : 0.f;
    float vx = b->vx - b->w * p->rby - a->vx + a->w * p->ray;
    float vy = b->vy + b->w * p->rbx - a->vy - a->w * p->rax;
    float vn = vx * c->nx + vy * c->ny;
    float over = p->depth - w->slop;
    float bias = over > 0.f ? w->baumgarte * inv_dt * over : 0.f;
    if (bias > MAX_BIAS) bias = MAX_BIAS;
    float bounce = vn < -w->rest_threshold ? -c->restitution * vn : 0.f;
    p->bias = bias > bounce ? bias : bounce;       // wanted normal speed after the solve
    apply(a, b, p, p->jn * c->nx + p->jt * tx, p->jn * c->ny + p->jt * ty);   // warm start
  }
}

static void solve(k64_b2world_t *w, k64_b2contact_t *c) {
  k64_b2body_t *a = &w->bodies[c->a], *b = &w->bodies[c->b];
  float nx = c->nx, ny = c->ny, tx = ny, ty = -nx;
  for (int i = 0; i < c->n; i++) {     // friction, clamped by the normal impulse of the last pass
    k64_b2cpt_t *p = &c->p[i];
    float vx = b->vx - b->w * p->rby - a->vx + a->w * p->ray;
    float vy = b->vy + b->w * p->rbx - a->vy - a->w * p->rax;
    float dj = -(vx * tx + vy * ty) * p->mt;
    float lim = c->friction * p->jn;
    float nj = p->jt + dj;
    nj = nj < -lim ? -lim : nj > lim ? lim : nj;
    dj = nj - p->jt;
    p->jt = nj;
    apply(a, b, p, dj * tx, dj * ty);
  }
  for (int i = 0; i < c->n; i++) {
    k64_b2cpt_t *p = &c->p[i];
    float vx = b->vx - b->w * p->rby - a->vx + a->w * p->ray;
    float vy = b->vy + b->w * p->rbx - a->vy - a->w * p->rax;
    float dj = (p->bias - (vx * nx + vy * ny)) * p->mn;
    float nj = p->jn + dj;
    if (nj < 0.f) nj = 0.f;
    dj = nj - p->jn;
    p->jn = nj;
    apply(a, b, p, dj * nx, dj * ny);
  }
}

// ---- sleeping -------------------------------------------------------------------------------------
static u16 uf_find(k64_b2body_t *B, u16 i) {
  while (B[i].uf != i) {
    B[i].uf = B[B[i].uf].uf;
    i = B[i].uf;
  }
  return i;
}

static void sleep_islands(k64_b2world_t *w, float dt) {
  k64_b2body_t *B = w->bodies;
  float lin2 = w->sleep_lin * w->sleep_lin, ang2 = w->sleep_ang * w->sleep_ang;
  for (int i = 0; i < w->nbodies; i++) {
    k64_b2body_t *b = &B[i];
    if (!b->active || b->inv_m == 0.f || b->asleep) continue;
    b->uf = (u16)i;
    b->isl_t = 1e30f;
    if (b->vx * b->vx + b->vy * b->vy < lin2 && b->w * b->w < ang2) b->sleep_t += dt;
    else b->sleep_t = 0.f;
  }
  for (int i = 0; i < w->ncontacts; i++) {
    const k64_b2contact_t *c = &w->contacts[i];
    if (B[c->a].inv_m == 0.f || B[c->b].inv_m == 0.f) continue;
    u16 ra = uf_find(B, c->a), rb = uf_find(B, c->b);
    if (ra != rb) B[ra].uf = rb;
  }
  for (int i = 0; i < w->nbodies; i++) {
    k64_b2body_t *b = &B[i];
    if (!b->active || b->inv_m == 0.f || b->asleep) continue;
    k64_b2body_t *r = &B[uf_find(B, (u16)i)];
    if (b->sleep_t < r->isl_t) r->isl_t = b->sleep_t;
  }
  for (int i = 0; i < w->nbodies; i++) {
    k64_b2body_t *b = &B[i];
    if (!b->active || b->inv_m == 0.f || b->asleep) continue;
    if (B[uf_find(B, (u16)i)].isl_t >= w->sleep_time) {
      b->asleep = 1;
      b->vx = b->vy = b->w = 0.f;
    }
  }
}

// ---- step -----------------------------------------------------------------------------------------
void k64_b2_step(k64_b2world_t *w, float dt) {
  k64_b2body_t *B = w->bodies;
  k64_b2contact_t *t = w->prev;        // last step's contacts become `prev`
  w->prev = w->contacts;
  w->nprev = w->ncontacts;
  w->contacts = t;
  w->ncontacts = 0;
  broadphase(w);

  float damp_l = 1.f / (1.f + dt * w->lin_damp), damp_a = 1.f / (1.f + dt * w->ang_damp);
  float vmax2 = w->max_speed * w->max_speed;
  for (int i = 0; i < w->nbodies; i++) {
    k64_b2body_t *b = &B[i];
    if (!b->active || b->inv_m == 0.f) continue;
    if (!b->asleep) {
      b->vx = (b->vx + (w->gx + b->fx * b->inv_m) * dt) * damp_l;
      b->vy = (b->vy + (w->gy + b->fy * b->inv_m) * dt) * damp_l;
      b->w *= damp_a;
      float v2 = b->vx * b->vx + b->vy * b->vy;
      if (v2 > vmax2) {
        float s = w->max_speed * k64_rsqrtf(v2);
        b->vx *= s;
        b->vy *= s;
      }
    }
    b->fx = b->fy = 0.f;
  }

  float inv_dt = 1.f / dt;
  for (int i = 0; i < w->ncontacts; i++) prestep(w, &w->contacts[i], inv_dt);
  for (int it = 0; it < w->iterations; it++)
    for (int i = 0; i < w->ncontacts; i++) solve(w, &w->contacts[i]);

  for (int i = 0; i < w->nbodies; i++) {
    k64_b2body_t *b = &B[i];
    if (!b->active || b->inv_m == 0.f || b->asleep) continue;
    b->x += b->vx * dt;
    b->y += b->vy * dt;
    b->angle += b->w * dt;
    k64_b2_refresh(b);
  }
  sleep_islands(w, dt);
  if (w->on_contact)
    for (int i = 0; i < w->ncontacts; i++) w->on_contact(w, &w->contacts[i], w->on_contact_ctx);
}
