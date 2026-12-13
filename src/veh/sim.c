// kestrel64-sdk — simulation vehicle (see k64/veh/sim.h).
// The quaternion maps the frame (right, up, back) to world: body space is z forward, which is
// left handed against y up / yaw 0 = -Z, so the forward axis is -z of the rotation.
#include <k64/veh/sim.h>

#define TWO_PI 6.2831853f

void k64_veh_sim_init(k64_veh_sim_t *v, k64_vec3_t pos, float yaw) {
  *v = (k64_veh_sim_t){ 0 };
  v->mass = 1250.f;
  v->inertia = (k64_vec3_t){ 2010.f, 2170.f, 510.f };
  v->wheel[0] = (k64_vec3_t){ -0.78f, -0.1f, 1.2f };    // 53 % of the weight on the front axle
  v->wheel[1] = (k64_vec3_t){ 0.78f, -0.1f, 1.2f };
  v->wheel[2] = (k64_vec3_t){ -0.78f, -0.1f, -1.35f };
  v->wheel[3] = (k64_vec3_t){ 0.78f, -0.1f, -1.35f };
  v->wheel_r = 0.32f;
  v->wheel_inertia = 1.2f;
  v->rest = 0.2f;
  v->spring[0] = 35000.f; v->spring[1] = 32000.f;
  v->damper[0] = 3500.f; v->damper[1] = 3200.f;
  v->arb[0] = 15000.f; v->arb[1] = 8000.f;
  v->bump = 200000.f;
  v->mu = 1.1f;
  v->peak_slip = 0.1f;
  v->peak_angle = 0.14f;
  v->shape = 1.45f;
  v->rpm_idle = 900.f;
  v->rpm_max = 7500.f;
  static const float tq[8] = { 150.f, 185.f, 215.f, 240.f, 258.f, 260.f, 245.f, 215.f };
  for (int i = 0; i < 8; i++) v->torque[i] = tq[i];
  v->engine_brake = 6.f;
  static const float gr[K64_SIM_GEARS] = { -3.2f, 3.6f, 2.2f, 1.55f, 1.2f, 0.98f, 0.82f };
  for (int i = 0; i < K64_SIM_GEARS; i++) v->gear[i] = gr[i];
  v->final_drive = 4.1f;
  v->shift_time = 0.15f;
  v->up_rpm = 7000.f;
  v->down_rpm = 3000.f;
  v->automatic = true;
  v->drive_front = 0.f;
  v->lsd = 60.f;
  v->brake_torque = 5000.f;
  v->brake_front = 0.62f;
  v->handbrake_torque = 2500.f;
  v->tcs = v->abs = true;
  v->steer_max = 0.6f;
  v->steer_speed = 2.5f;
  v->steer_speed_falloff = 0.03f;
  v->drag = 0.4f;
  v->downforce = 0.6f;
  v->aero_front = 0.45f;
  v->roll_resist = 0.015f;
  v->body_r = 0.7f;
  v->body_h = 0.3f;
  v->body_z = 1.3f;
  v->bounce = 0.2f;
  v->wall_friction = 0.3f;
  v->gravity = 9.81f;
  v->pos = pos;
  v->rot = k64_quat_from_axis_angle((k64_vec3_t){ 0.f, 1.f, 0.f }, -yaw);
  v->gear_i = 1;
  v->rpm = v->rpm_idle;
  v->right = k64_quat_rotate_vec3(v->rot, (k64_vec3_t){ 1.f, 0.f, 0.f });
  v->up = k64_quat_rotate_vec3(v->rot, (k64_vec3_t){ 0.f, 1.f, 0.f });
  v->fwd = k64_quat_rotate_vec3(v->rot, (k64_vec3_t){ 0.f, 0.f, -1.f });
}

static void axes(k64_veh_sim_t *v) {
  v->right = k64_quat_rotate_vec3(v->rot, (k64_vec3_t){ 1.f, 0.f, 0.f });
  v->up = k64_quat_rotate_vec3(v->rot, (k64_vec3_t){ 0.f, 1.f, 0.f });
  v->fwd = k64_quat_rotate_vec3(v->rot, (k64_vec3_t){ 0.f, 0.f, -1.f });
}

k64_vec3_t k64_veh_sim_point(const k64_veh_sim_t *v, k64_vec3_t l) {
  return k64_veh_to_world(v->pos, v->right, v->up, v->fwd, l);
}

k64_vec3_t k64_veh_sim_wheel_pos(const k64_veh_sim_t *v, int i) {
  float drop = v->grounded[i] ? v->rest - v->comp[i] : v->rest;
  return k64_vec3_sub(k64_veh_sim_point(v, v->wheel[i]), k64_vec3_scale(v->up, drop));
}

float k64_veh_sim_speed_kmh(const k64_veh_sim_t *v) { return k64_vec3_dot(v->vel, v->fwd) * 3.6f; }

void k64_veh_sim_matrix(const k64_veh_sim_t *v, k64_mat4_t *m) {
  k64_mat4_from_trs(m, v->pos, v->rot, (k64_vec3_t){ 1.f, 1.f, 1.f });
}

// World vector through the inverse inertia (body axes right, up, fwd; the diagonal ignores signs).
static k64_vec3_t inv_inertia(const k64_veh_sim_t *v, k64_vec3_t w) {
  float a = k64_vec3_dot(w, v->right) / v->inertia.x, b = k64_vec3_dot(w, v->up) / v->inertia.y;
  float c = k64_vec3_dot(w, v->fwd) / v->inertia.z;
  return k64_vec3_add(k64_vec3_add(k64_vec3_scale(v->right, a), k64_vec3_scale(v->up, b)), k64_vec3_scale(v->fwd, c));
}

static k64_vec3_t point_vel(const k64_veh_sim_t *v, k64_vec3_t r) {
  return k64_vec3_add(v->vel, k64_vec3_cross(v->avel, r));
}

static float engine_torque(const k64_veh_sim_t *v, float rpm) {
  float f = (rpm - v->rpm_idle) / (v->rpm_max - v->rpm_idle) * 7.f;
  if (f <= 0.f) return v->torque[0];
  if (f >= 7.f) return v->torque[7];
  int i = (int)f;
  return v->torque[i] + (v->torque[i + 1] - v->torque[i]) * (f - (float)i);
}

// Normalised tyre curve: 0 at 0, 1 at s = 1 (the peak), falling towards sin(shape * pi / 2).
static float tyre_curve(float s, float shape) {
  float b = k64_sinf(1.5707963f / shape) / k64_cosf(1.5707963f / shape);   // tan(pi / (2 C))
  return k64_sinf(shape * k64_atan2f(b * s, 1.f));
}

static void gearbox(k64_veh_sim_t *v, const k64_veh_input_t *in, float h, float speed, float *thr, float *brk) {
  float t = k64_clampf(in->throttle, 0.f, 1.f), b = k64_clampf(in->brake, 0.f, 1.f);
  if (v->shift_left > 0.f) v->shift_left -= h;
  if (!v->automatic) {
    if (in->shift > 0 && v->gear_i < K64_SIM_GEARS - 1) { v->gear_i++; v->shift_left = v->shift_time; }
    if (in->shift < 0 && v->gear_i > 0) { v->gear_i--; v->shift_left = v->shift_time; }
  } else if (v->gear_i == 0) {               // reverse: the pedals swap
    float s = t; t = b; b = s;
    if (b > 0.1f && speed > -1.f) { v->gear_i = 1; v->shift_left = v->shift_time; }
  } else {
    if (speed < 1.f && b > 0.5f && t < 0.1f) {
      v->rev_hold += h;
      if (v->rev_hold > 0.3f) { v->gear_i = 0; v->rev_hold = 0.f; v->shift_left = v->shift_time; }
    } else {
      v->rev_hold = 0.f;
    }
    // shift points follow the pedal (early and lazy when cruising); no shifts in the air
    int on = v->grounded[0] + v->grounded[1] + v->grounded[2] + v->grounded[3];
    float up = v->up_rpm * (0.55f + 0.45f * t), down = v->down_rpm * (0.6f + 0.4f * t);
    if (v->gear_i > 0 && v->shift_left <= 0.f && on >= 3) {
      if (v->rpm > up && v->gear_i < K64_SIM_GEARS - 1) { v->gear_i++; v->shift_left = v->shift_time; }
      else if (v->rpm < down && v->gear_i > 1) { v->gear_i--; v->shift_left = v->shift_time; }
    }
  }
  *thr = t;
  *brk = b;
}

static void walls(k64_veh_sim_t *v, k64_veh_result_t *res) {
  if (!v->push) return;
  for (int s = 0; s < 2; s++) {
    k64_vec3_t c = k64_veh_sim_point(v, (k64_vec3_t){ 0.f, v->body_h, s ? -v->body_z : v->body_z }), p;
    if (!v->push(v->user, c, v->body_r, &p)) continue;
    float l = k64_vec3_len(p);
    if (l < 1e-5f) continue;
    v->pos = k64_vec3_add(v->pos, p);
    k64_vec3_t n = k64_vec3_scale(p, 1.f / l);
    k64_vec3_t r = k64_vec3_sub(k64_vec3_sub(c, k64_vec3_scale(n, v->body_r)), v->pos);
    k64_vec3_t vr = point_vel(v, r);
    float vn = k64_vec3_dot(vr, n);
    res->wall = true;
    if (vn >= 0.f) continue;
    // impulse with angular response: j = -(1 + e) vn / (1/m + n . ((I^-1 (r x n)) x r))
    float k = 1.f / v->mass + k64_vec3_dot(n, k64_vec3_cross(inv_inertia(v, k64_vec3_cross(r, n)), r));
    float j = -(1.f + v->bounce) * vn / k;
    k64_vec3_t imp = k64_vec3_scale(n, j);
    k64_vec3_t vt = k64_vec3_sub(vr, k64_vec3_scale(n, vn));
    float lt = k64_vec3_len(vt);
    if (lt > 1e-3f) {                        // scrape: friction capped at stopping the slide
      float jt = v->wall_friction * j, stop = lt / k;
      imp = k64_vec3_sub(imp, k64_vec3_scale(vt, (jt < stop ? jt : stop) / lt));
    }
    v->vel = k64_vec3_add(v->vel, k64_vec3_scale(imp, 1.f / v->mass));
    v->avel = k64_vec3_add(v->avel, inv_inertia(v, k64_vec3_cross(r, imp)));
    if (-vn > res->impact) res->impact = -vn;
  }
}

static void step(k64_veh_sim_t *v, const k64_veh_input_t *in, float h, k64_veh_result_t *res) {
  axes(v);
  float speed = k64_vec3_dot(v->vel, v->fwd);
  float target = k64_clampf(in->steer, -1.f, 1.f) * v->steer_max / (1.f + k64_fabsf(speed) * v->steer_speed_falloff);
  float ms = v->steer_speed * h;
  v->steer += k64_clampf(target - v->steer, -ms, ms);

  float thr, brk;
  gearbox(v, in, h, speed, &thr, &brk);

  // engine: rpm from the driven wheels, the clutch slips below idle
  float df = v->drive_front, ratio = v->gear[v->gear_i] * v->final_drive;
  float ww = (v->omega[0] + v->omega[1]) * 0.5f * df + (v->omega[2] + v->omega[3]) * 0.5f * (1.f - df);
  float erpm = ww * ratio * (60.f / TWO_PI);
  float slip_rpm = v->rpm_idle + thr * 2500.f;
  float rpm = erpm < v->rpm_idle * 1.5f && slip_rpm > erpm ? slip_rpm : erpm;
  v->rpm = rpm;
  float te = 0.f;
  if (v->shift_left <= 0.f) {
    if (erpm < v->rpm_max) te = engine_torque(v, rpm) * thr;
    if (thr < 0.05f && erpm > v->rpm_idle * 1.2f) te -= v->engine_brake * erpm * 0.001f + 10.f;
  }
  float drive = te * ratio * 0.85f;          // at the axles, after transmission losses
  if (v->tcs && drive != 0.f) {              // from the last step's slip of the driven wheels
    float worst = 0.f, sg = drive > 0.f ? 1.f : -1.f;
    for (int i = 0; i < 4; i++) {
      float share = i < 2 ? df : 1.f - df, s = v->slip_ratio[i] * sg;
      if (share > 0.f && s > worst) worst = s;
    }
    drive *= k64_clampf(2.f - worst / v->peak_slip, 0.f, 1.f);
  }
  float tw[4];
  for (int a = 0; a < 2; a++) {
    float ta = drive * (a ? 1.f - df : df);
    float t = v->lsd * (v->omega[a * 2] - v->omega[a * 2 + 1]) * 0.5f, cap = k64_fabsf(ta) * 0.5f + 200.f;
    t = k64_clampf(t, -cap, cap);
    tw[a * 2] = ta * 0.5f - t;
    tw[a * 2 + 1] = ta * 0.5f + t;
  }

  // suspension compression against the cached ground planes
  float len[4];
  for (int i = 0; i < 4; i++) {
    k64_vec3_t m = k64_veh_sim_point(v, v->wheel[i]);
    float nu = v->gv[i] ? k64_vec3_dot(v->gn[i], v->up) : 0.f;
    v->grounded[i] = false;
    len[i] = v->rest;
    if (nu > 0.3f) {
      float s = k64_vec3_dot(v->gn[i], k64_vec3_sub(m, v->gp[i])) / nu - v->wheel_r;
      if (s < v->rest) { len[i] = s; v->grounded[i] = true; }
    }
  }

  k64_vec3_t force = { 0.f, -v->gravity * v->mass, 0.f }, torque = { 0.f, 0.f, 0.f };
  u8 nw = 0;
  float cs = k64_cosf(v->steer), sn = k64_sinf(v->steer);
  for (int i = 0; i < 4; i++) {
    int ax = i >> 1;
    float prev = v->comp[i], comp = v->grounded[i] ? v->rest - len[i] : 0.f;
    v->comp[i] = comp < v->rest ? comp : v->rest;
    float fz = 0.f;
    if (v->grounded[i]) {
      float other = v->grounded[i ^ 1] ? v->rest - len[i ^ 1] : 0.f;
      fz = v->spring[ax] * comp + v->damper[ax] * (comp - prev) / h + v->arb[ax] * (comp - other);
      if (comp > v->rest) fz += (comp - v->rest) * v->bump;
      if (fz < 0.f) fz = 0.f;
    }
    v->load[i] = fz;
    k64_vec3_t c = k64_vec3_sub(k64_veh_sim_point(v, v->wheel[i]), k64_vec3_scale(v->up, v->rest - v->comp[i]));
    k64_vec3_t r = k64_vec3_sub(c, v->pos);
    float iw = v->wheel_inertia, R = v->wheel_r;
    float tb = brk * v->brake_torque * (ax ? 1.f - v->brake_front : v->brake_front) * 0.5f;
    if (v->abs && v->grounded[i] && v->slip_ratio[i] * (v->omega[i] >= 0.f ? 1.f : -1.f) < -v->peak_slip) tb *= 0.3f;
    if (ax && in->handbrake) tb += v->handbrake_torque * 0.5f;
    if (!v->grounded[i]) {
      v->omega[i] += tw[i] / iw * h;
      float db = tb / iw * h;
      v->omega[i] = k64_fabsf(v->omega[i]) <= db ? 0.f : v->omega[i] - (v->omega[i] > 0.f ? db : -db);
      v->slip_ratio[i] = v->slip_angle[i] = 0.f;
      continue;
    }
    nw++;
    k64_vec3_t n = v->gn[i], wf = v->fwd;
    if (!ax) wf = k64_vec3_add(k64_vec3_scale(v->fwd, cs), k64_vec3_scale(v->right, sn));
    wf = k64_vec3_normalize(k64_vec3_sub(wf, k64_vec3_scale(n, k64_vec3_dot(n, wf))));
    k64_vec3_t wr = k64_vec3_cross(wf, n);
    k64_vec3_t vc = point_vel(v, r);
    float vx = k64_vec3_dot(vc, wf), vy = k64_vec3_dot(vc, wr);
    float den = k64_fabsf(vx) > 4.f ? k64_fabsf(vx) : 4.f;
    float fmax = v->mu * fz, tp = k64_sinf(v->peak_angle) / k64_cosf(v->peak_angle);
    // wheel spin, implicit in the linearised tyre stiffness (slope at zero slip)
    float b = k64_sinf(1.5707963f / v->shape) / k64_cosf(1.5707963f / v->shape);
    float kx = fmax * v->shape * b / (v->peak_slip * den);
    float sx = (v->omega[i] * R - vx) / den / v->peak_slip, sy = vy / den / tp;
    float sl = k64_sqrtf(sx * sx + sy * sy);
    float fx = 0.f, fy = 0.f;
    if (sl > 1e-6f) { float f = fmax * tyre_curve(sl, v->shape) / sl; fx = f * sx; fy = -f * sy; }
    float eff = iw + h * R * R * kx;
    v->omega[i] += h * (tw[i] - R * fx) / eff;
    float db = h * tb / eff;
    v->omega[i] = k64_fabsf(v->omega[i]) <= db ? 0.f : v->omega[i] - (v->omega[i] > 0.f ? db : -db);
    // forces from the updated spin
    sx = (v->omega[i] * R - vx) / den / v->peak_slip;
    sl = k64_sqrtf(sx * sx + sy * sy);
    fx = fy = 0.f;
    if (sl > 1e-6f) { float f = fmax * tyre_curve(sl, v->shape) / sl; fx = f * sx; fy = -f * sy; }
    fx -= v->roll_resist * fz * k64_clampf(vx * 2.f, -1.f, 1.f);
    v->slip_ratio[i] = sx * v->peak_slip;
    v->slip_angle[i] = k64_atan2f(vy, den);
    k64_vec3_t f = k64_vec3_add(k64_vec3_add(k64_vec3_scale(v->up, fz), k64_vec3_scale(wf, fx)), k64_vec3_scale(wr, fy));
    force = k64_vec3_add(force, f);
    torque = k64_vec3_add(torque, k64_vec3_cross(r, f));
  }

  // aero: drag against the motion, downforce split over the axles
  float vv = k64_vec3_len(v->vel);
  force = k64_vec3_sub(force, k64_vec3_scale(v->vel, v->drag * vv));
  float dn = v->downforce * speed * speed;
  for (int a = 0; a < 2; a++) {
    k64_vec3_t f = k64_vec3_scale(v->up, -dn * (a ? 1.f - v->aero_front : v->aero_front));
    k64_vec3_t r = k64_vec3_scale(v->fwd, v->wheel[a * 2].z);
    force = k64_vec3_add(force, f);
    torque = k64_vec3_add(torque, k64_vec3_cross(r, f));
  }

  v->vel = k64_vec3_add(v->vel, k64_vec3_scale(force, h / v->mass));
  v->avel = k64_vec3_add(v->avel, k64_vec3_scale(inv_inertia(v, torque), h));
  if (!nw) v->avel = k64_vec3_scale(v->avel, 1.f - k64_clampf(0.3f * h, 0.f, 1.f));
  v->pos = k64_vec3_add(v->pos, k64_vec3_scale(v->vel, h));
  k64_quat_t w = { v->avel.x, v->avel.y, v->avel.z, 0.f }, dq = k64_quat_mul(w, v->rot);
  v->rot.x += dq.x * 0.5f * h;
  v->rot.y += dq.y * 0.5f * h;
  v->rot.z += dq.z * 0.5f * h;
  v->rot.w += dq.w * 0.5f * h;
  v->rot = k64_quat_normalize(v->rot);
  axes(v);
  walls(v, res);
  res->wheels = nw;
  res->speed = k64_vec3_dot(v->vel, v->fwd);
  res->slip = k64_vec3_dot(v->vel, v->right);
}

void k64_veh_sim_update(k64_veh_sim_t *v, const k64_veh_input_t *in, float dt, k64_veh_result_t *res) {
  *res = (k64_veh_result_t){ 0 };
  axes(v);
  // ground under each wheel, once per update
  float reach = v->rest + v->wheel_r + 0.4f;
  for (int i = 0; i < 4; i++) {
    k64_vec3_t m = k64_veh_sim_point(v, v->wheel[i]);
    k64_vec3_t from = k64_vec3_add(m, k64_vec3_scale(v->up, 0.5f)), to = k64_vec3_sub(m, k64_vec3_scale(v->up, reach));
    k64_col_hit_t hit;
    v->gv[i] = v->ray && v->ray(v->user, from, to, &hit);
    if (v->gv[i]) {
      v->gp[i] = k64_vec3_lerp(from, to, hit.t);
      v->gn[i] = hit.normal;
    }
  }
  s32 n = (s32)(dt * 120.f + 0.999f);
  if (n < 1) n = 1;
  for (s32 i = 0; i < n; i++) step(v, in, dt / (float)n, res);
}
