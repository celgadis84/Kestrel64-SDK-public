// kestrel64-sdk — first person camera: eye at the head, yaw/pitch look, head bob, smoothed steps.
#pragma once
#include "core.h"

typedef struct {
  float yaw, pitch;
  float turn_speed, pitch_speed, pitch_min, pitch_max;   // rad/s at full input; limits
  float height, step_time;       // eye above the feet; vertical smoothing (stairs, landings)
  float bob_amp, bob_rate;       // head bob amplitude, cycles per unit walked
  float fov;
  float _bob, _y, _yv;
  bool _started;
} k64_cam_fps_t;

// Zeroes *c and sets the defaults (height 1.6, pitch +-75 deg, fov 70 deg, bob 0.04).
void k64_cam_fps_init(k64_cam_fps_t *c);
// feet: player position; speed: ground speed (bob).
void k64_cam_fps_update(k64_cam_fps_t *c, k64_vec3_t feet, float speed, const k64_cam_input_t *in, float dt,
                        k64_view_t *out);
