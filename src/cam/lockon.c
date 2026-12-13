// kestrel64-sdk — target lock camera (see k64/cam/lockon.h).
#include <k64/cam/lockon.h>

#define DEG (K64_PI / 180.f)

void k64_cam_lockon_init(k64_cam_lockon_t *c) {
  *c = (k64_cam_lockon_t){ 0 };
  c->dist = 4.f;
  c->height = 2.f;
  c->side = 1.f;
  c->frame = 0.4f;
  c->follow = 0.15f;
  c->fov = 60.f * DEG;
}

void k64_cam_lockon_update(k64_cam_lockon_t *c, k64_vec3_t player, k64_vec3_t enemy, float dt, k64_view_t *out) {
  k64_vec3_t back = k64_vec3_normalize((k64_vec3_t){ player.x - enemy.x, 0.f, player.z - enemy.z });
  if (back.x == 0.f && back.z == 0.f) back = (k64_vec3_t){ 0.f, 0.f, 1.f };
  k64_vec3_t right = { back.z, 0.f, -back.x };   // right of the forward (-back) direction
  k64_vec3_t eye = k64_vec3_add(player, k64_vec3_add(k64_vec3_scale(back, c->dist), k64_vec3_scale(right, c->side)));
  eye.y += c->height;
  k64_vec3_t at = k64_vec3_lerp(player, enemy, c->frame);
  at.y += c->height * 0.4f;
  if (!c->_started) {
    c->_eye = eye;
    c->_at = at;
    c->_ev = c->_av = (k64_vec3_t){ 0 };
    c->_started = true;
  } else {
    c->_eye = k64_smooth3(c->_eye, eye, &c->_ev, c->follow, dt);
    c->_at = k64_smooth3(c->_at, at, &c->_av, c->follow, dt);
  }
  out->eye = c->_eye;
  out->at = c->_at;
  out->up = (k64_vec3_t){ 0.f, 1.f, 0.f };
  out->fov = c->fov;
}
