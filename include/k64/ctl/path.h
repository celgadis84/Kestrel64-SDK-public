// kestrel64-sdk — 2.5D path: a polyline on the ground plane (x / z) that a side-view game runs
// along, straight (plane lock: z fixed) or curved (tracks that bend in depth while the play stays
// left / right). Path space is (s, y, lat): s = distance along the path, y = world height,
// lat = offset toward the camera side. The frame (tangent t, normal n = camera side) turns
// smoothly within `round` of each corner so cameras and lanes do not snap; positions stay on the
// polyline itself.
//
// With the platformer controller (k64_plat_mesh_path) the character's x is s: the stick moves it
// along the path, the capsule collides with the 3D mesh, and the body is put back on its lane
// after every move. k64_path_cam_side runs the side-scroller camera in path space, so it looks
// at the track from its outside whatever the bend.
#pragma once
#include "../fmath.h"
#include "../cam/side.h"

typedef struct {
  const k64_vec3_t *pts;         // corners; y ignored
  float *cum;                    // n floats: distance from the start to each corner (filled by init)
  u16 n;
  float round;                   // frame blend distance around each corner
  float len;                     // total length
} k64_path_t;

// Builds the corner distances into cum (n floats). n >= 2, no zero-length segments.
void k64_path_init(k64_path_t *p, const k64_vec3_t *pts, u16 n, float round, float *cum);
// Segment holding distance s (clamped to the path).
u16 k64_path_seg(const k64_path_t *p, float s);
// Point on the polyline at s (y = 0); s past the ends extends the end segments.
k64_vec3_t k64_path_pos(const k64_path_t *p, float s);
// Smoothed frame at s: t = tangent (direction of growing s), n = camera side (t rotated -90
// degrees about y: t = +x gives n = +z), both horizontal and unit.
void k64_path_frame(const k64_path_t *p, float s, k64_vec3_t *t, k64_vec3_t *n);
// Path space (s, y, lat) -> world.
k64_vec3_t k64_path_to_world(const k64_path_t *p, k64_vec3_t q);
// Nearest point of the path to pos (x / z): returns s, *lat = signed offset along n there.
// hint = a segment near the answer (searches it and two either side), or -1 for all.
float k64_path_project(const k64_path_t *p, k64_vec3_t pos, s32 hint, float *lat);

// The side camera (k64/cam/side.h) with target q = (s, y, lat) in path space and vel_s the speed
// along the path; the view comes out in world space looking at the path from its n side.
void k64_path_cam_side(const k64_path_t *p, k64_cam_side_t *c, k64_vec3_t q, float vel_s, float dt, k64_view_t *out);
