// kestrel64-sdk — third person follow camera: orbits a pivot above the character, optional
// over-the-shoulder offset, pulled in by a ray callback so walls never hide the character
// (snaps in, eases back out), re-centres behind the character after some idle time.
#pragma once
#include "core.h"

typedef struct {
  float yaw, pitch, dist;
  float turn_speed, pitch_speed, pitch_min, pitch_max;
  float height;                  // pivot above the target
  float shoulder;                // pivot offset to the camera's right, 0 = centred
  float follow;                  // pivot smoothing
  float dist_min, radius;        // pull-in floor; distance kept off the hit point
  float recenter_delay, recenter_time;   // idle seconds before re-centring; 0 time = off
  float fov;
  k64_cam_ray_fn ray;            // optional collision
  void *ray_user;
  k64_vec3_t _pivot, _pv;
  float _dist, _dv, _yv, _idle;
  bool _started;
} k64_cam_tps_t;

// Zeroes *c and sets the defaults (dist 4, height 1.4, pitch -15 deg, fov 65 deg, recentre after
// 1.5 s idle over 0.6 s, no ray callback, shoulder 0).
void k64_cam_tps_init(k64_cam_tps_t *c);
// target_yaw: character heading (re-centring); speed: re-centre only while it moves.
void k64_cam_tps_update(k64_cam_tps_t *c, k64_vec3_t target, float target_yaw, float speed,
                        const k64_cam_input_t *in, float dt, k64_view_t *out);
