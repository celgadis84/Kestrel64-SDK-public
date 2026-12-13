// Demo 40 — a multi-material glTF model on kgfx (k64bake.py model --materials).
//
// materials.glb (make_materials.py): four quads, three batches: a 32x32 RGBA16 texture with four
// colour quadrants, a 256x256 texture that does not fit TMEM (baked as CI8, so the baker
// downscales it to 32x32; left half orange, right half purple) and two flat materials
// (green, red) that share one flat batch. k64_model_draw puts per batch a TMEM load, the other
// modes / combiner and a CALL of its command list into one kgfx list.
//
// Self-test: the first frame is rendered with a fixed camera and pixels are sampled at the
// projected centres of the quadrants (the colours must match their materials and the
// background must stay clear). Then the camera sways forever.
#include <k64/k64.h>
#include <k64/model.h>

extern u8 mats[];

#define W 320
#define H 240
#define BG_R 32
#define BG_G 48
#define BG_B 64

static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[64] K64_ALIGN(16);

static const k64_kgfx_light_t lt[1] = { { { 0.f, 0.f, 1.f }, 255, 255, 255 } };

static void prepare(k64_model_t *m, const k64_mat4_t *proj, float yaw, k64_mat4_t *viewproj_out) {
  const k64_model_hdr_t *h = m->hdr;
  float cx = (h->lo[0] + h->hi[0]) * 0.5f, cy = (h->lo[1] + h->hi[1]) * 0.5f, cz = (h->lo[2] + h->hi[2]) * 0.5f;
  float r = 6000.f;
  k64_mat4_t view, viewproj, world;
  k64_mat4_lookat(&view, (k64_vec3_t){ cx + r * k64_sinf(yaw), cy, cz + r * k64_cosf(yaw) },
                  (k64_vec3_t){ cx, cy, cz }, (k64_vec3_t){ 0, 1, 0 });
  k64_mat4_mul(&viewproj, proj, &view);
  k64_mat4_identity(&world);
  k64_model_prepare(m, &viewproj, &world, lt, 1, 0, 0, 0);
  *viewproj_out = viewproj;
}

static void render(k64_model_t *m, const k64_surface_t *fb, u16 *zbuf) {
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
  k64_rdp_clear(k64_rgba16(BG_R, BG_G, BG_B, 255) * 0x10001u, true);
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  k64_model_draw(&l, m);                          // per batch: texture + modes + geometry
  k64_kgfx_end(&l);
  k64_kgfx_run(&l);
}

// ---- self-test --------------------------------------------------------------------------
static u32 fails, checks;

static void expect(const k64_surface_t *fb, int x, int y, int r, int g, int b, const char *what) {
  const u16 *p = fb->pixels;
  u16 v = p[y * fb->width + x];
  int pr = ((v >> 11) & 31) * 8, pg = ((v >> 6) & 31) * 8, pb = ((v >> 1) & 31) * 8;
  const int tol = 24;
  checks++;
  if (pr - r > tol || r - pr > tol || pg - g > tol || g - pg > tol || pb - b > tol || b - pb > tol) {
    fails++;
    k64_printf("[40_materials] FAIL %s @%d,%d got %d,%d,%d want %d,%d,%d\n", what, x, y, pr, pg, pb, r, g, b);
  }
}

// Projects a model-space point (the view is fixed: the model's centre is at the screen's).
static void project(const k64_mat4_t *vpm, float x, float y, float z, int *sx, int *sy) {
  float c[4];
  for (int r = 0; r < 4; r++) c[r] = vpm->m[0][r] * x + vpm->m[1][r] * y + vpm->m[2][r] * z + vpm->m[3][r];
  *sx = (int)(W / 2 + (W / 2) * c[0] / c[3] + 0.5f);
  *sy = (int)(H / 2 - (H / 2) * c[1] / c[3] + 0.5f);
}

static void check(k64_model_t *m, const k64_surface_t *fb, const k64_mat4_t *vpm) {
  const k64_model_hdr_t *h = m->hdr;
  float u = (h->hi[0] - h->lo[0]) / 7.8f;         // model units per glTF unit (quads: 1.8 wide, 0.2 apart)
  float cy = (h->lo[1] + h->hi[1]) * 0.5f, z = (h->lo[2] + h->hi[2]) * 0.5f;
  float qx[4];
  for (int k = 0; k < 4; k++) qx[k] = h->lo[0] + u * (0.9f + 2.f * (float)k);
  int x, y;
  checks++;
  if (m->nmats != 3) { fails++; k64_printf("[40_materials] FAIL batches %u, want 3\n", m->nmats); }
  // quad 0: RGBA16 quadrants
  float d = 0.45f * u;
  project(vpm, qx[0] - d, cy + d, z, &x, &y); expect(fb, x, y, 255, 0, 0, "quad0 top-left red");
  project(vpm, qx[0] + d, cy + d, z, &x, &y); expect(fb, x, y, 0, 255, 0, "quad0 top-right green");
  project(vpm, qx[0] - d, cy - d, z, &x, &y); expect(fb, x, y, 0, 0, 255, "quad0 bottom-left blue");
  project(vpm, qx[0] + d, cy - d, z, &x, &y); expect(fb, x, y, 255, 255, 0, "quad0 bottom-right yellow");
  // quad 1: CI8, downscaled
  project(vpm, qx[1] - d, cy, z, &x, &y); expect(fb, x, y, 255, 128, 0, "quad1 left orange");
  project(vpm, qx[1] + d, cy, z, &x, &y); expect(fb, x, y, 128, 0, 255, "quad1 right purple");
  // quads 2 and 3: the flat batch, colour from the vertices
  project(vpm, qx[2], cy, z, &x, &y); expect(fb, x, y, 0, 255, 0, "quad2 flat green");
  project(vpm, qx[3], cy, z, &x, &y); expect(fb, x, y, 255, 0, 0, "quad3 flat red");
  // the background stays clear between and around the quads
  project(vpm, (qx[1] + qx[2]) * 0.5f, cy, z, &x, &y); expect(fb, x, y, BG_R, BG_G, BG_B, "gap");
  expect(fb, 4, 4, BG_R, BG_G, BG_B, "corner");
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);
  k64_viewport_set(&vp, W, H);
  k64_viewport_wnorm(&vp, 1500.f, 20000.f);
  k64_dcache_writeback(&vp, sizeof vp);

  k64_model_t m;
  K64_ASSERT(k64_model_load(&m, mats));
  k64_printf("[40_materials] model: %u tris, %u verts, %u batches, %u commands\n", m.hdr->ntris, m.hdr->nverts,
             m.nmats, m.hdr->ncmds);
  k64_model_pose(&m, 0);
  k64_mat4_t proj, vpm;
  k64_mat4_perspective(&proj, 60.f * K64_PI / 180.f, (float)W / H, 1500.f, 20000.f);

  const k64_surface_t *fb = k64_display_acquire();
  prepare(&m, &proj, 0.f, &vpm);
  render(&m, fb, zbuf);
  K64_ASSERT(!k64_kgfx_wait());
  k64_tex_tmem_forget();                          // the list loaded TMEM behind the CPU's back
  k64_rdp_wait_idle();
  k64_dcache_invalidate(fb->pixels, fb->stride * fb->height);
  check(&m, fb, &vpm);
  k64_printf("[40_materials] self-test %s (%u failures / %u checks)\n", fails ? "FAIL" : "PASS", fails, checks);
  k64_display_show(fb);

  float yaw = 0.f;
  for (u32 frame = 0;; frame++) {
    fb = k64_display_acquire();
    yaw = 0.5f * k64_sinf((float)frame * 0.02f);
    prepare(&m, &proj, yaw, &vpm);
    render(&m, fb, zbuf);
    K64_ASSERT(!k64_kgfx_wait());
    k64_tex_tmem_forget();
    k64_text_printf(8, 8, 0xFFFFFFFF, "40 materials  %u batches  %s", m.nmats, fails ? "FAIL" : "PASS");
    k64_rdp_wait_idle();
    k64_display_show(fb);
    if ((frame & 127) == 0) k64_printf("[40_materials] frame %u\n", frame);
  }
}
