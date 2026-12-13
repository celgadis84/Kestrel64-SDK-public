// Demo 110 — lightmaps on the world renderer (k64/world.h, docs/LIGHTMAPS.md).
// A 6 x 3 x 6 m room with a pillar. The baker packs the surface charts into several lightmap pages
// (64x32 CI4); each page is loaded once per run of draws and every patch carries its shift and offset as
// raw SET_TILE + SET_TILE_SIZE in the sublist, so the RSP microcode is unchanged.
// With a lightmap the RDP runs two cycles (base CI4 x lightmap CI4); A toggles the same room in
// one cycle with plain white vertex shading. The camera circles slowly; the log prints the 3D time.
#include <k64/k64.h>
#include <k64/world.h>

extern u8 room_lm[], room_lm_end[], room_flat[], room_flat_end[];

static u64 list_buf[2048] K64_ALIGN(16);
static k64_viewport_t vp;
static k64_world_t worlds[2];
static void *zbuf;

static bool load(k64_world_t *w, u8 *start, u8 *end) {
  u32 size = (u32)(end - start + 1) & ~1u;
  void *blob = k64_memalign(16, size);
  if (!blob) return false;
  k64_pi_read(blob, (u32)(uintptr_t)start, size);
  return k64_world_load(w, blob);
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  zbuf = k64_mem_alloc(K64_ZONE_Z, 320 * 240 * 2, 64);
  k64_viewport_set(&vp, 320, 240);
  if (!load(&worlds[0], room_lm, room_lm_end)) k64_panic("110: bad lightmap world");
  if (!load(&worlds[1], room_flat, room_flat_end)) k64_panic("110: bad flat world");
  worlds[0].lm_env = 0xFF;   // x2 overbright: (lightmap * base) * 2
  k64_world_lm_apply(&worlds[0]);
  u32 mode = 0, frame = 0, t3d = 0;
  float th = 0.6f;
  for (;;) {
    k64_pad_poll();
    const k64_pad_t *pad = &k64_pads[0];
    if (pad->pressed & K64_PAD_A) mode ^= 1;
    th += 0.004f;
    k64_world_t *w = &worlds[mode];
    k64_mat4_t proj, view, viewproj;
    k64_vec3_t eye = { 2.4f * k64_sinf(th), 1.5f, 2.4f * k64_cosf(th) };
    k64_mat4_perspective(&proj, 1.2f, 320.f / 240.f, 0.5f, 60.f);
    k64_mat4_lookat(&view, eye, (k64_vec3_t){ 0.f, 0.9f, 0.f }, (k64_vec3_t){ 0.f, 1.f, 0.f });
    k64_mat4_mul(&viewproj, &proj, &view);
    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(0, true);
    u32 t0 = k64_count();
    k64_world_view(w, &viewproj, eye);
    k64_kgfx_list_t l;
    k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
    k64_kgfx_viewport(&l, &vp);
    k64_world_draw(w, &l);
    k64_kgfx_end(&l);
    k64_kgfx_run(&l);
    u32 st = k64_kgfx_wait();
    k64_rdp_wait_idle();
    t3d = K64_US(k64_count() - t0);
    if (st) k64_printf("[110_lightmap] kgfx status %x\n", st);
    k64_display_show(fb);
    if ((++frame & 31) == 0)
      k64_printf("[110_lightmap] f%u mode %s draws %u loads %u pages %u 3d %u us sec %u vis %u\n", frame, mode ? "flat 1-cycle" : "lightmap 2-cycle",
                 w->ndrawn, w->nloads, w->npageloads, t3d, w->sector, w->nvisible);
  }
}
