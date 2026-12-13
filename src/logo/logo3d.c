// kestrel64-sdk — boot logo: a stormy canyon at dusk. The Kestrel64 bird stands on a monolith
// as the flat label silhouette; a lightning bolt lights the world up, the bird turns into the
// textured 3D model, flies a loop through the stone arches in the rain, comes back, hovers,
// lands in the logo pose while the clouds part, and the title rises out of the ground.
//
// The 3D variant (k64_logo3d_play): ROMs opt in with k64_add_rom(... LOGO3D) or -DK64_LOGO_3D=ON;
// the default boot logo is the 2D one (logo2d.c). crt0 runs it through k64_logo_play().
// START, A or B skips to the fade-out. Everything the logo allocates is given back:
// main() starts with the memory zones as k64_runtime_init() left them, the AI stopped.
//
// Content: src/logo/blender/kestrel.py (bird: mesh, textures, skeleton, clips) and scene.py
// (canyon set, extruded title, 60 Hz flight + camera track), committed as src/logo/assets/.
// The build bakes the glTFs with k64bake.py model and the track with track2bin.py, and keeps
// them in ROM (.rom): they are DMA'd to the heap here and freed with it. Sound (rain, wind,
// thunder) is synthesized at start, no samples in ROM.
#include <k64/k64.h>
#include <k64/logo.h>
#include <k64/model.h>
#include <k64/fx/sky.h>
#include <k64/fx/glow.h>
#include <k64/fx/flare.h>
#include <k64/fx/weather.h>
#include <k64/sfx.h>

#define W 320
#define H 240
#define NEAR 0.1f
#define FAR 160.f
#define CS 16.f                   // models: clip space scaled up (w precision, as demo 105)
#define UNIT 64.f                 // sky, glows, rain: model units per metre
#define HOURS 17.2f               // dusk: sun ~16 degrees up (rotated onto the track's sun)
#define SKIP_FADE 0.4f            // seconds
#define ARATE 22050
#define AFRAMES 1472              // ~67 ms per AI buffer: room for a slow frame
#define THUNDER_S 3.2f
#define LOOP_N 4096               // rain / wind noise loops

// ---- the baked data (ROM addresses) ------------------------------------------------------------
extern const u8 logo_bird[], logo_bird_end[], logo_set[], logo_set_end[];
extern const u8 logo_title[], logo_title_end[], logo_track[], logo_track_end[];

// track2bin.py layout
typedef struct { float p[3], q[4], e[3], a[3], fov, cf, clip, env[7]; } logo_frame_t;
typedef struct {
  char magic[4];
  u32 nframes, fps, nclips;
  char clip[8][12];
  float sun[3], wind[3], rest[3], relief[4][3], bird_scale, clip_fps;
  logo_frame_t f[];
} logo_track_t;
enum { E_FLAT, E_INFLATE, E_WORLD, E_TITLE, E_SWEEP, E_FADE, E_DUST };

// ---- the storm script (seconds) ----------------------------------------------------------------
// t: flash start; delay: thunder after the flash; k: strength (also the loudness); far: muffled
// over: drawn over the rock (through the haze) when the shot has no sky to show it in
typedef struct { float t, delay, k, far, side; bool over; } bolt_t;
static const bolt_t bolts[] = {
  { 0.80f, 0.05f, 1.00f, 0.0f,  0.70f, true  },   // close: lights the world up
  { 3.25f, 0.90f, 0.55f, 0.8f, -0.55f, false },   // far, in the loop
  { 5.05f, 0.35f, 0.85f, 0.2f,  0.25f, true  },   // over the arches
};
#define NBOLT K64_ARRAY_LEN(bolts)
#define BOLT_PTS 22

static const u8 SIL[3] = { 244, 238, 228 };      // the label colour
static const u8 BG[3] = { 10, 11, 16 };          // before the world: almost black

// ---- state -------------------------------------------------------------------------------------
static k64_viewport_t vp K64_ALIGN(16), vp_u K64_ALIGN(16);
static k64_mtxfx_t mtx_sky K64_ALIGN(16), mtx_world K64_ALIGN(16);
static u64 veil_bg[8] K64_ALIGN(16), veil_fade[8] K64_ALIGN(16);
static u64 list_buf[1536] K64_ALIGN(16);
static k64_model_t bird, set, title;
static float upm_bird, upm_set, upm_title;
static int clip_of[8];
static k64_sky_t sky;
static k64_glow_t glow, glow_a;            // additive; alpha-blended (bolts over the bright sky)
static k64_glow_batch_t glows, bolt_glows, bolt_over;   // bolts in the sky; over the rock
static k64_flare_t flare;
static k64_weather_t wx;
static k64_vec3_t bolt_pt[NBOLT][BOLT_PTS];
static bool bolt_made[NBOLT];

// audio
static s16 *thunder, *rain_loop, *wind_loop;
static u32 thunder_n;
typedef struct { u32 pos; float vol, lp, y; bool on; } tvoice_t;
static tvoice_t tv[NBOLT];
static u32 rain_pos, wind_pos;
static float rain_y, wind_y, wind_ph;
static bool thunder_started[NBOLT];
static u32 rng = 0x2545F491u;

static float maxf(float a, float b) { return a > b ? a : b; }
static float sat(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
static float smooth(float x) { x = sat(x); return x * x * (3 - 2 * x); }
static float lerpf(float a, float b, float t) { return a + (b - a) * t; }
static u8 mix8(float a, float b, float t) {
  float v = a + (b - a) * t;
  return (u8)(v < 0 ? 0 : v > 255 ? 255 : v + 0.5f);
}
static u32 rgba(float r, float g, float b, float a) {
  return (u32)mix8(0, 255, r) << 24 | (u32)mix8(0, 255, g) << 16 | (u32)mix8(0, 255, b) << 8 | mix8(0, 255, a);
}
static float frand(void) {                       // -1..1
  rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
  return (float)(s32)rng * (1.f / 2147483648.f);
}
#define V3(x, y, z) ((k64_vec3_t){ (x), (y), (z) })

// ---- loading -----------------------------------------------------------------------------------
static void *rom_load(const u8 *a, const u8 *b) {
  u32 n = ((u32)(b - a) + 15) & ~15u;
  void *p = k64_mem_alloc(K64_ZONE_HEAP, n, 16);
  k64_pi_read(p, (u32)a, n);
  return p;
}

// Model units per metre: the baker scales the root so the model fills +-4096 units.
static float model_upm(const k64_model_t *m) {
  const float *c = m->root->m[0];
  return k64_sqrtf(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
}

static void load_model(k64_model_t *m, float *upm, const u8 *a, const u8 *b, const k64_model_matmode_t *mode) {
  void *blob = rom_load(a, b);
  K64_ASSERT(k64_model_load(m, blob));
  k64_model_set_matmode(m, mode);
  k64_model_pose(m, 0.f);                        // bind pose (the bird is posed per frame)
  *upm = model_upm(m);
}

// ---- sound -------------------------------------------------------------------------------------
// Thunder: a sharp crack (white noise, 40 ms decay) over a rumble (brown noise through two
// low-pass poles) shaped by a few swells of random size, the way the sound of a long bolt
// arrives from its parts at different distances.
static void synth_thunder(void) {
  thunder_n = (u32)(ARATE * THUNDER_S);
  thunder = k64_mem_alloc(K64_ZONE_HEAP, (thunder_n + 1) * 2, 16);
  enum { NSW = 6 };
  float sw_t[NSW], sw_a[NSW], sw_d[NSW], sw_e[NSW] = { 0 };
  for (int k = 0; k < NSW; k++) {
    sw_t[k] = k == 0 ? 0.02f : 0.1f + 0.35f * k + 0.12f * frand();
    sw_a[k] = k == 0 ? 1.f : 0.75f - 0.1f * k + 0.2f * frand();
    // per-sample decay: e-folding over 0.25..0.6 s
    float tau = (0.42f + 0.17f * frand()) * ARATE;
    sw_d[k] = 1.f - 1.f / tau;
  }
  float crack = 1.f, cd = 1.f - 1.f / (0.04f * ARATE);
  float br = 0, l1 = 0, l2 = 0, hp = 0, prev = 0;
  float tail = 1.f;
  for (u32 i = 0; i < thunder_n; i++) {
    float t = (float)i / ARATE, wn = frand();
    br = br * 0.996f + wn * 0.08f;               // brown-ish
    l1 += (br - l1) * 0.12f;
    l2 += (l1 - l2) * 0.12f;
    float env = 0;
    for (int k = 0; k < NSW; k++) {
      if (t >= sw_t[k]) {
        float att = (t - sw_t[k]) / 0.07f;
        sw_e[k] = att < 1 ? sw_a[k] * att : sw_e[k] * sw_d[k];
        env += sw_e[k];
      }
    }
    // crack: high-passed noise
    hp = wn - prev; prev = wn;
    float s = hp * crack * 0.55f + l2 * env * 3.2f;
    crack *= cd;
    if (t > THUNDER_S - 0.4f) tail = sat((THUNDER_S - t) / 0.4f);
    s *= tail;
    float v = s * 22000.f;
    thunder[i] = (s16)(v > 32767 ? 32767 : v < -32767 ? -32767 : v);
  }
  thunder[thunder_n] = 0;
}

static void synth_loops(void) {
  rain_loop = k64_mem_alloc(K64_ZONE_HEAP, (LOOP_N + 1) * 2, 16);
  wind_loop = k64_mem_alloc(K64_ZONE_HEAP, (LOOP_N + 1) * 2, 16);
  k64_sfx_noise(rain_loop, LOOP_N, 0.75f, 7000, 0x51u);
  k64_sfx_noise(wind_loop, LOOP_N, 0.10f, 14000, 0x77u);
}

// Fills every AI buffer that has room. rain / wind / master: 0..1.
static void audio_fill(float rain, float wind, float master) {
  s16 *b;
  while ((b = k64_audio_next())) {
    for (u32 k = 0; k < AFRAMES; k++) {
      float r = rain_loop[rain_pos] * rain * 0.6f;
      if (++rain_pos == LOOP_N) rain_pos = 0;
      rain_y += (r - rain_y) * 0.5f;
      // wind: slow gusts
      wind_ph += 1.f / ARATE;
      float g = 0.55f + 0.45f * k64_sinf(wind_ph * 1.7f) * k64_sinf(wind_ph * 0.63f + 1.f);
      float wv = wind_loop[wind_pos] * wind * g;
      if (++wind_pos == LOOP_N) wind_pos = 0;
      wind_y += (wv - wind_y) * 0.2f;
      float l = rain_y + wind_y * 0.8f, rr = rain_y * 0.8f + wind_y;
      for (u32 v = 0; v < NBOLT; v++) {
        tvoice_t *t = &tv[v];
        if (!t->on) continue;
        float x = thunder[t->pos] * t->vol;
        t->y += (x - t->y) * t->lp;                // distance muffles
        l += t->y; rr += t->y;
        if (++t->pos >= thunder_n) t->on = false;
      }
      l *= master; rr *= master;
      b[2 * k] = (s16)(l > 32767 ? 32767 : l < -32767 ? -32767 : l);
      b[2 * k + 1] = (s16)(rr > 32767 ? 32767 : rr < -32767 ? -32767 : rr);
    }
    k64_dcache_writeback(b, AFRAMES * 4);
    k64_audio_submit(b);
  }
}

// ---- lightning ---------------------------------------------------------------------------------
// Brightness of bolt i at time t: a double flicker, then a fading glow.
static float flash_of(const bolt_t *b, float t) {
  float d = t - b->t;
  if (d < 0) return 0;
  float f = d < 0.06f ? 1.f : d < 0.13f ? 0.2f : d < 0.21f ? 0.9f : 0.9f * (1 - (d - 0.21f) / 0.4f);
  return f < 0 ? 0 : f * b->k;
}

// The bolt's path: a jagged line from the clouds down past the rim of the canyon, in the
// strip of sky the camera sees when it strikes (top of the screen down to below the cliff
// tops: it is drawn right after the sky, so the rock painted later covers its lower part).
static void make_bolt(u32 i, k64_vec3_t eye, k64_vec3_t at, float fov) {
  k64_vec3_t f = k64_vec3_normalize(V3(at.x - eye.x, at.y - eye.y, at.z - eye.z));
  k64_vec3_t s = k64_vec3_normalize(V3(-f.z, 0, f.x));
  k64_vec3_t u = V3(s.y * f.z - s.z * f.y, s.z * f.x - s.x * f.z, s.x * f.y - s.y * f.x);
  if (u.y < 0) u = V3(-u.x, -u.y, -u.z);
  float d = 60.f + 20.f * bolts[i].far, ty = k64_sinf(fov * 0.5f) / k64_cosf(fov * 0.5f) * d, tx = ty * W / H;
  float x = 0, z = 0;
  for (u32 k = 0; k < BOLT_PTS; k++) {
    float v = 1.15f - 1.6f * (float)k / (BOLT_PTS - 1);     // screen height: above the top down to -0.45
    float h = bolts[i].side * tx * 0.8f;
    bolt_pt[i][k] = V3(eye.x + f.x * d + s.x * (h + x) + u.x * v * ty, eye.y + f.y * d + u.y * v * ty,
                       eye.z + f.z * d + s.z * (h + x) + u.z * v * ty + z);
    x = x * 0.7f + 5.f * frand(); z += 2.f * frand();    // zig-zag about the strike line
  }
  bolt_made[i] = true;
}

// ---- matrices ----------------------------------------------------------------------------------
// out = vp x T(p) x Ry x S(sc), the rotation given by cos / sin.
static void place(k64_mat4_t *out, const k64_mat4_t *viewproj, k64_vec3_t p, float c, float s, float sc) {
  k64_mat4_t w;
  k64_mat4_identity(&w);
  w.m[0][0] = c * sc; w.m[0][2] = -s * sc;
  w.m[1][1] = sc;
  w.m[2][0] = s * sc; w.m[2][2] = c * sc;
  w.m[3][0] = p.x; w.m[3][1] = p.y; w.m[3][2] = p.z;
  k64_mat4_mul(out, viewproj, &w);
}

static void scale_all(k64_mat4_t *m, float k) {
  for (int c = 0; c < 4; c++)
    for (int r = 0; r < 4; r++) m->m[c][r] *= k;
}

// world = T(p) R(q) S(s) S(1 / upm)
static void model_world(k64_mat4_t *out, k64_vec3_t p, k64_quat_t q, k64_vec3_t s, float upm) {
  k64_mat4_from_trs(out, p, q, V3(s.x / upm, s.y / upm, s.z / upm));
}

// Full-screen rectangle in PRIM colour, alpha-blended, no depth; then PRIM back to `restore`
// (the bird's silhouette colour).
static void veil_cmds(u64 *o, u32 c, u32 restore) {
  o[0] = k64_rdpc_sync_pipe();
  o[1] = k64_rdpc_other_modes(K64_OM_1C_XLU);
  o[2] = k64_rdpc_combine(K64_CC_PRIM);
  o[3] = k64_rdpc_prim_color(c, 0, 0);
  o[4] = k64_rdpc_fill_rect(0, 0, W * 4, H * 4);
  o[5] = k64_rdpc_sync_pipe();
  o[6] = k64_rdpc_prim_color(restore, 0, 0);
  o[7] = k64_rdpc_sync_pipe();
}

// ---- play --------------------------------------------------------------------------------------
void k64_logo3d_play(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2,
                                         .dither_filter = true });
  k64_rdp_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);
  k64_viewport_set(&vp, W, H);
  k64_viewport_wnorm(&vp, NEAR, FAR);
  k64_viewport_set(&vp_u, W, H);
  k64_viewport_wnorm(&vp_u, NEAR * CS, FAR * CS);
  k64_dcache_writeback(&vp, sizeof vp);
  k64_dcache_writeback(&vp_u, sizeof vp_u);

  // models: the set and title fogged; the bird 2-cycle, cycle 1 mixes in the label silhouette
  // (PRIM colour) by PRIM alpha
  k64_model_matmode_t fogm, birdm;
  k64_model_matmode_default(&fogm);
  fogm.om = K64_OM_1C_FOG_SHADE | K64_OM_ZBUF | K64_OM_PERSP_TEX | K64_OM_SAMPLE_BILINEAR;
  fogm.cc_tex = K64_CC_FOG_TEX_SHADE;
  fogm.cc_flat = K64_CC_FOG_SHADE;
  k64_model_matmode_default(&birdm);
  birdm.om = K64_OM_BASE | K64_OM_CYCLE_2 |
             K64_OM_BLEND(K64_BL_IN, K64_BL_A_IN, K64_BL_IN, K64_BL_B_1MA, K64_BL_IN, K64_BL_A_IN, K64_BL_IN, K64_BL_B_1MA) |
             K64_OM_ZBUF | K64_OM_PERSP_TEX | K64_OM_SAMPLE_BILINEAR;
  birdm.cc_tex = K64_CC(CC_TEX0, CC_ZERO, CC_SHADE, CC_D_ZERO, CA_ZERO, CA_ZERO, CA_ZERO, CA_ONE,
                        CC_PRIM, CC_COMB, CC_PRIM_A, CC_COMB, CA_ZERO, CA_ZERO, CA_ZERO, CA_ONE);
  birdm.cc_flat = K64_CC(CC_ZERO, CC_ZERO, CC_C_ZERO, CC_SHADE, CA_ZERO, CA_ZERO, CA_ZERO, CA_ONE,
                         CC_PRIM, CC_COMB, CC_PRIM_A, CC_COMB, CA_ZERO, CA_ZERO, CA_ZERO, CA_ONE);
  load_model(&set, &upm_set, logo_set, logo_set_end, &fogm);
  load_model(&title, &upm_title, logo_title, logo_title_end, &fogm);
  load_model(&bird, &upm_bird, logo_bird, logo_bird_end, &birdm);
  const logo_track_t *tr = rom_load(logo_track, logo_track_end);
  for (u32 k = 0; k < 8; k++) {
    int c = k < tr->nclips ? k64_model_clip_find(&bird, tr->clip[k]) : -1;
    clip_of[k] = c < 0 ? 0 : c;
  }
  k64_printf("[logo] %u frames, upm bird %d set %d title %d, %u clips\n", tr->nframes, (int)upm_bird,
             (int)upm_set, (int)upm_title, k64_model_clip_count(&bird));

  k64_sky_init(&sky, UNIT, 100.f, 60);
  k64_glow_init(&glow, UNIT);
  glow_a = glow;
  k64_glow_set_alpha(&glow_a, true);
  k64_glow_batch_init(&glows, 32);
  k64_glow_batch_init(&bolt_glows, NBOLT * (BOLT_PTS * 5 + 1));
  k64_glow_batch_init(&bolt_over, NBOLT * (BOLT_PTS * 5 + 1));
  k64_weather_init(&wx, UNIT, 500, 0xC0FFEEu);
  k64_weather_set(&wx, K64_WX_STORM, true);
  // the sky's sun turned onto the track's (the direction the set was lit with in Blender)
  k64_sky_update(&sky, HOURS, &wx.cur);
  float hs = k64_sqrtf(sky.sun.x * sky.sun.x + sky.sun.z * sky.sun.z);
  float ht = k64_sqrtf(tr->sun[0] * tr->sun[0] + tr->sun[2] * tr->sun[2]);
  float sx = sky.sun.x / hs, sz = sky.sun.z / hs, tx = tr->sun[0] / ht, tz = tr->sun[2] / ht;
  const float yc = sx * tx + sz * tz, ys = sz * tx - sx * tz;
#define ROT(d) V3(yc * (d).x + ys * (d).z, (d).y, -ys * (d).x + yc * (d).z)

  synth_thunder();
  synth_loops();
  k64_audio_init(ARATE, AFRAMES);

  // the animation runs on the count clock: frame = seconds x 60
  u32 start = k64_count(), prev = start;
  float skip_at = -1;
  k64_mat4_t viewproj;
  bool have_prev = false;
  for (;;) {
    u32 now = k64_count();
    float t = (float)(u32)(now - start) / K64_COUNT_HZ, dt = (float)(u32)(now - prev) / K64_COUNT_HZ;
    prev = now;
    u32 f = (u32)(t * tr->fps);
    if (f >= tr->nframes) break;
    const logo_frame_t *fr = &tr->f[f];
    float fade = fr->env[E_FADE];
    if (skip_at >= 0) {
      float k = 1 - (t - skip_at) / SKIP_FADE;
      if (k <= 0) break;
      if (k < fade) fade = k;
    }
    float world = fr->env[E_WORLD];
    k64_pad_poll_start();

    // ---- storm: clouds part after the landing, the rain stops
    float clear = smooth((t - 7.0f) / 1.4f);
    float flash = 0;
    for (u32 i = 0; i < NBOLT; i++) flash = maxf(flash, flash_of(&bolts[i], t));
    k64_vec3_t eye = V3(fr->e[0], fr->e[1], fr->e[2]), at = V3(fr->a[0], fr->a[1], fr->a[2]);
    for (u32 i = 0; i < NBOLT; i++) {
      if (!bolt_made[i] && t >= bolts[i].t) make_bolt(i, eye, at, fr->fov * (K64_PI / 180.f));
      if (!thunder_started[i] && t >= bolts[i].t + bolts[i].delay) {
        thunder_started[i] = true;
        tv[i] = (tvoice_t){ 0, bolts[i].k, 0.9f - 0.75f * bolts[i].far, 0, true };
      }
    }
    k64_weather_update(&wx, dt, eye);
    wx.cur.overcast = lerpf(1.f, 0.3f, clear);
    wx.cur.rain = lerpf(0.85f, 0.f, smooth((t - 6.6f) / 1.2f));
    wx.cur.storm = 0;
    wx.cur.flash = flash;
    wx.cur.fog = lerpf(0.25f, 0.f, clear);
    k64_sky_update(&sky, HOURS, &wx.cur);

    // ---- lights (world): sun (key), sky fill, the lightning from the bolt's direction
    k64_vec3_t key = ROT(sky.key_dir), fill = ROT(sky.fill_dir);
    k64_vec3_t bl = V3(0.3f, 1.f, -0.4f);
    for (u32 i = 0; i < NBOLT; i++)
      if (bolt_made[i] && flash_of(&bolts[i], t) > 0)
        bl = k64_vec3_normalize(V3(bolt_pt[i][0].x - at.x, 25.f, bolt_pt[i][0].z - at.z));
    // the storm keeps the canyon dim and blue; the sun gets through as the clouds part
    float lk = 0.35f + 0.65f * clear, dim = lerpf(0.42f, 1.f, clear);
    k64_kgfx_light_t lt[3] = {
      { key, mix8(0, sky.key[0], lk), mix8(0, sky.key[1], lk), mix8(0, sky.key[2], lk) },
      { fill, mix8(0, mix8(sky.fill[0], 90, 0.4f), dim), mix8(0, mix8(sky.fill[1], 100, 0.4f), dim),
        mix8(0, mix8(sky.fill[2], 140, 0.4f), dim) },
      { bl, mix8(0, 235, flash), mix8(0, 240, flash), mix8(0, 255, flash) },
    };
    u8 ar = mix8(sky.amb[0] * lerpf(0.5f, 1.f, clear), 200, flash * 0.3f),
       ag = mix8(sky.amb[1] * lerpf(0.55f, 1.f, clear), 205, flash * 0.3f),
       ab = mix8(sky.amb[2] * lerpf(0.7f, 1.f, clear), 230, flash * 0.3f);
    // before the world fades in, a lightning flash shows it for an instant
    world = maxf(world, flash * 0.9f);

    // ---- camera
    k64_mat4_t proj, view;
    k64_mat4_perspective(&proj, fr->fov * (K64_PI / 180.f), (float)W / H, NEAR, FAR);
    k64_mat4_lookat(&view, eye, at, V3(0, 1, 0));
    k64_mat4_mul(&viewproj, &proj, &view);
    k64_mat4_t vpcs = viewproj;
    scale_all(&vpcs, CS);

    // ---- the frame's buffers: the previous list is done (we wait every frame)
    k64_mat4_t wm;
    model_world(&wm, V3(0, 0, 0), k64_quat_identity(), V3(1, 1, 1), upm_set);
    k64_model_prepare(&set, &vpcs, &wm, lt, 3, ar, ag, ab);
    // the title rises out of the ground
    model_world(&wm, V3(0, -0.75f * (1 - fr->env[E_TITLE]), 0), k64_quat_identity(), V3(1, 1, 1), upm_title);
    k64_model_prepare(&title, &vpcs, &wm, lt, 3, ar, ag, ab);
    u32 ci = (u32)fr->clip;
    k64_model_pose_clip(&bird, (u32)clip_of[ci < 8 ? ci : 0], fr->cf);
    float bs = tr->bird_scale, inf = maxf(fr->env[E_INFLATE], 0.04f);
    k64_quat_t bq = { fr->q[1], fr->q[2], fr->q[3], fr->q[0] };
    model_world(&wm, V3(fr->p[0], fr->p[1], fr->p[2]), bq, V3(bs, bs, bs * inf), upm_bird);
    k64_model_prepare(&bird, &vpcs, &wm, lt, 3, ar, ag, ab);

    // sky around the eye, turned onto the track's sun; glows and rain in world metres x UNIT
    k64_mat4_t skym, worldm;
    place(&skym, &viewproj, eye, yc, ys, 1.f / UNIT);
    k64_mtx_to_fixed(&mtx_sky, &skym);
    k64_sky_stars_scale(&sky, &skym, &vp);
    place(&worldm, &viewproj, V3(0, 0, 0), 1, 0, 1.f / UNIT);
    k64_mtx_to_fixed(&mtx_world, &worldm);
    k64_dcache_writeback(&mtx_sky, sizeof mtx_sky);
    k64_dcache_writeback(&mtx_world, sizeof mtx_world);

    k64_glow_batch_clear(&glows);
    k64_glow_batch_clear(&bolt_glows);
    k64_glow_batch_clear(&bolt_over);
    bool any_over = false;
    for (u32 i = 0; i < NBOLT; i++) {
      float fl = flash_of(&bolts[i], t);
      k64_glow_batch_t *bb = bolts[i].over ? &bolt_over : &bolt_glows;
      if (!bolt_made[i] || fl <= 0.01f) continue;
      any_over |= bolts[i].over;
      for (u32 k = 0; k + 1 < BOLT_PTS; k++) {
        // a chain of soft dots close enough to merge into one jagged line (~10 px wide)
        k64_vec3_t a = bolt_pt[i][k], b = bolt_pt[i][k + 1];
        for (u32 j = 0; j < 5; j++) {
          float s = (float)j / 5;
          k64_glow_add(bb, &glow, V3(lerpf(a.x, b.x, s), lerpf(a.y, b.y, s), lerpf(a.z, b.z, s)), 2.6f,
                       rgba(0.9f, 0.93f, 1.f, fl), K64_GLOW_SOFT);
        }
      }
      k64_glow_add(bb, &glow, bolt_pt[i][0], 22.f, rgba(0.6f, 0.65f, 0.8f, fl * 0.6f), K64_GLOW_SOFT);
    }
    // landing dust: a ring of soft puffs spreading from the bird's feet
    float dust_t = t - 7.62f;
    if (dust_t > 0 && dust_t < 0.8f) {
      float r = 0.2f + dust_t * 0.9f, a = (1 - dust_t / 0.8f) * 0.45f;
      for (int k = 0; k < 10; k++) {
        float ang = k * (2 * K64_PI / 10);
        k64_glow_add(&glows, &glow, V3(tr->rest[0] + r * k64_cosf(ang), tr->rest[1] - 0.18f, tr->rest[2] + r * k64_sinf(ang)),
                     0.18f + dust_t * 0.2f, rgba(0.7f, 0.62f, 0.5f, a), K64_GLOW_SOFT);
      }
    }
    // a glint runs along the title once it is up
    float sw = fr->env[E_SWEEP];
    if (sw > 0 && sw < 1)
      k64_glow_add(&glows, &glow, V3(lerpf(-1.35f, 1.35f, sw), 0.40f, 1.32f), 0.22f,
                   rgba(1.f, 0.95f, 0.8f, k64_sinf(sw * K64_PI)), K64_GLOW_STAR);

    // fog: the storm haze; before the world is lit, everything is fogged into the dark
    int f0, f1;
    k64_weather_fog(&wx, 16.f, 60.f, &f0, &f1);
    float fs = (float)f0 * world, fe = maxf((float)f1 * world, 0.6f);
    u8 fogc[3];
    for (int k = 0; k < 3; k++) fogc[k] = mix8(BG[k], sky.fog[k], world);
    u32 silc = (u32)SIL[0] << 24 | (u32)SIL[1] << 16 | (u32)SIL[2] << 8 | mix8(0, 255, fr->env[E_FLAT]);
    veil_cmds(veil_bg, (u32)BG[0] << 24 | (u32)BG[1] << 16 | (u32)BG[2] << 8 | mix8(255, 0, world), silc);
    veil_cmds(veil_fade, mix8(255, 0, fade), silc);
    k64_dcache_writeback(veil_bg, sizeof veil_bg);
    k64_dcache_writeback(veil_fade, sizeof veil_fade);

    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
    k64_rdp_clear(k64_rgba16(BG[0], BG[1], BG[2], 255) * 0x10001u, true);
    k64_rdp_set_fog_color((u32)fogc[0] << 24 | (u32)fogc[1] << 16 | (u32)fogc[2] << 8 | 0xFF);
    k64_rdp_set_prim_color(silc);

    k64_kgfx_list_t l;
    k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
    k64_kgfx_viewport(&l, &vp);
    if (world > 0.01f) {
      k64_kgfx_mtx(&l, &mtx_sky);
      k64_sky_draw(&l, &sky);
    }
    if (world < 0.99f) k64_kgfx_rdp(&l, veil_bg, sizeof veil_bg);
    // the bolts: over the (veiled) sky, so the first strike shows in the dark; the rock drawn
    // next covers their lower part
    k64_kgfx_mtx(&l, &mtx_world);
    k64_glow_draw(&l, &glow_a, &bolt_glows, &worldm, &vp, false);
    k64_kgfx_viewport(&l, &vp_u);
    k64_kgfx_fog(&l, (s32)(fs * CS), (s32)(fe * CS));
    k64_model_draw_mats(&l, &set, 0);
    k64_model_draw_mats(&l, &title, 0);
    k64_kgfx_fog_off(&l);
    if (any_over) {                           // a strike seen through the haze, over the rock
      k64_kgfx_viewport(&l, &vp);
      k64_kgfx_mtx(&l, &mtx_world);
      k64_glow_draw(&l, &glow_a, &bolt_over, &worldm, &vp, false);
      k64_kgfx_viewport(&l, &vp_u);
    }
    k64_model_draw_mats(&l, &bird, 0);
    k64_kgfx_viewport(&l, &vp);
    k64_kgfx_mtx(&l, &mtx_world);
    if (world > 0.01f) k64_weather_draw(&l, &wx, &glow, &worldm, &vp);
    k64_glow_draw(&l, &glow, &glows, &worldm, &vp, true);
    if (fade < 0.999f) k64_kgfx_rdp(&l, veil_fade, sizeof veil_fade);
    k64_kgfx_end(&l);
    k64_kgfx_run(&l);
    u32 st = k64_kgfx_wait();
    if (st) k64_printf("[logo] kgfx status %x\n", st);
    k64_rmode_forget();
    k64_tex_tmem_forget();
    k64_flare_draw(&flare, &glow, world * (1 - wx.cur.overcast) * fade, W, H);
    k64_tex_tmem_forget();
    k64_rmode_forget();

    float master = fade;
    audio_fill(wx.cur.rain, lerpf(0.9f, 0.35f, clear), master);
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    k64_display_show(fb);
    // the depth just drawn tells the flare whether the sun is hidden
    k64_flare_update(&flare, &viewproj, ROT(sky.sun), have_prev ? zbuf : 0, W, H, dt);
    have_prev = true;
    if (skip_at < 0 && (k64_pads[0].pressed & (K64_PAD_START | K64_PAD_A | K64_PAD_B))) skip_at = t;
  }
#undef ROT
  k64_rdp_wait_idle();
  k64_audio_stop();
  // forget the TMEM textures and RDP modes (the next user sets its own), then give the zones back
  k64_tex_tmem_forget();
  k64_rmode_forget();
  k64_mem_init();
}
