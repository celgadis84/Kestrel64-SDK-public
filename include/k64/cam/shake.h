// kestrel64-sdk — trauma camera shake, applied on top of any camera's view. Hits and explosions
// add trauma (0..1, clamped); the offset scales with trauma^2 and trauma decays linearly.
// Deterministic (sum of sines, no random state).
#pragma once
#include "core.h"

typedef struct {
  float trauma, decay;           // decay per second
  float max_angle, max_offset;   // radians / units at trauma 1
  float freq;                    // Hz
  float _t;
} k64_cam_shake_t;

// Zeroes *s and sets the defaults (decay 1.2/s, max_angle 4 deg, max_offset 0.08, freq 18 Hz).
void k64_cam_shake_init(k64_cam_shake_t *s);
// Adds `amount` of trauma, clamped to 0..1.
void k64_cam_shake_add(k64_cam_shake_t *s, float amount);
// Call once per frame after the camera update: jitters *v (eye, look point, up) by the current
// trauma and decays it by decay * dt. Does nothing at zero trauma.
void k64_cam_shake_apply(k64_cam_shake_t *s, k64_view_t *v, float dt);
