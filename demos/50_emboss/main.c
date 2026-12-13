// Demo 50 — emboss bump mapping (k64/rdpmode.h, docs/EMBOSS.md): a rotating cube with a brick
// height texture (I8, procedural) under an orbiting directional light. The RDP computes
// height(s, t) - height(s + ds, t + dt) in 2-cycle mode (same texture on tile 0 and on tile 1
// shifted by the light offset) and adds it to the vertex lighting; the offset is set per face.
//
// B switches the object: the cube (gain per face in PRIM), a torus with the same per-quad gain,
// and the torus with the vertex-gain combiner (k64_emboss_va_cmds: gain = N.L per vertex in the
// vertex alpha, a face block only where the rounded offset changes). A toggles the bumps (off =
// plain lit colour); it also flips by itself every 256 frames, the object every 512, so a
// headless run logs the cost of each.
//
// Objects 4 and 5 are a grey sphere with the shine layer (k64_shine_cmds, docs/EMBOSS.md
// "Shine"): a second pass over the embossed surface adds a 32 x 32 RGBA16 environment
// (procedural: a studio = polished metal, sky and ground = wet), s, t per vertex from kgfx
// texgen (sphere map; a K64_MAT_SHINE material, k64_mat_init_shine). The masked per-face variant (k64_shine_cmds, gloss
// from the height) is for flat faces; on a sphere its per-quad placement shows as patches. Same TMEM split as SpookyIluha's N64 bump material: 64 x 64 I4 +
// 32 x 32 RGBA16; PRIM capped near 200 so the layer does not wash out.
#include <k64/k64.h>
#include <k64/mat.h>

#define UNIT  256                         // model units per world unit
#define TEXW  64                          // height texture size (power of two, 4 KB I8 = all TMEM)
#define REP   2                           // texture repeats per face
#define MJ    24                          // torus: segments round the ring
#define MN    12                          //        and round the tube

static u8 height[TEXW * TEXW] K64_ALIGN(8);
static k64_vtx_t cube_v[24] K64_ALIGN(16);
static k64_vec3_t face_n[6], face_t[6], face_b[6];
static k64_mtxfx_t mtx K64_ALIGN(16);
static k64_kgfx_texgen_t tgen K64_ALIGN(16);
static k64_kgfx_lights_t lights K64_ALIGN(16);
static k64_viewport_t vp K64_ALIGN(16);
static k64_vtx_t torus_v[(MJ + 1) * (MN + 1)] K64_ALIGN(16);
static k64_vec3_t quad_t[MJ * MN], quad_b[MJ * MN], quad_n[MJ * MN];
static u64 list_buf[2048] K64_ALIGN(16);
static u64 rdp_cmds[K64_TEX_LOAD_CMDS + K64_EMBOSS_CMDS + MJ * MN * K64_EMBOSS_FACE_CMDS] K64_ALIGN(16);
#define NOBJ 5
static const char *const obj_name[NOBJ] = { "cube", "torus", "torus va", "sphere metal", "sphere wet" };
static k64_vtx_t sph_v[(MJ + 1) * (MN + 1)] K64_ALIGN(16);
static k64_vec3_t sq_t[MJ * MN], sq_b[MJ * MN], sq_n[MJ * MN];
#define SREP  3                           // sphere: texture repeats round the equator
static u32 blocks;                        // face blocks emitted by the last draw
static k64_tex_t htex, env_studio, env_sky;
static u16 env_px[2][32 * 32] K64_ALIGN(8);
static k64_mat_t shine_mat[2];                     // K64_MAT_SHINE over env_studio / env_sky
static k64_mat4_t view;

// Bricks 32 x 16 texels (rows offset by half a brick), bevelled over 3 texels, mortar low, a
// little deterministic grain on the faces.
static void build_height(void) {
  u32 seed = 12345;
  for (int y = 0; y < TEXW; y++)
    for (int x = 0; x < TEXW; x++) {
      int row = y / 16, bx = (x + (row & 1) * 16) & 31, by = y & 15;
      int dx = bx < 31 - bx ? bx : 31 - bx, dy = by < 15 - by ? by : 15 - by;
      int d = dx < dy ? dx : dy;                       // texels to the brick edge
      int h = d >= 3 ? 210 : 40 + d * 56;
      seed = seed * 1103515245u + 12345u;
      h += (int)((seed >> 16) & 15) - 8;
      height[y * TEXW + x] = (u8)(h < 0 ? 0 : h > 255 ? 255 : h);
    }
  htex = (k64_tex_t){ .width = TEXW, .height = TEXW, .fmt = K64_FMT_I, .siz = K64_SIZ_8, .line_bytes = TEXW,
                      .tmem_line = TEXW / 8, .pixels = height };
}

// Faces counter-clockwise from outside; corner k gets uv (0,0) (S,0) (S,S) (0,S).
static void build_cube(void) {
  static const s8 corner[8][3] = { {-1,-1,-1}, {1,-1,-1}, {1,1,-1}, {-1,1,-1}, {-1,-1,1}, {1,-1,1}, {1,1,1}, {-1,1,1} };
  static const u8 face[6][4] = { {0,3,2,1}, {4,5,6,7}, {0,1,5,4}, {3,7,6,2}, {0,4,7,3}, {1,2,6,5} };
  static const u8 uv[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
  for (int f = 0; f < 6; f++) {
    k64_vec3_t p[4];
    for (int c = 0; c < 4; c++) {
      const s8 *q = corner[face[f][c]];
      p[c] = (k64_vec3_t){ q[0], q[1], q[2] };
    }
    face_t[f] = k64_vec3_normalize(k64_vec3_sub(p[1], p[0]));
    face_b[f] = k64_vec3_normalize(k64_vec3_sub(p[3], p[0]));
    face_n[f] = k64_vec3_normalize(k64_vec3_cross(k64_vec3_sub(p[1], p[0]), k64_vec3_sub(p[2], p[0])));
    u16 nrm = k64_kgfx_pack_normal(face_n[f].x, face_n[f].y, face_n[f].z);
    for (int c = 0; c < 4; c++)
      cube_v[f * 4 + c] = (k64_vtx_t){ (s16)(p[c].x * UNIT), (s16)(p[c].y * UNIT), (s16)(p[c].z * UNIT), nrm,
                                       255, 255, 255, 255, (s16)(uv[c][0] * REP * TEXW * 32),
                                       (s16)(uv[c][1] * REP * TEXW * 32) };
  }
}

// Torus round y, ring radius 1.1, tube 0.45; vertices ring by ring (i round the ring, j round
// the tube), s = 4 repeats round the ring, t = 1 round the tube. Per quad the tangent frame at
// its centre (for the light offset) and the normal (for the per-quad gain).
static void build_torus(void) {
  for (int i = 0; i <= MJ; i++)
    for (int j = 0; j <= MN; j++) {
      float a = 2.f * K64_PI * i / MJ, b = 2.f * K64_PI * j / MN;
      float ca = k64_cosf(a), sa = k64_sinf(a), cb = k64_cosf(b), sb = k64_sinf(b);
      float rr = 1.1f + 0.45f * cb;
      k64_vec3_t nrm = { cb * ca, sb, cb * sa };
      torus_v[i * (MN + 1) + j] = (k64_vtx_t){ (s16)(rr * ca * UNIT), (s16)(0.45f * sb * UNIT), (s16)(rr * sa * UNIT),
                                              k64_kgfx_pack_normal(nrm.x, nrm.y, nrm.z), 255, 255, 255, 255,
                                              (s16)(i * 4 * TEXW * 32 / MJ), (s16)(j * TEXW * 32 / MN) };
    }
  for (int i = 0; i < MJ; i++)
    for (int j = 0; j < MN; j++) {
      float a = 2.f * K64_PI * (i + 0.5f) / MJ, b = 2.f * K64_PI * (j + 0.5f) / MN;
      float ca = k64_cosf(a), sa = k64_sinf(a), cb = k64_cosf(b), sb = k64_sinf(b);
      quad_t[i * MN + j] = (k64_vec3_t){ -sa, 0.f, ca };                 // +s: round the ring
      quad_b[i * MN + j] = (k64_vec3_t){ -sb * ca, cb, -sb * sa };       // +t: round the tube
      quad_n[i * MN + j] = (k64_vec3_t){ cb * ca, sb, cb * sa };
    }
}

// Sphere radius 1.3 as the same grid as the torus (i round y, j pole to pole), s = SREP
// repeats round, t = SREP / 2 pole to pole.
static void build_sphere(void) {
  for (int i = 0; i <= MJ; i++)
    for (int j = 0; j <= MN; j++) {
      float a = 2.f * K64_PI * i / MJ, b = K64_PI * j / MN - K64_PI / 2;
      k64_vec3_t nrm = { k64_cosf(b) * k64_cosf(a), k64_sinf(b), k64_cosf(b) * k64_sinf(a) };
      sph_v[i * (MN + 1) + j] = (k64_vtx_t){ (s16)(1.3f * nrm.x * UNIT), (s16)(1.3f * nrm.y * UNIT),
                                            (s16)(1.3f * nrm.z * UNIT), k64_kgfx_pack_normal(nrm.x, nrm.y, nrm.z),
                                            255, 255, 255, 255, (s16)(i * SREP * TEXW * 32 / MJ),
                                            (s16)(j * SREP * TEXW * 16 / MN) };
    }
  for (int i = 0; i < MJ; i++)
    for (int j = 0; j < MN; j++) {
      float a = 2.f * K64_PI * (i + 0.5f) / MJ, b = K64_PI * (j + 0.5f) / MN - K64_PI / 2;
      float ca = k64_cosf(a), sa = k64_sinf(a), cb = k64_cosf(b), sb = k64_sinf(b);
      sq_t[i * MN + j] = (k64_vec3_t){ -sa, 0.f, ca };
      sq_b[i * MN + j] = (k64_vec3_t){ -sb * ca, cb, -sb * sa };
      sq_n[i * MN + j] = (k64_vec3_t){ cb * ca, sb, cb * sa };
    }
}

static void draw(const k64_mat4_t *viewproj, float ang, bool bump, u32 obj) {
  k64_mat4_t rx, ry, model, sc, m, mv;
  k64_mat4_rotate_x(&rx, ang * 0.37f);
  k64_mat4_rotate_y(&ry, ang * 0.6f);
  k64_mat4_mul(&model, &ry, &rx);
  k64_mat4_mul(&mv, &view, &model);
  k64_vec3_t lw = k64_vec3_normalize((k64_vec3_t){ k64_cosf(ang * 1.3f), 0.6f, k64_sinf(ang * 1.3f) + 0.5f });
  // Light into object space: rows of the rotation (row vectors, world = obj x R).
  k64_vec3_t lo = { lw.x * model.m[0][0] + lw.y * model.m[0][1] + lw.z * model.m[0][2],
                    lw.x * model.m[1][0] + lw.y * model.m[1][1] + lw.z * model.m[1][2],
                    lw.x * model.m[2][0] + lw.y * model.m[2][1] + lw.z * model.m[2][2] };
  bool shine = obj >= 3, torus = obj >= 1, va = obj >= 2;
  k64_vtx_t *gv = shine ? sph_v : torus_v;
  const k64_vec3_t *gt = shine ? sq_t : quad_t, *gb = shine ? sq_b : quad_b, *gn = shine ? sq_n : quad_n;
  u32 albedo = shine ? 0x585C60FF : 0xC0603CFF;

  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  u32 n = k64_tex_load_cmds(rdp_cmds, 0, 0, &htex, K64_TEX_WRAP, K64_TEX_WRAP);
  if (va)
    n += k64_emboss_va_cmds(rdp_cmds + n, &htex, 0, 0, K64_OM_ZBUF, albedo);
  else
    n += k64_emboss_cmds(rdp_cmds + n, &htex, 0, 0, K64_OM_ZBUF, albedo);
  k64_kgfx_rdp(&l, rdp_cmds, n * 8);
  k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_TEX | K64_TRI_Z, 0, K64_KGFX_CULL_BACK | K64_KGFX_LIGHTING);
  k64_mat4_scale(&sc, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
  k64_mat4_mul(&m, &model, &sc);
  k64_mat4_mul(&sc, viewproj, &m);
  k64_mtx_to_fixed(&mtx, &sc);
  k64_kgfx_mtx(&l, &mtx);
  k64_kgfx_light_t dl = { lw, 210, 205, 190 };
  k64_kgfx_lights_set(&lights, &dl, 1, 45, 45, 60, &model);
  k64_kgfx_lights(&l, &lights);
  blocks = 0;
  if (torus) {
    if (va) {
      k64_emboss_vertex_gain(gv, K64_ARRAY_LEN(torus_v), lo, bump ? 255 : 0);
      k64_dcache_writeback(gv, sizeof torus_v);
    }
    for (u32 pass = 0; pass < (shine ? 2u : 1u); pass++) {
      if (pass) {                                                     // shine over the same quads
        const k64_mat_t *sm = &shine_mat[obj - 3];
        k64_mat_shine_texgen(&tgen, sm, &mv);
        k64_kgfx_texgen(&l, &tgen);
        k64_mat_bind(&l, sm);
      }
      s32 pds = 0x7FFFFFFF, pdt = 0;
      int pg = -1;
      for (u32 i = 0; i < MJ; i++) {
        k64_kgfx_vtx(&l, gv + i * (MN + 1), 2 * (MN + 1), 0);         // rings i and i + 1
        for (u32 j = 0; j < MN; j++) {
          u32 q = i * MN + j;
          u64 *c = rdp_cmds + n;
          if (!pass) {
            s32 ds4, dt4;
            k64_emboss_offset(lo, gt[q], gb[q], 1.f, &ds4, &dt4);
            float nl = k64_vec3_dot(gn[q], lo);
            int g = va ? 0 : bump && nl > 0.f ? (int)(255.f * (nl < 1.f ? nl : 1.f)) : 0;
            if (ds4 != pds || dt4 != pdt || g != pg) {
              n += k64_emboss_face_cmds(c, &htex, 0, ds4, dt4, (u8)g);
              k64_kgfx_rdp(&l, c, K64_EMBOSS_FACE_CMDS * 8);
              pds = ds4; pdt = dt4; pg = g;
              blocks++;
            }
          }
          u32 a = j, b = j + 1, c2 = MN + 2 + j, d = MN + 1 + j;          // ring i: a, b; ring i + 1: d, c2
          k64_kgfx_tri2(&l, a, b, c2, a, c2, d);
        }
      }
    }
  } else {
    k64_kgfx_vtx(&l, cube_v, 24, 0);
    for (u32 f = 0; f < 6; f++) {
      s32 ds4, dt4;
      k64_emboss_offset(lo, face_t[f], face_b[f], 1.f, &ds4, &dt4);
      float nl = k64_vec3_dot(face_n[f], lo);
      u8 gain = bump && nl > 0.f ? (u8)(255.f * (nl < 1.f ? nl : 1.f)) : 0;
      u64 *c = rdp_cmds + n;
      n += k64_emboss_face_cmds(c, &htex, 0, ds4, dt4, gain);
      k64_kgfx_rdp(&l, c, K64_EMBOSS_FACE_CMDS * 8);
      blocks++;
      k64_kgfx_tri2(&l, f * 4, f * 4 + 1, f * 4 + 2, f * 4, f * 4 + 2, f * 4 + 3);
    }
  }
  k64_kgfx_end(&l);
  k64_dcache_writeback(rdp_cmds, n * 8);
  k64_dcache_writeback(&mtx, sizeof mtx);
  k64_dcache_writeback(&lights, sizeof lights);
  k64_kgfx_run(&l);
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  k64_viewport_set(&vp, 320, 240);
  build_height();
  build_cube();
  build_torus();
  build_sphere();
  k64_dcache_writeback(sph_v, sizeof sph_v);
  k64_shine_env(env_px[0], &env_studio, true);
  k64_shine_env(env_px[1], &env_sky, false);
  k64_dcache_writeback(env_px, sizeof env_px);
  k64_mat_init_shine(&shine_mat[0], &env_studio, 0, 0xA8A498FF);    // polished metal
  k64_mat_init_shine(&shine_mat[1], &env_sky, 0, 0x8890A0FF);       // wet
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, 320 * 240 * 2, 64);
  k64_dcache_writeback(height, sizeof height);
  k64_dcache_writeback(cube_v, sizeof cube_v);
  k64_dcache_writeback(torus_v, sizeof torus_v);
  k64_dcache_writeback(&vp, sizeof vp);

  k64_mat4_t proj, viewproj;
  k64_mat4_perspective(&proj, 60.f * K64_PI / 180.f, 320.f / 240.f, 1.f, 100.f);
  k64_mat4_lookat(&view, (k64_vec3_t){ 0, 0.8f, 3.6f }, (k64_vec3_t){ 0, 0, 0 }, (k64_vec3_t){ 0, 1, 0 });
  k64_mat4_mul(&viewproj, &proj, &view);

  bool bump = true;
  u32 obj = 0;
  u32 cpu_us = 0, rsp_us = 0, rdp_clk = 0;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_surface_t *fb = k64_display_acquire();
    u32 t0 = k64_count(), c0 = k64_rdp_clock();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(20, 24, 36, 255) * 0x10001u, true);
    draw(&viewproj, frame * 0.02f, bump, obj);
    u32 t1 = k64_count();
    u32 st = k64_kgfx_wait();
    rsp_us = K64_US(k64_count() - t1);
    cpu_us = K64_US(t1 - t0);
    k64_rmode_forget();
    k64_tex_tmem_forget();
    if (st) k64_printf("[50] kgfx status %x\n", st);

    k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  50 emboss bump  %s", bump ? "on" : "off");
    k64_text_printf(8, 20, 0xFFFFFFFF, "%s  %u blocks   B: object", obj_name[obj], blocks);
    k64_text_printf(8, 208, 0xFFE040FF, "cpu %5u us  rsp %5u us", cpu_us, rsp_us);
    k64_text_printf(8, 220, 0xFFE040FF, "rdp %6u clk   A: toggle", rdp_clk);
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    rdp_clk = (k64_rdp_clock() - c0) & 0xFFFFFF;
    k64_display_show(fb);
    if ((frame & 63) == 63)
      k64_printf("[50] frame %u %s bump %s blocks %u cpu %u us rsp %u us rdp %u clk\n", frame, obj_name[obj],
                 bump ? "on" : "off", blocks, cpu_us, rsp_us, rdp_clk);
    if ((k64_pads[0].pressed & K64_PAD_A) || (frame & 255) == 255) bump = !bump;
    if ((k64_pads[0].pressed & K64_PAD_B) || (frame & 511) == 511) obj = (obj + 1) % NOBJ;
  }
}
