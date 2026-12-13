// kestrel64-sdk — 3D rigid bodies: creation, pose cache, forces, queries (see k64/phys/body3d.h).
#include <k64/phys/body3d.h>
#include "body3d_int.h"

#define V3(x, y, z) ((k64_vec3_t){ x, y, z })

void k64_b3_init(k64_b3world_t *w, k64_b3body_t *bodies, u16 max_bodies, u16 *sweep, k64_b3contact_t *contacts,
                 u16 max_contacts) {
  *w = (k64_b3world_t){ 0 };
  w->g = V3(0.f, -9.81f, 0.f);
  w->lin_damp = 0.02f;
  w->ang_damp = 0.2f;
  w->max_speed = 20.f;
  w->max_ang = 30.f;
  w->baumgarte = 0.2f;
  w->slop = 0.005f;
  w->margin = 0.02f;
  w->torsion = 0.03f;
  w->rest_threshold = 1.f;
  w->sleep_lin = 0.1f;
  w->sleep_ang = 0.15f;
  w->sleep_time = 0.5f;
  w->mesh_friction = 0.6f;
  w->mesh_restitution = 0.f;
  w->iterations = 8;
  w->bodies = bodies;
  w->max_bodies = max_bodies;
  w->sweep = sweep;
  if (max_contacts > 512) max_contacts = 512;
  w->contacts = contacts;
  w->prev = contacts + max_contacts;
  w->max_contacts = max_contacts;
  for (u16 i = 0; i < max_bodies; i++) bodies[i].active = 0;
  w->sbody = (k64_b3body_t){ 0 };
  w->sbody.q = k64_quat_identity();
  w->sbody.ax[0] = V3(1, 0, 0);
  w->sbody.ax[1] = V3(0, 1, 0);
  w->sbody.ax[2] = V3(0, 0, 1);
}

void k64_b3_clear(k64_b3world_t *w) {
  for (u16 i = 0; i < w->max_bodies; i++) w->bodies[i].active = 0;
  w->nbodies = w->nsweep = 0;
  w->ncontacts = w->nprev = 0;
}

// World axes, world inverse inertia and AABB from the pose.
void k64_b3_refresh(k64_b3body_t *b, float margin) {
  k64_quat_t q = b->q;
  float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
  float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
  float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
  b->ax[0] = V3(1.f - 2.f * (yy + zz), 2.f * (xy + wz), 2.f * (xz - wy));
  b->ax[1] = V3(2.f * (xy - wz), 1.f - 2.f * (xx + zz), 2.f * (yz + wx));
  b->ax[2] = V3(2.f * (xz + wy), 2.f * (yz - wx), 1.f - 2.f * (xx + yy));
  if (b->inv_m > 0.f) {
    const k64_vec3_t *a = b->ax;
    float i0 = b->inv_i.x, i1 = b->inv_i.y, i2 = b->inv_i.z;
    b->iw[0] = a[0].x * a[0].x * i0 + a[1].x * a[1].x * i1 + a[2].x * a[2].x * i2;
    b->iw[1] = a[0].x * a[0].y * i0 + a[1].x * a[1].y * i1 + a[2].x * a[2].y * i2;
    b->iw[2] = a[0].x * a[0].z * i0 + a[1].x * a[1].z * i1 + a[2].x * a[2].z * i2;
    b->iw[3] = a[0].y * a[0].y * i0 + a[1].y * a[1].y * i1 + a[2].y * a[2].y * i2;
    b->iw[4] = a[0].y * a[0].z * i0 + a[1].y * a[1].z * i1 + a[2].y * a[2].z * i2;
    b->iw[5] = a[0].z * a[0].z * i0 + a[1].z * a[1].z * i1 + a[2].z * a[2].z * i2;
  } else {
    for (int i = 0; i < 6; i++) b->iw[i] = 0.f;
  }
  k64_vec3_t e;
  if (b->shape == K64_B3_SPHERE) {
    e = V3(b->radius, b->radius, b->radius);
  } else if (b->shape == K64_B3_CAPSULE) {
    float h = b->half.y, r = b->radius;
    e = V3(k64_fabsf(b->ax[1].x) * h + r, k64_fabsf(b->ax[1].y) * h + r, k64_fabsf(b->ax[1].z) * h + r);
  } else {
    e.x = k64_fabsf(b->ax[0].x) * b->half.x + k64_fabsf(b->ax[1].x) * b->half.y + k64_fabsf(b->ax[2].x) * b->half.z;
    e.y = k64_fabsf(b->ax[0].y) * b->half.x + k64_fabsf(b->ax[1].y) * b->half.y + k64_fabsf(b->ax[2].y) * b->half.z;
    e.z = k64_fabsf(b->ax[0].z) * b->half.x + k64_fabsf(b->ax[1].z) * b->half.y + k64_fabsf(b->ax[2].z) * b->half.z;
  }
  e = V3(e.x + margin, e.y + margin, e.z + margin);
  b->box.lo = k64_vec3_sub(b->p, e);
  b->box.hi = k64_vec3_add(b->p, e);
}

static int add_slot(k64_b3world_t *w) {
  int i = -1;
  for (int k = 0; k < w->max_bodies; k++)
    if (!w->bodies[k].active) {
      i = k;
      break;
    }
  if (i < 0) return -1;
  if (i >= w->nbodies) w->nbodies = (u16)(i + 1);
  k64_b3body_t *b = &w->bodies[i];
  *b = (k64_b3body_t){ 0 };
  b->active = 1;
  b->q = k64_quat_identity();
  b->friction = 0.5f;
  b->restitution = 0.f;
  b->layers = 0xFFFF;
  w->sweep[w->nsweep++] = (u16)i;
  return i;
}

int k64_b3_add_sphere(k64_b3world_t *w, k64_vec3_t pos, float radius, float density) {
  int i = add_slot(w);
  if (i < 0) return -1;
  k64_b3body_t *b = &w->bodies[i];
  b->shape = K64_B3_SPHERE;
  b->p = pos;
  b->radius = radius;
  if (density > 0.f) {
    float m = density * (4.f / 3.f) * K64_PI * radius * radius * radius;
    float in = 0.4f * m * radius * radius;
    b->inv_m = 1.f / m;
    b->inv_i = V3(1.f / in, 1.f / in, 1.f / in);
  }
  k64_b3_refresh(b, w->margin);
  return i;
}

int k64_b3_add_capsule(k64_b3world_t *w, k64_vec3_t pos, float radius, float half_len, k64_quat_t q, float density) {
  int i = add_slot(w);
  if (i < 0) return -1;
  k64_b3body_t *b = &w->bodies[i];
  b->shape = K64_B3_CAPSULE;
  b->p = pos;
  b->q = k64_quat_normalize(q);
  b->radius = radius;
  b->half = V3(radius, half_len, radius);
  if (density > 0.f) {
    float m = density * (K64_PI * radius * radius * 2.f * half_len + (4.f / 3.f) * K64_PI * radius * radius * radius);
    float hh = 2.f * (half_len + radius);                 // inertia of a cylinder of the capsule's overall length
    float ix = m * (3.f * radius * radius + hh * hh) / 12.f, iy = 0.5f * m * radius * radius;
    b->inv_m = 1.f / m;
    b->inv_i = V3(1.f / ix, 1.f / iy, 1.f / ix);
  }
  k64_b3_refresh(b, w->margin);
  return i;
}

int k64_b3_add_box(k64_b3world_t *w, k64_vec3_t pos, k64_vec3_t half, k64_quat_t q, float density) {
  int i = add_slot(w);
  if (i < 0) return -1;
  k64_b3body_t *b = &w->bodies[i];
  b->shape = K64_B3_BOX;
  b->p = pos;
  b->q = k64_quat_normalize(q);
  b->half = half;
  if (density > 0.f) {
    float m = density * 8.f * half.x * half.y * half.z;
    b->inv_m = 1.f / m;
    b->inv_i = V3(3.f / (m * (half.y * half.y + half.z * half.z)), 3.f / (m * (half.x * half.x + half.z * half.z)),
                  3.f / (m * (half.x * half.x + half.y * half.y)));
  }
  k64_b3_refresh(b, w->margin);
  return i;
}

void k64_b3_wake(k64_b3world_t *w, int i) {
  k64_b3body_t *b = &w->bodies[i];
  b->asleep = 0;
  b->sleep_t = 0.f;
}

void k64_b3_remove(k64_b3world_t *w, int i) {
  w->bodies[i].active = 0;
  int n = 0;
  for (int k = 0; k < w->nsweep; k++)
    if (w->sweep[k] != i) w->sweep[n++] = w->sweep[k];
  w->nsweep = (u16)n;
  while (w->nbodies > 0 && !w->bodies[w->nbodies - 1].active) w->nbodies--;
  w->nprev = 0;                          // contact history indexes bodies
  for (int k = 0; k < w->nbodies; k++)
    if (w->bodies[k].active) k64_b3_wake(w, k);
}

void k64_b3_set_pose(k64_b3world_t *w, int i, k64_vec3_t pos, k64_quat_t q) {
  k64_b3body_t *b = &w->bodies[i];
  b->p = pos;
  b->q = k64_quat_normalize(q);
  k64_b3_refresh(b, w->margin);
  b->quiet = 0;                          // teleported: rebuild its contacts
  k64_b3_wake(w, i);
}

void k64_b3_apply_force(k64_b3world_t *w, int i, k64_vec3_t f) {
  k64_b3body_t *b = &w->bodies[i];
  b->f = k64_vec3_add(b->f, f);
  k64_b3_wake(w, i);
}

// out = M * x for the symmetric matrix xx xy xz yy yz zz.
static k64_vec3_t sym_mul(const float *m, k64_vec3_t x) {
  return V3(m[0] * x.x + m[1] * x.y + m[2] * x.z, m[1] * x.x + m[3] * x.y + m[4] * x.z, m[2] * x.x + m[4] * x.y + m[5] * x.z);
}

void k64_b3_apply_impulse(k64_b3world_t *w, int i, k64_vec3_t j, k64_vec3_t point) {
  k64_b3body_t *b = &w->bodies[i];
  if (b->inv_m == 0.f) return;
  b->v = k64_vec3_add(b->v, k64_vec3_scale(j, b->inv_m));
  b->w = k64_vec3_add(b->w, sym_mul(b->iw, k64_vec3_cross(k64_vec3_sub(point, b->p), j)));
  k64_b3_wake(w, i);
}

k64_vec3_t k64_b3_local_to_world(const k64_b3body_t *b, k64_vec3_t l) {
  return V3(b->p.x + b->ax[0].x * l.x + b->ax[1].x * l.y + b->ax[2].x * l.z,
            b->p.y + b->ax[0].y * l.x + b->ax[1].y * l.y + b->ax[2].y * l.z,
            b->p.z + b->ax[0].z * l.x + b->ax[1].z * l.y + b->ax[2].z * l.z);
}

// ---- queries -----------------------------------------------------------------------------------------
bool k64_b3_raycast(k64_b3world_t *w, k64_vec3_t from, k64_vec3_t to, k64_b3hit_t *hit) {
  bool any = false;
  float best = 2.f;
  k64_vec3_t d = k64_vec3_sub(to, from);
  for (int i = 0; i < w->nbodies; i++) {
    const k64_b3body_t *b = &w->bodies[i];
    if (!b->active) continue;
    float t;
    k64_vec3_t n;
    if (b->shape == K64_B3_CAPSULE) {                    // ray vs capsule: nearest of the 2 cap spheres and 5 samples
      float tb = 2.f;
      k64_vec3_t nb = V3(0.f, 1.f, 0.f);
      for (int k = 0; k < 5; k++) {
        k64_vec3_t c = k64_vec3_add(b->p, k64_vec3_scale(b->ax[1], b->half.y * (k - 2) * 0.5f));
        float tt;
        if (k64_col_seg_sphere(from, to, c, b->radius, &tt) && tt < tb) {
          tb = tt;
          nb = k64_vec3_normalize(k64_vec3_sub(k64_vec3_add(from, k64_vec3_scale(d, tt)), c));
        }
      }
      if (tb >= best) continue;
      t = tb;
      n = nb;
    } else if (b->shape == K64_B3_SPHERE) {
      if (!k64_col_seg_sphere(from, to, b->p, b->radius, &t) || t >= best) continue;
      k64_vec3_t hp = k64_vec3_add(from, k64_vec3_scale(d, t));
      n = k64_vec3_normalize(k64_vec3_sub(hp, b->p));
    } else {
      k64_vec3_t f = k64_vec3_sub(from, b->p), e = k64_vec3_sub(to, b->p);
      k64_vec3_t fl = V3(k64_vec3_dot(f, b->ax[0]), k64_vec3_dot(f, b->ax[1]), k64_vec3_dot(f, b->ax[2]));
      k64_vec3_t el = V3(k64_vec3_dot(e, b->ax[0]), k64_vec3_dot(e, b->ax[1]), k64_vec3_dot(e, b->ax[2]));
      k64_aabb_t bx = { k64_vec3_scale(b->half, -1.f), b->half };
      k64_vec3_t nl;
      if (!k64_col_seg_aabb(fl, el, &bx, &t, &nl) || t >= best) continue;
      n = V3(b->ax[0].x * nl.x + b->ax[1].x * nl.y + b->ax[2].x * nl.z, b->ax[0].y * nl.x + b->ax[1].y * nl.y + b->ax[2].y * nl.z,
             b->ax[0].z * nl.x + b->ax[1].z * nl.y + b->ax[2].z * nl.z);
    }
    best = t;
    hit->t = t;
    hit->pos = k64_vec3_add(from, k64_vec3_scale(d, t));
    hit->normal = n;
    hit->body = i;
    any = true;
  }
  if (w->mesh) {
    k64_col_hit_t h;
    if (k64_colmesh_ray(w->mesh, from, to, &h) && h.t < best) {
      hit->t = h.t;
      hit->pos = h.pos;
      hit->normal = h.normal;
      hit->body = -1;
      any = true;
    }
  }
  return any;
}

int k64_b3_query_aabb(const k64_b3world_t *w, const k64_aabb_t *box, u16 *out, int max) {
  int n = 0;
  for (int i = 0; i < w->nbodies && n < max; i++)
    if (w->bodies[i].active && k64_aabb_overlap(box, &w->bodies[i].box)) out[n++] = (u16)i;
  return n;
}
