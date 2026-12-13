# 3D platformer and swept projectiles (demo 95)

Proof of two engine presets with kits that already existed plus one new query:

- **3D platformer**: mesh level + `k64_plat` controller + orbit camera with collision.
- **FPS / TPS projectiles**: a swept sphere against the level mesh and its kinematic bodies.

The level is original (plaza, a 2.8 m block, a strip under a low gate, a gap crossed on a sliding
platform, a spinning plate, a goal). Art comes from `demos/95_plat3d/art/make_level.py`: plain
Python + numpy, no Blender; it writes `level.glb` (collision solids, two kinematic bodies, eight
`trig_gem*` boxes, `spawn_start`) and `render.glb` (the same solids, tops split into checker tiles
with baked per-vertex light). The build only bakes them (`k64bake.py world`, `k64level.py`).

## Wiring

| Piece | Kit | Use in the demo |
|---|---|---|
| level | `k64/level.h` (.k64l) | mesh, 2 bodies (`kin_slide` moves 8 m / 9 s, `kin_spin` 1.2 rad/s), 8 triggers, spawn; `k64_level_update(t)` each tick |
| drawn world | `k64/world.h` (.k64w) | `k64_world_view` + `k64_world_draw`; bodies, crates, gems, runner and orbs are small kgfx boxes drawn after it |
| controller | `k64/ctl/platformer.h` | `k64_plat_params_3d` + `k64_plat_mesh` (capsule vs mesh and bodies, ride, ledge grab) |
| camera | `k64/cam/orbit.h` | orbit around the runner; the boom is then swept (below) |
| props | `k64/phys/body3d.h` | 3 crates (0.4 m half size), `w->mesh` = level mesh; the runner pushes them (axis point vs box, impulse), orbs hit their bounding sphere |
| triggers | `k64_trigger_update_all` | gem pickup on ENTER |
| projectile | `k64_colmesh_sweep_sphere` | orbs: 18 m/s, light gravity, one sweep per tick |

Camera-relative movement: the stick (or the autopilot's wish) is turned into world axes with
`k64_yaw_forward / right (cam.yaw)`, so the 3D mapping runs in every test. Movement is full 3D;
nothing is locked to a plane.

### Camera collision

After `k64_cam_orbit_update`, the demo sweeps pivot -> eye with a sphere of 0.25 m. On a hit the
boom length goes to `t * length` at once; it is let out at 8 m/s. The test below the route counts
181 pulled-in ticks (the gate roof forces it) with a minimum boom of 1.54 m.

### Swept sphere

`k64_colmesh_sweep_sphere(mesh, from, to, r, &hit)` (docs/COLLISION.md) is continuous: faces
(plane offset by r), edges (ray vs cylinder), vertices (ray vs sphere), x/z grid walk, bodies in
local space. No tunnelling at any speed; one-sided.

### Autopilot

Default mode (any pad input takes over for 2 s; A jump, B throw along the camera, C buttons / stick
for the camera). It is a list of stages: walk, collect, orb at the west wall, jump + ledge grab on
the block (stick into the wall, `in.up` climbs), gem on top, drop under the gate, orb at the
sliding platform, board it, ride, jump the gap onto the plate (jump when the plate is below),
ride it, probe-ray jumps to the goal, last gem. A fall returns to the last ground checkpoint.
After the end it pauses 3 s and starts again.

## Self-test (`[95] self-test PASS`)

- wall distance vs analytic (7.3 m centre travel for r 0.2; oblique too), floor, edge contact
  (point on the edge, normal (0, 0.6, 0.8)), miss, no hit from behind a one-sided face;
- a 5 cm fence is hit at 30, 120, 480 and 1500 m/s stepping at 60 Hz, always at x = 6.125;
- the sliding platform is hit at t = 2.25 s where it is, and missed where it is not; the turning
  plate is hit at the distance given by its yaw;
- the autopilot runs the whole route headless: every tick the camera ray pivot -> eye is clear,
  the eye is not inside a wall (`sphere_push` r 0.15) nor on a floor; all 8 gems; at least one
  orb hit on the wall and one on a body.

Run result: route in 988 ticks (16.5 s), 8/8 gems, 0 falls, 2 orbs (1 wall, 1 platform), camera
bad ticks 0.

## Numbers (kestrel64, no cache cost model)

`[95] frame cpu us=<avg> max=<max> sweep us=<avg>`: CPU per frame (sim + list build, until the RSP
wait) 0.95 - 1.3 ms average, peaks about 2 ms, far inside 16.7 ms for 60 fps. The sweep averages
30 - 150 us per call on the emulated CPU (orbs and camera boom, level grid 5 x 14, 168 triangles
plus 2 bodies); the figure includes the time spent by the emulator's CPU model, so treat it as a
relative cost: the camera sweep runs every tick, so it is the main user.
