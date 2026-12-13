// kestrel64-sdk — chase camera for vehicles: spring arm behind the heading, looks ahead of the
// vehicle, FOV widens with speed.
#pragma once
#include "core.h"

typedef struct {
  float dist, height, pitch;
  float follow, yaw_lag;         // position / heading lag
  float look_ahead;
  float fov, fov_speed, fov_add_max;   // fov + min(fov_speed * speed, fov_add_max)
  k64_cam_ray_fn ray;            // optional collision: pulls the eye in front of walls
  void *ray_user;
  float dist_min, radius;        // pull-in floor; distance kept off the hit point
  float _yaw, _yv, _fov, _fv, _dist, _dv;
  k64_vec3_t _pivot, _pv;
  bool _started;
} k64_cam_chase_t;

// Zeroes *c and sets the defaults (dist 6, height 1.2, pitch -12 deg, fov 65 deg, no ray callback).
void k64_cam_chase_init(k64_cam_chase_t *c);
// target: vehicle position; heading: yaw (rad) the arm trails behind and the look point leads;
// speed: units/s, widens the fov. The first call snaps to the target; later ones are smoothed.
// A hit from `ray` pulls the eye in at once (down to dist_min); it eases back out.
void k64_cam_chase_update(k64_cam_chase_t *c, k64_vec3_t target, float heading, float speed, float dt, k64_view_t *out);
