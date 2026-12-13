// Demo 86 — a BSP level from a Doom-format map (k64/bsp.h): Freedoom's MAP01 baked offline into
// kgfx sublists grouped by subtrees of the node tree, drawn through the RSP with the REJECT-based
// visibility; walking uses the map's lines and blockmap (slide along walls, steps, gravity).
//
// Doors and lifts move (line specials, k64_bsp_use / k64_bsp_cross / k64_bsp_tick); the map's
// things stand in it as sprites (k64_bsp_things).
//
// Stick: walk / turn. C left / right: strafe. Z: run. B: use (doors, switches). Nobody at the
// pad: the camera wanders and presses whatever it bumps into.
#include <k64/k64.h>
#include <k64/font.h>
#include <k64/ui.h>
#include <k64/bsp.h>

extern u8 level[], level_end[], lato12[];

#define EYE 41.f

static u64 list_buf[24576] K64_ALIGN(16);
static k64_k2d_blit_t sky_recs[256] K64_ALIGN(16);
static u64 sky_list[4096] K64_ALIGN(16);
static k64_raster_t rs;
static k64_viewport_t vp;
static k64_bsp_t bsp;
static void *zbuf;

static const k64_bsp_body_t player = { 16.f, 56.f, 24.f };

#define FOVY 1.2f

static void draw_level(const k64_surface_t *fb, k64_vec3_t pos, float ang, u32 sky, u32 tic) {
  k64_mat4_t proj, view, viewproj;
  k64_vec3_t eye = { pos.x, pos.z + EYE, -pos.y };               // map -> world
  k64_vec3_t at = { eye.x + k64_cosf(ang), eye.y, eye.z - k64_sinf(ang) };
  k64_mat4_perspective(&proj, FOVY, 320.f / 240.f, 4.f, 6000.f);
  k64_mat4_lookat(&view, eye, at, (k64_vec3_t){ 0.f, 1.f, 0.f });
  k64_mat4_mul(&viewproj, &proj, &view);
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
  k64_rdp_clear(sky * 0x10001u, true);
  // sky first (raster layer, k2d on the RSP): the world leaves sky ceilings out
  k64_raster_begin(&rs);
  float t = k64_sinf(0.5f * FOVY) / k64_cosf(0.5f * FOVY) * (320.f / 240.f);
  float hfov = 2.f * k64_atan2f(t, 1.f);
  if (k64_bsp_sky(&bsp, &rs, ang, hfov, 320, 0, 240)) k64_raster_flush_kick(&rs);
  k64_bsp_view(&bsp, &viewproj, eye);
  k64_raster_flush_finish(&rs);   // el sky (RSP k2d) corrio en paralelo con el walk
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  k64_bsp_draw(&bsp, &l);
  k64_bsp_things(&bsp, &l, ang, tic, 0, 0);
  k64_kgfx_end(&l);
  k64_kgfx_run(&l);
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  zbuf = k64_mem_alloc(K64_ZONE_Z, 320 * 240 * 2, 64);
  k64_viewport_set(&vp, 320, 240);
  k64_raster_init(&rs, sky_recs, K64_ARRAY_LEN(sky_recs), sky_list, K64_ARRAY_LEN(sky_list), 0, 0, 320, 240);
  k64_heap_init_default(k64_mem_largest_free(K64_ZONE_HEAP));   // the level blob is ~2 MB
  u32 size = (u32)(level_end - level + 1) & ~1u;
  void *blob = k64_memalign(16, size);
  if (!blob) k64_panic("86: no memory for the level");
  k64_pi_read(blob, (u32)(uintptr_t)level, size);
  if (!k64_bsp_load(&bsp, blob)) k64_panic("86: bad level");
  if (K64_BSP_LIST_WORDS(&bsp) + 32 > K64_ARRAY_LEN(list_buf)) k64_panic("86: list too small");
  k64_font_t font;
  if (!k64_font_from_blob(&font, lato12)) k64_panic("86: bad font");
  k64_font_set_shadow(1, 1, 0x000000C0);

  // player 1 start
  k64_vec3_t pos = { 0.f, 0.f, 0.f };
  float ang = 0.f;
  for (u32 i = 0; i < bsp.hdr->nthings; i++)
    if (bsp.things[i].type == 1) {
      pos.x = bsp.things[i].x;
      pos.y = bsp.things[i].y;
      ang = bsp.things[i].angle * (K64_PI / 180.f);
      break;
    }
  pos.z = k64_bsp_sector_at(&bsp, pos.x, pos.y)->floor;
  k64_printf("[86_bsp] %u lines, %u sectors, %u leaves, %u clusters, %u materials; start %d,%d\n",
             bsp.hdr->nlines, bsp.hdr->nsectors, bsp.hdr->nleaves, bsp.world.hdr->nsectors,
             bsp.world.hdr->nmats, (int)pos.x, (int)pos.y);

  float vz = 0.f, wander = 0.f;
  bool touched = false;
  u32 rsp_us = 0, worst_us = 0;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll();
    const k64_pad_t *pad = &k64_pads[0];
    if (pad->held || pad->x > 20 || pad->x < -20 || pad->y > 20 || pad->y < -20) touched = true;
    float fwd = 0.f, side = 0.f, turn = 0.f;
    if (touched) {
      fwd = pad->y / 80.f;
      turn = -pad->x / 80.f * 0.06f;
      if (pad->held & K64_PAD_CLEFT) side -= 1.f;
      if (pad->held & K64_PAD_CRIGHT) side += 1.f;
      if (pad->held & K64_PAD_Z) { fwd *= 2.f; side *= 2.f; }
    } else {                                // wander: walk, turn away from what blocks
      fwd = 0.6f;
      turn = 0.012f * k64_sinf(wander);
      wander += 0.013f;
    }
    ang += turn;
    float speed = 8.f;
    float dx = (k64_cosf(ang) * fwd + k64_sinf(ang) * side) * speed;
    float dy = (k64_sinf(ang) * fwd - k64_cosf(ang) * side) * speed;
    k64_bsp_contact_t hit;
    float ox = pos.x, oy = pos.y;
    k64_bsp_move(&bsp, &pos, dx, dy, &player, &hit);
    k64_bsp_cross(&bsp, ox, oy, pos.x, pos.y);
    if (touched ? (pad->pressed & K64_PAD_B) != 0 : hit.blocked)
      if (k64_bsp_use(&bsp, pos.x, pos.y, ang, 64.f)) k64_printf("[86_bsp] f%u use\n", frame);
    if (!touched && hit.blocked) ang += 0.09f;
    k64_bsp_tick(&bsp, pos.x, pos.y);
    if (pos.z > hit.floor) {                // gravity
      vz -= 1.f;
      pos.z += vz;
      if (pos.z <= hit.floor) { pos.z = hit.floor; vz = 0.f; }
    } else {
      pos.z += (hit.floor - pos.z) * 0.5f;  // steps up smoothly
      vz = 0.f;
    }

    const k64_surface_t *fb = k64_display_acquire();
    u32 t0 = k64_count();
    draw_level(fb, pos, ang, k64_rgba16(90, 110, 150, 255), frame);
    u32 st = k64_kgfx_wait();
    k64_tex_tmem_forget();
    rsp_us = K64_US(k64_count() - t0);
    if (rsp_us > worst_us) worst_us = rsp_us;
    k64_ui_begin();
    if (st) k64_printf("[86_bsp] kgfx status %x\n", st);
    k64_font_printf(&font, 8, 8, 0xFFFFFFFF, "clusters %u+%u / %u  draws %u  loads %u", bsp.nnear, bsp.nfar,
                    bsp.world.hdr->nsectors, bsp.world.ndrawn + bsp.lod.ndrawn, bsp.world.nloads + bsp.lod.nloads);
    k64_font_printf(&font, 8, 22, 0xFFE040FF, "3d %u.%u ms  leaf %u  walk %u  things %u", rsp_us / 1000, rsp_us / 100 % 10,
                    bsp.leaf, bsp.nleaves_seen, bsp.nthings_drawn);
    k64_rdp_wait_idle();
    k64_display_show(fb);
    if ((frame & 63) == 63) {
      k64_printf("[86_bsp] f%u pos %d,%d,%d leaf %u pvs %u near %u far %u draws %u loads %u 3d %u us (worst %u)\n",
                 frame, (int)pos.x, (int)pos.y, (int)pos.z, bsp.leaf, bsp.world.npvs, bsp.nnear, bsp.nfar,
                 bsp.world.ndrawn + bsp.lod.ndrawn, bsp.world.nloads + bsp.lod.nloads, rsp_us, worst_us);
      worst_us = 0;
    }
  }
}
