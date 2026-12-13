# Vehicle kits

Two car models, each its own module, sharing input / result types. Include one
(`k64/veh/arcade.h`, `k64/veh/sim.h`) or the umbrella `k64/vehicle.h`; the linker drops the
other. They reach the world only through two callbacks, so any collision kit can back them.

| Module | Header | Source | Style |
|---|---|---|---|
| core | `k64/veh/core.h` | — | input, result, callbacks, body-to-world helper |
| arcade | `k64/veh/arcade.h` | `src/veh/arcade.c` | Ridge Racer: tuned for feel, drift on the handbrake, cheap |
| sim | `k64/veh/sim.h` | `src/veh/sim.c` | Gran Turismo: rigid body, tyre slip, engine / gearbox / diff |

Conventions: y up, ~1 m units, yaw 0 looks down -Z. Body space x right, y up, z forward.

## core

- `k64_veh_ray_fn(user, from, to, hit)`: wheel ground ray, normal facing up.
- `k64_veh_push_fn(user, center, radius, push)`: pushes a body sphere out of walls.
- With the mesh kit: `ray = k64_colmesh_hit_ray; push = k64_colmesh_sphere_push; user = &mesh`.
- `k64_veh_input_t {throttle, brake, steer, handbrake, shift}`. Automatic gearboxes / the
  arcade car reverse when brake is held at a stop.
- `k64_veh_result_t {wheels, wall, speed, slip, impact}` per update.

## arcade

Not a rigid body. Per wheel ray suspension (spring + damper as accelerations, bump stop) that
pitches and rolls the body; engine / brake along the heading; lateral speed pulled to zero by
`grip` (`drift_grip` with the handbrake); yaw from a bicycle model with a response lag. Two
body spheres pushed out of walls (bounce + scrape). Steps of at most 1/60 s.
`k64_veh_arcade_collide(a, b)`: equal-mass car vs car. `pos` is the wheel mount plane.

## sim

Rigid body: mass, diagonal inertia, quaternion orientation, world angular velocity, forces
and torques at the contact points. `pos` is the centre of mass. Steps of at most 1/120 s;
each wheel's ground is ray cast once per update and used as a plane by the steps.

- Suspension: spring + damper + bump stop per wheel, anti-roll bar per axle. The strut force is
  the tyre load, so weight moves under braking, power and cornering.
- Tyres: slip ratio and slip angle normalised by their peak values and combined into one slip
  `s`; force = mu * load * sin(C * atan(B s)) with B = tan(pi / 2C) (peak at s = 1, falls to
  sin(C pi / 2) when sliding). Low speed uses a 4 m/s floor in the slip denominators.
- Wheel spin: own speed per wheel, integrated implicitly with the tyre stiffness at zero slip
  (stable at 120 Hz); brakes clamp to zero instead of reversing.
- Drivetrain: 8-point torque curve, rev limiter, engine braking, clutch slip below idle,
  6 gears + reverse, final drive, 85 % efficiency, front/rear split (`drive_front` 0 RWD,
  1 FWD, between = AWD), LSD per axle, brake bias, rear handbrake.
- Automatic: shift points scale with the pedal (`up_rpm`, `down_rpm` at full throttle), no
  shifts with less than 3 wheels down, 0.15 s torque cut per shift. Manual: `in.shift`.
- Aids (on by default, like GT): `tcs` cuts drive when a driven wheel slips past twice the
  peak; `abs` eases a locking brake. Off = power oversteer and lock-ups.
- Aero: drag 0.4 v², downforce 0.6 v² split by `aero_front`; rolling resistance.
- Walls: two body spheres; impulse with angular response and friction, so a glancing hit
  spins the car.
- Drawing: `k64_veh_sim_matrix` (model faces -Z), `k64_veh_sim_wheel_pos`, `omega[]` for
  the wheel spin angle, `slip_ratio[]` / `slip_angle[]` for skid marks and squeal.

Default car: 1250 kg front-engine RWD coupe, 260 Nm.

## Demo 58

Rolling ground (16×16 quads of 4 m), arena walls, central block, a jump ramp; 285 quads /
570 triangles, 17×17 grid of 4 m, 13.7 KB build buffer. A red arcade car laps at radius 25
(takes the ramp every lap), a blue sim car at radius 18; the chase camera follows one (L
switches, the stick takes over the followed car). Self-test: sim settles at CG 0.53 m, 0–67
km/h in 4 s (2nd gear), brakes to a stop in 16 m, reverses, turns right, stops at a wall;
arcade settles, accelerates, turns left.

Cost per frame (30 fps): arcade ~400–520 µs, sim ~740–870 µs, mostly ray casts and sphere
queries into the mesh grid (4 rays per update, 2 sphere pushes per step). Next: cache the
wall query once per update, cheaper ray walk; enough for 2–4 cars today, not a full grid.
