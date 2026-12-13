// kestrel64-sdk — 2D rigid bodies: world, bodies, queries (see k64/phys/body2d.h). The step
// itself (broadphase, narrowphase, solver, sleeping) is in step2d.c.
#include <k64/phys/body2d.h>
#include "body2d_int.h"

// Recomputes the cached rotation, world vertices / normals and the AABB from the pose.
void k64_b2_refresh(k64_b2body_t *b) {
  float s, c;
  k64_sincosf(b->angle, &s, &c);
  b->cs = c;
  b->sn = s;
  if (b->shape == K64_B2_CIRCLE) {
    b->minx = b->x - b->radius;
    b->maxx = b->x + b->radius;
    b->miny = b->y - b->radius;
    b->maxy = b->y + b->radius;
    return;
  }
  float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
  for (int i = 0; i < b->n; i++) {
    float px = b->x + c * b->lv[i].x - s * b->lv[i].y;
    float py = b->y + s * b->lv[i].x + c * b->lv[i].y;
    b->wv[i].x = px;
    b->wv[i].y = py;
    b->wn[i].x = c * b->ln[i].x - s * b->ln[i].y;
    b->wn[i].y = s * b->ln[i].x + c * b->ln[i].y;
    if (px < x0) x0 = px;
    if (px > x1) x1 = px;
    if (py < y0) y0 = py;
    if (py > y1) y1 = py;
  }
  b->minx = x0;
  b->maxx = x1;
  b->miny = y0;
  b->maxy = y1;
}

void k64_b2_init(k64_b2world_t *w, k64_b2body_t *bodies, u16 max_bodies, u16 *sweep, k64_b2contact_t *contacts,
                 u16 max_contacts) {
  __builtin_memset(w, 0, sizeof *w);
  w->gx = 0.f;
  w->gy = -9.81f;
  w->max_speed = 40.f;
  w->baumgarte = 0.2f;
  w->slop = 0.005f;
  w->rest_threshold = 1.f;
  w->sleep_lin = 0.1f;
  w->sleep_ang = 0.1f;
  w->sleep_time = 0.5f;
  w->iterations = 8;
  w->bodies = bodies;
  w->max_bodies = max_bodies;
  w->sweep = sweep;
  w->contacts = contacts;
  w->prev = contacts + max_contacts;
  w->max_contacts = max_contacts;
  for (u16 i = 0; i < max_bodies; i++) bodies[i].active = 0;
}

void k64_b2_clear(k64_b2world_t *w) {
  for (u16 i = 0; i < w->max_bodies; i++) w->bodies[i].active = 0;
  w->nbodies = w->nsweep = w->ncontacts = w->nprev = 0;
}

// A zeroed body in a free slot (index in *idx), or NULL when the world is full.
static k64_b2body_t *alloc_body(k64_b2world_t *w, int *idx) {
  int i;
  for (i = 0; i < w->nbodies; i++)
    if (!w->bodies[i].active) break;
  if (i == w->nbodies) {
    if (w->nbodies >= w->max_bodies) return NULL;
    w->nbodies++;
  }
  k64_b2body_t *b = &w->bodies[i];
  __builtin_memset(b, 0, sizeof *b);
  b->active = 1;
  b->friction = 0.5f;
  b->layers = 0xFFFF;
  w->sweep[w->nsweep++] = (u16)i;
  *idx = i;
  return b;
}

int k64_b2_add_circle(k64_b2world_t *w, float x, float y, float radius, float density) {
  int idx;
  k64_b2body_t *b = alloc_body(w, &idx);
  if (!b) return -1;
  b->shape = K64_B2_CIRCLE;
  b->x = x;
  b->y = y;
  b->radius = radius;
  if (density > 0.f) {
    float m = density * K64_PI * radius * radius;
    b->inv_m = 1.f / m;
    b->inv_i = 1.f / (0.5f * m * radius * radius);
  }
  k64_b2_refresh(b);
  return idx;
}

int k64_b2_add_poly(k64_b2world_t *w, float x, float y, float angle, const k64_b2v_t *v, int n, float density) {
  if (n < 3 || n > K64_B2_MAX_VERTS) return -1;
  k64_b2v_t p[K64_B2_MAX_VERTS];
  // signed area (twice): negative = clockwise, then reverse
  float a2 = 0.f;
  for (int i = 0; i < n; i++) {
    const k64_b2v_t *q = &v[(i + 1) % n];
    a2 += v[i].x * q->y - q->x * v[i].y;
  }
  for (int i = 0; i < n; i++) p[i] = a2 < 0.f ? v[n - 1 - i] : v[i];
  // area, centroid and inertia by a triangle fan from vertex 0
  float area = 0.f, cx = 0.f, cy = 0.f, inertia = 0.f;
  for (int i = 1; i < n - 1; i++) {
    float e1x = p[i].x - p[0].x, e1y = p[i].y - p[0].y;
    float e2x = p[i + 1].x - p[0].x, e2y = p[i + 1].y - p[0].y;
    float d = e1x * e2y - e1y * e2x;
    float tri = 0.5f * d;
    area += tri;
    cx += tri * (e1x + e2x) * (1.f / 3.f);
    cy += tri * (e1y + e2y) * (1.f / 3.f);
    float ix = e1x * e1x + e2x * e1x + e2x * e2x;
    float iy = e1y * e1y + e2y * e1y + e2y * e2y;
    inertia += (0.25f / 3.f) * d * (ix + iy);
  }
  if (area <= 1e-9f) return -1;
  cx /= area;
  cy /= area;
  int idx;
  k64_b2body_t *b = alloc_body(w, &idx);
  if (!b) return -1;
  b->shape = K64_B2_POLY;
  b->n = (u8)n;
  float ox = p[0].x + cx, oy = p[0].y + cy;            // centroid, relative to the given origin
  for (int i = 0; i < n; i++) {
    b->lv[i].x = p[i].x - ox;
    b->lv[i].y = p[i].y - oy;
  }
  for (int i = 0; i < n; i++) {
    const k64_b2v_t *q = &b->lv[(i + 1) % n];
    float ex = q->x - b->lv[i].x, ey = q->y - b->lv[i].y;
    float l = k64_sqrtf(ex * ex + ey * ey);
    float il = l > 1e-9f ? 1.f / l : 0.f;
    b->ln[i].x = ey * il;
    b->ln[i].y = -ex * il;
  }
  float s, c;
  k64_sincosf(angle, &s, &c);
  b->x = x + c * ox - s * oy;
  b->y = y + s * ox + c * oy;
  b->angle = angle;
  if (density > 0.f) {
    float m = density * area;
    float i_c = density * inertia - m * (cx * cx + cy * cy);   // about the centroid
    b->inv_m = 1.f / m;
    b->inv_i = i_c > 1e-9f ? 1.f / i_c : 0.f;
  }
  k64_b2_refresh(b);
  return idx;
}

int k64_b2_add_box(k64_b2world_t *w, float x, float y, float hw, float hh, float angle, float density) {
  k64_b2v_t v[4] = { { -hw, -hh }, { hw, -hh }, { hw, hh }, { -hw, hh } };
  return k64_b2_add_poly(w, x, y, angle, v, 4, density);
}

int k64_b2_add_segment(k64_b2world_t *w, float x0, float y0, float x1, float y1, float thickness) {
  float dx = x1 - x0, dy = y1 - y0;
  float l = k64_sqrtf(dx * dx + dy * dy);
  if (l < 1e-6f) return -1;
  float hx = -dy / l * thickness * 0.5f, hy = dx / l * thickness * 0.5f;
  k64_b2v_t v[4] = { { x0 - hx, y0 - hy }, { x1 - hx, y1 - hy }, { x1 + hx, y1 + hy }, { x0 + hx, y0 + hy } };
  return k64_b2_add_poly(w, 0.f, 0.f, 0.f, v, 4, 0.f);
}

void k64_b2_wake(k64_b2world_t *w, int body) {
  k64_b2body_t *b = &w->bodies[body];
  b->asleep = 0;
  b->sleep_t = 0.f;
}

void k64_b2_remove(k64_b2world_t *w, int body) {
  w->bodies[body].active = 0;
  for (int i = 0; i < w->nsweep; i++)
    if (w->sweep[i] == body) {
      for (int j = i; j < w->nsweep - 1; j++) w->sweep[j] = w->sweep[j + 1];
      w->nsweep--;
      break;
    }
  for (int i = 0; i < w->nbodies; i++) k64_b2_wake(w, i);
  w->ncontacts = 0;                    // indices may point at the removed body
  w->nprev = 0;
}

void k64_b2_set_pose(k64_b2world_t *w, int body, float x, float y, float angle) {
  k64_b2body_t *b = &w->bodies[body];
  b->x = x;
  b->y = y;
  b->angle = angle;
  k64_b2_refresh(b);
  k64_b2_wake(w, body);
}

void k64_b2_apply_force(k64_b2world_t *w, int body, float fx, float fy) {
  k64_b2body_t *b = &w->bodies[body];
  b->fx += fx;
  b->fy += fy;
  k64_b2_wake(w, body);
}

void k64_b2_apply_impulse(k64_b2world_t *w, int body, float jx, float jy, float px, float py) {
  k64_b2body_t *b = &w->bodies[body];
  b->vx += jx * b->inv_m;
  b->vy += jy * b->inv_m;
  b->w += b->inv_i * ((px - b->x) * jy - (py - b->y) * jx);
  k64_b2_wake(w, body);
}

// ---- queries ---------------------------------------------------------------------------------------
bool k64_b2_raycast(const k64_b2world_t *w, float x0, float y0, float x1, float y1, k64_b2hit_t *hit) {
  float dx = x1 - x0, dy = y1 - y0;
  float best = 2.f;
  int bi = -1;
  float bnx = 0.f, bny = 0.f;
  for (int i = 0; i < w->nbodies; i++) {
    const k64_b2body_t *b = &w->bodies[i];
    if (!b->active) continue;
    if (b->shape == K64_B2_CIRCLE) {
      float fx = x0 - b->x, fy = y0 - b->y;
      float a = dx * dx + dy * dy;
      float bb = fx * dx + fy * dy;                       // half of the usual b
      float cc = fx * fx + fy * fy - b->radius * b->radius;
      if (a < 1e-12f || cc <= 0.f) continue;              // degenerate ray or starting inside
      float disc = bb * bb - a * cc;
      if (disc < 0.f) continue;
      float t = (-bb - k64_sqrtf(disc)) / a;
      if (t < 0.f || t > 1.f || t >= best) continue;
      best = t;
      bi = i;
      bnx = (fx + dx * t) / b->radius;
      bny = (fy + dy * t) / b->radius;
    } else {
      float t0 = 0.f, t1 = 1.f;
      int face = -1;
      bool miss = false;
      for (int k = 0; k < b->n; k++) {
        float den = b->wn[k].x * dx + b->wn[k].y * dy;
        float num = b->wn[k].x * (b->wv[k].x - x0) + b->wn[k].y * (b->wv[k].y - y0);
        if (den > -1e-9f && den < 1e-9f) {
          if (num < 0.f) { miss = true; break; }
          continue;
        }
        float t = num / den;
        if (den < 0.f) {
          if (t > t0) { t0 = t; face = k; }
        } else if (t < t1) {
          t1 = t;
        }
        if (t0 > t1) { miss = true; break; }
      }
      if (miss || face < 0 || t0 >= best) continue;
      best = t0;
      bi = i;
      bnx = b->wn[face].x;
      bny = b->wn[face].y;
    }
  }
  if (bi < 0) return false;
  if (hit) {
    hit->t = best;
    hit->x = x0 + dx * best;
    hit->y = y0 + dy * best;
    hit->nx = bnx;
    hit->ny = bny;
    hit->body = bi;
  }
  return true;
}

int k64_b2_query_point(const k64_b2world_t *w, float x, float y, u16 *out, int max) {
  int n = 0;
  for (int i = 0; i < w->nbodies && n < max; i++) {
    const k64_b2body_t *b = &w->bodies[i];
    if (!b->active || x < b->minx || x > b->maxx || y < b->miny || y > b->maxy) continue;
    bool in = true;
    if (b->shape == K64_B2_CIRCLE) {
      float dx = x - b->x, dy = y - b->y;
      in = dx * dx + dy * dy <= b->radius * b->radius;
    } else {
      for (int k = 0; k < b->n && in; k++)
        in = b->wn[k].x * (x - b->wv[k].x) + b->wn[k].y * (y - b->wv[k].y) <= 0.f;
    }
    if (in) out[n++] = (u16)i;
  }
  return n;
}

int k64_b2_query_aabb(const k64_b2world_t *w, float x0, float y0, float x1, float y1, u16 *out, int max) {
  int n = 0;
  for (int i = 0; i < w->nbodies && n < max; i++) {
    const k64_b2body_t *b = &w->bodies[i];
    if (b->active && b->minx <= x1 && b->maxx >= x0 && b->miny <= y1 && b->maxy >= y0) out[n++] = (u16)i;
  }
  return n;
}
