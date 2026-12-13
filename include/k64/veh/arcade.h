// kestrel64-sdk — arcade car (Ridge Racer style). Not a rigid body solver: a car-shaped set of
// helpers tuned for feel, cheap enough for a full grid of AI cars.
//   - Each wheel casts a ray down the body's up axis; a spring + damper per wheel pushes the
//     body up, and the per-wheel forces pitch and roll it (dive, squat, body roll).
//   - On the ground: engine / brake along the heading, lateral grip pulls the sideways speed to
//     zero (much less with the handbrake = drift), yaw follows a bicycle model with a lag.
//   - Two body spheres (front, rear) are pushed out of walls; the speed into the wall is
//     removed with a little bounce and scrape.
// Pitch > 0 = nose up, roll > 0 = right side down. Shared types: k64/veh/core.h.
#pragma once
#include "core.h"

typedef struct {
  // tuning (k64_veh_arcade_init sets a sporty hatchback)
  k64_vec3_t wheel[4];           // mounts in body space: FL, FR, RL, RR
  float wheel_r, rest;           // wheel radius, suspension travel
  float spring, damper;          // per wheel, as accelerations (m/s^2 per m, per m/s)
  float pitch_gain, roll_gain, ang_damp;
  float engine, brake, reverse, max_speed, drag, roll_drag;
  float steer_max, steer_speed;  // radians, radians per second
  float wheelbase, yaw_resp;     // bicycle model, yaw rate response (1/s)
  float grip, drift_grip;        // lateral speed decay (1/s), normal / handbrake
  float body_r, body_h, body_z;  // wall spheres: radius, height above origin, +-z offset
  float bounce;                  // wall restitution
  float gravity;
  k64_veh_ray_fn ray;
  k64_veh_push_fn push;
  void *user;
  // state
  k64_vec3_t pos, vel;           // body origin (wheel mount plane), world velocity
  float yaw, pitch, roll;
  float yaw_rate, pitch_rate, roll_rate, steer;
  float comp[4];                 // suspension compression per wheel
  bool grounded[4];
  k64_vec3_t fwd, right, up;     // body axes after the last update
} k64_veh_arcade_t;

// Zeroes *v, sets the hatchback tuning and places the car at `pos` with heading `yaw` (rad).
void k64_veh_arcade_init(k64_veh_arcade_t *v, k64_vec3_t pos, float yaw);
// Advances dt (split internally in steps of at most 1/60 s).
void k64_veh_arcade_update(k64_veh_arcade_t *v, const k64_veh_input_t *in, float dt, k64_veh_result_t *res);
// Body-space point to world.
k64_vec3_t k64_veh_arcade_point(const k64_veh_arcade_t *v, k64_vec3_t local);
// Wheel centre in world space (follows the suspension), for drawing.
k64_vec3_t k64_veh_arcade_wheel_pos(const k64_veh_arcade_t *v, int i);
// Car against car (equal mass): separates the body spheres and exchanges the speed along the
// contact. Returns the impact speed (0 = no contact).
float k64_veh_arcade_collide(k64_veh_arcade_t *a, k64_veh_arcade_t *b);
