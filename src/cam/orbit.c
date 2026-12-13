// kestrel64-sdk — orbit / inspect camera (see k64/cam/orbit.h).
#include <k64/cam/orbit.h>

#define DEG (K64_PI / 180.f)

void k64_cam_orbit_init(k64_cam_orbit_t *c) {
  *c = (k64_cam_orbit_t){ 0 };
  c->pitch = -25.f * DEG;
  c->dist = 6.f;
  c->turn_speed = 2.f;
  c->pitch_speed = 1.5f;
  c->pitch_min = -85.f * DEG;
  c->pitch_max = 85.f * DEG;
  c->dist_min = 1.5f;
  c->dist_max = 20.f;
  c->zoom_speed = 1.5f;
  c->height = 0.5f;
  c->follow = 0.15f;
  c->fov = 55.f * DEG;
}

void k64_cam_orbit_update(k64_cam_orbit_t *c, k64_vec3_t target, const k64_cam_input_t *in, float dt, k64_view_t *out) {
  bool looking = false;
  if (in) {
    c->yaw += in->look_x * c->turn_speed * dt;
    c->pitch = k64_clampf(c->pitch + in->look_y * c->pitch_speed * dt, c->pitch_min, c->pitch_max);
    c->dist = k64_clampf(c->dist * (1.f - in->zoom * c->zoom_speed * dt), c->dist_min, c->dist_max);
    looking = k64_fabsf(in->look_x) > 0.05f || k64_fabsf(in->look_y) > 0.05f;
  }
  if (!looking) c->yaw += c->spin * dt;
  c->yaw = k64_wrap_angle(c->yaw);
  k64_vec3_t goal = { target.x, target.y + c->height, target.z };
  if (!c->_started) {
    c->_pivot = goal;
    c->_pv = (k64_vec3_t){ 0 };
    c->_dist = c->dist;
    c->_dv = 0.f;
    c->_started = true;
  } else {
    c->_pivot = k64_smooth3(c->_pivot, goal, &c->_pv, c->follow, dt);
    c->_dist = k64_smooth(c->_dist, c->dist, &c->_dv, 0.15f, dt);
  }
  out->eye = k64_vec3_sub(c->_pivot, k64_vec3_scale(k64_cam_dir(c->yaw, c->pitch), c->_dist));
  out->at = c->_pivot;
  out->up = (k64_vec3_t){ 0.f, 1.f, 0.f };
  out->fov = c->fov;
}
