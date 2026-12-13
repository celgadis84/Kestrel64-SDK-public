// Shared quality / performance layer of the 1xx showcase demos (see showcase.h).
#include "showcase.h"
#include <k64/post.h>
#include <k64/rdpmode.h>
#include <k64/fx/screen.h>

sc_t sc;

static const char *const fx_name[7] = { "Reflections", "Lens flare", "Motion blur", "Bloom", "Colour grade",
                                        "Vignette", "Bump mapping" };
static const char *const preset_name[3] = { "PERFORMANCE", "QUALITY", "CUSTOM" };
// demo items (sc_item) sit after the weather
static struct { const char *name; const char *const *vals; u8 n; u8 *val; } xitem[SC_MAX_ITEMS];
static u32 nx;
#define NITEM (12 + nx)  // preset, time, weather, demo items, 7 effects, music, telemetry
#define IFX (3 + nx)     // first effect item
static const char *const time_name[5] = { "AUTO", "DAWN", "NOON", "DUSK", "NIGHT" };
static const float time_hour[5] = { 0.f, 6.5f, 12.f, 19.2f, 23.f };

static float clampf_(float x, float a, float b) { return x < a ? a : x > b ? b : x; }

void sc_init(u32 avail, u32 w, u32 h) {
  sc.avail = avail;
  sc.w = w;
  sc.h = h;
  sc.show_fps = false;   // no telemetry until turned on in the menu
  sc.wx_sel = -1;
  sc.music = 1;
  sc.ov_y = 4;
  sc.dt = 1.f / 30;
  sc.fps = 30.f;
  sc.mblur = 0.35f;
  sc.sat = 1.15f;
  sc.contrast = 1.08f;
  sc.bright = 0.f;
  sc.tint = 0xFFFFFFFF;
  sc.bloom_thr = 180;
  sc.bloom_gain = 640;
  if (avail & SC_POSTFX) {
    sc.scene = k64_mem_alloc(K64_ZONE_HEAP, w * h * 2, 64);
    K64_ASSERT(sc.scene);
  }
  if (avail & SC_BLOOM) {
    sc.glow = k64_mem_alloc(K64_ZONE_HEAP, w * h * 2, 64);
    sc.small0 = k64_mem_alloc(K64_ZONE_HEAP, w * h / 8, 64);
    sc.small1 = k64_mem_alloc(K64_ZONE_HEAP, w * h / 8, 64);
    K64_ASSERT(sc.glow && sc.small0 && sc.small1);
  }
  sc.env_px = k64_mem_alloc(K64_ZONE_TEX, SC_ENV * SC_ENV * 2, 16);
  K64_ASSERT(sc.env_px);
  __builtin_memset(sc.env_px, 0, SC_ENV * SC_ENV * 2);
  k64_dcache_writeback(sc.env_px, SC_ENV * SC_ENV * 2);
  sc.env = (k64_tex_t){ .width = SC_ENV, .height = SC_ENV, .fmt = K64_FMT_RGBA, .siz = K64_SIZ_16,
                        .line_bytes = SC_ENV * 2, .tmem_line = SC_ENV * 2 / 8, .pixels = sc.env_px };
  // A display inited with 3 buffers gets a "Buffers" row: triple by default (a frame that misses a
  // field does not wait for the next vblank, and the next frame can be cleared and built while the
  // RDP still draws the last one: k64_display_next), double on request.
  if (k64_display_allocated() >= 3) {
    static const char *const buf_name[2] = { "DOUBLE", "TRIPLE" };
    sc_item("Buffers", buf_name, 2, &sc.triple);
    sc.triple = 1;
    k64_display_set_buffers(3);
  }
  // "Cap": one frame every 2 fields by default (an even 30 fps instead of 30..60 swings)
  static const char *const cap_name[2] = { "OFF", "30" };
  sc_item("Cap", cap_name, 2, &sc.cap);
  sc.cap = 1;
  sc_set_preset(SC_PERF);   // effects off at boot (motion blur etc. cost frame time); L menu turns them on
  sc.last_count = k64_count();
}

void sc_set_preset(u32 preset) {
  sc.preset = (u8)preset;
  if (preset == SC_PERF) sc.fx = 0;
  else if (preset == SC_QUALITY) sc.fx = sc.avail;
}

void sc_frame(void) {
  u32 now = k64_count();
  u32 us = K64_US(now - sc.last_count);
  sc.last_count = now;
  if (k64_display_allocated() >= 3) k64_display_set_buffers(2 + sc.triple);   // applied by the next show
  k64_display_set_min_fields(sc.cap ? 2 : 1);
  sc.frame_us = us;
  float t = (float)us * 1e-6f;
  sc.dt = clampf_(t, 1.f / 60, 1.f / 15);
  if (t > 1e-4f) sc.fps += (1.f / t - sc.fps) * 0.1f;
}

void sc_item(const char *name, const char *const *vals, u8 n, u8 *val) {
  if (nx >= SC_MAX_ITEMS || !n) return;
  xitem[nx].name = name;
  xitem[nx].vals = vals;
  xitem[nx].n = n;
  xitem[nx].val = val;
  nx++;
}

const k64_pad_t *sc_pad(const k64_pad_t *pad) {
  static k64_pad_t none;
  if (!sc.menu) {
    if (!(pad->pressed & K64_PAD_L)) return pad;
    sc.menu = true;
    return &none;
  }
  u16 p = pad->pressed;
  if (p & (K64_PAD_L | K64_PAD_B | K64_PAD_START)) { sc.menu = false; return &none; }
  if (p & K64_PAD_UP) sc.sel = (u8)((sc.sel + NITEM - 1) % NITEM);
  if (p & K64_PAD_DOWN) sc.sel = (u8)((sc.sel + 1) % NITEM);
  int dir = (p & K64_PAD_RIGHT) || (p & K64_PAD_A) ? 1 : (p & K64_PAD_LEFT) ? -1 : 0;
  if (dir) {
    if (sc.sel == 0) sc_set_preset(sc.preset == SC_QUALITY ? SC_PERF : SC_QUALITY);   // custom = by toggling
    else if (sc.sel == 1) sc.time_sel = (u8)((sc.time_sel + 5 + dir) % 5);
    else if (sc.sel == 2) {
      int n = K64_WX_COUNT + 1;   // random + each type
      sc.wx_sel = (s8)((sc.wx_sel + 1 + n + dir) % n - 1);
      sc.wx_dirty = true;
    } else if (sc.sel < IFX) {
      u32 k = sc.sel - 3u;
      *xitem[k].val = (u8)((*xitem[k].val + xitem[k].n + dir) % xitem[k].n);
    } else if (sc.sel == NITEM - 1) sc.show_fps = !sc.show_fps;
    else if (sc.sel == NITEM - 2) sc.music = (u8)((sc.music + 3 + dir) % 3);
    else {
      u32 bit = 1u << (sc.sel - IFX);
      if (sc.avail & bit) {
        sc.fx ^= bit;
        sc.preset = sc.fx == 0 ? SC_PERF : sc.fx == sc.avail ? SC_QUALITY : SC_CUSTOM;
      }
    }
  }
  return &none;
}

u16 *sc_target(const k64_surface_t *fb) {
  sc.drew_offscreen = sc.scene && (sc.fx & SC_POSTFX);
  return sc.drew_offscreen ? sc.scene : fb->pixels;
}

void sc_post(const k64_surface_t *fb) {
  u32 w = sc.w, h = sc.h;
  u32 t0 = k64_count();
  if (sc.drew_offscreen) {
    k64_rdp_wait_idle();
    k64_rmode_forget();
    k64_tex_tmem_forget();
    k64_post_t fin = { .src = sc.scene, .dst = fb->pixels, .w = (u16)w, .h = (u16)h };
    if (sc.fx & SC_BLOOM) {
      k64_post_t bp = { .ops = K64_POST_BLUR | K64_POST_BRIGHT, .src = sc.small0, .dst = sc.small1, .w = (u16)(w / 4),
                        .h = (u16)(h / 4), .blur_base = 32767, .bright_thr = sc.bloom_thr, .bright_gain = sc.bloom_gain };
      k64_post_t bb = { .ops = K64_POST_BLUR, .src = sc.small1, .dst = sc.small0, .w = (u16)(w / 4), .h = (u16)(h / 4),
                        .blur_base = 32767 };
      k64_post_down4(sc.small0, sc.scene, w, h);
      k64_rdp_wait_idle();
      k64_post_run(&bp, 0, bp.h);
      k64_post_wait();
      k64_post_run(&bb, 0, bb.h);
      k64_post_wait();
      k64_post_up4(sc.glow, sc.small0, w / 4, h / 4);
      k64_rdp_wait_idle();
      fin.ops |= K64_POST_GLOW;
      fin.glow = sc.glow;
    }
    if (sc.fx & SC_GRADE) {
      fin.ops |= K64_POST_GRADE;
      k64_post_grade_set(&fin, sc.sat, sc.contrast, sc.bright, sc.tint);
    }
    s16 mix = (s16)(clampf_(sc.mblur, 0.f, 1.f) * 24000.f);
    if ((sc.fx & SC_MBLUR) && sc.prev && sc.prev != fb->pixels && mix > 400) {
      fin.ops |= K64_POST_MIX;
      fin.prev = sc.prev;
      fin.mix = mix;
    }
    k64_post_run(&fin, 0, h);
    k64_post_wait();
    k64_rmode_forget();
    k64_tex_tmem_forget();
  }
  sc.prev = fb->pixels;
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, w, h, fb->pixels, NULL);
  if (sc.fx & SC_VIGNETTE) {
    k64_screen_vignette(w, h, 0x000000B0);
    k64_rmode_forget();
    k64_tex_tmem_forget();
  }
  sc.post_us = K64_US(k64_count() - t0);
}

void sc_world(float *hour, k64_weather_t *wx) {
  if (sc.time_sel) *hour = time_hour[sc.time_sel];
  if (sc.wx_dirty) {
    sc.wx_dirty = false;
    wx->random = sc.wx_sel < 0;
    if (sc.wx_sel >= 0) k64_weather_set(wx, (u32)sc.wx_sel, false);
  }
}

int sc_panel(int x0, int y0, int x1, int y1, const char *title) {
  k64_rdp_set_other_modes(K64_OM_1C_XLU);
  k64_rdp_set_combine(K64_CC_PRIM);
  sc.panel = true;
  k64_rdp_set_prim_color(0x000000A0);                 // dim the game behind
  k64_rdp_fill_rect(0, 0, (int)sc.w, (int)sc.h);
  k64_rdp_set_prim_color(0x00000080);                 // drop shadow
  k64_rdp_fill_rect(x0 + 4, y0 + 4, x1 + 4, y1 + 4);
  k64_rdp_set_prim_color(0x6A9CE0FF);                 // frame
  k64_rdp_fill_rect(x0 - 1, y0 - 1, x1 + 1, y1 + 1);
  k64_rdp_set_prim_color(0x0B111DFF);                 // body
  k64_rdp_fill_rect(x0, y0, x1, y1);
  k64_rdp_set_prim_color(0x1E3E72FF);                 // title bar
  k64_rdp_fill_rect(x0, y0, x1, y0 + 16);
  k64_rdp_set_prim_color(0x6A9CE0FF);
  k64_rdp_fill_rect(x0, y0 + 16, x1, y0 + 17);
  k64_rmode_forget();
  k64_text_printf(x0 + 8, y0 + 4, 0xFFE040FF, "%s", title);
  return y0 + 22;
}

void sc_panel_sel(int x0, int x1, int y) {
  k64_rdp_set_other_modes(K64_OM_1C_XLU);
  k64_rdp_set_combine(K64_CC_PRIM);
  k64_rdp_set_prim_color(0x3C6EC0FF);
  k64_rdp_fill_rect(x0 + 2, y - 2, x1 - 2, y + 9);
  k64_rmode_forget();
}

void sc_overlay(void) {
  bool panel = sc.panel;
  sc.panel = false;
  if (sc.show_fps && !sc.menu && !panel) {
    k64_rdp_set_other_modes(K64_OM_1C_XLU);
    k64_rdp_set_combine(K64_CC_PRIM);
    k64_rdp_set_prim_color(0x00000090);
    k64_rdp_fill_rect((int)sc.w - 164, sc.ov_y, (int)sc.w - 4, sc.ov_y + 34);
    k64_rmode_forget();
    int f10 = (int)(sc.fps * 10.f + 0.5f);
    u32 col = sc.fps > 27.f ? 0x80FF80FF : sc.fps > 18.f ? 0xFFE040FF : 0xFF6040FF;
    k64_text_printf((int)sc.w - 160, sc.ov_y + 2, col, "%3d.%d FPS %s", f10 / 10, f10 % 10, sc.preset == SC_PERF ? "PERF" : sc.preset == SC_QUALITY ? "QUAL" : "CUST");
    k64_text_printf((int)sc.w - 160, sc.ov_y + 12, 0xC0E0FFFF, "cpu %2u.%u rsp %2u.%u", sc.cpu_us / 1000, sc.cpu_us / 100 % 10,
                    sc.rsp_us / 1000, sc.rsp_us / 100 % 10);
    k64_text_printf((int)sc.w - 160, sc.ov_y + 22, 0xC0E0FFFF, "post %2u.%u ms L:menu", sc.post_us / 1000, sc.post_us / 100 % 10);
  }
  if (!sc.menu) return;
  int ph = 22 + NITEM * 12 + 16;
  int x0 = (int)sc.w / 2 - 92, y0 = ((int)sc.h - ph) / 2;
  int yc = sc_panel(x0, y0, x0 + 184, y0 + ph, "GRAPHICS OPTIONS");
  sc_panel_sel(x0, x0 + 184, yc + sc.sel * 12);
  for (int i = 0; i < NITEM; i++) {
    int y = yc + i * 12;
    if (i == 0) {
      k64_text_printf(x0 + 8, y, 0xFFFFFFFF, "Mode");
      k64_text_printf(x0 + 96, y, 0x80E0FFFF, "%s", preset_name[sc.preset]);
    } else if (i == 1) {
      k64_text_printf(x0 + 8, y, 0xFFFFFFFF, "Time of day");
      k64_text_printf(x0 + 116, y, 0x80E0FFFF, "%s", time_name[sc.time_sel]);
    } else if (i == 2) {
      k64_text_printf(x0 + 8, y, 0xFFFFFFFF, "Weather");
      k64_text_printf(x0 + 116, y, 0x80E0FFFF, "%s", sc.wx_sel < 0 ? "RANDOM" : k64_wx_names[sc.wx_sel]);
    } else if (i < (int)IFX) {
      u32 k = (u32)i - 3u;
      k64_text_printf(x0 + 8, y, 0xFFFFFFFF, "%s", xitem[k].name);
      k64_text_printf(x0 + 116, y, 0x80E0FFFF, "%s", xitem[k].vals[*xitem[k].val]);
    } else if (i == NITEM - 1) {
      k64_text_printf(x0 + 8, y, 0xFFFFFFFF, "Telemetry");
      k64_text_printf(x0 + 132, y, sc.show_fps ? 0x80FF80FF : 0xA0A0A0FF, sc.show_fps ? "ON" : "OFF");
    } else if (i == NITEM - 2) {
      static const char *const music_name[3] = { "OFF", "LOW", "HIGH" };
      k64_text_printf(x0 + 8, y, 0xFFFFFFFF, "Music");
      k64_text_printf(x0 + 132, y, sc.music ? 0x80FF80FF : 0xA0A0A0FF, "%s", music_name[sc.music]);
    } else {
      u32 bit = 1u << (i - IFX);
      bool av = (sc.avail & bit) != 0;
      k64_text_printf(x0 + 8, y, av ? 0xFFFFFFFF : 0x707070FF, "%s", fx_name[i - IFX]);
      k64_text_printf(x0 + 132, y, !av ? 0x707070FF : (sc.fx & bit) ? 0x80FF80FF : 0xA0A0A0FF,
                      !av ? "n/a" : (sc.fx & bit) ? "ON" : "OFF");
    }
  }
  k64_text_printf(x0 + 8, yc + NITEM * 12 + 4, 0x8090A8FF, "dpad: select/change  L: close");
}

// ---- reflection map ------------------------------------------------------------------------------
static float lerpf(float a, float b, float t) { return a + (b - a) * t; }

void sc_env_update(const k64_mat4_t *v, const k64_sky_t *s, float lamps) {
  // view rows (world -> view): right, up, back; a view-space direction r goes to world as
  // r.x right + r.y up + r.z back
  k64_vec3_t rt = { v->m[0][0], v->m[1][0], v->m[2][0] };
  k64_vec3_t up = { v->m[0][1], v->m[1][1], v->m[2][1] };
  k64_vec3_t bk = { v->m[0][2], v->m[1][2], v->m[2][2] };
  k64_vec3_t key = s->key_dir;
  float hr = s->horizon[0], hg = s->horizon[1], hb = s->horizon[2];
  float zr = s->zenith[0], zg = s->zenith[1], zb = s->zenith[2];
  float kr = s->key[0], kg = s->key[1], kb = s->key[2];
  float gr = s->fog[0] * 0.30f + 10.f, gg = s->fog[1] * 0.30f + 10.f, gb = s->fog[2] * 0.30f + 12.f;
  for (int y = 0; y < SC_ENV; y++)
    for (int x = 0; x < SC_ENV; x++) {
      float nx = (x + 0.5f) / (SC_ENV / 2) - 1, ny = 1 - (y + 0.5f) / (SC_ENV / 2);
      float r2 = nx * nx + ny * ny;
      if (r2 > 1.f) { float k = 1.f / k64_sqrtf(r2); nx *= k; ny *= k; r2 = 1.f; }
      float nz = k64_sqrtf(1.f - r2);
      // reflect the view ray (0, 0, -1) about n
      float rx = 2.f * nz * nx, ry = 2.f * nz * ny, rz = 2.f * nz * nz - 1.f;
      k64_vec3_t d = { rx * rt.x + ry * up.x + rz * bk.x, rx * rt.y + ry * up.y + rz * bk.y,
                       rx * rt.z + ry * up.z + rz * bk.z };
      float r, g, b;
      if (d.y >= 0.f) {
        float t = k64_sqrtf(d.y);
        r = lerpf(hr, zr, t); g = lerpf(hg, zg, t); b = lerpf(hb, zb, t);
      } else {
        float t = clampf_(-d.y * 4.f, 0.f, 1.f);
        r = lerpf(hr * 0.6f, gr, t); g = lerpf(hg * 0.6f, gg, t); b = lerpf(hb * 0.6f, gb, t);
        if (lamps > 0.01f && d.y > -0.25f) {               // street lights along the horizon
          int ax = (int)((d.x + 2.f) * 11.f), az = (int)((d.z + 2.f) * 11.f);
          if (((ax * 7 + az * 13) & 3) == 0) {
            float k = lamps * (1.f - -d.y * 4.f) * 230.f;
            r += k; g += k * 0.72f; b += k * 0.38f;
          }
        }
      }
      float c = d.x * key.x + d.y * key.y + d.z * key.z;   // sun / moon glint
      if (c > 0.f) {
        float c2 = c * c, c4 = c2 * c2, c8 = c4 * c4, c32 = c8 * c8;
        c32 *= c32;
        float k = c4 * 0.25f + c32 * 2.5f;
        r += kr * k; g += kg * k; b += kb * k;
      }
      int ir = (int)r, ig = (int)g, ib = (int)b;
      sc.env_px[y * SC_ENV + x] = k64_rgba16(ir > 255 ? 255 : ir, ig > 255 ? 255 : ig, ib > 255 ? 255 : ib, 255);
    }
  k64_dcache_writeback(sc.env_px, SC_ENV * SC_ENV * 2);
}

void sc_env_mat(k64_mat_t *m, u32 flags, u32 refl) {
  k64_mat_init(m, &sc.env, flags & ~K64_MAT_WRAP);
  u64 cc;
  if (flags & (K64_MAT_XLU | K64_MAT_ADD))
    cc = K64_CC_1CYC(CC_TEX0, CC_ZERO, CC_PRIM, CC_SHADE, CA_ZERO, CA_ZERO, CA_ZERO, CA_SHADE);
  else if (flags & K64_MAT_FOG)
    cc = K64_CC(CC_TEX0, CC_ZERO, CC_PRIM, CC_SHADE, CA_ZERO, CA_ZERO, CA_ZERO, CA_ONE,
                CC_ZERO, CC_ZERO, CC_C_ZERO, CC_COMB, CA_ZERO, CA_ZERO, CA_ZERO, CA_COMB);
  else
    cc = K64_CC_1CYC(CC_TEX0, CC_ZERO, CC_PRIM, CC_SHADE, CA_ZERO, CA_ZERO, CA_ZERO, CA_ONE);
  K64_ASSERT(m->n + 1 <= K64_MAT_WORDS);
  m->rdp[m->n - 1] = k64_rdpc_combine(cc);
  m->rdp[m->n++] = k64_rdpc_prim_color(refl | 0xFF, 0, 0);
  m->cull |= K64_KGFX_TEXGEN;
  k64_dcache_writeback(m, sizeof *m);
}
