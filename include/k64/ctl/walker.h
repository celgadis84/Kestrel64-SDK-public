// kestrel64-sdk — generic 3D character walker: an upright capsule on a triangle mesh (k64/col/mesh.h) driven by a
// wish direction. Not a platformer (no wall jumps, air jumps, ladders: use k64/ctl/platformer.h for that): it is
// the plain "run, slide along walls, climb steps, stay on the ground, jump" controller of third-person games.
//
//   - walls: the move is slid along them (the velocity into the wall is dropped), several walls / corners work;
//   - steps: ledges up to `step` above the feet are climbed without jumping (mover.step);
//   - slopes: floors steeper than the slope limit are not walkable: they push sideways like walls and the
//     character slides down them with gravity (limit = mover.slope_cos, set with k64_walker_slope_deg);
//   - ground snap: going down stairs / ramps the feet stay glued to the floor up to `snap` (no hopping);
//   - jump: speed `jump_speed`, allowed on the ground and `coyote` seconds after leaving it;
//   - moving platforms: standing on a kinematic body of the mesh (k64_colmesh_kin) carries the character with its
//     motion and yaw (done by k64_colmesh_move; the body stood on is mv.ride);
//   - ledge grab (optional, `ledge_reach` > 0): falling against a wall with the wish into it and a walkable top within
//     reach of the head hangs from it; `up` climbs onto the top, `down` lets go.
// Units: metres, seconds, y up, yaw 0 looks down -Z. Float only, no allocation, fixed dt recommended.
#pragma once
#include "../fmath.h"
#include "../col/mesh.h"

typedef struct {
  float speed;                   // top ground speed (m/s)
  float accel, decel;            // toward the wish / braking with no wish (m/s^2)
  float air_accel;               // horizontal acceleration in the air
  float gravity;                 // m/s^2 (positive)
  float jump_speed;              // launch speed (m/s)
  float max_fall;                // terminal speed (m/s)
  float coyote;                  // seconds a jump is still allowed after leaving the floor
  float fall_mul;                // gravity multiplier while falling (> 1: snappier)
  float ledge_reach;             // grab a ledge whose top is within this of the head (0 = off)
} k64_walker_params_t;

typedef struct {
  float move_x, move_z;          // wish on the world x / z axes, magnitude 0..1
  bool jump;                     // jump pressed this tick
  bool up, down;                 // ledge: climb / let go
} k64_walker_input_t;

enum {                           // k64_walker_t.events, cleared every update
  K64_WALKER_EV_JUMP = 1 << 0,
  K64_WALKER_EV_LAND = 1 << 1,
  K64_WALKER_EV_WALL = 1 << 2,   // pushed against a wall this tick
  K64_WALKER_EV_GRAB = 1 << 3,   // ledge grabbed
  K64_WALKER_EV_CLIMB = 1 << 4,  // ledge climbed (the feet are on top)
};

typedef struct {
  k64_walker_params_t p;
  k64_colmesh_mover_t mv;        // pos = feet; radius / height / step / snap / slope_cos
  k64_vec3_t vel;                // m/s
  k64_vec3_t ground_n, wall_n;   // last ground / wall normals (valid while ground / wall)
  bool ground, wall;
  bool ledge;                    // hanging from a ledge (ledge_pos = the edge point on the top)
  k64_vec3_t ledge_pos;
  float _coyote, _regrab;
  u32 events;
} k64_walker_t;

// Walk 4.5 m/s, accel 30, decel 40, air accel 12, gravity 22, jump 7.5 m/s, fall 30 m/s, coyote 0.1 s, fall_mul 1,
// no ledge grab.
void k64_walker_params_default(k64_walker_params_t *p);
// Capsule at `feet`. step 0.35, snap 0.4, slope 46 degrees.
void k64_walker_init(k64_walker_t *w, k64_vec3_t feet, float radius, float height);
// Steepest walkable slope (degrees).
void k64_walker_slope_deg(k64_walker_t *w, float deg);
// Teleport (velocity cleared).
void k64_walker_place(k64_walker_t *w, k64_vec3_t feet);
// One tick against the level mesh.
void k64_walker_update(k64_walker_t *w, k64_colmesh_t *mesh, const k64_walker_input_t *in, float dt);
