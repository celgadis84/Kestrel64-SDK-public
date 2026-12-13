// Demo 74 — block world (k64/blocks.h): a 64 x 32 x 64 Minecraft-like terrain (grass, dirt,
// stone, sand, water, trees) cut into 16^3 chunks, each greedy-meshed into a few hundred quads
// and frustum-culled as a box. The camera orbits the island; every 16 frames a ray from the
// camera digs out the block it hits (or, every other time, places one in front of it) and only
// the touched chunks are remeshed.
//
// Self-tests first (a lone block, a solid cube, two types side by side, a chunk border, a ray).
#include <k64/k64.h>

#define WX 4                                  // world size in chunks
#define WY 2
#define WZ 4
#define TEX 16                                // texture texels per block face

enum { AIR, GRASS, DIRT, STONE, SAND, WATER, WOOD, LEAVES, NTYPES };
static const k64_block_type_t types[NTYPES] = {
  [GRASS] = { 0x5CA83CFF, 0x8C7048FF, 0x7A5532FF }, [DIRT] = { 0x7A5532FF, 0x7A5532FF, 0x7A5532FF },
  [STONE] = { 0x8C8C90FF, 0x8C8C90FF, 0x8C8C90FF }, [SAND] = { 0xDCCC94FF, 0xDCCC94FF, 0xDCCC94FF },
  [WATER] = { 0x3068C8FF, 0x2C5CB4FF, 0x2C5CB4FF }, [WOOD] = { 0xA08050FF, 0x6A4A28FF, 0xA08050FF },
  [LEAVES] = { 0x3C8C30FF, 0x347C2AFF, 0x347C2AFF },
};

static u8 cells[(WX * WY * WZ) << 12];
static k64_blocks_chunk_t chunks[WX * WY * WZ];
static u8 tcells[2 << 12];                    // self-test world: 2 x 1 x 1 chunks
static k64_blocks_chunk_t tchunks[2];
static u8 tex_px[TEX * TEX] K64_ALIGN(8);
static k64_mtxfx_t mtx K64_ALIGN(16);
static k64_viewport_t vp K64_ALIGN(16);
static u64 list_buf[16384] K64_ALIGN(16);
static u64 rdp_cmds[K64_TEX_LOAD_CMDS + 4] K64_ALIGN(16);

static u32 rng = 99;
static u32 rnd(void) { rng = rng * 1664525u + 1013904223u; return rng >> 16; }

static u32 fails, checks;
static void check(bool ok, const char *what, u32 got) {
  checks++;
  if (!ok) { fails++; k64_printf("[74] FAIL %s (got %u)\n", what, got); }
}

static u32 total_quads(k64_blocks_t *w) {
  k64_blocks_update(w, 0);
  u32 q = 0;
  for (u32 i = 0; i < w->cx * w->cy * w->cz; i++) q += w->chunks[i].nq;
  return q;
}

static void self_test(void) {
  k64_blocks_t w;
  k64_blocks_init(&w, tcells, tchunks, 2, 1, 1, types, NTYPES, TEX);
  k64_blocks_set(&w, 4, 4, 4, STONE);
  u32 q = total_quads(&w);
  check(q == 6, "lone block = 6 quads", q);
  for (int x = 3; x <= 5; x++)
    for (int y = 3; y <= 5; y++)
      for (int z = 3; z <= 5; z++) k64_blocks_set(&w, x, y, z, STONE);
  q = total_quads(&w);
  check(q == 6, "3x3x3 cube = 6 quads", q);
  k64_blocks_init(&w, tcells, tchunks, 2, 1, 1, types, NTYPES, TEX);
  k64_blocks_set(&w, 4, 4, 4, STONE);
  k64_blocks_set(&w, 5, 4, 4, STONE);
  q = total_quads(&w);
  check(q == 6, "two same blocks = 6 quads", q);
  k64_blocks_set(&w, 5, 4, 4, DIRT);
  q = total_quads(&w);
  check(q == 10, "two types = 10 quads", q);
  k64_blocks_init(&w, tcells, tchunks, 2, 1, 1, types, NTYPES, TEX);
  k64_blocks_set(&w, 15, 4, 4, STONE);
  k64_blocks_set(&w, 16, 4, 4, STONE);
  q = total_quads(&w);
  check(q == 10 && w.chunks[0].nq == 5, "chunk border = 5 + 5 quads", q);
  k64_blocks_set(&w, 16, 4, 4, AIR);                  // dirties chunk 0 too: its +x face is back
  check(w.chunks[0].dirty == 1, "border edit dirties neighbour", w.chunks[0].dirty);
  q = total_quads(&w);
  check(q == 6, "after dig = 6 quads", q);
  s32 hit[3], prev[3];
  bool h = k64_blocks_raycast(&w, (k64_vec3_t){ 15.5f, 10.2f, 4.5f }, (k64_vec3_t){ 0, -1, 0 }, 20.f, hit, prev);
  check(h && hit[0] == 15 && hit[1] == 4 && hit[2] == 4 && prev[1] == 5, "ray down hits (15,4,4)", (u32)hit[1]);
  h = k64_blocks_raycast(&w, (k64_vec3_t){ 0.5f, 4.5f, 4.5f }, (k64_vec3_t){ 1, 0.01f, 0 }, 10.f, hit, prev);
  check(!h, "ray out of reach misses", (u32)h);
  k64_blocks_free(&w);
  k64_printf("[74] self-test %s (%u failures / %u checks)\n", fails ? "FAIL" : "PASS", fails, checks);
}

static void build_world(k64_blocks_t *w) {
  const s32 sea = 9;
  for (u32 z = 0; z < w->sz; z++)
    for (u32 x = 0; x < w->sx; x++) {
      float fx = (float)x - 32.f, fz = (float)z - 32.f;
      float d = k64_sqrtf(fx * fx + fz * fz);
      float hf = 18.f - d * 0.32f + 3.f * k64_sinf(x * 0.21f) * k64_cosf(z * 0.17f) + 2.f * k64_sinf((x + z) * 0.11f);
      s32 h = (s32)hf;
      if (h < 3) h = 3;
      if (h > (s32)w->sy - 8) h = (s32)w->sy - 8;
      for (s32 y = 0; y < h; y++)
        k64_blocks_put(w, x, (u32)y, z, y < h - 3 ? STONE : y < h - 1 ? DIRT : h <= sea + 1 ? SAND : GRASS);
      for (s32 y = h; y < sea; y++) k64_blocks_put(w, x, (u32)y, z, WATER);
    }
  for (u32 n = 0; n < 24; n++) {                          // trees on grass
    u32 x = 4 + rnd() % (w->sx - 8), z = 4 + rnd() % (w->sz - 8), y = w->sy - 1;
    while (y > 0 && !k64_blocks_get(w, (s32)x, (s32)y - 1, (s32)z)) y--;
    if (k64_blocks_get(w, (s32)x, (s32)y - 1, (s32)z) != GRASS) continue;
    for (u32 i = 0; i < 4; i++) k64_blocks_put(w, x, y + i, z, WOOD);
    for (s32 dy = 3; dy <= 5; dy++)
      for (s32 dz = -2; dz <= 2; dz++)
        for (s32 dx = -2; dx <= 2; dx++) {
          if ((dx == 0 && dz == 0 && dy < 4) || dx * dx + dz * dz + (dy - 4) * (dy - 4) > 5) continue;
          k64_blocks_put(w, (u32)((s32)x + dx), (u32)((s32)y + dy), (u32)((s32)z + dz), LEAVES);
        }
  }
  k64_blocks_dirty_all(w);
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  k64_viewport_set(&vp, 320, 240);
  k64_dcache_writeback(&vp, sizeof vp);
  self_test();

  for (u32 i = 0; i < TEX * TEX; i++) tex_px[i] = (u8)(200 + rnd() % 56);   // grainy block texture
  k64_dcache_writeback(tex_px, sizeof tex_px);
  k64_tex_t tex = { .width = TEX, .height = TEX, .fmt = K64_FMT_I, .siz = K64_SIZ_8, .line_bytes = TEX,
                    .tmem_line = TEX / 8, .pixels = tex_px };
  u32 nc = k64_tex_load_cmds(rdp_cmds, 0, 0, &tex, K64_TEX_WRAP, K64_TEX_WRAP);
  rdp_cmds[nc++] = k64_rdpc_combine(K64_CC_TEX_SHADE);
  rdp_cmds[nc++] = k64_rdpc_sync_pipe();
  rdp_cmds[nc++] = k64_rdpc_other_modes(K64_OM_1C_OPAQUE | K64_OM_ZBUF | K64_OM_PERSP_TEX);
  k64_dcache_writeback(rdp_cmds, nc * 8);

  k64_blocks_t w;
  k64_blocks_init(&w, cells, chunks, WX, WY, WZ, types, NTYPES, TEX);
  build_world(&w);
  u32 t0 = k64_count();
  k64_blocks_update(&w, 0);
  u32 mesh_us = K64_US(k64_count() - t0), world_q = 0;
  for (u32 i = 0; i < WX * WY * WZ; i++) world_q += chunks[i].nq;
  k64_printf("[74] world %ux%ux%u: %u quads, mesh %u us\n", w.sx, w.sy, w.sz, world_q, mesh_us);
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, 320 * 240 * 2, 64);

  k64_mat4_t proj;
  k64_mat4_perspective(&proj, 60.f * K64_PI / 180.f, 320.f / 240.f, 1.f, 200.f);
  u32 cpu_us = 0, rsp_us = 0, rdp_clk = 0, drawn = 0, quads = 0, edits = 0, remesh_us = 0;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    const k64_surface_t *fb = k64_display_acquire();
    u32 ta = k64_count(), c0 = k64_rdp_clock();
    float a = frame * 0.012f;
    k64_vec3_t eye = { 32.f + 46.f * k64_sinf(a), 30.f, 32.f + 46.f * k64_cosf(a) }, at = { 32.f, 10.f, 32.f };
    if ((frame & 15) == 15) {                               // dig / place along the view ray
      s32 hit[3], prev[3];
      k64_vec3_t d = { at.x - eye.x, at.y - eye.y, at.z - eye.z };
      if (k64_blocks_raycast(&w, eye, d, 2.f, hit, prev)) {
        if (edits & 1) k64_blocks_set(&w, prev[0], prev[1], prev[2], STONE);
        else k64_blocks_set(&w, hit[0], hit[1], hit[2], AIR);
        edits++;
      }
    }
    u32 tr = k64_count();
    if (k64_blocks_update(&w, 4)) remesh_us = K64_US(k64_count() - tr);
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(140, 190, 235, 255) * 0x10001u, true);

    k64_mat4_t view, viewproj, sc, m;
    k64_mat4_lookat(&view, eye, at, (k64_vec3_t){ 0, 1, 0 });
    k64_mat4_mul(&viewproj, &proj, &view);
    k64_frustum_t f;
    k64_frustum_from_matrix(&f, &viewproj);
    k64_mat4_scale(&sc, 1.f / K64_BLOCKS_UNIT, 1.f / K64_BLOCKS_UNIT, 1.f / K64_BLOCKS_UNIT);
    k64_mat4_mul(&m, &viewproj, &sc);
    k64_mtx_to_fixed(&mtx, &m);
    k64_dcache_writeback(&mtx, sizeof mtx);

    k64_kgfx_list_t l;
    k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
    k64_kgfx_viewport(&l, &vp);
    k64_kgfx_mtx(&l, &mtx);
    k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_TEX | K64_TRI_Z, 0, K64_KGFX_CULL_BACK);
    k64_kgfx_rdp(&l, rdp_cmds, nc * 8);
    drawn = k64_blocks_draw(&w, &l, &f, &eye, &quads);
    k64_kgfx_end(&l);
    k64_kgfx_run(&l);

    u32 t1 = k64_count();
    u32 st = k64_kgfx_wait();
    rsp_us = K64_US(k64_count() - t1);
    cpu_us = K64_US(t1 - ta);
    k64_rmode_forget();
    k64_tex_tmem_forget();
    if (st) k64_printf("[74] kgfx status %x\n", st);

    k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  74 block world");
    k64_text_printf(8, 20, fails ? 0xFF4040FF : 0x40FF40FF, "self-test %s", fails ? "FAIL" : "PASS");
    k64_text_printf(8, 196, 0xFFE040FF, "chunks %2u  quads %5u  edits %u", drawn, quads, edits);
    k64_text_printf(8, 208, 0xFFE040FF, "cpu %5u us  rsp %5u us  remesh %u", cpu_us, rsp_us, remesh_us);
    k64_text_printf(8, 220, 0xFFE040FF, "rdp %7u clk", rdp_clk);
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    rdp_clk = (k64_rdp_clock() - c0) & 0xFFFFFF;
    k64_display_show(fb);
    if ((frame & 63) == 63)
      k64_printf("[74] frame %u chunks %u quads %u edits %u cpu %u us remesh %u us rsp %u us rdp %u clk\n", frame,
                 drawn, quads, edits, cpu_us, remesh_us, rsp_us, rdp_clk);
  }
}
