// kestrel64-sdk — camera kit shared part (see k64/cam/core.h).
#include <k64/cam/core.h>

void k64_view_matrix(const k64_view_t *v, k64_mat4_t *view) { k64_mat4_lookat(view, v->eye, v->at, v->up); }

void k64_stick_shape(const k64_stick_curve_t *c, s8 x, s8 y, float *ox, float *oy) {
  float fx = (float)x / c->range, fy = (float)y / c->range;
  float m = k64_sqrtf(fx * fx + fy * fy);
  if (m <= c->dead) { *ox = *oy = 0.f; return; }
  float t = k64_clampf((m - c->dead) / (c->full - c->dead), 0.f, 1.f);
  t = (1.f - c->expo) * t + c->expo * t * t * t;
  float s = t / m;                         // keep the direction, replace the magnitude
  *ox = fx * s;
  *oy = fy * s;
}

// Critically damped spring: the usual closed-form step with exp(-x) replaced by its rational
// approximation 1 / (1 + x + 0.48 x^2 + 0.235 x^3), w = 2 / t. Accurate for any dt, and never
// overshoots a fixed target.
float k64_smooth(float cur, float target, float *vel, float t, float dt) {
  if (t <= 0.f) { *vel = 0.f; return target; }
  float w = 2.f / t, x = w * dt;
  float e = 1.f / (1.f + x + 0.48f * x * x + 0.235f * x * x * x);
  float ch = cur - target, tmp = (*vel + w * ch) * dt;
  *vel = (*vel - w * tmp) * e;
  return target + (ch + tmp) * e;
}

k64_vec3_t k64_smooth3(k64_vec3_t cur, k64_vec3_t target, k64_vec3_t *vel, float t, float dt) {
  return (k64_vec3_t){ k64_smooth(cur.x, target.x, &vel->x, t, dt), k64_smooth(cur.y, target.y, &vel->y, t, dt),
                       k64_smooth(cur.z, target.z, &vel->z, t, dt) };
}

float k64_wrap_angle(float a) {
  if (a > K64_PI || a < -K64_PI) a -= 2.f * K64_PI * k64_floorf((a + K64_PI) / (2.f * K64_PI));
  return a;
}

float k64_smooth_angle(float cur, float target, float *vel, float t, float dt) {
  float d = k64_wrap_angle(target - cur);  // short way round
  return k64_wrap_angle(k64_smooth(cur, cur + d, vel, t, dt));
}

k64_vec3_t k64_cam_dir(float yaw, float pitch) {
  float cp = k64_cosf(pitch);
  return (k64_vec3_t){ k64_sinf(yaw) * cp, k64_sinf(pitch), -k64_cosf(yaw) * cp };
}
k64_vec3_t k64_yaw_forward(float yaw) { return (k64_vec3_t){ k64_sinf(yaw), 0.f, -k64_cosf(yaw) }; }
k64_vec3_t k64_yaw_right(float yaw) { return (k64_vec3_t){ k64_cosf(yaw), 0.f, k64_sinf(yaw) }; }

k64_vec3_t k64_spline_eval(const k64_vec3_t *p, u32 n, bool closed, float u) {
  if (n == 1) return p[0];
  float span = closed ? (float)n : (float)(n - 1);
  if (closed) u -= span * k64_floorf(u / span);
  else u = k64_clampf(u, 0.f, span);
  s32 i = k64_floori(u);
  if (!closed && i >= (s32)n - 1) i = (s32)n - 2;
  float t = u - (float)i;
  s32 i0 = i - 1, i2 = i + 1, i3 = i + 2;
  if (closed) {
    i0 = (i0 + (s32)n) % (s32)n; i2 %= (s32)n; i3 %= (s32)n;
  } else {                                 // open ends: repeat the end points
    if (i0 < 0) i0 = 0;
    if (i3 > (s32)n - 1) i3 = (s32)n - 1;
  }
  k64_vec3_t a = p[i0], b = p[i], c = p[i2], d = p[i3];
  float t2 = t * t, t3 = t2 * t;
  // 0.5 * (2b + (c - a) t + (2a - 5b + 4c - d) t^2 + (-a + 3b - 3c + d) t^3)
  float wa = 0.5f * (-t + 2.f * t2 - t3), wb = 0.5f * (2.f - 5.f * t2 + 3.f * t3);
  float wc = 0.5f * (t + 4.f * t2 - 3.f * t3), wd = 0.5f * (-t2 + t3);
  return (k64_vec3_t){ a.x * wa + b.x * wb + c.x * wc + d.x * wd, a.y * wa + b.y * wb + c.y * wc + d.y * wd,
                       a.z * wa + b.z * wb + c.z * wc + d.z * wd };
}

void k64_cam_input_pad(k64_cam_input_t *in, const k64_pad_t *p, const k64_stick_curve_t *curve, bool stick_look) {
  *in = (k64_cam_input_t){ 0 };
  u16 h = p->held;
  if (stick_look) {
    k64_stick_shape(curve, p->x, p->y, &in->look_x, &in->look_y);
    in->zoom = (float)((h & K64_PAD_CUP) != 0) - (float)((h & K64_PAD_CDOWN) != 0);
  } else {
    in->look_x = (float)((h & K64_PAD_CRIGHT) != 0) - (float)((h & K64_PAD_CLEFT) != 0);
    in->look_y = (float)((h & K64_PAD_CUP) != 0) - (float)((h & K64_PAD_CDOWN) != 0);
  }
}

void k64_cam_blend_start(k64_cam_blend_t *b, const k64_view_t *from, float dur) {
  b->from = *from;
  b->t = 0.f;
  b->dur = dur;
}

bool k64_cam_blend_apply(k64_cam_blend_t *b, k64_view_t *v, float dt) {
  if (b->t >= b->dur) return false;
  b->t += dt;
  float s = k64_clampf(b->t / b->dur, 0.f, 1.f);
  float e = s * s * (3.f - 2.f * s);       // smoothstep: eased start and end
  v->eye = k64_vec3_lerp(b->from.eye, v->eye, e);
  v->at = k64_vec3_lerp(b->from.at, v->at, e);
  v->up = k64_vec3_normalize(k64_vec3_lerp(b->from.up, v->up, e));
  v->fov = b->from.fov + (v->fov - b->from.fov) * e;
  return s < 1.f;
}
