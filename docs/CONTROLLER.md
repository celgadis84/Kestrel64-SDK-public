# Character controller kit

`k64/ctl/platformer.h` (`src/ctl/platformer.c`, demo 88): one platformer controller for 2D,
2.5D and 3D games. It turns stick + buttons into a velocity with the usual platformer feel and
leaves "where can I go" to a collision kit (`docs/COLLISION.md`), which reports the contacts
back. Own code; the jump formulas are the projectile ones (apex height and time to it chosen,
gravity and launch speed derived).

## Mechanics

| Mechanic | Parameters (`k64_plat_params_t`) | How |
|---|---|---|
| run / brake / turn | `run_speed`, `run_accel`, `run_decel`, `turn_accel` | velocity approaches stick x speed by the accel for the case (vector on x/z) |
| air control | `air_accel`, `air_decel` | the same in the air |
| jump | `jump_height`, `jump_time` | g = 2h/t^2, v0 = 2h/t; y integrated by trapezoid, so the apex is h exactly |
| fall | `fall_mul`, `max_fall` | heavier gravity going down, terminal speed |
| variable height | `cut_mul` | releasing jump while rising multiplies the rise speed once |
| coyote time | `coyote` | a jump still works this long after walking off a floor |
| jump buffer | `buffer` | a press this long before landing jumps on landing |
| air jumps | `air_jumps` | refilled on the ground (1 = double jump) |
| wall slide | `wall_slide` | in the air, pushing into a wall, falling: speed capped (state WALL) |
| wall jump | `wall_jump_speed`, `wall_jump_mul`, `wall_lock` | off a wall (or within `coyote` of touching it): away along the wall normal, stick control faded back in over `wall_lock` |
| ledge grab | `ledge_reach` | falling against a wall with the stick into it and a floor top within reach of the head: hang (LEDGE); up climbs, jump jumps, down lets go |
| ladders | `climb_speed` | the game says when the body overlaps a ladder (`in.ladder`); up (or down from the air) enters, jump or walking out leaves |
| crouch | `crouch_mul`, `crouch_speed_mul` | down on the ground; stands up only with room above |

States: `K64_PLAT_GROUND / AIR / WALL / LEDGE / LADDER`. `events` (cleared each step) flags
jump, air jump, wall jump, land, grab, climb and bonk for sounds and animation.
Defaults: `k64_plat_params_2d` (pixels) and `k64_plat_params_3d` (metres).

## Use

```c
k64_plat_params_t pp;  k64_plat_params_2d(&pp);
k64_plat_t c;          k64_plat_init(&c, &pp);
// each fixed tick
k64_plat_input_t in = { stick_x, 0, a_pressed, a_held, up, down, over_ladder };
k64_plat_tile2d(&c, &map, &x, &feet, half_w, height, &in, 1.f / 60);   // 2D tilemap, y down
k64_plat_mesh(&c, &mesh, &mover, stand_h, &in, 1.f / 30);              // 3D capsule, y up
```

- **tile2d adapter**: the body is a box by its bottom centre; down + jump on a one-way platform
  drops through it; ladders pass through one-way floors; ledges are tile tops next to the wall
  touched; climbing needs room for the standing box on top.
- **mesh adapter**: the capsule's height follows crouching; ledges are found with a ray down
  beside the wall onto a walkable top near the head plus a headroom ray; climbing puts the feet
  on the top, a radius in from the edge.
- **By hand** (another collision): `d = k64_plat_step(&c, &in, dt)` (displacement, y up), move the
  body, `k64_plat_contact(&c, &in, &(k64_plat_contact_t){ ground, ceiling, wall, wall_n })`.

## 2.5D: paths and plane lock

`k64/ctl/path.h` (`src/ctl/path.c`): a polyline on the ground plane that a side-view game runs
along. Path space is `(s, y, lat)`: distance along the path, world height, offset toward the
camera side. A straight two-point path is the plain plane lock (z fixed); a bent one gives tracks
that curve in depth while the play stays left / right.

- `k64_path_init(&path, pts, n, round, cum)`: corner distances into `cum` (n floats).
- `k64_path_pos / frame / to_world`: point, frame (tangent t, camera-side normal n) and path ->
  world. The frame turns linearly across `round` around each corner, so cameras and lanes do
  not snap; positions stay on the polyline.
- `k64_path_project(&path, pos, hint, &lat)`: nearest distance along the path, offset; with a
  segment hint it looks at five segments only.
- `k64_path_cam_side(&path, &cam, (s, y, lat), vel_s, dt, &view)`: the side-scroller camera
  (`cam/side.h`, dead window, look-ahead) run in path space, out in world space from outside
  the bend.

With the controller: `k64_plat_path_init(&pl, &path, &mover, lane)` then
`k64_plat_mesh_path(&c, &mesh, &mover, stand_h, &pl, &in, dt)` each tick. The controller's x is
s (stick x along the path, `move_z` ignored): the adapter aims the capsule at the point `ds`
further along the lane, collides with the full 3D mesh, then puts the feet back on the lane at
the nearest s. Only walls across the path (|n . t| > 0.3) count as walls (wall slide / jump,
ledges); walls along it just hold the lane.

## Demo 88

Self-test on small rooms (apex = `jump_height` within 1.5 px, jump cut under half, coyote at 3
ticks yes / 9 ticks no, buffer, wall slide speed cap, wall jump direction, ledge grab height and
climb, ladder up through a one-way floor and back down, crawl under a low ceiling, drop through a
one-way platform), the mesh adapter on a floor + 1.8 m block (landing, apex 2.2 m exact at
30 Hz, ledge grab at the block's top, climb on top), the path mode on a straight + 90 degree arc
+ straight into a wall (lane kept within 1 mm, run speed along the arc, stops a radius from the
wall, camera outside the bend), then a 64 x 15 level run by an autopilot (stick takes over). ~9 us CPU per tick.
