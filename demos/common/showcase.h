// Shared quality / performance layer of the 1xx showcase demos: an options menu (L), presets
// (performance / quality / custom), an FPS meter, the kpost chain (motion blur, bloom, colour
// grade) with a vignette, and the reflection map for car paint and glass (kgfx TEXGEN sphere
// map rebuilt each frame from the sky, the sun and the street lights).
//
//   k64_display_init(&(k64_display_cfg_t){ ..., .buffers = 3 });   // menu "Buffers": double / triple
//   sc_init(SC_REFLECT | SC_FLARE | SC_MBLUR | SC_BLOOM | SC_GRADE | SC_VIGNETTE, W, H);
//   loop (pipelined: frame N's CPU work runs while the RSP / RDP draw N-1, see GETTING-STARTED):
//     sc_frame();                                        // measures sc.dt, sc.fps; applies "Buffers"
//     const k64_pad_t *pad = sc_pad(&k64_pads[0]);       // zeroed while the menu is open
//     ... update, sc_env_update(&view_mtx, &sky, lamps) when SC_REFLECT is on ...
//     if (prev_fb) { k64_kgfx_wait();                    // finish frame N-1:
//       sc_post(prev_fb);                                // post chain into it + vignette; attached
//       ... flare (if sc_on(SC_FLARE)), HUD ...
//       sc_overlay();                                    // FPS line + menu, last
//       k64_rdp_wait_idle(); k64_display_show(prev_fb); }
//     fb = k64_display_acquire();
//     k64_rdp_attach(..., sc_target(fb), zbuf);           // off-screen when a post effect is on
//     ... build and kick frame N's 3D list, no wait; prev_fb = fb ...
//
// A display inited with 3 buffers gets a "Buffers" row (triple by default); with 2 it has none.
//
// Time of day and weather from the menu: after the demo's own hour / weather input,
// sc_world(&hour, &wx) holds a fixed hour when one is chosen and applies a weather choice.
//
// Paint with reflections: sc_env_mat(&m, flags, 0x707070) builds a material on the map whose
// combiner adds the reflection (TEX x PRIM) to the lit colour; bind it with a texgen block per
// object (k64_kgfx_texgen_set(&tg, &(view x model), SC_ENV, SC_ENV); k64_kgfx_texgen(l, &tg)).
#pragma once
#include <k64/k64.h>
#include <k64/mat.h>
#include <k64/fx/sky.h>
#include <k64/fx/weather.h>

enum {
  SC_REFLECT  = 1,     // env-mapped car paint / glass
  SC_FLARE    = 2,     // lens flare
  SC_MBLUR    = 4,     // kpost MIX with the previous frame
  SC_BLOOM    = 8,     // kpost bright pass + blur at 1/4 size, glow added back
  SC_GRADE    = 16,    // kpost colour grade
  SC_VIGNETTE = 32,    // RDP vignette
  SC_BUMP     = 64,    // emboss bump materials (k64_mat_init_emboss)
  SC_FX_ALL   = 63,
  SC_POSTFX   = SC_MBLUR | SC_BLOOM | SC_GRADE,
};
enum { SC_PERF, SC_QUALITY, SC_CUSTOM };
#define SC_ENV 32      // reflection map size (texels)

typedef struct {
  u32 fx, avail;       // effects on / offered by the demo
  u8 preset;
  bool menu, panel, show_fps;  // panel: an sc_panel window drawn this frame; show_fps: all telemetry (FPS box + the demo's PASS / timing lines)
  int ov_y;            // top of the FPS box (default 4), clear of the demo's HUD
  u8 sel;
  u8 music;             // music level from the menu: 0 off, 1 low, 2 high (showcase_music.h)
  u8 triple;            // menu "Buffers": 0 double, 1 triple (only with a 3-buffer display)
  u8 cap;               // menu "Cap": 1 = a frame every 2 fields (k64_display_set_min_fields), 0 = off
  u8 time_sel;          // 0 = auto (the demo's cycle), else index into the fixed hours
  s8 wx_sel;            // -1 = random, else K64_WX_*
  bool wx_dirty;        // weather choice not applied yet
  float dt, fps;       // measured frame time (s, clamped 1/60 .. 1/15) and smoothed FPS
  u32 frame_us, cpu_us, rsp_us, post_us;   // cpu / rsp: set by the demo
  // post tuning, set by the demo each frame (defaults from sc_init)
  float mblur;         // 0..1 motion blur strength
  float sat, contrast, bright;
  u32 tint;            // 0xRRGGBBxx
  u8 bloom_thr;
  u16 bloom_gain;
  // internals
  u16 *scene, *glow, *small0, *small1;
  const u16 *prev;
  bool drew_offscreen;
  u32 last_count;
  u32 w, h;
  k64_tex_t env;
  u16 *env_px;
} sc_t;
extern sc_t sc;

void sc_init(u32 avail, u32 w, u32 h);
K64_INLINE bool sc_on(u32 fx) { return (sc.fx & fx) != 0; }
void sc_set_preset(u32 preset);
// Top of the frame: frame time -> sc.dt / sc.fps.
void sc_frame(void);
// Demo-specific menu row after the weather: `n` values named by vals[], current index in *val
// (the demo reads *val each frame). Up to SC_MAX_ITEMS rows, call after sc_init.
#define SC_MAX_ITEMS 5   // one taken by sc_init for "Buffers" when the display has 3
void sc_item(const char *name, const char *const *vals, u8 n, u8 *val);
// L opens / closes the menu (D-pad up / down select, left / right / A change, B or L close).
// Returns the pad the game should read: a zeroed one while the menu is open.
const k64_pad_t *sc_pad(const k64_pad_t *pad);
// Overlay window for menus: dims the whole screen, draws an opaque framed panel with a title
// bar; returns the y of the first content line. sc_panel_sel highlights the row at y.
int sc_panel(int x0, int y0, int x1, int y1, const char *title);
void sc_panel_sel(int x0, int x1, int y);
// Buffer the scene is drawn into: the off-screen scene when a post effect is on, else fb.
u16 *sc_target(const k64_surface_t *fb);
// After the scene (kgfx_wait done): the kpost chain from the scene into fb (when drawn
// off-screen), then the vignette. Leaves fb attached without Z, modes forgotten.
void sc_post(const k64_surface_t *fb);
// Menu time / weather onto the demo's hour (0..24) and weather state.
void sc_world(float *hour, k64_weather_t *wx);
// FPS line (top right) and the menu; last, after the HUD.
void sc_overlay(void);

// Rebuilds the sphere map for this view (view matrix: world -> view) from the sky colours, the
// key light (sun / moon) glint and, scaled by `lamps` 0..1, warm street lights below the horizon.
void sc_env_update(const k64_mat4_t *view, const k64_sky_t *sky, float lamps);
// Material on the map: K64_MAT_* flags (FOG for opaque paint, XLU for glass); the combiner is
// lit colour + map x refl (0xRRGGBB00 strength). Needs a texgen block before the vertices.
void sc_env_mat(k64_mat_t *m, u32 flags, u32 refl);
