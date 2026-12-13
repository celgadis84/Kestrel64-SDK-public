// Demo 72 — k64_display_scan: the VI scans a buffer the display does not own (a large
// shared image: lines 1024 pixels apart), on a progressive and on an interlaced display.
// Self-test of the VI setup: scaler, width and origin registers, and for the interlaced
// display the per-field origins (k64_vi_field, swapped by the VI interrupt): a window over
// 240 lines splits into the two fields (field 0 one line down), a shorter one is scanned whole
// by both; k64_display_show goes back to the display's own buffer and scaler. Ends showing a
// 640x480 window: even lines a red ramp, odd lines a blue ramp (one field each).
#include <k64/k64.h>

extern u32 k64_vi_field[4];

static u32 fails;
#define CHECK(c, ...)                              \
  do {                                             \
    if (!(c)) {                                    \
      fails++;                                     \
      k64_printf("[72_viscan] FAIL " __VA_ARGS__); \
      k64_printf("\n");                            \
    }                                              \
  } while (0)

#define STRIDE 1024
#define LINES 480

int main(void) {
  // The foreign buffer: 1024 x 480 RGBA5551, filled through KSEG1 (the VI reads RDRAM).
  u16 *vram = k64_mem_alloc(K64_ZONE_HEAP, STRIDE * LINES * 2, 64);
  u16 *v = (u16 *)K64_KSEG1(vram);
  for (u32 y = 0; y < LINES; y++)
    for (u32 x = 0; x < STRIDE; x++) {
      u8 c = (u8)(x * 255 / 639);
      v[y * STRIDE + x] = (y & 1) ? k64_rgba16(0, 0, c, 1) : k64_rgba16(c, 0, 0, 1);
    }
  u32 phys = K64_PHYS(vram);

  // Progressive display: a 256 x 240 window.
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_display_scan(phys, 256, 240, STRIDE);
  CHECK(VI_WIDTH == STRIDE && VI_X_SCALE == 256 * 1024 / 640 && VI_Y_SCALE == 0x400 && VI_ORIGIN == phys,
        "progressive scan: width %u x %x y %x origin %x", VI_WIDTH, VI_X_SCALE, VI_Y_SCALE, VI_ORIGIN);
  const k64_surface_t *s = k64_display_acquire();
  k64_display_show(s);
  CHECK(VI_WIDTH == 320 && VI_X_SCALE == 0x200 && VI_Y_SCALE == 0x400 && VI_ORIGIN == K64_PHYS(s->pixels),
        "progressive show: width %u x %x y %x", VI_WIDTH, VI_X_SCALE, VI_Y_SCALE);

  // Interlaced display (640 x 480): a 480-line window, then a 240-line one, then back.
  k64_display_init(&(k64_display_cfg_t){ .width = 640, .height = 480, .bpp = K64_BPP16, .buffers = 2 });
  k64_display_scan(phys, 640, 480, STRIDE);
  CHECK(VI_WIDTH == STRIDE && VI_X_SCALE == 0x400 && VI_Y_SCALE == 0x800,
        "480 scan: width %u x %x y %x", VI_WIDTH, VI_X_SCALE, VI_Y_SCALE);
  CHECK(k64_vi_field[0] == phys + STRIDE * 2 && k64_vi_field[2] == phys,
        "480 scan: field origins %x %x (base %x)", k64_vi_field[0], k64_vi_field[2], phys);
  k64_display_scan(phys, 320, 240, STRIDE);
  CHECK(VI_X_SCALE == 0x200 && VI_Y_SCALE == 0x400 && k64_vi_field[0] == phys && k64_vi_field[2] == phys,
        "240 scan on 480i: x %x y %x fields %x %x", VI_X_SCALE, VI_Y_SCALE, k64_vi_field[0], k64_vi_field[2]);
  s = k64_display_acquire();
  k64_display_show(s);
  u32 own = K64_PHYS(s->pixels);
  CHECK(VI_WIDTH == 640 && VI_X_SCALE == 0x400 && VI_Y_SCALE == 0x800 && k64_vi_field[0] == own + 640 * 2 &&
        k64_vi_field[2] == own, "480i show: width %u x %x y %x fields %x %x (own %x)", VI_WIDTH, VI_X_SCALE,
        VI_Y_SCALE, k64_vi_field[0], k64_vi_field[2], own);
  // A few fields: the VI interrupt keeps loading the field's origin.
  k64_display_scan(phys, 640, 480, STRIDE);
  for (int i = 0; i < 4; i++) k64_vi_wait_vblank();
  CHECK(VI_ORIGIN == k64_vi_field[0] || VI_ORIGIN == k64_vi_field[2], "480 scan: origin %x", VI_ORIGIN);

  k64_printf("[72_viscan] self-test %s (%u failures)\n", fails ? "FAIL" : "PASS", fails);
  for (;;) k64_vi_wait_vblank();
}
