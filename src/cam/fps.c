// kestrel64-sdk — first person camera (see k64/cam/fps.h).
#include <k64/cam/fps.h>

#define DEG (K64_PI / 180.f)

void k64_cam_fps_init(k64_cam_fps_t *c) {
  *c = (k64_cam_fps_t){ 0 };
  c->turn_speed = 2.6f;
  c->pitch_speed = 1.8f;
  c->pitch_min = -75.f * DEG;
  c->pitch_max = 75.f * DEG;
  c->height = 1.6f;
  c->step_time = 0.08f;
  c->bob_amp = 0.04f;
  c->bob_rate = 0.55f;
  c->fov = 70.f * DEG;
}

void k64_cam_fps_update(k64_cam_fps_t *c, k64_vec3_t feet, float speed, const k64_cam_input_t *in, float dt,
                        k64_view_t *out) {
  if (in) {
    c->yaw = k64_wrap_angle(c->yaw + in->look_x * c->turn_speed * dt);
    c->pitch = k64_clampf(c->pitch + in->look_y * c->pitch_speed * dt, c->pitch_min, c->pitch_max);
  }
  float y = feet.y + c->height;
  if (!c->_started) {
    c->_y = y;
    c->_yv = 0.f;
    c->_started = true;
  } else {
    c->_y = k64_smooth(c->_y, y, &c->_yv, c->step_time, dt);   // only vertical: steps, landings
  }
  float walk = k64_clampf(speed * 0.25f, 0.f, 1.f);            // full bob from 4 units/s
  c->_bob += speed * dt * c->bob_rate * 2.f * K64_PI;
  if (c->_bob > 2.f * K64_PI) c->_bob -= 2.f * K64_PI;
  out->eye = (k64_vec3_t){ feet.x, c->_y + c->bob_amp * walk * k64_sinf(c->_bob), feet.z };
  out->at = k64_vec3_add(out->eye, k64_cam_dir(c->yaw, c->pitch));
  out->up = (k64_vec3_t){ 0.f, 1.f, 0.f };
  out->fov = c->fov;
}
