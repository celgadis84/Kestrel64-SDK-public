// kestrel64-sdk — trauma camera shake (see k64/cam/shake.h).
#include <k64/cam/shake.h>

#define DEG (K64_PI / 180.f)

void k64_cam_shake_init(k64_cam_shake_t *s) {
  *s = (k64_cam_shake_t){ 0 };
  s->decay = 1.2f;
  s->max_angle = 4.f * DEG;
  s->max_offset = 0.08f;
  s->freq = 18.f;
}

void k64_cam_shake_add(k64_cam_shake_t *s, float amount) { s->trauma = k64_clampf(s->trauma + amount, 0.f, 1.f); }

// Smooth pseudo noise in -1..1: two sines with unrelated rates per channel.
static float wobble(float t, float k) {
  return 0.6f * k64_sinf(t * (1.f + 0.31f * k) + 1.7f * k) + 0.4f * k64_sinf(t * (0.57f + 0.13f * k) + 4.1f * k);
}

void k64_cam_shake_apply(k64_cam_shake_t *s, k64_view_t *v, float dt) {
  if (s->trauma <= 0.f) return;
  s->_t += dt;
  if (s->_t > 1000.f) s->_t -= 1000.f;
  float t = s->_t * s->freq * 2.f * K64_PI, a = s->trauma * s->trauma;
  k64_vec3_t o = { wobble(t, 0.f), wobble(t, 1.f), wobble(t, 2.f) };
  o = k64_vec3_scale(o, s->max_offset * a);
  k64_vec3_t d = k64_vec3_sub(v->at, v->eye);
  float len = k64_vec3_len(d);
  k64_vec3_t r = k64_vec3_normalize(k64_vec3_cross(d, v->up)), u = k64_vec3_normalize(k64_vec3_cross(r, d));
  float yaw = wobble(t, 3.f) * s->max_angle * a, pitch = wobble(t, 4.f) * s->max_angle * a;
  float roll = wobble(t, 5.f) * s->max_angle * a;
  v->eye = k64_vec3_add(v->eye, o);        // small angles: tilt the look point sideways / up
  v->at = k64_vec3_add(v->eye, k64_vec3_add(d, k64_vec3_add(k64_vec3_scale(r, yaw * len), k64_vec3_scale(u, pitch * len))));
  v->up = k64_vec3_normalize(k64_vec3_add(v->up, k64_vec3_scale(r, roll)));
  s->trauma -= s->decay * dt;
  if (s->trauma < 0.f) s->trauma = 0.f;
}
