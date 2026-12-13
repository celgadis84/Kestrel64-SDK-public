// kestrel64-sdk — spring arm camera (see k64/cam/spring.h).
#include <k64/cam/spring.h>

#define DEG (K64_PI / 180.f)

void k64_cam_spring_init(k64_cam_spring_t *c) {
  *c = (k64_cam_spring_t){ 0 };
  c->pitch = -20.f * DEG;
  c->dist = 5.f;
  c->turn_speed = 2.2f;
  c->pitch_speed = 1.5f;
  c->pitch_min = -75.f * DEG;
  c->pitch_max = 60.f * DEG;
  c->height = 1.4f;
  c->follow = 0.08f;
  c->stiff = 6.f;
  c->radius = 0.25f;
  c->dist_min = 0.6f;
  c->fov = 60.f * DEG;
}

void k64_cam_spring_update(k64_cam_spring_t *c, k64_vec3_t target, float heading, const k64_cam_input_t *in, float dt,
                           k64_view_t *out) {
  bool looking = false;
  if (in) {
    c->yaw += in->look_x * c->turn_speed * dt;
    c->pitch = k64_clampf(c->pitch + in->look_y * c->pitch_speed * dt, c->pitch_min, c->pitch_max);
    looking = k64_fabsf(in->look_x) > 0.05f || k64_fabsf(in->look_y) > 0.05f;
  }
  if (!looking && c->auto_yaw > 0.f) {
    float d = k64_wrap_angle(heading - c->yaw), s = c->auto_yaw * dt;
    c->yaw += d > s ? s : (d < -s ? -s : d);
  }
  c->yaw = k64_wrap_angle(c->yaw);
  k64_vec3_t goal = { target.x, target.y + c->height, target.z };
  if (!c->_started) {
    c->_pivot = goal;
    c->_pv = (k64_vec3_t){ 0 };
    c->_len = c->dist;
    c->_lv = 0.f;
    c->_started = true;
  } else {
    c->_pivot = k64_smooth3(c->_pivot, goal, &c->_pv, c->follow, dt);
  }
  k64_vec3_t dir = k64_vec3_scale(k64_cam_dir(c->yaw, c->pitch), -1.f);   // pivot -> eye
  k64_vec3_t want = k64_vec3_add(c->_pivot, k64_vec3_scale(dir, c->dist));
  float len = c->dist, t;
  if (c->sweep && c->sweep(c->sweep_user, c->_pivot, want, c->radius, &t)) {
    len = c->dist * t;
    if (len < c->dist_min) len = c->dist_min;
    c->pulled++;
  }
  if (len < c->_len) {                       // in at once, the velocity is dropped
    c->_len = len;
    c->_lv = 0.f;
  } else {
    c->_len = k64_smooth(c->_len, len, &c->_lv, 1.f / (c->stiff > 0.1f ? c->stiff : 0.1f), dt);
  }
  out->eye = k64_vec3_add(c->_pivot, k64_vec3_scale(dir, c->_len));
  out->at = c->_pivot;
  out->up = (k64_vec3_t){ 0.f, 1.f, 0.f };
  out->fov = c->fov;
}
