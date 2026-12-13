// kestrel64-sdk — spring arm camera: orbits a pivot above the target on a boom. A sphere is swept from the pivot to
// the wanted eye; a hit shortens the boom at once (the lens never sits inside a wall), and when the way clears the
// boom grows back through a critically damped spring (no pop). The pivot is smoothed too. Yaw / pitch from the look
// input; `heading` mode (auto_yaw > 0) swings the yaw behind a heading when there is no look input.
#pragma once
#include "core.h"

// Swept sphere callback: true + hit fraction *t (0..1 from -> to, of the sphere's centre travel).
typedef bool (*k64_cam_sweep_fn)(void *user, k64_vec3_t from, k64_vec3_t to, float radius, float *t);

typedef struct {
  float yaw, pitch, dist;
  float turn_speed, pitch_speed, pitch_min, pitch_max;
  float height;                  // pivot above the target
  float follow;                  // pivot smoothing time (s)
  float stiff;                   // boom growth: 1 / time constant (1/s), higher = faster back out
  float radius;                  // sphere radius of the sweep (distance kept off walls)
  float dist_min;                // the boom never gets shorter than this
  float auto_yaw;                // rad/s swing behind `heading` while the look input is idle (0 = off)
  float fov;
  k64_cam_sweep_fn sweep;        // optional collision
  void *sweep_user;
  k64_vec3_t _pivot, _pv;
  float _len, _lv;               // current boom length / its spring velocity
  u32 pulled;                    // updates where geometry shortened the boom
  bool _started;
} k64_cam_spring_t;

// Zeroes *c and sets the defaults (dist 5, pitch -20 deg, height 1.4, radius 0.25, stiff 6, fov 60 deg).
void k64_cam_spring_init(k64_cam_spring_t *c);
// heading: character yaw (used when auto_yaw > 0). `in` may be NULL. The first call snaps.
void k64_cam_spring_update(k64_cam_spring_t *c, k64_vec3_t target, float heading, const k64_cam_input_t *in, float dt,
                           k64_view_t *out);
