// Demo 111 - kgfx command list overflow: a list that is too small drops the commands that do
// not fit (never writes past its end), counts them (k64_kgfx_overflow_count), and the list
// still runs to its END without hanging the RSP. Self-test, logs "[111] self-test PASS/FAIL".
#include <k64/k64.h>

static u32 fails;
#define CHECK(c, ...)                         \
  do {                                        \
    if (!(c)) {                               \
      fails++;                                \
      k64_printf("[111] FAIL " __VA_ARGS__);  \
      k64_printf("\n");                       \
    }                                         \
  } while (0)

#define CAP    6                              // commands the list may hold; the buffer has CAP + 1 words (the last one is the terminator's)
#define GUARD  0xDEADBEEFCAFEF00DULL
static u64 buf[CAP + 3] K64_ALIGN(16);        // [0..CAP-1] list, [CAP] terminator word, [CAP+1], [CAP+2] guards
static k64_viewport_t vp K64_ALIGN(16);

static void self_test(const k64_surface_t *fb, u16 *zbuf) {
  u32 c0 = k64_kgfx_overflow_count();
  for (u32 i = 0; i < K64_ARRAY_LEN(buf); i++) buf[i] = GUARD;

  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, buf, CAP + 1);           // END word reserved at [end]
  k64_kgfx_viewport(&l, &vp);
  for (u32 i = 0; i < 12; i++) k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_Z, 0, K64_KGFX_CULL_BACK);
  u32 dropped = k64_kgfx_overflow_count() - c0;
  CHECK(l.cur == l.end, "list not full after overflow (cur-base %d)", (int)(l.cur - l.base));
  CHECK(dropped == 13 - CAP, "dropped %u, expected %u", dropped, 13 - CAP);
  CHECK(buf[CAP] == GUARD && buf[CAP + 1] == GUARD && buf[CAP + 2] == GUARD, "wrote past the list end");

  // The truncated list still ends and runs: no command was cut, END lands in the reserved word.
  k64_kgfx_end(&l);
  CHECK(buf[CAP] == ((u64)K64_KGFX_OP_END << 56), "END not written in the reserved word (%llx)", (unsigned long long)buf[CAP]);
  CHECK(buf[CAP - 1] != GUARD && (buf[CAP - 1] >> 56) != K64_KGFX_OP_END, "last command damaged (%llx)", (unsigned long long)buf[CAP - 1]);
  CHECK(buf[CAP + 1] == GUARD && buf[CAP + 2] == GUARD, "END wrote past the list end");
  k64_kgfx_end(&l);                           // a second terminator on a full list stays in the reserved word
  CHECK(buf[CAP + 1] == GUARD && buf[CAP + 2] == GUARD, "second END wrote past the list end");
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
  k64_kgfx_run(&l);
  u32 st = k64_kgfx_wait();                   // would hang here if the RSP never saw END
  CHECK(st == 0, "ucode status %x", st);

  // A list that fits does not count anything and runs normally.
  u32 c1 = k64_kgfx_overflow_count();
  k64_kgfx_begin(&l, buf, CAP + 2);
  k64_kgfx_viewport(&l, &vp);
  k64_kgfx_end(&l);
  CHECK(k64_kgfx_overflow_count() == c1, "fitting list counted an overflow");
  k64_kgfx_run(&l);
  st = k64_kgfx_wait();
  CHECK(st == 0, "second list status %x", st);
  CHECK(k64_kgfx_overflow_count() > 0, "counter is 0");
  k64_printf("[111] dropped %u, counter %u\n", dropped, k64_kgfx_overflow_count());
  k64_printf("[111] self-test %s (%u failures)\n", fails ? "FAIL" : "PASS", fails);
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, 320 * 240 * 2, 64);
  k64_viewport_set(&vp, 320, 240);
  k64_dcache_writeback(&vp, sizeof vp);
  bool done = false;
  for (;;) {
    k64_pad_poll_start();
    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(16, 20, 40, 255) * 0x10001u, true);
    if (!done) { self_test(fb, zbuf); done = true; }
    k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  111 kgfx overflow");
    k64_text_printf(8, 24, fails ? 0xFF4040FF : 0x40FF40FF, "self-test %s", fails ? "FAIL" : "PASS");
    k64_text_printf(8, 40, 0xC0C0C0FF, "overflow count %u", k64_kgfx_overflow_count());
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    k64_display_show(fb);
  }
}
