// kestrel64-sdk — fixed camera spots (see k64/cam/fixed.h).
#include <k64/cam/fixed.h>

#define DEG (K64_PI / 180.f)

void k64_cam_fixed_init(k64_cam_fixed_t *c, const k64_cam_spot_t *spots, u32 count) {
  *c = (k64_cam_fixed_t){ 0 };
  c->spots = spots;
  c->count = count;
  c->blend = 0.5f;
  c->track_time = 0.2f;
}

static bool inside(const k64_cam_spot_t *s, k64_vec3_t p) {
  return p.x >= s->lo.x && p.x <= s->hi.x && p.y >= s->lo.y && p.y <= s->hi.y && p.z >= s->lo.z && p.z <= s->hi.z;
}

void k64_cam_fixed_update(k64_cam_fixed_t *c, k64_vec3_t target, float dt, k64_view_t *out) {
  if (!c->count) return;
  if (c->cur >= c->count || !inside(&c->spots[c->cur], target)) {
    for (u32 i = 0; i < c->count; i++) {
      if (i == c->cur || !inside(&c->spots[i], target)) continue;
      if (c->_started && c->blend > 0.f) k64_cam_blend_start(&c->_b, &c->_last, c->blend);
      c->cur = i;
      c->_at = c->spots[i].track ? target : c->spots[i].look;   // the new spot frames at once
      c->_av = (k64_vec3_t){ 0 };
      break;
    }
    if (c->cur >= c->count) c->cur = 0;
  }
  const k64_cam_spot_t *s = &c->spots[c->cur];
  k64_vec3_t goal = s->track ? target : s->look;
  if (!c->_started) {
    c->_at = goal;
    c->_av = (k64_vec3_t){ 0 };
    c->_started = true;
  } else {
    c->_at = k64_smooth3(c->_at, goal, &c->_av, c->track_time, dt);
  }
  out->eye = s->pos;
  out->at = c->_at;
  out->up = (k64_vec3_t){ 0.f, 1.f, 0.f };
  out->fov = s->fov > 0.f ? s->fov : 60.f * DEG;
  k64_cam_blend_apply(&c->_b, out, dt);
  c->_last = *out;
}
