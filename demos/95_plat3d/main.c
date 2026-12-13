// Demo 95 — 3D platformer on the SDK kits: proof of the "3D platformer" and "swept projectiles" presets.
// Own small level (art/make_level.py, Blender free): plaza with pushable crates, a 2.8 m block
// to ledge-grab, a strip under a low gate, a gap crossed on a sliding platform, a spinning plate and
// the goal; eight gems are triggers of the baked level (.k64l, k64/level.h).
//   - controller: k64_plat_mesh (capsule vs the level mesh + kinematic bodies), camera-relative
//     analog movement in full 3D (stick -> world axes by the camera's yaw)
//   - camera: k64_cam_orbit around the player; its boom is a swept sphere (k64_colmesh_sweep_sphere)
//     pulled in at once on a hit and let out slowly
//   - orbs (B): thrown with a little gravity, one swept sphere per tick against the level and the
//     moving bodies; they push crates (k64/phys/body3d.h, three boxes)
//   - autopilot by default (any pad input takes over for 2 s): waypoints that jump, ledge-grab, ride
//     the platform and the plate, collect and throw
// Self-test before the loop: the sweep against analytic distances (face, edge, oblique), no tunnelling
// through a 5 cm wall at up to 1500 m/s, hits on the moving and the turning body; then the autopilot
// runs the whole route: orbit camera never inside geometry, every gem collected.
#include <k64/k64.h>
#include <k64/collision.h>
#include <k64/level.h>
#include <k64/world.h>
#include <k64/ctl/platformer.h>
#include <k64/cam/orbit.h>
#include <k64/phys/body3d.h>

#define UNIT    256                        // model units per metre (drawn boxes)
#define DT      (1.f / 60)
#define STAND_H 1.6f
#define RADIUS  0.4f
#define NGEM    8
#define NCRATE  3
#define MAXORB  4
#define ORB_R   0.2f
#define CAM_R   0.25f
#define V(x, y, z) ((k64_vec3_t){ x, y, z })

extern u8 plat_w[], plat_w_end[];
extern u8 plat_l[], plat_l_end[];

static void *load_blob(const u8 *a, const u8 *b) {
  u32 size = (u32)(b - a + 1) & ~1u;
  void *p = k64_memalign(16, size);
  K64_ASSERT(p);
  k64_pi_read(p, (u32)(uintptr_t)a, size);
  return p;
}

// ---- simulation ------------------------------------------------------------------------------------------
typedef struct { k64_vec3_t p, v; float life; bool on; } orb_t;

typedef struct {
  k64_level_t lv;
  k64_plat_params_t p;
  k64_plat_t c;
  k64_colmesh_mover_t mv;
  k64_cam_orbit_t cam;
  k64_view_t view;
  float cam_len;
  // props
  k64_b3world_t w;
  k64_b3body_t bodies[8];
  u16 sweep[8];
  k64_b3contact_t contacts[2 * 32];
  int crate[NCRATE];
  orb_t orb[MAXORB];
  // gems
  bool gem[NGEM];
  k64_vec3_t gem_pos[NGEM];
  u32 ngem;
  // autopilot
  int stage, cp_stage;
  k64_vec3_t cp;
  float wait;
  bool flag_a, flag_b;
  u8 jump_hold;
  float manual_t;
  float heading;                           // facing, for drawing
  // stats
  float t;
  u32 ticks, falls, throws, wall_hits, plat_hits, crate_hits, cam_pulled, cam_bad, done_t;
  u64 sweep_cyc;
  u32 sweep_n;
  u32 move_cyc;
  bool check_cam;
  float cam_min;
} sim_t;

static bool sim_load(sim_t *s) {
  void *blob = load_blob(plat_l, plat_l_end);
  u32 msz = k64_level_mem_size(blob);
  void *mem = k64_memalign(16, msz);
  K64_ASSERT(mem);
  __builtin_memset(s, 0, sizeof *s);
  if (!k64_level_load(&s->lv, blob, mem, msz)) return false;
  if (s->lv.nkin != 2 || s->lv.ntrig != NGEM || s->lv.nspawn != 1) return false;
  k64_plat_params_3d(&s->p);
  return true;
}

// Sweep with timing (orbs and the camera boom share the counters).
static bool timed_sweep(sim_t *s, k64_vec3_t a, k64_vec3_t b, float r, k64_col_hit_t *h) {
  u32 t0 = k64_count();
  bool hit = k64_colmesh_sweep_sphere(&s->lv.mesh, a, b, r, h);
  s->sweep_cyc += (u32)(k64_count() - t0);
  s->sweep_n++;
  return hit;
}

static void cam_snap(sim_t *s) {
  k64_cam_orbit_init(&s->cam);
  s->cam.height = 1.2f;
  s->cam.dist = 6.f;
  s->cam.pitch = -0.38f;
  s->cam.dist_min = 2.f;
  s->cam.dist_max = 9.f;
  s->cam_len = 6.f;
  k64_cam_orbit_update(&s->cam, s->mv.pos, NULL, DT, &s->view);
}

// Starts a run: level at t = 0, runner at `at` (a gem trigger of the level is its own thing: gems stay).
static void sim_spawn(sim_t *s, k64_vec3_t at) {
  k64_plat_init(&s->c, &s->p);
  k64_colmesh_mover_init(&s->mv, at, RADIUS, STAND_H);
  s->jump_hold = 0;
  cam_snap(s);
}

static void sim_start(sim_t *s) {
  const k64_level_spawn_t *sp = k64_level_spawn(&s->lv, "spawn_start");
  K64_ASSERT(sp);
  s->t = 0.f;
  k64_level_update(&s->lv, 0.f);
  s->stage = s->cp_stage = 0;
  s->cp = sp->pos;
  s->wait = 0.f;
  s->flag_a = s->flag_b = false;
  s->ngem = 0;
  for (int i = 0; i < NGEM; i++) {
    s->gem[i] = false;
    const k64_trigger_t *tr = &s->lv.trig[i];
    s->gem_pos[i] = V((tr->box.lo.x + tr->box.hi.x) * 0.5f, (tr->box.lo.y + tr->box.hi.y) * 0.5f, (tr->box.lo.z + tr->box.hi.z) * 0.5f);
  }
  for (int i = 0; i < MAXORB; i++) s->orb[i].on = false;
  // three crates
  k64_b3_init(&s->w, s->bodies, 8, s->sweep, s->contacts, 32);
  s->w.mesh = &s->lv.mesh;
  static const float cx[NCRATE][2] = { { -2.5f, 2.5f }, { 1.8f, 0.0f }, { -3.5f, -3.f } };
  for (int i = 0; i < NCRATE; i++) {
    s->crate[i] = k64_b3_add_box(&s->w, V(cx[i][0], 0.4f, cx[i][1]), V(0.4f, 0.4f, 0.4f), k64_quat_identity(), 100.f);
    K64_ASSERT(s->crate[i] >= 0);
    k64_b3_set_material(&s->w, s->crate[i], 0.6f, 0.05f);
  }
  s->heading = 0.f;
  sim_spawn(s, sp->pos);
}

static void on_trigger(void *user, k64_trigger_t *tr, u8 ev) {
  sim_t *s = user;
  if (ev != K64_TRIG_ENTER || tr->id < 1 || tr->id > NGEM) return;
  if (!s->gem[tr->id - 1]) {
    s->gem[tr->id - 1] = true;
    s->ngem++;
  }
}

static void throw_orb(sim_t *s, k64_vec3_t dir) {
  for (int i = 0; i < MAXORB; i++)
    if (!s->orb[i].on) {
      k64_vec3_t o = V(s->mv.pos.x, s->mv.pos.y + 1.0f, s->mv.pos.z);
      s->orb[i] = (orb_t){ k64_vec3_add(o, k64_vec3_scale(dir, 0.6f)), k64_vec3_scale(dir, 18.f), 3.f, true };
      s->throws++;
      return;
    }
}

static void throw_at(sim_t *s, k64_vec3_t target) {
  k64_vec3_t o = V(s->mv.pos.x, s->mv.pos.y + 1.0f, s->mv.pos.z);
  throw_orb(s, k64_vec3_normalize(k64_vec3_sub(target, o)));
}

// Orbs: gravity, one swept sphere per tick against level + bodies, crates by a fat segment test.
static void orbs_tick(sim_t *s) {
  for (int i = 0; i < MAXORB; i++) {
    orb_t *o = &s->orb[i];
    if (!o->on) continue;
    o->v.y -= 4.f * DT;
    k64_vec3_t p1 = k64_vec3_add(o->p, k64_vec3_scale(o->v, DT));
    k64_col_hit_t h;
    bool hit = timed_sweep(s, o->p, p1, ORB_R, &h);
    for (int k = 0; k < NCRATE; k++) {                       // crates: the orb's segment against their bounding sphere
      k64_b3body_t *b = &s->w.bodies[s->crate[k]];
      float t;
      if (k64_col_seg_sphere(o->p, p1, b->p, 0.6f + ORB_R, &t) && (!hit || t < h.t)) {
        k64_b3_apply_impulse(&s->w, s->crate[k], k64_vec3_scale(o->v, 0.8f), b->p);
        s->crate_hits++;
        hit = false;
        o->on = false;
        break;
      }
    }
    if (!o->on) continue;
    if (hit) {
      if (h.id >> 16) s->plat_hits++;
      else s->wall_hits++;
      o->on = false;
      continue;
    }
    o->p = p1;
    o->life -= DT;
    if (o->life <= 0.f || o->p.y < -12.f) o->on = false;
  }
}

// The runner against the crates: its axis (a point at crate height) against each oriented box; pushes
// the box with the runner's speed and the runner out of it.
static void crates_push(sim_t *s) {
  k64_vec3_t pp = s->mv.pos;
  for (int i = 0; i < NCRATE; i++) {
    k64_b3body_t *b = &s->w.bodies[s->crate[i]];
    float py = k64_clampf(b->p.y, pp.y + 0.4f, pp.y + 1.2f);
    k64_vec3_t d = V(pp.x - b->p.x, py - b->p.y, pp.z - b->p.z);
    float l[3] = { k64_vec3_dot(d, b->ax[0]), k64_vec3_dot(d, b->ax[1]), k64_vec3_dot(d, b->ax[2]) };
    float h[3] = { b->half.x, b->half.y, b->half.z }, dl[3];
    float d2 = 0.f;
    for (int k = 0; k < 3; k++) {
      dl[k] = l[k] - k64_clampf(l[k], -h[k], h[k]);
      d2 += dl[k] * dl[k];
    }
    if (d2 >= RADIUS * RADIUS) continue;
    k64_vec3_t n = k64_vec3_add(k64_vec3_add(k64_vec3_scale(b->ax[0], dl[0]), k64_vec3_scale(b->ax[1], dl[1])), k64_vec3_scale(b->ax[2], dl[2]));
    float dist = k64_sqrtf(d2);
    n.y = 0.f;
    float nl = k64_vec3_len(n);
    if (nl > 1e-4f) n = k64_vec3_scale(n, 1.f / nl);
    else n = V(-s->c.vel.x, 0.f, -s->c.vel.z);
    nl = k64_vec3_len(n);
    if (nl < 1e-4f) continue;
    n = k64_vec3_scale(n, 1.f / nl);
    s->mv.pos = k64_vec3_add(s->mv.pos, k64_vec3_scale(n, RADIUS - dist));
    float vn = -(s->c.vel.x * n.x + s->c.vel.z * n.z);
    if (vn > 0.f) k64_b3_apply_impulse(&s->w, s->crate[i], k64_vec3_scale(n, -vn / b->inv_m), b->p);
  }
}

// ---- autopilot ---------------------------------------------------------------------------------------------
static float dist_xz(k64_vec3_t p, float x, float z) {
  float dx = x - p.x, dz = z - p.z;
  return k64_sqrtf(dx * dx + dz * dz);
}

static void to_xz(const sim_t *s, float tx, float tz, float *wx, float *wz) {
  float dx = tx - s->mv.pos.x, dz = tz - s->mv.pos.z, d = k64_sqrtf(dx * dx + dz * dz);
  if (d < 0.05f) return;
  float k = k64_clampf(d * 1.2f, 0.35f, 1.f);
  *wx = dx / d * k;
  *wz = dz / d * k;
}

static void next_stage(sim_t *s) {
  s->stage++;
  s->wait = 0.f;
  s->flag_a = s->flag_b = false;
  if (s->c.state == K64_PLAT_GROUND && s->stage != 3) {
    s->cp = s->mv.pos;
    s->cp_stage = s->stage;
  }
}

// What the autopilot wants: a world direction for the stick, buttons, a throw. The stick goes through
// the camera's frame like a pad's, so the camera-relative mapping runs in every test.
typedef struct { float wx, wz; bool jump, up, throw_; k64_vec3_t target; } ap_t;

static ap_t autopilot(sim_t *s) {
  ap_t a = { 0 };
  k64_vec3_t p = s->mv.pos;
  const k64_colkin_t *slide = &s->lv.kin[0];
  bool ground = s->c.state == K64_PLAT_GROUND;
  bool gap_jump = false;
  switch (s->stage) {
  case 0:                                                  // to the first gem
    to_xz(s, 0.f, 2.5f, &a.wx, &a.wz);
    if (dist_xz(p, 0.f, 2.5f) < 0.45f) next_stage(s);
    break;
  case 1:                                                  // second gem, an orb at the west wall
    to_xz(s, 2.5f, -1.f, &a.wx, &a.wz);
    if (dist_xz(p, 2.5f, -1.f) < 0.4f) {
      a.wx = a.wz = 0.f;
      s->wait += DT;
      if (s->wait > 0.3f && !s->flag_a) {
        s->flag_a = true;
        a.throw_ = true;
        a.target = V(-7.5f, 1.3f, -1.f);
      }
      if (s->wait > 1.4f) next_stage(s);
    }
    break;
  case 2:                                                  // jump at the block, ledge grab, climb
    to_xz(s, 0.f, -5.f, &a.wx, &a.wz);
    if (s->c.state == K64_PLAT_LEDGE) a.up = true;
    else if (ground && p.z < -2.4f && p.z > -3.3f && p.y < 0.5f) {
      a.jump = true;
      s->jump_hold = 30;
    }
    if (p.y > 2.5f && p.z < -4.f) next_stage(s);
    break;
  case 3:                                                  // gem on top
    to_xz(s, 0.f, -5.2f, &a.wx, &a.wz);
    if (dist_xz(p, 0.f, -5.2f) < 0.45f) next_stage(s);
    break;
  case 4:                                                  // drop, under the gate, to the dock
    to_xz(s, 0.f, -12.3f, &a.wx, &a.wz);
    if (ground && p.y < 0.2f && dist_xz(p, 0.f, -12.3f) < 0.45f) next_stage(s);
    break;
  case 5:                                                  // dock: orb at the platform, board when it is back
    if (!s->flag_b) {
      s->wait += DT;
      if (!s->flag_a && s->wait > 0.3f && slide->pos.z < -16.5f && slide->pos.z > -19.5f) {
        s->flag_a = true;
        a.throw_ = true;
        a.target = V(slide->pos.x, 0.f, slide->pos.z - 0.8f);
      }
      if (s->flag_a && slide->pos.z > -14.9f) s->flag_b = true;
    } else {
      to_xz(s, 0.f, -14.1f, &a.wx, &a.wz);
      if (s->mv.ride == 0) next_stage(s);
    }
    break;
  case 6:                                                  // ride; off at the far end
    if (slide->pos.z < -21.7f) s->flag_a = true;
    if (s->flag_a) to_xz(s, 0.f, -26.f, &a.wx, &a.wz);
    if (p.z < -24.2f && ground) next_stage(s);
    break;
  case 7:                                                  // to the jump point
    to_xz(s, 0.f, -27.9f, &a.wx, &a.wz);
    if (dist_xz(p, 0.f, -27.9f) < 0.5f) next_stage(s);
    break;
  case 8:                                                  // over the gap onto the plate
    to_xz(s, 0.f, -34.f, &a.wx, &a.wz);
    if (ground && !s->flag_a && s->mv.ride < 0) {
      a.jump = true;
      s->jump_hold = 30;
      s->flag_a = true;
    }
    if (s->mv.ride == 1) next_stage(s);
    break;
  case 9:                                                  // plate centre
    to_xz(s, 0.f, -33.2f, &a.wx, &a.wz);
    if (dist_xz(p, 0.f, -33.2f) < 0.3f) next_stage(s);
    break;
  case 10:                                                 // off the plate, over the gap, onto the goal
    to_xz(s, 0.f, -40.f, &a.wx, &a.wz);
    gap_jump = true;
    if (s->mv.ride < 0 && ground && p.z < -37.2f) next_stage(s);
    break;
  case 11:
    to_xz(s, 2.5f, -41.5f, &a.wx, &a.wz);
    if (dist_xz(p, 2.5f, -41.5f) < 0.4f) next_stage(s);
    break;
  default:
    break;
  }
  if (gap_jump && ground && s->mv.pos.y > -0.2f) {         // no floor ahead: jump
    float l = k64_sqrtf(a.wx * a.wx + a.wz * a.wz);
    if (l > 0.1f) {
      k64_vec3_t g = V(p.x + a.wx / l * 0.7f, p.y + 0.5f, p.z + a.wz / l * 0.7f);
      k64_col_hit_t h;
      if (!k64_colmesh_ray(&s->lv.mesh, g, V(g.x, g.y - 1.5f, g.z), &h)) {
        a.jump = true;
        s->jump_hold = 30;
      }
    }
  }
  return a;
}

// ---- one tick ------------------------------------------------------------------------------------------------
static bool pad_active(const k64_pad_t *pad) {
  if (!pad || !pad->present) return false;
  return k64_fabsf((float)pad->x) > 10.f || k64_fabsf((float)pad->y) > 10.f ||
         (pad->held & (K64_PAD_A | K64_PAD_B | K64_PAD_Z | K64_PAD_CUP | K64_PAD_CDOWN | K64_PAD_CLEFT | K64_PAD_CRIGHT));
}

static void cam_tick(sim_t *s, const k64_cam_input_t *ci) {
  k64_cam_orbit_update(&s->cam, s->mv.pos, ci, DT, &s->view);
  k64_vec3_t pivot = s->view.at, boom = k64_vec3_sub(s->view.eye, pivot);
  float len = k64_vec3_len(boom);
  if (len < 0.01f) return;
  k64_vec3_t dir = k64_vec3_scale(boom, 1.f / len);
  k64_col_hit_t h;
  float goal = len;
  if (timed_sweep(s, pivot, s->view.eye, CAM_R, &h)) {
    goal = len * h.t;
    s->cam_pulled++;
  }
  if (goal < s->cam_len) s->cam_len = goal;                // in at once, out slowly
  else s->cam_len = goal < s->cam_len + 8.f * DT ? goal : s->cam_len + 8.f * DT;
  s->view.eye = k64_vec3_add(pivot, k64_vec3_scale(dir, s->cam_len));
  if (s->cam_len < s->cam_min) s->cam_min = s->cam_len;
  if (s->check_cam) {                                      // the eye must be clear of the level
    k64_vec3_t push;
    bool bad = k64_colmesh_ray(&s->lv.mesh, pivot, s->view.eye, &h);
    bad |= k64_colmesh_sphere_push(&s->lv.mesh, s->view.eye, 0.15f, &push);
    bad |= k64_colmesh_ray(&s->lv.mesh, s->view.eye, V(s->view.eye.x, s->view.eye.y - 0.12f, s->view.eye.z), &h);
    if (bad) s->cam_bad++;
  }
}

static void sim_tick(sim_t *s, const k64_pad_t *pad) {
  s->t += DT;
  u32 t0 = k64_count();
  k64_level_update(&s->lv, s->t);
  const k64_vec3_t fwd = k64_yaw_forward(s->cam.yaw), right = k64_yaw_right(s->cam.yaw);

  k64_plat_input_t in = { 0 };
  k64_cam_input_t ci = { 0 };
  bool want_throw = false;
  k64_vec3_t throw_target = { 0 };
  if (pad_active(pad)) s->manual_t = 2.f;
  if (s->manual_t > 0.f) {                                 // pad: stick relative to the camera
    s->manual_t -= DT;
    float sx, sy;
    k64_stick_shape(&K64_STICK_DEFAULT, pad->x, pad->y, &sx, &sy);
    in.move_x = right.x * sx + fwd.x * sy;
    in.move_z = right.z * sx + fwd.z * sy;
    in.jump = (pad->pressed & K64_PAD_A) != 0;
    in.jump_held = (pad->held & K64_PAD_A) != 0;
    in.down = (pad->held & K64_PAD_Z) != 0;
    in.up = sy > 0.5f;
    k64_cam_input_pad(&ci, pad, &K64_STICK_DEFAULT, false);
    if (pad->pressed & K64_PAD_B) {
      k64_vec3_t d = k64_vec3_normalize(k64_vec3_sub(s->view.at, s->view.eye));
      throw_orb(s, d);
    }
  } else {
    ap_t a = autopilot(s);
    float fx = a.wx * fwd.x + a.wz * fwd.z, fr = a.wx * right.x + a.wz * right.z;   // into the camera frame ...
    in.move_x = right.x * fr + fwd.x * fx;                                         // ... and back to world axes
    in.move_z = right.z * fr + fwd.z * fx;
    in.jump = a.jump;
    in.up = a.up;
    if (s->jump_hold) {
      in.jump_held = true;
      s->jump_hold--;
    }
    want_throw = a.throw_;
    throw_target = a.target;
    if (a.wx * a.wx + a.wz * a.wz > 0.04f) {                 // the camera swings behind the heading
      float want = k64_atan2f(a.wx, -a.wz), diff = k64_wrap_angle(want - s->cam.yaw);
      ci.look_x = k64_clampf(diff * 1.5f, -1.f, 1.f);
    }
  }
  if (want_throw) throw_at(s, throw_target);

  k64_plat_mesh(&s->c, &s->lv.mesh, &s->mv, STAND_H, &in, DT);
  crates_push(s);
  k64_b3_step(&s->w, DT);
  k64_trigger_update_all(s->lv.trig, s->lv.ntrig, &s->mv, on_trigger, s);
  s->move_cyc += k64_count() - t0;
  orbs_tick(s);
  if (s->c.vel.x * s->c.vel.x + s->c.vel.z * s->c.vel.z > 0.25f) s->heading = k64_atan2f(s->c.vel.x, -s->c.vel.z);
  cam_tick(s, &ci);
  s->ticks++;
  if (s->mv.pos.y < -8.f) {                                // fell: back to the checkpoint
    s->falls++;
    s->stage = s->cp_stage;
    s->wait = 0.f;
    s->flag_a = s->flag_b = false;
    sim_spawn(s, s->cp);
  }
}

// ---- self-test -----------------------------------------------------------------------------------------------
static const char *why;
#define NEAR(a, b, e) (k64_fabsf((a) - (b)) < (e))
#define REQUIRE(cond, w) do { if (!(cond)) { why = w; return false; } } while (0)

static sim_t st;

static bool test_sweep(void) {
  k64_colmesh_t *m = &st.lv.mesh;
  k64_col_hit_t h;
  // face: west wall (x = -7.5, facing +x), r 0.2: the centre stops at -7.3
  REQUIRE(k64_colmesh_sweep_sphere(m, V(0, 1, 0), V(-20, 1, 0), 0.2f, &h), "sweep wall");
  REQUIRE(NEAR(h.t * 20.f, 7.3f, 0.005f) && NEAR(h.normal.x, 1.f, 0.001f) && NEAR(h.pos.x, -7.5f, 0.005f), "sweep wall dist");
  // oblique onto the same wall
  REQUIRE(k64_colmesh_sweep_sphere(m, V(0, 1, 3), V(-14, 1, -5), 0.2f, &h) && NEAR(h.t * 14.f, 7.3f, 0.01f), "sweep oblique");
  // floor from above, r 0.3
  REQUIRE(k64_colmesh_sweep_sphere(m, V(0, 3, 2), V(0, -5, 2), 0.3f, &h) && NEAR(h.t * 8.f, 2.7f, 0.005f) && NEAR(h.normal.y, 1.f, 0.001f),
          "sweep floor");
  // edge: block top edge (y 2.8, z -3.5), r 0.5, centre 0.3 above it: stops at z = -3.5 + 0.4
  REQUIRE(k64_colmesh_sweep_sphere(m, V(0, 3.1f, 2), V(0, 3.1f, -10), 0.5f, &h), "sweep edge");
  REQUIRE(NEAR(2.f - h.t * 12.f, -3.1f, 0.01f) && NEAR(h.pos.y, 2.8f, 0.01f) && NEAR(h.pos.z, -3.5f, 0.01f) && NEAR(h.normal.y, 0.6f, 0.01f) &&
              NEAR(h.normal.z, 0.8f, 0.01f),
          "sweep edge dist");
  // a miss, and starting behind a one-sided wall (inside the wall box): no hit from the back
  REQUIRE(!k64_colmesh_sweep_sphere(m, V(0, 8, 0), V(0, 8, -20), 0.2f, &h), "sweep miss");
  REQUIRE(!k64_colmesh_sweep_sphere(m, V(-7.8f, 1, 0), V(-20, 1, 0), 0.1f, &h), "sweep from behind");
  // tunnelling: a 5 cm fence (x 6, z -6..-3) hit at every speed, stepping at 60 Hz
  static const float speeds[4] = { 30.f, 120.f, 480.f, 1500.f };
  for (int k = 0; k < 4; k++) {
    k64_vec3_t p = V(40, 1, -4.5f);
    bool got = false;
    for (int i = 0; i < 4000 && p.x > -10.f; i++) {
      k64_vec3_t q = V(p.x - speeds[k] * DT, 1, -4.5f);
      if (k64_colmesh_sweep_sphere(m, p, q, 0.1f, &h)) {
        got = true;
        REQUIRE(NEAR(p.x + (q.x - p.x) * h.t, 6.125f, 0.005f), "fence dist");
        break;
      }
      p = q;
    }
    REQUIRE(got, "tunnelled");
  }
  // moving body: the sliding platform is at z -18.4 at t = 2.25 s, back at -14.4 at t = 0
  k64_level_update(&st.lv, 2.25f);
  REQUIRE(k64_colmesh_sweep_sphere(m, V(0, 2, -18.4f), V(0, -2, -18.4f), 0.2f, &h), "sweep platform");
  REQUIRE((h.id >> 16) == 1 && NEAR(h.t * 4.f, 1.8f, 0.01f) && NEAR(h.pos.y, 0.f, 0.01f), "sweep platform dist");
  k64_level_update(&st.lv, 0.f);
  REQUIRE(!k64_colmesh_sweep_sphere(m, V(0, 2, -18.4f), V(0, -2, -18.4f), 0.2f, &h), "sweep gap");
  // the turning plate (1.2 rad/s): a side sweep along x at its mid height meets the face turned by the yaw
  k64_level_update(&st.lv, 1.f);
  REQUIRE(k64_colmesh_sweep_sphere(m, V(-8, -0.2f, -33.2f), V(8, -0.2f, -33.2f), 0.1f, &h) && (h.id >> 16) == 2, "sweep plate");
  float yaw = 1.2f, cs = k64_cosf(yaw), sn = k64_sinf(yaw), mx = k64_fabsf(cs) > k64_fabsf(sn) ? k64_fabsf(cs) : k64_fabsf(sn);
  REQUIRE(NEAR(-8.f + h.t * 16.f, -(2.2f + 0.1f) / mx, 0.02f), "sweep plate dist");
  return true;
}

static bool self_test(void) {
  REQUIRE(sim_load(&st), "load");
  REQUIRE(NEAR(k64_level_spawn(&st.lv, "spawn_start")->pos.z, 6.f, 0.01f), "spawn");
  if (!test_sweep()) return false;

  // the whole route by the autopilot: camera clear of the level every tick, every gem
  REQUIRE(sim_load(&st), "reload");
  st.check_cam = true;
  st.cam_min = 99.f;
  sim_start(&st);
  u32 sw_n0 = 0;
  for (int i = 0; i < 60 * 100 && st.stage < 12; i++) sim_tick(&st, NULL);
  (void)sw_n0;
  k64_printf("[95] route %u ticks stage %d gems %u falls %u orbs %u (wall %u plat %u crate %u) cam pulled %u min %d mm bad %u\n", st.ticks, st.stage,
             st.ngem, st.falls, st.throws, st.wall_hits, st.plat_hits, st.crate_hits, st.cam_pulled, (int)(st.cam_min * 1000), st.cam_bad);
  REQUIRE(st.cam_bad == 0, "camera inside geometry");
  REQUIRE(st.cam_pulled > 20 && st.cam_min < 5.f, "camera never pulled in");
  REQUIRE(st.wall_hits >= 1 && st.plat_hits >= 1, "orbs");
  REQUIRE(st.ngem == NGEM, "gems");
  return true;
}

// ---- drawing ----------------------------------------------------------------------------------------------------
#define MAXOBJ 32
static k64_vtx_t vbuf[MAXOBJ * 24] K64_ALIGN(16);
static u8 okind[MAXOBJ];                   // 0 box (6 quads), 1 octahedron (8 triangles)
static u32 nobj;
static k64_mtxfx_t mtx_obj K64_ALIGN(16);
static k64_kgfx_lights_t lights K64_ALIGN(16);
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[2048] K64_ALIGN(16);
static u64 rdp_state[3] K64_ALIGN(16);
static k64_world_t world;

static u8 dim(u8 c, u32 s) { return (u8)(c * s / 255); }

static void quad(k64_vtx_t *v, k64_vec3_t a, k64_vec3_t b, k64_vec3_t cc, k64_vec3_t d, k64_vec3_t c, u8 r, u8 g, u8 bl) {
  k64_vec3_t n = k64_vec3_normalize(k64_vec3_cross(k64_vec3_sub(b, a), k64_vec3_sub(cc, a)));
  k64_vec3_t mid = k64_vec3_scale(k64_vec3_add(k64_vec3_add(a, b), k64_vec3_add(cc, d)), 0.25f);
  if (k64_vec3_dot(n, k64_vec3_sub(mid, c)) < 0.f) {
    k64_vec3_t t = b;
    b = d;
    d = t;
    n = k64_vec3_scale(n, -1.f);
  }
  u16 pn = k64_kgfx_pack_normal(n.x, n.y, n.z);
  k64_vec3_t p[4] = { a, b, cc, d };
  for (int i = 0; i < 4; i++)
    v[i] = (k64_vtx_t){ (s16)(p[i].x * UNIT), (s16)(p[i].y * UNIT), (s16)(p[i].z * UNIT), pn, r, g, bl, 255, 0, 0 };
}

// A box from its 8 world corners (bit 0 = +u, bit 1 = +v, bit 2 = +w), shaded per face.
static void box8(const k64_vec3_t *k, u8 r, u8 g, u8 b) {
  if (nobj >= MAXOBJ) return;
  okind[nobj] = 0;
  k64_vtx_t *v = &vbuf[nobj++ * 24];
  k64_vec3_t c = V(0, 0, 0);
  for (int i = 0; i < 8; i++) c = k64_vec3_add(c, k[i]);
  c = k64_vec3_scale(c, 0.125f);
  static const u8 f[6][4] = { { 0, 1, 3, 2 }, { 4, 5, 7, 6 }, { 0, 1, 5, 4 }, { 2, 3, 7, 6 }, { 0, 2, 6, 4 }, { 1, 3, 7, 5 } };
  static const u8 sh[6] = { 150, 255, 200, 230, 215, 215 };
  for (int i = 0; i < 6; i++)
    quad(v + i * 4, k[f[i][0]], k[f[i][1]], k[f[i][2]], k[f[i][3]], c, dim(r, sh[i]), dim(g, sh[i]), dim(b, sh[i]));
}

// A box of half sizes (hx, hy, hz) about local (0, cy, 0) of a kinematic body, at its placement.
static void body_box(const k64_colkin_t *kin, float hx, float hy, float hz, float cy, u8 r, u8 g, u8 b) {
  k64_vec3_t k[8];
  for (int i = 0; i < 8; i++)
    k[i] = k64_colkin_to_world(kin, V((i & 1) ? hx : -hx, cy + ((i & 2) ? hy : -hy), (i & 4) ? hz : -hz));
  box8(k, r, g, b);
}

// A box turned by `yaw` about y (feet at y0): hx / hz half widths, h tall.
static void yaw_box(k64_vec3_t p, float yaw, float hx, float hz, float y0, float h, u8 r, u8 g, u8 b) {
  float sn = k64_sinf(yaw), cs = k64_cosf(yaw);
  k64_vec3_t f = V(sn, 0, -cs), rt = V(cs, 0, sn), k[8];
  for (int i = 0; i < 8; i++) {
    float u = (i & 1) ? hx : -hx, w = (i & 4) ? hz : -hz;
    k[i] = V(p.x + rt.x * u + f.x * w, p.y + y0 + ((i & 2) ? h : 0.f), p.z + rt.z * u + f.z * w);
  }
  box8(k, r, g, b);
}

static void gem_obj(k64_vec3_t c, float yaw, float sz) {
  if (nobj >= MAXOBJ) return;
  okind[nobj] = 1;
  k64_vtx_t *v = &vbuf[nobj++ * 24];
  float sn = k64_sinf(yaw), cs = k64_cosf(yaw);
  k64_vec3_t p[6] = { V(sz, 0, 0), V(-sz, 0, 0), V(0, sz * 1.4f, 0), V(0, -sz * 1.4f, 0), V(0, 0, sz), V(0, 0, -sz) };
  for (int i = 0; i < 6; i++) p[i] = V(c.x + cs * p[i].x + sn * p[i].z, c.y + p[i].y, c.z - sn * p[i].x + cs * p[i].z);
  static const u8 fc[8][3] = { { 0, 2, 4 }, { 4, 2, 1 }, { 1, 2, 5 }, { 5, 2, 0 }, { 4, 3, 0 }, { 1, 3, 4 }, { 5, 3, 1 }, { 0, 3, 5 } };
  for (int f = 0; f < 8; f++) {
    k64_vec3_t a = p[fc[f][0]], b = p[fc[f][1]], d = p[fc[f][2]];
    k64_vec3_t n = k64_vec3_normalize(k64_vec3_cross(k64_vec3_sub(b, a), k64_vec3_sub(d, a)));
    k64_vec3_t mid = k64_vec3_scale(k64_vec3_add(k64_vec3_add(a, b), d), 1.f / 3.f);
    if (k64_vec3_dot(n, k64_vec3_sub(mid, c)) < 0.f) {
      k64_vec3_t t = b;
      b = d;
      d = t;
      n = k64_vec3_scale(n, -1.f);
    }
    u16 pn = k64_kgfx_pack_normal(n.x, n.y, n.z);
    k64_vec3_t q3[3] = { a, b, d };
    for (int i = 0; i < 3; i++)
      v[f * 3 + i] = (k64_vtx_t){ (s16)(q3[i].x * UNIT), (s16)(q3[i].y * UNIT), (s16)(q3[i].z * UNIT), pn, 240, (u8)(60 + 20 * f), 170, 255, 0, 0 };
  }
}

static void draw_objects(const sim_t *s) {
  nobj = 0;
  const k64_level_t *lv = &s->lv;
  body_box(&lv->kin[0], 1.6f, 0.2f, 1.6f, -0.2f, 240, 160, 40);
  body_box(&lv->kin[1], 2.2f, 0.2f, 2.2f, -0.2f, 60, 120, 230);
  for (int i = 0; i < NCRATE; i++) {
    const k64_b3body_t *b = &s->w.bodies[s->crate[i]];
    k64_vec3_t k[8];
    for (int j = 0; j < 8; j++) {
      k64_vec3_t o = k64_vec3_add(k64_vec3_add(k64_vec3_scale(b->ax[0], (j & 1) ? b->half.x : -b->half.x),
                                               k64_vec3_scale(b->ax[1], (j & 2) ? b->half.y : -b->half.y)),
                                  k64_vec3_scale(b->ax[2], (j & 4) ? b->half.z : -b->half.z));
      k[j] = k64_vec3_add(b->p, o);
    }
    box8(k, 175, 120, 60);
  }
  // the runner: legs-body box, head, and a visor on the facing side
  bool air = s->c.state != K64_PLAT_GROUND;
  k64_vec3_t p = s->mv.pos;
  float h = k64_plat_height(&s->c, STAND_H);
  yaw_box(p, s->heading, 0.3f, 0.22f, 0.f, h * 0.72f, 235, air ? 90 : 190, 50);
  yaw_box(p, s->heading, 0.24f, 0.24f, h * 0.72f, h * 0.28f, 245, 215, 170);
  float sn = k64_sinf(s->heading), cs = k64_cosf(s->heading);
  yaw_box(V(p.x + sn * 0.2f, p.y, p.z - cs * 0.2f), s->heading, 0.18f, 0.06f, h * 0.8f, h * 0.1f, 30, 30, 40);
  for (int i = 0; i < MAXORB; i++)
    if (s->orb[i].on) {
      k64_vec3_t o = s->orb[i].p, k[8];
      for (int j = 0; j < 8; j++) k[j] = V(o.x + ((j & 1) ? 0.16f : -0.16f), o.y + ((j & 2) ? 0.16f : -0.16f), o.z + ((j & 4) ? 0.16f : -0.16f));
      box8(k, 255, 240, 80);
    }
  for (int i = 0; i < NGEM; i++)
    if (!s->gem[i]) gem_obj(s->gem_pos[i], s->t * 2.f + i, 0.3f);
  k64_dcache_writeback(vbuf, nobj * 24 * sizeof(k64_vtx_t));
}

static void draw(const sim_t *s, const k64_mat4_t *viewproj, k64_vec3_t eye) {
  draw_objects(s);
  k64_world_view(&world, viewproj, eye);
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  k64_world_draw(&world, &l);
  k64_kgfx_rdp(&l, rdp_state, sizeof rdp_state);
  k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_Z, 0, K64_KGFX_LIGHTING);
  k64_mat4_t sc, m;
  k64_mat4_scale(&sc, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
  k64_mat4_mul(&m, viewproj, &sc);
  k64_mtx_to_fixed(&mtx_obj, &m);
  k64_kgfx_mtx(&l, &mtx_obj);
  k64_kgfx_lights(&l, &lights);
  for (u32 i = 0; i < nobj; i++) {
    k64_kgfx_vtx(&l, vbuf + i * 24, 24, 0);
    if (okind[i] == 0) {
      for (u32 q = 0; q < 6; q++) {
        u32 b = q * 4;
        k64_kgfx_tri2(&l, b, b + 1, b + 2, b, b + 2, b + 3);
      }
    } else {
      for (u32 f = 0; f < 8; f += 2) k64_kgfx_tri2(&l, f * 3, f * 3 + 1, f * 3 + 2, f * 3 + 3, f * 3 + 4, f * 3 + 5);
    }
  }
  k64_kgfx_end(&l);
  k64_dcache_writeback(&mtx_obj, sizeof mtx_obj);
  k64_kgfx_run(&l);
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, 320 * 240 * 2, 64);
  k64_viewport_set(&vp, 320, 240);

  bool pass = self_test();
  if (pass) k64_printf("[95] self-test PASS\n");
  else k64_printf("[95] self-test FAIL %s\n", why);

  static sim_t g;
  K64_ASSERT(sim_load(&g));
  sim_start(&g);
  K64_ASSERT(k64_world_load(&world, load_blob(plat_w, plat_w_end)));
  k64_kgfx_light_t lt[2] = {
    { { 0.4f, 1.f, 0.3f }, 220, 215, 200 },
    { { -0.6f, 0.3f, -0.7f }, 70, 80, 110 },
  };
  k64_kgfx_lights_set(&lights, lt, 2, 70, 70, 80, 0);
  rdp_state[0] = k64_rdpc_sync_pipe();
  rdp_state[1] = k64_rdpc_other_modes(K64_OM_1C_OPAQUE | K64_OM_ZBUF);
  rdp_state[2] = k64_rdpc_combine(K64_CC_SHADE);
  k64_dcache_writeback(&vp, sizeof vp);
  k64_dcache_writeback(&lights, sizeof lights);
  k64_dcache_writeback(rdp_state, sizeof rdp_state);

  float acc = 0.f, wait = 0.f;
  u32 last = k64_count(), fps_t = last, fps_n = 0, fps = 0;
  u64 cpu_sum = 0;
  u32 cpu_max = 0, cpu_n = 0;
  k64_pad_poll();
  for (u32 frame = 0;; frame++) {
    u32 now = k64_count();
    float dt = (float)K64_US(now - last) * 1e-6f;
    last = now;
    if (dt > 0.1f) dt = 0.1f;
    acc += dt;
    u32 c0 = k64_count();
    for (int n = 0; acc >= DT && n < 4; n++, acc -= DT) {
      if (g.stage >= 12) {                                     // route done: a pause, then again
        wait += DT;
        if (wait > 3.f) {
          wait = 0.f;
          sim_start(&g);
        }
        sim_tick(&g, NULL);
      } else sim_tick(&g, &k64_pads[0]);
    }
    if (acc > DT) acc = 0.f;
    k64_mat4_t proj, vmx, viewproj;
    k64_mat4_perspective(&proj, g.view.fov, 320.f / 240.f, 0.1f, 90.f);
    k64_view_matrix(&g.view, &vmx);
    k64_mat4_mul(&viewproj, &proj, &vmx);

    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(110, 150, 200, 255) * 0x10001u, true);
    draw(&g, &viewproj, g.view.eye);
    u32 cpu = K64_US(k64_count() - c0);
    cpu_sum += cpu;
    cpu_n++;
    if (cpu > cpu_max) cpu_max = cpu;
    u32 st_ = k64_kgfx_wait();
    if (st_) k64_printf("[95] kgfx status %x\n", st_);
    k64_rmode_forget();
    fps_n++;
    if (K64_US(k64_count() - fps_t) >= 1000000) {
      fps = fps_n;
      fps_n = 0;
      fps_t = k64_count();
    }
    u32 sw10 = g.sweep_n ? (u32)(g.sweep_cyc * 10000000ull / K64_COUNT_HZ / g.sweep_n) : 0;
    k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  95 plat3d  self-test %s", pass ? "PASS" : "FAIL");
    k64_text_printf(8, 20, 0xFFE040FF, "gems %u/%d  orbs %u  falls %u  %s", g.ngem, NGEM, g.throws, g.falls, g.manual_t > 0.f ? "PAD" : "AUTO");
    k64_text_printf(8, 220, 0xFFE040FF, "%u fps  cpu %u us  sweep %u.%u us", fps, cpu_n ? (u32)(cpu_sum / cpu_n) : 0, sw10 / 10, sw10 % 10);
    k64_rdp_wait_idle();
    k64_display_show(fb);
    k64_pad_poll();
    if ((frame & 127) == 127) {
      k64_printf("[95] frame cpu us=%u max=%u sweep us=%u.%u\n", (u32)(cpu_sum / cpu_n), cpu_max, sw10 / 10, sw10 % 10);
      k64_printf("[95] frame %u stage %d gems %u t %d state %d\n", frame, g.stage, g.ngem, (int)(g.t * 100), g.c.state);
      cpu_max = 0;
    }
  }
}
