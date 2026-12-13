// Demo 78 — k2d, the standalone 2D sprite microcode (docs/K2D.md). N bouncing sprites of one
// atlas, partly off screen and cut by a clip rectangle inside the screen, drawn three ways: on
// the CPU (k64_2d_sprites), by kgfx's SPRITES overlay (k64_kgfx_sprites) and by k2d
// (k64_k2d_sprites). At start the first frame is drawn each way, in scale and COPY mode, at a
// few batch sizes (1, 7, 8, 33, 480: the passes of eight and the 32-record chunks), and the
// framebuffers are compared (PASS / FAIL in the log). Then A cycles the paths; the HUD and the
// log give the time of each part (CPU setup, RSP task, RDP).
#include <k64/k64.h>
#include <k64/k2d.h>

#define W 320
#define H 240
#define MAXN 480
#define BG16 (k64_rgba16(16, 20, 40, 1) * 0x10001u)

static u64 list_buf[16] K64_ALIGN(16);
static u8 batch_mem[80 + MAXN * 16] K64_ALIGN(16);
static k64_tex_t atlas;

typedef struct { s32 x, y, vx, vy; u16 scale; u8 frame, flags, color; } sprite_t;
static sprite_t sp[MAXN];

static u32 rng = 0x2D2D1234;
static u32 rnd(u32 n) { rng = rng * 1664525u + 1013904223u; return (rng >> 8) % n; }

// Four 16x16 cells: ring, cross, diamond, checker; alpha 0 where not drawn.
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

// Positions spread past the screen edges (-24 .. W + 8) so that clipping is exercised.
static void init_sprites(void) {
  for (u32 i = 0; i < MAXN; i++) {
    sprite_t *s = &sp[i];
    s->x = ((s32)rnd(W + 32) - 24) * 16; s->y = ((s32)rnd(H + 32) - 24) * 16;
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
    s->x += s->vx; s->y += s->vy;
    if (s->x < -24 * 16 || s->x > (W + 8) * 16) { s->vx = -s->vx; s->x += s->vx * 2; s->flags ^= K64_SPR_FLIPX; }
    if (s->y < -24 * 16 || s->y > (H + 8) * 16) { s->vy = -s->vy; s->y += s->vy * 2; s->flags ^= K64_SPR_FLIPY; }
  }
}

// Batch of n sprites. COPY: unscaled, no X flip, clip >= 0 (it is: 8 .. W - 8).
static k64_kgfx_sprites_t *build(u32 n, bool copy) {
  k64_kgfx_sprites_t *b = (k64_kgfx_sprites_t *)batch_mem;
  b->count = (u16)n; b->tile = K64_SPRITE_TILE;
  b->flags = copy ? K64_SPR_COPY : K64_SPR_COLOR;
  b->clip[0] = 8; b->clip[1] = 12; b->clip[2] = W - 8; b->clip[3] = H - 12;
  static const u32 pal[8] = { 0xFFFFFFFF, 0xFF6060FF, 0x60FF60FF, 0x6080FFFF, 0xFFE040FF, 0xFF60FFFF, 0x40FFFFFF, 0xFFA040FF };
  for (u32 i = 0; i < 16; i++) b->pal[i] = pal[i & 7];
  for (u32 i = 0; i < n; i++) {
    const sprite_t *s = &sp[i];
    b->spr[i] = k64_kgfx_sprite(s->x >> 4, s->y >> 4, copy ? 256 : s->scale, (s->frame & 1) * 16, (s->frame >> 1) * 16,
                                16, 16, copy ? s->flags & ~(u32)K64_SPR_FLIPX : s->flags, s->color);
  }
  return b;
}

enum { P_CPU, P_KGFX, P_K2D };
static const char *const pname[3] = { "CPU", "kgfx", "k2d" };
typedef struct { u32 cpu_us, rsp_us, rdp_us; } cost_t;

static cost_t draw(u32 n, u32 path, bool copy) {
  cost_t c = { 0, 0, 0 };
  k64_rdp_wait_idle();
  u32 pb0 = DPC_PIPEBUSY & 0xFFFFFF;
  u32 t0 = k64_count();
  k64_kgfx_sprites_t *b = build(n, copy);
  if (copy) {
    k64_2d_mode_copy();
    k64_2d_sprites_begin_copy(&atlas);
  } else {
    k64_2d_mode_blend(255);
    k64_2d_sprites_begin(&atlas);
  }
  if (path == P_CPU) {
    k64_2d_sprites(b);
    c.cpu_us = K64_US(k64_count() - t0);
  } else if (path == P_KGFX) {
    k64_dcache_writeback(batch_mem, 80 + b->count * 16);
    k64_kgfx_list_t l;
    k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
    k64_kgfx_sprites(&l, b);
    k64_kgfx_end(&l);
    u32 t1 = k64_count();
    c.cpu_us = K64_US(t1 - t0);
    k64_kgfx_run(&l);
    u32 st = k64_kgfx_wait();
    c.rsp_us = K64_US(k64_count() - t1);
    if (st) k64_printf("[78] kgfx status %x\n", st);
  } else {
    u32 t1 = k64_count();
    c.cpu_us = K64_US(t1 - t0);
    k64_k2d_sprites(b);
    k64_k2d_wait();
    c.rsp_us = K64_US(k64_count() - t1);
  }
  k64_rdp_wait_idle();
  c.rdp_us = (((DPC_PIPEBUSY & 0xFFFFFF) - pb0) & 0xFFFFFF) * 2 / 125;     // 62.5 MHz GCLK
  return c;
}

static u32 fb_sum(const k64_surface_t *fb) {
  k64_dcache_invalidate(fb->pixels, fb->stride * fb->height);
  const u32 *p = fb->pixels;
  u32 h = 2166136261u;
  for (u32 i = 0; i < fb->stride * fb->height / 4; i++) h = (h ^ p[i]) * 16777619u;
  return h;
}

// Draws the same state with the three paths and compares the pictures.
static bool verdict(const k64_surface_t *fb) {
  static const u32 sizes[] = { 1, 7, 8, 33, MAXN };
  bool ok = true;
  for (u32 m = 0; m < 2; m++)
    for (u32 k = 0; k < K64_ARRAY_LEN(sizes); k++) {
      u32 h[3];
      for (u32 p = 0; p < 3; p++) {
        k64_rdp_clear(BG16, false);
        draw(sizes[k], p, m);
        h[p] = fb_sum(fb);
      }
      bool same = h[0] == h[1] && h[0] == h[2];
      ok = ok && same;
      k64_printf("[78] %u sprites%s: CPU %08x kgfx %08x k2d %08x -> %s\n", sizes[k], m ? " COPY" : "",
                 h[0], h[1], h[2], same ? "PASS" : "FAIL");
    }
  // Timing of each path at MAXN, scale mode.
  for (u32 p = 0; p < 3; p++) {
    k64_rdp_clear(BG16, false);
    cost_t c = draw(MAXN, p, false);
    k64_printf("[78] time %s n %u: cpu %u rsp %u rdp %u us\n", pname[p], MAXN, c.cpu_us, c.rsp_us, c.rdp_us);
  }
  k64_rdp_clear(BG16, false);
  return ok;
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  make_atlas();
  init_sprites();

  u32 n = 256, path = P_K2D;
  bool copy = false, checked = false, same = true;
  cost_t cost = { 0, 0, 0 }, shown = { 0, 0, 0 };
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, NULL);
    k64_rdp_clear(BG16, false);
    if (frame == 2 && !checked) {
      same = verdict(fb);
      checked = true;
    }
    cost = draw(n, path, copy);
    if ((frame & 15) == 0) shown = cost;
    if ((frame & 127) == 64)
      k64_printf("[78] %s%s n %u cpu %u rsp %u rdp %u us\n", pname[path], copy ? " COPY" : "", n, cost.cpu_us,
                 cost.rsp_us, cost.rdp_us);
    k64_text_printf(8, 8, 0xFFFFFFFF, "78 k2d  %s%s  n %u%s", pname[path], copy ? " COPY" : "", n,
                    checked && !same ? "  MISMATCH" : "");
    k64_text_printf(8, 208, 0xFFE040FF, "cpu %u  rsp %u  rdp %u us", shown.cpu_us, shown.rsp_us, shown.rdp_us);
    k64_text_printf(8, 220, 0x90B0FFFF, "A path  B copy  U/D +-32");
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    k64_display_show(fb);

    u16 p = k64_pads[0].pressed;
    if (p & K64_PAD_A) path = (path + 1) % 3;
    if (p & K64_PAD_B) copy = !copy;
    if ((p & K64_PAD_UP) && n + 32 <= MAXN) n += 32;
    if ((p & K64_PAD_DOWN) && n > 32) n -= 32;
    step_sprites(MAXN);
  }
}
