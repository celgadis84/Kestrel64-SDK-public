// kestrel64-sdk — orbit / inspect camera: turns around a point, zooms, optional idle spin
// (turntable, model viewers, menus).
#pragma once
#include "core.h"

typedef struct {
  float yaw, pitch, dist;
  float turn_speed, pitch_speed, pitch_min, pitch_max;
  float dist_min, dist_max, zoom_speed;   // zoom: relative change per second at full input
  float height, follow, fov;
  float spin;                    // rad/s while there is no look input
  k64_vec3_t _pivot, _pv;
  float _dist, _dv;
  bool _started;
} k64_cam_orbit_t;

// Zeroes *c and sets the defaults (pitch -25 deg, dist 6 in 1.5..20, height 0.5, fov 55 deg, spin 0).
void k64_cam_orbit_init(k64_cam_orbit_t *c);
// target: point to circle (pivot = target + height, smoothed). `in` may be NULL; look_x/y turn,
// zoom scales dist. While look input is idle the yaw advances by `spin` rad/s.
void k64_cam_orbit_update(k64_cam_orbit_t *c, k64_vec3_t target, const k64_cam_input_t *in, float dt, k64_view_t *out);
