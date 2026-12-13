// Demo 33 — CPU math: vec3, inverse trig, matrix inverse / ortho / project, quaternions,
// frustum culling and the matrix stack (k64/fmath.h, k64/frustum.h, k64/mtxstack.h).
// Self-test: checks every function against known values or against an independent path
// (inverse * M = I, quaternion vs rotate_x/y/z, T * R * S product, stack vs plain products).
#include <k64/k64.h>
#include <k64/frustum.h>

static u32 fails;
#define CHECK(c, ...)                              \
  do {                                             \
    if (!(c)) {                                    \
      fails++;                                     \
      k64_printf("[33_math] FAIL " __VA_ARGS__);   \
      k64_printf("\n");                            \
    }                                              \
  } while (0)

static bool near(float a, float b, float eps) { return k64_fabsf(a - b) <= eps; }
// Largest |a - b| over the 16 elements.
static float mat_diff(const k64_mat4_t *a, const k64_mat4_t *b) {
  float d = 0.f;
  for (int c = 0; c < 4; c++)
    for (int r = 0; r < 4; r++) {
      float e = k64_fabsf(a->m[c][r] - b->m[c][r]);
      if (e > d) d = e;
    }
  return d;
}
static bool vnear(k64_vec3_t a, k64_vec3_t b, float eps) {
  return near(a.x, b.x, eps) && near(a.y, b.y, eps) && near(a.z, b.z, eps);
}
// Prints a float with 3 decimals (the debug printf has no %f).
#define F3(f) ((int)((f) * 1000.f))

static void test_vec3(void) {
  k64_vec3_t x = { 1, 0, 0 }, y = { 0, 1, 0 };
  CHECK(vnear(k64_vec3_cross(x, y), (k64_vec3_t){ 0, 0, 1 }, 1e-6f), "cross");
  CHECK(near(k64_vec3_dot((k64_vec3_t){ 1, 2, 3 }, (k64_vec3_t){ 4, -5, 6 }), 12.f, 1e-5f), "dot");
  CHECK(near(k64_vec3_len((k64_vec3_t){ 3, 4, 0 }), 5.f, 1e-5f), "len");
  k64_vec3_t n = k64_vec3_normalize((k64_vec3_t){ 0, 0, 7 });
  CHECK(vnear(n, (k64_vec3_t){ 0, 0, 1 }, 1e-6f), "normalize");
  CHECK(vnear(k64_vec3_normalize((k64_vec3_t){ 0, 0, 0 }), (k64_vec3_t){ 0, 0, 0 }, 0.f), "normalize zero");
  CHECK(vnear(k64_vec3_lerp((k64_vec3_t){ 0, 2, 4 }, (k64_vec3_t){ 2, 4, 8 }, 0.5f), (k64_vec3_t){ 1, 3, 6 }, 1e-6f), "lerp");
  CHECK(vnear(k64_vec3_sub(k64_vec3_add(x, y), y), x, 1e-6f), "add/sub");
  CHECK(vnear(k64_vec3_scale(x, 3.f), (k64_vec3_t){ 3, 0, 0 }, 1e-6f), "scale");
}

static void test_trig(void) {
  const float pi = K64_PI;
  CHECK(near(k64_atan2f(1, 1), pi / 4, 1e-3f), "atan2(1,1) %d", F3(k64_atan2f(1, 1)));
  CHECK(near(k64_atan2f(1, 0), pi / 2, 1e-3f), "atan2(1,0)");
  CHECK(near(k64_atan2f(0, 1), 0.f, 1e-3f), "atan2(0,1)");
  CHECK(near(k64_atan2f(-1, 0), -pi / 2, 1e-3f), "atan2(-1,0)");
  CHECK(near(k64_atan2f(0, -1), pi, 1e-3f), "atan2(0,-1)");
  CHECK(near(k64_atan2f(-1, -1), -3 * pi / 4, 1e-3f), "atan2(-1,-1)");
  CHECK(k64_atan2f(0, 0) == 0.f, "atan2(0,0)");
  CHECK(near(k64_acosf(0.5f), pi / 3, 1e-3f), "acos(.5)");
  CHECK(near(k64_acosf(1.f), 0.f, 1e-3f), "acos(1)");
  CHECK(near(k64_acosf(-1.f), pi, 1e-3f), "acos(-1)");
  CHECK(near(k64_acosf(2.f), 0.f, 1e-3f), "acos clamps");
  CHECK(near(k64_asinf(0.5f), pi / 6, 1e-3f), "asin(.5)");
  CHECK(near(k64_asinf(-1.f), -pi / 2, 1e-3f), "asin(-1)");
  // Sweep: atan2(sin a, cos a) = a, acos(cos a) = |a| for a in [0, pi].
  float worst = 0.f;
  for (int i = -179; i <= 179; i++) {
    float a = i * (pi / 180.f);
    float e = k64_fabsf(k64_atan2f(k64_sinf(a), k64_cosf(a)) - a);
    if (e > worst) worst = e;
    if (i >= 0) {
      e = k64_fabsf(k64_acosf(k64_cosf(a)) - a);
      if (i >= 10 && i <= 170 && e > worst) worst = e;   // acos(cos a) is ill-conditioned near 0 and pi
    }
  }
  CHECK(worst < 1e-3f, "sweep error %d e-3", F3(worst));
  k64_printf("[33_math] trig sweep max error %d e-3 rad\n", F3(worst));
}

static void test_matrices(void) {
  k64_mat4_t id, t, r, s, m, inv, prod;
  k64_mat4_identity(&id);

  // Affine: T * Ry * Rx * S
  k64_mat4_translate(&t, 3.f, -2.f, 5.f);
  k64_mat4_rotate_y(&r, 0.7f);
  k64_mat4_scale(&s, 2.f, 0.5f, 3.f);
  k64_mat4_mul(&m, &t, &r);
  k64_mat4_rotate_x(&r, -0.4f);
  k64_mat4_mul(&m, &m, &r);
  k64_mat4_mul(&m, &m, &s);
  CHECK(k64_mat4_inverse_affine(&inv, &m) == 1, "inverse_affine ok");
  k64_mat4_mul(&prod, &inv, &m);
  CHECK(mat_diff(&prod, &id) < 1e-4f, "inverse_affine * M = %d e-3 off I", F3(mat_diff(&prod, &id)));
  k64_mat4_t inv2;
  CHECK(k64_mat4_inverse(&inv2, &m) == 1, "inverse ok (affine input)");
  CHECK(mat_diff(&inv, &inv2) < 1e-4f, "inverse vs inverse_affine %d e-3", F3(mat_diff(&inv, &inv2)));

  // General: a view-projection
  k64_mat4_t proj, view;
  k64_mat4_perspective(&proj, 60.f * K64_PI / 180.f, 4.f / 3.f, 1.f, 100.f);
  k64_mat4_lookat(&view, (k64_vec3_t){ 4, 3, 9 }, (k64_vec3_t){ 0, 1, 0 }, (k64_vec3_t){ 0, 1, 0 });
  k64_mat4_mul(&m, &proj, &view);
  CHECK(k64_mat4_inverse(&inv, &m) == 1, "inverse VP ok");
  k64_mat4_mul(&prod, &inv, &m);
  CHECK(mat_diff(&prod, &id) < 2e-3f, "inverse VP * VP = %d e-3 off I", F3(mat_diff(&prod, &id)));
  k64_mat4_t aliased = m;
  CHECK(k64_mat4_inverse(&aliased, &aliased) == 1 && mat_diff(&aliased, &inv) < 1e-6f, "inverse aliasing");

  // Singular
  k64_mat4_scale(&s, 1.f, 0.f, 1.f);
  k64_mat4_t keep = inv;
  CHECK(k64_mat4_inverse(&inv, &s) == 0, "inverse singular");
  CHECK(k64_mat4_inverse_affine(&inv, &s) == 0, "inverse_affine singular");
  CHECK(mat_diff(&inv, &keep) == 0.f, "singular leaves out untouched");

  // Point / direction
  k64_mat4_translate(&t, 1.f, 2.f, 3.f);
  CHECK(vnear(k64_mat4_mul_vec3(&t, (k64_vec3_t){ 1, 1, 1 }), (k64_vec3_t){ 2, 3, 4 }, 1e-6f), "mul_vec3");
  CHECK(vnear(k64_mat4_mul_dir(&t, (k64_vec3_t){ 1, 1, 1 }), (k64_vec3_t){ 1, 1, 1 }, 1e-6f), "mul_dir");

  // Ortho + project: box -1..1, near 1 .. far 10 (eye looks down -Z)
  k64_mat4_t o;
  k64_mat4_ortho(&o, -1.f, 1.f, -1.f, 1.f, 1.f, 10.f);
  k64_vec3_t p;
  CHECK(k64_project(&p, &o, (k64_vec3_t){ -1, 1, -1 }, 0, 0, 320, 240) && vnear(p, (k64_vec3_t){ 0, 0, 0 }, 1e-4f),
        "ortho near top-left %d %d %d", F3(p.x), F3(p.y), F3(p.z));
  CHECK(k64_project(&p, &o, (k64_vec3_t){ 1, -1, -10 }, 0, 0, 320, 240) && vnear(p, (k64_vec3_t){ 320, 240, 1 }, 1e-3f),
        "ortho far bottom-right %d %d %d", F3(p.x), F3(p.y), F3(p.z));
  CHECK(k64_project(&p, &o, (k64_vec3_t){ 0, 0, -5.5f }, 10, 20, 100, 50) && vnear(p, (k64_vec3_t){ 60, 45, 0.5f }, 1e-3f),
        "ortho centre with viewport offset");
  // Perspective: 90 degrees, square
  k64_mat4_perspective(&proj, K64_PI / 2.f, 1.f, 1.f, 100.f);
  CHECK(k64_project(&p, &proj, (k64_vec3_t){ 0, 0, -10 }, 0, 0, 320, 240) && near(p.x, 160.f, 0.05f) && near(p.y, 120.f, 0.05f),
        "persp centre %d %d", F3(p.x), F3(p.y));
  CHECK(k64_project(&p, &proj, (k64_vec3_t){ 10, 10, -10 }, 0, 0, 320, 240) && near(p.x, 320.f, 0.1f) && near(p.y, 0.f, 0.1f),
        "persp corner %d %d", F3(p.x), F3(p.y));
  k64_vec3_t untouched = { 7, 8, 9 };
  p = untouched;
  CHECK(k64_project(&p, &proj, (k64_vec3_t){ 0, 0, 5 }, 0, 0, 320, 240) == 0, "behind camera");
  CHECK(vnear(p, untouched, 0.f), "behind camera leaves out untouched");
}

static void test_quat(void) {
  k64_vec3_t X = { 1, 0, 0 }, Y = { 0, 1, 0 }, Z = { 0, 0, 1 };
  k64_mat4_t a, b;
  const float ang = 0.9f;
  k64_quat_to_mat4(&a, k64_quat_from_axis_angle(X, ang)); k64_mat4_rotate_x(&b, ang);
  CHECK(mat_diff(&a, &b) < 2e-4f, "quat X vs rotate_x %d e-3", F3(mat_diff(&a, &b)));
  k64_quat_to_mat4(&a, k64_quat_from_axis_angle(Y, -ang)); k64_mat4_rotate_y(&b, -ang);
  CHECK(mat_diff(&a, &b) < 2e-4f, "quat Y vs rotate_y");
  k64_quat_to_mat4(&a, k64_quat_from_axis_angle(Z, 2.f)); k64_mat4_rotate_z(&b, 2.f);
  CHECK(mat_diff(&a, &b) < 2e-4f, "quat Z vs rotate_z");

  k64_quat_t id = k64_quat_identity();
  k64_quat_t qy = k64_quat_from_axis_angle(Y, K64_PI / 2.f);
  CHECK(vnear(k64_quat_rotate_vec3(qy, X), (k64_vec3_t){ 0, 0, -1 }, 2e-4f), "rotate_vec3 90 about Y");
  CHECK(vnear(k64_quat_rotate_vec3(id, (k64_vec3_t){ 1, 2, 3 }), (k64_vec3_t){ 1, 2, 3 }, 1e-6f), "identity rotate");

  // mul order: (qy * qx) applies qx first, like Ry * Rx
  k64_quat_t qx = k64_quat_from_axis_angle(X, 0.5f);
  k64_quat_t qm = k64_quat_mul(qy, qx);
  k64_mat4_t ry, rx;
  k64_mat4_rotate_y(&ry, K64_PI / 2.f); k64_mat4_rotate_x(&rx, 0.5f); k64_mat4_mul(&b, &ry, &rx);
  k64_quat_to_mat4(&a, qm);
  CHECK(mat_diff(&a, &b) < 3e-4f, "quat mul order");
  k64_quat_t big = { 0, 3, 0, 4 };
  k64_quat_t nn = k64_quat_normalize(big);
  CHECK(near(nn.y, 0.6f, 1e-5f) && near(nn.w, 0.8f, 1e-5f), "normalize");
  CHECK(k64_quat_normalize((k64_quat_t){ 0, 0, 0, 0 }).w == 1.f, "normalize zero");

  // slerp / nlerp extremes and midpoint
  k64_quat_t s0 = k64_quat_slerp(id, qy, 0.f), s1 = k64_quat_slerp(id, qy, 1.f);
  CHECK(near(s0.w, 1.f, 1e-3f) && near(s0.y, 0.f, 1e-3f), "slerp t=0");
  CHECK(near(s1.w, qy.w, 1e-3f) && near(s1.y, qy.y, 1e-3f), "slerp t=1");
  k64_quat_t sm = k64_quat_slerp(id, qy, 0.5f);
  k64_quat_t q45 = k64_quat_from_axis_angle(Y, K64_PI / 4.f);
  CHECK(near(sm.y, q45.y, 1e-3f) && near(sm.w, q45.w, 1e-3f), "slerp midpoint");
  k64_quat_t neg = { -qy.x, -qy.y, -qy.z, -qy.w };   // same rotation, other hemisphere
  k64_quat_t sn = k64_quat_slerp(id, neg, 0.5f);      // must still take the short way
  CHECK(near(sn.y, q45.y, 1e-3f) && near(sn.w, q45.w, 1e-3f), "slerp short path");
  k64_quat_t nl = k64_quat_nlerp(id, neg, 0.5f);
  CHECK(near(nl.y, q45.y, 2e-2f) && near(nl.w, q45.w, 2e-2f), "nlerp short path");
  k64_quat_t sc = k64_quat_slerp(qy, qy, 0.3f);
  CHECK(near(sc.y, qy.y, 1e-3f), "slerp equal inputs");

  // TRS = T * R * S
  k64_vec3_t pos = { 1, -2, 3 }, scl = { 2, 3, 0.5f };
  k64_mat4_t trs, t, r, s, e;
  k64_mat4_from_trs(&trs, pos, qm, scl);
  k64_mat4_translate(&t, pos.x, pos.y, pos.z);
  k64_quat_to_mat4(&r, qm);
  k64_mat4_scale(&s, scl.x, scl.y, scl.z);
  k64_mat4_mul(&e, &t, &r); k64_mat4_mul(&e, &e, &s);
  CHECK(mat_diff(&trs, &e) < 1e-5f, "from_trs");
}

static void test_frustum(void) {
  k64_mat4_t proj;
  k64_frustum_t f;
  k64_mat4_perspective(&proj, K64_PI / 2.f, 1.f, 1.f, 100.f);
  k64_frustum_from_matrix(&f, &proj);                // eye at the origin looking down -Z
  CHECK(k64_frustum_sphere(&f, (k64_vec3_t){ 0, 0, -10 }, 1.f) == 1, "sphere in front");
  CHECK(k64_frustum_sphere(&f, (k64_vec3_t){ 0, 0, 10 }, 1.f) == 0, "sphere behind");
  CHECK(k64_frustum_sphere(&f, (k64_vec3_t){ 50, 0, -10 }, 1.f) == 0, "sphere far right");
  CHECK(k64_frustum_sphere(&f, (k64_vec3_t){ 10.5f, 0, -10 }, 1.f) == 1, "sphere cutting the right plane");
  CHECK(k64_frustum_sphere(&f, (k64_vec3_t){ 0, 0, -200 }, 1.f) == 0, "sphere beyond far");
  CHECK(k64_frustum_sphere(&f, (k64_vec3_t){ 0, 0, -0.2f }, 0.1f) == 0, "sphere before near");
  CHECK(k64_frustum_aabb(&f, (k64_vec3_t){ -1, -1, -11 }, (k64_vec3_t){ 1, 1, -9 }) == 1, "aabb inside");
  CHECK(k64_frustum_aabb(&f, (k64_vec3_t){ 100, -1, -11 }, (k64_vec3_t){ 102, 1, -9 }) == 0, "aabb right");
  CHECK(k64_frustum_aabb(&f, (k64_vec3_t){ -1, -1, 5 }, (k64_vec3_t){ 1, 1, 9 }) == 0, "aabb behind");
  CHECK(k64_frustum_aabb(&f, (k64_vec3_t){ -50, -50, -20 }, (k64_vec3_t){ 50, 50, -10 }) == 1, "aabb enclosing");
  CHECK(k64_frustum_aabb(&f, (k64_vec3_t){ 8, -1, -11 }, (k64_vec3_t){ 14, 1, -9 }) == 1, "aabb cutting");
  CHECK(k64_frustum_aabb(&f, (k64_vec3_t){ -1, -1, -300 }, (k64_vec3_t){ 1, 1, -200 }) == 0, "aabb beyond far");

  k64_mat4_t t;
  k64_vec3_t lo = { -1, -1, -1 }, hi = { 1, 1, 1 };
  k64_mat4_translate(&t, 0, 0, -10);
  CHECK(k64_frustum_aabb_xform(&f, &t, lo, hi) == 1, "xform box in front");
  k64_mat4_translate(&t, 0, 0, 10);
  CHECK(k64_frustum_aabb_xform(&f, &t, lo, hi) == 0, "xform box behind");
  k64_mat4_scale(&t, 100.f, 100.f, 100.f);
  t.m[3][2] = -50.f;
  CHECK(k64_frustum_aabb_xform(&f, &t, lo, hi) == 1, "xform scaled box reaches the frustum");

  // With a view matrix: world-space culling through the VP
  k64_mat4_t view, vp;
  k64_mat4_lookat(&view, (k64_vec3_t){ 0, 0, 20 }, (k64_vec3_t){ 0, 0, 0 }, (k64_vec3_t){ 0, 1, 0 });
  k64_mat4_mul(&vp, &proj, &view);
  k64_frustum_from_matrix(&f, &vp);
  CHECK(k64_frustum_sphere(&f, (k64_vec3_t){ 0, 0, 0 }, 1.f) == 1, "VP sphere at target");
  CHECK(k64_frustum_sphere(&f, (k64_vec3_t){ 0, 0, 30 }, 1.f) == 0, "VP sphere behind the eye");
}

static void test_stack(void) {
  k64_mtxstack_t s;
  k64_mtxstack_init(&s);
  CHECK(k64_mtxstack_depth(&s) == 1, "depth 1");
  k64_mat4_t id, e, t, r;
  k64_mat4_identity(&id);
  CHECK(mat_diff(k64_mtxstack_top(&s), &id) == 0.f, "init identity");
  CHECK(k64_mtxstack_pop(&s) == 0, "pop at base");

  k64_mtxstack_translate(&s, 1, 2, 3);
  k64_mtxstack_push(&s);
  k64_mtxstack_rotate_y(&s, 0.6f);
  k64_mtxstack_translate(&s, 1, 0, 0);
  k64_mtxstack_scale(&s, 2, 2, 2);
  // reference: T1 * Ry * T2 * S
  k64_mat4_translate(&e, 1, 2, 3);
  k64_mat4_rotate_y(&r, 0.6f); k64_mat4_mul(&e, &e, &r);
  k64_mat4_translate(&t, 1, 0, 0); k64_mat4_mul(&e, &e, &t);
  k64_mat4_scale(&t, 2, 2, 2); k64_mat4_mul(&e, &e, &t);
  CHECK(mat_diff(k64_mtxstack_top(&s), &e) < 1e-5f, "stack composition %d e-3", F3(mat_diff(k64_mtxstack_top(&s), &e)));
  CHECK(k64_mtxstack_depth(&s) == 2, "depth 2");

  k64_mtxfx_t a, b;
  k64_mat4_t vp;
  k64_mat4_perspective(&vp, 1.f, 1.3f, 1.f, 50.f);
  k64_mtxstack_to_fixed(&a, &s, &vp, 0.25f);
  k64_mat4_t m = e;
  for (int c = 0; c < 3; c++) for (int i = 0; i < 4; i++) m.m[c][i] *= 0.25f;
  k64_mat4_mul(&m, &vp, &m);
  k64_mtx_to_fixed(&b, &m);
  CHECK(__builtin_memcmp(&a, &b, sizeof a) == 0, "to_fixed matches viewproj * top * scale");

  k64_mtxstack_pop(&s);
  k64_mat4_translate(&e, 1, 2, 3);
  CHECK(mat_diff(k64_mtxstack_top(&s), &e) == 0.f, "pop restores parent");
  k64_mtxstack_load(&s, &id);
  CHECK(mat_diff(k64_mtxstack_top(&s), &id) == 0.f, "load");
  k64_mat4_translate(&t, 5, 0, 0);
  k64_mtxstack_mul(&s, &t);
  CHECK(near(k64_mtxstack_top(&s)->m[3][0], 5.f, 1e-6f), "mul");

  u32 pushed = 0;
  while (k64_mtxstack_push(&s)) pushed++;
  CHECK(pushed == K64_MTXSTACK_DEPTH - 1, "overflow after %u pushes", pushed);
  CHECK(k64_mtxstack_depth(&s) == K64_MTXSTACK_DEPTH, "full depth");
  CHECK(near(k64_mtxstack_top(&s)->m[3][0], 5.f, 1e-6f), "pushes copy the top");
}

int main(void) {
  test_vec3();
  test_trig();
  test_matrices();
  test_quat();
  test_frustum();
  test_stack();
  k64_printf("[33_math] self-test %s (%u failures)\n", fails ? "FAIL" : "PASS", fails);
  for (;;) {}
}
