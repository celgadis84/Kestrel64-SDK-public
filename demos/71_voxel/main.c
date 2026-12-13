// Demo 71 — voxel terrain (Comanche style) with k64/voxel.h: the CPU ray-casts a height map
// into a small RGBA5551 canvas, the RDP scales it up to the screen (bilinear blit).
//
// Map: 256x256, wrapping, one u16 per cell (height << 8 | colour index), procedural (value
// noise here; k64_voxel_pack bakes the slope shading into the index, k64_voxel_ramp /
// k64_voxel_fog make the 16 pre-fogged palettes). k64_voxel_render: depth outer, columns
// inner, a y-buffer per column, front to back, integer inner loop.
//
// Self-test at start: a fixed view rendered twice must hash the same, show both sky and
// terrain, and the y-buffer must only grow upwards. A switches 160x120 / 320x240; the stick
// steers, Z climbs. Logs go to the console.
#include <k64/k64.h>

#define MAP 256
#define FOG 16
#define FAR 400.f

static u16 *map;                        // height << 8 | colour index
static u16 *pal;                        // FOG x 256 RGBA5551, fog level f at f * 256
static u16 *canvas;
static s16 ybuf[320];
static k64_voxel_t vox;
static u16 sky[240];

typedef k64_voxel_cam_t cam_t;

static u32 seed = 0x2545F491u;
static u32 rnd(void) {
  seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
  return seed;
}

static u16 rgba16(u32 r, u32 g, u32 b) { return (u16)(((r >> 3) << 11) | ((g >> 3) << 6) | ((b >> 3) << 1) | 1); }

// Height ramp (0..63) keypoints: water, sand, grass, rock, snow.
static const k64_voxel_key_t ramp_keys[] = {
  { 0, 18, 40, 100 }, { 15, 40, 100, 165 }, { 16, 196, 182, 130 }, { 20, 150, 160, 80 },
  { 24, 70, 135, 52 }, { 38, 40, 92, 36 }, { 46, 112, 100, 88 }, { 56, 140, 132, 124 },
  { 58, 236, 236, 242 }, { 63, 255, 255, 255 },
};

static void build_palette(void) {
  static u32 base[256];
  k64_voxel_ramp(base, ramp_keys, K64_ARRAY_LEN(ramp_keys));
  k64_voxel_fog(pal, base, FOG, 0x96B4D7FF);             // fog = sky at the horizon
  for (u32 y = 0; y < 240; y++)
    sky[y] = rgba16(60 + y * 90 / 240, 100 + y * 80 / 240, 190 + y * 25 / 240);
}

static float smooth(float t) { return t * t * (3.f - 2.f * t); }

// Value noise octaves summed into map (fixed point x64), lattice and raw heights borrowed from
// the canvas (no free in the zones), then height + shaded colour index packed into map.
static void build_map(void) {
  u8 *lat = (u8 *)canvas;
  for (u32 i = 0; i < MAP * MAP; i++) { map[i] = 0; lat[i] = (u8)(rnd() >> 24); }
  float amp = 1.f, sum = 0.f;
  for (u32 cell = 64; cell >= 4; cell >>= 1, amp *= 0.5f) {
    u32 n = MAP / cell;
    const u8 *l = lat + cell * 7;                       // a different lattice per octave
    for (u32 y = 0; y < MAP; y++) {
      u32 gy = y / cell, gy1 = (gy + 1) % n;
      float fy = smooth((float)(y % cell) / cell);
      for (u32 x = 0; x < MAP; x++) {
        u32 gx = x / cell, gx1 = (gx + 1) % n;
        float fx = smooth((float)(x % cell) / cell);
        float a = l[gy * n + gx], b = l[gy * n + gx1], c = l[gy1 * n + gx], d = l[gy1 * n + gx1];
        float top = a + (b - a) * fx, bot = c + (d - c) * fx;
        map[y * MAP + x] += (u16)(amp * (top + (bot - top) * fy) * 64.f);
      }
    }
    sum += amp;
  }
  u16 *raw = canvas;                                    // 0..255, valleys flattened
  for (u32 i = 0; i < MAP * MAP; i++) {
    float v = (float)map[i] / (sum * 255.f * 64.f);
    v = v * v * 1.6f;
    raw[i] = (u16)((v > 1.f ? 1.f : v) * 255.f);
  }
  k64_voxel_pack(map, raw, 8, 50);
}

static u32 height_at(float x, float y) { return k64_voxel_height(&vox, x, y); }
static u32 render(const cam_t *c, u32 w, u32 h) { return k64_voxel_render(&vox, c, canvas, w, h); }

static u32 fnv(const u16 *p, u32 n) {
  u32 hsh = 2166136261u;
  for (u32 i = 0; i < n; i++) hsh = (hsh ^ p[i]) * 16777619u;
  return hsh;
}

static u32 fails, checks;
static void expect(bool ok, const char *what, u32 a, u32 b) {
  checks++;
  if (!ok) fails++;
  k64_printf("[71] %s %s (%u %u)\n", ok ? "ok  " : "FAIL", what, a, b);
}

static void self_test(void) {
  cam_t c = { 40.f, 200.f, 0.f, 0.6f, 40.f };
  c.h = (float)height_at(c.x, c.y) + 70.f;
  u32 t0 = k64_count();
  u32 n = render(&c, 160, 120);
  u32 us = K64_US(k64_count() - t0);
  u32 h1 = fnv(canvas, 160 * 120);
  render(&c, 160, 120);
  u32 h2 = fnv(canvas, 160 * 120);
  expect(h1 == h2, "same view renders the same", h1, h2);
  u32 skyn = 0, minyb = 120, maxyb = 0;
  for (u32 i = 0; i < 160; i++) {
    skyn += (u32)ybuf[i];
    if ((u32)ybuf[i] < minyb) minyb = (u32)ybuf[i];
    if ((u32)ybuf[i] > maxyb) maxyb = (u32)ybuf[i];
  }
  expect(skyn > 160 * 120 / 20 && skyn < 160 * 120 * 3 / 4, "sky and terrain both on screen", skyn, 160 * 120);
  expect(maxyb < 120, "every column hits terrain", minyb, maxyb);
  bool sky_ok = true;
  for (u32 i = 0; i < 160 && sky_ok; i++)
    for (u32 y = 0; y < (u32)ybuf[i]; y++)
      if (canvas[y * 160 + i] != sky[y * 2]) { sky_ok = false; break; }
  expect(sky_ok, "sky only above the y-buffer", 0, 0);
  k64_printf("[71] 160x120: %u samples, %u us, picture %08x\n", n, us, h1);
  k64_printf("[71] self-test %s (%u failures / %u checks)\n", fails ? "FAIL" : "PASS", fails, checks);
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  map = k64_mem_alloc(K64_ZONE_HEAP, MAP * MAP * 2, 16);
  pal = k64_mem_alloc(K64_ZONE_HEAP, FOG * 256 * 2, 16);
  canvas = k64_mem_alloc(K64_ZONE_HEAP, 320 * 240 * 2, 16);
  K64_ASSERT(map && pal && canvas);
  vox = (k64_voxel_t){ map, 8, pal, FOG, FAR, sky, 240, ybuf };
  u32 t0 = k64_count();
  build_palette();
  build_map();
  k64_printf("[71] map 256x256 built in %u us\n", K64_US(k64_count() - t0));
  self_test();

  cam_t c = { 40.f, 200.f, 0.f, 0.6f, 40.f };
  u32 w = 160, h = 120, ray_us = 0, samples = 0, rdp_clk = 0;
  float climb = 110.f;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_pad_t *pad = &k64_pads[0];
    c.ang += -pad->x * 0.0006f + 0.004f;
    c.x -= k64_sinf(c.ang) * 1.2f;
    c.y -= k64_cosf(c.ang) * 1.2f;
    if (pad->held & K64_PAD_Z) climb += 1.f;
    else if (climb > 90.f) climb -= 0.25f;
    float ground = (float)height_at(c.x, c.y);
    float want = ground + climb;
    c.h += (want - c.h) * 0.08f;
    if (c.h < ground + 10.f) c.h = ground + 10.f;
    c.horizon = (float)h * (0.33f + pad->y * 0.002f);
    if (pad->pressed & K64_PAD_A) {
      w = w == 160 ? 320 : 160;
      h = h == 120 ? 240 : 120;
    }

    u32 t1 = k64_count();
    samples = render(&c, w, h);
    k64_dcache_writeback(canvas, w * h * 2);
    ray_us = K64_US(k64_count() - t1);

    const k64_surface_t *fb = k64_display_acquire();
    u32 c0 = k64_rdp_clock();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, NULL);
    k64_voxel_blit(canvas, w, h, 320, 240);
    k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  71 voxel terrain");
    k64_text_printf(8, 20, fails ? 0xFF4040FF : 0x40FF40FF, "self-test %s", fails ? "FAIL" : "PASS");
    k64_text_printf(8, 208, 0xFFE040FF, "%ux%u  %u samples", w, h, samples);
    k64_text_printf(8, 220, 0xFFE040FF, "cpu %6u us  rdp %6u clk  A: res", ray_us, rdp_clk);
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    rdp_clk = (k64_rdp_clock() - c0) & 0xFFFFFF;
    k64_display_show(fb);
    if ((frame & 63) == 63)
      k64_printf("[71] frame %u %ux%u cpu %u us samples %u rdp %u clk\n", frame, w, h, ray_us, samples, rdp_clk);
  }
}
