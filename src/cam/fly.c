// kestrel64-sdk — free fly camera (see k64/cam/fly.h).
#include <k64/cam/fly.h>

#define DEG (K64_PI / 180.f)

void k64_cam_fly_init(k64_cam_fly_t *c, k64_vec3_t pos) {
  *c = (k64_cam_fly_t){ 0 };
  c->pos = pos;
  c->speed = 6.f;
  c->turn_speed = 2.f;
  c->pitch_speed = 1.5f;
  c->fov = 65.f * DEG;
}

void k64_cam_fly_update(k64_cam_fly_t *c, const k64_cam_input_t *in, float dt, k64_view_t *out) {
  if (in) {
    c->yaw = k64_wrap_angle(c->yaw + in->look_x * c->turn_speed * dt);
    c->pitch = k64_clampf(c->pitch + in->look_y * c->pitch_speed * dt, -85.f * DEG, 85.f * DEG);
    float s = c->speed * dt;
    k64_vec3_t d = k64_cam_dir(c->yaw, c->pitch), r = k64_yaw_right(c->yaw);
    c->pos = k64_vec3_add(c->pos, k64_vec3_add(k64_vec3_scale(r, in->move_x * s), k64_vec3_scale(d, in->move_z * s)));
    c->pos.y += in->move_y * s;
  }
  out->eye = c->pos;
  out->at = k64_vec3_add(c->pos, k64_cam_dir(c->yaw, c->pitch));
  out->up = (k64_vec3_t){ 0.f, 1.f, 0.f };
  out->fov = c->fov;
}
