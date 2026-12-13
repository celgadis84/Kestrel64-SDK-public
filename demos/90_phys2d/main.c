// Demo 90 — 2D rigid-body physics (k64/phys/body2d.h): boxes and circles falling on a static
// ground and two ramps, a pyramid at the centre. Self-test first (box settles and sleeps, stack of
// 5 stays up, circle rolls down a ramp, elastic bounce, raycast and queries), then a pile of 30
// bodies is timed, then the scene runs: it keeps dropping circles / boxes on the ramps, A drops a
// circle, B a box, Start resets. Drawn with RDP fill rectangles (one per pixel row of a body);
// the step cost in us is on screen.
#include <k64/k64.h>
#include <k64/phys/body2d.h>

#define DT (1.f / 60)
#define PX 16.f                       // pixels per metre
#define ORG_Y 215.f                   // screen y of world y = 0

static k64_b2body_t bodies[64];
static u16 sweep[64];
static k64_b2contact_t contacts[2 * 160];
static k64_b2world_t W;

static void world_init(void) { k64_b2_init(&W, bodies, 64, sweep, contacts, 160); }
static int add_ground(void) {
  int g = k64_b2_add_box(&W, 0.f, -0.5f, 30.f, 0.5f, 0.f, 0.f);
  k64_b2_set_material(&W, g, 0.6f, 0.f);
  return g;
}

// ---- self-test -------------------------------------------------------------------------------------
static bool ok = true;
#define MM(v) ((int)((v) * 1000.f))
#define CHECK(cond, what, val) do { if (!(cond)) { k64_printf("[90] self-test FAIL %s (%d)\n", what, (int)(val)); ok = false; } } while (0)

static bool test_rest(void) {
  world_init();
  add_ground();
  int bi = k64_b2_add_box(&W, 0.f, 0.55f, 0.5f, 0.5f, 0.f, 1.f);
  k64_b2body_t *b = k64_b2_body(&W, bi);
  float x1 = 0.f, y1 = 0.f;
  for (int i = 0; i < 180; i++) {
    k64_b2_step(&W, DT);
    if (i == 59) { x1 = b->x; y1 = b->y; }
  }
  CHECK(k64_fabsf(b->y - 0.5f) < 0.02f, "rest height mm", MM(b->y));
  CHECK(k64_fabsf(b->x - x1) < 0.01f && k64_fabsf(b->y - y1) < 0.01f, "rest drift mm", MM(b->x - x1));
  CHECK(b->asleep, "rest sleep", b->sleep_t * 1000);
  return ok;
}

static bool test_stack(void) {
  world_init();
  add_ground();
  int ids[5];
  for (int i = 0; i < 5; i++) ids[i] = k64_b2_add_box(&W, 0.02f * (i & 1), 0.5f + i, 0.5f, 0.5f, 0.f, 1.f);
  for (int i = 0; i < 300; i++) k64_b2_step(&W, DT);
  k64_b2body_t *top = k64_b2_body(&W, ids[4]);
  CHECK(k64_fabsf(top->y - 4.5f) < 0.1f, "stack top y mm", MM(top->y));
  CHECK(k64_fabsf(top->x) < 0.1f, "stack top x mm", MM(top->x));
  for (int i = 0; i < 5; i++) CHECK(k64_fabsf(k64_b2_body(&W, ids[i])->angle) < 0.05f, "stack tilt", i);
  CHECK(top->asleep, "stack sleep", 0);
  return ok;
}

static bool test_ramp(void) {
  world_init();
  add_ground();
  k64_b2_add_segment(&W, -6.f, 3.f, 6.f, 0.f, 0.4f);
  int c = k64_b2_add_circle(&W, -5.f, 3.5f, 0.5f, 1.f);
  k64_b2_set_material(&W, c, 0.5f, 0.f);
  k64_b2body_t *b = k64_b2_body(&W, c);
  float v30 = 0.f;
  for (int i = 0; i < 90; i++) {
    k64_b2_step(&W, DT);
    if (i == 29) v30 = b->vx;
  }
  CHECK(b->vx > v30 + 0.3f && b->vx > 1.f, "ramp speed mm/s", MM(b->vx));
  CHECK(b->x > -4.f && b->w < -1.f, "ramp roll x mm", MM(b->x));
  return ok;
}

static bool test_bounce(void) {
  world_init();
  int g = add_ground();
  k64_b2_set_material(&W, g, 0.f, 1.f);
  int c = k64_b2_add_circle(&W, 0.f, 2.25f, 0.25f, 1.f);
  k64_b2_set_material(&W, c, 0.f, 1.f);
  k64_b2body_t *b = k64_b2_body(&W, c);
  bool up = false;
  float apex = 0.f;
  for (int i = 0; i < 150; i++) {
    k64_b2_step(&W, DT);
    if (b->vy > 0.f && b->y < 2.f) up = true;
    if (up && b->y > apex) apex = b->y;
  }
  CHECK(up && k64_fabsf(apex - 2.25f) < 0.2f, "bounce apex mm", MM(apex));
  return ok;
}

static bool test_query(void) {
  world_init();
  add_ground();
  int bx = k64_b2_add_box(&W, -3.f, 1.f, 0.5f, 0.5f, 0.f, 1.f);
  int ci = k64_b2_add_circle(&W, 3.f, 1.f, 0.5f, 1.f);
  k64_b2hit_t h;
  bool r1 = k64_b2_raycast(&W, -3.f, 5.f, -3.f, -5.f, &h);
  CHECK(r1 && h.body == bx && k64_fabsf(h.t - 0.35f) < 1e-3f && h.ny > 0.99f, "ray box", MM(h.t));
  bool r2 = k64_b2_raycast(&W, 0.f, 1.f, 10.f, 1.f, &h);
  CHECK(r2 && h.body == ci && k64_fabsf(h.x - 2.5f) < 1e-3f && h.nx < -0.99f, "ray circle", MM(h.x));
  bool r3 = k64_b2_raycast(&W, -10.f, 5.f, 10.f, 5.f, &h);
  CHECK(!r3, "ray miss", 0);
  bool r4 = k64_b2_raycast(&W, 0.f, 3.f, 0.f, -3.f, &h);
  CHECK(r4 && h.body == 0 && k64_fabsf(h.y) < 1e-3f, "ray ground", MM(h.y));
  u16 out[8];
  CHECK(k64_b2_query_point(&W, 3.f, 1.1f, out, 8) == 1 && out[0] == ci, "point circle", 0);
  CHECK(k64_b2_query_point(&W, -3.3f, 1.2f, out, 8) == 1 && out[0] == bx, "point box", 0);
  CHECK(k64_b2_query_point(&W, 0.f, 5.f, out, 8) == 0, "point none", 0);
  CHECK(k64_b2_query_aabb(&W, 2.f, 0.5f, 4.f, 1.5f, out, 8) == 1, "aabb", 0);
  return ok;
}

// A pyramid of 28 boxes + 2 circles on top: 30 bodies, sleeping off, timed for 3 s.
static bool test_pile(void) {
  world_init();
  add_ground();
  int first = -1;
  for (int r = 0; r < 7; r++)
    for (int i = 0; i < 7 - r; i++) {
      int id = k64_b2_add_box(&W, (i - (6 - r) * 0.5f) * 0.82f, 0.4f + r * 0.8f, 0.4f, 0.4f, 0.f, 1.f);
      if (first < 0) first = id;
    }
  int c0 = k64_b2_add_circle(&W, -0.3f, 6.5f, 0.3f, 1.f);
  int c1 = k64_b2_add_circle(&W, 0.4f, 7.5f, 0.3f, 1.f);
  k64_b2_set_material(&W, c0, 0.4f, 0.2f);
  k64_b2_set_material(&W, c1, 0.4f, 0.2f);
  W.sleep_time = 1e9f;
  u32 total = 0, worst = 0;
  for (int i = 0; i < 180; i++) {
    u32 t0 = k64_count();
    k64_b2_step(&W, DT);
    u32 us = K64_US(k64_count() - t0);
    total += us;
    if (us > worst) worst = us;
  }
  bool inside = true;
  for (int i = 0; i < W.nbodies; i++)
    if (W.bodies[i].inv_m > 0.f && W.bodies[i].y < 0.2f) inside = false;
  CHECK(inside && W.nbodies == 31, "pile fell through", W.nbodies);
  k64_printf("[90] step us=%u worst=%u bodies=%d contacts=%d\n", (unsigned)(total / 180), (unsigned)worst, W.nbodies - 1,
             W.ncontacts);
  return ok;
}

// ---- scene -----------------------------------------------------------------------------------------
static u32 rng = 12345;
static float frand(void) {
  rng = rng * 1664525u + 1013904223u;
  return (rng >> 8) * (1.f / 16777216.f);
}

static void spawn_circle(float x, float y) {
  int c = k64_b2_add_circle(&W, x, y, 0.3f + 0.2f * frand(), 1.f);
  if (c >= 0) k64_b2_set_material(&W, c, 0.4f, 0.3f);
}
static void spawn_box(float x, float y) {
  int b = k64_b2_add_box(&W, x, y, 0.3f + 0.2f * frand(), 0.3f + 0.2f * frand(), frand() - 0.5f, 1.f);
  if (b >= 0) k64_b2_set_material(&W, b, 0.3f, 0.1f);
}

static void scene_reset(void) {
  world_init();
  add_ground();
  k64_b2_add_box(&W, -10.5f, 10.f, 0.5f, 10.f, 0.f, 0.f);
  k64_b2_add_box(&W, 10.5f, 10.f, 0.5f, 10.f, 0.f, 0.f);
  k64_b2_add_segment(&W, -9.5f, 8.5f, -3.f, 6.f, 0.3f);
  k64_b2_add_segment(&W, 9.5f, 7.f, 3.5f, 3.5f, 0.3f);
  for (int r = 0; r < 5; r++)
    for (int i = 0; i < 5 - r; i++) {
      int id = k64_b2_add_box(&W, (i - (4 - r) * 0.5f) * 0.82f, 0.4f + r * 0.8f, 0.4f, 0.4f, 0.f, 1.f);
      k64_b2_set_material(&W, id, 0.6f, 0.f);
    }
  for (int i = 0; i < 3; i++) spawn_circle(-9.f + i * 1.3f, 9.6f - i * 0.4f);
  for (int i = 0; i < 2; i++) spawn_box(8.5f - i * 1.5f, 8.f - i * 0.8f);
}

// ---- drawing ---------------------------------------------------------------------------------------
static void row(int x0, int x1, int y) {
  if (x0 < 0) x0 = 0;
  if (x1 > 320) x1 = 320;
  if (y < 0 || y >= 240 || x0 >= x1) return;
  k64_rdp_fill_rect(x0, y, x1, y + 1);
}
static void set_col(u8 r, u8 g, u8 b) { k64_rdp_set_fill_color(k64_rgba16(r, g, b, 255) * 0x10001u); }

static void draw_body(const k64_b2body_t *b) {
  if (b->shape == K64_B2_CIRCLE) {
    float r = b->radius * PX, cx = 160.f + b->x * PX, cy = ORG_Y - b->y * PX;
    int y0 = (int)(cy - r), y1 = (int)(cy + r);
    for (int y = y0; y <= y1; y++) {
      float dy = y + 0.5f - cy, h2 = r * r - dy * dy;
      if (h2 <= 0.f) continue;
      float h = k64_sqrtf(h2);
      row((int)(cx - h), (int)(cx + h), y);
    }
    return;
  }
  float minx = 1e9f, maxy = -1e9f, miny = 1e9f;
  float vx[K64_B2_MAX_VERTS], vy[K64_B2_MAX_VERTS];
  for (int i = 0; i < b->n; i++) {
    vx[i] = 160.f + b->wv[i].x * PX;
    vy[i] = ORG_Y - b->wv[i].y * PX;
    if (vy[i] < miny) miny = vy[i];
    if (vy[i] > maxy) maxy = vy[i];
    if (vx[i] < minx) minx = vx[i];
  }
  int y0 = (int)miny < 0 ? 0 : (int)miny, y1 = (int)maxy > 239 ? 239 : (int)maxy;
  for (int y = y0; y <= y1; y++) {
    float yy = y + 0.5f, lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < b->n; i++) {
      int j = i + 1 < b->n ? i + 1 : 0;
      if ((vy[i] <= yy) == (vy[j] <= yy)) continue;
      float x = vx[i] + (vx[j] - vx[i]) * (yy - vy[i]) / (vy[j] - vy[i]);
      if (x < lo) lo = x;
      if (x > hi) hi = x;
    }
    if (hi > lo) row((int)lo, (int)hi, y);
  }
}

static void draw_world(void) {
  for (int i = 0; i < W.nbodies; i++) {
    const k64_b2body_t *b = &W.bodies[i];
    if (!b->active) continue;
    if (b->inv_m == 0.f) set_col(90, 100, 70);
    else if (b->asleep) set_col(70, 90, 140);
    else if (b->shape == K64_B2_CIRCLE) set_col(230, 150, 60);
    else set_col((u8)(200 - (i & 3) * 20), (u8)(80 + (i & 3) * 25), 90);
    draw_body(b);
    if (b->shape == K64_B2_CIRCLE) {          // spin marker
      set_col(40, 30, 20);
      int mx = (int)(160.f + (b->x + b->cs * b->radius * 0.6f) * PX);
      int my = (int)(ORG_Y - (b->y + b->sn * b->radius * 0.6f) * PX);
      k64_rdp_fill_rect(mx - 1, my - 1, mx + 1, my + 1);
    }
  }
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  bool pass = test_rest();
  pass = test_stack() && pass;
  pass = test_ramp() && pass;
  pass = test_bounce() && pass;
  pass = test_query() && pass;
  pass = test_pile() && pass;
  k64_printf("[90] self-test %s\n", pass ? "PASS" : "FAIL");

  scene_reset();
  u32 cpu_us = 0, worst = 0;
  for (u32 frame = 1;; frame++) {
    k64_pad_poll_start();
    const k64_pad_t *pad = &k64_pads[0];
    if (pad->pressed & K64_PAD_START) scene_reset();
    if (pad->pressed & K64_PAD_A) spawn_circle(-1.f + 2.f * frand(), 13.f);
    if (pad->pressed & K64_PAD_B) spawn_box(-1.f + 2.f * frand(), 13.f);
    if (frame % 50 == 0) {
      if (W.nbodies > 56) scene_reset();
      else if (frame % 100 == 0) spawn_box(4.f + 4.f * frand(), 10.f);
      else spawn_circle(-9.f + 3.f * frand(), 10.f);
    }
    u32 t0 = k64_count();
    k64_b2_step(&W, DT);
    cpu_us = K64_US(k64_count() - t0);
    if (cpu_us > worst) worst = cpu_us;

    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, NULL);
    k64_rdp_clear(k64_rgba16(24, 28, 48, 255) * 0x10001u, false);
    draw_world();
    int awake = 0;
    for (int i = 0; i < W.nbodies; i++) awake += W.bodies[i].active && W.bodies[i].inv_m > 0.f && !W.bodies[i].asleep;
    k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  90 phys2d  %s", pass ? "PASS" : "FAIL");
    k64_text_printf(8, 20, 0xFFE040FF, "step %4u us  bodies %d  awake %d  contacts %d", cpu_us, W.nbodies, awake,
                    W.ncontacts);
    k64_text_printf(8, 228, 0xC0C0C0FF, "A circle  B box  Start reset");
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    k64_display_show(fb);
    if ((frame & 127) == 0)
      k64_printf("[90] frame %u bodies %d awake %d contacts %d step us %u worst %u\n", frame, W.nbodies, awake,
                 W.ncontacts, cpu_us, worst);
  }
}
