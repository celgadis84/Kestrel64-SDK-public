// Demo 88 — platformer character controller (k64/ctl/platformer.h) on the 2D tile kit.
// Self-test of every mechanic on small hand-made rooms (apex height, jump cut, coyote time,
// jump buffer, wall slide + wall jump, ledge grab + climb, ladder, crouch under a low ceiling,
// drop through a one-way platform), then a level: an autopilot runs, jumps at walls, wall-jumps
// up shafts, grabs ledges and climbs ladders; the stick takes over (A jump, up / down ladders,
// down crouch, down + A drop, Z double jump on/off).
// Drawn with RDP fill rectangles; the view scrolls with the runner.
#include <k64/k64.h>
#include <k64/collision.h>
#include <k64/ctl/platformer.h>

#define TS 16
#define DT (1.f / 60)

// ---- rooms from strings: '#' solid, '-' one-way, '/' '\' slopes, 'H' ladder, '.' empty ------------
typedef struct {
  u8 tiles[64 * 16];
  bool ladder[64 * 16];
  k64_tile2d_map_t m;
} room_t;

static void room_load(room_t *r, const char *const *rows, int w, int h) {
  for (int y = 0; y < h; y++) {
    K64_ASSERT((int)__builtin_strlen(rows[y]) == w);
    for (int x = 0; x < w; x++) {
      char ch = rows[y][x];
      r->tiles[y * w + x] = ch == '#' ? K64_TILE_SOLID : ch == '-' ? K64_TILE_ONEWAY : ch == '/' ? K64_TILE_SLOPE_R
                          : ch == '\\' ? K64_TILE_SLOPE_L : K64_TILE_EMPTY;
      r->ladder[y * w + x] = ch == 'H';
    }
  }
  r->m = (k64_tile2d_map_t){ r->tiles, NULL, (u16)w, (u16)h, TS };
}

// The body's centre over a ladder tile.
static bool on_ladder(const room_t *r, float x, float feet, float h) {
  int tx = (int)(x / TS), ty = (int)((feet - h * 0.5f) / TS);
  if (tx < 0 || ty < 0 || tx >= r->m.w || ty >= r->m.h) return false;
  return r->ladder[ty * r->m.w + tx];
}

// ---- self-test -------------------------------------------------------------------------------------
static k64_plat_params_t tp;
static k64_plat_t c;
static room_t room;
static float bx, bf;                     // body: bottom centre
#define HW 5.f
#define BH 14.f
static bool ok = true;
#define CHECK(cond, what) do { if (!(cond)) { k64_printf("[88] FAIL %s x %d feet %d st %d vy %d\n", what, (int)bx, (int)bf, c.state, (int)c.vel.y); ok = false; } } while (0)

static u16 tick(float mx, bool jump, bool held, bool up, bool down, float h) {
  k64_plat_input_t in = { mx, 0.f, jump, held, up, down, on_ladder(&room, bx, bf, h) };
  k64_plat_tile2d(&c, &room.m, &bx, &bf, HW, h, &in, DT);
  return c.events;
}
static void start(const char *const *rows, int w, int h, float x, float feet) {
  room_load(&room, rows, w, h);
  k64_plat_init(&c, &tp);
  bx = x;
  bf = feet;
  for (int i = 0; i < 30; i++) tick(0, false, false, false, false, BH);   // settle on the floor
}

static const char *const r_flat[] = {
  "##########",
  "#........#",
  "#........#",
  "#........#",
  "#........#",
  "#........#",
  "#........#",
  "##########",
};
static const char *const r_edge[] = {
  "################",
  "#..............#",
  "#..............#",
  "#..............#",
  "#..............#",
  "#####..........#",
  "#..............#",
  "#..............#",
  "#..............#",
  "################",
};
static const char *const r_wall[] = {
  "########",
  "#......#",
  "#......#",
  "#......#",
  "#......#",
  "#......#",
  "#......#",
  "#......#",
  "#......#",
  "#......#",
  "########",
};
static const char *const r_ledge[] = {
  "##########",
  "#........#",
  "#........#",
  "#........#",
  "#.....####",
  "#.....####",
  "#.....####",
  "#.....####",
  "#........#",
  "##########",
};
static const char *const r_ladder[] = {
  "########",
  "#..H...#",
  "#..H...#",
  "#--H----",
  "#..H...#",
  "#..H...#",
  "#..H...#",
  "########",
};
static const char *const r_low[] = {
  "##########",
  "#........#",
  "#........#",
  "#....#####",
  "#........#",
  "##########",
};
static const char *const r_oneway[] = {
  "########",
  "#......#",
  "#......#",
  "#.----.#",
  "#......#",
  "#......#",
  "########",
};

static bool self_test(void) {
  k64_plat_params_2d(&tp);
  float jh = tp.jump_height;

  // apex with jump held = jump_height (trapezoid integration), and a cut jump much lower
  start(r_flat, 10, 8, 80, 112);
  CHECK(c.state == K64_PLAT_GROUND && bf == 112.f, "settle");
  float top = bf;
  CHECK(tick(0, true, true, false, false, BH) & K64_PLAT_EV_JUMP, "jump event");
  for (int i = 0; i < 60; i++) { tick(0, false, true, false, false, BH); if (bf < top) top = bf; }
  CHECK(k64_fabsf((112.f - top) - jh) < 1.5f, "apex");
  CHECK(c.state == K64_PLAT_GROUND, "land");
  top = bf;
  tick(0, true, true, false, false, BH);
  for (int i = 0; i < 60; i++) { tick(0, false, false, false, false, BH); if (bf < top) top = bf; }
  CHECK(112.f - top < 0.5f * jh, "cut");

  // coyote: jump 3 ticks after walking off works, 9 ticks after does not
  for (int late = 3; late <= 9; late += 6) {
    start(r_edge, 16, 10, 40, 80);
    int air = -1;
    u16 ev = 0;
    for (int i = 0; i < 60 && !(ev & K64_PLAT_EV_JUMP); i++) {
      if (air < 0 && c.state == K64_PLAT_AIR) air = i;
      ev |= tick(1, air >= 0 && i == air + late, true, false, false, BH);
    }
    CHECK(air > 0, "walk off");
    CHECK(late == 3 ? (ev & K64_PLAT_EV_JUMP) != 0 : !(ev & K64_PLAT_EV_JUMP), late == 3 ? "coyote" : "coyote expiry");
  }

  // buffer: jump pressed just before landing fires on landing
  start(r_flat, 10, 8, 80, 112);
  tick(0, true, true, false, false, BH);
  bool fired = false, pressed = false;
  for (int i = 0; i < 90 && !fired; i++) {
    bool press = !pressed && c.vel.y < 0.f && bf > 112.f - 6.f;
    pressed |= press;
    fired = (tick(0, press, true, false, false, BH) & K64_PLAT_EV_JUMP) && !press;
    if (press && (c.events & K64_PLAT_EV_JUMP)) fired = true;
  }
  CHECK(pressed && fired, "buffer");

  // wall slide, then wall jump away from it
  start(r_wall, 8, 11, 80, 160);
  bf = 40.f;
  c.state = K64_PLAT_AIR;
  for (int i = 0; i < 40; i++) tick(1, false, false, false, false, BH);
  CHECK(c.state == K64_PLAT_WALL && c.vel.y >= -tp.wall_slide - 0.1f, "wall slide");
  CHECK(tick(1, true, true, false, false, BH) & K64_PLAT_EV_WALL_JUMP, "wall jump");
  CHECK(c.vel.x < 0.f && c.vel.y > 0.f, "wall jump dir");

  // ledge: falling against the block with the stick into it grabs the top; up climbs on it
  start(r_ledge, 10, 10, 88, 144);
  bf = 66.f;                             // already beside the block, head above its top
  c.state = K64_PLAT_AIR;
  u16 ev = 0;
  for (int i = 0; i < 60 && c.state != K64_PLAT_LEDGE; i++) ev |= tick(1, false, false, false, false, BH);
  CHECK(c.state == K64_PLAT_LEDGE && (ev & K64_PLAT_EV_GRAB) && bf - BH == 64.f, "ledge grab");
  CHECK(tick(0, false, false, true, false, BH) & K64_PLAT_EV_CLIMB, "climb");
  CHECK(c.state == K64_PLAT_GROUND && bf == 64.f && bx > 96.f, "on top");

  // ladder: up climbs through the one-way floor, down comes back
  start(r_ladder, 8, 8, 56, 112);
  for (int i = 0; i < 90; i++) tick(0, false, false, true, false, BH);
  CHECK(c.state == K64_PLAT_LADDER && bf < 48.f, "ladder up");
  for (int i = 0; i < 120; i++) tick(0, false, false, false, true, BH);
  CHECK(c.state == K64_PLAT_GROUND && bf == 112.f, "ladder down");

  // crouch under a low ceiling: stays crouched there with down released
  start(r_low, 10, 6, 40, 80);
  for (int i = 0; i < 80; i++) tick(1, false, false, false, true, 20.f);
  CHECK(c.crouch && bx > 90.f, "crawl");
  tick(0, false, false, false, false, 20.f);
  CHECK(c.crouch, "no room to stand");

  // down + jump on a one-way platform drops through it
  start(r_oneway, 8, 7, 64, 30);
  CHECK(c.state == K64_PLAT_GROUND && bf == 48.f, "on one-way");
  tick(0, true, true, false, true, BH);
  for (int i = 0; i < 40; i++) tick(0, false, false, false, false, BH);
  CHECK(bf == 96.f, "drop through");
  return ok;
}

// ---- mesh adapter (3D, metres): floor + a 1.8 m block whose -x face is a wall ----------------------
static const k64_vec3_t mverts[] = {
  { -10, 0, -10 }, { -10, 0, 10 }, { 10, 0, 10 }, { 10, 0, -10 },          // floor
  { 2, 1.8f, -5 }, { 2, 1.8f, 5 }, { 4, 1.8f, 5 }, { 4, 1.8f, -5 },        // block top
  { 2, 0, -5 }, { 2, 0, 5 },                                               // block -x face bottom
};
static const u16 midx[] = { 0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7, 8, 9, 5, 8, 5, 4 };
static u8 mmem[4096] __attribute__((aligned(16)));

static bool mesh_test(void) {
  k64_colmesh_t m;
  bool mok = k64_colmesh_build(&m, mverts, midx, 6, 2.f, mmem, sizeof mmem);
  k64_plat_params_t p3;
  k64_plat_params_3d(&p3);
  k64_plat_t c3;
  k64_colmesh_mover_t mv;
  const float dt = 1.f / 30, sh = 1.6f;
  k64_plat_input_t idle = { 0 }, jump = { .jump = true, .jump_held = true }, held = { .jump_held = true };
  // apex
  k64_plat_init(&c3, &p3);
  k64_colmesh_mover_init(&mv, (k64_vec3_t){ -5, 0.5f, 0 }, 0.4f, sh);
  for (int i = 0; i < 20; i++) k64_plat_mesh(&c3, &m, &mv, sh, &idle, dt);
  bool landed = c3.state == K64_PLAT_GROUND && k64_fabsf(mv.pos.y) < 0.01f;
  float top = 0.f;
  k64_plat_mesh(&c3, &m, &mv, sh, &jump, dt);
  for (int i = 0; i < 40; i++) { k64_plat_mesh(&c3, &m, &mv, sh, &held, dt); if (mv.pos.y > top) top = mv.pos.y; }
  bool apex = k64_fabsf(top - p3.jump_height) < 0.05f;
  // ledge: falling beside the block with the stick into it, then up climbs on top
  k64_plat_init(&c3, &p3);
  k64_colmesh_mover_init(&mv, (k64_vec3_t){ 2.f - 0.45f, 0.6f, 0 }, 0.4f, sh);
  k64_plat_input_t into = { .move_x = 1.f }, up = { .up = true };
  for (int i = 0; i < 30 && c3.state != K64_PLAT_LEDGE; i++) k64_plat_mesh(&c3, &m, &mv, sh, &into, dt);
  bool grab = c3.state == K64_PLAT_LEDGE && k64_fabsf(mv.pos.y + sh - 1.8f) < 0.01f;
  k64_plat_mesh(&c3, &m, &mv, sh, &up, dt);
  bool climb = c3.state == K64_PLAT_GROUND && mv.pos.y > 1.79f && mv.pos.x > 2.f;
  k64_printf("[88] mesh build %d land %d apex %d (%d mm) grab %d climb %d\n", mok, landed, apex, (int)(top * 1000), grab,
             climb);
  return mok && landed && apex && grab && climb;
}

// ---- kinematic bodies: a lift moving up and sideways, a turning disc, then the lift vanishes -------
static const k64_vec3_t kv_small[] = { { -1, 0, -1 }, { -1, 0, 1 }, { 1, 0, 1 }, { 1, 0, -1 } };
static const k64_vec3_t kv_big[] = { { -2, 0, -2 }, { -2, 0, 2 }, { 2, 0, 2 }, { 2, 0, -2 } };
static const u16 kidx[] = { 0, 1, 2, 0, 2, 3 };
static u8 kmem_lvl[2048] __attribute__((aligned(16))), kmem_a[256] __attribute__((aligned(16))),
  kmem_b[256] __attribute__((aligned(16)));

static bool kin_test(void) {
  k64_colmesh_t lvl, ma, mb;
  bool mok = k64_colmesh_build(&lvl, mverts, midx, 2, 4.f, kmem_lvl, sizeof kmem_lvl) &&
             k64_colmesh_build(&ma, kv_small, kidx, 2, 4.f, kmem_a, sizeof kmem_a) &&
             k64_colmesh_build(&mb, kv_big, kidx, 2, 4.f, kmem_b, sizeof kmem_b);
  k64_colkin_t kin[2];
  k64_colkin_init(&kin[0], &ma, (k64_vec3_t){ 0, 0.5f, -6 }, 0.f);
  k64_colkin_init(&kin[1], &mb, (k64_vec3_t){ -5, 0.5f, 0 }, 0.f);
  k64_colmesh_attach(&lvl, kin, 2);
  k64_plat_params_t p3;
  k64_plat_params_3d(&p3);
  k64_plat_t c3;
  k64_colmesh_mover_t mv;
  const float dt = 1.f / 30, sh = 1.6f;
  k64_plat_input_t idle = { 0 };
  // lift: land on it, then 20 ticks of +5 cm up and +5 cm along x
  k64_plat_init(&c3, &p3);
  k64_colmesh_mover_init(&mv, (k64_vec3_t){ 0, 1.2f, -6 }, 0.4f, sh);
  for (int i = 0; i < 20; i++) k64_plat_mesh(&c3, &lvl, &mv, sh, &idle, dt);
  bool land = mv.ride == 0 && c3.state == K64_PLAT_GROUND && k64_fabsf(mv.pos.y - 0.5f) < 0.01f;
  bool ride = true;
  for (int i = 1; i <= 20; i++) {
    k64_colkin_set(&kin[0], (k64_vec3_t){ 0.05f * i, 0.5f + 0.05f * i, -6 }, 0.f);
    k64_colkin_set(&kin[1], kin[1].pos, kin[1].yaw);
    k64_plat_mesh(&c3, &lvl, &mv, sh, &idle, dt);
    if (mv.ride != 0 || c3.state != K64_PLAT_GROUND || k64_fabsf(mv.pos.y - kin[0].pos.y) > 0.01f) ride = false;
  }
  ride = ride && k64_fabsf(mv.pos.x - 1.f) < 0.01f;
  // the lift vanishes: fall to the floor
  kin[0].on = false;
  for (int i = 0; i < 40; i++) k64_plat_mesh(&c3, &lvl, &mv, sh, &idle, dt);
  bool fall = mv.ride < 0 && c3.state == K64_PLAT_GROUND && k64_fabsf(mv.pos.y) < 0.01f;
  // disc: stand 1.5 m off its centre, turn it 1.5 rad in 30 ticks
  k64_plat_init(&c3, &p3);
  k64_colmesh_mover_init(&mv, (k64_vec3_t){ -3.5f, 0.6f, 0 }, 0.4f, sh);
  for (int i = 0; i < 10; i++) k64_plat_mesh(&c3, &lvl, &mv, sh, &idle, dt);
  float turned = 0.f;
  for (int i = 1; i <= 30; i++) {
    k64_colkin_set(&kin[1], kin[1].pos, 0.05f * i);
    k64_colmesh_result_t r;
    k64_colmesh_move(&lvl, &mv, (k64_vec3_t){ 0, 0, 0 }, true, &r);
    turned += r.carry_yaw;
  }
  float s, co;
  k64_sincosf(1.5f, &s, &co);
  bool disc = mv.ride == 1 && k64_fabsf(mv.pos.x - (-5.f + 1.5f * co)) < 0.01f && k64_fabsf(mv.pos.z - (-1.5f * s)) < 0.01f &&
              k64_fabsf(turned - 1.5f) < 1e-3f;
  // rays see the bodies (and not the vanished one)
  k64_col_hit_t h;
  bool ray = k64_colmesh_ray(&lvl, (k64_vec3_t){ -5, 3, 1 }, (k64_vec3_t){ -5, -1, 1 }, &h) && k64_fabsf(h.pos.y - 0.5f) < 1e-3f &&
             h.normal.y > 0.99f && k64_colmesh_ray(&lvl, (k64_vec3_t){ 1, 3, -6 }, (k64_vec3_t){ 1, -1, -6 }, &h) &&
             k64_fabsf(h.pos.y) < 1e-3f;
  // triggers: one on the disc where the mover stands (turned with it), one in world space where
  // that spot was before the turn, then a world box walked through
  k64_trigger_t on_disc = { { { 1.3f, 0, -0.2f }, { 1.7f, 1, 0.2f } }, &kin[1], 1, false };
  k64_trigger_t old_spot = { { { -3.7f, 0.5f, -0.2f }, { -3.3f, 1.5f, 0.2f } }, NULL, 2, false };
  bool trig = k64_trigger_update(&on_disc, &mv) == K64_TRIG_ENTER && k64_trigger_update(&on_disc, &mv) == K64_TRIG_STAY &&
              k64_trigger_update(&old_spot, &mv) == K64_TRIG_OUT;
  k64_trigger_t gate = { { { -1, 0, -1 }, { 1, 2, 1 } }, NULL, 3, false };
  static const float gx[] = { -2.f, -1.3f, 0.f, 1.5f };
  static const u8 gev[] = { K64_TRIG_OUT, K64_TRIG_ENTER, K64_TRIG_STAY, K64_TRIG_EXIT };
  k64_colmesh_mover_t g;
  k64_colmesh_mover_init(&g, (k64_vec3_t){ 0, 0, 0 }, 0.4f, sh);
  for (int i = 0; i < 4; i++) {
    g.pos.x = gx[i];
    if (k64_trigger_update(&gate, &g) != gev[i]) trig = false;
  }
  k64_printf("[88] kin build %d land %d ride %d fall %d disc %d (%d,%d mm) ray %d trig %d\n", mok, land, ride, fall, disc,
             (int)(mv.pos.x * 1000), (int)(mv.pos.z * 1000), ray, trig);
  return mok && land && ride && fall && disc && ray && trig;
}

// ---- 2.5D path: straight along +x, quarter arc (r 8 around the origin), straight along -z into a
// wall across the path at z = -6 ----------------------------------------------------------------------
static const k64_vec3_t pverts[] = {
  { -12, 0, -12 }, { -12, 0, 12 }, { 12, 0, 12 }, { 12, 0, -12 },
  { 6, 0, -6 }, { 10, 0, -6 }, { 10, 3, -6 }, { 6, 3, -6 },
};
static const u16 pidx[] = { 0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7 };
static u8 pmem[4096] __attribute__((aligned(16)));

static bool path_test(void) {
  k64_vec3_t pts[11];
  float cum[11];
  pts[0] = (k64_vec3_t){ -10, 0, 8 };
  for (int i = 0; i <= 8; i++) {           // arc (0, 8) -> (8, 0)
    float s, co;
    k64_sincosf(i * (K64_PI / 16), &s, &co);
    pts[1 + i] = (k64_vec3_t){ 8 * s, 0, 8 * co };
  }
  pts[10] = (k64_vec3_t){ 8, 0, -10 };
  k64_path_t path;
  k64_path_init(&path, pts, 11, 1.f, cum);
  float wall_s = cum[9] + 6.f;             // the wall plane along the last straight

  k64_colmesh_t m;
  bool mok = k64_colmesh_build(&m, pverts, pidx, 4, 4.f, pmem, sizeof pmem);
  k64_plat_params_t p3;
  k64_plat_params_3d(&p3);
  k64_plat_t c3;
  k64_plat_init(&c3, &p3);
  k64_colmesh_mover_t mv;
  k64_colmesh_mover_init(&mv, (k64_vec3_t){ -8, 0.3f, 8.4f }, 0.4f, 1.6f);
  k64_plat_path_t pl;
  k64_plat_path_init(&pl, &path, &mv, 0.f);
  k64_cam_side_t cam;
  k64_cam_side_init(&cam);
  k64_view_t view;
  const float dt = 1.f / 30;
  k64_plat_input_t run = { .move_x = 1.f };
  float maxlat = 0.f, prev = pl.s, arc_ds = 0.f;
  bool mono = true, cam_out = true;
  for (int i = 0; i < 150; i++) {
    k64_plat_mesh_path(&c3, &m, &mv, 1.6f, &pl, &run, dt);
    float lat;
    k64_path_project(&path, mv.pos, -1, &lat);
    if (k64_fabsf(lat) > maxlat) maxlat = k64_fabsf(lat);
    if (pl.s < prev - 1e-4f) mono = false;
    if (pl.s > cum[3] && pl.s < cum[7]) arc_ds = pl.s - prev;   // full speed on the arc
    prev = pl.s;
    k64_path_cam_side(&path, &cam, (k64_vec3_t){ pl.s, mv.pos.y, 0.f }, c3.vel.x, dt, &view);
    // the camera stays outside the bend: farther from the arc's centre than what it looks at
    if (view.eye.x * view.eye.x + view.eye.z * view.eye.z < view.at.x * view.at.x + view.at.z * view.at.z) cam_out = false;
  }
  bool speed = k64_fabsf(arc_ds - p3.run_speed * dt) < 0.01f;
  bool stop = k64_fabsf(pl.s - (wall_s - mv.radius)) < 0.05f && k64_fabsf(c3.vel.x) < 0.01f;
  k64_printf("[88] path build %d lat %d mm mono %d speed %d (%d mm/tick) stop %d (%d mm) cam %d\n", mok,
             (int)(maxlat * 1000), mono, speed, (int)(arc_ds * 1000), stop, (int)((pl.s - wall_s) * 1000), cam_out);
  return mok && maxlat < 0.01f && mono && speed && stop && cam_out;
}

// ---- level -----------------------------------------------------------------------------------------
#define MW 64
#define MH 15
static const char *const level[MH] = {
  "################################################################",
  "#......................................................#.......#",
  "#......................................................#.......#",
  "#...........................................#########..#.......#",
  "#...................................................#..#.......#",
  "#................................H..................#..#.......#",
  "#................................H##................#..#...---.#",
  "#......................----......H##................#..#.......#",
  "#................................H##................#..#.......#",
  "#................................H##................#..#.......#",
  "#.................----...........H##................#..#---....#",
  "#..............#.................H##...................#.......#",
  "#..............#.................H##.../##\\............#.......#",
  "#....###.......#.................H##../####\\...........#.......#",
  "################################################################",
};

static void fill(int x0, int y0, int x1, int y1, u32 col) {
  if (x0 < 0) x0 = 0;
  if (x1 > 320) x1 = 320;
  if (x0 >= x1 || y0 >= y1) return;
  k64_rdp_set_fill_color(k64_rgba16((u8)(col >> 24), (u8)(col >> 16), (u8)(col >> 8), 255) * 0x10001u);
  k64_rdp_fill_rect(x0, y0, x1, y1);
}

static void draw_room(int sx) {
  for (int r = 0; r < MH; r++)
    for (int cx = sx / TS; cx <= (sx + 320) / TS && cx < MW; cx++) {
      u8 k = room.tiles[r * MW + cx];
      int x = cx * TS - sx, y = r * TS;
      if (room.ladder[r * MW + cx]) {
        fill(x + 3, y, x + 5, y + TS, 0xB08850FF);
        fill(x + 11, y, x + 13, y + TS, 0xB08850FF);
        fill(x + 3, y + 6, x + 13, y + 8, 0xB08850FF);
        fill(x + 3, y + 14, x + 13, y + 16, 0xB08850FF);
      }
      if (k == K64_TILE_SOLID) {
        fill(x, y, x + TS, y + TS, 0x5A6A48FF);
        fill(x, y, x + TS, y + 2, 0x7C8C60FF);
      } else if (k == K64_TILE_ONEWAY) {
        fill(x, y, x + TS, y + 4, 0xC89040FF);
      } else if (k == K64_TILE_SLOPE_R || k == K64_TILE_SLOPE_L) {
        for (int i = 0; i < 4; i++) {
          float f = (i + 0.5f) / 4.f;
          int t = y + (int)(TS * (k == K64_TILE_SLOPE_R ? 1.f - f : f));
          fill(x + i * 4, t, x + i * 4 + 4, y + TS, 0x6A7A54FF);
        }
      }
    }
}

static const char *const state_name[] = { "ground", "air   ", "wall  ", "ledge ", "ladder" };

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  bool pass = self_test();
  pass = mesh_test() && pass;
  pass = path_test() && pass;
  pass = kin_test() && pass;
  k64_printf("[88] self-test %s\n", pass ? "PASS" : "FAIL");

  k64_plat_params_t pp;
  k64_plat_params_2d(&pp);
  room_load(&room, level, MW, MH);
  k64_plat_init(&c, &pp);
  bx = 3 * TS;
  bf = 14 * TS;
  float dir = 1.f, stuck = 0.f, climb_t = 0.f;
  u32 jumps = 0, walljumps = 0, grabs = 0, climbs = 0, cpu_us = 0;
  u32 rng = 777;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_pad_t *pad = &k64_pads[0];
    if (pad->pressed & K64_PAD_Z) pp.air_jumps = pp.air_jumps ? 0 : 1;
    bool manual = pad->x > 20 || pad->x < -20 || pad->y > 40 || pad->y < -40 || (pad->held & K64_PAD_A);
    bool lad = on_ladder(&room, bx, bf, k64_plat_height(&c, BH));
    k64_plat_input_t in;
    if (manual) {
      in = (k64_plat_input_t){ pad->x / 80.f, 0.f, (pad->pressed & K64_PAD_A) != 0, (pad->held & K64_PAD_A) != 0,
                               pad->y > 40, pad->y < -40, lad };
      if (in.move_x > 1.f) in.move_x = 1.f;
      if (in.move_x < -1.f) in.move_x = -1.f;
    } else {                               // autopilot
      rng = rng * 1664525u + 1013904223u;
      bool wall = c.state == K64_PLAT_WALL;
      bool jump = (c.state == K64_PLAT_GROUND && (rng >> 24) < 4) || (wall && (rng >> 24) < 40);
      if (lad && c.state != K64_PLAT_LEDGE) climb_t += DT;
      in = (k64_plat_input_t){ dir, 0.f, jump, true, (lad && climb_t < 3.f) || c.state == K64_PLAT_LEDGE, false, lad };
      if (!lad) climb_t = 0.f;
    }
    u32 t0 = k64_count();
    float px = bx;
    k64_plat_tile2d(&c, &room.m, &bx, &bf, HW, BH, &in, DT);
    cpu_us = K64_US(k64_count() - t0);
    if (c.events & (K64_PLAT_EV_JUMP | K64_PLAT_EV_AIR_JUMP)) jumps++;
    if (c.events & K64_PLAT_EV_WALL_JUMP) { walljumps++; dir = c.vel.x > 0.f ? 1.f : -1.f; }
    if (c.events & K64_PLAT_EV_GRAB) grabs++;
    if (c.events & K64_PLAT_EV_CLIMB) climbs++;
    if (!manual && c.state == K64_PLAT_GROUND) {
      stuck = k64_fabsf(bx - px) < 0.2f ? stuck + DT : 0.f;
      if (stuck > 0.5f) { dir = -dir; stuck = 0.f; }
    }

    float h = k64_plat_height(&c, BH);
    int sx = (int)k64_clampf(bx - 160.f, 0.f, (float)(MW * TS - 320));
    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, NULL);
    k64_rdp_clear(k64_rgba16(90, 120, 170, 255) * 0x10001u, false);
    draw_room(sx);
    int x0 = (int)(bx - HW) - sx, y0 = (int)(bf - h);
    u32 col = c.state == K64_PLAT_GROUND ? 0xF0D040FF : c.state == K64_PLAT_WALL ? 0x40D0F0FF
            : c.state == K64_PLAT_LEDGE ? 0xF040F0FF : c.state == K64_PLAT_LADDER ? 0x60F060FF : 0xF08040FF;
    fill(x0, y0, x0 + (int)(2 * HW), (int)bf, col);
    fill(x0 + (c.facing > 0 ? 6 : 1), y0 + 2, x0 + (c.facing > 0 ? 9 : 4), y0 + 5, 0x202020FF);
    k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  88 platformer  %s", ok ? "PASS" : "FAIL");
    k64_text_printf(8, 208, 0xFFE040FF, "%s %2u us  jump %u wall %u grab %u", state_name[c.state], cpu_us,
                    jumps, walljumps, grabs);
    k64_text_printf(8, 220, 0xC0C0C0FF, "A jump  up/dn ladder  dn crouch  Z 2x %s", pp.air_jumps ? "on" : "off");
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    k64_display_show(fb);
    if ((frame & 127) == 127)
      k64_printf("[88] frame %u x %d feet %d %s us %u jump %u wall %u grab %u climb %u\n", frame, (int)bx, (int)bf,
                 state_name[c.state], cpu_us, jumps, walljumps, grabs, climbs);
  }
}
