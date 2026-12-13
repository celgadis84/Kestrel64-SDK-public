// kestrel64-sdk — vehicle chase camera (see k64/cam/chase.h).
#include <k64/cam/chase.h>

#define DEG (K64_PI / 180.f)

void k64_cam_chase_init(k64_cam_chase_t *c) {
  *c = (k64_cam_chase_t){ 0 };
  c->dist = 6.f;
  c->height = 1.2f;
  c->pitch = -12.f * DEG;
  c->follow = 0.06f;
  c->yaw_lag = 0.35f;
  c->look_ahead = 4.f;
  c->fov = 65.f * DEG;
  c->fov_speed = 0.6f * DEG;               // +0.6 deg per unit/s
  c->fov_add_max = 25.f * DEG;
  c->dist_min = 1.5f;
  c->radius = 0.3f;
}

void k64_cam_chase_update(k64_cam_chase_t *c, k64_vec3_t target, float heading, float speed, float dt, k64_view_t *out) {
  k64_vec3_t goal = { target.x, target.y + c->height, target.z };
  float fov_goal = c->fov + k64_clampf(c->fov_speed * speed, 0.f, c->fov_add_max);
  if (!c->_started) {
    c->_pivot = goal;
    c->_pv = (k64_vec3_t){ 0 };
    c->_yaw = heading;
    c->_yv = 0.f;
    c->_fov = fov_goal;
    c->_fv = 0.f;
    c->_dist = c->dist;
    c->_dv = 0.f;
    c->_started = true;
  } else {
    c->_pivot = k64_smooth3(c->_pivot, goal, &c->_pv, c->follow, dt);
    c->_yaw = k64_smooth_angle(c->_yaw, heading, &c->_yv, c->yaw_lag, dt);
    c->_fov = k64_smooth(c->_fov, fov_goal, &c->_fv, 0.4f, dt);
  }
  // a wall between the pivot and the eye pulls the eye in at once; it eases back out
  k64_vec3_t d = k64_cam_dir(c->_yaw, c->pitch);
  float want = c->dist, t;
  if (c->ray && c->ray(c->ray_user, c->_pivot, k64_vec3_sub(c->_pivot, k64_vec3_scale(d, c->dist)), &t)) {
    want = c->dist * t - c->radius;
    if (want < c->dist_min) want = c->dist_min;
  }
  if (want < c->_dist) {
    c->_dist = want;
    c->_dv = 0.f;
  } else {
    c->_dist = k64_smooth(c->_dist, want, &c->_dv, 0.35f, dt);
  }
  out->eye = k64_vec3_sub(c->_pivot, k64_vec3_scale(d, c->_dist));
  out->at = k64_vec3_add(c->_pivot, k64_vec3_scale(k64_yaw_forward(c->_yaw), c->look_ahead));
  out->up = (k64_vec3_t){ 0.f, 1.f, 0.f };
  out->fov = c->_fov;
}
