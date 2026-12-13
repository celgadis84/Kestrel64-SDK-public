// kestrel64-sdk — arcade vehicle (see k64/veh/arcade.h).
#include <k64/veh/arcade.h>
#include <k64/cam/core.h>               // k64_wrap_angle

void k64_veh_arcade_init(k64_veh_arcade_t *v, k64_vec3_t pos, float yaw) {
  *v = (k64_veh_arcade_t){ 0 };
  v->wheel[0] = (k64_vec3_t){ -0.8f, 0.f, 1.3f };
  v->wheel[1] = (k64_vec3_t){ 0.8f, 0.f, 1.3f };
  v->wheel[2] = (k64_vec3_t){ -0.8f, 0.f, -1.3f };
  v->wheel[3] = (k64_vec3_t){ 0.8f, 0.f, -1.3f };
  v->wheel_r = 0.33f;
  v->rest = 0.35f;
  v->spring = 16.f;              // ~0.15 m sag at rest
  v->damper = 3.f;
  v->pitch_gain = 0.6f;
  v->roll_gain = 1.2f;
  v->ang_damp = 2.f;
  v->engine = 9.f;
  v->brake = 18.f;
  v->reverse = 4.f;
  v->max_speed = 50.f;
  v->drag = 0.0016f;             // quadratic
  v->roll_drag = 0.15f;
  v->steer_max = 0.55f;
  v->steer_speed = 2.5f;
  v->wheelbase = 2.6f;
  v->yaw_resp = 8.f;
  v->grip = 9.f;
  v->drift_grip = 1.2f;
  v->body_r = 0.9f;
  v->body_h = 0.45f;
  v->body_z = 1.1f;
  v->bounce = 0.25f;
  v->gravity = 9.81f;
  v->pos = pos;
  v->yaw = yaw;
}

// The VR4300 traps on denormal operands (FS only flushes results): damped speeds and rates decay
// into the denormal range and every later multiply would take the trap handler. Snap them to 0.
static inline float snap0(float x) { return (x < 1e-6f && x > -1e-6f) ? 0.f : x; }

static void axes(k64_veh_arcade_t *v) {
  float sy = k64_sinf(v->yaw), cy = k64_cosf(v->yaw), sp = k64_sinf(v->pitch), cp = k64_cosf(v->pitch);
  float sr = k64_sinf(v->roll), cr = k64_cosf(v->roll);
  k64_vec3_t f0 = { sy, 0.f, -cy }, r0 = { cy, 0.f, sy }, u0 = { 0.f, 1.f, 0.f };
  k64_vec3_t f = k64_vec3_add(k64_vec3_scale(f0, cp), k64_vec3_scale(u0, sp));
  k64_vec3_t u1 = k64_vec3_sub(k64_vec3_scale(u0, cp), k64_vec3_scale(f0, sp));
  v->fwd = f;
  v->right = k64_vec3_sub(k64_vec3_scale(r0, cr), k64_vec3_scale(u1, sr));
  v->up = k64_vec3_add(k64_vec3_scale(u1, cr), k64_vec3_scale(r0, sr));
}

k64_vec3_t k64_veh_arcade_point(const k64_veh_arcade_t *v, k64_vec3_t l) {
  return k64_vec3_add(v->pos, k64_vec3_add(k64_vec3_add(k64_vec3_scale(v->right, l.x), k64_vec3_scale(v->up, l.y)),
                                           k64_vec3_scale(v->fwd, l.z)));
}

k64_vec3_t k64_veh_arcade_wheel_pos(const k64_veh_arcade_t *v, int i) {
  k64_vec3_t m = k64_veh_arcade_point(v, v->wheel[i]);
  float drop = v->grounded[i] ? v->rest - v->comp[i] : v->rest;
  return k64_vec3_sub(m, k64_vec3_scale(v->up, drop));
}

static void walls(k64_veh_arcade_t *v, k64_veh_result_t *res) {
  if (!v->push) return;
  for (int s = 0; s < 2; s++) {
    k64_vec3_t c = k64_veh_arcade_point(v, (k64_vec3_t){ 0.f, v->body_h, s ? -v->body_z : v->body_z }), p;
    if (!v->push(v->user, c, v->body_r, &p)) continue;
    float l = k64_vec3_len(p);
    if (l < 1e-5f) continue;
    v->pos = k64_vec3_add(v->pos, p);
    k64_vec3_t n = k64_vec3_scale(p, 1.f / l);
    float vn = k64_vec3_dot(v->vel, n);
    if (vn < 0.f) {
      v->vel = k64_vec3_sub(v->vel, k64_vec3_scale(n, vn * (1.f + v->bounce)));
      v->vel = k64_vec3_scale(v->vel, 1.f - k64_clampf(-vn * 0.02f, 0.f, 0.3f));   // scrape
      if (-vn > res->impact) res->impact = -vn;
      v->yaw_rate *= 0.5f;
    }
    res->wall = true;
  }
}

static void step(k64_veh_arcade_t *v, const k64_veh_input_t *in, float dt, k64_veh_result_t *res) {
  axes(v);
  // steering towards the input, slower at speed
  float fspeed = k64_vec3_dot(v->vel, v->fwd);
  float target = k64_clampf(in->steer, -1.f, 1.f) * v->steer_max / (1.f + k64_fabsf(fspeed) * 0.03f);
  float ds = target - v->steer, ms = v->steer_speed * dt;
  v->steer += k64_clampf(ds, -ms, ms);

  // suspension
  float lift = 0.f, tp = 0.f, tr = 0.f, len = v->rest + v->wheel_r;
  u8 nw = 0;
  for (int i = 0; i < 4; i++) {
    k64_vec3_t m = k64_veh_arcade_point(v, v->wheel[i]), to = k64_vec3_sub(m, k64_vec3_scale(v->up, len));
    k64_col_hit_t h;
    float prev = v->comp[i];
    if (v->ray && v->ray(v->user, m, to, &h) && h.normal.y > 0.3f) {
      float c = len - h.t * len;
      if (c > v->rest) c = v->rest;          // bottomed out: the hard stop is the bump below
      v->comp[i] = c;
      v->grounded[i] = true;
      float f = v->spring * c + v->damper * (c - prev) / dt;
      if (f < 0.f) f = 0.f;
      if (len - h.t * len > v->rest) f += (len - h.t * len - v->rest) * 200.f;
      lift += f;
      tp += f * v->wheel[i].z;
      tr -= f * v->wheel[i].x;
      nw++;
    } else {
      v->comp[i] = 0.f;
      v->grounded[i] = false;
    }
  }
  v->vel = k64_vec3_add(v->vel, k64_vec3_scale(v->up, lift * dt));
  v->vel.y -= v->gravity * dt;
  v->pitch_rate += (tp * v->pitch_gain - v->pitch_rate * v->ang_damp) * dt;
  v->roll_rate += (tr * v->roll_gain - v->roll_rate * v->ang_damp) * dt;
  if (!nw) {                                 // airborne: drift back level slowly
    v->pitch_rate -= v->pitch * 1.5f * dt;
    v->roll_rate -= v->roll * 3.f * dt;
  }

  // traction
  float s = k64_vec3_dot(v->vel, v->fwd), l = k64_vec3_dot(v->vel, v->right), u = k64_vec3_dot(v->vel, v->up);
  if (nw) {
    float k = (float)nw * 0.25f, th = k64_clampf(in->throttle - in->brake, -1.f, 1.f);
    if (th > 0.f) s += (s < 0.f ? v->brake : v->engine * (1.f - s / v->max_speed)) * th * k * dt;
    else if (th < 0.f) s += (s > 0.5f ? -v->brake : -v->reverse) * -th * k * dt;
    float rd = (v->roll_drag + v->drag * k64_fabsf(s)) * dt;
    s -= s * (rd < 1.f ? rd : 1.f);
    float g = (in->handbrake ? v->drift_grip : v->grip) * k * dt;
    l -= l * (g < 1.f ? g : 1.f);
    if (in->handbrake) s -= s * k64_clampf(0.6f * dt, 0.f, 1.f);
    float want = s * k64_sinf(v->steer) / (v->wheelbase * k64_cosf(v->steer));
    if (in->handbrake) want *= 1.5f;
    float y = v->yaw_resp * k * dt;
    v->yaw_rate += (want - v->yaw_rate) * (y < 1.f ? y : 1.f);
  } else {
    v->yaw_rate -= v->yaw_rate * k64_clampf(0.5f * dt, 0.f, 1.f);
  }
  s = snap0(s), l = snap0(l), u = snap0(u);
  v->yaw_rate = snap0(v->yaw_rate), v->pitch_rate = snap0(v->pitch_rate), v->roll_rate = snap0(v->roll_rate);
  v->vel = k64_vec3_add(k64_vec3_add(k64_vec3_scale(v->fwd, s), k64_vec3_scale(v->right, l)), k64_vec3_scale(v->up, u));
  v->vel.x = snap0(v->vel.x), v->vel.y = snap0(v->vel.y), v->vel.z = snap0(v->vel.z);
  v->yaw = k64_wrap_angle(v->yaw + v->yaw_rate * dt);
  v->pitch = k64_clampf(v->pitch + v->pitch_rate * dt, -0.8f, 0.8f);
  v->roll = k64_clampf(v->roll + v->roll_rate * dt, -0.8f, 0.8f);
  v->pos = k64_vec3_add(v->pos, k64_vec3_scale(v->vel, dt));
  walls(v, res);
  res->wheels = nw;
  res->speed = s;
  res->slip = l;
}

void k64_veh_arcade_update(k64_veh_arcade_t *v, const k64_veh_input_t *in, float dt, k64_veh_result_t *res) {
  *res = (k64_veh_result_t){ 0 };
  s32 n = (s32)(dt * 60.f + 0.999f);
  if (n < 1) n = 1;
  for (s32 i = 0; i < n; i++) step(v, in, dt / (float)n, res);
  axes(v);
}

float k64_veh_arcade_collide(k64_veh_arcade_t *a, k64_veh_arcade_t *b) {
  float impact = 0.f;
  for (int i = 0; i < 2; i++)
    for (int j = 0; j < 2; j++) {
      k64_vec3_t ca = k64_veh_arcade_point(a, (k64_vec3_t){ 0.f, a->body_h, i ? -a->body_z : a->body_z });
      k64_vec3_t cb = k64_veh_arcade_point(b, (k64_vec3_t){ 0.f, b->body_h, j ? -b->body_z : b->body_z });
      k64_vec3_t p;
      if (!k64_col_sphere_sphere(ca, a->body_r, cb, b->body_r, &p)) continue;
      float l = k64_vec3_len(p);
      if (l < 1e-5f) continue;
      k64_vec3_t n = k64_vec3_scale(p, 1.f / l), half = k64_vec3_scale(p, 0.5f);
      a->pos = k64_vec3_add(a->pos, half);
      b->pos = k64_vec3_sub(b->pos, half);
      float rel = k64_vec3_dot(k64_vec3_sub(a->vel, b->vel), n);
      if (rel < 0.f) {                       // equal masses: exchange the normal part
        k64_vec3_t j = k64_vec3_scale(n, -rel * 0.5f * (1.f + a->bounce));
        a->vel = k64_vec3_add(a->vel, j);
        b->vel = k64_vec3_sub(b->vel, j);
        if (-rel > impact) impact = -rel;
      }
    }
  return impact;
}
