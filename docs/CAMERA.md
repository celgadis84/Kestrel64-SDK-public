# Camera kit

Opt-in, CPU only (`#include <k64/camera.h>`, or just the types you use). Each camera type is
its own module, so a game links only the ones it calls. Demo: `demos/55_camera`.

## Layout

| File | What |
|---|---|
| `k64/cam/core.h` | `k64_view_t` (eye, at, up, fov) + `k64_view_matrix`; springs `k64_smooth`, `k64_smooth3`, `k64_smooth_angle` (critically damped, no overshoot); `k64_wrap_angle`; stick curves (`k64_stick_curve_t`, dead zone + expo); `k64_cam_input_t` / `k64_cam_input_pad`; `k64_cam_dir`, `k64_yaw_forward/right`; Catmull-Rom `k64_spline_eval`; `k64_cam_blend_*` (eased cut between any two cameras); `k64_cam_ray_fn` (collision hook) |
| `cam/fps.h` | first person: look, pitch limits, smoothed step height, head bob scaled by speed |
| `cam/tps.h` | third person: pivot lag, shoulder offset, pull-in by ray (snap in, ease out), re-centre behind the character after idle |
| `cam/orbit.h` | orbit / inspect: zoom, pitch limits, optional auto spin |
| `cam/chase.h` | vehicle chase: heading lag, look ahead, FOV widens with speed; optional `ray` pulls the eye in front of walls (snap in, ease out, `dist_min`, `radius`) |
| `cam/cockpit.h` | cockpit / hood: vehicle yaw/pitch/roll basis, head glance |
| `cam/topdown.h` | top-down or isometric (`init(c, true)`), optional rotation |
| `cam/side.h` | 2.5D side scroller: dead window, look ahead in the run direction |
| `cam/fixed.h` | fixed spots switched by trigger boxes, hysteresis, tracking or framed, blended |
| `cam/rail.h` | eye on a spline, parameter follows the target's projection (+ lead) |
| `cam/lockon.h` | target lock: behind the player on the enemy line, frames both |
| `cam/fly.h` | free fly (debug) |
| `cam/shake.h` | trauma shake, applied on top of any view (amplitude = trauma²) |

Conventions: yaw 0 looks down −Z, + turns right; forward = (sin yaw, 0, −cos yaw). Fields with a
leading underscore are internal state; the rest are tuning, set after `init`. Every `update`
takes `dt` in seconds and writes a `k64_view_t`; the first call snaps to the goal.

## Use

```c
k64_cam_tps_t cam;
k64_cam_tps_init(&cam);
cam.ray = my_ray;                          // optional: wall pull-in
...
k64_cam_input_t in;
k64_cam_input_pad(&in, &k64_pads[0], &K64_STICK_DEFAULT, false);   // C buttons look
k64_view_t v;
k64_cam_tps_update(&cam, player_pos, player_yaw, player_speed, &in, dt, &v);
k64_cam_shake_apply(&shake, &v, dt);
k64_mat4_perspective(&proj, v.fov, 320.f / 240.f, 0.1f, 80.f);
k64_view_matrix(&v, &view);
```

Switching camera types: `k64_cam_blend_start(&b, &current_view, 0.8f)` on the switch, then
`k64_cam_blend_apply(&b, &v, dt)` after the new camera's update.

## Demo 55

Arena of boxes, a runner on an autopilot loop (stick takes over). All twelve cameras in turn
every 6 s (A: next, Z: shake). Self-test at boot (`[55] self-test PASS`): spring without
overshoot, angle wrap and short-way smoothing, spline through its control points, TPS pull-in
and ease-out, fixed-spot switch with hysteresis, shake decay, segment vs AABB ray.
Kestrel64 (build-nologo): CPU ~120-140 µs per frame for camera + runner + list build.
