// kestrel64-sdk — top-down / isometric camera: fixed pitch from above (strategy, twin-stick,
// isometric RPG), follows the target with lag, optional rotation on the look input.
#pragma once
#include "core.h"

typedef struct {
  float yaw, pitch, dist;        // iso preset: yaw 45 deg, pitch -35 deg
  float turn_speed;              // look_x rotates the view; 0 = fixed
  float follow, fov;
  k64_vec3_t _pivot, _pv;
  bool _started;
} k64_cam_topdown_t;

// iso: true = isometric preset (yaw 45, pitch -35 deg, dist 24, fov 28 deg); false = steeper view
// (pitch -65 deg, dist 14, fov 50 deg). turn_speed starts at 0 (no rotation).
void k64_cam_topdown_init(k64_cam_topdown_t *c, bool iso);
// target: world position followed with lag. `in` may be NULL; in->look_x rotates when turn_speed > 0.
void k64_cam_topdown_update(k64_cam_topdown_t *c, k64_vec3_t target, const k64_cam_input_t *in, float dt, k64_view_t *out);
