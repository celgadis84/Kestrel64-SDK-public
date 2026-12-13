// kestrel64-sdk — 2.5D side scroller camera (see k64/cam/side.h).
#include <k64/cam/side.h>

#define DEG (K64_PI / 180.f)

void k64_cam_side_init(k64_cam_side_t *c) {
  *c = (k64_cam_side_t){ 0 };
  c->dist = 12.f;
  c->height = 1.f;
  c->pitch = -6.f * DEG;
  c->window_x = 1.5f;
  c->window_y = 1.f;
  c->look_ahead = 1.5f;
  c->ahead_time = 0.5f;
  c->follow = 0.2f;
  c->fov = 50.f * DEG;
}

void k64_cam_side_update(k64_cam_side_t *c, k64_vec3_t target, float vel_x, float dt, k64_view_t *out) {
  float ty = target.y + c->height;
  if (!c->_started) {
    c->_goal = (k64_vec3_t){ target.x, ty, target.z };
    c->_pivot = c->_goal;
    c->_pv = (k64_vec3_t){ 0 };
    c->_started = true;
  } else {                                 // move the goal only when the target leaves the window
    if (target.x > c->_goal.x + c->window_x) c->_goal.x = target.x - c->window_x;
    if (target.x < c->_goal.x - c->window_x) c->_goal.x = target.x + c->window_x;
    if (ty > c->_goal.y + c->window_y) c->_goal.y = ty - c->window_y;
    if (ty < c->_goal.y - c->window_y) c->_goal.y = ty + c->window_y;
    c->_goal.z = target.z;
    c->_pivot = k64_smooth3(c->_pivot, c->_goal, &c->_pv, c->follow, dt);
  }
  // look ahead where the target runs; standing still keeps the last side
  float ahead = vel_x > 0.5f ? c->look_ahead : vel_x < -0.5f ? -c->look_ahead : c->_ahead;
  if (vel_x > 0.5f || vel_x < -0.5f) c->_ahead = k64_smooth(c->_ahead, ahead, &c->_av, c->ahead_time, dt);
  k64_vec3_t p = { c->_pivot.x + c->_ahead, c->_pivot.y, c->_pivot.z };
  out->eye = k64_vec3_sub(p, k64_vec3_scale(k64_cam_dir(0.f, c->pitch), c->dist));
  out->at = p;
  out->up = (k64_vec3_t){ 0.f, 1.f, 0.f };
  out->fov = c->fov;
}
