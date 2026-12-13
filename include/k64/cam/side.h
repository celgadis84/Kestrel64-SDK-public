// kestrel64-sdk — 2.5D side scroller camera: looks down -Z, the pivot only moves when the target
// leaves a dead window, and shifts ahead in the direction the target runs.
#pragma once
#include "core.h"

typedef struct {
  float dist, height, pitch;
  float window_x, window_y;      // dead window half size around the pivot
  float look_ahead, ahead_time;  // shift toward where the target runs, its smoothing
  float follow, fov;
  k64_vec3_t _pivot, _pv, _goal;
  float _ahead, _av;
  bool _started;
} k64_cam_side_t;

// Zeroes *c and sets the defaults (dist 12, height 1, pitch -6 deg, window 1.5 x 1, fov 50 deg).
void k64_cam_side_init(k64_cam_side_t *c);
// vel_x: target speed along x (look-ahead direction).
void k64_cam_side_update(k64_cam_side_t *c, k64_vec3_t target, float vel_x, float dt, k64_view_t *out);
