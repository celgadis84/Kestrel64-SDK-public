// kestrel64-sdk — platformer character controller, one for 2D, 2.5D and 3D games.
//
// The controller turns stick + buttons into a velocity with the usual platformer feel: run
// acceleration / braking / turning, a jump given by its height and time to the apex (gravity and
// launch speed follow), heavier gravity while falling, variable height (releasing jump cuts the
// rise), coyote time, jump buffering, air jumps, wall slide + wall jump, ledge grab + climb,
// ladders and crouching. It knows nothing about the level: a collision kit moves the body and
// reports the contacts back. Two adapters do a whole tick with the SDK's kits:
//
//   k64_plat_tile2d   box vs tilemap (k64/col/tile2d.h), x right, y DOWN, pixels
//   k64_plat_mesh     capsule vs triangle mesh (k64/col/mesh.h), y up, metres
//
// or a game drives it by hand: k64_plat_step (input -> displacement), move with its own
// collision, k64_plat_contact (contacts -> state). Velocities in the controller are y UP in
// world units per second; the tile2d adapter flips y.
//
// Jump formulas: gravity = 2 h / t^2, launch speed = 2 h / t (h = jump_height, t = jump_time),
// so the apex is exactly jump_height with jump held. Fixed tick recommended (30 or 60 Hz).
#pragma once
#include "../fmath.h"
#include "../col/tile2d.h"
#include "../col/mesh.h"
#include "path.h"

typedef struct {
  // running
  float run_speed;               // top speed on the ground
  float run_accel, run_decel;    // toward the stick / braking with the stick released
  float turn_accel;              // braking while the stick points against the motion
  float air_accel, air_decel;    // the same in the air (air control)
  // jumping
  float jump_height, jump_time;  // apex height with jump held, seconds to reach it
  float fall_mul;                // gravity multiplier while falling (> 1: snappier)
  float cut_mul;                 // rise speed multiplier when jump is released early (0..1)
  float max_fall;                // terminal fall speed
  float coyote, buffer;          // seconds: jump still allowed after leaving a floor / pressed early
  u8 air_jumps;                  // extra jumps in the air (1 = double jump)
  // walls
  float wall_slide;              // max fall speed while pushing into a wall in the air (0 = off)
  float wall_jump_speed;         // horizontal speed away from the wall (0 = no wall jump)
  float wall_jump_mul;           // vertical launch as a fraction of the jump's
  float wall_lock;               // seconds of reduced stick control after a wall jump
  // ledges, ladders, crouching
  float ledge_reach;             // grab when a floor edge is within this of the head (0 = off)
  float climb_speed;             // ladder speed (0 = no ladders)
  float crouch_mul;              // height multiplier while crouched (0 = no crouching)
  float crouch_speed_mul;        // run speed multiplier while crouched
} k64_plat_params_t;

typedef struct {
  float move_x, move_z;          // stick -1..1 on the world x / z axes (2D: move_z = 0)
  bool jump;                     // jump pressed this tick
  bool jump_held;                // jump down (variable height)
  bool up, down;                 // ladder climbing; down = crouch on the ground, let go of a ledge
  bool ladder;                   // the body overlaps a ladder volume (the game's trigger)
} k64_plat_input_t;

enum {
  K64_PLAT_GROUND = 0,
  K64_PLAT_AIR,
  K64_PLAT_WALL,                 // sliding down a wall
  K64_PLAT_LEDGE,                // hanging from a floor edge
  K64_PLAT_LADDER,
};

enum {                           // k64_plat_t.events, cleared every step (sounds, animation)
  K64_PLAT_EV_JUMP = 1 << 0,
  K64_PLAT_EV_AIR_JUMP = 1 << 1,
  K64_PLAT_EV_WALL_JUMP = 1 << 2,
  K64_PLAT_EV_LAND = 1 << 3,
  K64_PLAT_EV_GRAB = 1 << 4,     // ledge grabbed
  K64_PLAT_EV_CLIMB = 1 << 5,    // ledge climbed: the adapter puts the body on top
  K64_PLAT_EV_BONK = 1 << 6,     // head hit a ceiling while rising
};

typedef struct {
  bool ground, ceiling, wall;
  k64_vec3_t wall_n;             // horizontal, unit, pointing away from the wall
} k64_plat_contact_t;

typedef struct {
  const k64_plat_params_t *p;
  k64_vec3_t vel;                // world units / s, y up
  u8 state;                      // K64_PLAT_*
  bool crouch;
  s8 facing;                     // 2D: -1 / +1 last run direction
  u8 air_left;
  u16 events;
  k64_vec3_t wall_n;             // last wall contact (WALL, LEDGE)
  k64_vec3_t ledge;              // LEDGE: the edge point, in the collision kit's own space
  float coyote_t, buffer_t, lock_t, regrab_t, wall_t;
  bool rising;                   // in a jump that has not been cut yet
  bool drop;                     // tile2d: falling through a one-way platform
  float drop_t;
} k64_plat_t;

// Defaults for a 2D game in pixels at 30-60 Hz (run 110 px/s, jump 52 px in 0.36 s, double jump
// off, wall jump and ledges on, ladders 70 px/s, crouch to half height).
void k64_plat_params_2d(k64_plat_params_t *p);
// Defaults for a 3D game in metres (run 6 m/s, jump 2.2 m in 0.4 s, ledges, ladders 3 m/s).
void k64_plat_params_3d(k64_plat_params_t *p);
// Zeroes *c, starts in the air.
void k64_plat_init(k64_plat_t *c, const k64_plat_params_t *p);
// Gravity and launch speed the parameters give.
float k64_plat_gravity(const k64_plat_params_t *p);
float k64_plat_jump_speed(const k64_plat_params_t *p);

// Hand driven: input -> displacement for this tick (y up). Then move the body, then report.
k64_vec3_t k64_plat_step(k64_plat_t *c, const k64_plat_input_t *in, float dt);
// Contacts after the move: lands, stops at ceilings, takes walls (slide state, wall jumps).
void k64_plat_contact(k64_plat_t *c, const k64_plat_input_t *in, const k64_plat_contact_t *k);

// One tick on a tilemap. (*x, *feet) = bottom centre of a box hw wide each side and h tall
// (standing; crouching shrinks it from the top). Down + jump on a one-way platform drops
// through it; ledges are tile tops next to the wall touched; climbing needs room above.
void k64_plat_tile2d(k64_plat_t *c, const k64_tile2d_map_t *m, float *x, float *feet, float hw, float h,
                     const k64_plat_input_t *in, float dt);
// Current box height (crouched or standing) for drawing.
float k64_plat_height(const k64_plat_t *c, float h);

// One tick on a mesh with a capsule mover (mv->height = standing height; changed while
// crouched and restored when there is room). Ledges are found with two rays next to the wall.
void k64_plat_mesh(k64_plat_t *c, k64_colmesh_t *m, k64_colmesh_mover_t *mv, float stand_h, const k64_plat_input_t *in,
                   float dt);

// 2.5D on a mesh: the body runs along a path (k64/ctl/path.h) on a lane `lane` to its camera
// side. The controller's x is the distance along the path (vel.x = speed along it, the stick's
// move_x drives it, move_z is ignored); walls across the path are its walls.
typedef struct {
  const k64_path_t *path;
  float s;                       // distance along the path (updated every tick)
  float lane;                    // lateral offset kept (0 = on the path)
  s16 seg;                       // search hint
} k64_plat_path_t;
// Puts the mover on the lane at its nearest point of the path.
void k64_plat_path_init(k64_plat_path_t *pl, const k64_path_t *path, k64_colmesh_mover_t *mv, float lane);
// One tick of k64_plat_mesh along the path.
void k64_plat_mesh_path(k64_plat_t *c, k64_colmesh_t *m, k64_colmesh_mover_t *mv, float stand_h, k64_plat_path_t *pl,
                        const k64_plat_input_t *in, float dt);
