// kestrel64-sdk — third person follow camera (see k64/cam/tps.h).
#include <k64/cam/tps.h>

#define DEG (K64_PI / 180.f)

void k64_cam_tps_init(k64_cam_tps_t *c) {
  *c = (k64_cam_tps_t){ 0 };
  c->pitch = -15.f * DEG;
  c->dist = 4.f;
  c->turn_speed = 2.6f;
  c->pitch_speed = 1.8f;
  c->pitch_min = -60.f * DEG;
  c->pitch_max = 50.f * DEG;
  c->height = 1.4f;
  c->follow = 0.12f;
  c->dist_min = 0.6f;
  c->radius = 0.2f;
  c->recenter_delay = 1.5f;
  c->recenter_time = 0.6f;
  c->fov = 65.f * DEG;
}

void k64_cam_tps_update(k64_cam_tps_t *c, k64_vec3_t target, float target_yaw, float speed,
                        const k64_cam_input_t *in, float dt, k64_view_t *out) {
  bool looking = false;
  if (in) {
    c->yaw = k64_wrap_angle(c->yaw + in->look_x * c->turn_speed * dt);
    c->pitch = k64_clampf(c->pitch + in->look_y * c->pitch_speed * dt, c->pitch_min, c->pitch_max);
    looking = k64_fabsf(in->look_x) > 0.05f || k64_fabsf(in->look_y) > 0.05f;
  }
  c->_idle = looking ? 0.f : c->_idle + dt;
  if (c->recenter_time > 0.f && c->_idle > c->recenter_delay && speed > 0.1f)
    c->yaw = k64_smooth_angle(c->yaw, target_yaw, &c->_yv, c->recenter_time, dt);
  else
    c->_yv = 0.f;

  k64_vec3_t goal = k64_vec3_add((k64_vec3_t){ target.x, target.y + c->height, target.z },
                                 k64_vec3_scale(k64_yaw_right(c->yaw), c->shoulder));
  if (!c->_started) {
    c->_pivot = goal;
    c->_pv = (k64_vec3_t){ 0 };
    c->_dist = c->dist;
    c->_dv = 0.f;
    c->_started = true;
  } else {
    c->_pivot = k64_smooth3(c->_pivot, goal, &c->_pv, c->follow, dt);
  }

  k64_vec3_t d = k64_cam_dir(c->yaw, c->pitch);
  float want = c->dist, t;
  if (c->ray && c->ray(c->ray_user, c->_pivot, k64_vec3_sub(c->_pivot, k64_vec3_scale(d, c->dist)), &t)) {
    want = c->dist * t - c->radius;
    if (want < c->dist_min) want = c->dist_min;
  }
  if (want < c->_dist) {                   // a wall came between: pull in at once
    c->_dist = want;
    c->_dv = 0.f;
  } else {                                 // ease back out
    c->_dist = k64_smooth(c->_dist, want, &c->_dv, 0.35f, dt);
  }
  out->eye = k64_vec3_sub(c->_pivot, k64_vec3_scale(d, c->_dist));
  out->at = c->_pivot;
  out->up = (k64_vec3_t){ 0.f, 1.f, 0.f };
  out->fov = c->fov;
}
