// Small props shared by the showcase demos, built at load time with k64/geo.h (own shapes).
#pragma once
#include <k64/k64.h>
#include <k64/geo.h>

#define PROP_BARREL_Q 200     // quads prop_barrel needs (both levels)
#define PROP_BARREL_NEAR 10.f // metres: the detailed drum up to here, then the plain one

// Steel drum, 0.9 m tall, radius 0.3, base centre at the origin (+y up). Two levels in g: quads
// [0, *near_q) the detailed drum (chimes, two rolling hoops, hazard band, lid sunk inside the
// top chime with a bung), [*near_q, g->nq) the plain one (body, band, lid). Painted per part;
// the bound texture wraps once around. The collision stays a 0.3 m cylinder.
static inline void prop_barrel(k64_geo_t *g, const u8 paint[3], const u8 band[3], u32 *near_q) {
  const u32 S = 10;
  u8 dark[3] = { (u8)(paint[0] * 3 / 5), (u8)(paint[1] * 3 / 5), (u8)(paint[2] * 3 / 5) };
  const u8 *col[3] = { paint, dark, band };
  // y0, y1, r0, r1, colour (0 paint, 1 dark, 2 band)
  static const struct { float y0, y1, r0, r1; u8 c; } sec[] = {
    { 0.000f, 0.035f, 0.300f, 0.293f, 1 },                                         // bottom chime
    { 0.035f, 0.270f, 0.293f, 0.293f, 0 },                                         // body
    { 0.270f, 0.290f, 0.293f, 0.308f, 0 }, { 0.290f, 0.310f, 0.308f, 0.293f, 0 },   // hoop
    { 0.310f, 0.370f, 0.293f, 0.293f, 0 },
    { 0.370f, 0.530f, 0.294f, 0.294f, 2 },                                         // hazard band
    { 0.530f, 0.590f, 0.293f, 0.293f, 0 },
    { 0.590f, 0.610f, 0.293f, 0.308f, 0 }, { 0.610f, 0.630f, 0.308f, 0.293f, 0 },   // hoop
    { 0.630f, 0.865f, 0.293f, 0.293f, 0 },
    { 0.865f, 0.900f, 0.293f, 0.300f, 1 },                                         // top chime
  };
  for (u32 i = 0; i < sizeof sec / sizeof sec[0]; i++) {
    const u8 *c = col[sec[i].c];
    k64_geo_color(g, c[0], c[1], c[2]);
    float h = sec[i].y1 - sec[i].y0;
    k64_geo_cyl(g, (k64_vec3_t){ 0, sec[i].y0, 0 }, sec[i].r0, sec[i].r1, h, S, 1.f, h / 0.9f, false);
  }
  // lid sunk 2 cm inside the top chime: lid, bung, the chime's inner face and lip
  k64_geo_color(g, dark[0], dark[1], dark[2]);
  k64_geo_disc(g, (k64_vec3_t){ 0, 0.880f, 0 }, 0.288f, S, true);
  k64_geo_color(g, paint[0], paint[1], paint[2]);
  k64_geo_cyl(g, (k64_vec3_t){ 0.15f, 0.880f, 0.06f }, 0.035f, 0.032f, 0.016f, 6, 1.f, 0.1f, false);
  k64_geo_disc(g, (k64_vec3_t){ 0.15f, 0.896f, 0.06f }, 0.032f, 6, true);
  for (u32 s = 0; s < S; s++) {
    float a0 = 6.2831853f * s / S, a1 = 6.2831853f * (s + 1) / S;
    float c0 = k64_cosf(a0), s0 = k64_sinf(a0), c1 = k64_cosf(a1), s1 = k64_sinf(a1);
    // inner face (towards the axis)
    k64_geo_quad(g, (k64_vec3_t){ 0.288f * c0, 0.880f, 0.288f * s0 }, (k64_vec3_t){ 0.288f * c1, 0.880f, 0.288f * s1 },
                 (k64_vec3_t){ 0.288f * c1, 0.900f, 0.288f * s1 }, (k64_vec3_t){ 0.288f * c0, 0.900f, 0.288f * s0 }, 0.f, 0.f);
    // lip (facing up)
    k64_geo_quad(g, (k64_vec3_t){ 0.288f * c0, 0.900f, 0.288f * s0 }, (k64_vec3_t){ 0.288f * c1, 0.900f, 0.288f * s1 },
                 (k64_vec3_t){ 0.300f * c1, 0.900f, 0.300f * s1 }, (k64_vec3_t){ 0.300f * c0, 0.900f, 0.300f * s0 }, 0.f, 0.f);
  }
  *near_q = g->nq;
  // far: body, band, body, lid
  static const float far[4] = { 0.f, 0.37f, 0.53f, 0.9f };
  for (u32 i = 0; i < 3; i++) {
    const u8 *c = col[i == 1 ? 2 : 0];
    k64_geo_color(g, c[0], c[1], c[2]);
    float h = far[i + 1] - far[i];
    k64_geo_cyl(g, (k64_vec3_t){ 0, far[i], 0 }, 0.3f, 0.3f, h, 8, 1.f, h / 0.9f, false);
  }
  k64_geo_color(g, dark[0], dark[1], dark[2]);
  k64_geo_disc(g, (k64_vec3_t){ 0, 0.9f, 0 }, 0.3f, 8, true);
}

#define PROP_CRATE_Q 64       // quads prop_crate needs (both levels)
#define PROP_CRATE_NEAR 7.f   // metres: the framed crate up to here, then the plain box

// Wooden crate, 1.2 m cube, base centre at the origin. Near level: sunk panels inside a frame of
// edge battens and a diagonal brace on each side face; far level: the plain box. The bound
// texture (planks) covers each face once. The collision stays the 1.2 m box.
static inline void prop_crate(k64_geo_t *g, u32 *near_q) {
  const float h = 0.6f, b = 0.07f, in = 0.025f;          // half size, batten width, panel sink
  k64_geo_color(g, 200, 190, 170);
  // sunk panels: four sides and the top
  k64_geo_box(g, (k64_vec3_t){ -h + in, 0, -h + in }, (k64_vec3_t){ h - in, 2 * h - in, h - in }, 1.2f, 1.2f,
              K64_GEO_SIDES | K64_GEO_PY);
  // frame: 4 vertical posts, 4 bottom and 4 top battens (slightly darker wood)
  k64_geo_color(g, 170, 155, 130);
  for (int sx = -1; sx <= 1; sx += 2)
    for (int sz = -1; sz <= 1; sz += 2) {
      float x = sx * (h - b / 2), z = sz * (h - b / 2);
      k64_geo_box(g, (k64_vec3_t){ x - b / 2, 0, z - b / 2 }, (k64_vec3_t){ x + b / 2, 2 * h, z + b / 2 }, 0.3f, 1.2f,
                  K64_GEO_SIDES | K64_GEO_PY);
    }
  for (int k = 0; k < 2; k++) {
    float y0 = k ? 2 * h - b : 0.f, y1 = y0 + b;
    k64_geo_box(g, (k64_vec3_t){ -h + b, y0, -h }, (k64_vec3_t){ h - b, y1, -h + b }, 1.2f, 0.3f, K64_GEO_NZ | K64_GEO_PY);
    k64_geo_box(g, (k64_vec3_t){ -h + b, y0, h - b }, (k64_vec3_t){ h - b, y1, h }, 1.2f, 0.3f, K64_GEO_PZ | K64_GEO_PY);
    k64_geo_box(g, (k64_vec3_t){ -h, y0, -h + b }, (k64_vec3_t){ -h + b, y1, h - b }, 1.2f, 0.3f, K64_GEO_NX | K64_GEO_PY);
    k64_geo_box(g, (k64_vec3_t){ h - b, y0, -h + b }, (k64_vec3_t){ h, y1, h - b }, 1.2f, 0.3f, K64_GEO_PX | K64_GEO_PY);
  }
  // diagonal brace on each side face: a strip from bottom-left to top-right, standing proud
  for (int f = 0; f < 4; f++) {
    float yaw = 1.5707963f * f;
    k64_vec3_t ax = { k64_cosf(yaw), 0, -k64_sinf(yaw) }, az = { k64_sinf(yaw), 0, k64_cosf(yaw) };
    // face plane at az * h, running along ax
    float u0 = -h + b, u1 = h - b, v0 = b, v1 = 2 * h - b, w = b * 0.6f, o = h + 0.004f;
#define PC(u, v, d) ((k64_vec3_t){ ax.x * (u) + az.x * (d), (v), ax.z * (u) + az.z * (d) })
    k64_geo_quad(g, PC(u0, v0, o), PC(u0 + w, v0, o), PC(u1, v1 - w, o), PC(u1, v1, o), 0.f, 0.f);
    k64_geo_quad(g, PC(u0, v0, o - 0.03f), PC(u0, v0, o), PC(u1, v1, o), PC(u1, v1, o - 0.03f), 0.f, 0.f);
#undef PC
  }
  *near_q = g->nq;
  k64_geo_color(g, 190, 178, 155);
  k64_geo_box(g, (k64_vec3_t){ -h, 0, -h }, (k64_vec3_t){ h, 2 * h, h }, 1.2f, 1.2f, K64_GEO_SIDES | K64_GEO_PY);
}

#define PROP_CONTAINER_Q 160      // quads prop_container needs (both levels)
#define PROP_CONTAINER_NEAR 12.f  // metres: the detailed container up to here

// Shipping container 6 x 2.6 x 2.4 m along x, base centre at the origin, painted `col`. Near level:
// corrugated side walls (alternating sunk / proud strips every 0.3 m), corner posts and rails,
// cargo doors at -x with four locking bars and handles, corrugated roof; far level: the box with
// a door face. The bound texture tiles every 2 m.
static inline void prop_container(k64_geo_t *g, const u8 col[3], u32 *near_q) {
  const float hx = 3.f, hz = 1.2f, H = 2.6f, p = 0.12f, rib = 0.25f, d = 0.04f;
  u8 dk[3] = { (u8)(col[0] * 3 / 4), (u8)(col[1] * 3 / 4), (u8)(col[2] * 3 / 4) };
  // corrugated long walls: proud strips (col) on sunk strips (dark)
  for (int s = -1; s <= 1; s += 2) {
    float z = s * hz;
    int n = (int)((2 * (hx - p)) / rib);
    for (int i = 0; i < n; i++) {
      float x0 = -hx + p + i * rib, x1 = x0 + rib;
      bool up = i & 1;
      float zz = z - (up ? 0 : s * d);
      k64_geo_color(g, up ? col[0] : dk[0], up ? col[1] : dk[1], up ? col[2] : dk[2]);
      if (s > 0) k64_geo_quad(g, (k64_vec3_t){ x0, p, zz }, (k64_vec3_t){ x1, p, zz }, (k64_vec3_t){ x1, H - p, zz },
                              (k64_vec3_t){ x0, H - p, zz }, 2.f, 2.f);
      else k64_geo_quad(g, (k64_vec3_t){ x1, p, zz }, (k64_vec3_t){ x0, p, zz }, (k64_vec3_t){ x0, H - p, zz },
                        (k64_vec3_t){ x1, H - p, zz }, 2.f, 2.f);
    }
  }
  // front end wall (+x) and the roof, slightly sunk
  k64_geo_color(g, dk[0], dk[1], dk[2]);
  k64_geo_box(g, (k64_vec3_t){ -hx + p, p, -hz + p }, (k64_vec3_t){ hx - d, H - d, hz - p }, 2.f, 2.f,
              K64_GEO_PX | K64_GEO_PY);
  // cargo doors (-x): two leaves, a seam, four locking bars with handles
  k64_geo_color(g, col[0], col[1], col[2]);
  k64_geo_box(g, (k64_vec3_t){ -hx + d, p, -hz + p }, (k64_vec3_t){ hx - p, H - p, hz - p }, 2.f, 2.f, K64_GEO_NX);
  k64_geo_color(g, 40, 40, 42);
  k64_geo_box(g, (k64_vec3_t){ -hx + d - 0.01f, p, -0.01f }, (k64_vec3_t){ -hx + d, H - p, 0.01f }, 0.f, 0.f, K64_GEO_NX);
  k64_geo_color(g, 150, 150, 152);
  for (int i = 0; i < 4; i++) {
    float z = -hz + 0.35f + i * 0.567f;
    k64_geo_box(g, (k64_vec3_t){ -hx + d - 0.05f, p + 0.05f, z - 0.02f }, (k64_vec3_t){ -hx + d - 0.01f, H - p - 0.05f, z + 0.02f },
                0.f, 0.f, K64_GEO_NX | K64_GEO_PZ | K64_GEO_NZ);
    k64_geo_box(g, (k64_vec3_t){ -hx + d - 0.08f, 1.0f, z - 0.02f }, (k64_vec3_t){ -hx + d - 0.05f, 1.05f, z + 0.18f },
                0.f, 0.f, K64_GEO_NX | K64_GEO_PY);
  }
  // frame: corner posts and top / bottom rails (dark)
  k64_geo_color(g, dk[0] * 3 / 4, dk[1] * 3 / 4, dk[2] * 3 / 4);
  for (int sx = -1; sx <= 1; sx += 2)
    for (int sz = -1; sz <= 1; sz += 2) {
      float x = sx * (hx - p / 2), z = sz * (hz - p / 2);
      k64_geo_box(g, (k64_vec3_t){ x - p / 2, 0, z - p / 2 }, (k64_vec3_t){ x + p / 2, H, z + p / 2 }, 0.f, 0.f,
                  K64_GEO_SIDES | K64_GEO_PY);
    }
  for (int k = 0; k < 2; k++) {
    float y0 = k ? H - p : 0.f, y1 = y0 + p;
    for (int s = -1; s <= 1; s += 2) {
      k64_geo_box(g, (k64_vec3_t){ -hx + p, y0, s * hz - p / 2 - (s > 0 ? p / 2 : -p / 2) },
                  (k64_vec3_t){ hx - p, y1, s * hz + p / 2 - (s > 0 ? p / 2 : -p / 2) }, 2.f, 0.f,
                  (s > 0 ? K64_GEO_PZ : K64_GEO_NZ) | K64_GEO_PY);
      k64_geo_box(g, (k64_vec3_t){ s * hx - p / 2 - (s > 0 ? p / 2 : -p / 2), y0, -hz + p },
                  (k64_vec3_t){ s * hx + p / 2 - (s > 0 ? p / 2 : -p / 2), y1, hz - p }, 2.f, 0.f,
                  (s > 0 ? K64_GEO_PX : K64_GEO_NX) | K64_GEO_PY);
    }
  }
  *near_q = g->nq;
  // far: walls and roof, darker door end
  k64_geo_color(g, col[0], col[1], col[2]);
  k64_geo_box(g, (k64_vec3_t){ -hx, 0, -hz }, (k64_vec3_t){ hx, H, hz }, 2.f, 2.f, K64_GEO_ALL & ~(K64_GEO_NY | K64_GEO_NX));
  k64_geo_color(g, dk[0], dk[1], dk[2]);
  k64_geo_box(g, (k64_vec3_t){ -hx, 0, -hz }, (k64_vec3_t){ hx, H, hz }, 2.f, 2.f, K64_GEO_NX);
}

// ---- street furniture, emitted into the static world chunks: shapes at the local origin,
// placed by the caller with k64_geo_place (reset it afterwards) ----------------------------------

#define PROP_LAMP_Q 38          // quads prop_lamp adds
#define PROP_LAMP_LANTERN 0.42f // lantern height above the pole top

// Street lamp, pole top at height h: cast base, tapered pole, collar, a lantern that widens
// upwards (lit colour `glow`) under a pyramid roof with a finial. Untextured, vertex colours.
static inline void prop_lamp(k64_geo_t *g, float h, const u8 glow[3]) {
  const float L = PROP_LAMP_LANTERN;
  k64_geo_color(g, 40, 42, 44);
  k64_geo_box(g, (k64_vec3_t){ -0.17f, 0, -0.17f }, (k64_vec3_t){ 0.17f, 0.3f, 0.17f }, 1.f, 1.f, K64_GEO_SIDES | K64_GEO_PY);
  k64_geo_cyl(g, (k64_vec3_t){ 0, 0.3f, 0 }, 0.11f, 0.06f, h - 0.3f, 6, 1.f, 1.f, false);
  k64_geo_box(g, (k64_vec3_t){ -0.16f, h, -0.16f }, (k64_vec3_t){ 0.16f, h + 0.04f, 0.16f }, 1.f, 1.f, K64_GEO_ALL);
  k64_geo_color(g, glow[0], glow[1], glow[2]);
  k64_geo_cyl(g, (k64_vec3_t){ 0, h + 0.04f, 0 }, 0.17f, 0.23f, L - 0.06f, 4, 1.f, 1.f, false);
  k64_geo_color(g, 40, 42, 44);
  k64_geo_cyl(g, (k64_vec3_t){ 0, h + L - 0.02f, 0 }, 0.30f, 0.03f, 0.2f, 4, 1.f, 1.f, true);
  k64_geo_box(g, (k64_vec3_t){ -0.025f, h + L + 0.17f, -0.025f }, (k64_vec3_t){ 0.025f, h + L + 0.29f, 0.025f }, 1.f, 1.f,
              K64_GEO_SIDES | K64_GEO_PY);
}

#define PROP_BENCH_Q 75 // quads prop_bench adds

// Park bench 1.8 m along x, seat 0.45 m high, front towards -z, back rest at +z: two cast frames
// (front leg, raked back leg, seat rail, armrest), three seat slats and two back slats in `wood`.
static inline void prop_bench(k64_geo_t *g, const u8 wood[3]) {
  k64_geo_color(g, 44, 48, 46);
  for (int sx = -1; sx <= 1; sx += 2) {
    float x0 = sx * 0.78f - 0.025f, x1 = x0 + 0.05f;
    k64_geo_box(g, (k64_vec3_t){ x0, 0, -0.22f }, (k64_vec3_t){ x1, 0.42f, -0.17f }, 1.f, 1.f, K64_GEO_SIDES);
    k64_geo_box(g, (k64_vec3_t){ x0, 0.40f, -0.24f }, (k64_vec3_t){ x1, 0.44f, 0.22f }, 1.f, 1.f, K64_GEO_ALL);
    k64_geo_box(g, (k64_vec3_t){ x0, 0.62f, -0.26f }, (k64_vec3_t){ x1, 0.66f, 0.12f }, 1.f, 1.f, K64_GEO_ALL);
    k64_geo_box(g, (k64_vec3_t){ x0, 0.44f, -0.22f }, (k64_vec3_t){ x1, 0.62f, -0.18f }, 1.f, 1.f, K64_GEO_SIDES);
    // raked back leg: floor at z 0.12 up to the top of the back at z 0.26
    k64_vec3_t a0 = { x0, 0, 0.10f }, a1 = { x0, 0, 0.16f }, b0 = { x0, 0.88f, 0.22f }, b1 = { x0, 0.88f, 0.28f };
    k64_vec3_t c0 = { x1, 0, 0.10f }, c1 = { x1, 0, 0.16f }, d0 = { x1, 0.88f, 0.22f }, d1 = { x1, 0.88f, 0.28f };
    k64_geo_quad(g, c0, a0, b0, d0, 1.f, 1.f);   // front (-z)
    k64_geo_quad(g, a1, c1, d1, b1, 1.f, 1.f);   // back (+z)
    k64_geo_quad(g, a0, a1, b1, b0, 1.f, 1.f);   // -x
    k64_geo_quad(g, c1, c0, d0, d1, 1.f, 1.f);   // +x
  }
  k64_geo_color(g, wood[0], wood[1], wood[2]);
  for (int i = 0; i < 3; i++) {
    float z0 = -0.25f + 0.155f * i;
    k64_geo_box(g, (k64_vec3_t){ -0.9f, 0.44f, z0 }, (k64_vec3_t){ 0.9f, 0.475f, z0 + 0.13f }, 1.f, 1.f, K64_GEO_ALL & ~K64_GEO_NY);
  }
  for (int i = 0; i < 2; i++) {
    float y0 = 0.56f + 0.17f * i, z = 0.205f + 0.04f * i;
    k64_geo_box(g, (k64_vec3_t){ -0.9f, y0, z }, (k64_vec3_t){ 0.9f, y0 + 0.12f, z + 0.03f }, 1.f, 1.f, K64_GEO_ALL);
  }
}

#define PROP_BENCH_FAR_Q 14 // quads prop_bench_far adds
#define PROP_BENCH_NEAR 15.f

// Far level of prop_bench: the two side frames as slabs, the seat and the back as one board each.
static inline void prop_bench_far(k64_geo_t *g, const u8 wood[3]) {
  k64_geo_color(g, 44, 48, 46);
  for (int sx = -1; sx <= 1; sx += 2) {
    float x0 = sx * 0.78f - 0.025f;
    k64_geo_box(g, (k64_vec3_t){ x0, 0, -0.22f }, (k64_vec3_t){ x0 + 0.05f, 0.44f, 0.18f }, 1.f, 1.f, K64_GEO_NX | K64_GEO_PX);
  }
  k64_geo_color(g, wood[0], wood[1], wood[2]);
  k64_geo_box(g, (k64_vec3_t){ -0.9f, 0.44f, -0.25f }, (k64_vec3_t){ 0.9f, 0.475f, 0.21f }, 1.f, 1.f, K64_GEO_ALL & ~K64_GEO_NY);
  k64_geo_box(g, (k64_vec3_t){ -0.9f, 0.56f, 0.21f }, (k64_vec3_t){ 0.9f, 0.86f, 0.26f }, 1.f, 1.f, K64_GEO_ALL & ~K64_GEO_NY);
}

#define PROP_SIGNAL_HEAD_Q 32 // quads prop_signal_head adds

// Traffic signal head facing -x, centre of the middle lens at the origin: housing 0.9 m tall,
// three dark lenses (the demo draws the lit one as a glow) under hooded visors, a back plate.
static inline void prop_signal_head(k64_geo_t *g) {
  k64_geo_color(g, 34, 36, 34);
  k64_geo_box(g, (k64_vec3_t){ -0.06f, -0.45f, -0.16f }, (k64_vec3_t){ 0.12f, 0.45f, 0.16f }, 1.f, 1.f, K64_GEO_ALL);
  k64_geo_color(g, 230, 196, 40);
  k64_geo_quad(g, (k64_vec3_t){ 0.13f, -0.5f, -0.24f }, (k64_vec3_t){ 0.13f, -0.5f, 0.24f }, (k64_vec3_t){ 0.13f, 0.5f, 0.24f },
               (k64_vec3_t){ 0.13f, 0.5f, -0.24f }, 1.f, 1.f);   // back plate, seen from -x
  k64_geo_quad(g, (k64_vec3_t){ 0.135f, -0.5f, 0.24f }, (k64_vec3_t){ 0.135f, -0.5f, -0.24f }, (k64_vec3_t){ 0.135f, 0.5f, -0.24f },
               (k64_vec3_t){ 0.135f, 0.5f, 0.24f }, 1.f, 1.f);   // and from +x
  for (int i = -1; i <= 1; i++) {
    float y = 0.28f * i;
    k64_geo_color(g, 12, 12, 12);
    k64_geo_quad(g, (k64_vec3_t){ -0.065f, y - 0.1f, 0.1f }, (k64_vec3_t){ -0.065f, y - 0.1f, -0.1f },
                 (k64_vec3_t){ -0.065f, y + 0.1f, -0.1f }, (k64_vec3_t){ -0.065f, y + 0.1f, 0.1f }, 1.f, 1.f);
    k64_geo_color(g, 34, 36, 34);
    k64_geo_box(g, (k64_vec3_t){ -0.2f, y + 0.1f, -0.12f }, (k64_vec3_t){ -0.06f, y + 0.12f, 0.12f }, 1.f, 1.f, K64_GEO_PY | K64_GEO_NY | K64_GEO_NX);
    k64_geo_box(g, (k64_vec3_t){ -0.2f, y - 0.02f, -0.12f }, (k64_vec3_t){ -0.06f, y + 0.12f, -0.1f }, 1.f, 1.f, K64_GEO_NZ | K64_GEO_PZ);
    k64_geo_box(g, (k64_vec3_t){ -0.2f, y - 0.02f, 0.1f }, (k64_vec3_t){ -0.06f, y + 0.12f, 0.12f }, 1.f, 1.f, K64_GEO_NZ | K64_GEO_PZ);
  }
}

#define PROP_LAMP_FAR_Q 14 // quads prop_lamp_far adds

// Far level of prop_lamp (same outline): square pole, lantern box, flat roof.
static inline void prop_lamp_far(k64_geo_t *g, float h, const u8 glow[3]) {
  const float L = PROP_LAMP_LANTERN;
  k64_geo_color(g, 40, 42, 44);
  k64_geo_box(g, (k64_vec3_t){ -0.08f, 0, -0.08f }, (k64_vec3_t){ 0.08f, h, 0.08f }, 1.f, 1.f, K64_GEO_SIDES);
  k64_geo_box(g, (k64_vec3_t){ -0.24f, h + L - 0.02f, -0.24f }, (k64_vec3_t){ 0.24f, h + L + 0.12f, 0.24f }, 1.f, 1.f,
              K64_GEO_ALL & ~K64_GEO_NY);
  k64_geo_color(g, glow[0], glow[1], glow[2]);
  k64_geo_box(g, (k64_vec3_t){ -0.18f, h, -0.18f }, (k64_vec3_t){ 0.18f, h + L - 0.02f, 0.18f }, 1.f, 1.f,
              K64_GEO_SIDES | K64_GEO_NY);
}

#define PROP_SIGNAL_Q (18 + 2 * PROP_SIGNAL_HEAD_Q + 14)   // quads prop_signal needs (both levels)
#define PROP_SIGNAL_NEAR 20.f                             // metres: the detailed heads up to here

// Traffic signal at the origin (pole base), heads at height hy: one at -x facing -x for the x
// traffic, one at +z facing +z for the z traffic. Near level [0, *near_q): round pole and
// prop_signal_head; far level: square pole and plain housings.
static inline void prop_signal(k64_geo_t *g, float hy, u32 *near_q) {
  k64_geo_color(g, 50, 52, 50);
  k64_geo_cyl(g, (k64_vec3_t){ 0, 0, 0 }, 0.08f, 0.07f, hy + 0.55f, 6, 1.f, 1.f, true);
  k64_geo_place(g, (k64_vec3_t){ -0.25f, hy, 0 }, 0.f);
  prop_signal_head(g);
  k64_geo_place(g, (k64_vec3_t){ 0, hy, 0.25f }, 1.5707963f);
  prop_signal_head(g);
  k64_geo_place(g, (k64_vec3_t){ 0, 0, 0 }, 0.f);
  *near_q = g->nq;
  k64_geo_color(g, 50, 52, 50);
  k64_geo_box(g, (k64_vec3_t){ -0.07f, 0, -0.07f }, (k64_vec3_t){ 0.07f, hy + 0.55f, 0.07f }, 1.f, 1.f, K64_GEO_SIDES);
  k64_geo_color(g, 34, 36, 34);
  k64_geo_box(g, (k64_vec3_t){ -0.31f, hy - 0.45f, -0.16f }, (k64_vec3_t){ -0.13f, hy + 0.45f, 0.16f }, 1.f, 1.f,
              K64_GEO_ALL & ~K64_GEO_NY);
  k64_geo_box(g, (k64_vec3_t){ -0.16f, hy - 0.45f, 0.13f }, (k64_vec3_t){ 0.16f, hy + 0.45f, 0.31f }, 1.f, 1.f,
              K64_GEO_ALL & ~K64_GEO_NY);
}
