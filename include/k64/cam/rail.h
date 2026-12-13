// kestrel64-sdk — rail camera: the camera rides a Catmull-Rom path and its position along it
// follows the target's projection on the path (corridors, on-rails shooters, cinematic follow).
// For a timed path (cutscene) call k64_spline_eval with the time instead.
#pragma once
#include "core.h"

typedef struct {
  const k64_vec3_t *path;        // control points of the camera path
  u32 count;
  bool closed;
  float lead;                    // parameter offset ahead of the target's projection
  float follow, fov;
  k64_vec3_t look_offset;        // added to the target for the look point
  float u;                       // current path parameter (0..count-1, closed 0..count)
  float _uv;
  k64_vec3_t _at, _av;
  bool _started;
} k64_cam_rail_t;

// Zeroes *c; `path` (not copied, must outlive the camera) has `count` control points. Defaults:
// follow 0.2 s, fov 60 deg, look_offset (0,1,0).
void k64_cam_rail_init(k64_cam_rail_t *c, const k64_vec3_t *path, u32 count, bool closed);
// Projects the target on the path segments around the current parameter (local search, so a
// path that doubles back is followed in order).
void k64_cam_rail_update(k64_cam_rail_t *c, k64_vec3_t target, float dt, k64_view_t *out);
