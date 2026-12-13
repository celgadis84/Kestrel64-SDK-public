// kestrel64-sdk — freestanding float math for the VR4300 FPU (no libm).
//
// Notes on cost (VR4300): add/mul.s ~3-5 cycles, div.s ~29, sqrt.s ~29. trunc.w.s on an
// out-of-range value raises an *unmaskable* unimplemented-operation exception, so every
// float->int conversion here clamps first.
#pragma once
#include "hw.h"

#define K64_PI 3.14159265358979f

// sqrt.s (~29 cycles). x must be >= 0.
K64_INLINE float k64_sqrtf(float x) { float r; __asm__("sqrt.s %0, %1" : "=f"(r) : "f"(x)); return r; }
K64_INLINE float k64_fabsf(float x) { return x < 0 ? -x : x; }
K64_INLINE float k64_clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }

// float -> s32 with saturation (safe trunc.w.s).
K64_INLINE s32 k64_f2i_sat(float f) {
  if (f >= 2147483520.f) return 0x7FFFFFFF;
  if (f <= -2147483648.f) return (s32)0x80000000;
  return (s32)f;
}
// floor.w.s; f must be within the s32 range (no exception then).
K64_INLINE s32 k64__floorw(float f) {
  float r;
  s32 i;
  __asm__("floor.w.s %0, %1" : "=f"(r) : "f"(f));
  __asm__("mfc1 %0, %1" : "=r"(i) : "f"(r));
  return i;
}
// Largest integer <= f, saturated to the s32 range.
K64_INLINE s32 k64_floori(float f) {
  if (f >= 2147483520.f) return 0x7FFFFFFF;
  if (f < -2147483648.f) return (s32)0x80000000;
  return k64__floorw(f);
}
// floor() for floats; |f| >= 2^23 is already integral and returned as is.
K64_INLINE float k64_floorf(float f) {
  if (f >= 8388608.f || f <= -8388608.f) return f;   // already integral
  return (float)k64_floori(f);
}
// float -> s15.16 fixed, floor-rounded, saturated (RDP edge/attribute format).
K64_INLINE s32 k64_f2fx16(float f) {
  if (f >= 32767.99f) return 0x7FFFFFFF;
  if (f < -32768.f) return (s32)0x80000000;
  return k64__floorw(f * 65536.f);            // within the s32 range here
}

// sin/cos of radians: range-reduce to [-pi/2, pi/2], then a 7th order odd minimax polynomial
// (~1e-4 absolute error). cos(x) = sin(x + pi/2). No divides.
float k64_sinf(float x);
float k64_cosf(float x);
// Binary angles (0x10000 = one turn): k64_sinb / k64_cosb, no range reduction in float.
#include "trigb.h"

// ---- fast paths for hot loops (inline) ---------------------------------------------------------
// The VR4300 has no reciprocal / rsqrt instruction and only an 8 KB D-cache: polynomials beat
// lookup tables (a miss costs ~40 cycles), and the bit trick below beats sqrt.s + div.s (~58).
// A fast reciprocal is not offered: two Newton steps cost about as much as div.s.

// sin and cos of x radians with one range reduction. Polynomials on [-pi/2, pi/2]: the odd
// minimax of k64_sinf and an even one to x^8 (abs. error < 1e-4 and < 4e-5).
K64_INLINE void k64_sincosf(float x, float *s, float *c) {
  float r = x - (float)k64_floorf(x * 0.159154943f + 0.5f) * (2.f * K64_PI);   // [-pi, pi]
  float sg = 1.f;
  if (r > K64_PI * 0.5f) { r = K64_PI - r; sg = -1.f; }          // sin(pi - r) = sin r, cos = -cos r
  else if (r < -K64_PI * 0.5f) { r = -K64_PI - r; sg = -1.f; }
  float r2 = r * r;
  *s = r * (1.f + r2 * (-0.16666654f + r2 * (0.0083321608f + r2 * -0.00019515296f)));
  *c = sg * (1.f + r2 * (-0.5f + r2 * (1.f / 24.f + r2 * (-1.f / 720.f + r2 * (1.f / 40320.f)))));
}

// 1 / sqrt(x), x > 0: halve the exponent on the bit pattern (magic constant 0x5F3759DF), then
// one Newton step. Relative error < 0.18 %; about 10 instructions, no div / sqrt.
K64_INLINE float k64_rsqrtf(float x) {
  union { float f; u32 u; } b = { x };
  b.u = 0x5F3759DFu - (b.u >> 1);
  return b.f * (1.5f - 0.5f * x * b.f * b.f);
}

// Clamp to 0..1.
K64_INLINE float k64_saturatef(float x) { return x < 0.f ? 0.f : x > 1.f ? 1.f : x; }
// a + (b - a) * t (t not clamped).
K64_INLINE float k64_lerpf(float a, float b, float t) { return a + (b - a) * t; }
// Hermite 0..1 between edges e0 < e1 (3t^2 - 2t^3).
K64_INLINE float k64_smoothstepf(float e0, float e1, float x) {
  float t = k64_saturatef((x - e0) / (e1 - e0));
  return t * t * (3.f - 2.f * t);
}
// x^n for n >= 0 by squaring (log2(n) multiplies): specular highlights, Fresnel.
K64_INLINE float k64_powif(float x, u32 n) {
  float r = 1.f;
  for (; n; n >>= 1, x *= x)
    if (n & 1) r *= x;
  return r;
}
// 0..255 float -> u8, saturated (vertex colours).
K64_INLINE u8 k64_f2u8_sat(float v) { return v <= 0.f ? 0 : v >= 255.f ? 255 : (u8)(s32)v; }

// 2^x (relative error < 2e-4), log2 x for x > 0 (abs. error < 2e-5, one div.s), and
// x^y = 2^(y log2 x) for x > 0: fog falloffs, gamma, non-integer specular exponents.
float k64_exp2f(float x);
float k64_log2f(float x);
K64_INLINE float k64_powf(float x, float y) { return k64_exp2f(y * k64_log2f(x)); }

// ---- 4x4 matrices, column-major (m[col][row]), column vectors: v' = M v --------------------
// Right-handed, OpenGL conventions: the camera looks down -Z, clip z is -w..w. Every builder
// below overwrites *m (no accumulation); combine with k64_mat4_mul. Rotations are radians,
// counterclockwise looking from +axis toward the origin.
typedef struct { float m[4][4]; } k64_mat4_t;
typedef struct { float x, y, z; } k64_vec3_t;

// Sets *m to the identity.
void k64_mat4_identity(k64_mat4_t *m);
void k64_mat4_mul(k64_mat4_t *out, const k64_mat4_t *a, const k64_mat4_t *b);   // out = a*b (out may alias)
// gluPerspective: fovy_rad = full vertical angle, aspect = width / height, 0 < znear < zfar.
void k64_mat4_perspective(k64_mat4_t *m, float fovy_rad, float aspect, float znear, float zfar);
// gluLookAt: world -> eye space; up need not be unit or orthogonal, only not parallel to
// at - eye.
void k64_mat4_lookat(k64_mat4_t *m, k64_vec3_t eye, k64_vec3_t at, k64_vec3_t up);
void k64_mat4_rotate_y(k64_mat4_t *m, float a);
void k64_mat4_rotate_x(k64_mat4_t *m, float a);
void k64_mat4_rotate_z(k64_mat4_t *m, float a);
void k64_mat4_translate(k64_mat4_t *m, float x, float y, float z);
void k64_mat4_scale(k64_mat4_t *m, float x, float y, float z);

// ---- vec3 --------------------------------------------------------------------------------------
K64_INLINE k64_vec3_t k64_vec3_add(k64_vec3_t a, k64_vec3_t b) { return (k64_vec3_t){ a.x + b.x, a.y + b.y, a.z + b.z }; }
K64_INLINE k64_vec3_t k64_vec3_sub(k64_vec3_t a, k64_vec3_t b) { return (k64_vec3_t){ a.x - b.x, a.y - b.y, a.z - b.z }; }
K64_INLINE k64_vec3_t k64_vec3_scale(k64_vec3_t a, float s) { return (k64_vec3_t){ a.x * s, a.y * s, a.z * s }; }
K64_INLINE float k64_vec3_dot(k64_vec3_t a, k64_vec3_t b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
K64_INLINE k64_vec3_t k64_vec3_cross(k64_vec3_t a, k64_vec3_t b) {
  return (k64_vec3_t){ a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}
// Euclidean length.
K64_INLINE float k64_vec3_len(k64_vec3_t a) { return k64_sqrtf(k64_vec3_dot(a, a)); }
// Unit vector; a zero-length input gives the zero vector (no division by zero).
K64_INLINE k64_vec3_t k64_vec3_normalize(k64_vec3_t a) {
  float l = k64_vec3_len(a);
  return l > 0.f ? k64_vec3_scale(a, 1.f / l) : (k64_vec3_t){ 0.f, 0.f, 0.f };
}
// Unit vector through k64_rsqrtf (error < 0.2 %); a zero-length input gives the zero vector.
K64_INLINE k64_vec3_t k64_vec3_normalize_fast(k64_vec3_t a) {
  float l2 = k64_vec3_dot(a, a);
  return l2 > 0.f ? k64_vec3_scale(a, k64_rsqrtf(l2)) : (k64_vec3_t){ 0.f, 0.f, 0.f };
}
// a + (b - a) * t
K64_INLINE k64_vec3_t k64_vec3_lerp(k64_vec3_t a, k64_vec3_t b, float t) {
  return (k64_vec3_t){ a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t };
}

// ---- inverse trigonometry ----------------------------------------------------------------------
// Polynomial approximations, no libm. Absolute error: atan2 < 1e-4 rad (~1e-5 expected), asin /
// acos < 1e-3 rad over the whole range. One div.s each. atan2(0, 0) = 0; asin / acos clamp x to
// [-1, 1].
float k64_atan2f(float y, float x);
float k64_asinf(float x);
float k64_acosf(float x);

// ---- more matrices -----------------------------------------------------------------------------
// glOrtho: box left..right, bottom..top, near..far (the camera looks down -Z; near / far are
// distances in front of the eye, as for k64_mat4_perspective).
void k64_mat4_ortho(k64_mat4_t *m, float left, float right, float bottom, float top, float znear, float zfar);
// Inverse of an affine matrix (last row 0 0 0 1): rotation, scale, shear, translation. Cheaper
// and more exact than the general inverse. Returns 1, or 0 if the 3x3 part is singular (*out
// unchanged). out may alias m.
int k64_mat4_inverse_affine(k64_mat4_t *out, const k64_mat4_t *m);
// General 4x4 inverse by cofactors. Returns 1, or 0 if the matrix is singular (*out unchanged).
// out may alias m.
int k64_mat4_inverse(k64_mat4_t *out, const k64_mat4_t *m);
// M * (p, 1): a point (w is dropped, no perspective divide). M * (d, 0): a direction (no translation).
k64_vec3_t k64_mat4_mul_vec3(const k64_mat4_t *m, k64_vec3_t p);
k64_vec3_t k64_mat4_mul_dir(const k64_mat4_t *m, k64_vec3_t d);

// ---- quaternions ---------------------------------------------------------------------------------
// Unit quaternion x y z w (w = cos(angle / 2)). Same handedness as k64_mat4_rotate_*: to_mat4 of
// from_axis_angle(X, a) equals k64_mat4_rotate_x(a).
typedef struct { float x, y, z, w; } k64_quat_t;

// The no-rotation quaternion (0, 0, 0, 1).
K64_INLINE k64_quat_t k64_quat_identity(void) { return (k64_quat_t){ 0.f, 0.f, 0.f, 1.f }; }
// Rotation by `angle` radians about `axis` (need not be unit; a zero axis gives the identity).
k64_quat_t k64_quat_from_axis_angle(k64_vec3_t axis, float angle);
// a * b: applies b first, then a (same order as matrix products).
k64_quat_t k64_quat_mul(k64_quat_t a, k64_quat_t b);
k64_quat_t k64_quat_normalize(k64_quat_t q);               // a zero quaternion gives the identity
// Normalized lerp along the shortest arc: cheap, near constant angular speed for small angles.
k64_quat_t k64_quat_nlerp(k64_quat_t a, k64_quat_t b, float t);
// Constant angular speed along the shortest arc; falls back to nlerp for nearly equal inputs.
k64_quat_t k64_quat_slerp(k64_quat_t a, k64_quat_t b, float t);
k64_vec3_t k64_quat_rotate_vec3(k64_quat_t q, k64_vec3_t v);
void k64_quat_to_mat4(k64_mat4_t *m, k64_quat_t q);         // q must be unit
// m = T(pos) * R(quat) * S(scale): the usual node transform.
void k64_mat4_from_trs(k64_mat4_t *m, k64_vec3_t pos, k64_quat_t quat, k64_vec3_t scale);

// ---- projection to the screen --------------------------------------------------------------------
// World point -> pixels through a model-view-projection (or view-projection) matrix and a viewport
// x, y, w, h in pixels (y grows downwards, like the framebuffer). out->z is depth 0..1 (near..far).
// Returns 0 when the point is behind the camera (clip w <= 1e-6), leaving *out unchanged.
int k64_project(k64_vec3_t *out, const k64_mat4_t *mvp, k64_vec3_t p, float vx, float vy, float vw, float vh);
