// kestrel64-sdk — freestanding float math.
#include <k64/fmath.h>

// Reduces x to [-pi, pi] by subtracting the nearest multiple of 2 * pi.
static float wrap_pi(float x) {
  const float inv2pi = 0.159154943f;
  float k = k64_floorf(x * inv2pi + 0.5f);
  return x - k * (2.f * K64_PI);
}

float k64_sinf(float x) {
  x = wrap_pi(x);
  // fold to [-pi/2, pi/2]: sin(pi - x) = sin(x)
  if (x > K64_PI * 0.5f) x = K64_PI - x;
  else if (x < -K64_PI * 0.5f) x = -K64_PI - x;
  // Odd polynomial x - x^3/3! + x^5/5! - x^7/7! with adjusted coefficients.
  float x2 = x * x;
  return x * (1.f + x2 * (-0.16666654f + x2 * (0.0083321608f + x2 * -0.00019515296f)));
}

// cos(x) = sin(x + pi / 2)
float k64_cosf(float x) { return k64_sinf(x + K64_PI * 0.5f); }

float k64_sinb_call(unsigned int a) { return k64_sinb(a); }
float k64_cosb_call(unsigned int a) { return k64_sinb(a + 0x4000); }

typedef union { float f; u32 u; } fbits_t;

// 2^x = 2^i * 2^f, i = floor(x), f in [0, 1): the integer part goes straight into the
// exponent field, 2^f = e^(f ln 2) by its Taylor series to f^5.
float k64_exp2f(float x) {
  if (x >= 128.f) x = 127.99f;
  if (x <= -126.f) return 0.f;
  s32 i = k64_floori(x);
  float f = x - (float)i;
  float p = 1.f + f * (0.69314718f + f * (0.24022651f + f * (0.05550411f + f * (0.00961813f + f * 0.00133336f))));
  fbits_t b = { p };
  b.u += (u32)i << 23;
  return b.f;
}

// x = 2^e * m, m in [1, 2): log2 x = e + ln(m) / ln 2, ln m = 2 atanh(t), t = (m - 1) / (m + 1)
// in [0, 1/3], series to t^7.
float k64_log2f(float x) {
  if (x <= 0.f) return -128.f;
  fbits_t b = { x };
  s32 e = (s32)((b.u >> 23) & 0xFF) - 127;
  b.u = (b.u & 0x007FFFFFu) | 0x3F800000u;      // m
  float t = (b.f - 1.f) / (b.f + 1.f), t2 = t * t;
  float ln = 2.f * t * (1.f + t2 * (1.f / 3.f + t2 * (1.f / 5.f + t2 * (1.f / 7.f))));
  return (float)e + ln * 1.44269504f;
}

void k64_mat4_identity(k64_mat4_t *m) {
  for (int c = 0; c < 4; c++) for (int r = 0; r < 4; r++) m->m[c][r] = c == r ? 1.f : 0.f;
}

void k64_mat4_mul(k64_mat4_t *out, const k64_mat4_t *a, const k64_mat4_t *b) {
  // Element m[c][r] is row r of a dotted with column c of b. a stays in registers and each
  // column of b is read before that column of out is written, so out may alias a or b
  // without a temporary.
  float a00 = a->m[0][0], a01 = a->m[0][1], a02 = a->m[0][2], a03 = a->m[0][3];
  float a10 = a->m[1][0], a11 = a->m[1][1], a12 = a->m[1][2], a13 = a->m[1][3];
  float a20 = a->m[2][0], a21 = a->m[2][1], a22 = a->m[2][2], a23 = a->m[2][3];
  float a30 = a->m[3][0], a31 = a->m[3][1], a32 = a->m[3][2], a33 = a->m[3][3];
  for (int c = 0; c < 4; c++) {
    float b0 = b->m[c][0], b1 = b->m[c][1], b2 = b->m[c][2], b3 = b->m[c][3];
    out->m[c][0] = a00 * b0 + a10 * b1 + a20 * b2 + a30 * b3;
    out->m[c][1] = a01 * b0 + a11 * b1 + a21 * b2 + a31 * b3;
    out->m[c][2] = a02 * b0 + a12 * b1 + a22 * b2 + a32 * b3;
    out->m[c][3] = a03 * b0 + a13 * b1 + a23 * b2 + a33 * b3;
  }
}

void k64_mat4_perspective(k64_mat4_t *m, float fovy, float aspect, float n, float f) {
  float half = fovy * 0.5f;
  // cot = 1 / tan(fovy / 2); aspect scales x only. m[2][3] puts -z into w (GL clip convention).
  float cot = k64_cosf(half) / k64_sinf(half);
  k64_mat4_identity(m);
  m->m[0][0] = cot / aspect;
  m->m[1][1] = cot;
  m->m[2][2] = (f + n) / (n - f);
  m->m[2][3] = -1.f;
  m->m[3][2] = 2.f * f * n / (n - f);
  m->m[3][3] = 0.f;
}

// Vector helpers for k64_mat4_lookat.
static k64_vec3_t v3sub(k64_vec3_t a, k64_vec3_t b) { return (k64_vec3_t){ a.x - b.x, a.y - b.y, a.z - b.z }; }
static k64_vec3_t v3cross(k64_vec3_t a, k64_vec3_t b) {
  return (k64_vec3_t){ a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}
static float v3dot(k64_vec3_t a, k64_vec3_t b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
// Unit vector; a zero-length input gives the zero vector instead of a division by zero.
static k64_vec3_t v3norm(k64_vec3_t a) {
  float l = k64_sqrtf(v3dot(a, a));
  float il = l > 0 ? 1.f / l : 0.f;
  return (k64_vec3_t){ a.x * il, a.y * il, a.z * il };
}

void k64_mat4_lookat(k64_mat4_t *m, k64_vec3_t eye, k64_vec3_t at, k64_vec3_t up) {
  k64_vec3_t f = v3norm(v3sub(at, eye));
  k64_vec3_t s = v3norm(v3cross(f, up));
  k64_vec3_t u = v3cross(s, f);
  k64_mat4_identity(m);
  // Rows of the view matrix are s, u and -f; the translation is -dot(axis, eye).
  m->m[0][0] = s.x; m->m[1][0] = s.y; m->m[2][0] = s.z;
  m->m[0][1] = u.x; m->m[1][1] = u.y; m->m[2][1] = u.z;
  m->m[0][2] = -f.x; m->m[1][2] = -f.y; m->m[2][2] = -f.z;
  m->m[3][0] = -v3dot(s, eye);
  m->m[3][1] = -v3dot(u, eye);
  m->m[3][2] = v3dot(f, eye);
}

void k64_mat4_rotate_y(k64_mat4_t *m, float a) {
  float c = k64_cosf(a), s = k64_sinf(a);
  k64_mat4_identity(m);
  m->m[0][0] = c; m->m[2][0] = s; m->m[0][2] = -s; m->m[2][2] = c;
}

void k64_mat4_rotate_x(k64_mat4_t *m, float a) {
  float c = k64_cosf(a), s = k64_sinf(a);
  k64_mat4_identity(m);
  m->m[1][1] = c; m->m[2][1] = -s; m->m[1][2] = s; m->m[2][2] = c;
}

void k64_mat4_rotate_z(k64_mat4_t *m, float a) {
  float c = k64_cosf(a), s = k64_sinf(a);
  k64_mat4_identity(m);
  m->m[0][0] = c; m->m[1][0] = -s; m->m[0][1] = s; m->m[1][1] = c;
}

void k64_mat4_translate(k64_mat4_t *m, float x, float y, float z) {
  k64_mat4_identity(m);
  m->m[3][0] = x; m->m[3][1] = y; m->m[3][2] = z;
}

void k64_mat4_scale(k64_mat4_t *m, float x, float y, float z) {
  k64_mat4_identity(m);
  m->m[0][0] = x; m->m[1][1] = y; m->m[2][2] = z;
}

// ---- inverse trigonometry -----------------------------------------------------------------------

// atan(t) for t in [0, 1]: odd polynomial, error ~1e-5.
static float atan_unit(float t) {
  float t2 = t * t;
  return t * (0.9998660f + t2 * (-0.3302995f + t2 * (0.1801410f + t2 * (-0.0851330f + t2 * 0.0208351f))));
}

float k64_atan2f(float y, float x) {
  float ax = k64_fabsf(x), ay = k64_fabsf(y);
  if (ax == 0.f && ay == 0.f) return 0.f;
  // Reduce to a ratio <= 1 (one divide), then undo the swap and the quadrant.
  float r = ay > ax ? ax / ay : ay / ax;
  float a = atan_unit(r);
  if (ay > ax) a = K64_PI * 0.5f - a;
  if (x < 0.f) a = K64_PI - a;
  return y < 0.f ? -a : a;
}

float k64_asinf(float x) {
  x = k64_clampf(x, -1.f, 1.f);
  return k64_atan2f(x, k64_sqrtf((1.f - x) * (1.f + x)));
}

float k64_acosf(float x) {
  x = k64_clampf(x, -1.f, 1.f);
  return k64_atan2f(k64_sqrtf((1.f - x) * (1.f + x)), x);
}

// ---- more matrices ------------------------------------------------------------------------------

void k64_mat4_ortho(k64_mat4_t *m, float l, float r, float b, float t, float n, float f) {
  float irl = 1.f / (r - l), itb = 1.f / (t - b), ifn = 1.f / (f - n);
  k64_mat4_identity(m);
  m->m[0][0] = 2.f * irl;
  m->m[1][1] = 2.f * itb;
  m->m[2][2] = -2.f * ifn;
  m->m[3][0] = -(r + l) * irl;
  m->m[3][1] = -(t + b) * itb;
  m->m[3][2] = -(f + n) * ifn;
}

int k64_mat4_inverse_affine(k64_mat4_t *out, const k64_mat4_t *m) {
  // aXY = m[X][Y] (column X, row Y) of the 3x3 part. The cofactors below already include the
  // transpose that the column-major layout needs; translation = -R^-1 t.
  float a00 = m->m[0][0], a01 = m->m[0][1], a02 = m->m[0][2];
  float a10 = m->m[1][0], a11 = m->m[1][1], a12 = m->m[1][2];
  float a20 = m->m[2][0], a21 = m->m[2][1], a22 = m->m[2][2];
  float tx = m->m[3][0], ty = m->m[3][1], tz = m->m[3][2];
  float c0 = a11 * a22 - a12 * a21, c1 = a12 * a20 - a10 * a22, c2 = a10 * a21 - a11 * a20;
  float det = a00 * c0 + a01 * c1 + a02 * c2;
  if (k64_fabsf(det) < 1e-20f) return 0;
  float id = 1.f / det;
  float i00 = c0 * id, i01 = (a02 * a21 - a01 * a22) * id, i02 = (a01 * a12 - a02 * a11) * id;
  float i10 = c1 * id, i11 = (a00 * a22 - a02 * a20) * id, i12 = (a02 * a10 - a00 * a12) * id;
  float i20 = c2 * id, i21 = (a01 * a20 - a00 * a21) * id, i22 = (a00 * a11 - a01 * a10) * id;
  out->m[0][0] = i00; out->m[0][1] = i01; out->m[0][2] = i02; out->m[0][3] = 0.f;
  out->m[1][0] = i10; out->m[1][1] = i11; out->m[1][2] = i12; out->m[1][3] = 0.f;
  out->m[2][0] = i20; out->m[2][1] = i21; out->m[2][2] = i22; out->m[2][3] = 0.f;
  out->m[3][0] = -(i00 * tx + i10 * ty + i20 * tz);
  out->m[3][1] = -(i01 * tx + i11 * ty + i21 * tz);
  out->m[3][2] = -(i02 * tx + i12 * ty + i22 * tz);
  out->m[3][3] = 1.f;
  return 1;
}

int k64_mat4_inverse(k64_mat4_t *out, const k64_mat4_t *m) {
  // Laplace expansion with the 2x2 minors of the first (s) and last (c) column pairs. The inverse
  // of the transpose is the transpose of the inverse, so the column-major layout needs no special
  // case: the formulas read m[i][j] as a row-major aij.
  const float (*a)[4] = m->m;
  float s0 = a[0][0] * a[1][1] - a[1][0] * a[0][1];
  float s1 = a[0][0] * a[1][2] - a[1][0] * a[0][2];
  float s2 = a[0][0] * a[1][3] - a[1][0] * a[0][3];
  float s3 = a[0][1] * a[1][2] - a[1][1] * a[0][2];
  float s4 = a[0][1] * a[1][3] - a[1][1] * a[0][3];
  float s5 = a[0][2] * a[1][3] - a[1][2] * a[0][3];
  float c5 = a[2][2] * a[3][3] - a[3][2] * a[2][3];
  float c4 = a[2][1] * a[3][3] - a[3][1] * a[2][3];
  float c3 = a[2][1] * a[3][2] - a[3][1] * a[2][2];
  float c2 = a[2][0] * a[3][3] - a[3][0] * a[2][3];
  float c1 = a[2][0] * a[3][2] - a[3][0] * a[2][2];
  float c0 = a[2][0] * a[3][1] - a[3][0] * a[2][1];
  float det = s0 * c5 - s1 * c4 + s2 * c3 + s3 * c2 - s4 * c1 + s5 * c0;
  if (k64_fabsf(det) < 1e-20f) return 0;
  float id = 1.f / det;
  float a00 = a[0][0], a01 = a[0][1], a02 = a[0][2], a03 = a[0][3];
  float a10 = a[1][0], a11 = a[1][1], a12 = a[1][2], a13 = a[1][3];
  float a20 = a[2][0], a21 = a[2][1], a22 = a[2][2], a23 = a[2][3];
  float a30 = a[3][0], a31 = a[3][1], a32 = a[3][2], a33 = a[3][3];
  float r[4][4];
  r[0][0] = ( a11 * c5 - a12 * c4 + a13 * c3) * id;
  r[0][1] = (-a01 * c5 + a02 * c4 - a03 * c3) * id;
  r[0][2] = ( a31 * s5 - a32 * s4 + a33 * s3) * id;
  r[0][3] = (-a21 * s5 + a22 * s4 - a23 * s3) * id;
  r[1][0] = (-a10 * c5 + a12 * c2 - a13 * c1) * id;
  r[1][1] = ( a00 * c5 - a02 * c2 + a03 * c1) * id;
  r[1][2] = (-a30 * s5 + a32 * s2 - a33 * s1) * id;
  r[1][3] = ( a20 * s5 - a22 * s2 + a23 * s1) * id;
  r[2][0] = ( a10 * c4 - a11 * c2 + a13 * c0) * id;
  r[2][1] = (-a00 * c4 + a01 * c2 - a03 * c0) * id;
  r[2][2] = ( a30 * s4 - a31 * s2 + a33 * s0) * id;
  r[2][3] = (-a20 * s4 + a21 * s2 - a23 * s0) * id;
  r[3][0] = (-a10 * c3 + a11 * c1 - a12 * c0) * id;
  r[3][1] = ( a00 * c3 - a01 * c1 + a02 * c0) * id;
  r[3][2] = (-a30 * s3 + a31 * s1 - a32 * s0) * id;
  r[3][3] = ( a20 * s3 - a21 * s1 + a22 * s0) * id;
  for (int c = 0; c < 4; c++) for (int i = 0; i < 4; i++) out->m[c][i] = r[c][i];
  return 1;
}

k64_vec3_t k64_mat4_mul_vec3(const k64_mat4_t *m, k64_vec3_t p) {
  return (k64_vec3_t){
    m->m[0][0] * p.x + m->m[1][0] * p.y + m->m[2][0] * p.z + m->m[3][0],
    m->m[0][1] * p.x + m->m[1][1] * p.y + m->m[2][1] * p.z + m->m[3][1],
    m->m[0][2] * p.x + m->m[1][2] * p.y + m->m[2][2] * p.z + m->m[3][2],
  };
}

k64_vec3_t k64_mat4_mul_dir(const k64_mat4_t *m, k64_vec3_t d) {
  return (k64_vec3_t){
    m->m[0][0] * d.x + m->m[1][0] * d.y + m->m[2][0] * d.z,
    m->m[0][1] * d.x + m->m[1][1] * d.y + m->m[2][1] * d.z,
    m->m[0][2] * d.x + m->m[1][2] * d.y + m->m[2][2] * d.z,
  };
}

// ---- quaternions --------------------------------------------------------------------------------

k64_quat_t k64_quat_from_axis_angle(k64_vec3_t axis, float angle) {
  k64_vec3_t u = k64_vec3_normalize(axis);
  if (u.x == 0.f && u.y == 0.f && u.z == 0.f) return k64_quat_identity();
  float h = angle * 0.5f, s = k64_sinf(h);
  return (k64_quat_t){ u.x * s, u.y * s, u.z * s, k64_cosf(h) };
}

k64_quat_t k64_quat_mul(k64_quat_t a, k64_quat_t b) {
  return (k64_quat_t){
    a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
    a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
    a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
    a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
  };
}

k64_quat_t k64_quat_normalize(k64_quat_t q) {
  float l2 = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
  if (l2 <= 0.f) return k64_quat_identity();
  float il = 1.f / k64_sqrtf(l2);
  return (k64_quat_t){ q.x * il, q.y * il, q.z * il, q.w * il };
}

static float quat_dot(k64_quat_t a, k64_quat_t b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }

k64_quat_t k64_quat_nlerp(k64_quat_t a, k64_quat_t b, float t) {
  float sg = quat_dot(a, b) < 0.f ? -1.f : 1.f;     // shortest arc: flip b into a's hemisphere
  k64_quat_t q = {
    a.x + (b.x * sg - a.x) * t, a.y + (b.y * sg - a.y) * t,
    a.z + (b.z * sg - a.z) * t, a.w + (b.w * sg - a.w) * t,
  };
  return k64_quat_normalize(q);
}

k64_quat_t k64_quat_slerp(k64_quat_t a, k64_quat_t b, float t) {
  float d = quat_dot(a, b);
  float sg = 1.f;
  if (d < 0.f) { d = -d; sg = -1.f; }
  if (d > 0.9995f) return k64_quat_nlerp(a, b, t);   // sin(theta) ~ 0: the arc is a straight line
  float th = k64_acosf(d);
  float is = 1.f / k64_sinf(th);
  float wa = k64_sinf((1.f - t) * th) * is, wb = k64_sinf(t * th) * is * sg;
  return k64_quat_normalize((k64_quat_t){
    a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb });
}

k64_vec3_t k64_quat_rotate_vec3(k64_quat_t q, k64_vec3_t v) {
  // v' = v + w * t + u x t with t = 2 (u x v), u = (x, y, z)
  k64_vec3_t u = { q.x, q.y, q.z };
  k64_vec3_t t = k64_vec3_scale(k64_vec3_cross(u, v), 2.f);
  return k64_vec3_add(k64_vec3_add(v, k64_vec3_scale(t, q.w)), k64_vec3_cross(u, t));
}

void k64_quat_to_mat4(k64_mat4_t *m, k64_quat_t q) {
  float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
  float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
  float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
  k64_mat4_identity(m);
  m->m[0][0] = 1.f - 2.f * (yy + zz); m->m[0][1] = 2.f * (xy + wz);       m->m[0][2] = 2.f * (xz - wy);
  m->m[1][0] = 2.f * (xy - wz);       m->m[1][1] = 1.f - 2.f * (xx + zz); m->m[1][2] = 2.f * (yz + wx);
  m->m[2][0] = 2.f * (xz + wy);       m->m[2][1] = 2.f * (yz - wx);       m->m[2][2] = 1.f - 2.f * (xx + yy);
}

void k64_mat4_from_trs(k64_mat4_t *m, k64_vec3_t pos, k64_quat_t quat, k64_vec3_t scale) {
  k64_quat_to_mat4(m, quat);
  for (int r = 0; r < 3; r++) { m->m[0][r] *= scale.x; m->m[1][r] *= scale.y; m->m[2][r] *= scale.z; }
  m->m[3][0] = pos.x; m->m[3][1] = pos.y; m->m[3][2] = pos.z;
}

// ---- projection ---------------------------------------------------------------------------------

int k64_project(k64_vec3_t *out, const k64_mat4_t *mvp, k64_vec3_t p, float vx, float vy, float vw, float vh) {
  float cx = mvp->m[0][0] * p.x + mvp->m[1][0] * p.y + mvp->m[2][0] * p.z + mvp->m[3][0];
  float cy = mvp->m[0][1] * p.x + mvp->m[1][1] * p.y + mvp->m[2][1] * p.z + mvp->m[3][1];
  float cz = mvp->m[0][2] * p.x + mvp->m[1][2] * p.y + mvp->m[2][2] * p.z + mvp->m[3][2];
  float cw = mvp->m[0][3] * p.x + mvp->m[1][3] * p.y + mvp->m[2][3] * p.z + mvp->m[3][3];
  if (cw <= 1e-6f) return 0;
  float iw = 1.f / cw;
  out->x = vx + (cx * iw * 0.5f + 0.5f) * vw;
  out->y = vy + (0.5f - cy * iw * 0.5f) * vh;
  out->z = cz * iw * 0.5f + 0.5f;
  return 1;
}
