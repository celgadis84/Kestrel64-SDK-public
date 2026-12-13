// kestrel64-sdk — CPU view-frustum culling.
//
//   k64_frustum_t f;
//   k64_frustum_from_matrix(&f, &viewproj);           // once per frame
//   if (k64_frustum_sphere(&f, center, radius)) ...    // 0 = fully outside, 1 = inside or cutting
//
// Planes come from the clip matrix itself (Gribb-Hartmann), so any projection works (perspective,
// ortho). The tests are conservative: a box or sphere that merely touches the frustum corner
// region may be reported as 1, never a visible one as 0.
#pragma once
#include "hw.h"
#include "fmath.h"
#include "model.h"

// Planes left, right, bottom, top, near, far as (nx, ny, nz, d), unit normals pointing inside:
// a point p is inside a plane when nx*px + ny*py + nz*pz + d >= 0.
typedef struct k64_frustum { float p[6][4]; } k64_frustum_t;

// Extracts the planes of the clip volume of `vp` (column-major, clip z -w..w). Use the
// view-projection to cull world space, or view-projection * model to cull model space.
void k64_frustum_from_matrix(k64_frustum_t *f, const k64_mat4_t *vp);

// Sphere in the space the matrix maps from. 0 = outside, 1 = inside or intersecting.
K64_INLINE int k64_frustum_sphere(const k64_frustum_t *f, k64_vec3_t c, float radius) {
  for (int i = 0; i < 6; i++)
    if (f->p[i][0] * c.x + f->p[i][1] * c.y + f->p[i][2] * c.z + f->p[i][3] < -radius) return 0;
  return 1;
}

// Axis-aligned box lo..hi. Tests the box corner furthest along each plane normal.
K64_INLINE int k64_frustum_aabb(const k64_frustum_t *f, k64_vec3_t lo, k64_vec3_t hi) {
  for (int i = 0; i < 6; i++) {
    const float *p = f->p[i];
    float x = p[0] >= 0.f ? hi.x : lo.x, y = p[1] >= 0.f ? hi.y : lo.y, z = p[2] >= 0.f ? hi.z : lo.z;
    if (p[0] * x + p[1] * y + p[2] * z + p[3] < 0.f) return 0;
  }
  return 1;
}

// Hierarchical form: tests only the planes whose bit is set in *mask (bit i = plane i, start
// with 0x3F) and clears the bits of the planes the box is wholly inside, so the children of a
// box skip them. 0 = outside.
K64_INLINE int k64_frustum_aabb_mask(const k64_frustum_t *f, k64_vec3_t lo, k64_vec3_t hi, u32 *mask) {
  u32 m = *mask;
  for (int i = 0; i < 6; i++) {
    if (!(m & (1u << i))) continue;
    const float *p = f->p[i];
    float fx = p[0] >= 0.f ? hi.x : lo.x, fy = p[1] >= 0.f ? hi.y : lo.y, fz = p[2] >= 0.f ? hi.z : lo.z;
    if (p[0] * fx + p[1] * fy + p[2] * fz + p[3] < 0.f) return 0;
    float nx = p[0] >= 0.f ? lo.x : hi.x, ny = p[1] >= 0.f ? lo.y : hi.y, nz = p[2] >= 0.f ? lo.z : hi.z;
    if (p[0] * nx + p[1] * ny + p[2] * nz + p[3] >= 0.f) m &= ~(1u << i);
  }
  *mask = m;
  return 1;
}

// Same as k64_frustum_aabb_mask for the box centre c, half extents e (fewer FPU operations:
// the plane's distance to the centre against the box's projected radius).
K64_INLINE int k64_frustum_box_mask(const k64_frustum_t *f, k64_vec3_t c, k64_vec3_t e, u32 *mask) {
  u32 m = *mask;
  for (int i = 0; i < 6; i++) {
    if (!(m & (1u << i))) continue;
    const float *p = f->p[i];
    float d = p[0] * c.x + p[1] * c.y + p[2] * c.z + p[3];
    float r = __builtin_fabsf(p[0]) * e.x + __builtin_fabsf(p[1]) * e.y + __builtin_fabsf(p[2]) * e.z;
    if (d < -r) return 0;
    if (d >= r) m &= ~(1u << i);
  }
  *mask = m;
  return 1;
}

// Box lo..hi in model space placed by `model` (rotation, scale and translation allowed): the
// box is bounded in world space (exact for the axis-aligned hull), then tested against `f`,
// which must be built from the view-projection.
int k64_frustum_aabb_xform(const k64_frustum_t *f, const k64_mat4_t *model, k64_vec3_t lo, k64_vec3_t hi);

// Baked model (k64/model.h): its bounds hdr->lo / hi cover every animation frame, so the test
// stays valid whatever the pose. `model_matrix` is the `world` matrix given to k64_model_prepare.
K64_INLINE int k64_model_visible(const k64_frustum_t *f, const k64_model_t *m, const k64_mat4_t *model_matrix) {
  return k64_frustum_aabb_xform(f, model_matrix,
                                (k64_vec3_t){ m->hdr->lo[0], m->hdr->lo[1], m->hdr->lo[2] },
                                (k64_vec3_t){ m->hdr->hi[0], m->hdr->hi[1], m->hdr->hi[2] });
}
