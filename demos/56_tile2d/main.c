// Demo 56 — 2D tile collision kit (k64/col/tile2d.h): a platformer room with solid blocks,
// one-way platforms ('-') and 45-degree slopes. A runner patrols on its own (jumps at walls,
// sometimes drops through platforms); the stick takes over, A jumps, down + A drops.
// Drawn with RDP fill rectangles; the view scrolls with the runner.
#include <k64/k64.h>
#include <k64/collision.h>

#define TS   16
#define MW   40
#define MH   15

static const char *const level[MH] = {
  "########################################",
  "#" ".........." ".........." ".........." "........" "#",
  "#" ".........." ".........." ".........." "........" "#",
  "#" ".........." ".........." ".........." "........" "#",
  "#" ".............." "----" ".........." "####" "......" "#",
  "#" ".........." ".........." ".........." "........" "#",
  "#" "........." "#" "................." "----" "......." "#",
  "#" "....." "----" "#" ".........................." "###",
  "#" "........." "#" "..........." "/##\\" "............." "#",
  "#" "........." "#" ".........." "/####\\" "......" "---" "..." "#",
  "#" "....." "##" ".." "#" "........." "/######\\" "..........." "#",
  "#" "....." "##" "..........." "/########\\" "...." "#" "....." "#",
  "#" "...." "###" ".........." "/##########\\" "..." "#" "...." "##",
  "#" "..." "####" ".........." "############" "...." "#" "...." "#",
  "########################################",
};

static u8 tiles[MW * MH];
static k64_tile2d_map_t map = { tiles, NULL, MW, MH, TS };

static void build_map(void) {
  for (int r = 0; r < MH; r++) {
    K64_ASSERT(__builtin_strlen(level[r]) == MW);
    for (int c = 0; c < MW; c++) {
      char ch = level[r][c];
      tiles[r * MW + c] = ch == '#' ? K64_TILE_SOLID : ch == '-' ? K64_TILE_ONEWAY : ch == '/' ? K64_TILE_SLOPE_R
                        : ch == '\\' ? K64_TILE_SLOPE_L : K64_TILE_EMPTY;
    }
  }
}

// ---- self-test on a small hand-made map ----------------------------------------------------------
static const u8 tmap[6 * 8] = {
  0, 0, 0, 0, 0, 0, 0, 1,
  0, 0, 0, 0, 0, 0, 0, 1,
  0, 0, 2, 2, 2, 2, 0, 1,
  0, 0, 0, 0, 0, 0, 0, 1,
  0, 0, 0, 0, 0, 3, 1, 1,
  1, 1, 1, 1, 1, 1, 1, 1,
};

#define NEAR(a, b) (k64_fabsf((a) - (b)) < 0.01f)
#define CHECK(c, what) do { if (!(c)) { k64_printf("[56] FAIL %s x %d y %d\n", what, (int)(x * 10), (int)(y * 10)); ok = false; } } while (0)

static bool self_test(void) {
  k64_tile2d_map_t m = { tmap, NULL, 8, 6, 16.f };
  k64_tile2d_result_t r;
  bool ok = true;
  float x = 24, y = 8;
  k64_tile2d_move(&m, &x, &y, 4, 4, 0, 200, false, 0, &r);      // fall onto the floor
  CHECK(r.ground && NEAR(y, 76.f), "land");
  x = 48; y = 76;
  k64_tile2d_move(&m, &x, &y, 4, 4, 0, -40, false, 0, &r);      // jump up through a one-way
  CHECK(!r.ceiling && NEAR(y, 36.f), "oneway up");
  y = 20;
  k64_tile2d_move(&m, &x, &y, 4, 4, 0, 20, false, 0, &r);       // land on it from above
  CHECK(r.ground && r.ground_kind == K64_TILE_ONEWAY && NEAR(y, 28.f), "oneway land");
  k64_tile2d_move(&m, &x, &y, 4, 4, 0, 10, true, 0, &r);        // drop through
  CHECK(!r.ground && NEAR(y, 38.f), "oneway drop");
  x = 100; y = 36;
  k64_tile2d_move(&m, &x, &y, 4, 4, 30, 0, false, 0, &r);       // wall
  CHECK(r.wall_r && NEAR(x, 108.f), "wall");
  x = 72; y = 76;
  k64_tile2d_move(&m, &x, &y, 4, 4, 12, 0, false, 8, &r);       // onto the slope foot
  CHECK(r.ground && NEAR(x, 84.f) && NEAR(y, 72.f), "slope foot");
  k64_tile2d_move(&m, &x, &y, 4, 4, 8, 0, false, 8, &r);        // up the slope
  CHECK(r.ground && NEAR(y, 64.f), "slope");
  k64_tile2d_move(&m, &x, &y, 4, 4, 8, 0, false, 8, &r);        // over the top onto the block
  CHECK(r.ground && NEAR(x, 100.f) && NEAR(y, 60.f), "slope top");
  k64_tile2d_move(&m, &x, &y, 4, 4, -16, 0, false, 8, &r);      // back down: snap keeps it on
  CHECK(r.ground && NEAR(x, 84.f) && NEAR(y, 72.f), "slope down");
  float t;
  s32 tx, ty;
  x = y = 0;
  CHECK(k64_tile2d_ray(&m, 8, 40, 120, 40, &t, &tx, &ty) && tx == 7 && ty == 2 && k64_fabsf(t - 104.f / 112.f) < 1e-4f,
        "ray");
  CHECK(!k64_tile2d_ray(&m, 8, 8, 100, 8, &t, &tx, &ty), "ray miss");
  return ok;
}

// ---- drawing ----------------------------------------------------------------------------------------
static void fill(int x0, int y0, int x1, int y1, u32 c) {
  if (x0 < 0) x0 = 0;
  if (x1 > 320) x1 = 320;
  if (x0 >= x1 || y0 >= y1) return;
  k64_rdp_set_fill_color(k64_rgba16((u8)(c >> 24), (u8)(c >> 16), (u8)(c >> 8), 255) * 0x10001u);
  k64_rdp_fill_rect(x0, y0, x1, y1);
}

static void draw_map(int sx) {
  for (int r = 0; r < MH; r++)
    for (int c = sx / TS; c <= (sx + 320) / TS && c < MW; c++) {
      u8 k = tiles[r * MW + c];
      int x = c * TS - sx, y = r * TS;
      if (k == K64_TILE_SOLID) {
        fill(x, y, x + TS, y + TS, 0x6A5A48FF);
        fill(x, y, x + TS, y + 2, 0x8C7A60FF);
      } else if (k == K64_TILE_ONEWAY) {
        fill(x, y, x + TS, y + 4, 0xC89040FF);
      } else if (k == K64_TILE_SLOPE_R || k == K64_TILE_SLOPE_L) {
        for (int i = 0; i < 4; i++) {      // stair of 4 px columns under the slope line
          float f = (i + 0.5f) / 4.f;
          int top = y + (int)(TS * (k == K64_TILE_SLOPE_R ? 1.f - f : f));
          fill(x + i * 4, top, x + i * 4 + 4, y + TS, 0x7A6A54FF);
        }
      }
    }
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  k64_printf("[56] self-test %s\n", self_test() ? "PASS" : "FAIL");
  build_map();

  const float dt = 1.f / 30, grav = 900.f, jump = 330.f, speed = 90.f, hw = 6.f, hh = 7.f;
  float x = 3 * TS, y = 12 * TS, vy = 0.f, dir = 1.f, stuck = 0.f;
  bool ground = false;
  u32 cpu_us = 0, jumps = 0, drops = 0;
  u32 rng = 12345;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_pad_t *pad = &k64_pads[0];
    u32 t0 = k64_count();
    bool manual = pad->x > 20 || pad->x < -20;
    float vx = manual ? (pad->x > 0 ? speed : -speed) : dir * speed;
    bool want_jump = (pad->pressed & K64_PAD_A) && pad->y > -40;
    bool drop = (pad->pressed & K64_PAD_A) && pad->y <= -40;
    if (!manual && ground) {               // autopilot: random drops through platforms
      rng = rng * 1664525u + 1013904223u;
      if ((rng >> 24) < 3) drop = true;
    }
    if (want_jump && ground) vy = -jump;
    vy += grav * dt;
    if (vy > 600.f) vy = 600.f;
    k64_tile2d_result_t res;
    float px = x;
    k64_tile2d_move(&map, &x, &y, hw, hh, vx * dt, vy * dt, drop, ground ? TS * 0.5f : 0.f, &res);
    if (drop && res.ground && res.ground_kind == K64_TILE_ONEWAY) drop = false;
    if (drop) drops++;
    ground = res.ground;
    if (res.ground && vy > 0.f) vy = 0.f;
    if (res.ceiling && vy < 0.f) vy = 0.f;
    if (!manual) {                         // autopilot: jump at walls, turn if still blocked
      bool wall = dir > 0 ? res.wall_r : res.wall_l;
      if (wall && ground) { vy = -jump; jumps++; }
      stuck = k64_fabsf(x - px) < 0.5f ? stuck + dt : 0.f;
      if (stuck > 0.6f) { dir = -dir; stuck = 0.f; }
    }
    u32 cpu = k64_count() - t0;
    cpu_us = K64_US(cpu);

    int sx = (int)k64_clampf(x - 160.f, 0.f, (float)(MW * TS - 320));
    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, NULL);
    k64_rdp_clear(k64_rgba16(70, 110, 160, 255) * 0x10001u, false);
    draw_map(sx);
    int px0 = (int)(x - hw) - sx, py0 = (int)(y - hh);
    fill(px0, py0, px0 + (int)(2 * hw), py0 + (int)(2 * hh), ground ? 0xF0D040FF : 0xF08040FF);
    k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  56 tile2d");
    k64_text_printf(8, 220, 0xFFE040FF, "move %3u us  %s  jumps %u drops %u", cpu_us, ground ? "ground" : "air   ",
                    jumps, drops);
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    k64_display_show(fb);
    if ((frame & 63) == 63)
      k64_printf("[56] frame %u x %d y %d move %u us jumps %u drops %u\n", frame, (int)x, (int)y, cpu_us, jumps, drops);
  }
}
