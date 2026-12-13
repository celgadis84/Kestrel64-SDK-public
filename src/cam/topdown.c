// kestrel64-sdk — top-down / isometric camera (see k64/cam/topdown.h).
#include <k64/cam/topdown.h>

#define DEG (K64_PI / 180.f)

void k64_cam_topdown_init(k64_cam_topdown_t *c, bool iso) {
  *c = (k64_cam_topdown_t){ 0 };
  c->follow = 0.25f;
  if (iso) {                               // narrow FOV from further away: close to parallel
    c->yaw = 45.f * DEG;
    c->pitch = -35.f * DEG;
    c->dist = 24.f;
    c->fov = 28.f * DEG;
  } else {
    c->pitch = -65.f * DEG;
    c->dist = 14.f;
    c->fov = 50.f * DEG;
  }
}

void k64_cam_topdown_update(k64_cam_topdown_t *c, k64_vec3_t target, const k64_cam_input_t *in, float dt, k64_view_t *out) {
  if (in && c->turn_speed > 0.f) c->yaw = k64_wrap_angle(c->yaw + in->look_x * c->turn_speed * dt);
  if (!c->_started) {
    c->_pivot = target;
    c->_pv = (k64_vec3_t){ 0 };
    c->_started = true;
  } else {
    c->_pivot = k64_smooth3(c->_pivot, target, &c->_pv, c->follow, dt);
  }
  out->eye = k64_vec3_sub(c->_pivot, k64_vec3_scale(k64_cam_dir(c->yaw, c->pitch), c->dist));
  out->at = c->_pivot;
  out->up = (k64_vec3_t){ 0.f, 1.f, 0.f };
  out->fov = c->fov;
}
