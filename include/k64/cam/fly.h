// kestrel64-sdk — free fly camera (debug, editors, photo mode).
#pragma once
#include "core.h"

typedef struct {
  k64_vec3_t pos;
  float yaw, pitch, speed, turn_speed, pitch_speed, fov;
} k64_cam_fly_t;

// Starts at `pos` looking down -Z; speed 6 units/s, turn 2 rad/s, pitch 1.5 rad/s, fov 65 deg.
void k64_cam_fly_init(k64_cam_fly_t *c, k64_vec3_t pos);
// `in` may be NULL (holds the pose). look_x/look_y turn, move_x/y/z fly (right, world up, along the
// view direction) at `speed` units/s; pitch is clamped to +-85 deg.
void k64_cam_fly_update(k64_cam_fly_t *c, const k64_cam_input_t *in, float dt, k64_view_t *out);
