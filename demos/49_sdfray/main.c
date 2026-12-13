// Demo 49 — SDF raymarcher on the RSP (k64/sdf3d.h, microcode ksdfr): an animated scene (ground
// plane, rounded rotating box, smooth blobs, a capsule, minus a sphere) sphere-traced into a small
// RGBA5551 image every frame and scaled up to the screen by the RDP (bilinear blit).
//
// Self-test every 128 frames: the same image is rendered by the CPU reference
// (k64_sdf3_ray_cpu) and compared pixel by pixel. A switches 80x60 / 160x120; logs go to the
// console.
#include <k64/k64.h>

#define STEPS 20

static k64_sdf3_t sdf;
static u16 *img, *ref;

static void scene(float t) {
  k64_sdf3_t *s = &sdf;
  k64_sdf3_clear(s);
  k64_sdf3_plane(s, K64_SDF3_UNION, 0, (k64_vec3_t){ 0, 1, 0 }, -0.6f);
  k64_mat4_t rot;
  k64_mat4_rotate_y(&rot, t * 0.5f);
  k64_sdf3_box(s, K64_SDF3_UNION, 0.2f, (k64_vec3_t){ 0, -0.35f, 0 }, (k64_vec3_t){ 0.6f, 0.2f, 0.6f }, &rot, 0.08f);
  k64_sdf3_sphere(s, K64_SDF3_UNION, 0.3f, (k64_vec3_t){ 0, 0.2f + 0.1f * k64_sinf(t * 1.6f), 0 }, 0.4f);
  for (int k = 0; k < 2; k++) {
    float a = t * 0.8f + k * K64_PI;
    k64_sdf3_sphere(s, K64_SDF3_UNION, 0.25f, (k64_vec3_t){ 0.7f * k64_cosf(a), 0.1f, 0.7f * k64_sinf(a) }, 0.22f);
  }
  k64_sdf3_capsule(s, K64_SDF3_UNION, 0.15f, (k64_vec3_t){ 0, 0.4f, 0 },
                   (k64_vec3_t){ 0.5f * k64_cosf(t), 0.9f, 0.5f * k64_sinf(t) }, 0.09f);
  k64_sdf3_sphere(s, K64_SDF3_SUB, 0.1f, (k64_vec3_t){ 0.4f * k64_sinf(t * 0.7f), 0.25f, 0.4f }, 0.2f);
}

static void camera(k64_sdf3_cam_t *c, float t) {
  float a = t * 0.2f;
  *c = (k64_sdf3_cam_t){
    .eye = { 3.2f * k64_sinf(a), 1.3f, 3.2f * k64_cosf(a) }, .target = { 0, -0.1f, 0 }, .up = { 0, 1, 0 },
    .fov = 60.f * K64_PI / 180.f, .light = { -0.37f, 0.84f, 0.4f }, .far = 9.f,
    .color = 0xD8A070FF, .sky = 0x5078B0FF, .ambient = 70, .steps = STEPS,
  };
}

// RSP vs CPU on the current scene / camera; returns true when identical.
static bool selftest(u32 frame, const k64_sdf3_cam_t *c, u32 w, u32 h) {
  u32 t0 = k64_count();
  k64_sdf3_ray_run(&sdf, c, img, w, h, 0, h);
  k64_sdf3_ray_wait();
  u32 rsp_us = K64_US(k64_count() - t0);
  k64_dcache_invalidate(img, w * h * 2);
  t0 = k64_count();
  k64_sdf3_ray_cpu(&sdf, c, ref, w, h, 0, h);
  u32 cpu_us = K64_US(k64_count() - t0);
  u32 bad = 0, first = 0;
  for (u32 i = 0; i < w * h; i++)
    if (img[i] != ref[i] && !bad++) first = i;
  if (bad)
    k64_printf("[49] %u pixels differ, first x %u y %u: rsp %04x cpu %04x\n", bad, first % w, first / w, img[first],
               ref[first]);
  k64_printf("[49] selftest frame %u %ux%u: %s  rsp %u us  cpu %u us\n", frame, w, h, bad ? "FAIL" : "OK", rsp_us, cpu_us);
  return !bad;
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  k64_sdf3_init_scene(&sdf, (k64_vec3_t){ -4.f, -2.f, -4.f }, 0.125f);
  img = k64_mem_alloc(K64_ZONE_HEAP, 160 * 120 * 2, 16);
  ref = k64_mem_alloc(K64_ZONE_HEAP, 160 * 120 * 2, 16);

  u32 pass = 0, fail = 0, ray_us = 0, rdp_clk = 0, w = 80, h = 60;
  for (u32 frame = 0;; frame++) {
    float t = frame * (1.f / 30.f);
    k64_pad_poll_start();
    scene(t);
    k64_sdf3_cam_t cam;
    camera(&cam, t);
    if ((frame & 127) == 0) {
      if (selftest(frame, &cam, w, h)) pass++;
      else fail++;
    }
    const k64_surface_t *fb = k64_display_acquire();
    u32 t0 = k64_count(), c0 = k64_rdp_clock();
    k64_sdf3_ray_run(&sdf, &cam, img, w, h, 0, h);
    k64_sdf3_ray_wait();
    ray_us = K64_US(k64_count() - t0);
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, NULL);
    k64_tex_t tex = { .width = (u16)w, .height = (u16)h, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_16,
                      .line_bytes = (u16)(w * 2), .tmem_line = (u16)(w * 2 / 8), .pixels = img };
    k64_2d_mode_blend(255);
    k64_blit_t b = k64_blit_init(0, 0);
    b.sx = 320.f / w;
    b.sy = 240.f / h;
    b.flags = K64_BLIT_FILTER;
    k64_2d_blit(&tex, &b);

    k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  49 sdf raymarcher");
    k64_text_printf(8, 20, fail ? 0xFF4040FF : 0x40FF40FF, "self-test rsp=cpu: %u ok %u fail", pass, fail);
    k64_text_printf(8, 208, 0xFFE040FF, "%ux%u  prims %u  steps %u", w, h, sdf.nprim, STEPS);
    k64_text_printf(8, 220, 0xFFE040FF, "ksdfr %6u us  rdp %6u clk  A: res", ray_us, rdp_clk);
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    rdp_clk = (k64_rdp_clock() - c0) & 0xFFFFFF;
    k64_display_show(fb);
    if ((frame & 63) == 63)
      k64_printf("[49] frame %u %ux%u ksdfr %u us rdp %u clk selftest %u ok %u fail\n", frame, w, h, ray_us, rdp_clk,
                 pass, fail);
    if (k64_pads[0].pressed & K64_PAD_A) {
      w = w == 80 ? 160 : 80;
      h = h == 60 ? 120 : 60;
    }
  }
}
