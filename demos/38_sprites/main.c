// Demo 38 — 2D sprites with transform (k64/sprite.h): X/Y flip, scale, rotation around a pivot,
// spritesheet frames, tint / alpha / additive modes, textures bigger than TMEM (drawn in chunks).
// All art is procedural. Self-test: a fixed scene is drawn first and pixels at known positions
// are compared (flips, scale, 90 and 45 degree rotation, chunked big texture, sub-rectangle,
// blend / tint / additive); then the demo animates the same sprites forever.
#include <k64/k64.h>

#define W 320
#define H 240
#define BG_R 32
#define BG_G 48
#define BG_B 64

// ---- procedural textures ----------------------------------------------------------------
typedef u16 (*texfn_t)(u32 x, u32 y);

static k64_tex_t make_tex(u32 w, u32 h, texfn_t fn) {
  u32 line = w * 2;
  u16 *px = k64_mem_alloc(K64_ZONE_TEX, line * h, 64);
  for (u32 y = 0; y < h; y++)
    for (u32 x = 0; x < w; x++) px[y * w + x] = fn(x, y);
  k64_dcache_writeback(px, line * h);
  return (k64_tex_t){ .width = (u16)w, .height = (u16)h, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_16,
                      .line_bytes = (u16)line, .tmem_line = (u16)(line / 8), .pixels = px };
}

// 32x32: top-left red, top-right green, bottom-left blue, bottom-right yellow; texel (0,0) is
// transparent so that flips and off-by-one errors show at the corners.
static u16 q_fn(u32 x, u32 y) {
  if (x == 0 && y == 0) return k64_rgba16(0, 0, 0, 0);
  if (y < 16) return x < 16 ? k64_rgba16(255, 0, 0, 255) : k64_rgba16(0, 255, 0, 255);
  return x < 16 ? k64_rgba16(0, 0, 255, 255) : k64_rgba16(255, 255, 0, 255);
}
// 64x32 sheet: frame 0 = the quadrant sprite, frame 1 = magenta / cyan / white / grey.
static u16 sheet_fn(u32 x, u32 y) {
  if (x < 32) return q_fn(x, y);
  if (y < 16) return x < 48 ? k64_rgba16(255, 0, 255, 255) : k64_rgba16(0, 255, 255, 255);
  return x < 48 ? k64_rgba16(255, 255, 255, 255) : k64_rgba16(128, 128, 128, 255);
}
// 192x160 (61 KB, far over TMEM): 12 x 10 cells of 16 texels, each with its own colour.
static void cell_rgb(u32 cx, u32 cy, u8 *r, u8 *g, u8 *b) {
  *r = (u8)(cx * 20); *g = (u8)(cy * 24); *b = ((cx + cy) & 1) ? 220 : 40;
}
static u16 big_fn(u32 x, u32 y) {
  u8 r, g, b;
  cell_rgb(x / 16, y / 16, &r, &g, &b);
  return k64_rgba16(r, g, b, 255);
}

static k64_tex_t tq, tsheet, tbig;

// ---- self-test --------------------------------------------------------------------------
static u32 fails, checks;
static const k64_surface_t *cur;

static void expect(int x, int y, int r, int g, int b, int tol, const char *what) {
  const u16 *p = cur->pixels;
  u16 v = p[y * cur->width + x];
  int pr = ((v >> 11) & 31) * 8, pg = ((v >> 6) & 31) * 8, pb = ((v >> 1) & 31) * 8;
  checks++;
  if (pr - r > tol || r - pr > tol || pg - g > tol || g - pg > tol || pb - b > tol || b - pb > tol) {
    fails++;
    k64_printf("[38_sprites] FAIL %s @%d,%d got %d,%d,%d want %d,%d,%d\n", what, x, y, pr, pg, pb, r, g, b);
  }
}
#define BG(x, y, w)   expect(x, y, BG_R, BG_G, BG_B, 10, w)
#define RED(x, y, w)  expect(x, y, 255, 0, 0, 10, w)
#define GRN(x, y, w)  expect(x, y, 0, 255, 0, 10, w)
#define BLU(x, y, w)  expect(x, y, 0, 0, 255, 10, w)
#define YEL(x, y, w)  expect(x, y, 255, 255, 0, 10, w)

// Draws the fixed scene (also the first frame of the animation).
static void draw_static(void) {
  k64_blit_t b;
  k64_2d_mode_copy();
  b = k64_blit_init(10, 10);                       k64_2d_blit(&tq, &b);   // copy mode
  b = k64_blit_init(60, 10); b.flags = K64_BLIT_FLIPX; k64_2d_blit(&tq, &b);   // falls back to 1-cycle
  b = k64_blit_init(110, 10); b.flags = K64_BLIT_FLIPY; k64_2d_blit(&tq, &b);  // copy mode, dtdy < 0
  b = k64_blit_init(160, 10); b.flags = K64_BLIT_FLIPX | K64_BLIT_FLIPY; k64_2d_blit(&tq, &b);
  b = k64_blit_init(210, 10); b.sx = b.sy = 2.f;   k64_2d_blit(&tq, &b);
  b = k64_blit_init(10, 60);  b.sx = b.sy = 0.5f;  k64_2d_blit(&tq, &b);
  // rotation about the middle of the sprite
  b = k64_blit_init(100, 110); k64_blit_center(&b, &tq); b.angle = K64_PI / 2; k64_2d_blit(&tq, &b);
  b = k64_blit_init(160, 110); k64_blit_center(&b, &tq); b.angle = K64_PI / 4; k64_2d_blit(&tq, &b);
  b = k64_blit_init(230, 110); k64_blit_center(&b, &tq); b.angle = K64_PI / 2; b.flags = K64_BLIT_FLIPX;
  k64_2d_blit(&tq, &b);
  // spritesheet frames
  b = k64_blit_init(10, 150); k64_blit_frame(&b, &tsheet, 32, 32, 1); k64_2d_blit(&tsheet, &b);
  b = k64_blit_init(50, 150); k64_blit_frame(&b, &tsheet, 32, 32, 0); k64_2d_blit(&tsheet, &b);
  // texture bigger than TMEM: chunked, scaled 1/2; a sub-rectangle of it; rotated 90 degrees at 1/4
  b = k64_blit_init(120, 150); b.sx = b.sy = 0.5f; k64_2d_blit(&tbig, &b);
  b = k64_blit_init(230, 150); b.sx = b.sy = 0.5f; b.rx = 40; b.ry = 20; b.rw = 100; b.rh = 90; k64_2d_blit(&tbig, &b);
  b = k64_blit_init(292, 120); b.sx = b.sy = 0.25f; k64_blit_center(&b, &tbig); b.angle = K64_PI / 2;
  k64_2d_blit(&tbig, &b);
  // modes
  k64_2d_mode_blend(128);     b = k64_blit_init(10, 190);  k64_2d_blit(&tq, &b);
  k64_2d_mode_tint(0xFF8000FFu); b = k64_blit_init(50, 190); k64_2d_blit(&tq, &b);
  k64_2d_mode_additive(96);   b = k64_blit_init(90, 190);  k64_2d_blit(&tq, &b);
  k64_2d_mode_copy();
}

static void check_cell(int cx, int cy, int px, int py, const char *what) {
  u8 r, g, b;
  cell_rgb((u32)cx, (u32)cy, &r, &g, &b);
  expect(px, py, r, g, b, 10, what);
}

static void check_static(void) {
  // plain, copy mode
  BG(10, 10, "plain corner"); RED(11, 10, "plain r"); YEL(41, 41, "plain last px");
  BG(42, 41, "plain right edge"); BG(41, 42, "plain bottom edge");
  GRN(41, 10, "plain g"); BLU(11, 41, "plain b");
  // flip X
  GRN(60, 10, "flipx first"); BG(91, 10, "flipx corner"); RED(90, 10, "flipx r"); YEL(60, 41, "flipx y");
  // flip Y
  BLU(110, 10, "flipy first"); BG(110, 41, "flipy corner x"); RED(111, 41, "flipy r");
  // both
  YEL(160, 10, "flipxy first"); BG(191, 41, "flipxy corner"); RED(190, 41, "flipxy r");
  // scale 2
  BG(210, 10, "x2 corner"); RED(212, 10, "x2 r"); GRN(242, 10, "x2 g"); RED(241, 10, "x2 r edge");
  YEL(273, 73, "x2 last"); BG(274, 73, "x2 right edge"); BG(273, 74, "x2 bottom edge");
  // scale 0.5
  RED(14, 64, "half r"); GRN(22, 64, "half g"); BLU(14, 72, "half b"); YEL(22, 72, "half y"); BG(26, 60, "half edge");
  // rotation 90 clockwise: TL -> TR, TR -> BR, BR -> BL, BL -> TL
  RED(108, 102, "rot90 r at TR"); GRN(108, 118, "rot90 g at BR"); YEL(92, 118, "rot90 y at BL");
  BLU(92, 102, "rot90 b at TL");
  // rotation 45: quadrant centres point up / right / down / left
  RED(160, 99, "rot45 r up"); GRN(171, 110, "rot45 g right"); YEL(160, 121, "rot45 y down");
  BLU(149, 110, "rot45 b left");
  // flipx then rotate 90: after the flip TL=G TR=R BL=Y BR=B, then TL->TR ...
  GRN(238, 102, "flipx+rot90 g at TR"); RED(238, 118, "flipx+rot90 r at BR");
  // sheet frames
  expect(18, 158, 255, 0, 255, 10, "sheet1 tl"); expect(34, 158, 0, 255, 255, 10, "sheet1 tr");
  expect(18, 174, 255, 255, 255, 10, "sheet1 bl"); expect(34, 174, 128, 128, 128, 10, "sheet1 br");
  BG(42, 150, "sheet edge"); BG(50, 150, "sheet0 corner"); RED(51, 150, "sheet0 r");
  // chunked big texture at 1/2: cells across the 64 x 32 texel chunk grid
  static const int cells[][2] = { {0, 0}, {5, 3}, {11, 9}, {7, 6}, {3, 2}, {4, 1}, {9, 8} };
  for (u32 i = 0; i < sizeof cells / sizeof cells[0]; i++)
    check_cell(cells[i][0], cells[i][1], 120 + (cells[i][0] * 16 + 8) / 2, 150 + (cells[i][1] * 16 + 8) / 2, "big cell");
  BG(216, 150, "big right edge"); BG(120, 230, "big bottom edge");
  // sub-rectangle (40,20) 100 x 90 at 1/2
  check_cell(4, 2, 230 + (72 - 40) / 2, 150 + (40 - 20) / 2, "sub cell 4,2");
  check_cell(7, 5, 230 + (120 - 40) / 2, 150 + (88 - 20) / 2, "sub cell 7,5");
  BG(281, 150, "sub right edge"); BG(230, 195, "sub bottom edge");
  // big texture rotated 90 clockwise at 1/4 around its middle (292, 120)
  check_cell(2, 1, 306, 106, "bigrot cell 2,1"); check_cell(9, 7, 282, 134, "bigrot cell 9,7");
  check_cell(5, 4, 294, 118, "bigrot cell 5,4");
  // blend 128 of red over the background: ~(144, 24, 32)
  expect(18, 198, 144, 24, 32, 24, "blend r"); expect(34, 198, 16, 152, 32, 24, "blend g");
  BG(9, 198, "blend edge");
  // tint (255,128,0) on the yellow quadrant
  expect(74, 214, 255, 128, 0, 16, "tint y"); expect(58, 198, 255, 0, 0, 16, "tint r");
  // additive 96 (the sum must stay under 255: the blender wraps): background + 96/255 texel
  expect(98, 198, 128, BG_G, BG_B, 16, "add r"); expect(114, 198, BG_R, 144, BG_B, 16, "add g");
  expect(114, 214, 128, 144, BG_B, 16, "add y");
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  tq = make_tex(32, 32, q_fn);
  tsheet = make_tex(64, 32, sheet_fn);
  tbig = make_tex(192, 160, big_fn);

  const k64_surface_t *fb = k64_display_acquire();
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, 0);
  k64_rdp_clear(k64_rgba16(BG_R, BG_G, BG_B, 1) * 0x10001u, false);
  draw_static();
  k64_rdp_wait_idle();
  k64_dcache_invalidate(fb->pixels, fb->stride * fb->height);
  cur = fb;
  check_static();
  k64_printf("[38_sprites] self-test %s (%u failures / %u checks)\n", fails ? "FAIL" : "PASS", fails, checks);
  k64_display_show(fb);

  // animation: the same sprites, moving
  float ang = 0.f;
  for (u32 frame = 0;; frame++) {
    fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, 0);
    k64_rdp_clear(k64_rgba16(BG_R, BG_G, BG_B, 1) * 0x10001u, false);
    k64_2d_mode_copy();
    float pulse = 1.5f + 0.5f * k64_sinf(ang * 2.f);
    for (int i = 0; i < 6; i++) {
      k64_blit_t b = k64_blit_init(30.f + i * 50.f, 40.f);
      k64_blit_center(&b, &tq);
      b.flags = (u32)(i & 3);                            // flip combinations
      b.sx = b.sy = i < 4 ? 1.f : pulse;                  // the last two pulse in size
      b.angle = (i & 1) ? ang * (float)(i + 1) * 0.5f : 0.f;
      k64_2d_blit(&tq, &b);
    }
    k64_blit_t r = k64_blit_init(90.f, 140.f);
    r.sx = r.sy = 0.6f; k64_blit_center(&r, &tbig); r.angle = ang;
    k64_2d_blit(&tbig, &r);
    k64_2d_mode_tint(0xFFC060FFu);
    k64_blit_t s = k64_blit_init(220.f, 140.f);
    k64_blit_frame(&s, &tsheet, 32, 32, (frame >> 5) & 1);
    k64_blit_center(&s, &tsheet); s.sx = s.sy = 2.5f; s.angle = -ang * 0.7f;
    k64_2d_blit(&tsheet, &s);
    k64_2d_mode_additive(100);
    s.x = 250.f; s.y = 150.f; s.angle = ang * 1.3f; s.sx = s.sy = 1.5f;
    k64_2d_blit(&tq, &s);
    k64_2d_mode_copy();
    k64_text_printf(8, 8, 0xFFFFFFFF, "38 sprites  flip/scale/rotate  %s", fails ? "FAIL" : "PASS");
    k64_rdp_wait_idle();
    k64_display_show(fb);
    ang += 0.03f;
    if ((frame & 127) == 0) k64_printf("[38_sprites] frame %u\n", frame);
  }
}
