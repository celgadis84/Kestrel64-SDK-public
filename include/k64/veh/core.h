// kestrel64-sdk — vehicle kits, shared part. Two car models, each its own module:
//   k64/veh/arcade.h  Ridge Racer style: tuned for feel, drift on the handbrake, cheap
//   k64/veh/sim.h     Gran Turismo style: rigid body, tyre slip model, engine / gearbox / diff
// (k64/vehicle.h pulls in both). Both reach the world only through the callbacks below, so any
// collision kit can back them (k64/col/mesh.h: k64_colmesh_hit_ray, k64_colmesh_sphere_push).
//
// Conventions: y up, ~1 m units, yaw 0 looks down -Z. Body space: x right, y up, z forward.
#pragma once
#include "../col/core.h"

// Ground ray for a wheel; hit->normal must face up out of the ground.
typedef bool (*k64_veh_ray_fn)(void *user, k64_vec3_t from, k64_vec3_t to, k64_col_hit_t *hit);
// Pushes a body sphere out of the world: *push = displacement out of the contact.
typedef bool (*k64_veh_push_fn)(void *user, k64_vec3_t center, float radius, k64_vec3_t *push);

typedef struct {
  float throttle, brake;         // 0..1 (arcade / automatic: holding brake at a stop reverses)
  float steer;                   // -1..1, + = right
  bool handbrake;
  s8 shift;                      // manual gearbox: +1 up, -1 down this frame
} k64_veh_input_t;

typedef struct {
  u8 wheels;                     // wheels on the ground
  bool wall;
  float speed;                   // along the heading, m/s
  float slip;                    // sideways speed at the body, m/s (skids, squeal)
  float impact;                  // hardest wall / car impact this update, m/s
} k64_veh_result_t;

// Body-space point (x right, y up, z forward) to world.
K64_INLINE k64_vec3_t k64_veh_to_world(k64_vec3_t pos, k64_vec3_t right, k64_vec3_t up, k64_vec3_t fwd, k64_vec3_t l) {
  return (k64_vec3_t){ pos.x + right.x * l.x + up.x * l.y + fwd.x * l.z, pos.y + right.y * l.x + up.y * l.y + fwd.y * l.z,
                       pos.z + right.z * l.x + up.z * l.y + fwd.z * l.z };
}
