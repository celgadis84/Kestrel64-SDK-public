// kestrel64-sdk — simulation car (Gran Turismo style): a rigid body on four suspended wheels
// with a tyre slip model and a drivetrain.
//   - Body: mass, diagonal inertia (body axes), quaternion orientation, world angular velocity.
//   - Suspension: per wheel spring + damper + bump stop, anti-roll bars per axle; the spring
//     force is the tyre's normal load (weight transfer under braking, power and cornering).
//   - Tyres: slip ratio (spinning wheels) and slip angle (sideways) combined on one normalised
//     curve shaped like a magic formula: grip rises to a peak and falls off past it, so cars
//     understeer, oversteer, spin up, lock up and drift. Each wheel has its own spin speed; the
//     longitudinal tyre stiffness is integrated implicitly so 120 Hz steps stay stable.
//   - Drivetrain: torque curve, gearbox (automatic or manual with shift time), final drive,
//     front/rear torque split (RWD / FWD / AWD), limited slip differential, brake bias,
//     handbrake on the rear axle, engine braking, rev limiter.
//   - Aero: drag and downforce (split front / rear), rolling resistance.
//   - Walls: body spheres pushed out of the world with an impulse at the contact (spins the car).
// Ground under each wheel is ray cast once per update and used as a plane by the sub-steps.
// Body space: x right, y up, z forward; pos is the centre of mass. Shared types: k64/veh/core.h.
#pragma once
#include "core.h"

#define K64_SIM_GEARS 7          // reverse + 6

typedef struct {
  // tuning (k64_veh_sim_init sets a 1250 kg front engine, rear drive sports coupe)
  float mass;
  k64_vec3_t inertia;            // about right (pitch), up (yaw), forward (roll), kg m^2
  k64_vec3_t wheel[4];           // suspension mounts relative to the centre of mass: FL FR RL RR
  float wheel_r, wheel_inertia, rest;
  float spring[2], damper[2], arb[2];      // front, rear: N/m, N s/m, N/m
  float bump;                    // bump stop stiffness past full travel
  float mu, peak_slip, peak_angle, shape;  // tyre friction, slip ratio and angle at peak, curve
  float rpm_idle, rpm_max;
  float torque[8];               // Nm at rpm_idle .. rpm_max, evenly spaced
  float engine_brake;            // Nm per 1000 rpm off throttle
  float gear[K64_SIM_GEARS];     // [0] reverse (negative), [1..6]
  float final_drive, shift_time, up_rpm, down_rpm;
  bool automatic;
  float drive_front;             // torque to the front axle: 0 = RWD, 1 = FWD, 0.4 = AWD
  float lsd;                     // differential locking, Nm per rad/s of wheel speed difference
  float brake_torque, brake_front, handbrake_torque;
  bool tcs, abs;                 // driver aids: traction control cuts drive past the slip peak,
                                 // ABS eases a brake whose wheel locks (the handbrake is not)
  float steer_max, steer_speed, steer_speed_falloff;
  float drag, downforce, aero_front;       // N per (m/s)^2; aero_front = downforce share at front
  float roll_resist;
  float body_r, body_h, body_z;  // wall spheres
  float bounce, wall_friction;
  float gravity;
  k64_veh_ray_fn ray;
  k64_veh_push_fn push;
  void *user;
  // state
  k64_vec3_t pos, vel, avel;     // centre of mass, linear and angular (world) velocity
  k64_quat_t rot;
  k64_vec3_t right, up, fwd;
  float omega[4];                // wheel spin, rad/s
  float comp[4], load[4];        // suspension compression (m), tyre load (N)
  float slip_ratio[4], slip_angle[4];
  bool grounded[4];
  k64_vec3_t gp[4], gn[4];       // ground plane per wheel (from this update's rays)
  bool gv[4];
  float steer, rpm, shift_left, rev_hold;
  s8 gear_i;                     // 0 = reverse, 1..6
} k64_veh_sim_t;

// Zeroes *v, sets the coupe tuning and gears, places the car at `pos` with heading `yaw` (rad),
// in first gear.
void k64_veh_sim_init(k64_veh_sim_t *v, k64_vec3_t pos, float yaw);
// Advances dt in steps of at most 1/120 s.
void k64_veh_sim_update(k64_veh_sim_t *v, const k64_veh_input_t *in, float dt, k64_veh_result_t *res);
k64_vec3_t k64_veh_sim_point(const k64_veh_sim_t *v, k64_vec3_t local);
// Wheel centre in world space, for drawing; spin angle is up to the game (integrate omega).
k64_vec3_t k64_veh_sim_wheel_pos(const k64_veh_sim_t *v, int i);
float k64_veh_sim_speed_kmh(const k64_veh_sim_t *v);
// Body matrix (rotation + position) for drawing; the model faces -Z like the rest of the SDK.
void k64_veh_sim_matrix(const k64_veh_sim_t *v, k64_mat4_t *m);
