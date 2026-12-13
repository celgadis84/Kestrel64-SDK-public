// kestrel64-sdk — cockpit / hood camera (see k64/cam/cockpit.h).
#include <k64/cam/cockpit.h>

#define DEG (K64_PI / 180.f)

void k64_cam_cockpit_init(k64_cam_cockpit_t *c) {
  *c = (k64_cam_cockpit_t){ 0 };
  c->offset = (k64_vec3_t){ 0.f, 1.1f, 0.3f };
  c->fov = 75.f * DEG;
  c->glance_max = 80.f * DEG;
  c->glance_time = 0.15f;
}

// Vehicle basis from yaw / pitch / roll (roll + raises the right side), eye at `offset` in it.
void k64_cam_cockpit_update(k64_cam_cockpit_t *c, k64_vec3_t pos, float yaw, float pitch, float roll,
                            const k64_cam_input_t *in, float dt, k64_view_t *out) {
  float want = in ? in->look_x * c->glance_max : 0.f;
  c->_glance = k64_smooth(c->_glance, want, &c->_gv, c->glance_time, dt);
  k64_vec3_t f = k64_cam_dir(yaw, pitch), r0 = k64_yaw_right(yaw);
  k64_vec3_t u0 = k64_vec3_cross(r0, f);
  float cr = k64_cosf(roll), sr = k64_sinf(roll);
  k64_vec3_t r = k64_vec3_add(k64_vec3_scale(r0, cr), k64_vec3_scale(u0, sr));
  k64_vec3_t u = k64_vec3_sub(k64_vec3_scale(u0, cr), k64_vec3_scale(r0, sr));
  k64_vec3_t eye = k64_vec3_add(pos, k64_vec3_add(k64_vec3_scale(r, c->offset.x),
                                                  k64_vec3_add(k64_vec3_scale(u, c->offset.y),
                                                               k64_vec3_scale(f, c->offset.z))));
  float cg = k64_cosf(c->_glance), sg = k64_sinf(c->_glance);   // head turn about the vehicle up
  out->eye = eye;
  out->at = k64_vec3_add(eye, k64_vec3_add(k64_vec3_scale(f, cg), k64_vec3_scale(r, sg)));
  out->up = u;
  out->fov = c->fov;
}
