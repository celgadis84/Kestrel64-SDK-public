// Demo 84 — raycaster (k64/raycast.h): a grid map drawn as screen columns. The CPU casts one
// ray per column and writes 16-byte records; the krc microcode writes the RDP commands. Walls,
// distance shading, floor / ceiling gradients, billboards clipped by the walls' depth.
// Doors (4) slide open and shut in a loop, with dark-stone jambs beside them.
// Stick: turn / walk; C buttons: strafe; A: half-resolution columns (2 pixels per ray).
// With no input it walks a loop on its own.
#include <k64/k64.h>
#include <k64/raycast.h>

#define W 320
#define H 240

extern u8 t_atlas[];

#define MW 16
#define MH 16
// 1 bricks, 2 carved panel, 3 dark stone, 4 door
static const char *rows[MH] = {
  "3333333333333333",
  "3..............3",
  "3..111.....222.3",
  "3..1.........2.3",
  "3..1..4..3...2.3",
  "3.........3....3",
  "3..2......3....3",
  "3..2...........3",
  "3..2..1111..1..3",
  "3.....1..1..1..3",
  "3.....1..1.....3",
  "3..33........223",
  "3..3...........3",
  "3..3....444....3",
  "3..............3",
  "3333333333333333",
};
static u8 cells[MW * MH];
static u8 door_open[MW * MH];

static k64_tex_t atlas_tex;
static k64_rc_map_t map = { cells, MW, MH, door_open, NULL, 3 };   // jambs: dark stone
static k64_rc_art_t art;
static k64_rc_t rc;
static k64_rc_col_t recs[1024] K64_ALIGN(16);
static u64 rlist[8192] K64_ALIGN(16);
static float depth[W];

#define NSPR 6
static const k64_rc_sprite_t spr0[NSPR] = {
  { 5.5f, 5.5f, 1.0f, 0.f, 4 * 64, 64 }, { 11.5f, 9.5f, 1.0f, 0.f, 4 * 64, 64 },
  { 7.5f, 11.5f, 0.6f, 0.f, 5 * 64, 64 }, { 13.5f, 13.5f, 0.6f, 0.f, 5 * 64, 64 },
  { 2.5f, 13.5f, 1.0f, 0.f, 4 * 64, 64 }, { 8.0f, 2.5f, 0.6f, 0.f, 5 * 64, 64 },
};
static k64_rc_sprite_t spr[NSPR];

static bool free_at(float x, float y) {
  const float r = 0.2f;
  return k64_rc_free(&map, (int)(x - r), (int)(y - r)) && k64_rc_free(&map, (int)(x + r), (int)(y - r)) &&
         k64_rc_free(&map, (int)(x - r), (int)(y + r)) && k64_rc_free(&map, (int)(x + r), (int)(y + r));
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  for (int y = 0; y < MH; y++)
    for (int x = 0; x < MW; x++) {
      char c = rows[y][x];
      cells[y * MW + x] = c == '.' ? 0 : c == '4' ? (u8)(K64_RC_DOOR | (y == 4 ? K64_RC_DOOR_X : 0) | 4) : (u8)(c - '0');
    }
  k64_tex_from_blob(&atlas_tex, t_atlas);
  art = (k64_rc_art_t){ atlas_tex.pixels, atlas_tex.tlut, 64 };
  k64_rc_init(&rc, &map, &art, recs, 1024, rlist, 8192, depth, 0, 0, W, H);
  k64_rc_colors(&rc, 0x3A2E26FF, 0x140E0AFF, 0x6E5A3CFF, 0xB09060FF, 10.f);

  k64_rc_cam_t cam = { 9.5f, 10.8f, 1.5708f, 0.5f, 0.66f };   // facing the doors
  u32 last = k64_count(), frame = 0, idle = 0;
  for (;; frame++) {
    k64_pad_poll_start();
    u32 now = k64_count();
    u32 frame_us = K64_US(now - last);
    last = now;
    float dt = (float)frame_us * 1e-6f;
    if (dt > 0.05f) dt = 0.05f;

    const k64_pad_t *p = &k64_pads[0];
    float turn = (float)p->x / 80.f, walk = (float)p->y / 80.f, strafe = 0.f;
    if (p->held & K64_PAD_CLEFT) strafe -= 1.f;
    if (p->held & K64_PAD_CRIGHT) strafe += 1.f;
    if (p->pressed & K64_PAD_A) rc.colw = rc.colw == 1 ? 2 : 1;
    if (turn != 0.f || walk != 0.f || strafe != 0.f) idle = 0;
    else if (++idle > 60) {                                  // demo walk: wanders, turns away from walls
      float ahead = k64_rc_trace(&map, cam.x, cam.y, cam.angle, 3.f);
      turn = ahead < 1.2f ? 1.f : 0.15f * k64_sinf((float)frame * 0.01f);
      walk = ahead < 1.2f ? 0.f : 0.8f;
    }
    cam.angle += turn * 2.2f * dt;
    float s, c;
    k64_sincosf(cam.angle, &s, &c);
    float nx = cam.x + (c * walk - s * strafe) * 2.5f * dt;
    float ny = cam.y + (s * walk + c * strafe) * 2.5f * dt;
    if (free_at(nx, cam.y)) cam.x = nx;
    if (free_at(cam.x, ny)) cam.y = ny;
    cam.z = 0.5f + 0.02f * k64_sinf((float)frame * 0.25f) * (walk != 0.f ? 1.f : 0.f);
    float ph = k64_sinf((float)frame * 0.02f);                  // doors: shut, slide open, shut
    u8 o = ph < 0.f ? 0 : (u8)(ph * 255.f);
    for (int i = 0; i < MW * MH; i++)
      if (cells[i] & K64_RC_DOOR) door_open[i] = o;

    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, NULL);
    u32 t0 = k64_count();
    k64_rc_begin(&rc, &cam);
    u32 t1 = k64_count();
    for (int i = 0; i < NSPR; i++) spr[i] = spr0[i];
    k64_rc_sprites(&rc, spr, NSPR);
    u32 nrec = rc.n;
    bool ok = k64_rc_end(&rc);
    u32 t2 = k64_count();
    k64_text_printf(8, 8, 0xFFFFFFFF, "%u us  %u cols x%u", (unsigned)frame_us, (unsigned)nrec, rc.colw);
    if ((frame & 127) == 100)
      k64_printf("[84] frame %u us, cast %u us, sprites+rsp %u us: %u records %u list words%s\n",
                 (unsigned)frame_us, (unsigned)K64_US(t1 - t0), (unsigned)K64_US(t2 - t1), (unsigned)nrec,
                 (unsigned)(rc.lp - rc.list), ok ? "" : " OVER");
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    k64_display_show(fb);
  }
}
