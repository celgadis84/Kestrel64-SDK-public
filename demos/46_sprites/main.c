// Demo 46 — sprite batches: N bouncing sprites of one atlas, drawn either by the CPU
// (k64_2d_sprites) or by the RSP SPRITES overlay (k64_kgfx_sprites). A cycles RSP, CPU, RSP COPY,
// CPU COPY, RSP ROT, CPU ROT; the HUD shows the cost of each part of the frame. ROT
// (K64_SPR_ROT) spins every sprite: the CPU turns the corners, two triangles per sprite. COPY mode (K64_SPR_COPY) draws
// the sprites unscaled and not flipped in X, 4 pixels per RDP clock. The two paths emit the
// same RDP commands (see the sprites test of demo 04), so the picture does not change when
// switching: at start the demo draws the first frame both ways, in both modes, and compares
// the framebuffers (PASS / FAIL in the log).
#include <k64/k64.h>

#define W 320
#define H 240
#define MAXN 480
#define BG16 (k64_rgba16(16, 20, 40, 1) * 0x10001u)

static u64 list_buf[16] K64_ALIGN(16);
static u8 batch_mem[80 + MAXN * 40] K64_ALIGN(16);
static float spin;                                          // ROT: angle of the frame
static k64_tex_t atlas;

// Sprite state: position in 1/16 pixel, velocity, scale 8.8, frame 0..3 (16x16 cells of the 32x32 atlas).
typedef struct { s32 x, y, vx, vy; u16 scale; u8 frame, flags, color; } sprite_t;
static sprite_t sp[MAXN];

static u32 rng = 0xC0FFEE11;
static u32 rnd(u32 n) { rng = rng * 1664525u + 1013904223u; return (rng >> 8) % n; }

// Four 16x16 cells: ring, cross, diamond, checker; transparent (alpha 0) where not drawn.
static u16 atlas_fn(u32 x, u32 y) {
  u32 cx = x & 15, cy = y & 15, cell = (x >> 4) + 2 * (y >> 4);
  int dx = (int)cx - 8, dy = (int)cy - 8;
  u32 d2 = (u32)(dx * dx + dy * dy);
  bool on = false;
  switch (cell) {
  case 0: on = d2 <= 56 && d2 >= 20; break;
  case 1: on = (cx >= 6 && cx <= 9) || (cy >= 6 && cy <= 9); break;
  case 2: on = (u32)(dx < 0 ? -dx : dx) + (u32)(dy < 0 ? -dy : dy) <= 7; break;
  default: on = ((cx >> 2) + (cy >> 2)) & 1; break;
  }
  if (!on) return 0;
  return k64_rgba16(cx == 0 || cy == 0 ? 255 : 160 + cx * 6, 200, cy == 15 ? 255 : 160 + cy * 6, 255);
}

static void make_atlas(void) {
  u16 *px = k64_mem_alloc(K64_ZONE_TEX, 32 * 32 * 2, 64);
  for (u32 y = 0; y < 32; y++)
    for (u32 x = 0; x < 32; x++) px[y * 32 + x] = atlas_fn(x, y);
  k64_dcache_writeback(px, 32 * 32 * 2);
  atlas = (k64_tex_t){ .width = 32, .height = 32, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_16,
                       .line_bytes = 64, .tmem_line = 8, .pixels = px };
}

static void init_sprites(void) {
  for (u32 i = 0; i < MAXN; i++) {
    sprite_t *s = &sp[i];
    s->x = (s32)rnd(W) * 16; s->y = (s32)rnd(H) * 16;
    s->vx = (s32)rnd(41) - 20; s->vy = (s32)rnd(41) - 20;
    if (s->vx == 0) s->vx = 7;
    if (s->vy == 0) s->vy = -9;
    s->scale = (u16)(160 + rnd(5) * 96);                 // 0.6 .. 1.9
    s->frame = (u8)rnd(4);
    s->flags = (u8)((rnd(2) ? K64_SPR_FLIPX : 0) | (rnd(2) ? K64_SPR_FLIPY : 0));
    s->color = (u8)rnd(8);
  }
}

static void step_sprites(u32 n) {
  for (u32 i = 0; i < n; i++) {
    sprite_t *s = &sp[i];
    s32 sz = (s32)s->scale * 16 / 256 * 16;               // size in 1/16 pixel
    s->x += s->vx; s->y += s->vy;
    if (s->x < 0 || s->x + sz > W * 16) { s->vx = -s->vx; s->x += s->vx * 2; s->flags ^= K64_SPR_FLIPX; }
    if (s->y < 0 || s->y + sz > H * 16) { s->vy = -s->vy; s->y += s->vy * 2; s->flags ^= K64_SPR_FLIPY; }
  }
}

enum { K_SCALE, K_COPY, K_ROT };

// The batch for n sprites from the state (clip = the screen). COPY: unscaled, no X flip, no tint.
// ROT: each sprite turned about its centre (sprites off screen are left out).
static k64_kgfx_sprites_t *build(u32 n, u32 kind) {
  const bool copy = kind == K_COPY;
  k64_kgfx_sprites_t *b = (k64_kgfx_sprites_t *)batch_mem;
  b->count = (u16)n; b->tile = K64_SPRITE_TILE;
  b->flags = copy ? K64_SPR_COPY : kind == K_ROT ? K64_SPR_COLOR | K64_SPR_ROT : K64_SPR_COLOR;
  b->clip[0] = 0; b->clip[1] = 0; b->clip[2] = W; b->clip[3] = H;
  static const u32 pal[8] = { 0xFFFFFFFF, 0xFF6060FF, 0x60FF60FF, 0x6080FFFF, 0xFFE040FF, 0xFF60FFFF, 0x40FFFFFF, 0xFFA040FF };
  for (u32 i = 0; i < 16; i++) b->pal[i] = pal[i & 7];
  if (kind == K_ROT) {
    k64_kgfx_sprite_rot_t *r = k64_kgfx_sprites_rot(b);
    u32 m = 0;
    for (u32 i = 0; i < n; i++) {
      const sprite_t *s = &sp[i];
      float sc = s->scale * (1.f / 256.f), half = 8.f * sc;
      if (k64_kgfx_sprite_rot(&r[m], s->x * (1.f / 16.f) + half, s->y * (1.f / 16.f) + half,
                              s->flags & K64_SPR_FLIPX ? -sc : sc, s->flags & K64_SPR_FLIPY ? -sc : sc,
                              spin + (float)(i & 15) * 0.4f, (s->frame & 1) * 16, (s->frame >> 1) * 16, 16, 16,
                              s->color, b->clip))
        m++;
    }
    b->count = (u16)m;
    return b;
  }
  for (u32 i = 0; i < n; i++) {
    const sprite_t *s = &sp[i];
    b->spr[i] = k64_kgfx_sprite(s->x >> 4, s->y >> 4, copy ? 256 : s->scale, (s->frame & 1) * 16, (s->frame >> 1) * 16,
                                16, 16, copy ? s->flags & ~(u32)K64_SPR_FLIPX : s->flags, s->color);
  }
  return b;
}

typedef struct { u32 cpu_us, rsp_us, rdp_us; } cost_t;

// One frame's sprites into the attached surface: the CPU path or the RSP overlay.
static cost_t draw(u32 n, bool rsp, u32 kind) {
  const bool copy = kind == K_COPY;
  cost_t c = { 0, 0, 0 };
  u32 t0 = k64_count();
  k64_rdp_wait_idle();
  u32 pb0 = DPC_PIPEBUSY & 0xFFFFFF;
  t0 = k64_count();
  k64_kgfx_sprites_t *b = build(n, kind);
  if (copy) {
    k64_2d_mode_copy();
    k64_2d_sprites_begin_copy(&atlas);
  } else {
    k64_2d_mode_blend(255);
    k64_2d_sprites_begin(&atlas);
  }
  if (!rsp) {
    k64_2d_sprites(b);
    c.cpu_us = K64_US(k64_count() - t0);
  } else {
    k64_dcache_writeback(batch_mem, 80 + b->count * (kind == K_ROT ? 40 : 16));
    k64_kgfx_list_t l;
    k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
    k64_kgfx_sprites(&l, b);
    k64_kgfx_end(&l);
    u32 t1 = k64_count();
    c.cpu_us = K64_US(t1 - t0);
    k64_kgfx_run(&l);
    u32 st = k64_kgfx_wait();
    c.rsp_us = K64_US(k64_count() - t1);
    if (st) k64_printf("[46] kgfx status %x\n", st);
  }
  k64_rdp_wait_idle();
  c.rdp_us = (((DPC_PIPEBUSY & 0xFFFFFF) - pb0) & 0xFFFFFF) * 2 / 125;     // 62.5 MHz GCLK
  return c;
}

// ROT: the CPU setup is float, the RSP's fixed point, so edge pixels may differ; the verdict
// counts the pixels that differ between the two pictures.
static u16 fb_copy[W * H] K64_ALIGN(16);

static u32 fb_diff(const k64_surface_t *fb, bool keep) {
  k64_dcache_invalidate(fb->pixels, fb->stride * fb->height);
  u32 d = 0;
  for (u32 y = 0; y < H; y++) {
    const u16 *p = (const u16 *)((const u8 *)fb->pixels + y * fb->stride);
    for (u32 x = 0; x < W; x++) {
      if (keep) fb_copy[y * W + x] = p[x];
      else d += fb_copy[y * W + x] != p[x];
    }
  }
  return d;
}

static u32 fb_sum(const k64_surface_t *fb) {
  k64_dcache_invalidate(fb->pixels, fb->stride * fb->height);
  const u32 *p = fb->pixels;
  u32 h = 2166136261u;
  for (u32 i = 0; i < fb->stride * fb->height / 4; i++) h = (h ^ p[i]) * 16777619u;
  return h;
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  make_atlas();
  init_sprites();

  u32 n = 256, avg_cpu = 0, avg_rsp = 0, avg_rdp = 0;
  u32 mode = 0;                                             // bit 0: CPU path, mode >> 1: K_*
  bool verdict = false, same = true;
  static const char *const names[3] = { "", " COPY", " ROT" };
  cost_t cost = { 0, 0, 0 };
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, NULL);
    k64_rdp_clear(BG16, false);
    if (frame == 2 && !verdict) {                           // CPU and RSP pictures of the same state
      for (u32 c = 0; c < 2; c++) {
        draw(n, false, c);
        u32 a = fb_sum(fb);
        k64_rdp_clear(BG16, false);
        draw(n, true, c);
        u32 b = fb_sum(fb);
        same = same && a == b;
        k64_printf("[46] %u sprites%s: framebuffer CPU %08x RSP %08x -> %s\n", n, names[c], a, b,
                   a == b ? "PASS" : "FAIL");
        k64_rdp_clear(BG16, false);
      }
      draw(n, false, K_ROT);
      fb_diff(fb, true);
      k64_rdp_clear(BG16, false);
      draw(n, true, K_ROT);
      u32 d = fb_diff(fb, false);
      same = same && d * 200 < W * H;                       // < 0.5 % of the pixels
      k64_printf("[46] %u sprites ROT: %u pixels differ CPU / RSP -> %s\n", n, d, d * 200 < W * H ? "PASS" : "FAIL");
      k64_rdp_clear(BG16, false);
      verdict = true;
    }
    bool rsp = !(mode & 1);
    u32 kind = mode >> 1;
    cost = draw(n, rsp, kind);
    spin += 0.02f;
    if ((frame & 15) == 0) { avg_cpu = cost.cpu_us; avg_rsp = cost.rsp_us; avg_rdp = cost.rdp_us; }
    if ((frame & 127) == 64)
      k64_printf("[46] %s%s n %u cpu %u rsp %u rdp %u us\n", rsp ? "RSP" : "CPU", names[kind], n, cost.cpu_us,
                 cost.rsp_us, cost.rdp_us);

    k64_text_printf(8, 8, 0xFFFFFFFF, "46 sprites  %s%s  n %u%s", rsp ? "RSP overlay" : "CPU path", names[kind], n,
                    verdict && !same ? "  MISMATCH" : "");
    k64_text_printf(8, 196, 0xFFE040FF, "%u sprites", n);
    k64_text_printf(8, 208, 0xFFE040FF, "cpu %u  rsp %u  rdp %u us", avg_cpu, avg_rsp, avg_rdp);
    k64_text_printf(8, 220, 0x90B0FFFF, "A rsp/cpu/copy/rot  U/D +-32  C-U/D +-8");
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    k64_display_show(fb);

    u16 p = k64_pads[0].pressed;
    if (p & K64_PAD_A) mode = (mode + 1) % 6;
    if ((p & K64_PAD_UP) && n + 32 <= MAXN) n += 32;
    if ((p & K64_PAD_DOWN) && n > 32) n -= 32;
    if ((p & K64_PAD_CUP) && n + 8 <= MAXN) n += 8;
    if ((p & K64_PAD_CDOWN) && n > 8) n -= 8;
    step_sprites(MAXN);
  }
}
