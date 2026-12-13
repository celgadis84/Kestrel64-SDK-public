// Demo 108 — big sprites. A four layer parallax (raster layers), then about 30 large shaded
// animated sprites (hero 64 x 78, golem 112 x 124, slimes, beetles, coins), every frame with its own
// CI8 texels, drawn by the RSP from one 32-byte record each (k64/bsprite.h). Autopilot: the camera
// scrolls and the characters walk. First a pixel check (one sprite against its texel and palette),
// then 240 timed frames: prints PASS plus the CPU and RSP+RDP microseconds per frame.
#include <k64/k64.h>
#include <k64/bsprite.h>
#include <k64/timer.h>

#define W 320
#define H 240
#define GROUND 206

extern u8 hero[], golem[], mobs[];
extern u8 l_clouds[], l_mount[], l_hills[], l_bush[];

// frame ids (order of the manifests, art/gen.py)
#define HERO_IDLE 0   // 6
#define HERO_RUN 6    // 8
#define HERO_JUMP 14  // 3
#define HERO_HURT 17  // 2
#define GOLEM_WALK 0  // 8
#define SLIME 0       // 6
#define BUG 6         // 4
#define COIN 10       // 8

static k64_bspr_sheet_t sh_hero, sh_golem, sh_mobs;
static k64_tex_t tex[4];
static k64_raster_src_t lay[4];
static k64_raster_line_t ln[H];
static k64_raster_t rs;
static k64_k2d_blit_t recs[256] K64_ALIGN(16);
static u64 rlist[8192] K64_ALIGN(16);

static const u32 SKY[] = { 0x2a4a9cff, 0x4a78d0ff, 0x7aa8e8ff, 0xb4d0f0ff, 0xf0d8c0ff };

// {layer, top y on screen, height, parallax (1/256 of the camera)}
static const int LAYER[4][4] = { {0, 6, 88, 20}, {1, 40, 150, 48}, {2, 100, 120, 100}, {3, 144, 96, 190} };

static void draw_layer(int i, int cam) {
  const int *l = LAYER[i];
  int y1 = l[1] + l[2];
  if (y1 > H) y1 = H;
  for (int y = l[1]; y < y1; y++) { ln[y - l[1]].sx = (s16)((cam * l[3]) >> 8); ln[y - l[1]].sy = (s16)(y - l[1]); ln[y - l[1]].pal = 0; ln[y - l[1]].skip = 0; }
  k64_raster_layer(&rs, &lay[l[0]], ln, l[1], y1, 255);
}

static u32 sprites;

static void spr(const k64_bspr_sheet_t *s, u32 f, int x, int feet, u32 pal, u32 flip) {
  sprites += k64_bspr_draw(&rs, s, f, x, feet - s->fr[f].ch, pal, flip);
}

static void scene(u32 t) {
  int cam = (int)t * 3;
  k64_raster_gradient(&rs, 0, H, SKY, 5);
  for (int i = 0; i < 3; i++) draw_layer(i, cam + (int)t);   // clouds also drift on their own
  // back row: golems (two palettes) on the hill line
  for (int i = 0; i < 4; i++) {
    int x = ((i * 190 - cam * 5 / 4) % 760 + 760) % 760 - 120;
    spr(&sh_golem, GOLEM_WALK + (t / 5 + i * 3) % 8, x, 176, i & 1, K64_BSPR_FLIP_H);
  }
  draw_layer(3, cam + (int)t);
  // front row: heroes (base + 2 swaps), mobs and coins
  for (int i = 0; i < 6; i++) {
    int x = ((i * 100 - cam * 3 / 2 + (int)t * 2) % 640 + 640) % 640 - 70;
    u32 run = (t / 4 + i) % 8;
    u32 f = (i == 4) ? HERO_JUMP + (t / 12) % 3 : (i == 5) ? HERO_HURT + (t / 10) % 2 : HERO_RUN + run;
    int dy = (i == 4) ? -(int)(30 - ((t % 36) - 18) * ((t % 36) - 18) / 11) : 0;
    spr(&sh_hero, f, x, GROUND + dy, i % 3, i & 1 ? 0 : K64_BSPR_FLIP_H);
  }
  for (int i = 0; i < 6; i++) {
    int x = ((i * 130 - cam * 2) % 780 + 780) % 780 - 80;
    spr(&sh_mobs, SLIME + (t / 6 + i) % 6, x, GROUND + 6, 0, 0);
  }
  for (int i = 0; i < 4; i++) {
    int x = ((i * 190 + 60 - cam * 2 + (int)t * 2) % 780 + 780) % 780 - 80;
    spr(&sh_mobs, BUG + (t / 3 + i) % 4, x, 120 + (int)((i * 9 + t) % 24) - 12, 0, 0);
  }
  for (int i = 0; i < 10; i++) {
    int x = ((i * 70 + 30 - cam * 3 / 2 + (int)t * 2) % 700 + 700) % 700 - 20;
    spr(&sh_mobs, COIN + (t / 3 + i) % 8, x, 150 - (int)((i * 5) % 4) * 14, 0, 0);
  }
}

static void begin(const k64_surface_t *fb) {
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, NULL);
  k64_raster_begin(&rs);
}

static void src(k64_raster_src_t *s, k64_tex_t *t, const void *blob) {
  k64_tex_from_blob(t, blob);
  if (!k64_raster_src_tex(s, t)) k64_panic("108: layer not CI8 / aligned");
}

// One golem frame on a gradient: a texel from the middle of its box must reach the framebuffer
// through the sprite's palette (RGBA5551).
static u32 pixel_check(void) {
  const k64_surface_t *fb = k64_display_acquire();
  begin(fb);
  k64_raster_gradient(&rs, 0, H, SKY, 5);
  const u32 f = 3, X = 100, Y = 60;
  k64_bspr_draw(&rs, &sh_golem, f, X, Y, 0, 0);
  k64_raster_flush(&rs);
  k64_rdp_wait_idle();
  k64_dcache_invalidate(fb->pixels, W * H * 2);
  const k64_bspr_frame_t *fr = &sh_golem.fr[f];
  const u8 *tx = K64_KSEG0(fr->tex);
  u32 checked = 0, bad = 0;
  for (u32 row = 0; row < fr->h; row += 3)
    for (u32 col = 0; col < fr->w; col += 3) {
      u8 ix = tx[row * fr->pitch + col];
      if (!ix) continue;
      u16 want = sh_golem.pal[ix];
      int px = (int)X + fr->ox + (int)col, py = (int)Y + fr->oy + (int)row;
      if (px < 0 || px >= W || py < 0 || py >= H) continue;
      checked++;
      if (((const u16 *)fb->pixels)[py * W + px] != want) bad++;
    }
  k64_display_show(fb);
  k64_printf("[108] pixel check: %u texels, %u wrong\n", checked, bad);
  return checked < 200 ? 1000 : bad;
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  if (!k64_bspr_sheet_init(&sh_hero, hero) || !k64_bspr_sheet_init(&sh_golem, golem) ||
      !k64_bspr_sheet_init(&sh_mobs, mobs))
    k64_panic("108: bad .k64bs");
  src(&lay[0], &tex[0], l_clouds);
  src(&lay[1], &tex[1], l_mount);
  src(&lay[2], &tex[2], l_hills);
  src(&lay[3], &tex[3], l_bush);
  k64_raster_init(&rs, recs, 256, rlist, 8192, 0, 0, W, H);
  k64_printf("[108] hero %u frames x %u pal, golem %u, mobs %u\n", sh_hero.nframes, sh_hero.npal,
             sh_golem.nframes, sh_mobs.nframes);

  u32 bad = pixel_check();

  u64 t_cpu = 0, t_flush = 0, t_rdp = 0;
  const u32 N = 240;
  for (u32 t = 0; t < N + 60; t++) {
    const k64_surface_t *fb = k64_display_acquire();
    u64 t0 = k64_time_us();
    sprites = 0;
    begin(fb);
    scene(t);
    u64 t1 = k64_time_us();
    k64_raster_flush(&rs);
    u64 t2 = k64_time_us();
    k64_rdp_wait_idle();
    u64 t3 = k64_time_us();
    k64_display_show(fb);
    if (t >= 60) { t_cpu += t1 - t0; t_flush += t2 - t1; t_rdp += t3 - t2; }
    if (rs.over) bad++;
  }
  k64_printf("[108] %u sprites/frame, %u flushes: cpu %u us, flush %u us, rdp wait %u us per frame\n",
             sprites, rs.flushes, (u32)(t_cpu / N), (u32)(t_flush / N), (u32)(t_rdp / N));
  k64_printf("[108] %s\n", bad ? "FAIL" : "PASS");

  for (u32 t = N + 60;; t++) {              // keep animating (screenshots)
    const k64_surface_t *fb = k64_display_acquire();
    begin(fb);
    scene(t);
    k64_raster_flush(&rs);
    k64_rdp_wait_idle();
    k64_display_show(fb);
  }
}
