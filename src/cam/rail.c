// kestrel64-sdk — rail camera (see k64/cam/rail.h).
#include <k64/cam/rail.h>

#define DEG (K64_PI / 180.f)

void k64_cam_rail_init(k64_cam_rail_t *c, const k64_vec3_t *path, u32 count, bool closed) {
  *c = (k64_cam_rail_t){ 0 };
  c->path = path;
  c->count = count;
  c->closed = closed;
  c->follow = 0.2f;
  c->fov = 60.f * DEG;
  c->look_offset = (k64_vec3_t){ 0.f, 1.f, 0.f };
}

// Projects p on the chords of the segments around u; returns the unwrapped parameter.
static float project(const k64_cam_rail_t *c, k64_vec3_t p) {
  s32 n = (s32)c->count, base = k64_floori(c->u);
  float best_d = 3.4e38f, best_u = c->u;
  for (s32 k = -1; k <= 1; k++) {
    s32 i = base + k;
    if (!c->closed && (i < 0 || i > n - 2)) continue;
    s32 a = ((i % n) + n) % n, b = (a + 1) % n;
    k64_vec3_t pa = c->path[a], ab = k64_vec3_sub(c->path[b], pa);
    float l2 = k64_vec3_dot(ab, ab);
    float t = l2 > 0.f ? k64_clampf(k64_vec3_dot(k64_vec3_sub(p, pa), ab) / l2, 0.f, 1.f) : 0.f;
    k64_vec3_t q = k64_vec3_sub(p, k64_vec3_add(pa, k64_vec3_scale(ab, t)));
    float d = k64_vec3_dot(q, q);
    if (d < best_d) { best_d = d; best_u = (float)i + t; }
  }
  return best_u;
}

void k64_cam_rail_update(k64_cam_rail_t *c, k64_vec3_t target, float dt, k64_view_t *out) {
  if (c->count < 2) return;
  float n = (float)c->count;
  float ug = project(c, target) + c->lead;
  if (!c->closed) ug = k64_clampf(ug, 0.f, n - 1.f);
  k64_vec3_t at = k64_vec3_add(target, c->look_offset);
  if (!c->_started) {
    c->u = ug;
    c->_uv = 0.f;
    c->_at = at;
    c->_av = (k64_vec3_t){ 0 };
    c->_started = true;
  } else {
    c->u = k64_smooth(c->u, ug, &c->_uv, c->follow, dt);
    c->_at = k64_smooth3(c->_at, at, &c->_av, 0.1f, dt);
  }
  if (c->closed) c->u -= n * k64_floorf(c->u / n);
  out->eye = k64_spline_eval(c->path, c->count, c->closed, c->u);
  out->at = c->_at;
  out->up = (k64_vec3_t){ 0.f, 1.f, 0.f };
  out->fov = c->fov;
}
