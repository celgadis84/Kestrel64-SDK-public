// Demo 48 — SDF 3D meshing on the RSP (k64/sdf3d.h, microcode ksdf): an animated clay figure
// (smooth unions of spheres, a capsule and a rounded rotated box, minus a moving sphere) is
// rebuilt every frame on a 24 x 16 x 24 grid by ksdf and drawn by kgfx as a sub-list, lit.
//
// Self-test every 128 frames: the same scene is meshed on the RSP and by the CPU reference
// (k64_sdf3_run_cpu) and the field, vertices and list are compared word by word; the CPU mesh
// is also checked for winding (each triangle's face normal against its vertex normals).
// A toggles the self-test display; logs go to the console.
#include <k64/k64.h>

#define NX 24
#define NY 16
#define NZ 24
#define MAXQ 2048

static k64_sdf3_t sdf;
static k64_mtxfx_t mtx K64_ALIGN(16);
static k64_kgfx_lights_t lights;
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[64] K64_ALIGN(16);
static s16 *ref_field;
static k64_vtx_t *ref_vbuf;
static u64 *ref_list;
static u32 field_bytes, vbuf_bytes, list_bytes;

static void scene(float t) {
  k64_sdf3_t *s = &sdf;
  k64_sdf3_clear(s);
  k64_mat4_t rot;
  k64_mat4_rotate_y(&rot, t * 0.4f);
  k64_sdf3_box(s, K64_SDF3_UNION, 0, (k64_vec3_t){ 0, -0.55f, 0 }, (k64_vec3_t){ 0.75f, 0.1f, 0.75f }, &rot, 0.06f);
  k64_sdf3_sphere(s, K64_SDF3_UNION, 0.25f, (k64_vec3_t){ 0, -0.05f + 0.08f * k64_sinf(t * 1.7f), 0 }, 0.45f);
  for (int k = 0; k < 3; k++) {
    float a = t * 0.9f + k * (2 * K64_PI / 3), h = 0.1f * k64_sinf(t * 1.3f + k);
    k64_sdf3_sphere(s, K64_SDF3_UNION, 0.3f, (k64_vec3_t){ 0.62f * k64_cosf(a), 0.05f + h, 0.62f * k64_sinf(a) }, 0.22f);
  }
  float b = t * 0.6f;
  k64_sdf3_capsule(s, K64_SDF3_UNION, 0.2f, (k64_vec3_t){ 0, 0.3f, 0 },
                   (k64_vec3_t){ 0.5f * k64_cosf(b), 0.65f, 0.5f * k64_sinf(b) }, 0.1f);
  k64_sdf3_sphere(s, K64_SDF3_SUB, 0.12f, (k64_vec3_t){ 0.45f * k64_sinf(t * 0.7f), 0.15f, 0.45f }, 0.22f);
}

// Coverage scene for the frame-0 self-test only: every primitive type and op, incl. a plane, a
// smooth intersection whose AABB culls part of the grid (empties the field there) and a box
// subtraction, so microcode changes on paths the clay figure does not use are checked too.
static void scene_cover(void) {
  k64_sdf3_t *s = &sdf;
  k64_sdf3_clear(s);
  k64_mat4_t rot;
  k64_mat4_rotate_y(&rot, 0.5f);
  k64_sdf3_sphere(s, K64_SDF3_UNION, 0, (k64_vec3_t){ -0.3f, 0, 0 }, 0.5f);
  k64_sdf3_capsule(s, K64_SDF3_UNION, 0.15f, (k64_vec3_t){ -0.7f, -0.4f, -0.5f }, (k64_vec3_t){ 0.6f, 0.4f, 0.4f }, 0.15f);
  k64_sdf3_plane(s, K64_SDF3_INTER, 0.1f, (k64_vec3_t){ 0, 1, 0 }, 0.25f);
  k64_sdf3_box(s, K64_SDF3_SUB, 0.08f, (k64_vec3_t){ -0.3f, 0.1f, 0.3f }, (k64_vec3_t){ 0.2f, 0.3f, 0.2f }, &rot, 0.03f);
  k64_sdf3_sphere(s, K64_SDF3_INTER, 0.2f, (k64_vec3_t){ -0.2f, 0, 0 }, 0.75f);
  k64_sdf3_plane(s, K64_SDF3_UNION, 0.2f, (k64_vec3_t){ 0, 1, 0 }, -0.6f);
  k64_sdf3_box(s, K64_SDF3_UNION, 0.1f, (k64_vec3_t){ 0.7f, -0.3f, 0 }, (k64_vec3_t){ 0.2f, 0.2f, 0.3f }, 0, 0);
}

// Index of the first differing u32 in [a, a + bytes), or -1.
static s32 diff32(const void *a, const void *b, u32 bytes) {
  const u32 *p = a, *q = b;
  for (u32 i = 0; i < bytes / 4; i++)
    if (p[i] != q[i]) return (s32)i;
  return -1;
}

static void decode_n(u16 n, float v[3]) {
  v[0] = (s16)(n & 0xF800);
  v[1] = (s16)((n & 0x07E0) << 5);
  v[2] = (s16)(n << 11);
}

// RSP vs CPU on the current scene; returns true when identical and correctly wound.
static bool selftest(u32 frame) {
  k64_sdf3_t *s = &sdf;
  k64_dcache_writeback_invalidate(s->field, field_bytes);
  k64_dcache_writeback_invalidate(s->vbuf, vbuf_bytes);
  k64_dcache_writeback_invalidate(s->list, list_bytes);
  u32 t0 = k64_count();
  k64_sdf3_run(s);
  u32 q = k64_sdf3_wait(s);
  u32 rsp_us = K64_US(k64_count() - t0);
  bool rovf = s->overflow;
  k64_dcache_invalidate(s->field, field_bytes);
  k64_dcache_invalidate(s->vbuf, vbuf_bytes);
  k64_dcache_invalidate(s->list, list_bytes);
  __builtin_memcpy(ref_field, s->field, field_bytes);
  __builtin_memcpy(ref_vbuf, s->vbuf, q * 4 * sizeof(k64_vtx_t));
  u32 nl = (q + 7) / 8 + q + 1;
  __builtin_memcpy(ref_list, s->list, nl * 8);
  t0 = k64_count();
  k64_sdf3_run_cpu(s);
  u32 cpu_us = K64_US(k64_count() - t0);
  bool ok = q == s->quads && rovf == s->overflow;
  if (!ok) k64_printf("[48] selftest quads rsp %u cpu %u ovf %d/%d\n", q, s->quads, rovf, s->overflow);
  s32 d = diff32(ref_field, s->field, field_bytes);
  if (d >= 0) {
    u32 i = (u32)d * 2, row = i / K64_SDF3_ROW;
    k64_printf("[48] field differs at z %u y %u x %u: rsp %d cpu %d\n", row / (NY + 1), row % (NY + 1),
               i % K64_SDF3_ROW, ref_field[i], s->field[i]);
    ok = false;
  }
  if (ok && (d = diff32(ref_vbuf, s->vbuf, q * 4 * sizeof(k64_vtx_t))) >= 0) {
    u32 v = (u32)d / 4;
    const k64_vtx_t *a = &ref_vbuf[v], *b = &s->vbuf[v];
    k64_printf("[48] vertex %u differs: rsp %d %d %d n %04x st %d %d  cpu %d %d %d n %04x st %d %d\n", v,
               a->x, a->y, a->z, a->norm, a->s, a->t, b->x, b->y, b->z, b->norm, b->s, b->t);
    ok = false;
  }
  if (ok && (d = diff32(ref_list, s->list, nl * 8)) >= 0) {
    k64_printf("[48] list word %d differs: rsp %08x cpu %08x\n", d, ((u32 *)ref_list)[d], ((u32 *)s->list)[d]);
    ok = false;
  }
  // winding: (b - a) x (c - a) along the vertex normals, both triangles of every quad
  u32 good = 0, bad = 0;
  for (u32 k = 0; k < s->quads; k++) {
    const k64_vtx_t *v = &s->vbuf[k * 4];
    static const u8 tri[2][3] = { { 0, 1, 2 }, { 0, 2, 3 } };
    for (int t = 0; t < 2; t++) {
      const k64_vtx_t *a = &v[tri[t][0]], *b = &v[tri[t][1]], *c = &v[tri[t][2]];
      float ux = b->x - a->x, uy = b->y - a->y, uz = b->z - a->z;
      float wx = c->x - a->x, wy = c->y - a->y, wz = c->z - a->z;
      float cx = uy * wz - uz * wy, cy = uz * wx - ux * wz, cz = ux * wy - uy * wx;
      float n[3], m[3] = { 0, 0, 0 };
      for (int j = 0; j < 3; j++) {
        decode_n(v[tri[t][j]].norm, n);
        m[0] += n[0]; m[1] += n[1]; m[2] += n[2];
      }
      float dot = cx * m[0] + cy * m[1] + cz * m[2];
      if (dot > 0) good++;
      else if (dot < 0) bad++;
    }
  }
  if (bad * 50 > good) ok = false;  // a few slivers may flip; a wrong winding flips half or all
  k64_printf("[48] selftest frame %u: %s  quads %u%s  rsp %u us  cpu %u us  winding %u good %u bad\n", frame,
             ok ? "OK" : "FAIL", q, rovf ? " (overflow)" : "", rsp_us, cpu_us, good, bad);
  return ok;
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, 320 * 240 * 2, 64);
  k64_viewport_set(&vp, 320, 240);
  k64_dcache_writeback(&vp, sizeof vp);

  k64_sdf3_init(&sdf, NX, NY, NZ, MAXQ, (k64_vec3_t){ -1.2f, -0.8f, -1.2f }, 0.1f);
  sdf.color = 0xD09070FF;
  field_bytes = (NZ + 1) * (NY + 1) * K64_SDF3_ROW * 2;
  vbuf_bytes = MAXQ * 4 * sizeof(k64_vtx_t);
  list_bytes = ((MAXQ + 7) / 8 * 9 + 1) * 8;
  ref_field = k64_mem_alloc(K64_ZONE_HEAP, field_bytes, 16);
  ref_vbuf = k64_mem_alloc(K64_ZONE_HEAP, vbuf_bytes, 16);
  ref_list = k64_mem_alloc(K64_ZONE_HEAP, list_bytes, 16);

  k64_mat4_t proj, view, viewproj, model, mvp;
  k64_mat4_perspective(&proj, 60.f * K64_PI / 180.f, 320.f / 240.f, 0.5f, 50.f);
  k64_mat4_lookat(&view, (k64_vec3_t){ 0, 1.6f, 3.0f }, (k64_vec3_t){ 0, -0.1f, 0 }, (k64_vec3_t){ 0, 1, 0 });
  k64_mat4_mul(&viewproj, &proj, &view);
  k64_sdf3_model(&sdf, &model);
  k64_mat4_mul(&mvp, &viewproj, &model);
  k64_mtx_to_fixed(&mtx, &mvp);
  k64_kgfx_light_t dl = { { -0.4f, 1.f, 0.6f }, 200, 190, 170 };
  k64_kgfx_lights_set(&lights, &dl, 1, 50, 50, 64, &model);
  k64_dcache_writeback(&mtx, sizeof mtx);
  k64_dcache_writeback(&lights, sizeof lights);

  u32 pass = 0, fail = 0, sdf_us = 0, gfx_us = 0, cpu_us = 0, rdp_clk = 0;
  bool show = true;
  for (u32 frame = 0;; frame++) {
    float t = frame * (1.f / 30.f);
    k64_pad_poll_start();
    if (frame == 0) {
      scene_cover();
      k64_printf("[48] coverage scene:\n");
      if (selftest(frame)) pass++;
      else fail++;
    }
    scene(t);
    if ((frame & 127) == 0) {
      if (selftest(frame)) pass++;
      else fail++;
    }
    const k64_surface_t *fb = k64_display_acquire();
    u32 t0 = k64_count(), c0 = k64_rdp_clock();
    k64_sdf3_run(&sdf);
    k64_sdf3_wait(&sdf);
    u32 t1 = k64_count();
    sdf_us = K64_US(t1 - t0);
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(10, 12, 18, 255) * 0x10001u, true);
    k64_rdp_set_other_modes(K64_OM_1C_OPAQUE | K64_OM_ZBUF);
    k64_rdp_set_combine(K64_CC_SHADE);
    k64_kgfx_list_t l;
    k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
    k64_kgfx_viewport(&l, &vp);
    k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_Z, 0, K64_KGFX_CULL_BACK | K64_KGFX_LIGHTING);
    k64_kgfx_mtx(&l, &mtx);
    k64_kgfx_lights(&l, &lights);
    k64_kgfx_call(&l, sdf.list);
    k64_kgfx_end(&l);
    u32 t2 = k64_count();
    k64_kgfx_run(&l);
    u32 st = k64_kgfx_wait();
    gfx_us = K64_US(k64_count() - t2);
    cpu_us = K64_US(t2 - t1);
    if (st) k64_printf("[48] kgfx status %x\n", st);

    k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  48 sdf 3d meshing");
    if (show) k64_text_printf(8, 20, fail ? 0xFF4040FF : 0x40FF40FF, "self-test rsp=cpu: %u ok %u fail", pass, fail);
    k64_text_printf(8, 196, 0xFFE040FF, "grid %ux%ux%u  prims %u  quads %u%s", NX, NY, NZ, sdf.nprim, sdf.quads,
                    sdf.overflow ? " ovf" : "");
    k64_text_printf(8, 208, 0xFFE040FF, "ksdf %5u us  kgfx %5u us  cpu %4u us", sdf_us, gfx_us, cpu_us);
    k64_text_printf(8, 220, 0xFFE040FF, "rdp %6u clk   A: self-test text", rdp_clk);
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    rdp_clk = (k64_rdp_clock() - c0) & 0xFFFFFF;
    k64_display_show(fb);
    if ((frame & 63) == 63)
      k64_printf("[48] frame %u quads %u ksdf %u us kgfx %u us rdp %u clk selftest %u ok %u fail\n", frame,
                 sdf.quads, sdf_us, gfx_us, rdp_clk, pass, fail);
    if (k64_pads[0].pressed & K64_PAD_A) show = !show;
  }
}
