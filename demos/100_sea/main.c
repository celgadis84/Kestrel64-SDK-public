// Demo 100 — sea showcase "Tide Runners": two tracks on the same sea, picked from the menu.
//
// LIGHTHOUSE BAY (realistic): three powerboats race around a lighthouse island through eight buoy
// gates. Gerstner sea (k64/fx/water.h) with wave groups (k64_water_chaos: sets of big waves between
// quieter water, never the same size twice) that the boats ride (height, pitch and roll from the
// water height query, and they jump off steep crests), own textured speedboat models
// (make_boat.py -> boat_*.glb, baked with `k64bake.py model --materials`, drawn by k64/model.h),
// sky with time of day and weather (k64/fx/sky.h, weather.h). DAY CYCLE races start in the
// afternoon and run through the sunset into the night: clouds gather at dusk, rain after dark, a
// storm with lightning and thunder deep in the night, and the sea builds with it. At night the
// buoys blink, the boats carry running lights and the lighthouse sweeps its beam (k64/fx/glow.h).
// Foam wakes that spread and fade behind every hull, bow spray, rooster tails, droplets on hard
// turns and landings, wind lines (k64/fx/wind.h). Dashboard: a round speed dial of lit segments
// with a red zone, big digits and a boost column.
//
// TOON VOYAGE (cel shaded): a sailing yacht (blender/make_yacht.py -> yacht_mesh.h) on a toon sea
// (k64_water_toon), everything inked (k64/fx/toon.h). The wind veers and gusts; the yacht sails by
// its polar (dead inside ~22 degrees of the wind, fastest on a beam / broad reach), heels and swings
// its boom; the HUD has a compass tape, a wind arrow relative to the bow, wind and boat speed and
// the point of sail. Not a race: six flags to work before sunset. Cyan flags are fishing grounds
// (R casts the net; hold A to haul and keep the line tension in the green band: slack lets fish
// out, too tight tears the net), gold flags are sunken treasure (R drops the hook; A when the
// cursor crosses the gold window, three times, each faster). Three beach islands (sand, palms,
// rocks) with surf breaking round them: fronts of foam that come in, thicken as they break and run
// up the sand; run the yacht ashore to comb the beach for shells. The swell follows the wind
// (gusts build it). A logbook card rates the voyage.
//
// Sound mixed on the RSP (k64/audio.h) in the same kgfx list as the graphics: engines with stereo
// position and boost pitch, hull water, wind in the rigging, rain, thunder, splashes, countdown
// beeps, gate / catch chimes, net and winch; music (demos/common/music, own songs): sea theme on the
// title, techno for the race, a calm tune for the voyage.
//
// Controls, powerboats: stick steers, A throttle, B brake / reverse, R boost (meter: gates, big
// jumps and time fill it), Z chase / TV camera, C up / down sea state (calm .. storm), C left
// weather, D-pad left / right time of day. Sailing: stick rudder, A sheets in, B backs the sails,
// R casts the net / drops the hook at a flag, Z camera. Both: START pause, L options menu
// (demos/common/showcase.h: presets, post effects, fixed hour, weather, music, FPS / telemetry;
// here also sea state, wind lines, rival difficulty and double / triple buffering).
//
// Front end (../common/front.h): title screen over the attract scene (a powerboat race and a toon
// regatta take turns), SELECT TRACK menu: LIGHTHOUSE BAY (QUICK RACE with boat, sea state, weather,
// hour or day cycle, laps, rivals; CHAMPIONSHIP of three races, points 10 / 6 / 3; TIME TRIAL;
// FREE ROAM) and TOON VOYAGE (SET SAIL, FREE SAIL, yacht, length, how to play); options, controls
// and credits; a card ends every race and voyage.
//
// Free modes, to look at the scenery: FREE ROAM is the bay with no rivals, laps, gate marks or
// end; FREE SAIL is the voyage with no sunset clock and no logbook: the flags, the minigames and
// the beaches stay. Their pause menu (START) has extra rows: TIME (dawn, noon, dusk, night),
// WEATHER, SEA (bay only) and CAMERA, changed with left / right while the scene stays visible
// behind the panel. The C buttons orbit the camera round the boat (left / right turn, up / down
// raise and lower); Z switches between the chase camera and the SUN VIEW: the eye low on the water
// behind the boat, looking at the sun (the moon at night), to show the glitter path and the
// Fresnel reflection of the sky.
//
// Display: 320x240 with the VI antialias and dither filters on.
//
// Self-test (CPU): throttle accelerates to a top speed, the stick turns the right way, the island
// pushes boats out, a boat dropped above the water flies and lands, passing the gates in order
// counts a lap, the AI finds its way round the course, the engine and water voices make sound;
// on the first frame the sea and the player boat (red hatch / stripe, white hull) are on screen.
#include <k64/k64.h>
#include <k64/camera.h>
#include <k64/frustum.h>
#include <k64/geo.h>
#include <k64/mat.h>
#include <k64/fx.h>
#include <k64/model.h>
#include <k64/audio.h>
#include <k64/sfx.h>
#include <k64/tri.h>
#include "../common/showcase.h"
#include "../common/showcase_music.h"
#include "../common/front.h"

extern const u8 song[], race[], calm[];   // demos/common/music: sea.mid (title), race.mid, calm.mid

#define W        320
#define H        240
#define UNIT     64.f                      // model units per metre
#define NEAR     0.5f
#define FAR      320.f
#define SEA_R    260.f
#define FOG0     130
#define FOG1     255
#define NRACER   3
#define NGATE    8
#define NBUOY    (NGATE * 2)
#define COURSE_X 78.f                      // course ellipse half axes, metres
#define COURSE_Z 48.f
#define GATE_W   6.5f                      // gate half width
#define ISLAND_R 17.f
#define ARENA_R  190.f
#define NWAKE    54                        // per boat
#define NSPRAY   112                       // mist puffs and droplets
#define CS       16.f                      // boats: clip space scaled up (w precision, small model units)
#define BOAT_LEN 6.2f                      // make_boat.py: bounds x -3.1 .. 3.1 m
#ifndef START_HOUR
#define START_HOUR 17.2f
#endif
#ifndef START_SEA
#define START_SEA 1
#endif

// audio
#define RATE     22050
#define FRAMES   1104                      // ~50 ms, multiple of 4
#define ENG_N    1024                      // engine loop (ENG_F firings)
#define ENG_F    16
#define NOISE_N  4096
#define SPL_N    6000
#define BEEP_N   2400                      // UI blip (pitched by the voice step)
#define CHIME_N  7000                      // two rising notes: gate, lap, catch
#define THUN_N   16384                     // thunder rumble (played slow)
#define WHO_N    8000                      // boost whoosh
#define MAXREC   (K64_MIXER_VOICES * ((FRAMES + 127) / 128) * 5 + (FRAMES + 127) / 128 + 1)

static k64_sky_t sky;
static k64_weather_t wx;
static k64_water_t sea;
static k64_glow_t glow;
static k64_glow_batch_t glows, rings;
static k64_glow_t ring_glow;               // glow atlas, alpha blended (additive wraps over the bright sky)
static k64_wind_t wind;
static k64_mat_t solid;
static k64_geo_t buoy_g, isle_g;
static k64_vtx_t buoy_v[4 * 40] K64_ALIGN(16), isle_v[4 * 90] K64_ALIGN(16);
static k64_mtxfx_t mtx_sky, mtx_sea, mtx_world, mtx_buoy[NBUOY] K64_ALIGN(16);
static k64_kgfx_lights_t lt_world, lt_buoy[NBUOY];
static k64_viewport_t vp K64_ALIGN(16), vp_u K64_ALIGN(16);
// boats: one baked model per racer colour (make_boat.py), each with its own copy of the blob
extern u8 boat_red[], boat_red_end[], boat_blue[], boat_blue_end[], boat_yellow[], boat_yellow_end[];
static k64_model_t boat_m[NRACER];
static u8 boat_idx[NRACER] = { 0, 1, 2 };   // model drawn by each racer slot
static float boat_upm;                     // model units per metre
#define LIST_N 16384
static u64 *list_buf;   // heap (not bss): bank 0 is full

// sailing track (cel shaded): the yacht modelled in Blender (blender/make_yacht.py -> yacht_mesh.h),
// one hull per colour, mainsail + boom as a rig that swings about the mast (two sets: belly to
// port / starboard), jib likewise
#include "yacht_mesh.h"
#define MAST_X   YACHT_MAST_X              // mast foot, metres ahead of the hull origin
#define SAIL_QH  YACHT_HULL_NQ             // quads: hull, cabin, keel, mast
#define SAIL_QM  YACHT_MAIN_NQ             // mainsail (both sides) + boom
#define SAIL_QJ  YACHT_JIB_NQ              // jib (both sides)
#define INK      0.06f                     // outline thickness, metres
static bool sail_mode;                     // false: powerboats (realistic), true: sailing (toon)
static k64_toon_t toon;
static k64_geo_t yacht_g[NRACER], main_g[NRACER][2], jib_g[2];
static k64_vtx_t yacht_v[NRACER][4 * SAIL_QH] K64_ALIGN(16), yacht_ink[NRACER][4 * SAIL_QH] K64_ALIGN(16);
static k64_vtx_t main_v[NRACER][2][4 * SAIL_QM] K64_ALIGN(16), jib_v[2][4 * SAIL_QJ] K64_ALIGN(16);
static k64_vtx_t buoy_ink[4 * 40] K64_ALIGN(16), isle_ink[4 * 90] K64_ALIGN(16);
static k64_mtxfx_t mtx_boat[NRACER] K64_ALIGN(16), mtx_rig[NRACER] K64_ALIGN(16);
static k64_kgfx_texgen_t tg_world, tg_buoy[NBUOY], tg_boat[NRACER], tg_rig[NRACER];
// true wind: heading it blows towards (k64_yaw_forward convention), mean and gusting speed (m/s)
static float wind_head = 0.9f, wind_base = 8.f, wind_ms = 8.f, wind_t;
// voyage props: spot markers (float + flag, one per kind), the ring of net corks (1 m radius,
// scaled by its matrix), the treasure chest and the jumping fish
#define NSPOT 6
#define NFISH 3
#define MARK_Q 28
static k64_geo_t mark_g[2], net_g, chest_g, fish_g;
static k64_vtx_t mark_v[2][4 * MARK_Q] K64_ALIGN(16), mark_ink[2][4 * MARK_Q] K64_ALIGN(16);
static k64_vtx_t net_v[4 * 60] K64_ALIGN(16), chest_v[4 * 20] K64_ALIGN(16), chest_ink[4 * 20] K64_ALIGN(16), fish_v[4 * 6] K64_ALIGN(16);
static k64_mtxfx_t mtx_spot[NSPOT] K64_ALIGN(16), mtx_fish[NFISH] K64_ALIGN(16), mtx_net K64_ALIGN(16), mtx_chest K64_ALIGN(16);
static k64_kgfx_texgen_t tg_spot[NSPOT], tg_fish[NFISH], tg_net, tg_chest;

static s16 eng_s[ENG_N + 1] K64_ALIGN(16), ai_s[ENG_N + 1] K64_ALIGN(16), noise_s[NOISE_N + 1] K64_ALIGN(16), splash_s[SPL_N + 1] K64_ALIGN(16);
static s16 beep_s[BEEP_N + 1] K64_ALIGN(16), chime_s[CHIME_N + 1] K64_ALIGN(16), thun_s[THUN_N + 1] K64_ALIGN(16), who_s[WHO_N + 1] K64_ALIGN(16);
// one-shot effects asked for by the game, played by audio_update
enum { SFX_COUNT, SFX_GO, SFX_GATE, SFX_LAP, SFX_BOOST, SFX_THUNDER, SFX_TICK, SFX_GOOD, SFX_BAD, SFX_CAST };
static u32 sfx_pend;
static void sfx(int id) { sfx_pend |= 1u << id; }
static k64_mixer_t mixer;
static k64_mixrec_t recs[MAXREC] K64_ALIGN(16);
static s16 test_buf[FRAMES * 2] K64_ALIGN(16);

#define V(x, y, z) ((k64_vec3_t){ x, y, z })
static float sat(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }
static float absf(float v) { return v < 0.f ? -v : v; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static u32 rgba(float r, float g, float b, float a) {
  return (u32)(sat(r) * 255.f) << 24 | (u32)(sat(g) * 255.f) << 16 | (u32)(sat(b) * 255.f) << 8 | (u32)(sat(a) * 255.f);
}
static k64_vec3_t add(k64_vec3_t a, k64_vec3_t b) { return V(a.x + b.x, a.y + b.y, a.z + b.z); }
static k64_vec3_t mul(k64_vec3_t a, float k) { return V(a.x * k, a.y * k, a.z * k); }
static k64_vec3_t sub(k64_vec3_t a, k64_vec3_t b) { return V(a.x - b.x, a.y - b.y, a.z - b.z); }
static float dot(k64_vec3_t a, k64_vec3_t b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static float wrap_pi(float a) {
  while (a > K64_PI) a -= 2.f * K64_PI;
  while (a < -K64_PI) a += 2.f * K64_PI;
  return a;
}
static u32 rng = 0x2468ACEu;
static float rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return (float)(rng & 0xFFFF) / 65536.f; }

// ---- models ------------------------------------------------------------------------------------
static void build_buoy(void) {
  k64_geo_t *g = &buoy_g;
  k64_geo_init(g, buoy_v, 40, UNIT);
  k64_geo_place(g, V(0, 0, 0), 0.f);
  k64_geo_color(g, 235, 90, 20);
  k64_geo_cyl(g, V(0, -0.6f, 0), 0.55f, 0.55f, 1.0f, 8, 0, 0, false);
  k64_geo_color(g, 245, 240, 230);
  k64_geo_cyl(g, V(0, 0.4f, 0), 0.55f, 0.1f, 1.0f, 8, 0, 0, false);
  k64_geo_color(g, 40, 40, 40);
  k64_geo_cyl(g, V(0, 1.4f, 0), 0.05f, 0.05f, 0.6f, 4, 0, 0, false);
  k64_dcache_writeback(buoy_v, sizeof buoy_v);
}

// Island: a rock cone sinking under the waves, a grassy top, a striped lighthouse.
static void build_island(void) {
  k64_geo_t *g = &isle_g;
  k64_geo_init(g, isle_v, 90, UNIT);
  k64_geo_place(g, V(0, 0, 0), 0.f);
  k64_geo_color(g, 120, 105, 90);
  k64_geo_cyl(g, V(0, -4.f, 0), ISLAND_R - 1.f, 9.f, 6.5f, 14, 0, 0, false);
  k64_geo_color(g, 96, 150, 70);
  k64_geo_cyl(g, V(0, 2.5f, 0), 9.f, 2.f, 2.2f, 14, 0, 0, true);
  k64_geo_color(g, 245, 245, 240);
  k64_geo_cyl(g, V(0, 4.5f, 0), 1.3f, 1.0f, 3.5f, 10, 0, 0, false);
  k64_geo_color(g, 200, 40, 40);
  k64_geo_cyl(g, V(0, 8.0f, 0), 1.0f, 0.85f, 3.0f, 10, 0, 0, false);
  k64_geo_color(g, 60, 60, 66);
  k64_geo_cyl(g, V(0, 11.f, 0), 1.1f, 0.2f, 1.2f, 10, 0, 0, true);
  k64_dcache_writeback(isle_v, sizeof isle_v);
}

// ---- course ------------------------------------------------------------------------------------
typedef struct { k64_vec3_t pos, ax, ay, az; } frame_t;   // placement: origin + basis (local x, y, z)
static k64_vec3_t gate_c[NGATE], gate_t[NGATE];            // centre, direction of travel
static frame_t buoy[NBUOY];
// Beach islands of the voyage: a sand slope into the water, a green mound, rocks and palms. The
// yacht can run ashore on them (shells = gold) and the surf breaks around them.
#define NBEACH   3
#define BEACH_R  12.5f                     // waterline radius of the model, metres (times the island scale)
#define BEACH_Q  220
static const struct { float x, z, yaw, k; const char *name; } beach_at[NBEACH] = {
  { -125.f, 95.f, 0.4f, 1.9f, "PALM KEY" }, { 120.f, 108.f, 2.1f, 1.5f, "SANDY CAY" }, { -60.f, -140.f, 4.f, 1.7f, "TURTLE ISLE" },
};
// Surf: rollers that come in round every island, grow as they shoal and break; the wash runs up
// the sand and slides back. The rollers of the nearest island are rebuilt every frame on the sea
// surface (island space); the wash is a ring model on the sand cone, placed by matrix.
#define NFRONT   3                         // fronts per island, one after another
#define SAND_K   (2.7f / 10.5f)            // slope of the sand cone
#define ROLL_SEG 24
#define ROLL_Q   (NFRONT * ROLL_SEG * 3)
#define WASH_Q   32
static k64_geo_t wash_g;
static k64_vtx_t roll_v[2][4 * ROLL_Q] K64_ALIGN(16), wash_v[4 * WASH_Q] K64_ALIGN(16);   // rollers: two buffers, the list in flight reads the other
static int roll_buf;
static u32 roll_nq;
static k64_mtxfx_t mtx_surf[NBEACH][NFRONT] K64_ALIGN(16), mtx_beach2[NBEACH] K64_ALIGN(16);
static k64_geo_t beach_g;
static k64_vtx_t beach_v[4 * BEACH_Q] K64_ALIGN(16), beach_ink[4 * BEACH_Q] K64_ALIGN(16);
static frame_t beach_f[NBEACH];
static k64_mtxfx_t mtx_beach[NBEACH] K64_ALIGN(16);
static k64_kgfx_texgen_t tg_beach[NBEACH];
static u8 beach_done[NBEACH];
static bool beach_on;                      // the islands exist (voyage only)
static float beach_msg_t, beach_near = 1e9f;   // landing message timer; metres to the nearest shore
static k64_vec3_t buoy_at[NBUOY];

static void build_course(void) {
  for (int i = 0; i < NGATE; i++) {
    float a = 2.f * K64_PI * (float)i / NGATE, s = k64_sinf(a), c = k64_cosf(a);
    // a little wobble so the course is not a perfect ellipse
    float k = 1.f + 0.12f * k64_sinf(3.f * a + 0.5f);
    gate_c[i] = V(COURSE_X * c * k, 0, COURSE_Z * s * k);
    gate_t[i] = k64_vec3_normalize(V(-COURSE_X * s, 0, COURSE_Z * c));
    k64_vec3_t side = V(-gate_t[i].z, 0, gate_t[i].x);
    buoy_at[i * 2] = add(gate_c[i], mul(side, -GATE_W));
    buoy_at[i * 2 + 1] = add(gate_c[i], mul(side, GATE_W));
  }
  for (int i = 0; i < NBUOY; i++) buoy[i] = (frame_t){ buoy_at[i], { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
}

// Water under a body of half length hl, half width hw heading along fwd at (x, z): mean height,
// pitch (bow up > 0) and roll (up vector leaning right > 0).
static float sample_water(float x, float z, k64_vec3_t fwd, float hl, float hw, float *pitch, float *roll) {
  k64_vec3_t side = V(-fwd.z, 0, fwd.x);
  float hb = k64_water_height(&sea, x + fwd.x * hl, z + fwd.z * hl, 0);
  float hs = k64_water_height(&sea, x - fwd.x * hl, z - fwd.z * hl, 0);
  float hp = k64_water_height(&sea, x + side.x * hw, z + side.z * hw, 0);
  float hn = k64_water_height(&sea, x - side.x * hw, z - side.z * hw, 0);
  *pitch = k64_atan2f(hb - hs, 2.f * hl);
  *roll = -k64_atan2f(hp - hn, 2.f * hw);
  return (hb + hs + hp + hn) * 0.25f;
}

// Basis from heading (k64_yaw_forward), pitch and roll.
static void make_frame(frame_t *f, float head, float pitch, float roll) {
  k64_vec3_t fwd = k64_yaw_forward(head), side = V(-fwd.z, 0, fwd.x);
  float sp = k64_sinf(pitch), cp = k64_cosf(pitch), sr = k64_sinf(roll), cr = k64_cosf(roll);
  f->ax = V(fwd.x * cp, sp, fwd.z * cp);
  k64_vec3_t ay0 = k64_vec3_normalize(k64_vec3_cross(side, f->ax));
  f->ay = k64_vec3_normalize(add(mul(ay0, cr), mul(side, sr)));
  f->az = k64_vec3_cross(f->ax, f->ay);
}

static k64_vec3_t frame_point(const frame_t *f, k64_vec3_t l) {
  return add(f->pos, add(mul(f->ax, l.x), add(mul(f->ay, l.y), mul(f->az, l.z))));
}

// ---- racers ------------------------------------------------------------------------------------
typedef struct {
  frame_t f;
  float head, speed, vy, pitch, roll, lean, thr;
  bool air, done;
  int gate, lap, place;
  float lap_t, best, total, splash;        // splash: landing speed of this frame (0: none)
  float boost;                             // boost meter 0..1 (gates, landings and time fill it)
  bool boosting;                           // burning boost this step
  float skill, line;                       // AI: throttle cap, lateral offset in the gates
  float boom;                              // sailing: rig angle about the mast (> 0: boom to port)
  int tack;                                // sailing AI: beating on this side of the wind (0: free)
  float tack_t;                            // sailing AI: seconds until it may tack again
  float wake_timer;
  struct { k64_vec3_t p, v; float age, size, life; } wake[NWAKE];
  u32 wake_next;
} racer_t;
static racer_t racer[NRACER];
static int laps = 3;
static bool rivals_on = true;              // false: time trial, the rival boats stay parked and hidden
static float progress(const racer_t *r);
// rivals (L menu): throttle scale per difficulty
static u8 difficulty = 1;
static const char *const diff_names[3] = { "EASY", "NORMAL", "HARD" };
static const float ai_diff[3] = { 0.82f, 0.92f, 1.f };
static const u8 racer_rgb[NRACER][3] = { { 230, 40, 40 }, { 40, 110, 230 }, { 250, 190, 30 } };

static void racer_reset(racer_t *r, int slot) {
  k64_vec3_t t = gate_t[0], side = V(-t.z, 0, t.x);
  k64_vec3_t p = add(add(gate_c[0], mul(t, 4.f)), mul(side, (float)(slot - 1) * 3.5f));
  float skill = r->skill, line = r->line;
  *r = (racer_t){ 0 };
  r->skill = skill;
  r->line = line;
  r->head = k64_atan2f(t.x, -t.z);
  r->f.pos = p;
  r->gate = 1;
  r->lap = 1;
  r->best = 1e9f;
  r->boost = 0.3f;
  make_frame(&r->f, r->head, 0.f, 0.f);
}

// Passing the next gate: within the gate width of its centre.
static void racer_gates(racer_t *r, float race_t) {
  k64_vec3_t c = gate_c[r->gate];
  float dx = r->f.pos.x - c.x, dz = r->f.pos.z - c.z;
  float gr = GATE_W + (sail_mode ? 3.f : 1.f);   // yachts beat upwind in zigzags: a wider gate
  if (dx * dx + dz * dz > gr * gr) return;
  if (r->gate == 0 && !r->done) {
    float t = race_t - r->total;
    if (t < r->best) r->best = t;
    r->total = race_t;
    r->lap_t = 0.f;
    if (r->lap == laps) r->done = true;
    else r->lap++;
    if (r == &racer[0]) sfx(SFX_LAP);
  } else if (r == &racer[0]) sfx(SFX_GATE);
  r->gate = (r->gate + 1) % NGATE;
  r->boost = sat(r->boost + 0.25f);        // every gate tops up the boost
}

// One physics step: throttle -1 .. 1, steer -1 .. 1 (right > 0).


// boost: wants && meter left burns BOOST_DRAIN / s for extra thrust (top speed ~20 -> ~27 m/s)
#define BOOST_DRAIN 0.4f
#define BOOST_FILL  0.035f
static void racer_move(racer_t *r, float dt);
static void racer_step(racer_t *r, float thr, float steer, bool boost, float dt) {
  r->thr = thr;
  r->splash = 0.f;
  float sp = r->speed, asp = absf(sp);
  bool was = r->boosting;
  r->boosting = boost && r->boost > 0.f && thr > 0.f;
  if (r->boosting && !was && r == &racer[0]) sfx(SFX_BOOST);
  if (r->boosting) r->boost = sat(r->boost - BOOST_DRAIN * dt);
  else r->boost = sat(r->boost + BOOST_FILL * dt);
  if (!r->air) {
    float acc = thr >= 0.f ? thr * 11.f : (sp > 0.f ? thr * 16.f : thr * 5.f);
    if (r->boosting) acc += 8.f;
    r->speed += (acc - 0.15f * sp - 0.02f * sp * asp) * dt;
    if (r->speed < -4.f) r->speed = -4.f;
    float rate = steer * 1.7f * sat(asp / 5.f) / (1.f + 0.02f * asp);
    r->head = wrap_pi(r->head + (sp < 0.f ? -rate : rate) * dt);
    r->lean += (steer * 0.32f * sat(asp / 14.f) - r->lean) * sat(dt * 4.f);
  } else {
    // arcade air control: the stick still yaws the boat (jumps are frequent in rough water and
    // the landing splash made it feel like the pad had stopped responding)
    r->speed -= 0.03f * sp * dt;
    r->head = wrap_pi(r->head + (sp < 0.f ? -steer : steer) * 1.0f * sat(asp / 5.f) * dt);
    r->lean += (steer * 0.32f * sat(asp / 14.f) - r->lean) * sat(dt * 4.f);
  }
  racer_move(r, dt);
}

// Second half of a step, shared by powerboats and yachts: advance along the heading, island and
// arena edge, ride the waves (or fly), rebuild the frame.
static void racer_move(racer_t *r, float dt) {
  float asp = absf(r->speed);
  k64_vec3_t fwd = k64_yaw_forward(r->head);
  r->f.pos.x += fwd.x * r->speed * dt;
  r->f.pos.z += fwd.z * r->speed * dt;
  // island and arena edge
  float d2 = r->f.pos.x * r->f.pos.x + r->f.pos.z * r->f.pos.z, d = k64_sqrtf(d2 + 1e-6f);
  if (d < ISLAND_R) {
    r->f.pos.x *= ISLAND_R / d;
    r->f.pos.z *= ISLAND_R / d;
    r->speed -= r->speed * sat(4.f * dt);
  } else if (d > ARENA_R) {
    r->f.pos.x *= ARENA_R / d;
    r->f.pos.z *= ARENA_R / d;
    r->speed -= r->speed * sat(2.f * dt);
  }
  // beaches: the keel takes the sand a little inside the waterline and the boat stops
  for (int i = 0; i < NBEACH && beach_on; i++) {
    float bx = r->f.pos.x - beach_at[i].x, bz = r->f.pos.z - beach_at[i].z, br = (BEACH_R - 0.8f) * beach_at[i].k;
    float bd2 = bx * bx + bz * bz;
    if (bd2 >= br * br) continue;
    float bd = k64_sqrtf(bd2 + 1e-6f);
    r->f.pos.x = beach_at[i].x + bx * br / bd;
    r->f.pos.z = beach_at[i].z + bz * br / bd;
    r->speed -= r->speed * sat(5.f * dt);
  }
  // ride the waves; leave the water when the surface drops away faster than gravity
  float pitch, roll;
  float yw = sample_water(r->f.pos.x, r->f.pos.z, fwd, 2.4f, 0.9f, &pitch, &roll);
  if (r->air) {
    r->vy -= 9.8f * dt;
    r->f.pos.y += r->vy * dt;
    r->pitch += (-0.25f - r->pitch) * sat(dt * 1.2f);   // nose drops in flight
    if (r->f.pos.y <= yw) {
      r->splash = -r->vy;
      r->air = false;
      r->f.pos.y = yw;
      r->vy = 0.f;
      r->speed *= 0.93f;
      if (r->splash > 3.f) r->boost = sat(r->boost + 0.1f);   // big jumps pay boost
    }
  } else {
    float vs = (yw - r->f.pos.y) / dt;
    if (r->vy > 1.5f && vs < r->vy - 9.8f * dt && asp > 8.f) {
      r->air = true;
      r->vy *= 1.15f;                       // a little extra kick off the crest
      r->vy -= 9.8f * dt;
      r->f.pos.y += r->vy * dt;
    } else {
      r->vy += (vs - r->vy) * sat(dt * 12.f);
      r->f.pos.y = yw;
    }
    float k = sat(dt * 6.f);
    r->pitch += (pitch + 0.04f * sat(asp / 10.f) - r->pitch) * k;   // planing: bow a bit up
    r->roll += (roll - r->roll) * k;
  }
  make_frame(&r->f, r->head, r->pitch, r->roll + r->lean);
}

// AI: aim at the next gate (offset by its racing line), ease off for sharp turns.
static void racer_ai(racer_t *r, float dt) {
  k64_vec3_t t = gate_t[r->gate], side = V(-t.z, 0, t.x);
  k64_vec3_t aim = add(gate_c[r->gate], mul(side, r->line));
  // close to the gate, start turning towards the one after it
  float dx = aim.x - r->f.pos.x, dz = aim.z - r->f.pos.z, d = k64_sqrtf(dx * dx + dz * dz + 1e-6f);
  k64_vec3_t next = gate_c[(r->gate + 1) % NGATE];
  float k = 0.45f * (1.f - sat((d - 4.f) / 18.f));
  aim = add(mul(aim, 1.f - k), mul(next, k));
  float want = k64_atan2f(aim.x - r->f.pos.x, -(aim.z - r->f.pos.z));
  float diff = wrap_pi(want - r->head);
  float steer = clampf(diff * 2.5f, -1.f, 1.f);
  float thr = r->skill * (1.f - 0.65f * sat((absf(diff) - 0.35f) / 1.f));
  // rivals: difficulty scales the throttle, rubber band against the player (ahead: ease off,
  // behind: push), boost on straights once the meter is half full
  bool boost = false;
  if (r != &racer[0]) {
    float gap = progress(r) - progress(&racer[0]);   // gates ahead of the player
    thr *= ai_diff[difficulty] * clampf(1.f - 0.12f * gap, 0.75f, 1.08f);
    boost = r->boost > 0.5f && absf(diff) < 0.2f && gap < 0.5f && difficulty > 0;
  }
  if (r->done) thr *= 0.4f;
  racer_step(r, thr, steer, boost || r->boosting, dt);
}

static void racer_wake(racer_t *r, float dt) {
  // V wake: foam shed in turn from both quarters drifts outwards and lasts; every third point is
  // the short-lived churn right behind the propeller (yachts: a thin trail off the rudder)
  float asp = absf(r->speed);
  r->wake_timer -= dt;
  if (r->wake_timer <= 0.f && asp > 1.5f && !r->air) {
    r->wake_timer = 0.055f;
    u32 k = r->wake_next % 3, n = r->wake_next;
    float s = k == 0 ? 0.f : k == 1 ? 0.8f : -0.8f;
    r->wake[n].p = frame_point(&r->f, V(sail_mode ? -3.0f : -2.9f, 0, s));
    r->wake[n].v = V(r->f.az.x * s * (0.7f + asp * 0.06f), 0, r->f.az.z * s * (0.7f + asp * 0.06f));
    r->wake[n].age = 0.f;
    r->wake[n].life = k == 0 ? (sail_mode ? 2.5f : 1.3f) : 4.5f;
    r->wake[n].size = k == 0 ? (sail_mode ? 0.35f : 0.8f + asp * 0.05f) : 0.4f + asp * 0.03f;
    r->wake_next = (n + 1) % NWAKE;
  }
  for (int i = 0; i < NWAKE; i++) {
    r->wake[i].age += dt;
    r->wake[i].p.x += r->wake[i].v.x * dt;
    r->wake[i].p.z += r->wake[i].v.z * dt;
  }
}

// boat-boat contact: push apart along the line between them
static void racer_contacts(void) {
  for (int i = 0; i < NRACER; i++)
    for (int j = i + 1; j < NRACER; j++) {
      k64_vec3_t *a = &racer[i].f.pos, *b = &racer[j].f.pos;
      float dx = b->x - a->x, dz = b->z - a->z, d2 = dx * dx + dz * dz;
      if (d2 > 2.4f * 2.4f || d2 < 1e-6f) continue;
      float d = k64_sqrtf(d2), push = (2.4f - d) * 0.5f / d;
      a->x -= dx * push; a->z -= dz * push;
      b->x += dx * push; b->z += dz * push;
      racer[i].speed *= 0.97f;
      racer[j].speed *= 0.97f;
    }
}

// progress for the standings: laps, gates, then closeness to the next gate
static float progress(const racer_t *r) {
  k64_vec3_t c = gate_c[r->gate];
  float dx = r->f.pos.x - c.x, dz = r->f.pos.z - c.z;
  int g = r->gate == 0 ? NGATE : r->gate;
  float p = (float)((r->lap - 1) * NGATE + g) - k64_sqrtf(dx * dx + dz * dz) * 0.002f;
  return r->done ? 1000.f - r->total * 0.001f : p;
}

// ---- sailing -----------------------------------------------------------------------------------
// Boat speed as a fraction of its best, by true wind angle (0 = head to wind, pi = running): dead
// inside ~22 deg, close hauled at 45, fastest on a beam / broad reach, a little slower dead downwind.
static float sail_polar(float twa) {
  if (twa < 0.38f) return 0.f;
  if (twa < 0.80f) { float k = (twa - 0.38f) / 0.42f; return 0.78f * k * k * (3.f - 2.f * k); }
  if (twa < 1.75f) return 0.78f + 0.22f * (twa - 0.80f) / 0.95f;
  return 1.f - 0.18f * (twa - 1.75f) / (K64_PI - 1.75f);
}

// One step under sail: trim 0..1 sheets in (0 = sails luffing, the boat coasts), < 0 backs the
// sails (brake); steer -1 .. 1. The boat eases towards the polar speed of its wind angle, heels
// away from the wind, and the boom swings out to leeward (half the wind angle when trimmed).
static void sail_step(racer_t *r, float trim, float steer, float dt) {
  r->thr = trim;
  r->splash = 0.f;
  r->boosting = false;
  float rel = wrap_pi(wind_head + K64_PI - r->head);   // where the wind comes from, off the bow (> 0: starboard)
  float twa = absf(rel), pol = sail_polar(twa), side = rel >= 0.f ? 1.f : -1.f;
  float pw = trim > 0.f ? trim : 0.f;
  if (!r->air) {
    float sp = r->speed, target = pol * (3.f + wind_ms) * pw;
    sp += (target - sp) * sat((target > sp ? 0.55f : 0.3f) * dt);
    if (trim < 0.f) sp -= sp * sat(1.2f * dt);
    sp -= absf(steer) * 0.12f * sp * dt;     // the rudder drags
    r->speed = sp;
    // steerage way: the rudder still bites a little when stopped, so a boat in irons can bear away
    r->head = wrap_pi(r->head + steer * 1.15f * (0.3f + 0.7f * sat(absf(sp) / 4.f)) * dt);
    float heel = 0.4f * pw * sat(wind_ms / 10.f) * sat(twa / 0.5f) * (1.f - 0.6f * sat((twa - 1.2f) / 1.9f));
    r->lean += (-side * heel + steer * 0.08f * sat(absf(sp) / 8.f) - r->lean) * sat(dt * 2.5f);
  }
  float beta = pw > 0.05f ? clampf(twa * 0.48f, 0.1f, 1.45f)
                          : clampf(twa, 0.1f, 1.5f) + 0.07f * k64_sinf(wind_t * 9.f + r->line);   // luffing: flaps downwind
  r->boom += (side * beta - r->boom) * sat(dt * 3.f);
  racer_move(r, dt);
}

// Sailing AI: aim at the next gate; when it lies inside the no-go zone, beat towards it close
// hauled and tack once it has moved clearly to the other side of the wind.
static void sail_ai(racer_t *r, float dt) {
  k64_vec3_t t = gate_t[r->gate], sd = V(-t.z, 0, t.x);
  k64_vec3_t aim = add(gate_c[r->gate], mul(sd, r->line));
  float dx = aim.x - r->f.pos.x, dz = aim.z - r->f.pos.z, d = k64_sqrtf(dx * dx + dz * dz + 1e-6f);
  k64_vec3_t next = gate_c[(r->gate + 1) % NGATE];
  float k = 0.3f * (1.f - sat((d - 4.f) / 14.f));
  aim = add(mul(aim, 1.f - k), mul(next, k));
  float want = k64_atan2f(aim.x - r->f.pos.x, -(aim.z - r->f.pos.z));
  const float nogo = 0.84f;
  float wf = wind_head + K64_PI, rw = wrap_pi(want - wf);
  r->tack_t -= dt;
  if (absf(rw) < nogo) {
    if (r->tack == 0) r->tack = rw >= 0.f ? 1 : -1;
    else if (rw * (float)r->tack < -0.2f && r->tack_t <= 0.f) { r->tack = -r->tack; r->tack_t = 2.5f; }
    want = wf + (float)r->tack * nogo;
  } else r->tack = 0;
  float diff = wrap_pi(want - r->head);
  float trim = r->skill;
  if (r != &racer[0]) {
    float gap = progress(r) - progress(&racer[0]);
    trim *= ai_diff[difficulty] * clampf(1.f - 0.12f * gap, 0.75f, 1.08f);
  }
  if (r->done) trim *= 0.4f;
  sail_step(r, trim, clampf(diff * 2.2f, -1.f, 1.f), dt);
}

// One part of the Blender yacht (yacht_mesh.h) into a geo: palette colours with index 0 = the racer
// paint, smooth normals; `mirror` flips it to the other tack (z negated, winding reversed).
static void yacht_part(k64_geo_t *g, const yacht_vtx_t (*q)[4], int nq, const u8 *paint, bool mirror) {
  for (int i = 0; i < nq; i++) {
    k64_vec3_t p[4], n[4];
    u8 col[4][4];
    for (int k = 0; k < 4; k++) {
      const yacht_vtx_t *v = &q[i][mirror ? (4 - k) & 3 : k];
      const u8 *c = v->c == 0 || v->c == 11 ? paint : yacht_pal[v->c];
      float mz = mirror ? -1.f : 1.f;
      p[k] = V(v->p[0] * 0.001f, v->p[1] * 0.001f, v->p[2] * 0.001f * mz);
      n[k] = V(v->n[0] / 127.f, v->n[1] / 127.f, v->n[2] / 127.f * mz);
      col[k][0] = c[0], col[k][1] = c[1], col[k][2] = c[2], col[k][3] = 255;
    }
    k64_geo_quad_ex(g, p, 0, col, n);
  }
  K64_ASSERT(!g->full);
}

// Yachts (one per racer colour) from the Blender model: the hull group, the rig (boom + mainsail)
// and the jib, the sails in two sets (one per tack); ink hulls (k64_toon_hull) for the yachts,
// the buoy and the island.
static void build_yachts(void) {
  for (int c = 0; c < NRACER; c++) {
    k64_geo_init(&yacht_g[c], yacht_v[c], SAIL_QH, UNIT);
    yacht_part(&yacht_g[c], yacht_hull, YACHT_HULL_NQ, racer_rgb[c], false);
    k64_toon_hull(yacht_ink[c], yacht_v[c], YACHT_HULL_NQ * 4, INK * UNIT, 18, 16, 28);
    k64_dcache_writeback(yacht_v[c], sizeof yacht_v[c]);
    k64_dcache_writeback(yacht_ink[c], sizeof yacht_ink[c]);
    for (int m = 0; m < 2; m++) {
      k64_geo_init(&main_g[c][m], main_v[c][m], SAIL_QM, UNIT);
      yacht_part(&main_g[c][m], yacht_main, YACHT_MAIN_NQ, racer_rgb[c], m != 0);
      k64_dcache_writeback(main_v[c][m], sizeof main_v[c][m]);
    }
  }
  for (int m = 0; m < 2; m++) {
    k64_geo_init(&jib_g[m], jib_v[m], SAIL_QJ, UNIT);
    yacht_part(&jib_g[m], yacht_jib, YACHT_JIB_NQ, racer_rgb[0], m != 0);
    k64_dcache_writeback(jib_v[m], sizeof jib_v[m]);
  }
  k64_toon_hull(buoy_ink, buoy_g.v, buoy_g.nq * 4, INK * UNIT, 18, 16, 28);
  k64_toon_hull(isle_ink, isle_g.v, isle_g.nq * 4, 2.f * INK * UNIT, 18, 16, 28);
  k64_dcache_writeback(buoy_ink, sizeof buoy_ink);
  k64_dcache_writeback(isle_ink, sizeof isle_ink);
}

// Beach island (one model, placed NBEACH times with its own yaw and scale).
static void build_beach(void) {
  k64_geo_t *g = &beach_g;
  k64_geo_init(g, beach_v, BEACH_Q, UNIT);
  k64_geo_place(g, V(0, 0, 0), 0.f);
  k64_geo_color(g, 236, 212, 148);                                       // wet sand: slope through the waterline
  k64_geo_cyl(g, V(0, -2.2f, 0), 21.f, 10.5f, 2.7f, 16, 0, 0, false);
  k64_geo_color(g, 248, 232, 178);                                       // dry sand
  k64_geo_cyl(g, V(0, 0.5f, 0), 10.5f, 6.5f, 0.5f, 16, 0, 0, true);
  k64_geo_color(g, 96, 170, 76);                                         // green mound
  k64_geo_cyl(g, V(-1.f, 1.f, 0.5f), 6.5f, 3.f, 1.5f, 12, 0, 0, true);
  k64_geo_color(g, 128, 122, 118);                                       // rocks at the water's edge
  k64_geo_cyl(g, V(9.5f, -0.2f, -6.f), 1.4f, 0.6f, 1.5f, 6, 0, 0, true);
  k64_geo_cyl(g, V(11.f, -0.4f, -4.2f), 0.9f, 0.4f, 1.1f, 5, 0, 0, true);
  static const float palm[3][4] = { { 2.5f, 3.f, 4.6f, 0.3f }, { -4.f, -2.f, 5.6f, 1.9f }, { -2.f, 4.5f, 3.8f, 3.6f } };   // x, z, height, yaw
  for (int t = 0; t < 3; t++) {
    float h = palm[t][2];
    k64_geo_place(g, V(palm[t][0], 1.f, palm[t][1]), palm[t][3]);
    k64_geo_color(g, 150, 104, 60);
    k64_geo_cyl(g, V(0, 0, 0), 0.26f, 0.15f, h, 5, 0, 0, false);
    for (int s = 0; s < 5; s++) {                                        // fronds: drooping blades, both faces
      float a = (float)s * (2.f * K64_PI / 5.f), dx = k64_cosf(a), dz = k64_sinf(a);
      k64_vec3_t top = V(0, h, 0), tip = V(dx * 2.8f, h - 0.8f, dz * 2.8f);
      k64_vec3_t ml = V(dx * 1.3f + dz * 0.5f, h + 0.4f, dz * 1.3f - dx * 0.5f), mr = V(dx * 1.3f - dz * 0.5f, h + 0.4f, dz * 1.3f + dx * 0.5f);
      if (s & 1) k64_geo_color(g, 60, 140, 58); else k64_geo_color(g, 84, 164, 66);
      k64_geo_quad(g, top, ml, tip, mr, 0, 0);
      k64_geo_quad(g, ml, top, mr, tip, 0, 0);
    }
  }
  k64_dcache_writeback(beach_v, sizeof beach_v);
  k64_toon_hull(beach_ink, beach_v, g->nq * 4, 2.f * INK * UNIT, 18, 16, 28);
  k64_dcache_writeback(beach_ink, sizeof beach_ink);
  for (int i = 0; i < NBEACH; i++) {
    beach_f[i].pos = V(beach_at[i].x, 0, beach_at[i].z);
    make_frame(&beach_f[i], beach_at[i].yaw, 0.f, 0.f);
  }
}

// One band of a ring between two profile points, inner (ra, ya) and outer (rb, yb), facing up.
static void surf_band(k64_geo_t *g, float a0, float a1, float ra0, float ra1, float ya0, float ya1,
                      float rb0, float rb1, float yb0, float yb1, const u8 ca[4], const u8 cb[4]) {
  float c0 = k64_cosf(a0), s0 = k64_sinf(a0), c1 = k64_cosf(a1), s1 = k64_sinf(a1);
  k64_vec3_t p[4] = { V(c0 * ra0, ya0, s0 * ra0), V(c1 * ra1, ya1, s1 * ra1), V(c1 * rb1, yb1, s1 * rb1), V(c0 * rb0, yb0, s0 * rb0) };
  u8 col[4][4];
  for (int k = 0; k < 4; k++) { col[0][k] = col[1][k] = ca[k]; col[2][k] = col[3][k] = cb[k]; }
  k64_geo_quad_ex(g, p, 0, col, 0);
}

// Crest height round the roller: it peaks in stretches, never level all round.
static float roll_m(float a) { return 0.78f + 0.16f * k64_sinf(a * 3.f + 0.6f) + 0.06f * k64_sinf(a * 7.f + 2.f); }

// One roller round island i, front w at phase ph (0 = far out, 0.62 = breaking, 0.74 = gone), in
// island space (metres / island scale). Shore side first: foot of the face, lip, crest, foot of
// the back. Fixed width in metres, standing on the real sea height; the phase and the height
// change round the island so it breaks in stretches.
static void roll_build(k64_geo_t *g, int i, int w, float ph) {
  float k = beach_at[i].k, ik = 1.f / k, R = BEACH_R * k;
  static k64_vec3_t pt[ROLL_SEG + 1][4];
  static u8 pc[ROLL_SEG + 1][4][4];
  for (int j = 0; j < ROLL_SEG; j++) {
    float a = (float)j * (2.f * K64_PI / ROLL_SEG), c = k64_cosf(a), s = k64_sinf(a);
    float pa = ph + 0.035f * k64_sinf(a * 2.f + (float)w * 2.1f + (float)i);
    float u = sat(pa / 0.62f), v = sat((pa - 0.62f) / 0.12f);
    float rr = R * (2.2f - 1.05f * (1.f - (1.f - u) * (1.f - u)) - 0.09f * v);
    float gate = sat(u * 3.f) * sat((0.76f - pa) * 25.f);
    float h = (0.1f + 3.f * u * u * roll_m(a + (float)w * 1.7f)) * (1.f - 0.8f * v);
    float wd = 0.2f + 0.8f * u;
    k64_vec3_t q = add(beach_f[i].pos, add(mul(beach_f[i].ax, c * rr), mul(beach_f[i].az, s * rr)));
    float base = k64_water_height_approx(&sea, q.x, q.z) - 0.35f;
    float r4[4] = { rr - (1.7f + 2.5f * v) * wd, rr - (0.8f + 0.6f * v) * wd, rr, rr + 4.5f * wd };
    float y4[4] = { base, base + gate * (0.35f + 0.72f * h), base + gate * (0.35f + h), base };
    for (int b = 0; b < 4; b++) pt[j][b] = V(c * r4[b] * ik, y4[b] * ik, s * r4[b] * ik);
    float wl = sat((u - 0.45f) * 2.5f);
    if (v > wl) wl = v;
    static const u8 c0[4][3] = { { 20, 100, 230 }, { 110, 215, 255 }, { 150, 225, 255 }, { 25, 90, 235 } };
    float mix[4] = { v * 0.9f, wl, 0.4f + 0.6f * wl, 0.f };
    for (int b = 0; b < 4; b++) {
      for (int n = 0; n < 3; n++) pc[j][b][n] = (u8)((float)c0[b][n] + (255.f - (float)c0[b][n]) * mix[b]);
      pc[j][b][3] = 255;
    }
  }
  for (int b = 0; b < 4; b++) {
    pt[ROLL_SEG][b] = pt[0][b];
    for (int n = 0; n < 4; n++) pc[ROLL_SEG][b][n] = pc[0][b][n];
  }
  for (int j = 0; j < ROLL_SEG; j++)
    for (int b = 0; b < 3; b++) {
      k64_vec3_t p[4] = { pt[j][b], pt[j + 1][b], pt[j + 1][b + 1], pt[j][b + 1] };
      u8 col[4][4];
      for (int n = 0; n < 4; n++) {
        col[0][n] = pc[j][b][n]; col[1][n] = pc[j + 1][b][n];
        col[2][n] = pc[j + 1][b + 1][n]; col[3][n] = pc[j][b + 1][n];
      }
      k64_geo_quad_ex(g, p, 0, col, 0);
    }
}

static void build_surf(void) {
  // wash: a band lying on the sand cone (16 flat sides: the odd vertices sit on the middle of a
  // side), ragged white edge up the beach, pale water behind. Scaled about the apex of the cone
  // it stays on the sand; scaled up it sinks under the sea.
  static const u8 wc0[4] = { 255, 255, 255, 255 }, wc1[4] = { 150, 216, 244, 255 };
  k64_geo_t *g = &wash_g;
  k64_geo_init(g, wash_v, WASH_Q, UNIT);
  const float mid = k64_cosf(K64_PI / 16.f);
  for (int s = 0; s < 32; s++) {
    float a0 = (float)s * (K64_PI / 16.f), a1 = (float)(s + 1) * (K64_PI / 16.f);
    float f0 = s & 1 ? mid : 1.f, f1 = s & 1 ? 1.f : mid;
    float in0 = s & 1 ? 13.3f : BEACH_R, in1 = s & 1 ? BEACH_R : 13.3f, out = 17.f;   // radii on the corner lines
    surf_band(g, a0, a1, in0 * f0, in1 * f1, (BEACH_R - in0) * SAND_K + 0.1f, (BEACH_R - in1) * SAND_K + 0.1f,
              out * f0, out * f1, (BEACH_R - out) * SAND_K + 0.1f, (BEACH_R - out) * SAND_K + 0.1f, wc0, wc1);
  }
  k64_dcache_writeback(wash_v, sizeof wash_v);
}

// Voyage props: the two spot markers (white float, coloured cone, pole and flag: cyan = fishing
// ground, gold = treasure), the net corks on a 1 m circle, the chest and a fish.
static void build_props(void) {
  static const u8 fl[2][3] = { { 40, 200, 230 }, { 250, 200, 40 } };
  for (int k = 0; k < 2; k++) {
    k64_geo_t *g = &mark_g[k];
    k64_geo_init(g, mark_v[k], MARK_Q, UNIT);
    k64_geo_place(g, V(0, 0, 0), 0.f);
    k64_geo_color(g, 245, 245, 240);
    k64_geo_cyl(g, V(0, -0.35f, 0), 0.5f, 0.5f, 0.6f, 8, 0, 0, false);
    k64_geo_color(g, fl[k][0], fl[k][1], fl[k][2]);
    k64_geo_cyl(g, V(0, 0.25f, 0), 0.5f, 0.12f, 0.45f, 8, 0, 0, false);
    k64_geo_color(g, 70, 60, 50);
    k64_geo_cyl(g, V(0, 0.7f, 0), 0.04f, 0.04f, 2.3f, 4, 0, 0, false);
    k64_geo_color(g, fl[k][0], fl[k][1], fl[k][2]);
    k64_geo_quad(g, V(0.04f, 2.4f, 0), V(1.f, 2.4f, 0), V(1.f, 3.f, 0), V(0.04f, 3.f, 0), 0, 0);
    k64_geo_quad(g, V(1.f, 2.4f, 0), V(0.04f, 2.4f, 0), V(0.04f, 3.f, 0), V(1.f, 3.f, 0), 0, 0);
    K64_ASSERT(!g->full);
    k64_toon_hull(mark_ink[k], mark_v[k], g->nq * 4, INK * UNIT, 18, 16, 28);
    k64_dcache_writeback(mark_v[k], sizeof mark_v[k]);
    k64_dcache_writeback(mark_ink[k], sizeof mark_ink[k]);
  }
  k64_geo_init(&net_g, net_v, 60, UNIT);
  for (int i = 0; i < 12; i++) {
    float a = 2.f * K64_PI * (float)i / 12.f;
    k64_geo_place(&net_g, V(k64_cosf(a), 0, k64_sinf(a)), a);
    if (i & 1) k64_geo_color(&net_g, 250, 250, 245); else k64_geo_color(&net_g, 245, 120, 30);
    k64_geo_cyl(&net_g, V(0, -0.03f, 0), 0.07f, 0.07f, 0.09f, 4, 0, 0, false);
  }
  K64_ASSERT(!net_g.full);
  k64_dcache_writeback(net_v, sizeof net_v);
  k64_geo_t *g = &chest_g;
  k64_geo_init(g, chest_v, 20, UNIT);
  k64_geo_place(g, V(0, 0, 0), 0.f);
  k64_geo_color(g, 150, 96, 50);
  k64_geo_box(g, V(-0.5f, 0, -0.32f), V(0.5f, 0.45f, 0.32f), 0, 0, K64_GEO_ALL);
  k64_geo_color(g, 120, 72, 36);
  k64_geo_box(g, V(-0.52f, 0.45f, -0.34f), V(0.52f, 0.62f, 0.34f), 0, 0, K64_GEO_ALL);
  k64_geo_color(g, 250, 205, 60);
  k64_geo_box(g, V(-0.08f, -0.01f, -0.345f), V(0.08f, 0.63f, 0.345f), 0, 0, K64_GEO_ALL);
  K64_ASSERT(!g->full);
  k64_toon_hull(chest_ink, chest_v, g->nq * 4, INK * UNIT, 18, 16, 28);
  k64_dcache_writeback(chest_v, sizeof chest_v);
  k64_dcache_writeback(chest_ink, sizeof chest_ink);
  g = &fish_g;
  k64_geo_init(g, fish_v, 6, UNIT);
  k64_geo_place(g, V(0, 0, 0), 0.f);
  k64_geo_color(g, 255, 150, 40);
  k64_geo_quad(g, V(-0.35f, 0, 0), V(0, -0.14f, 0), V(0.4f, 0, 0), V(0, 0.16f, 0), 0, 0);
  k64_geo_quad(g, V(0, -0.14f, 0), V(-0.35f, 0, 0), V(0, 0.16f, 0), V(0.4f, 0, 0), 0, 0);
  k64_geo_color(g, 255, 105, 30);
  k64_geo_quad(g, V(-0.6f, -0.16f, 0), V(-0.35f, 0, 0), V(-0.6f, 0.16f, 0), V(-0.52f, 0, 0), 0, 0);
  k64_geo_quad(g, V(-0.35f, 0, 0), V(-0.6f, -0.16f, 0), V(-0.52f, 0, 0), V(-0.6f, 0.16f, 0), 0, 0);
  k64_dcache_writeback(fish_v, sizeof fish_v);
}

// ---- spray -------------------------------------------------------------------------------------
// Mist puffs (grow and fade) and droplets (small, bright, fall back into the sea).
static struct { k64_vec3_t p, v; float age, size; bool drop; } spray[NSPRAY];
static u32 spray_next;
static void spray_put(k64_vec3_t p, k64_vec3_t v, float size, bool drop) {
  spray[spray_next].p = p;
  spray[spray_next].v = v;
  spray[spray_next].age = 0.f;
  spray[spray_next].size = size;
  spray[spray_next].drop = drop;
  spray_next = (spray_next + 1) % NSPRAY;
}
static void spray_add(k64_vec3_t p, k64_vec3_t v, float size) { spray_put(p, v, size, false); }
static void drop_add(k64_vec3_t p, k64_vec3_t v) { spray_put(p, v, 0.1f + rnd() * 0.09f, true); }
// n droplets thrown up in a ring of radius r around p
static void drop_burst(k64_vec3_t p, int n, float r, float up) {
  for (int k = 0; k < n; k++) {
    float a = rnd() * 2.f * K64_PI, s = 0.4f + rnd() * 0.6f;
    drop_add(p, V(k64_cosf(a) * r * s, up * (0.5f + rnd() * 0.5f), k64_sinf(a) * r * s));
  }
}
static void spray_update(float dt) {
  for (int i = 0; i < NSPRAY; i++) {
    if (spray[i].age > 1.2f) continue;
    spray[i].age += dt;
    spray[i].v.y -= 9.8f * dt;
    spray[i].p = add(spray[i].p, mul(spray[i].v, dt));
    if (spray[i].drop && spray[i].p.y < -0.6f && spray[i].v.y < 0.f) spray[i].age = 9.f;
  }
}

// ---- scene state -------------------------------------------------------------------------------
enum { RACE_COUNT, RACE_ON, RACE_DONE };
static int race_state, sea_state = START_SEA, wx_sel = -1, cam_mode, splash_pending;
static u8 sea_menu = START_SEA, wind_on = 1;   // L menu rows
static const char *const onoff[2] = { "OFF", "ON" };
static float hour = START_HOUR;
static float done_t, race_t, count_t, sea_h, sea_target, lights_k, beam_a, splash_vol;
static bool autopilot = true;
static float day_rate = 0.01f;             // hours per second
static bool cycle_on;                      // day cycle race: the weather follows the hour
static const float sea_rough[4] = { 0.1f, 0.4f, 0.7f, 1.f };
static const char *const sea_names[4] = { "CALM", "MODERATE", "ROUGH", "STORM" };

enum { PLAY_ATTRACT, PLAY_QUICK, PLAY_CHAMP, PLAY_TRIAL, PLAY_VOYAGE };
static int play_kind;
static bool free_roam;                     // no race / no clock: PLAY_TRIAL or PLAY_VOYAGE just to look around
static int pz_cam;                         // free modes camera: chase, orbit (C buttons), sun view (Z)
static const char *const pz_cams[] = { "CHASE", "ORBIT (C)", "SUN VIEW" };

// ---- voyage (sailing track) --------------------------------------------------------------------
// A free sail before sunset: six marked spots around the bay. Fishing grounds (cyan flag): R casts
// the net, then haul it with A keeping the line tension in the green band while the shoal fights
// (slack lets fish out, too tight for too long tears the net). Treasure (gold flag): R drops the
// hook, then A stops the sweeping cursor inside the window three times, each one faster.
enum { SPOT_FISH, SPOT_GOLD };
enum { VOY_SAIL, VOY_CAST, VOY_HAUL, VOY_HOOK, VOY_SHOW, VOY_OVER };
#define VOY_START  15.f                    // hour the voyage starts and ends (sunset)
#define VOY_END    20.4f
#define VOY_REACH  11.f                    // metres from a spot to work it
#define HAUL_LO    0.38f                   // tension band that hauls
#define HAUL_HI    0.78f
static struct { k64_vec3_t p; u8 kind, done; } spot[NSPOT];
static frame_t spot_f[NSPOT];
static int voy_state, voy_spot = -1, voy_fish, voy_gold, voy_net, voy_tries, voy_stage, voy_visited, voy_chest;
static float voy_t, voy_haul, voy_tension, voy_over, voy_slack, voy_cur, voy_dir, voy_win, voy_surge, voy_dist, voy_orbit;
static float voy_tick;
static char voy_msg[48];
static const float hook_speed[3] = { 0.8f, 1.15f, 1.5f }, hook_half[3] = { 0.11f, 0.085f, 0.065f };

static void voyage_reset(void) {
  static const float rad[NSPOT] = { 70.f, 112.f, 64.f, 118.f, 72.f, 105.f };
  static const u8 kind[NSPOT] = { SPOT_FISH, SPOT_GOLD, SPOT_FISH, SPOT_FISH, SPOT_GOLD, SPOT_FISH };
  for (int i = 0; i < NSPOT; i++) {
    float a = 0.55f + 2.f * K64_PI * (float)i / NSPOT;
    spot[i].p = V(k64_cosf(a) * rad[i] * 1.15f, 0, k64_sinf(a) * rad[i]);
    spot[i].kind = kind[i];
    spot[i].done = 0;
    spot_f[i] = (frame_t){ spot[i].p, { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
  }
  voy_state = VOY_SAIL;
  voy_spot = -1;
  voy_fish = voy_gold = voy_visited = 0;
  voy_orbit = 0.f;
  voy_msg[0] = 0;
  for (int i = 0; i < NBEACH; i++) beach_done[i] = 0;
  beach_msg_t = 0.f;
}

// Centre of the net / hook work: off the starboard side of the yacht.
static k64_vec3_t voy_side(float off) {
  k64_vec3_t p = add(racer[0].f.pos, mul(V(racer[0].f.az.x, 0, racer[0].f.az.z), off));
  p.y = k64_water_height_approx(&sea, p.x, p.z);
  return p;
}

static void voy_finish(const char *msg, bool good) {
  spot[voy_spot].done = 1;
  voy_visited++;
  voy_state = VOY_SHOW;
  voy_t = 0.f;
  sfx(good ? SFX_GOOD : SFX_BAD);
  (void)msg;
}

static void drop_burst(k64_vec3_t p, int n, float r, float up);
// One step of the voyage; returns true while a minigame holds the yacht (sails backed).
static bool voyage_step(float dt, const k64_pad_t *pad) {
  const racer_t *p = &racer[0];
  // nearest spot still to do
  voy_dist = 1e9f;
  if (voy_state == VOY_SAIL) voy_spot = -1;
  for (int i = 0; i < NSPOT && voy_state == VOY_SAIL; i++) {
    if (spot[i].done) continue;
    float dx = spot[i].p.x - p->f.pos.x, dz = spot[i].p.z - p->f.pos.z, d = k64_sqrtf(dx * dx + dz * dz);
    if (d < voy_dist) { voy_dist = d; voy_spot = i; }
  }
  bool act = (pad->pressed & K64_PAD_A) != 0;
  voy_t += dt;
  switch (voy_state) {
  case VOY_SAIL:
    voy_orbit -= voy_orbit * sat(dt * 1.5f);
    beach_msg_t -= dt;
    beach_near = 1e9f;
    for (int i = 0; i < NBEACH; i++) {
      float bx = p->f.pos.x - beach_at[i].x, bz = p->f.pos.z - beach_at[i].z, br = BEACH_R * beach_at[i].k;
      float bd = k64_sqrtf(bx * bx + bz * bz) - br;
      if (bd < beach_near) beach_near = bd;
      if (bd < 45.f && rnd() < 0.25f) {                       // spray where the surf breaks
        float a = rnd() * 2.f * K64_PI, rr = br + 0.5f + rnd() * 1.5f;
        k64_vec3_t q = V(beach_at[i].x + k64_cosf(a) * rr, 0, beach_at[i].z + k64_sinf(a) * rr);
        q.y = k64_water_height_approx(&sea, q.x, q.z) + 0.1f;
        drop_burst(q, 3, 0.7f, 2.2f);
      }
      if (!beach_done[i] && bd < 0.2f && absf(p->speed) < 3.f) {   // ashore: beachcombing
        int g = 10 + (int)(rnd() * 11.f);
        beach_done[i] = 1;
        voy_gold += g;
        k64_snprintf(voy_msg, sizeof voy_msg, "%s: +%d GOLD", beach_at[i].name, g);
        beach_msg_t = 3.5f;
        sfx(SFX_GOOD);
      }
    }
    if (voy_spot >= 0 && voy_dist < VOY_REACH && (pad->pressed & K64_PAD_R)) {
      voy_t = 0.f;
      sfx(SFX_CAST);
      if (spot[voy_spot].kind == SPOT_FISH) {
        voy_state = VOY_CAST;
        voy_net = 8 + (int)(rnd() * 7.f);
        voy_haul = 0.f; voy_tension = 0.3f; voy_over = voy_slack = 0.f; voy_surge = rnd() * 6.f;
      } else {
        voy_state = VOY_HOOK;
        voy_stage = 0; voy_tries = 3; voy_cur = 0.f; voy_dir = 1.f; voy_win = 0.3f + rnd() * 0.5f;
      }
    }
    return false;
  case VOY_CAST:
    if (voy_t > 1.6f) voy_state = VOY_HAUL;
    break;
  case VOY_HAUL: {
    voy_surge += dt;
    float fight = 0.26f * k64_sinf(voy_surge * 2.1f) + 0.2f * k64_sinf(voy_surge * 5.3f + 1.f) + 0.12f * k64_sinf(voy_surge * 9.1f);
    voy_tension = sat(voy_tension + (((pad->held & K64_PAD_A) ? 0.85f : -0.75f) + fight * (0.7f + 0.5f * voy_haul)) * dt);
    if (voy_tension > HAUL_HI) {
      voy_haul += 0.07f * dt;
      voy_over += dt * (voy_tension > 0.93f ? 2.f : 1.f);
      if (voy_over > 1.3f) {                 // torn: a third of the catch swims away
        voy_net -= (voy_net + 2) / 3;
        voy_over = 0.f;
        voy_tension = 0.3f;
        sfx(SFX_BAD);
        drop_burst(voy_side(4.2f), 12, 3.f, 4.f);
      }
    } else {
      voy_over -= voy_over * sat(dt * 0.8f);
      if (voy_tension >= HAUL_LO) {
        voy_haul += 0.2f * dt;
        voy_slack = 0.f;
        voy_tick -= dt;
        if (voy_tick <= 0.f) { voy_tick = 0.14f; sfx(SFX_TICK); }   // winch pawl
      } else {
        voy_slack += dt;
        if (voy_slack > 0.75f && voy_net > 0) {   // slack net: one jumps out
          voy_net--;
          voy_slack = 0.f;
          drop_burst(voy_side(4.2f), 5, 1.5f, 3.f);
        }
      }
    }
    if (rnd() < 0.25f) drop_burst(voy_side(4.2f), 1, 3.2f - 2.2f * voy_haul, 1.5f + 2.f * voy_tension);
    if (voy_haul >= 1.f) {
      voy_fish += voy_net;
      k64_snprintf(voy_msg, sizeof voy_msg, voy_net ? "%d FISH ON DECK!" : "THE NET CAME UP EMPTY", voy_net);
      voy_finish(voy_msg, voy_net > 0);
    }
    break;
  }
  case VOY_HOOK:
    voy_cur += voy_dir * hook_speed[voy_stage] * dt;
    if (voy_cur > 1.f) { voy_cur = 1.f; voy_dir = -1.f; }
    if (voy_cur < 0.f) { voy_cur = 0.f; voy_dir = 1.f; }
    if (act) {
      if (absf(voy_cur - voy_win) <= hook_half[voy_stage]) {
        sfx(SFX_TICK);
        drop_burst(voy_side(3.6f), 4, 1.f, 2.5f);
        if (++voy_stage == 3) {
          int gold = 100 + 50 * voy_tries;
          voy_gold += gold;
          voy_chest = 1;
          k64_snprintf(voy_msg, sizeof voy_msg, "TREASURE!  +%d GOLD", gold);
          voy_finish(voy_msg, true);
          drop_burst(voy_side(3.6f), 14, 2.5f, 5.f);
        } else voy_win = 0.2f + rnd() * 0.6f;
      } else if (--voy_tries == 0) {
        voy_chest = 0;
        k64_snprintf(voy_msg, sizeof voy_msg, "THE HOOK SLIPPED...");
        voy_finish(voy_msg, false);
      } else sfx(SFX_BAD);
    }
    break;
  case VOY_SHOW:
    if (voy_t > 2.6f) {
      voy_state = VOY_SAIL;
      voy_chest = 0;
    }
    break;
  }
  voy_orbit += 0.3f * dt;                    // the camera drifts round the yacht while it works
  return true;
}

static void race_restart(void) {
  for (int i = 0; i < NRACER; i++) racer_reset(&racer[i], i);
  race_state = RACE_COUNT;
  count_t = play_kind == PLAY_VOYAGE || free_roam ? 0.6f : 3.f;
  race_t = 0.f;
  done_t = 0.f;
  for (int i = 1; i < NRACER && !rivals_on; i++) racer[i].f.pos = V(5000.f, 0, 5000.f);
  voyage_reset();
}

static void scene_update(float dt, const k64_pad_t *pad) {
  // player input
  float steer = clampf((float)pad->x / 70.f, -1.f, 1.f);
  if (absf(steer) < 0.08f) steer = 0.f;
  float thr = (pad->held & K64_PAD_A) ? 1.f : (pad->held & K64_PAD_B) ? -1.f : 0.f;
  bool voyage = play_kind == PLAY_VOYAGE;
  if (race_state == RACE_COUNT) {
    int n0 = (int)count_t;
    count_t -= dt;
    if (count_t <= 0.f) race_state = RACE_ON;
    if (play_kind != PLAY_ATTRACT && !voyage && !free_roam) {
      if (race_state == RACE_ON) sfx(SFX_GO);
      else if ((int)count_t != n0 || count_t + dt >= 3.f) sfx(SFX_COUNT);
    }
    thr = 0.f;
    for (int i = 0; i < NRACER; i++) racer[i].thr = 0.f;
  }
  if (race_state != RACE_COUNT) race_t += dt;
  racer_t *p = &racer[0];
  // attract mode: the AI drives the player boat until the pad is touched
  if (pad->held || pad->x > 12 || pad->x < -12 || pad->y > 12 || pad->y < -12) autopilot = false;
  if (sail_mode) {
    // true wind: veers slowly and gusts
    wind_t += dt;
    wind_head = 0.9f + 0.3f * k64_sinf(0.07f * wind_t) + 0.08f * k64_sinf(0.31f * wind_t);
    wind_ms = wind_base * (1.f + 0.18f * k64_sinf(0.23f * wind_t) + 0.1f * k64_sinf(0.9f * wind_t + 1.f));
    // A sheets in, B backs the sails; no button: the sails luff and the boat coasts
    if (voyage && race_state == RACE_ON && voyage_step(dt, pad)) sail_step(p, -1.f, 0.f, dt);
    else if (autopilot && race_state != RACE_COUNT) sail_ai(p, dt);
    else sail_step(p, race_state == RACE_COUNT ? 0.f : thr, steer, dt);
    for (int i = 1; i < NRACER && rivals_on; i++) {
      if (race_state == RACE_COUNT) sail_step(&racer[i], 0.f, 0.f, dt);
      else sail_ai(&racer[i], dt);
    }
  } else {
    if (autopilot && race_state != RACE_COUNT) racer_ai(p, dt);
    else racer_step(p, race_state == RACE_COUNT ? 0.f : thr, steer, (pad->held & K64_PAD_R) != 0, dt);
    for (int i = 1; i < NRACER && rivals_on; i++) {
      if (race_state == RACE_COUNT) racer_step(&racer[i], 0.f, 0.f, false, dt);
      else racer_ai(&racer[i], dt);
    }
  }
  racer_contacts();
  for (int i = 0; i < NRACER; i++) {
    racer_t *r = &racer[i];
    if (i && !rivals_on) continue;
    if (race_state != RACE_COUNT && !((voyage || free_roam) && i == 0)) racer_gates(r, race_t);
    r->lap_t = race_t - r->total;
    racer_wake(r, dt);
    // bow spray at speed (more in rough water), a burst on landing
    float asp = absf(r->speed);
    // droplets: thrown off both bows, a rooster tail behind the propeller (taller on boost) and
    // off the outside of a hard turn
    if (!r->air && asp > (sail_mode ? 3.5f : 6.f)) {
      float k = sat(asp / (sail_mode ? 9.f : 22.f));
      if (rnd() < 0.35f + 0.5f * k) {
        float s = rnd() < 0.5f ? -1.f : 1.f;
        k64_vec3_t v = add(mul(r->f.az, s * (1.f + 2.5f * rnd()) * (0.5f + k)), V(0, 1.2f + 2.6f * k * rnd(), 0));
        drop_add(frame_point(&r->f, V(2.2f + rnd() * 0.6f, 0.15f, 0.35f * s)), add(v, mul(r->f.ax, asp * 0.55f)));
      }
      if (!sail_mode && r->thr > 0.5f && rnd() < (r->boosting ? 0.9f : 0.3f * k)) {
        k64_vec3_t v = add(mul(r->f.ax, asp * 0.35f), V(rnd() - 0.5f, (r->boosting ? 5.5f : 3.f) * (0.6f + 0.4f * rnd()), rnd() - 0.5f));
        drop_add(frame_point(&r->f, V(-3.1f, 0.1f, (rnd() - 0.5f) * 0.5f)), v);
      }
      float turn = absf(r->lean);
      if (!sail_mode && turn > 0.22f && rnd() < turn * 1.6f) {
        float s = r->lean > 0.f ? 1.f : -1.f;
        k64_vec3_t v = add(mul(r->f.az, s * (2.5f + 2.f * rnd())), V(0, 1.5f + 1.5f * rnd(), 0));
        drop_add(frame_point(&r->f, V(-1.f + rnd() * 2.f, 0.1f, 0.8f * s)), add(v, mul(r->f.ax, asp * 0.5f)));
      }
    }
    if (r->splash > 2.f) drop_burst(frame_point(&r->f, V(0.5f, 0.1f, 0)), 10 + (int)(r->splash * 1.5f), 3.5f, 2.5f + r->splash * 0.6f);
    if (!r->air && asp > (sail_mode ? 5.f : 9.f) && rnd() < 0.15f + sea_h * 0.5f) {
      float s = rnd() < 0.5f ? -1.f : 1.f;
      k64_vec3_t o = frame_point(&r->f, V(1.6f, 0.2f, 0.6f * s));
      k64_vec3_t v = add(mul(r->f.az, s * (1.5f + rnd() * 2.f)), V(0, 2.f + rnd() * 2.f * sea_h, 0));
      spray_add(o, add(v, mul(r->f.ax, asp * 0.4f)), 0.5f + rnd() * 0.4f);
    }
    if (r->splash > 2.f) {
      for (int k = 0; k < 8; k++) {
        float a = rnd() * 2.f * K64_PI;
        k64_vec3_t v = V(k64_cosf(a) * 3.f, 2.f + r->splash * 0.5f * rnd(), k64_sinf(a) * 3.f);
        spray_add(frame_point(&r->f, V(rnd() * 3.f - 1.5f, 0, 0)), add(v, mul(r->f.ax, asp * 0.3f)), 0.9f + rnd() * 0.6f);
      }
      if (i == 0) { splash_pending = 1; splash_vol = sat(r->splash / 6.f); }
    }
  }
  spray_update(dt);
  bool all = true;
  for (int i = 0; i < NRACER; i++) all = all && racer[i].done;
  if (race_state == RACE_ON && racer[0].done) race_state = RACE_DONE;
  (void)all;
  if (race_state == RACE_DONE) done_t += dt;
  // standings
  for (int i = 0; i < NRACER; i++) {
    int place = 1;
    for (int j = 0; j < NRACER; j++)
      if (j != i && progress(&racer[j]) > progress(&racer[i])) place++;
    if (!racer[i].done || racer[i].place == 0) racer[i].place = place;
  }
  for (int i = 0; i < NBUOY && !voyage; i++) {
    float pitch, roll;
    float y = sample_water(buoy_at[i].x, buoy_at[i].z, V(1, 0, 0), 0.5f, 0.5f, &pitch, &roll);
    buoy[i].pos.y += (y - buoy[i].pos.y) * sat(dt * 8.f);
    make_frame(&buoy[i], K64_PI * 0.5f, pitch * 0.8f, roll * 0.8f);
  }
  beam_a += 1.4f * dt;
  // voyage: the spot markers ride the sea, flags streaming downwind
  for (int i = 0; i < NSPOT && voyage; i++) {
    float pitch, roll;
    float y = sample_water(spot[i].p.x, spot[i].p.z, V(1, 0, 0), 0.5f, 0.5f, &pitch, &roll);
    spot_f[i].pos.y += (y - spot_f[i].pos.y) * sat(dt * 8.f);
    make_frame(&spot_f[i], wind_head, pitch * 0.8f, roll * 0.8f);
  }
}

// Radius of the net ring on the water (0: no net out).
static float voy_net_r(void) {
  if (play_kind != PLAY_VOYAGE) return 0.f;
  if (voy_state == VOY_CAST) return 0.5f + 2.7f * sat(voy_t / 1.6f);
  if (voy_state == VOY_HAUL) return 3.2f - 2.2f * voy_haul;
  return 0.f;
}

static void build_glows(void) {
  k64_glow_batch_clear(&glows);
  k64_glow_batch_clear(&rings);
  float lum = sail_mode ? 0.6f + 0.4f * sky.day : 0.35f + 0.65f * sky.day;
  bool voyage = play_kind == PLAY_VOYAGE;
  for (int i = 0; i < NRACER; i++) {
    const racer_t *r = &racer[i];
    if (i && !rivals_on) continue;
    for (int k = 0; k < NWAKE; k++) {
      float a = r->wake[k].age, life = r->wake[k].life;
      if (life <= 0.f || a > life) continue;
      k64_vec3_t p = r->wake[k].p;
      p.y = k64_water_height_approx(&sea, p.x, p.z) + 0.15f;
      float fade = 1.f - a / life;
      k64_glow_add(&glows, &glow, p, r->wake[k].size + a * 0.45f, rgba(lum, lum, lum, fade * fade * 0.6f), K64_GLOW_SOFT);
    }
    if (lights_k > 0.01f) {
      float k = lights_k;
      k64_glow_add(&glows, &glow, frame_point(&r->f, V(1.8f, 0.75f, 0.6f)), 0.25f, rgba(0.1f, 1, 0.2f, k), K64_GLOW_SOFT);
      k64_glow_add(&glows, &glow, frame_point(&r->f, V(1.8f, 0.75f, -0.6f)), 0.25f, rgba(1, 0.1f, 0.05f, k), K64_GLOW_SOFT);
      k64_glow_add(&glows, &glow, frame_point(&r->f, V(-2.9f, 1.2f, 0)), 0.22f, rgba(1, 1, 0.95f, k), K64_GLOW_SOFT);
    }
  }
  for (int i = 0; i < NSPRAY; i++) {
    float a = spray[i].age;
    if (a > 1.2f) continue;
    float fade = 1.f - a / 1.2f;
    if (spray[i].drop)   // droplets keep their size and stay bright until they fall back
      k64_glow_add(&glows, &glow, spray[i].p, spray[i].size, rgba(lum, lum, lum, sat(fade * 3.f) * 0.9f), K64_GLOW_SOFT);
    else
      k64_glow_add(&glows, &glow, spray[i].p, spray[i].size * (1.f + a), rgba(lum, lum, lum, fade * 0.5f), K64_GLOW_SOFT);
  }
  float pulse = 0.6f + 0.4f * k64_sinf(race_t * 6.f);
  if (voyage) {
    // the nearest spot: a ring over its flag (cyan: fish, gold: treasure); foam round the net
    if (voy_state == VOY_SAIL && voy_spot >= 0) {
      bool gold = spot[voy_spot].kind == SPOT_GOLD;
      k64_glow_add(&rings, &ring_glow, add(spot_f[voy_spot].pos, V(0, 4.4f + 0.3f * k64_sinf(race_t * 2.f), 0)), 2.6f,
                   gold ? rgba(1, 0.82f, 0.2f, 0.85f) : rgba(0.25f, 0.9f, 1, 0.85f), K64_GLOW_RING);
    }
    float nr = voy_net_r();
    if (nr > 0.f) {
      k64_vec3_t c = voy_side(4.2f);
      for (int k = 0; k < 10; k++) {
        float a = (float)k * 0.628f + race_t * 0.7f;
        k64_vec3_t p = add(c, V(k64_cosf(a) * nr, 0, k64_sinf(a) * nr));
        p.y = k64_water_height_approx(&sea, p.x, p.z) + 0.12f;
        k64_glow_add(&glows, &glow, p, 0.5f + 0.2f * k64_sinf(race_t * 5.f + (float)k), rgba(lum, lum, lum, 0.5f), K64_GLOW_SOFT);
      }
    }
    if (voy_state == VOY_HOOK) {   // where the hook went down: rings of ripples
      k64_vec3_t c = voy_side(3.6f);
      float ph = race_t * 0.8f - k64_floorf(race_t * 0.8f);
      k64_glow_add(&rings, &ring_glow, add(c, V(0, 0.15f, 0)), 0.6f + 2.2f * ph, rgba(1, 1, 1, 0.7f * (1.f - ph)), K64_GLOW_RING);
    }
    if (voy_state == VOY_SHOW && voy_chest) {
      k64_vec3_t c = add(voy_side(3.6f), V(0, 1.4f, 0));
      k64_glow_add(&glows, &glow, c, 2.2f + 0.5f * pulse, rgba(1, 0.85f, 0.3f, 0.7f), K64_GLOW_STAR);
    }
  } else if (!free_roam) {
    // next gate of the player: green markers on its buoys and a ring above it
    int g = racer[0].gate;
    for (int s = 0; s < 2; s++)
      k64_glow_add(&glows, &glow, frame_point(&buoy[g * 2 + s], V(0, 1.9f, 0)), 0.9f, rgba(0.2f, 1, 0.3f, pulse), K64_GLOW_SOFT);
    k64_glow_add(&rings, &ring_glow, add(gate_c[g], V(0, 3.5f + 0.3f * k64_sinf(race_t * 2.f), 0)), 3.2f,
                 rgba(0.3f, 1, 0.4f, 0.8f), K64_GLOW_RING);   // alpha blended: solid over sky and sea
  }
  if (lights_k > 0.01f) {
    float k = lights_k;
    // buoy lamps: red on the port side of the course, green to starboard; each gate blinks in
    // turn (lamp on its mast plus its shimmer on the water)
    for (int i = 0; i < NBUOY && play_kind != PLAY_VOYAGE; i++) {
      float ph = sea.t * 0.9f + (float)(i / 2) * 0.29f;
      if (ph - k64_floorf(ph) > 0.45f) continue;
      u32 col = (i & 1) ? rgba(0.15f, 1, 0.3f, k) : rgba(1, 0.15f, 0.1f, k);
      u32 dim = (i & 1) ? rgba(0.15f, 1, 0.3f, k * 0.3f) : rgba(1, 0.15f, 0.1f, k * 0.3f);
      k64_glow_add(&glows, &glow, frame_point(&buoy[i], V(0, 2.05f, 0)), 0.8f, col, K64_GLOW_SOFT);
      k64_glow_add(&glows, &glow, frame_point(&buoy[i], V(0, 0.15f, 0)), 1.9f, dim, K64_GLOW_SOFT);
    }
    // lighthouse: lamp and two opposite sweeping beams
    k64_vec3_t lamp = V(0, 11.6f, 0);
    k64_glow_add(&glows, &glow, lamp, 1.5f, rgba(1, 0.95f, 0.7f, k), K64_GLOW_SOFT);
    for (int s = -1; s <= 1; s += 2)
      for (int b = 1; b <= 7; b++) {
        float d = (float)(s * b) * 5.f, ad = absf(d);
        k64_vec3_t p = add(lamp, V(k64_cosf(beam_a) * d, -0.1f * ad, k64_sinf(beam_a) * d));
        k64_glow_add(&glows, &glow, p, 1.0f + 0.32f * ad, rgba(1, 0.95f, 0.75f, k * 0.24f * (1.f - (float)b / 8.f)), K64_GLOW_SOFT);
      }
  }
}

// ---- drawing -----------------------------------------------------------------------------------
static void basis(k64_mat4_t *m, const frame_t *f) {
  k64_mat4_identity(m);
  m->m[0][0] = f->ax.x; m->m[0][1] = f->ax.y; m->m[0][2] = f->ax.z;
  m->m[1][0] = f->ay.x; m->m[1][1] = f->ay.y; m->m[1][2] = f->ay.z;
  m->m[2][0] = f->az.x; m->m[2][1] = f->az.y; m->m[2][2] = f->az.z;
  m->m[3][0] = f->pos.x; m->m[3][1] = f->pos.y; m->m[3][2] = f->pos.z;
}
// viewproj x model x (1 / UNIT) to fixed point
static void load_mtx(k64_kgfx_list_t *l, k64_mtxfx_t *out, const k64_mat4_t *viewproj, const k64_mat4_t *model) {
  k64_mat4_t sc, m, mvp;
  k64_mat4_scale(&sc, 1.f / UNIT, 1.f / UNIT, 1.f / UNIT);
  k64_mat4_mul(&m, model, &sc);
  k64_mat4_mul(&mvp, viewproj, &m);
  k64_mtx_to_fixed(out, &mvp);
  k64_kgfx_mtx(l, out);
}

static void mat_scale_all(k64_mat4_t *m, float k) {
  for (int c = 0; c < 4; c++)
    for (int r = 0; r < 4; r++) m->m[c][r] *= k;
}

// Outline hulls are drawn only this close to the eye.
static bool ink_near(k64_vec3_t eye, k64_vec3_t p) {
  float dx = p.x - eye.x, dz = p.z - eye.z;
  return dx * dx + dz * dz < 70.f * 70.f;
}

static void draw(const k64_mat4_t *viewproj, const k64_mat4_t *view, k64_vec3_t eye, bool audio) {
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, LIST_N);
  if (audio) k64_kgfx_audio(&l, recs);
  k64_kgfx_viewport(&l, &vp);
  k64_kgfx_light_t lt[2] = {
    { sky.key_dir, sky.key[0], sky.key[1], sky.key[2] },
    { sky.fill_dir, sky.fill[0], sky.fill[1], sky.fill[2] },
  };
  // sky around the eye (dome in its own units), then the sea grid
  k64_mat4_t place, m;
  k64_mat4_identity(&place);
  place.m[0][0] = place.m[1][1] = place.m[2][2] = 1.f / UNIT;
  place.m[3][0] = eye.x; place.m[3][2] = eye.z;
  k64_mat4_mul(&m, viewproj, &place);
  k64_mtx_to_fixed(&mtx_sky, &m);
  k64_sky_stars_scale(&sky, &m, &vp);
  k64_kgfx_mtx(&l, &mtx_sky);
  k64_sky_draw(&l, &sky);
  place.m[3][0] = sea.origin.x; place.m[3][2] = sea.origin.z;
  k64_mat4_mul(&m, viewproj, &place);
  k64_mtx_to_fixed(&mtx_sea, &m);
  k64_kgfx_mtx(&l, &mtx_sea);
  k64_water_draw(&l, &sea);
  // island, buoys: lit by the sky
  k64_mat4_t id, model;
  k64_mat4_identity(&id);
  load_mtx(&l, &mtx_world, viewproj, &id);
  if (sail_mode) {
    // sailing track: everything cel shaded (matcap by texgen) with ink outlines. After the first
    // bind only the ink goes in between, so the matcap stays in TMEM (rebind).
    // Culled on the CPU: nothing outside the frustum goes to the RSP, the outline hulls only near
    // the eye (a far outline is thinner than a pixel), and the voyage has no race buoys.
    k64_mat4_t mv;
    k64_frustum_t fr;
    k64_frustum_from_matrix(&fr, viewproj);
    k64_toon_bind(&l, &toon, &tg_world, view);
    k64_geo_draw(&l, isle_g.v, isle_g.nq);
    k64_toon_ink(&l, &toon);
    k64_geo_draw(&l, isle_ink, isle_g.nq);
    for (int i = 0; i < NBUOY && play_kind != PLAY_VOYAGE; i++) {
      if (!k64_frustum_sphere(&fr, buoy[i].pos, 3.f)) continue;
      basis(&model, &buoy[i]);
      load_mtx(&l, &mtx_buoy[i], viewproj, &model);
      k64_mat4_mul(&mv, view, &model);
      k64_toon_rebind(&l, &toon, &tg_buoy[i], &mv);
      k64_geo_draw(&l, buoy_g.v, buoy_g.nq);
      if (!ink_near(eye, buoy[i].pos)) continue;
      k64_toon_ink(&l, &toon);
      k64_geo_draw(&l, buoy_ink, buoy_g.nq);
    }
    int inked = 0;
    for (int i = 0; i < NRACER && (i == 0 || rivals_on); i++) {
      const racer_t *r = &racer[i];
      int c = boat_idx[i], cam = r->boom > 0.f ? 1 : 0;   // sails belly to leeward
      if (i && !k64_frustum_sphere(&fr, r->f.pos, 12.f)) continue;
      basis(&model, &r->f);
      load_mtx(&l, &mtx_boat[i], viewproj, &model);
      k64_mat4_mul(&mv, view, &model);
      k64_toon_rebind(&l, &toon, &tg_boat[i], &mv);
      k64_geo_draw(&l, yacht_g[c].v, yacht_g[c].nq);
      k64_geo_draw(&l, jib_g[cam].v, jib_g[cam].nq);
      // the inked hull is a second pass of the whole hull (~1.5 ms of RSP each): the player always,
      // and one rival when it is close by
      float rdx = r->f.pos.x - eye.x, rdz = r->f.pos.z - eye.z;
      if (i == 0 || (rdx * rdx + rdz * rdz < 26.f * 26.f && !inked++)) {
        k64_toon_ink(&l, &toon);
        k64_geo_draw(&l, yacht_ink[c], yacht_g[c].nq);
      }
      // rig: the boat frame turned about the mast by the boom angle
      float cb = k64_cosf(r->boom), sb = k64_sinf(r->boom);
      frame_t rig = { frame_point(&r->f, V(MAST_X, 0, 0)), add(mul(r->f.ax, cb), mul(r->f.az, sb)), r->f.ay,
                      add(mul(r->f.ax, -sb), mul(r->f.az, cb)) };
      basis(&model, &rig);
      load_mtx(&l, &mtx_rig[i], viewproj, &model);
      k64_mat4_mul(&mv, view, &model);
      k64_toon_rebind(&l, &toon, &tg_rig[i], &mv);
      k64_geo_draw(&l, main_g[c][cam].v, main_g[c][cam].nq);
    }
    if (play_kind == PLAY_VOYAGE) {
      // beach islands: the matcap wants the unscaled view x model, the scale goes in the matrix
      roll_buf ^= 1;
      roll_nq = 0;
      for (int i = 0; i < NBEACH; i++) {
        float k = beach_at[i].k, dx = beach_f[i].pos.x - eye.x, dz = beach_f[i].pos.z - eye.z;
        if (!k64_frustum_sphere(&fr, beach_f[i].pos, 36.f * k)) continue;
        basis(&model, &beach_f[i]);
        k64_mat4_mul(&mv, view, &model);
        for (int c = 0; c < 3; c++)
          for (int r = 0; r < 3; r++) model.m[c][r] *= k;
        load_mtx(&l, &mtx_beach[i], viewproj, &model);
        k64_toon_rebind(&l, &toon, &tg_beach[i], &mv);
        k64_geo_draw(&l, beach_g.v, beach_g.nq);
        // surf: each front comes in fast and slows as it shoals, growing; it breaks just off the
        // beach and its wash runs up the sand and slides back under the sea
        int near = dx * dx + dz * dz < 190.f * 190.f;
        if (near && !roll_nq) {                      // rollers: one island at a time (the first in range)
          k64_geo_t rg;
          k64_geo_init(&rg, roll_v[roll_buf], ROLL_Q, UNIT);
          for (int w = 0; w < NFRONT; w++) {
            float ph = sea.t * 0.13f + (float)w / NFRONT + (float)i * 0.37f;
            ph -= k64_floorf(ph);
            if (ph < 0.8f) roll_build(&rg, i, w, ph);
          }
          roll_nq = rg.nq;
          k64_dcache_writeback(roll_v[roll_buf], sizeof roll_v[0]);
          if (roll_nq) k64_geo_draw(&l, rg.v, rg.nq);
          roll_nq |= 0x10000;
        }
        for (int w = 0; w < NFRONT && near; w++) {
          float ph = sea.t * 0.13f + (float)w / NFRONT + (float)i * 0.37f;
          ph -= k64_floorf(ph);
          k64_mat4_t sm, ms;
          if (ph > 0.6f) {
            float u = ph < 0.8f ? (ph - 0.6f) * 5.f : (1.f - ph) * 5.f;
            float s = 1.17f - 0.3f * (ph < 0.8f ? 1.f - (1.f - u) * (1.f - u) : u * u);
            k64_mat4_scale(&sm, s, s, s);
            sm.m[3][1] = BEACH_R * SAND_K * (1.f - s);   // about the apex of the sand cone
            k64_mat4_mul(&ms, &model, &sm);
            load_mtx(&l, &mtx_surf[i][w], viewproj, &ms);
            k64_geo_draw(&l, wash_g.v, wash_g.nq);
          }
        }
        if (dx * dx + dz * dz > 170.f * 170.f) continue;
        load_mtx(&l, &mtx_beach2[i], viewproj, &model);   // the wash moved the matrix
        k64_toon_ink(&l, &toon);
        k64_geo_draw(&l, beach_ink, beach_g.nq);
      }
      // spot markers still to do
      for (int i = 0; i < NSPOT; i++) {
        if (spot[i].done) continue;
        int k = spot[i].kind;
        if (!k64_frustum_sphere(&fr, spot_f[i].pos, 6.f)) continue;
        basis(&model, &spot_f[i]);
        load_mtx(&l, &mtx_spot[i], viewproj, &model);
        k64_mat4_mul(&mv, view, &model);
        k64_toon_rebind(&l, &toon, &tg_spot[i], &mv);
        k64_geo_draw(&l, mark_g[k].v, mark_g[k].nq);
        if (!ink_near(eye, spot_f[i].pos)) continue;
        k64_toon_ink(&l, &toon);
        k64_geo_draw(&l, mark_ink[k], mark_g[k].nq);
      }
      // the net: the cork ring (1 m in the model) scaled to its radius
      float nr = voy_net_r();
      if (nr > 0.f) {
        frame_t f = { voy_side(4.2f), { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
        basis(&model, &f);
        k64_mat4_mul(&mv, view, &model);
        model.m[0][0] = nr; model.m[2][2] = nr;
        load_mtx(&l, &mtx_net, viewproj, &model);
        k64_toon_rebind(&l, &toon, &tg_net, &mv);
        k64_geo_draw(&l, net_g.v, net_g.nq);
      }
      // the chest comes up turning beside the yacht
      if (voy_state == VOY_SHOW && voy_chest) {
        frame_t f;
        f.pos = add(voy_side(3.6f), V(0, -1.2f + 2.4f * sat(voy_t / 1.2f), 0));
        make_frame(&f, voy_t * 2.2f, 0.f, 0.f);
        basis(&model, &f);
        load_mtx(&l, &mtx_chest, viewproj, &model);
        k64_mat4_mul(&mv, view, &model);
        k64_toon_rebind(&l, &toon, &tg_chest, &mv);
        k64_geo_draw(&l, chest_g.v, chest_g.nq);
        k64_toon_ink(&l, &toon);
        k64_geo_draw(&l, chest_ink, chest_g.nq);
      }
      // fish jumping: over the net while it is out, else over the nearest fishing ground
      bool netting = voy_state == VOY_CAST || voy_state == VOY_HAUL || (voy_state == VOY_SHOW && !voy_chest && voy_net > 0);
      bool ground = voy_state == VOY_SAIL && voy_spot >= 0 && spot[voy_spot].kind == SPOT_FISH;
      for (int i = 0; i < NFISH && (netting || ground); i++) {
        float ph = race_t * (netting ? 0.9f : 0.45f) + (float)i * 0.37f, n = k64_floorf(ph), t = (ph - n) * 2.f;
        if (t > 1.f) continue;                 // under water half the time
        k64_vec3_t c = netting ? voy_side(4.2f) : spot[voy_spot].p;
        float a = n * 2.4f + (float)i * 2.1f, rr = netting ? 1.2f : 3.5f;
        k64_vec3_t d = V(k64_cosf(a * 1.7f), 0, k64_sinf(a * 1.7f));
        k64_vec3_t o = add(c, V(k64_cosf(a) * rr, 0, k64_sinf(a) * rr));
        float hgt = 1.3f, up = hgt * 4.f * (1.f - 2.f * t) / 1.8f;   // slope of the arc: dy / dx
        frame_t f;
        f.pos = add(o, mul(d, (t - 0.5f) * 1.8f));
        f.pos.y = k64_water_height_approx(&sea, f.pos.x, f.pos.z) - 0.25f + hgt * 4.f * t * (1.f - t);
        f.ax = k64_vec3_normalize(V(d.x, up, d.z));
        f.az = V(-d.z, 0, d.x);
        f.ay = V(f.az.y * f.ax.z - f.az.z * f.ax.y, f.az.z * f.ax.x - f.az.x * f.ax.z, f.az.x * f.ax.y - f.az.y * f.ax.x);
        basis(&model, &f);
        load_mtx(&l, &mtx_fish[i], viewproj, &model);
        k64_mat4_mul(&mv, view, &model);
        k64_toon_rebind(&l, &toon, &tg_fish[i], &mv);
        k64_geo_draw(&l, fish_g.v, fish_g.nq);
      }
    }
  } else {
    k64_kgfx_lights_set(&lt_world, lt, 2, sky.amb[0], sky.amb[1], sky.amb[2], &id);
    k64_kgfx_lights(&l, &lt_world);
    k64_mat_bind(&l, &solid);
    k64_geo_draw(&l, isle_g.v, isle_g.nq);
    for (int i = 0; i < NBUOY; i++) {
      basis(&model, &buoy[i]);
      load_mtx(&l, &mtx_buoy[i], viewproj, &model);
      k64_kgfx_lights_set(&lt_buoy[i], lt, 2, sky.amb[0], sky.amb[1], sky.amb[2], &model);
      k64_kgfx_lights(&l, &lt_buoy[i]);
      k64_geo_draw(&l, buoy_g.v, buoy_g.nq);
    }
    // boats: the baked models (hull + teak textures, flat parts lit by vertex colour), clip space
    // x CS for w precision (model units are small: ~BOAT_LEN / 8000 m)
    k64_mat4_t vpcs = *viewproj, sc_m;
    mat_scale_all(&vpcs, CS);
    k64_mat4_scale(&sc_m, 1.f / boat_upm, 1.f / boat_upm, 1.f / boat_upm);
    k64_kgfx_viewport(&l, &vp_u);
    for (int i = 0; i < NRACER && (i == 0 || rivals_on); i++) {
      k64_mat4_t world;
      basis(&model, &racer[i].f);
      k64_mat4_mul(&world, &model, &sc_m);
      k64_model_prepare(&boat_m[boat_idx[i]], &vpcs, &world, lt, 2, sky.amb[0], sky.amb[1], sky.amb[2]);
      k64_model_draw(&l, &boat_m[boat_idx[i]]);
    }
    k64_kgfx_viewport(&l, &vp);
  }
  // world space: wind lines, glows, rain / snow
  place.m[3][0] = 0; place.m[3][2] = 0;
  k64_mat4_mul(&m, viewproj, &place);
  k64_kgfx_mtx(&l, &mtx_world);
  if (wind_on) k64_wind_draw(&l, &wind);
  // toon sea: foam, wakes and surf alpha blended (additive wraps round over the bright water)
  k64_glow_draw(&l, sail_mode ? &ring_glow : &glow, &glows, &m, &vp, true);
  k64_glow_draw(&l, &ring_glow, &rings, &m, &vp, true);
  k64_weather_draw(&l, &wx, &glow, &m, &vp);
  k64_kgfx_end(&l);
  k64_dcache_writeback(&mtx_sky, sizeof mtx_sky);
  k64_dcache_writeback(&mtx_sea, sizeof mtx_sea);
  k64_dcache_writeback(&mtx_world, sizeof mtx_world);
  k64_dcache_writeback(mtx_buoy, sizeof mtx_buoy);
  k64_dcache_writeback(mtx_boat, sizeof mtx_boat);
  k64_dcache_writeback(mtx_rig, sizeof mtx_rig);
  k64_dcache_writeback(mtx_spot, sizeof mtx_spot);
  k64_dcache_writeback(mtx_beach, sizeof mtx_beach);
  k64_dcache_writeback(mtx_surf, sizeof mtx_surf);
  k64_dcache_writeback(mtx_beach2, sizeof mtx_beach2);
  k64_dcache_writeback(mtx_fish, sizeof mtx_fish);
  k64_dcache_writeback(&mtx_net, sizeof mtx_net);
  k64_dcache_writeback(&mtx_chest, sizeof mtx_chest);
  k64_dcache_writeback(&lt_world, sizeof lt_world);
  k64_dcache_writeback(lt_buoy, sizeof lt_buoy);
  k64_kgfx_run(&l);
}

// ---- audio -------------------------------------------------------------------------------------
// Engine: an outboard two-stroke (k64/sfx.h: exhaust pulses, a little rough, muffled); the AI
// boats get a darker one. Water: low-passed noise; splash: decaying noise.
static void make_sounds(void) {
  k64_sfx_engine_t e = { .fires = ENG_F, .res = 2.2f, .decay = 0.3f, .rough = 0.22f, .tone = 0.35f,
                         .sub = 0.5f, .seed = 0x5EA, .amp = 14000 };
  k64_sfx_engine(eng_s, ENG_N, &e);
  e.tone = 0.15f, e.rough = 0.3f, e.seed = 0xB0A7;
  k64_sfx_engine(ai_s, ENG_N, &e);
  float lp = 0.f, lp2 = 0.f;
  for (int i = 0; i < NOISE_N; i++) {
    lp += (rnd() * 2.f - 1.f - lp) * 0.18f;
    lp2 += (lp - lp2) * 0.35f;
    noise_s[i] = (s16)clampf(lp2 * 60000.f, -30000.f, 30000.f);
  }
  noise_s[NOISE_N] = noise_s[0];
  lp = 0.f;
  for (int i = 0; i < SPL_N; i++) {
    float env = 1.f - (float)i / SPL_N;
    lp += (rnd() * 2.f - 1.f - lp) * 0.45f;
    splash_s[i] = (s16)clampf(lp * env * env * 50000.f, -30000.f, 30000.f);
  }
  splash_s[SPL_N] = 0;
  // UI blip: a sine with a soft third harmonic, fast decay (pitched by the voice step)
  for (int i = 0; i < BEEP_N; i++) {
    float t = (float)i / RATE, env = 1.f - (float)i / BEEP_N, a = sat((float)i / 40.f);
    float s = k64_sinf(t * 880.f * 2.f * K64_PI) + 0.25f * k64_sinf(t * 2640.f * 2.f * K64_PI);
    beep_s[i] = (s16)(s * env * env * a * 16000.f);
  }
  beep_s[BEEP_N] = 0;
  // chime: two rising bell notes (fundamental + an inharmonic partial each)
  for (int i = 0; i < CHIME_N; i++) {
    int half = CHIME_N * 2 / 5, k = i < half ? i : i - half;
    float f = i < half ? 784.f : 1175.f, t = (float)k / RATE;
    float env = 1.f - (float)k / (float)(i < half ? half : CHIME_N - half), a = sat((float)k / 30.f);
    float s = k64_sinf(t * f * 2.f * K64_PI) + 0.35f * k64_sinf(t * f * 2.76f * 2.f * K64_PI) * env;
    chime_s[i] = (s16)(s * env * env * a * 13000.f);
  }
  chime_s[CHIME_N] = 0;
  // thunder: deep rumbling noise, a crack at the start and a long uneven tail
  lp = lp2 = 0.f;
  for (int i = 0; i < THUN_N; i++) {
    float u = (float)i / THUN_N, env = (1.f - u) * (1.f - u) * sat((float)i / 60.f);
    float rumble = 0.55f + 0.45f * k64_sinf(u * 31.f) * k64_sinf(u * 7.3f + 1.f);
    lp += (rnd() * 2.f - 1.f - lp) * (0.10f + 0.5f * (1.f - u) * (1.f - u) * (1.f - u));
    lp2 += (lp - lp2) * 0.3f;
    thun_s[i] = (s16)clampf(lp2 * env * rumble * 150000.f, -30000.f, 30000.f);
  }
  thun_s[THUN_N] = 0;
  // whoosh: noise whose colour sweeps up and back, swelling in the middle
  lp = 0.f;
  for (int i = 0; i < WHO_N; i++) {
    float u = (float)i / WHO_N, hump = k64_sinf(u * K64_PI);
    lp += (rnd() * 2.f - 1.f - lp) * (0.04f + 0.5f * hump * hump);
    who_s[i] = (s16)clampf(lp * hump * 45000.f, -30000.f, 30000.f);
  }
  who_s[WHO_N] = 0;
  k64_dcache_writeback(eng_s, sizeof eng_s);
  k64_dcache_writeback(ai_s, sizeof ai_s);
  k64_dcache_writeback(noise_s, sizeof noise_s);
  k64_dcache_writeback(splash_s, sizeof splash_s);
  k64_dcache_writeback(beep_s, sizeof beep_s);
  k64_dcache_writeback(chime_s, sizeof chime_s);
  k64_dcache_writeback(thun_s, sizeof thun_s);
  k64_dcache_writeback(who_s, sizeof who_s);
}

// effect voices; the music takes the mixer voices from V_NFX up
enum { V_ENG, V_RUSH, V_AI1, V_AI2, V_SPLASH, V_SEA, V_ENG2, V_UI, V_FX, V_NFX };
static u32 eng_step(float hz) { return k64_sfx_engine_step(hz, ENG_N, ENG_F, RATE); }
static float eng_hz = 40.f;               // player firing rate, smoothed
static float fx_gain = 1.f, flash_prev;

static void audio_start(void) {
  k64_voice_t *v = mixer.v;
  k64_voice_play(&v[V_ENG], eng_s, ENG_N, 0, eng_step(40.f), 0, 0);
  k64_voice_play(&v[V_ENG2], eng_s, ENG_N, ENG_N / 2, eng_step(20.f), 0, 0);
  k64_voice_play(&v[V_RUSH], noise_s, NOISE_N, 0, 0x10000, 0, 0);
  k64_voice_play(&v[V_AI1], ai_s, ENG_N, 0, eng_step(45.f), 0, 0);
  k64_voice_play(&v[V_AI2], ai_s, ENG_N, ENG_N / 3, eng_step(48.f), 0, 0);
  k64_voice_play(&v[V_SEA], noise_s, NOISE_N, 0, 0x6000, 0, 0);
}

static void one_shot(int voice, const s16 *s, u32 n, u32 step, float vol) {
  s16 q = (s16)(vol * fx_gain);
  k64_voice_play(&mixer.v[voice], s, n, K64_NO_LOOP, step, q, q);
}

// Pitch and volumes from the race; AI engines panned by where they are from the camera; the
// one-shot effects the game asked for (sfx()). Behind the title and menus everything is quieter.
static void audio_update(k64_vec3_t eye, k64_vec3_t right) {
  k64_voice_t *v = mixer.v;
  const racer_t *p = &racer[0];
  float asp = absf(p->speed);
  bool playing = fe_state() == FE_PLAY || fe_state() == FE_PAUSE;
  fx_gain += ((playing ? 1.f : 0.4f) - fx_gain) * 0.2f;
  float g = fx_gain;
  if (sail_mode) {
    // under sail: no engines; the hull through the water and the wind in the rig
    k64_voice_volume(&v[V_ENG], 0, 0, FRAMES);
    k64_voice_volume(&v[V_ENG2], 0, 0, FRAMES);
    k64_voice_volume(&v[V_AI1], 0, 0, FRAMES);
    k64_voice_volume(&v[V_AI2], 0, 0, FRAMES);
    s16 rv = (s16)(clampf(asp * 650.f, 0.f, 5500.f) * g);
    v[V_RUSH].step = 0x9000 + (u32)(asp * 1800.f);
    k64_voice_volume(&v[V_RUSH], rv, rv, FRAMES);
    // the wind comes from one side: louder in that ear
    float rel = k64_sinf(wrap_pi(wind_head + K64_PI - p->head));
    float wv = (1100.f + wind_ms * 240.f + sea_h * 1500.f) * g;
    if (beach_on) wv += 4200.f * sat(1.f - beach_near / 55.f) * (0.7f + 0.3f * k64_sinf(sea.t * 1.26f)) * g;   // surf on the beach
    v[V_SEA].step = 0x4800 + (u32)(wind_ms * 0x380);
    k64_voice_volume(&v[V_SEA], (s16)(wv * (1.f - 0.3f * rel)), (s16)(wv * (1.f + 0.3f * rel)), FRAMES);
  } else {
    // firing rate: idle ~38 Hz, ~150 Hz flat out, revs up when the prop leaves the water and on
    // boost; eased so throttle steps do not jump in pitch
    float hz = 38.f + asp * 4.2f + absf(p->thr) * 18.f + (p->air ? 30.f : 0.f) + (p->boosting ? 14.f : 0.f);
    eng_hz += (hz - eng_hz) * (hz > eng_hz ? 0.25f : 0.12f);
    float wob = 1.f + (rnd() - 0.5f) * 0.012f;
    v[V_ENG].step = eng_step(eng_hz * wob);
    v[V_ENG2].step = eng_step(eng_hz * 0.5f);
    float load = absf(p->thr), lean = clampf(p->lean * 0.8f, -0.3f, 0.3f);
    float ev = (3000.f + 3000.f * load + 90.f * asp) * g;
    k64_voice_volume(&v[V_ENG], (s16)(ev * (1.f - lean)), (s16)(ev * (1.f + lean)), FRAMES);
    s16 ev2 = (s16)((1500.f + 1800.f * load) * g);
    k64_voice_volume(&v[V_ENG2], ev2, ev2, FRAMES);
    s16 rv = p->air ? 0 : (s16)(clampf(asp * 450.f, 0.f, 8000.f) * g);
    v[V_RUSH].step = 0xC000 + (u32)(asp * 1500.f);
    k64_voice_volume(&v[V_RUSH], rv, rv, FRAMES);
    for (int i = 1; i < NRACER; i++) {
      const racer_t *r = &racer[i];
      k64_vec3_t d = V(r->f.pos.x - eye.x, 0, r->f.pos.z - eye.z);
      float dist = k64_sqrtf(d.x * d.x + d.z * d.z + 1e-4f);
      float pan = clampf((d.x * right.x + d.z * right.z) / dist, -1.f, 1.f);
      float vol = rivals_on ? 4500.f / (1.f + dist / 12.f) * (0.5f + absf(r->thr)) * g : 0.f;
      v[V_AI1 + i - 1].step = eng_step(40.f + absf(r->speed) * 4.f + (float)i * 3.f);
      k64_voice_volume(&v[V_AI1 + i - 1], (s16)(vol * (1.f - pan) * 0.7f), (s16)(vol * (1.f + pan) * 0.7f), FRAMES);
    }
    // the sea, and the rain on it: brighter and louder as it pours
    s16 sv = (s16)((1200.f + sea_h * 5000.f + wx.cur.rain * 3500.f) * g);
    v[V_SEA].step = 0x6000 + (u32)(wx.cur.rain * 0xB000);
    k64_voice_volume(&v[V_SEA], sv, sv, FRAMES);
  }
  if (splash_pending) {
    s16 vol = (s16)((5000.f + 9000.f * splash_vol) * g);
    k64_voice_play(&v[V_SPLASH], splash_s, SPL_N, K64_NO_LOOP, 0x10000, vol, vol);
    splash_pending = 0;
  }
  // thunder follows the lightning
  if (wx.cur.flash > 0.5f && flash_prev <= 0.5f) sfx(SFX_THUNDER);
  flash_prev = wx.cur.flash;
  u32 q = sfx_pend;
  sfx_pend = 0;
  // one voice for the interface sounds, one for the big ones: later lines win
  if (q & 1u << SFX_TICK) one_shot(V_UI, beep_s, BEEP_N / 3, 0x30000, 2600.f);
  if (q & 1u << SFX_GATE) one_shot(V_UI, beep_s, BEEP_N, 0x18000, 5200.f);
  if (q & 1u << SFX_COUNT) one_shot(V_UI, beep_s, BEEP_N, 0x10000, 8000.f);
  if (q & 1u << SFX_BAD) one_shot(V_UI, beep_s, BEEP_N, 0x5000, 9000.f);
  if (q & 1u << SFX_LAP) one_shot(V_UI, chime_s, CHIME_N, 0x10000, 8500.f);
  if (q & 1u << SFX_GOOD) one_shot(V_UI, chime_s, CHIME_N, 0x15000, 8500.f);
  if (q & 1u << SFX_GO) one_shot(V_UI, chime_s, CHIME_N, 0x1AAAA, 9500.f);
  if (q & 1u << SFX_CAST) { one_shot(V_FX, who_s, WHO_N, 0x18000, 7000.f); splash_pending = 1; splash_vol = 0.3f; }
  if (q & 1u << SFX_BOOST) one_shot(V_FX, who_s, WHO_N, 0x10000, 9000.f);
  if (q & 1u << SFX_THUNDER) one_shot(V_FX, thun_s, THUN_N, 0x7000 + (u32)(rnd() * 0x3000), 15000.f);
}

// ---- self-test ---------------------------------------------------------------------------------
static u32 fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; k64_printf("[100] FAIL " __VA_ARGS__); } } while (0)

static void selftest_cpu(void) {
  const float dt = 1.f / 30;
  racer_t t = { 0 };
  racer_reset(&t, 1);
  // throttle: near top speed (15 .. 25 m/s) after 5 s
  for (int i = 0; i < 150; i++) racer_step(&t, 1.f, 0.f, false, dt);
  CHECK(t.speed > 15.f && t.speed < 25.f, "top speed %d dm/s\n", (int)(t.speed * 10));
  // stick right turns right: the heading grows (k64_yaw_right is d forward / d heading)
  float h0 = t.head;
  for (int i = 0; i < 10; i++) racer_step(&t, 1.f, 1.f, false, dt);
  float dh = wrap_pi(t.head - h0);
  CHECK(dh > 0.2f, "turn %d mrad\n", (int)(dh * 1000));
  // the island pushes out
  t.f.pos = V(3.f, 0, 2.f);
  racer_step(&t, 0.f, 0.f, false, dt);
  float d = k64_sqrtf(t.f.pos.x * t.f.pos.x + t.f.pos.z * t.f.pos.z);
  CHECK(d >= ISLAND_R - 0.01f, "island %d cm\n", (int)(d * 100));
  // dropped from 3 m above the local surface: flies, then lands with a splash
  racer_reset(&t, 1);
  { float p, q; t.f.pos.y = sample_water(t.f.pos.x, t.f.pos.z, V(0, 0, -1), 2.4f, 0.9f, &p, &q) + 3.f; }
  t.air = true;
  int land = -1;
  for (int i = 0; i < 60 && land < 0; i++) {
    racer_step(&t, 0.f, 0.f, false, dt);
    if (t.splash > 0.f) land = i;
  }
  CHECK(land > 5 && land < 30 && !t.air, "landing frame %d\n", land);
  // gates in order make a lap
  racer_reset(&t, 1);
  for (int g = 1; g <= NGATE; g++) {
    t.f.pos = gate_c[g % NGATE];
    racer_gates(&t, (float)g);
  }
  CHECK(t.lap == 2 && t.gate == 1 && t.best > 7.9f && t.best < 8.1f, "lap %d gate %d best %d\n", t.lap, t.gate,
        (int)(t.best * 10));
  // AI gets round a whole lap in under a minute
  racer_reset(&t, 2);
  t.skill = 0.95f;
  t.line = 1.f;
  float tt = 0.f;
  while (t.lap < 2 && tt < 60.f) {
    racer_ai(&t, dt);
    racer_gates(&t, tt);
    tt += dt;
  }
  CHECK(t.lap == 2, "AI lap %d gate %d after %d s\n", t.lap, t.gate, (int)tt);
  // engine + water make sound (the CPU mixer, same records as the RSP)
  audio_start();
  k64_voice_volume(&mixer.v[V_ENG], 8000, 8000, 0);
  k64_voice_volume(&mixer.v[V_RUSH], 4000, 4000, 0);
  u32 n = k64_mixer_build(&mixer, recs, MAXREC, test_buf, FRAMES);
  k64_mixer_run_cpu(recs);
  k64_dcache_invalidate(test_buf, sizeof test_buf);
  float e = 0.f;
  for (int i = 0; i < FRAMES * 2; i += 2) e += absf((float)test_buf[i]);
  e /= FRAMES;
  CHECK(n > 0 && e > 1000.f, "audio recs %u level %d\n", n, (int)e);
  for (int i = 0; i < K64_MIXER_VOICES; i++) mixer.v[i].on = false;
}

static void check_frame(const k64_surface_t *fb) {
  int water = 0, white = 0, red = 0;
  for (int x = 8; x < W; x += 16) {
    u16 p = ((const u16 *)fb->pixels)[(H - 24) * fb->width + x];
    int r = ((p >> 11) & 31) * 8, g = ((p >> 6) & 31) * 8, b = ((p >> 1) & 31) * 8;
    if (b + g > r * 2 && b + g > 40) water++;
  }
  // the player boat sits in the lower middle of the chase view: white topsides, red stripe
  for (int y = 110; y < 200; y++)
    for (int x = 100; x < 220; x++) {
      u16 p = ((const u16 *)fb->pixels)[y * fb->width + x];
      int r = (p >> 11) & 31, g = (p >> 6) & 31, b = (p >> 1) & 31;
      if (r > 18 && g > 18 && b > 18) white++;
      if (r > 14 && g < r / 2 && b < r / 2) red++;
    }
  CHECK(water > 10 || sky.day < 0.3f, "water samples %d\n", water);   // night water is near black
  CHECK(sail_mode || white + red > 60, "boat pixels white %d red %d\n", white, red);   // chase view: deck, hatch, stripe
}

extern const u8 f_title[], f_menu[];
static k64_font_t font_title, font_menu;

// HUD pieces on the RDP: translucent rectangles and flat triangles in the primitive colour.
static void hud_flat(void) {
  k64_rdp_set_other_modes(K64_OM_1C_XLU);
  k64_rdp_set_combine(K64_CC_PRIM);
}
static void hud_rect(int x0, int y0, int x1, int y1, u32 col) {
  k64_rdp_set_prim_color(col);
  k64_rdp_fill_rect(x0, y0, x1, y1);
}
static void hud_tri(float x0, float y0, float x1, float y1, float x2, float y2) {
  k64_svtx_t a = { .x = x0, .y = y0, .inv_w = 1.f }, b = { .x = x1, .y = y1, .inv_w = 1.f }, c = { .x = x2, .y = y2, .inv_w = 1.f };
  k64_rdp_tri(0, 0, &a, &b, &c);
}
static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
// Text in the menu font centred on x, with a drop shadow.
static void hud_centre(const k64_font_t *f, int x, int y, u32 col, const char *s) {
  k64_font_set_shadow(1, 1, 0x000000C0);
  k64_font_draw(f, x - k64_font_width(f, s) / 2, y, col, s);
  k64_font_set_shadow(0, 0, 0);
  k64_tex_tmem_forget();
  k64_rmode_forget();
}

// Voyage HUD: compass tape with the wind and the nearest spot marked, wind dial (arrow = where the
// wind blows, bow up), speed and point of sail, the catch, time to sunset and the minigame bars.
static void hud_voyage(u32 frame) {
  const racer_t *p = &racer[0];
  const float deg = 180.f / K64_PI;
  // compass tape: 1 px per degree, 56 degrees either side of the bow
  hud_flat();
  hud_rect(102, 8, 218, 25, 0x00182CB0);
  hud_rect(102, 25, 218, 26, 0xFFFFFFC0);
  for (int k = 0; k < 24; k++) {
    float d = wrap_pi((float)k * (K64_PI / 12.f) - p->head) * deg;
    if (d < -54.f || d > 54.f) continue;
    int x = 160 + (int)d;
    hud_rect(x, (k % 6) == 0 ? 17 : (k & 1) ? 22 : 20, x + 1, 25, 0xFFFFFFE0);
  }
  // markers under the tape: where the wind comes from (white), the nearest spot (its colour)
  float wd = clampf(wrap_pi(wind_head + K64_PI - p->head) * deg, -56.f, 56.f);
  k64_rdp_set_prim_color(0xFFFFFFFF);
  hud_tri(160.f + wd, 27.f, 164.f + wd, 33.f, 156.f + wd, 33.f);
  if (voy_spot >= 0 && voy_state == VOY_SAIL) {
    float want = k64_atan2f(spot[voy_spot].p.x - p->f.pos.x, -(spot[voy_spot].p.z - p->f.pos.z));
    float sd = clampf(wrap_pi(want - p->head) * deg, -56.f, 56.f);
    k64_rdp_set_prim_color(spot[voy_spot].kind == SPOT_GOLD ? 0xFFD030FF : 0x40E0FFFF);
    hud_tri(160.f + sd, 27.f, 165.f + sd, 35.f, 155.f + sd, 35.f);
  }
  // nearest beach not yet visited: sand-coloured diamond
  {
    int nb = -1;
    float best = 1e18f;
    for (int i = 0; i < NBEACH; i++) {
      float bx = beach_at[i].x - p->f.pos.x, bz = beach_at[i].z - p->f.pos.z, b2 = bx * bx + bz * bz;
      if (!beach_done[i] && b2 < best) { best = b2; nb = i; }
    }
    if (nb >= 0 && voy_state == VOY_SAIL) {
      float want = k64_atan2f(beach_at[nb].x - p->f.pos.x, -(beach_at[nb].z - p->f.pos.z));
      float bd = clampf(wrap_pi(want - p->head) * deg, -56.f, 56.f);
      k64_rdp_set_prim_color(0xF4DC98FF);
      hud_tri(160.f + bd, 27.f, 163.f + bd, 31.f, 157.f + bd, 31.f);
      hud_tri(157.f + bd, 31.f, 163.f + bd, 31.f, 160.f + bd, 35.f);
    }
  }
  hud_rect(159, 6, 161, 12, 0xFF5030FF);     // lubber line
  // wind dial
  hud_rect(268, 8, 312, 52, 0x00182CB0);
  float a = wrap_pi(wind_head - p->head), sx = k64_sinf(a), sy = -k64_cosf(a), cx = 290.f, cy = 30.f;
  k64_rdp_set_prim_color(0xFFFFFFFF);
  hud_tri(cx + sx * 17.f, cy + sy * 17.f, cx + sx * 5.f - sy * 7.f, cy + sy * 5.f + sx * 7.f, cx + sx * 5.f + sy * 7.f, cy + sy * 5.f - sx * 7.f);
  hud_tri(cx + sx * 6.f - sy * 2.5f, cy + sy * 6.f + sx * 2.5f, cx - sx * 16.f - sy * 2.5f, cy - sy * 16.f + sx * 2.5f,
          cx - sx * 16.f + sy * 2.5f, cy - sy * 16.f - sx * 2.5f);
  hud_tri(cx + sx * 6.f - sy * 2.5f, cy + sy * 6.f + sx * 2.5f, cx - sx * 16.f + sy * 2.5f, cy - sy * 16.f - sx * 2.5f,
          cx + sx * 6.f + sy * 2.5f, cy + sy * 6.f - sx * 2.5f);
  // minigame bars
  if (voy_state == VOY_HAUL) {
    hud_rect(88, 204, 232, 218, 0x00182CC0);
    hud_rect(90, 206, 90 + (int)(140.f * HAUL_LO), 216, 0x3060A0E0);
    hud_rect(90 + (int)(140.f * HAUL_LO), 206, 90 + (int)(140.f * HAUL_HI), 216, 0x30D060F0);
    hud_rect(90 + (int)(140.f * HAUL_HI), 206, 230, 216, (voy_over > 0.6f && (frame & 2)) ? 0xFFFFFFF0 : 0xE04030F0);
    int nx = 90 + (int)(140.f * voy_tension);
    hud_rect(nx - 1, 202, nx + 2, 220, 0xFFFFFFFF);
    hud_rect(88, 222, 232, 228, 0x00182CC0);
    hud_rect(90, 223, 90 + (int)(140.f * sat(voy_haul)), 227, 0xFFD030F0);
  } else if (voy_state == VOY_HOOK) {
    hud_rect(88, 204, 232, 218, 0x00182CC0);
    hud_rect(90, 206, 230, 216, 0x3060A0E0);
    float h = hook_half[voy_stage];
    hud_rect(90 + (int)(140.f * sat(voy_win - h)), 206, 90 + (int)(140.f * sat(voy_win + h)), 216, 0xFFD030F0);
    int nx = 90 + (int)(140.f * voy_cur);
    hud_rect(nx - 1, 202, nx + 2, 220, 0xFFFFFFFF);
  }
  k64_rmode_forget();
  // letters on the tape
  static const char *const card[4] = { "N", "E", "S", "W" };
  for (int k = 0; k < 4; k++) {
    float d = wrap_pi((float)k * (K64_PI / 2.f) - p->head) * deg;
    if (d > -50.f && d < 50.f) k64_text_printf(157 + (int)d, 9, k == 0 ? 0xFF6040FF : 0xFFFFFFFF, "%s", card[k]);
  }
  float kt = absf(p->speed) * 1.944f, twa = absf(wrap_pi(wind_head + K64_PI - p->head));
  const char *pos = twa < 0.42f ? "IN IRONS" : twa < 0.95f ? "CLOSE HAULED" : twa < 1.9f ? "BEAM REACH" : twa < 2.7f ? "BROAD REACH" : "RUNNING";
  k64_text_printf(272, 56, 0xFFFFFFFF, "%2d kt", (int)(wind_ms * 1.944f + 0.5f));
  k64_text_printf(256, 68, 0xFFE040FF, "%2d.%d kt", (int)kt, (int)(kt * 10.f) % 10);
  int pl = 0;
  while (pos[pl]) pl++;
  k64_text_printf(312 - 8 * pl, 80, twa < 0.42f ? 0xFF6040FF : 0xC0E0FFFF, "%s", pos);   // right aligned
  int left = free_roam ? 0 : (int)((VOY_END - hour) / day_rate);
  if (left < 0) left = 0;
  k64_text_printf(8, 20, 0x40E0FFFF, "FISH  %d", voy_fish);
  k64_text_printf(8, 32, 0xFFD030FF, "GOLD  %d", voy_gold);
  k64_text_printf(8, 44, 0xFFFFFFFF, "SPOTS %d/%d", voy_visited, NSPOT);
  if (free_roam) k64_text_printf(8, 56, 0x60FF80FF, "FREE SAIL  %s", pz_cam ? pz_cams[pz_cam] : "");
  else k64_text_printf(8, 56, left < 30 && (frame & 8) ? 0xFF6040FF : 0xFFB060FF, "SUNSET %d:%02d", left / 60, left % 60);
  char b[48];
  switch (voy_state) {
  case VOY_SAIL:
    if (beach_msg_t > 0.f) hud_centre(&font_menu, 160, 150, 0xFFD030FF, voy_msg);
    if (voy_spot < 0) break;
    if (voy_dist < VOY_REACH)
      hud_centre(&font_menu, 160, 204, 0xFFFFFFFF, spot[voy_spot].kind == SPOT_GOLD ? "R: DROP THE HOOK" : "R: CAST THE NET");
    else {
      k64_snprintf(b, sizeof b, "%s  %d m", spot[voy_spot].kind == SPOT_GOLD ? "TREASURE" : "FISHING GROUND", (int)voy_dist);
      k64_text_printf(160 - slen(b) * 4, 38, spot[voy_spot].kind == SPOT_GOLD ? 0xFFD030FF : 0x40E0FFFF, "%s", b);
    }
    break;
  case VOY_CAST: hud_centre(&font_menu, 160, 204, 0xFFFFFFFF, "THE NET GOES OUT..."); break;
  case VOY_HAUL:
    k64_snprintf(b, sizeof b, "HOLD A: STAY IN THE GREEN   %d FISH", voy_net);
    k64_text_printf(160 - slen(b) * 4, 190, 0xFFFFFFFF, "%s", b);
    break;
  case VOY_HOOK:
    k64_snprintf(b, sizeof b, "A ON THE GOLD   %d/3   TRIES %d", voy_stage + 1, voy_tries);
    k64_text_printf(160 - slen(b) * 4, 190, 0xFFFFFFFF, "%s", b);
    break;
  case VOY_SHOW: hud_centre(&font_menu, 160, 150, voy_chest ? 0xFFD030FF : 0xFFFFFFFF, voy_msg); break;
  }
  if (race_t < 5.f && voy_state == VOY_SAIL) hud_centre(&font_menu, 160, 104, 0xFFFFFFFF, "A: SHEET IN   B: BACK THE SAILS");
}

// Powerboat dashboard, bottom right, in the style of a digital instrument cluster: a round speed
// dial of lit segments sweeping 240 degrees (0 .. 100 km/h, numbered every 20 outside the arc, red
// from 80: only the boost gets there) with a pointer riding its rim, the speed in big digits in the
// middle and the boost meter as a segmented column at the side (orange and flashing while it burns).
#define DASH_SEG 30
static void hud_dash(u32 frame) {
  const racer_t *p = &racer[0];
  const float cx = 252.f, cy = 190.f, ro = 34.f, a_lo = K64_PI * 7.f / 6.f, sweep = K64_PI * 4.f / 3.f;
  float kmh = absf(p->speed) * 3.6f, t = sat(kmh / 100.f);
  int lit = (int)(t * DASH_SEG + 0.5f);
  u32 hot = (frame & 2) ? 0xFFA020FF : 0xFFE060FF;
  hud_flat();
  // panel with cut corners
  k64_rdp_set_prim_color(0x040A14B0);
  k64_rdp_fill_rect(196, 150, 318, 222);
  k64_rdp_fill_rect(208, 138, 306, 150);
  k64_rdp_fill_rect(208, 222, 306, 234);
  hud_tri(196.f, 150.f, 208.f, 138.f, 208.f, 150.f);
  hud_tri(306.f, 138.f, 318.f, 150.f, 306.f, 150.f);
  hud_tri(196.f, 222.f, 208.f, 222.f, 208.f, 234.f);
  hud_tri(306.f, 222.f, 318.f, 222.f, 306.f, 234.f);
  for (int i = 0; i < DASH_SEG; i++) {
    float a0 = a_lo - sweep * ((float)i + 0.1f) / DASH_SEG, a1 = a_lo - sweep * ((float)i + 0.9f) / DASH_SEG;
    float c0 = k64_cosf(a0), s0 = k64_sinf(a0), c1 = k64_cosf(a1), s1 = k64_sinf(a1);
    bool red = i >= DASH_SEG * 4 / 5, on = i < lit;
    float ri = on ? ro - 8.f : ro - 4.f;                          // lit segments are thicker
    k64_rdp_set_prim_color(on ? (p->boosting ? hot : red ? 0xFF4030FF : 0xE8F4FFFF) : red ? 0x902018A0 : 0x607088A0);
    hud_tri(cx + c0 * ro, cy - s0 * ro, cx + c1 * ro, cy - s1 * ro, cx + c1 * ri, cy - s1 * ri);
    hud_tri(cx + c0 * ro, cy - s0 * ro, cx + c1 * ri, cy - s1 * ri, cx + c0 * ri, cy - s0 * ri);
  }
  // pointer on the rim
  {
    float a = a_lo - sweep * t, c = k64_cosf(a), s = k64_sinf(a);
    k64_rdp_set_prim_color(p->boosting ? hot : 0xFFD030FF);
    hud_tri(cx + c * (ro + 1.f), cy - s * (ro + 1.f), cx + c * (ro + 6.f) - s * 3.f, cy - s * (ro + 6.f) - c * 3.f,
            cx + c * (ro + 6.f) + s * 3.f, cy - s * (ro + 6.f) + c * 3.f);
  }
  // boost column: ten cells, filled from the bottom
  int cells = (int)(p->boost * 10.f + 0.5f);
  for (int i = 0; i < 10; i++) {
    bool on = i < cells;
    hud_rect(309, 216 - i * 6, 315, 221 - i * 6, !on ? 0x30405890 : p->boosting ? hot : p->boost > 0.5f ? 0x40E0FFFF : 0x3090C0FF);
  }
  k64_rmode_forget();
  // numbers round the dial, the speed in big digits, unit and boost label
  for (int k = 0; k <= 5; k++) {
    float a = a_lo - sweep * (float)k / 5.f;
    int x = (int)(cx + k64_cosf(a) * (ro + 11.f)), y = (int)(cy - k64_sinf(a) * (ro + 9.f));
    k64_text_printf(x - (k == 0 ? 4 : k == 5 ? 12 : 8), y - 4, k >= 4 ? 0xFF6050FF : 0xC0D8F0FF, "%d", k * 20);
  }
  char b[8];
  k64_snprintf(b, sizeof b, "%d", (int)(kmh + 0.5f));
  hud_centre(&font_title, (int)cx, 171, p->boosting ? 0xFFE060FF : 0xFFFFFFFF, b);
  k64_tex_tmem_forget();
  k64_rmode_forget();
  k64_text_printf((int)cx - 16, 214, 0xC0D8F0FF, "km/h");
  k64_text_printf(308, 152, p->boost > 0.5f ? 0x40E0FFFF : 0x8090A0FF, "B");
}

// HUD of the finished frame (drawn straight on the RDP after the post chain).
static void hud(u32 frame, float hour, u32 cpu_us, u32 rsp_us) {
  racer_t *p = &racer[0];
  static const char *const nth[4] = { "", "1st", "2nd", "3rd" };
  int hh = (int)hour, mm = (int)((hour - (float)hh) * 60.f);
  int lt_s = (int)p->lap_t, lt_c = (int)((p->lap_t - (float)lt_s) * 100.f);
  if (sc.show_fps) k64_text_printf(8, 8, 0xFFFFFFFF, "kestrel64-sdk  100 sea race  %s", fails ? "FAIL" : "PASS");
  bool show = fe_state() == FE_PLAY || fe_state() == FE_PAUSE;   // no HUD behind the title and menus
  if (show && play_kind == PLAY_VOYAGE) {
    hud_voyage(frame);
    show = false;
  }
  if (show && free_roam) {
    k64_text_printf(8, 20, 0x60FF80FF, "FREE ROAM  %02d:%02d  %s", hh, mm, sea_names[sea_state]);
    k64_text_printf(8, 32, 0xC0E0FFFF, "%s  %s", k64_wx_names[wx.type], pz_cams[pz_cam]);
    hud_dash(frame);
    show = false;
  }
  if (show) k64_text_printf(8, 20, 0xFFE040FF, "LAP %d/%d  %s  %d:%02d.%02d", p->lap, laps, rivals_on ? nth[p->place] : "", lt_s / 60, lt_s % 60, lt_c);
  if (show && p->best < 1e8f) {
    int bs = (int)p->best;
    k64_text_printf(8, 32, 0xC0E0FFFF, "BEST %d:%02d.%02d", bs / 60, bs % 60, (int)((p->best - (float)bs) * 100.f));
  }
  if (show) hud_dash(frame);
  // direction of the next gate relative to the boat
  if (show) {
    k64_vec3_t c = gate_c[p->gate];
    float want = k64_atan2f(c.x - p->f.pos.x, -(c.z - p->f.pos.z)), diff = wrap_pi(want - p->head);
    const char *arrow = diff > 0.35f ? ">>" : diff < -0.35f ? "<<" : "^^";
    k64_text_printf(232, 20, 0x60FF80FF, "GATE %d %s", p->gate == 0 ? NGATE : p->gate, arrow);
  }
  if (show && race_state == RACE_COUNT) {
    char b[2] = { (char)('1' + (int)count_t), 0 };
    hud_centre(&font_title, 160, 78, 0xFFFFFFFF, b);
  } else if (show && race_t < 1.2f)
    hud_centre(&font_title, 160, 78, 0x60FF80FF, "GO!");
  if (show && race_state == RACE_DONE) {
    int ts = (int)p->total;
    k64_text_printf(96, 90, 0xFFFFFFFF, "FINISH  %s  %d:%02d.%02d", rivals_on ? nth[p->place] : "", ts / 60, ts % 60,
                    (int)((p->total - (float)ts) * 100.f));
  }
  if (sc.show_fps) {
    k64_text_printf(8, 208, 0xFFE040FF, "%02d:%02d %s sea %s%s %s", hh, mm, k64_wx_names[wx.type], sea_names[sea_state],
                    p->air ? "  AIR!" : "", cam_mode ? "TV" : "");
    k64_text_printf(8, 220, 0xFFE040FF, "cpu %5u us  rsp %5u us", cpu_us, rsp_us);
  }
}

// ---- front end ---------------------------------------------------------------------------------
// Title over the attract race (the AI drives the player boat), main menu, quick race, three-race
// championship (10 / 6 / 3 points per place), time trial (rivals hidden) and a result card after
// every race. The race stands still while the pause menu is up.
enum { ACT_QUICK = FE_USER, ACT_CHAMP, ACT_TRIAL, ACT_VOYAGE, ACT_CUP_GO, ACT_CUP_NEXT, ACT_DONE, ACT_CONTROLS, ACT_CONTROLS2,
       ACT_VOY_HELP, ACT_CREDITS, ACT_FREE_BAY, ACT_FREE_VOY };
enum { PAGE_MAIN, PAGE_BAY, PAGE_VOYAGE, PAGE_QUICK, PAGE_CHAMP, PAGE_TRIAL, PAGE_COUNT };

typedef struct { const char *name, *where; float hour; u8 sea, wx, cycle; } cup_t;
static const cup_t cups[3] = {
  { "HARBOUR OPEN", "Noon, clear sky, moderate sea", 12.f, 1, K64_WX_CLEAR, 0 },
  { "SUNSET RUN", "From the afternoon into the night: the weather turns as the light goes", 17.3f, 1, K64_WX_CLEAR, 1 },
  { "STORM CHASE", "Night, storm, the sea is wild", 22.5f, 3, K64_WX_STORM, 0 },
};
static const int cup_pts[NRACER] = { 10, 6, 3 };
static const char *const boat_names[NRACER] = { "RED", "BLUE", "YELLOW" };
static const char *const hour_names[] = { "DAWN", "NOON", "DUSK", "NIGHT", "DAY CYCLE" };
static const float hour_vals[] = { 6.3f, 12.f, 17.2f, 23.f, 16.6f };
#define HOUR_CYCLE 4                       // TIME OF DAY choice: afternoon -> sunset -> stormy night
#define CYCLE_RATE 0.07f                   // hours per second in a day cycle race
static const char *const laps_names[] = { "1", "2", "3", "5" };
static const int laps_vals[] = { 1, 2, 3, 5 };
static const char *const len_names[] = { "SHORT", "LONG" };
static const float len_secs[] = { 180.f, 330.f };
static int fe_boat, fe_sea = START_SEA, fe_wx, fe_hour = HOUR_CYCLE, fe_laps = 2, fe_diff = 1, fe_len;
static int cup_race, cup_score[NRACER];   // championship points by racer slot
static char card_text[384], card_head[16];

// Free modes: the pause menu picks the hour, the weather and (bay) the sea; C turns the camera
// round the boat and Z switches to the sun view (low, facing the sun: the glitter path and the
// Fresnel sky reflection at grazing angles).
static int pz_hour, pz_wx, pz_sea, pz_hour0, pz_wx0, pz_sea0;
static const char *const pz_hours[] = { "DAWN", "NOON", "DUSK", "NIGHT" };
static const fe_item_t pz_bay[] = {
  { "TIME", .opts = pz_hours, .n = 4, .val = &pz_hour },
  { "WEATHER", .opts = k64_wx_names, .n = K64_WX_COUNT, .val = &pz_wx },
  { "SEA", .opts = sea_names, .n = 4, .val = &pz_sea },
  { "CAMERA", .opts = pz_cams, .n = 3, .val = &pz_cam },
};
static const fe_item_t pz_voy[] = {
  { "TIME", .opts = pz_hours, .n = 4, .val = &pz_hour },
  { "WEATHER", .opts = k64_wx_names, .n = K64_WX_COUNT, .val = &pz_wx },
  { "CAMERA", .opts = pz_cams, .n = 3, .val = &pz_cam },
};
static float cam_yaw, cam_el = 0.28f;      // orbit camera: yaw off the stern, elevation (rad)

static const fe_item_t main_items[] = {
  { "LIGHTHOUSE BAY", .act = FE_PAGE(PAGE_BAY), .help = "Powerboats: real sea, day to night" },
  { "TOON VOYAGE", .act = FE_PAGE(PAGE_VOYAGE), .help = "Sail a toon sea: fishing, treasure" },
  { "OPTIONS", .act = FE_OPTIONS, .help = "Graphics, post effects, music" },
  { "CONTROLS", .act = ACT_CONTROLS },
  { "CREDITS", .act = ACT_CREDITS },
};
static const fe_item_t bay_items[] = {
  { "QUICK RACE", .act = FE_PAGE(PAGE_QUICK), .help = "One race, your own setup" },
  { "CHAMPIONSHIP", .act = FE_PAGE(PAGE_CHAMP), .help = "Three races, points for the top three" },
  { "TIME TRIAL", .act = FE_PAGE(PAGE_TRIAL), .help = "Alone on the course: beat your lap" },
  { "FREE ROAM", .act = ACT_FREE_BAY, .help = "No race: the bay is yours (quick race setup)" },
  { "BACK", .act = FE_BACK },
};
static const fe_item_t voyage_items[] = {
  { "YACHT", .opts = boat_names, .n = NRACER, .val = &fe_boat, .help = "Your hull and sail stripe" },
  { "VOYAGE", .opts = len_names, .n = 2, .val = &fe_len, .help = "Time until sunset: 3 or 5.5 min" },
  { "SET SAIL", .act = ACT_VOYAGE, .help = "Work the six flags before sunset" },
  { "FREE SAIL", .act = ACT_FREE_VOY, .help = "No clock: sail, land and look around" },
  { "HOW TO PLAY", .act = ACT_VOY_HELP },
  { "BACK", .act = FE_BACK },
};
static const fe_item_t quick_items[] = {
  { "BOAT", .opts = boat_names, .n = NRACER, .val = &fe_boat, .help = "Your boat colour" },
  { "SEA STATE", .opts = sea_names, .n = 4, .val = &fe_sea, .help = "Waves and jumps; storm = dark sky" },
  { "WEATHER", .opts = k64_wx_names, .n = K64_WX_COUNT, .val = &fe_wx },
  { "TIME OF DAY", .opts = hour_names, .n = K64_ARRAY_LEN(hour_names), .val = &fe_hour, .help = "Day cycle: sunset, rain, night storm" },
  { "LAPS", .opts = laps_names, .n = 4, .val = &fe_laps },
  { "RIVALS", .opts = diff_names, .n = 3, .val = &fe_diff, .help = "Rival speed, rubber band and boost" },
  { "START RACE", .act = ACT_QUICK },
  { "BACK", .act = FE_BACK },
};
static const fe_item_t champ_items[] = {
  { "BOAT", .opts = boat_names, .n = NRACER, .val = &fe_boat, .help = "Your boat colour" },
  { "RIVALS", .opts = diff_names, .n = 3, .val = &fe_diff, .help = "Rival speed, rubber band and boost" },
  { "START CHAMPIONSHIP", .act = ACT_CHAMP, .help = "Noon, dusk, night storm: 3 laps each" },
  { "BACK", .act = FE_BACK },
};
static const fe_item_t trial_items[] = {
  { "BOAT", .opts = boat_names, .n = NRACER, .val = &fe_boat },
  { "SEA STATE", .opts = sea_names, .n = 4, .val = &fe_sea, .help = "Waves and jumps; storm = dark sky" },
  { "WEATHER", .opts = k64_wx_names, .n = K64_WX_COUNT, .val = &fe_wx },
  { "TIME OF DAY", .opts = hour_names, .n = K64_ARRAY_LEN(hour_names), .val = &fe_hour, .help = "Day cycle: sunset, rain, night storm" },
  { "LAPS", .opts = laps_names, .n = 4, .val = &fe_laps },
  { "START TRIAL", .act = ACT_TRIAL },
  { "BACK", .act = FE_BACK },
};
static const fe_page_t pages[PAGE_COUNT] = {
  { "SELECT TRACK", main_items, K64_ARRAY_LEN(main_items) },
  { "LIGHTHOUSE BAY", bay_items, K64_ARRAY_LEN(bay_items) },
  { "TOON VOYAGE", voyage_items, K64_ARRAY_LEN(voyage_items) },
  { "QUICK RACE", quick_items, K64_ARRAY_LEN(quick_items) },
  { "CHAMPIONSHIP", champ_items, K64_ARRAY_LEN(champ_items) },
  { "TIME TRIAL", trial_items, K64_ARRAY_LEN(trial_items) },
};

// Track: powerboats on the realistic sea (wave groups: sets of big waves between quieter water) or
// yachts on the toon sea; camera further back and higher for the tall rig.
static k64_cam_chase_t chase;
static void set_mode(bool sail) {
  sail_mode = sail;
  k64_water_toon(&sea, sail);
  k64_water_chaos(&sea, sail ? 0.5f : 0.9f);
  chase.dist = sail ? 14.f : 10.f;
  chase.height = sail ? 5.f : 2.6f;
  chase.look_ahead = sail ? 7.f : 6.f;
  for (int i = 0; i < NSPRAY; i++) spray[i].age = 9.f;
}

// Music of the moment (title: the sea theme; race: techno; voyage: the calm one).
static const u8 *cur_song;
static bool music_ready;
static void music(const u8 *s) {
  if (!music_ready || s == cur_song) return;
  cur_song = s;
  scm_play(s);
}

// Weather of a day cycle race by the hour: clouds gather at dusk, rain after dark, storm deep in
// the night, clearing again towards dawn.
static u32 cycle_wx(float h) {
  if (h >= 21.3f || h < 3.5f) return K64_WX_STORM;
  if (h >= 20.2f || h < 5.5f) return K64_WX_RAIN;
  if (h >= 18.6f || h < 7.f) return K64_WX_CLOUDY;
  return K64_WX_CLEAR;
}

// Sea state, weather and hour at once (the storm sea brings the storm sky; wxs < 0: random weather).
static void set_world(float h, int sea_s, int wxs) {
  day_rate = 0.01f;
  cycle_on = false;
  hour = h;
  sea_menu = (u8)sea_s;
  sea_state = sea_s;
  sea_target = sea_h = sea_rough[sea_s];
  k64_water_waves(&sea, 0.6f, sea_h);
  wx_sel = wxs;
  wx.random = wxs < 0 && sea_s != 3;
  if (sea_s == 3) k64_weather_set(&wx, K64_WX_STORM, true);
  else if (wxs >= 0) k64_weather_set(&wx, (u32)wxs, true);
}

// The player takes boat model `mine`, the rivals the other two.
static void set_boats(int mine) {
  boat_idx[0] = (u8)mine;
  for (int i = 1, k = 0; i < NRACER; i++, k++) {
    if (k == mine) k++;
    boat_idx[i] = (u8)k;
  }
}

// The attract scene behind the title: the AI drives the player boat; a powerboat race and a toon
// regatta take turns.
static int attract_n;
static void attract_start(void) {
  bool sail = (attract_n++ & 1) != 0;
  play_kind = PLAY_ATTRACT;
  free_roam = false;
  autopilot = true;
  rivals_on = true;
  laps = 3;
  difficulty = 1;
  set_boats(0);
  set_mode(sail);
  set_world(sail ? 16.f : START_HOUR, START_SEA, sail ? K64_WX_CLEAR : -1);
  race_restart();
  music(song);
}

// Starts (or restarts) the race or voyage of the current mode with its setup.
static void start_race(void) {
  difficulty = (u8)fe_diff;
  set_boats(fe_boat);
  rivals_on = play_kind != PLAY_TRIAL;
  autopilot = false;
  set_mode(play_kind == PLAY_VOYAGE);
  if (play_kind == PLAY_VOYAGE) {
    // the other two yachts keep sailing the gate course around the bay
    laps = 99;
    difficulty = 0;
    set_world(VOY_START, 1, K64_WX_CLEAR);
    day_rate = free_roam ? 0.f : (VOY_END - VOY_START) / len_secs[fe_len];
  } else if (play_kind == PLAY_CHAMP) {
    laps = 3;
    set_world(cups[cup_race].hour, cups[cup_race].sea, cups[cup_race].wx);
    cycle_on = cups[cup_race].cycle != 0;
  } else {
    laps = free_roam ? 99 : laps_vals[fe_laps];
    set_world(hour_vals[fe_hour], fe_sea, fe_hour == HOUR_CYCLE ? K64_WX_CLEAR : fe_wx);
    cycle_on = fe_hour == HOUR_CYCLE;
  }
  if (cycle_on) day_rate = CYCLE_RATE;
  if (free_roam) {
    // free modes hold the hour still; the pause menu rows start on what is on screen
    cycle_on = false;
    day_rate = 0.f;
    if (play_kind != PLAY_VOYAGE && fe_hour == HOUR_CYCLE) hour = hour_vals[2];
    pz_hour = pz_hour0 = play_kind == PLAY_VOYAGE ? 1 : fe_hour == HOUR_CYCLE ? 2 : fe_hour;
    pz_wx = pz_wx0 = play_kind == PLAY_VOYAGE || fe_hour == HOUR_CYCLE ? K64_WX_CLEAR : fe_wx;
    pz_sea = pz_sea0 = sea_state;
    pz_cam = 0;
    cam_yaw = 0.f;
    cam_el = 0.28f;
    if (play_kind == PLAY_VOYAGE) fe_pause_extra(pz_voy, K64_ARRAY_LEN(pz_voy));
    else fe_pause_extra(pz_bay, K64_ARRAY_LEN(pz_bay));
  } else fe_pause_extra(0, 0);
  race_restart();
  music(play_kind == PLAY_VOYAGE ? calm : race);
  fe_play();
}

// Sunset or every spot worked: the logbook card.
static void voyage_over(void) {
  int score = voy_fish * 10 + voy_gold;
  const char *rank = score < 200 ? "DECKHAND" : score < 450 ? "SAILOR" : score < 750 ? "CAPTAIN" : "SEA LEGEND";
  k64_snprintf(card_text, sizeof card_text, "%s\n\nFish landed: \x02%d\x01\nGold: \x02%d\x01\nSpots worked: %d of %d\nBeaches landed: %d of %d\n\nScore %d: \x02%s\x01",
               voy_visited == NSPOT ? "Every flag worked before dark." : "The sun is down: back to harbour.", voy_fish, voy_gold,
               voy_visited, NSPOT, beach_done[0] + beach_done[1] + beach_done[2], NBEACH, score, rank);
  fe_card("LOGBOOK", card_text, ACT_DONE, ACT_DONE);
  attract_start();
}

static void time_str(char *b, float t) {
  int s = (int)t;
  k64_snprintf(b, 12, "%d:%02d.%02d", s / 60, s % 60, (int)((t - (float)s) * 100.f));
}

static const char *racer_name(int i) { return i == 0 ? "YOU" : boat_names[boat_idx[i]]; }

static void cup_brief(void) {
  const cup_t *c = &cups[cup_race];
  k64_snprintf(card_text, sizeof card_text, "%s\n\n\x02Race %d of 3\x01\nPoints: 10 / 6 / 3 for the top three", c->where,
               cup_race + 1);
  fe_card(c->name, card_text, ACT_CUP_GO, ACT_DONE);
}

// The player finished: result card (positions and times, points or best lap).
static void race_over(void) {
  int order[NRACER] = { 0, 1, 2 }, n = rivals_on ? NRACER : 1;
  for (int i = 1; i < n; i++)
    for (int j = i; j > 0 && progress(&racer[order[j]]) > progress(&racer[order[j - 1]]); j--) {
      int t = order[j]; order[j] = order[j - 1]; order[j - 1] = t;
    }
  char *o = card_text, *e = card_text + sizeof card_text;
  char tb[12], bb[12] = "-";
  if (racer[0].best < 1e8f) time_str(bb, racer[0].best);
  const char *head = "RACE RESULT";
  if (play_kind == PLAY_TRIAL) {
    time_str(tb, racer[0].total);
    head = "TIME TRIAL";
    o += k64_snprintf(o, (u32)(e - o), "Total time: %s\nBest lap: \x02%s\x01\nLaps: %d", tb, bb, laps);
  } else {
    for (int k = 0; k < n; k++) {
      const racer_t *r = &racer[order[k]];
      if (r->done) time_str(tb, r->total); else k64_snprintf(tb, sizeof tb, "racing");
      const char *hi = order[k] == 0 ? "\x02" : "", *lo = order[k] == 0 ? "\x01" : "";
      o += k64_snprintf(o, (u32)(e - o), "%s%d  %s  %s", hi, k + 1, racer_name(order[k]), tb);
      if (play_kind == PLAY_CHAMP) {
        cup_score[order[k]] += cup_pts[k];
        o += k64_snprintf(o, (u32)(e - o), "  +%d = %d", cup_pts[k], cup_score[order[k]]);
      }
      o += k64_snprintf(o, (u32)(e - o), "%s\n", lo);
    }
    o += k64_snprintf(o, (u32)(e - o), "\nYour best lap: %s", bb);
  }
  if (play_kind == PLAY_CHAMP) {
    k64_snprintf(card_head, sizeof card_head, "RACE %d OF 3", cup_race + 1);
    fe_card(card_head, card_text, ACT_CUP_NEXT, ACT_CUP_NEXT);
  } else fe_card(head, card_text, ACT_DONE, ACT_DONE);
  attract_start();
}

// Final card of the championship: standings by points, champion if the player leads.
static void cup_final(void) {
  int order[NRACER] = { 0, 1, 2 };
  for (int i = 1; i < NRACER; i++)
    for (int j = i; j > 0 && cup_score[order[j]] > cup_score[order[j - 1]]; j--) {
      int t = order[j]; order[j] = order[j - 1]; order[j - 1] = t;
    }
  char *o = card_text, *e = card_text + sizeof card_text;
  for (int k = 0; k < NRACER; k++)
    o += k64_snprintf(o, (u32)(e - o), "%d  %s  %d pts\n", k + 1, racer_name(order[k]), cup_score[order[k]]);
  bool champ = order[0] == 0 && cup_score[0] > cup_score[order[1]];
  k64_snprintf(o, (u32)(e - o), "\n%s", champ ? "You are the champion." : "The cup goes elsewhere. Try again.");
  fe_card(champ ? "CHAMPION" : "FINAL STANDINGS", card_text, ACT_DONE, ACT_DONE);
}

// Called every frame: the finish banner times out into the card; the attract race starts over.
static void race_check(void) {
  if (play_kind == PLAY_VOYAGE) {
    if (race_state == RACE_ON && voy_state == VOY_SAIL && !free_roam && (hour >= VOY_END || voy_visited == NSPOT)) voyage_over();
    return;
  }
  if (play_kind == PLAY_ATTRACT) {
    if (race_t > 50.f || (race_state == RACE_DONE && done_t > 6.f)) attract_start();
    return;
  }
  if (race_state == RACE_DONE && done_t > 2.f) race_over();
}

static void front_action(int act) {
  switch (act) {
  case ACT_QUICK: play_kind = PLAY_QUICK; free_roam = false; start_race(); break;
  case ACT_TRIAL: play_kind = PLAY_TRIAL; free_roam = false; start_race(); break;
  case ACT_VOYAGE: play_kind = PLAY_VOYAGE; free_roam = false; start_race(); break;
  // free modes: the time trial without the course (no rivals, no laps, no gate marks) and the
  // voyage without the clock; D-pad left / right turns the hour in both
  case ACT_FREE_BAY: play_kind = PLAY_TRIAL; free_roam = true; start_race(); break;
  case ACT_FREE_VOY: play_kind = PLAY_VOYAGE; free_roam = true; start_race(); break;
  case ACT_VOY_HELP:
    fe_card("HOW TO PLAY", "Sail to the flags before sunset. The compass marks the nearest one.\n"
            "\x02" "Cyan flag\x01: R casts the net. Hold A to haul and keep the line in the green: slack lets fish out, too tight tears the net.\n"
            "\x02Gold flag\x01: R drops the hook. Press A when the cursor crosses the gold, three times.\n"
            "\x02Islands\x01: run the yacht up a beach to comb it for shells.", FE_NONE, FE_NONE);
    break;
  case ACT_CHAMP:
    cup_race = 0;
    for (int i = 0; i < NRACER; i++) cup_score[i] = 0;
    cup_brief();
    break;
  case ACT_CUP_GO: play_kind = PLAY_CHAMP; free_roam = false; start_race(); break;
  case ACT_CUP_NEXT:
    if (++cup_race < 3) cup_brief(); else cup_final();
    break;
  case ACT_DONE: fe_page(PAGE_MAIN); break;
  case ACT_CONTROLS:
    fe_card("POWERBOATS", "Stick: steer     A: throttle     B: brake / reverse\nR: boost (fills at gates and jumps)\n"
            "Z: camera     C up / down: sea state\nC left: weather     D-pad left / right: hour\nSTART: pause     L: options\n\n"
            "A: sailing controls", ACT_CONTROLS2, FE_NONE);
    break;
  case ACT_CONTROLS2:
    fe_card("SAILING", "Stick: rudder     A: sheet in (sail)     B: back the sails (brake)\n"
            "No boat sails straight into the wind: zigzag (tack) to go upwind. Fastest across the wind.\n"
            "R: cast the net / drop the hook at a flag\nZ: camera     START: pause     L: options", FE_NONE, FE_NONE);
    break;
  case ACT_CREDITS:
    fe_card("CREDITS", "A kestrel64-sdk showcase. Boats and yacht modelled in Blender and baked for the kgfx RSP "
            "microcode; Gerstner sea with wave groups, toon shading, sky, weather, glows, sound effects and "
            "music (own songs) all from the SDK kits.", FE_NONE, FE_NONE);
    break;
  case FE_RESTART: if (play_kind != PLAY_ATTRACT) start_race(); break;
  case FE_QUIT: attract_start(); break;
  }
}

static void front_init(void) {
  K64_ASSERT(k64_font_from_blob(&font_title, f_title) && k64_font_from_blob(&font_menu, f_menu));
  fe_init(&(fe_cfg_t){ .title = "TIDE RUNNERS", .tag = "POWERBOAT RACING AND TOON SAILING", .big = &font_title, .body = &font_menu,
                       .pages = pages, .npages = PAGE_COUNT, .accent = 0x30C0E8FF, .w = W, .h = H });
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 3,
                                         .antialias = true, .dither_filter = true });   // showcase "Buffers" row: double / triple
  k64_rdp_init();
  k64_text_init();
  front_init();
  u16 *zbuf = k64_mem_alloc(K64_ZONE_Z, W * H * 2, 64);
  list_buf = k64_mem_alloc(K64_ZONE_HEAP, LIST_N * sizeof(u64), 16);
  k64_viewport_set(&vp, W, H);
  k64_viewport_wnorm(&vp, NEAR, FAR);
  k64_dcache_writeback(&vp, sizeof vp);
  k64_viewport_set(&vp_u, W, H);
  k64_viewport_wnorm(&vp_u, NEAR * CS, FAR * CS);
  k64_dcache_writeback(&vp_u, sizeof vp_u);
  sc_init(SC_POSTFX | SC_VIGNETTE, W, H);   // L menu: post effects, fixed hour, weather, music, FPS
  sc_item("Sea", sea_names, 4, &sea_menu);
  sc_item("Wind lines", onoff, 2, &wind_on);
  sc_item("Rivals", diff_names, 3, &difficulty);
  sc.ov_y = 58;                             // FPS box below the speed / gate lines

  k64_sky_init(&sky, UNIT, 150.f, 200);
  k64_weather_init(&wx, UNIT, 400, 0xBEEFu);
  k64_glow_init(&glow, UNIT);
  k64_glow_batch_init(&glows, 448);
  k64_glow_batch_init(&rings, 4);
  ring_glow = glow;
  k64_glow_set_alpha(&ring_glow, true);
  k64_water_init(&sea, UNIT, 46, 1.5f, SEA_R);
  sea_h = sea_target = sea_rough[sea_state];
  k64_water_waves(&sea, 0.6f, sea_h);
  k64_wind_init(&wind, UNIT, 20, 0xC0FFEEu);
  wind.dir = V(0.6f, 0, 0.8f);
  k64_mat_init(&solid, 0, 0);
  {
    u8 *const blob[NRACER][2] = { { boat_red, boat_red_end }, { boat_blue, boat_blue_end },
                                  { boat_yellow, boat_yellow_end } };
    for (int i = 0; i < NRACER; i++) {
      u32 n = (u32)(blob[i][1] - blob[i][0]);
      u8 *copy = k64_mem_alloc(K64_ZONE_HEAP, n, 16);   // RAM, 16-aligned, patched in place
      K64_ASSERT(copy);
      __builtin_memcpy(copy, blob[i][0], n);
      k64_dcache_writeback(copy, n);
      K64_ASSERT(k64_model_load(&boat_m[i], copy));
      k64_model_pose(&boat_m[i], 0.f);          // static: one identity joint, posed once
    }
    const k64_model_hdr_t *h = boat_m[0].hdr;
    boat_upm = (h->hi[0] - h->lo[0]) / BOAT_LEN;
    k64_printf("[100] boat: %u mats, %d units / m, x %d..%d\n", boat_m[0].nmats, (int)boat_upm, (int)h->lo[0],
               (int)h->hi[0]);
  }
  build_buoy();
  build_island();
  build_course();
  k64_toon_init(&toon, 0);
  build_yachts();
  build_props();
  build_beach();
  build_surf();
  racer[1].skill = 0.93f; racer[1].line = -2.f;
  racer[2].skill = 0.88f; racer[2].line = 2.f;
  racer[0].skill = 0.97f;                  // attract mode driver
  make_sounds();
  k64_sky_update(&sky, 12.f, 0);
  selftest_cpu();
  k64_printf("[100] self-test cpu: %u failures / %u checks\n", fails, checks);
  k64_audio_init(RATE, FRAMES);
  audio_start();
  scm_init(&mixer, V_NFX, K64_MIXER_VOICES - V_NFX, k64_audio_rate());   // music above the effects
  music_ready = true;
  k64_cam_chase_init(&chase);
  attract_start();                           // the scene behind the title; sets track, world and music
  u32 cycle_last = K64_WX_COUNT;             // weather the day cycle asked for last
  u32 cpu_us = 0, rsp_us = 0;
  const k64_surface_t *prev_fb = 0;          // frame whose list is in flight
  u16 *prev_tgt = 0;
  s16 *prev_abuf = 0;
  k64_view_t view = { 0 };
  for (u32 frame = 0;; frame++) {
    k64_pad_poll_start();
    sc_frame();
    const float dt = frame ? sc.dt : 1.f / 30;   // measured frame time: real-time speed below 30 fps
    const k64_pad_t *pad = sc_pad(&k64_pads[0]);   // L: options menu (zeroed pad while open)
    front_action(fe_update(&pad));                // title, menus, cards, pause (START)
    u32 t0 = k64_count();
    const bool voyage = play_kind == PLAY_VOYAGE;   // the voyage owns its hour, sea and weather
    beach_on = voyage;
    if (!voyage || free_roam) {
      if (pad->held & K64_PAD_RIGHT) hour += 2.f * dt;
      if (pad->held & K64_PAD_LEFT) hour -= 2.f * dt;
    }
    if (fe_state() != FE_PAUSE) hour += day_rate * dt;
    while (hour >= 24.f) hour -= 24.f;
    while (hour < 0.f) hour += 24.f;
    if (!voyage) sc_world(&hour, &wx);         // menu: fixed hour / weather choice
    if (free_roam) {
      // pause menu choices, applied as they change (the scene is visible behind the menu)
      if (pz_hour != pz_hour0) hour = hour_vals[pz_hour0 = pz_hour];
      if (pz_wx != pz_wx0) {
        wx_sel = pz_wx0 = pz_wx;
        wx.random = false;
        k64_weather_set(&wx, (u32)pz_wx, false);
      }
      if (!voyage && pz_sea != pz_sea0) sea_menu = (u8)(pz_sea0 = pz_sea);
      if (pad->pressed & K64_PAD_Z) pz_cam = pz_cam == 2 ? 0 : 2;   // Z: sun view and back
      const k64_pad_t *raw = &k64_pads[0];                          // C works with the pause menu up too
      float cx = (raw->held & K64_PAD_CRIGHT ? 1.f : 0.f) - (raw->held & K64_PAD_CLEFT ? 1.f : 0.f);
      float cy = (raw->held & K64_PAD_CUP ? 1.f : 0.f) - (raw->held & K64_PAD_CDOWN ? 1.f : 0.f);
      if ((cx != 0.f || cy != 0.f) && !sc.menu) {
        if (pz_cam != 1) { pz_cam = 1; }
        cam_yaw += cx * 1.6f * dt;
        cam_el = clampf(cam_el + cy * 0.9f * dt, 0.05f, 1.35f);
      }
      cam_mode = 0;
    } else if (pad->pressed & K64_PAD_Z) cam_mode ^= 1;
    if (voyage) sea_menu = sea_state;
    else if (!free_roam) {
      if (pad->pressed & K64_PAD_CUP) sea_menu = sea_menu < 3 ? sea_menu + 1 : 3;
      if (pad->pressed & K64_PAD_CDOWN) sea_menu = sea_menu > 0 ? sea_menu - 1 : 0;
    }
    if (sea_menu != sea_state) {
      // sea state presets (C up / down or the L menu); the storm brings the storm sky, leaving
      // it hands back to random weather
      int prev = sea_state;
      sea_state = sea_menu;
      sea_target = sea_rough[sea_state];
      if (sea_state == 3) k64_weather_set(&wx, K64_WX_STORM, false);
      else if (prev == 3) {
        wx.random = wx_sel < 0;
        k64_weather_set(&wx, wx_sel >= 0 ? (u32)wx_sel : K64_WX_CLEAR, false);
      }
    }
    if ((pad->pressed & K64_PAD_CLEFT) && !voyage && !cycle_on && !free_roam) {
      wx_sel = wx_sel + 1 >= K64_WX_COUNT ? -1 : wx_sel + 1;
      wx.random = wx_sel < 0;
      if (wx_sel >= 0) k64_weather_set(&wx, (u32)wx_sel, false);
    }
    if (sea_state == 3 || voyage) wx.random = false;
    if (cycle_on) {
      // day cycle race: the weather follows the hour and the sea builds with it
      u32 want = cycle_wx(hour);
      wx.random = false;
      if (want != cycle_last) k64_weather_set(&wx, want, false);
      cycle_last = want;
      float rough = want == K64_WX_STORM ? 0.75f : want == K64_WX_RAIN ? 0.5f : 0.f;
      sea_target = sea_rough[sea_state] > rough ? sea_rough[sea_state] : rough;
    } else cycle_last = K64_WX_COUNT;
    // under sail the swell follows the wind: gusts build it, lulls let it lie down
    if (sail_mode) sea_target = clampf(0.85f + (wind_ms - wind_base) * 0.1f, 0.6f, 1.1f);
    if (sea_h != sea_target) {
      float step = 0.15f * dt;
      sea_h = sea_h < sea_target ? (sea_target - sea_h < step ? sea_target : sea_h + step)
                                 : (sea_h - sea_target < step ? sea_target : sea_h - step);
      k64_water_waves(&sea, 0.6f, sea_h);
    }
    wind.speed = 3.f + sea_h * 11.f;

    // the previous list is done (k64_kgfx_wait below): vertices, matcap and samples can change
    if (fe_state() != FE_PAUSE) {
      scene_update(dt, pad);
      race_check();
    }
    racer_t *p = &racer[0];
    if (cam_mode == 0) {
      k64_vec3_t tgt = p->f.pos;
      tgt.y = tgt.y * 0.5f;                  // half the bobbing: steadier camera
      k64_cam_chase_update(&chase, tgt, p->head + (voyage ? voy_orbit : 0.f), absf(p->speed), dt, &view);
      if (free_roam && pz_cam) {
        float r = chase.dist * 1.25f;
        k64_vec3_t at = add(tgt, V(0, voyage ? 2.2f : 0.9f, 0));
        view.up = V(0, 1, 0);
        if (pz_cam == 1) {
          // orbit: the boat's forward axis turned by cam_yaw, the eye behind it on a sphere
          k64_vec3_t f = k64_vec3_normalize(V(p->f.ax.x, 0, p->f.ax.z));
          float cs = k64_cosf(cam_yaw), sn = k64_sinf(cam_yaw), ce = k64_cosf(cam_el), se = k64_sinf(cam_el);
          k64_vec3_t d = V(f.x * cs - f.z * sn, 0, f.x * sn + f.z * cs);
          view.eye = add(at, add(mul(d, -r * ce), V(0, r * se, 0)));
          view.at = at;
        } else {
          // sun view: low over the water on the far side of the boat, the sun (or the moon at
          // night) straight ahead, a little above the middle of the screen
          k64_vec3_t s = sky.sun.y > -0.04f ? sky.sun : sky.moon;
          k64_vec3_t hd = k64_vec3_normalize(V(s.x, 0, s.z));
          float up = clampf(s.y, 0.04f, 0.5f);
          view.eye = add(at, add(mul(hd, -r * 1.3f), V(0, 0.4f, 0)));
          view.at = add(view.eye, add(mul(hd, 40.f), V(0, 40.f * up * 0.55f, 0)));
        }
      }
    } else {
      // TV: the gate buoy nearest the boat, looking at it
      int best = 0;
      float bd = 1e9f;
      for (int i = 0; i < NBUOY; i++) {
        float dx = buoy_at[i].x - p->f.pos.x, dz = buoy_at[i].z - p->f.pos.z, dd = dx * dx + dz * dz;
        if (dd < bd) { bd = dd; best = i; }
      }
      k64_vec3_t o = buoy_at[best];
      k64_vec3_t out = k64_vec3_normalize(V(o.x, 0, o.z));
      view.eye = add(o, add(mul(out, 6.f), V(0, 4.f, 0)));
      view.at = add(p->f.pos, V(0, 0.8f, 0));
      view.up = V(0, 1, 0);
      view.fov = 50.f * K64_PI / 180.f;
    }
    float ew = k64_water_height_approx(&sea, view.eye.x, view.eye.z) + 1.2f;
    if (view.eye.y < ew) view.eye.y = ew;
    k64_mat4_t proj, vmx, viewproj;
    k64_mat4_perspective(&proj, view.fov, (float)W / H, NEAR, FAR);
    k64_view_matrix(&view, &vmx);
    k64_mat4_mul(&viewproj, &proj, &vmx);

    // Pipelined frame: everything above and the sea below only touch CPU state (the sea writes
    // the vertex buffer the last list is not reading), so it runs while the RSP / RDP still draw
    // the previous frame. Then wait for that list, finish its frame (post, HUD, show) and build
    // the parts the list reads (sky, wind lines, glows, audio) before kicking this frame's list.
    k64_weather_update(&wx, dt, view.eye);
    int fog0, fog1;
    k64_weather_fog(&wx, FOG0, FOG1, &fog0, &fog1);
    k64_water_update(&sea, dt, view.eye, &viewproj, &sky, fog0, fog1);   // sky colours: last frame's
    u32 t1 = k64_count();
    if (prev_fb) {
      u32 st = k64_kgfx_wait();
      rsp_us = K64_US(k64_count() - t1);       // RSP / RDP time not hidden behind the CPU
      if (prev_abuf) k64_audio_submit(prev_abuf);
      k64_tex_tmem_forget();
      k64_rmode_forget();
      if (st) k64_printf("[100] kgfx status %x\n", st);
      if (frame == 1) {   // the first scene, before the post chain
        k64_surface_t scr = *prev_fb;
        scr.pixels = prev_tgt;
        k64_rdp_wait_idle();
        k64_dcache_invalidate(prev_tgt, prev_fb->stride * prev_fb->height);
        check_frame(&scr);
        k64_printf("[100] self-test %s (%u failures / %u checks)\n", fails ? "FAIL" : "PASS", fails, checks);
      }
      sc_post(prev_fb);
      k64_tex_tmem_forget();
      hud(frame, hour, cpu_us, rsp_us);
      fe_draw();
      sc.cpu_us = cpu_us;
      sc.rsp_us = rsp_us;
      sc_overlay();                            // FPS box + L menu, last
      k64_rdp_wait_idle();
      k64_display_show(prev_fb);
    }
    k64_pad_poll_end();
    u32 t2 = k64_count();

    k64_sky_wind(&sky, dt);
    k64_sky_update(&sky, hour, &wx.cur);
    lights_k = sat((1.f - sky.day) * 2.f - 0.4f + wx.cur.fog);
    if (sail_mode) {
      // toon ramp follows the sun; the wind lines blow with the true wind
      k64_toon_tint(&toon, sky.key, sky.amb);
      k64_toon_update(&toon, &vmx, sky.key_dir);
      wind.dir = k64_yaw_forward(wind_head);
    } else wind.dir = V(0.6f, 0, 0.8f);
    if (wind_on) k64_wind_update(&wind, dt, view.eye);
    build_glows();
    s16 *abuf = k64_audio_next();
    if (abuf) {
      k64_vec3_t right = V(vmx.m[0][0], vmx.m[1][0], vmx.m[2][0]);   // view matrix row 0
      audio_update(view.eye, right);
      scm_build(recs, MAXREC, abuf, FRAMES, sc.music);
    }
    const k64_surface_t *fb = k64_display_acquire();
    u16 *tgt = sc_target(fb);                  // off-screen when a post effect is on
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, tgt, zbuf);
    k64_rdp_clear(k64_rgba16(sky.fog[0], sky.fog[1], sky.fog[2], 255) * 0x10001u, true);
    draw(&viewproj, &vmx, view.eye, abuf != 0);     // kicked; finished at the top of the next frame
    cpu_us = K64_US(t1 - t0) + K64_US(k64_count() - t2);
    prev_fb = fb;
    prev_tgt = tgt;
    prev_abuf = abuf;
    if ((frame & 63) == 63) {
      racer_t *p = &racer[0];
      k64_printf("[100] frame %u %s kind %d lap %d gate %d place %d speed %d air %d sea %s hour %d wx %d voy %d cpu %u us rsp %u us fps %d\n",
                 frame, sail_mode ? "sail" : "race", play_kind, p->lap, p->gate, p->place, (int)p->speed, p->air,
                 sea_names[sea_state], (int)hour, (int)wx.type, voy_state, cpu_us, rsp_us, (int)(sc.fps + 0.5f));
    }
  }
}
