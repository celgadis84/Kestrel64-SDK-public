// kestrel64-sdk — camera kit, shared part. Every camera type lives in its own header
// (k64/cam/fps.h, tps.h, ...) with its own struct and update; they all write a k64_view_t.
// Include only the types a game uses (k64/camera.h pulls in all of them).
//
// Conventions: right-handed, y up, yaw 0 looks down -Z and + turns right, pitch + looks up,
// radians, world units ~1 m, seconds. Float, CPU only, no allocation.
#pragma once
#include "../fmath.h"
#include "../pad.h"

// ---- output ----------------------------------------------------------------------------------
typedef struct { k64_vec3_t eye, at, up; float fov; } k64_view_t;   // fov: vertical, radians
void k64_view_matrix(const k64_view_t *v, k64_mat4_t *view);         // lookat(eye, at, up)

// ---- stick shaping ---------------------------------------------------------------------------
// Radial dead zone and response curve. `dead` and `full` are fractions of `range` (raw units at
// full deflection, ~80 on an N64 pad): below dead the output is 0, past full it is 1; in between
// t (rescaled to 0..1 from the dead edge) maps to (1 - expo) t + expo t^3 (0 linear, 1 cubic).
typedef struct { float range, dead, full, expo; } k64_stick_curve_t;
#define K64_STICK_DEFAULT ((k64_stick_curve_t){ 80.f, 0.12f, 0.95f, 0.5f })
void k64_stick_shape(const k64_stick_curve_t *c, s8 x, s8 y, float *ox, float *oy);   // -1..1

// ---- smoothing -------------------------------------------------------------------------------
// Critically damped spring toward `target`, smoothing time `t` (0 = snap); `vel` is its state.
// No overshoot, stable for any dt.
float k64_smooth(float cur, float target, float *vel, float t, float dt);
k64_vec3_t k64_smooth3(k64_vec3_t cur, k64_vec3_t target, k64_vec3_t *vel, float t, float dt);
float k64_smooth_angle(float cur, float target, float *vel, float t, float dt);   // short way round
float k64_wrap_angle(float a);                                                    // -pi..pi

// ---- helpers ---------------------------------------------------------------------------------
k64_vec3_t k64_cam_dir(float yaw, float pitch);   // unit view direction
k64_vec3_t k64_yaw_forward(float yaw);            // ground plane forward / right, for
k64_vec3_t k64_yaw_right(float yaw);              // camera-relative movement
// Uniform Catmull-Rom through p[0..n-1] at u in 0..n-1 (closed: 0..n, wraps); passes through
// every point.
k64_vec3_t k64_spline_eval(const k64_vec3_t *p, u32 n, bool closed, float u);

// Ray callback for camera collision: true + hit fraction *t (0..1 from -> to) on a hit. Any
// collision kit can provide it.
typedef bool (*k64_cam_ray_fn)(void *user, k64_vec3_t from, k64_vec3_t to, float *t);

// Per-frame input, already shaped to -1..1. look: +x turns right, +y looks up; zoom + = closer;
// move (fly): x right, y up, z forward.
typedef struct { float look_x, look_y, zoom, move_x, move_y, move_z; } k64_cam_input_t;
// Look from the shaped stick (`stick_look`, zoom on C up/down) or from the C buttons.
void k64_cam_input_pad(k64_cam_input_t *in, const k64_pad_t *p, const k64_stick_curve_t *curve, bool stick_look);

// ---- blend: eased cut between any two cameras ----------------------------------------------------
typedef struct { k64_view_t from; float t, dur; } k64_cam_blend_t;
// Starts a transition from `from` (the view on screen now) lasting dur seconds.
void k64_cam_blend_start(k64_cam_blend_t *b, const k64_view_t *from, float dur);
// Blends *v (the new camera's view) from the saved one; returns true while blending.
bool k64_cam_blend_apply(k64_cam_blend_t *b, k64_view_t *v, float dt);
