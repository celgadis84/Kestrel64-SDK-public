// Demo 80 — a small complete racing game the 16-bit way, on k64/plane.h and k64/raster.h.
//   Four courses, each with its own vehicle and look (all original, make_assets.py):
//     CIRCUIT  asphalt circuit, roadsters with a driver
//     HILLS    slopes and crests: the flat plane, or a pseudo-3D road (per-line raster layer,
//              one line per screen row from the projected centre line; crests hide the road)
//     SKY      drones over clouds: hovering, sliding, a cloud-bank backdrop (line scroll)
//     SEA      boats on open water, palette-cycled waves and wave crests that kick the boats
//   Menu: single race (track + class) or championship (the four courses, points), 1 or 2 players
//   (2 players: split screen, one view each).
//   Rendering is all through the RSP: the floor is the plane (k2d / kgfx), the road, the clouds
//   and the coast are raster-effect layers (k2d blit lists), karts and scenery are sprite
//   batches, the zoom texts are rotated sprites. The CPU only emits records.
// Controls: stick / D-pad steers, A accelerates, B brakes, START: menu / next. A player whose
// pad was never touched is driven by the computer (attract mode).
#include <k64/k64.h>
#include <k64/k2d.h>
#include <k64/plane.h>
#include <k64/raster.h>
#include <k64/split.h>
#include "track.h"

#define W 320
#define H 240
#define NKMAX 44
static int nk = 8;   // racers in play (8 in a race, humans + bots in a battle)
#define MAXSPR 420
#define MAXOBJ 256
#define NSEG 44

// the four course planes (and the battle arena) live in the ROM; the one being played is copied to plane_ram
extern const u8 track_plane0[], track_plane0_end[], track_plane1[], track_plane1_end[];
extern const u8 track_plane2[], track_plane2_end[], track_plane3[], track_plane3_end[];
extern const u8 track_plane4[], track_plane4_end[];
static u8 *plane_ram;
extern u8 t_veh0[], t_veh1[], t_veh2[], t_veh3[], t_veh4[], t_veh5[], t_veh6[], t_veh7[], t_veh8[], t_veh9[],
    t_veh10[], t_veh11[], t_veh12[], t_veh13[], t_veh14[], t_veh15[], t_veh16[], t_veh17[], t_veh18[], t_veh19[],
    t_veh20[], t_veh21[], t_veh22[], t_veh23[], t_port0[], t_port1[], t_port2[], t_port3[];
extern u8 t_objs[], t_objs2[], t_objs3[], t_glyph[], t_mount[], t_hills[];
extern u8 t_clouds[], t_coast[], t_road[], t_items[];

static const u8 *const plane_blob[5] = { track_plane0, track_plane1, track_plane2, track_plane3, track_plane4 };
static const u8 *const plane_end[5] = { track_plane0_end, track_plane1_end, track_plane2_end, track_plane3_end,
                                        track_plane4_end };

typedef struct {
  const char *name;
  const s16 (*wp)[2];
  const s16 (*obj)[3];
  const u8 *surf;
  const s8 *h;
  u16 nwp, nobj;
  u8 veh;          // 0 car, 1 drone, 2 boat
} course_t;

#define ARENA 4   // course 4: the battle arena (flat, open, obstacles and ramps)
static const course_t courses[5] = {
  { "CIRCUIT", t0_wp, t0_obj, t0_surf, t0_h, T0_NWP, T0_NOBJ, 0 },
  { "HILLS", t1_wp, t1_obj, t1_surf, t1_h, T1_NWP, T1_NOBJ, 0 },
  { "SKY", t2_wp, t2_obj, t2_surf, t2_h, T2_NWP, T2_NOBJ, 1 },
  { "SEA", t3_wp, t3_obj, t3_surf, t3_h, T3_NWP, T3_NOBJ, 2 },
  { "ARENA", t4_wp, t4_obj, t4_surf, t4_h, T4_NWP, T4_NOBJ, 0 },
};
static const char *const veh_name[3] = { "CAR", "AIR", "BOAT" };
// the eight racers (track.h: names, team colours, top speed / acceleration / steering per racer, the
// vehicle model of every category by racer): one vehicle texture per racer and category, one
// portrait per racer
// top speed factor per vehicle and surface: road, kerb, dirt, grass, water, boost
static const float surf_fac[3][6] = {
  { 1.f, 0.85f, 0.55f, 0.4f, 0.25f, 1.f },
  { 1.f, 0.95f, 0.8f, 0.6f, 0.6f, 1.f },
  { 1.f, 0.9f, 0.75f, 0.5f, 0.5f, 1.f },
};

static const course_t *cc;          // current course
static int veh;                     // vehicle category in use: 0 car, 1 air, 2 boat (course default or the menu choice)
static int veh_sel;                 // menu choice: 0 AUTO (the course's own), 1 CAR, 2 BOAT, 3 AIR
static const char *const vsel_name[4] = { "AUTO", "CAR", "BOAT", "AIR" };
static const s8 vsel_cat[4] = { -1, 0, 2, 1 };
static int cur_course;
static k64_plane_t plane;
static u16 tlut[256] K64_ALIGN(16);
static k64_tex_t tex_veh[24], tex_port[4], tex_objs[3], tex_glyph, tex_mount, tex_hills, tex_clouds, tex_coast, tex_road,
    tex_items;
static const k64_tex_t *otex;
static k64_raster_src_t s_clouds, s_coast, s_road;
static u16 road_pal[2][256] K64_ALIGN(16);
static u8 batch_mem[80 + MAXSPR * 16] K64_ALIGN(16);

static k64_raster_t rs;
static k64_k2d_blit_t recs[512] K64_ALIGN(16);
static u64 rlist[16384] K64_ALIGN(16);
static k64_raster_line_t ln[H];
static k64_raster_span_t sp[H];

#define kart_rgba racer_rgba
static u8 rid[NKMAX];                  // racer of each kart (humans first, then the computer's)

typedef struct {
  float x, y, yaw, speed, top;
  float spin, boost, line, z, vz;
  float acc, turn, hf;
  int wp, lap;
  float prog;
  int place;
  bool done;
  float finish_t;
  // items / battle
  u8 item;                 // held item (IT_*)
  u8 bal, out, tgt;        // balloons left, knocked out, the bot's target kart
  int hits;                // rivals hit (battle score)
  float shield, magnet;    // seconds left
  float hit_cd;            // invulnerable after a hit
  float ai_t;              // bot: seconds until it uses the held item
  float ai_th, ai_st;      // bot: decision of the last AI tick (staggered)
  int stuck;               // race AI: frames spent stalled (> 0: backing off an obstacle when past 30)
  float elim_t;
  float wz;                // sea: height of the water under the hull (swell)
  float lat;               // bot: preferred lateral offset
} kart_t;
static kart_t kart[NKMAX];
static bool battle;                 // battle mode (arena, balloons)
static int nbots = 8;
static float battle_left;           // seconds left on the battle clock
static int alive;

enum { IT_NONE, IT_ROCKET, IT_SHIELD, IT_BOOST, IT_OIL, IT_MINE, IT_MAGNET, IT_N };
static const char *const item_name[IT_N] = { "", "ROCKET", "SHIELD", "BOOST", "OIL", "MINE", "MAGNET" };
// items sheet slots (16 x 16): HUD icon of item i is slot i - 1
enum { SL_BOX = 6, SL_BALLOON = 7, SL_MISSILE = 8, SL_PUDDLE = 9, SL_MINE = 10, SL_RING = 11, SL_POP0 = 12, SL_POP1 = 13 };

#define NBOX 32
#define NPROJ 24
#define NHAZ 24
#define NFX 16
typedef struct { float x, y, t; } box_t;                       // t: seconds until it is back
typedef struct { float x, y, yaw, life; int owner, tgt; } proj_t;   // life 0 = free
typedef struct { float x, y, life; int owner; u8 type; } haz_t;     // type IT_OIL / IT_MINE, life 0 = free
typedef struct { float x, y, z, t; } fx_t;                     // pop effect, t counts up
static box_t boxes[NBOX];
static int nbox;
static proj_t projs[NPROJ];
static haz_t hazs[NHAZ];
static fx_t fxs[NFX];

typedef struct { bool hit; float z, vz; } obj_state_t;
static obj_state_t ostate[MAXOBJ];
static u8 oidx[MAXOBJ];             // nearest waypoint of each object (terrain height)

typedef struct { float x, y, life; u8 kicked; } wave_t;
static wave_t waves[6];
static float wave_t_next;

// Sea: the plane is lifted by a swell (k64_swell_t, the RSP does the lifting); boats ride it and
// leave a V of foam.
static k64_swell_t sea_sw;
static float sea_t;
static float ohgt[MAXOBJ];   // water height under each scenery object (refreshed a quarter per frame)
typedef struct { float x, y, z, vx, vy, t, life; } wake_t;
#define NWAKE 160
static wake_t wake[NWAKE];
static int wake_next;
static inline float sea_at(float x, float y) { return k64_swell_height(&sea_sw, x, y); }

enum { SC_MENU, SC_RACE, SC_STAND, SC_SELECT };
enum { ST_INTRO, ST_COUNT, ST_RACE, ST_FINISH };
#define NPLAY 4
static int scene, state;
static float st_t, race_t;
static bool manual[NPLAY];
static k64_split_mode_t layout = K64_SPLIT_1;
static k64_split_rect_t view_rect[NPLAY], panel_rect;
static bool has_panel;
// racer select: cursor, confirmed, pad touched
static int sel_cur[NPLAY], sel_course;
static bool sel_ok[NPLAY], sel_touch[NPLAY];
static int laps = 3;
static u32 frame;
static u32 rng = 12345;

// menu / game setup
static int m_mode, m_players = 1, m_course, m_veh, m_view3d, m_row, m_bots;   // m_mode: 0 race, 1 championship, 2 battle
static const u8 bots_tab[5] = { 8, 16, 24, 32, 40 };
static int nplayers = 1;
static bool view3d;
static bool champ;
static int champ_race;
static int pts[NKMAX];
static const u8 pts_table[NKMAX] = { 10, 8, 6, 5, 4, 3, 2, 1 };
static bool stand_scored;

typedef struct { float yaw, focal; int final_shown; float banner; } pcam_t;
static pcam_t pc[NPLAY];

static inline float wrapf(float a) {
  while (a > K64_PI) a -= 2.f * K64_PI;
  while (a < -K64_PI) a += 2.f * K64_PI;
  return a;
}
static inline float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static inline float smooth(float t) { t = clampf(t, 0.f, 1.f); return t * t * (3.f - 2.f * t); }
static u32 rnd(void) { rng = rng * 1664525u + 1013904223u; return rng >> 8; }
static inline int hasdt(void) { return cur_course == 1; }

// ---- audio: samples and songs generated by make_audio.py, all in ROM (audio_bin is resident);
// the RSP mixes one buffer per frame (kgfx AUDIO overlay), the CPU only sets voices ----
#include "audio_ids.h"
extern const u8 audio_rom[], audio_rom_end[], mus_menu[], mus_race0[], mus_race1[], mus_race2[], mus_race3[],
    mus_race4[];
#define A_RATE 22050
#define A_FRAMES 512                      // 23 ms; the queue holds three
#define A_MAXREC 400
enum { V_ENG = 0, V_RIVAL = 4, V_SFX = 5, N_SFX = 3, V_MUS = 8, N_MUS = 8 };
enum { MUS_NONE = -1, MUS_MENU = 5 };     // 0..4: the course songs
typedef struct { u32 off, len, loop, rate; } snd_t;
static const snd_t *atab;
static const u8 *audio_bin;   // the blob, DMAed from the cartridge into the heap at start (bank 0 has no room)
static k64_mixer_t mixer;
static k64_mixrec_t arecs[A_MAXREC] K64_ALIGN(16);
static u64 alist[16] K64_ALIGN(16);
static k64_music_t mus;
static k64_bank_t bank;
static k64_instrument_t a_inst[7], a_drum[5];
static int mus_cur = MUS_NONE, mus_want = MUS_NONE, sfx_rr;
static float eng_pitch[4];
static int cd_last = -1, plap[4];
static bool eng_on[4], rival_on;

static const s16 *snd_data(int id) { return (const s16 *)(audio_bin + atab[id].off); }
static u32 snd_step(int id, float pitch) {
  return (u32)((float)k64_mixer_step(atab[id].rate, k64_audio_rate()) * pitch);
}

// One-shot on a free effects voice (else the oldest in turn); pan -1 left .. 1 right.
static void sfx(int id, float vol, float pan, float pitch) {
  int v = -1;
  for (int i = 0; i < N_SFX && v < 0; i++)
    if (!mixer.v[V_SFX + i].on) v = V_SFX + i;
  if (v < 0) { v = V_SFX + sfx_rr; sfx_rr = (sfx_rr + 1) % N_SFX; }
  float l = vol * (pan > 0.f ? 1.f - pan : 1.f), r = vol * (pan < 0.f ? 1.f + pan : 1.f);
  k64_voice_play(&mixer.v[v], snd_data(id), atab[id].len, K64_NO_LOOP, snd_step(id, pitch),
                 (s16)(l * 12000.f), (s16)(r * 12000.f));
}
static void sfx_ui(int id) { sfx(id, 0.8f, 0.f, 1.f); }

// A sound in the world: heard by the nearest human, louder when close, panned in one-player games.
static void sfx_world(int id, float x, float y, float vol) {
  float best = 1e12f;
  int bi = 0;
  for (int p = 0; p < nplayers; p++) {
    float dx = x - kart[p].x, dy = y - kart[p].y, d2 = dx * dx + dy * dy;
    if (d2 < best) { best = d2; bi = p; }
  }
  float d = k64_sqrtf(best), k = 1.f / (1.f + d * (1.f / 90.f)), pan = 0.f;
  if (k < 0.1f) return;
  if (nplayers == 1 && d > 1.f) {
    float s, c;
    k64_sincosf(kart[bi].yaw, &s, &c);
    pan = clampf(((x - kart[bi].x) * c + (y - kart[bi].y) * s) / d, -1.f, 1.f) * 0.8f;
  }
  sfx(id, vol * k, pan, 1.f);
}

static void audio_init(void) {
  u32 size = (u32)(audio_rom_end - audio_rom);
  u8 *ram = k64_memalign(64, size);
  if (!ram) k64_panic("80: audio blob");
  k64_pi_read(ram, (u32)(uintptr_t)audio_rom, size);
  k64_dcache_writeback_invalidate(ram, size);      // only the RSP reads the samples: RDRAM is the truth
  audio_bin = ram;
  if (audio_bin[0] != 'K' || audio_bin[1] != '8' || ((uintptr_t)audio_bin & 15)) k64_panic("80: bad audio blob");
  atab = (const snd_t *)(audio_bin + 8);
  k64_audio_init(A_RATE, A_FRAMES);
  // instruments: programs 0 square, 1 saw bass, 2 pad, 3 marimba, 4 e-piano, 5 saw lead, 6 pluck
  static const u8 root[7] = { 69, 45, 57, 69, 69, 69, 69 };
  static const u16 att[7] = { 6, 3, 400, 2, 3, 12, 2 }, dec[7] = { 300, 250, 0, 450, 1200, 500, 160 },
                   rel[7] = { 120, 60, 600, 200, 250, 180, 80 };
  static const u8 sus[7] = { 90, 85, 127, 0, 30, 95, 0 }, vol[7] = { 80, 110, 60, 110, 100, 75, 70 };
  for (int i = 0; i < 7; i++) {
    const snd_t *s = &atab[A_TONE_SQUARE + i];
    a_inst[i] = (k64_instrument_t){ .pcm = snd_data(A_TONE_SQUARE + i), .len = s->len, .loop_start = s->loop,
                                    .rate = s->rate, .root = root[i], .volume = vol[i], .attack = att[i],
                                    .decay = dec[i], .release = rel[i], .sustain = sus[i] };
    bank.program[i] = &a_inst[i];
  }
  static const u8 dvol[5] = { 127, 100, 70, 60, 90 }, dkey[5] = { 36, 38, 42, 46, 39 };
  static const s8 dpan[5] = { 0, 6, -18, -18, 10 };
  for (int i = 0; i < 5; i++) {
    const snd_t *s = &atab[A_DRUM_KICK + i];
    a_drum[i] = (k64_instrument_t){ .pcm = snd_data(A_DRUM_KICK + i), .len = s->len, .loop_start = K64_NO_LOOP,
                                    .rate = s->rate, .root = 60, .volume = dvol[i], .pan = dpan[i], .sustain = 127,
                                    .release = 30 };
    bank.drum[dkey[i]] = &a_drum[i];
  }
  k64_music_init(&mus, &mixer, V_MUS, N_MUS, NULL, &bank, k64_audio_rate());
  k64_music_volume(&mus, 70);
}

static void eng_stop(int v) { mixer.v[v].on = false; }

// Engines of the humans (and the nearest rival in one-player games): pitch from the speed.
static void engine_voice(int v, int p, float vol, float pan, float frac, bool boost) {
  static const int snd[3] = { A_ENG_CAR, A_ENG_AIR, A_ENG_BOAT };
  static const float lo[3] = { 0.65f, 0.8f, 0.7f }, hi[3] = { 2.3f, 1.8f, 1.9f }, amp[3] = { 0.62f, 0.5f, 0.55f };
  int id = snd[veh];
  float pitch = lo[veh] + (hi[veh] - lo[veh]) * k64_sqrtf(frac) + (boost ? 0.2f : 0.f);
  eng_pitch[p] += (pitch - eng_pitch[p]) * 0.3f;
  k64_voice_t *vo = &mixer.v[v];
  if (!vo->on || vo->data != snd_data(id)) {
    k64_voice_play(vo, snd_data(id), atab[id].len, atab[id].loop, snd_step(id, eng_pitch[p]), 0, 0);
  }
  vo->step = snd_step(id, eng_pitch[p]);
  float k = vol * amp[veh] * (0.55f + 0.45f * frac);
  float l = k * (pan > 0.f ? 1.f - pan : 1.f), r = k * (pan < 0.f ? 1.f + pan : 1.f);
  k64_voice_volume(vo, (s16)(l * 14000.f), (s16)(r * 14000.f), A_FRAMES);
}

static void audio_control(void) {
  // music for the scene
  int want = MUS_NONE;
  if (scene == SC_MENU || scene == SC_SELECT || scene == SC_STAND) want = MUS_MENU;
  else if (state == ST_RACE || state == ST_FINISH) want = cur_course;
  mus_want = want;
  if (mus_want != mus_cur) {
    mus_cur = mus_want;
    static const u8 *const song[6] = { mus_race0, mus_race1, mus_race2, mus_race3, mus_race4, mus_menu };
    if (mus_cur == MUS_NONE) k64_music_stop(&mus);
    else if (!k64_music_play(&mus, song[mus_cur])) k64_panic("80: bad song");
  }
  static u8 mvol = 70;
  u8 mt = (scene == SC_RACE && state == ST_FINISH) ? 22 : scene == SC_STAND ? 50 : 70;
  if (mt != mvol) { mvol = mt; k64_music_volume(&mus, mvol); }
  bool racing = scene == SC_RACE;
  // events from the state: countdown beeps, go, laps, finish; menu sounds from the pad edges
  static int pstate = -1, pscene = -1;
  if (racing && state == ST_COUNT) {
    int n = (int)st_t;
    if (n != cd_last && n < 3) { cd_last = n; sfx_ui(A_SFX_BEEP); }
  }
  if (racing && state == ST_RACE && pstate == ST_COUNT) sfx(A_SFX_GO, 1.f, 0.f, 1.f);
  if (racing && state == ST_FINISH && pstate == ST_RACE) sfx(A_SFX_FANFARE, 1.f, 0.f, 1.f);
  if (state == ST_INTRO || !racing) cd_last = -1;
  if (racing && state == ST_RACE && !battle)
    for (int p = 0; p < nplayers; p++) {
      if (kart[p].lap > plap[p] && plap[p] >= 1 && kart[p].lap <= laps) sfx(A_SFX_LAP, 0.9f, 0.f, 1.f);
      plap[p] = kart[p].lap;
    }
  if (!racing || state == ST_INTRO)
    for (int p = 0; p < 4; p++) plap[p] = 0;
  if (!racing) {
    for (int p = 0; p < 4; p++) {
      u32 pr = k64_pads[p].pressed;
      if (pr & (K64_PAD_A | K64_PAD_START)) sfx_ui(A_SFX_OK);
      else if (pr & K64_PAD_B) sfx_ui(A_SFX_BACK);
      else if (pr & (K64_PAD_UP | K64_PAD_DOWN | K64_PAD_LEFT | K64_PAD_RIGHT)) sfx_ui(A_SFX_MOVE);
    }
  }
  pstate = racing ? state : -1;
  pscene = scene;
  (void)pscene;
  // engines
  for (int p = 0; p < 4; p++) {
    bool on = racing && p < nplayers && !kart[p].done && !kart[p].out && state != ST_FINISH;
    if (!on) {
      if (mixer.v[V_ENG + p].on) eng_stop(V_ENG + p);
      continue;
    }
    const kart_t *k = &kart[p];
    float frac = clampf((k->speed < 0 ? -k->speed : k->speed) / (k->top * 1.2f), 0.f, 1.f);
    if (state == ST_COUNT && st_t > 2.2f) frac = 0.35f;   // the revs before the start
    float pan = nplayers == 1 ? 0.f : (p & 1) ? 0.6f : -0.6f;
    engine_voice(V_ENG + p, p, nplayers > 1 ? 0.7f : 1.f, pan, frac, k->boost > 0);
  }
  bool riv = racing && nplayers == 1 && state == ST_RACE && !kart[0].done;
  if (riv) {
    int bi = -1;
    float bd = 150.f * 150.f;
    for (int i = 1; i < nk; i++) {
      float dx = kart[i].x - kart[0].x, dy = kart[i].y - kart[0].y, d2 = dx * dx + dy * dy;
      if (!kart[i].out && d2 < bd) { bd = d2; bi = i; }
    }
    if (bi >= 0) {
      float d = k64_sqrtf(bd), s, c;
      k64_sincosf(kart[0].yaw, &s, &c);
      float pan = d > 1.f ? clampf(((kart[bi].x - kart[0].x) * c + (kart[bi].y - kart[0].y) * s) / d, -1.f, 1.f) : 0.f;
      float fr = clampf((kart[bi].speed < 0 ? -kart[bi].speed : kart[bi].speed) / (kart[bi].top * 1.2f), 0.f, 1.f);
      engine_voice(V_RIVAL, 3, 0.55f / (1.f + d * (1.f / 60.f)), pan * 0.8f, fr, false);
      riv = true;
    } else riv = false;
  }
  if (!riv && mixer.v[V_RIVAL].on) eng_stop(V_RIVAL);
  rival_on = riv;
}

// Mixes up to two buffers (the AI queue's room) on the RSP: a list with only the AUDIO command.
static void audio_mix(void) {
  for (int n = 0; n < 2; n++) {
    s16 *buf = k64_audio_next();
    if (!buf) break;
    k64_mixer_build_ex(&mixer, arecs, A_MAXREC, buf, A_FRAMES, k64_music_tick, &mus);
    k64_kgfx_list_t l;
    k64_kgfx_begin(&l, alist, K64_ARRAY_LEN(alist));
    k64_kgfx_audio(&l, arecs);
    k64_kgfx_end(&l);
    k64_kgfx_run_nordp(&l, false);
    u32 st = k64_kgfx_wait();
    if (st) k64_printf("[80] audio kgfx status %x\n", (unsigned)st);
    k64_audio_submit(buf);
  }
}

static int surface(float x, float y) {
  int cx = k64_floori(x) >> 3, cy = k64_floori(y) >> 3;
  if ((unsigned)cx >= 128 || (unsigned)cy >= 128) return S_GRASS;
  return cc->surf[cy * 128 + cx];
}

static float wp_yaw(int i) {
  const s16 *a = cc->wp[i % cc->nwp], *b = cc->wp[(i + 1) % cc->nwp];
  return k64_atan2f((float)(b[0] - a[0]), (float)-(b[1] - a[1]));
}

static float seg_h(int i, float f) {
  if (!hasdt()) return 0.f;
  if (f < 0.f) { i += cc->nwp - 1; f += 1.f; }   // behind waypoint i: on the segment before it
  int a = i % cc->nwp, b = (i + 1) % cc->nwp;
  return (float)cc->h[a] + (float)(cc->h[b] - cc->h[a]) * f;
}

// ---- course / race setup ----
#define C16(r, g, b) (u16)((((r) >> 3) << 11) | (((g) >> 3) << 6) | (((b) >> 3) << 1) | 1)

static void build_road_pal(void) {
  // the strip uses five flat colours; classify the baked palette by nearest and give each
  // palette (alternate segments) its own shades
  static const u8 key[5][3] = { { 62, 140, 52 }, { 96, 96, 108 }, { 216, 40, 40 }, { 240, 240, 240 }, { 178, 136, 86 } };
  static const u16 col[2][5] = {
    { C16(170, 150, 70), C16(132, 96, 92), C16(216, 40, 40), C16(244, 244, 244), C16(200, 130, 80) },
    { C16(148, 128, 58), C16(150, 112, 104), C16(244, 244, 244), C16(216, 40, 40), C16(184, 114, 68) },
  };
  for (int e = 0; e < 256; e++) {
    u16 c = tex_road.tlut[e];
    int r = ((c >> 11) & 31) << 3, g = ((c >> 6) & 31) << 3, b = ((c >> 1) & 31) << 3;
    int best = 0, bd = 1 << 30;
    for (int k = 0; k < 5; k++) {
      int d = (r - key[k][0]) * (r - key[k][0]) + (g - key[k][1]) * (g - key[k][1]) + (b - key[k][2]) * (b - key[k][2]);
      if (d < bd) { bd = d; best = k; }
    }
    road_pal[0][e] = col[0][best];
    road_pal[1][e] = col[1][best];
  }
  k64_dcache_writeback(road_pal, sizeof road_pal);
}

static u16 ocl[MAXOBJ];             // the objects karts collide with
static int nocl;
static const float orad[5] = { 7.f, 5.f, 4.f, 7.f, 3.f };   // collision radius per object type

static int roll_item(int i);
static void place_boxes(void) {
  nbox = 0;
  if (cur_course == ARENA) {
    for (int k = 0; k < 24 && nbox < NBOX; k++) {
      float a = (float)k * (2.f * K64_PI / 12.f) + (k >= 12 ? 0.26f : 0.f), r = k < 12 ? 205.f : 420.f, s, c;
      k64_sincosf(a, &s, &c);
      boxes[nbox++] = (box_t){ 512.f + s * r, 512.f - c * r, 0 };
    }
    return;
  }
  for (int k = 0; k < 8; k++) {
    int wi = (cc->nwp / 16 + k * cc->nwp / 8) % cc->nwp;
    float yaw = wp_yaw(wi), s, c;
    k64_sincosf(yaw, &s, &c);
    for (int side = -1; side <= 1; side += 2) {
      float lat = (float)side * 14.f;
      boxes[nbox++] = (box_t){ cc->wp[wi][0] + c * lat, cc->wp[wi][1] + s * lat, 0 };
    }
  }
}

static void load_course(int c) {
  cur_course = c;
  cc = &courses[c];
  u32 size = (u32)(plane_end[c] - plane_blob[c] + 1) & ~1u;
  if (!plane_ram) plane_ram = k64_memalign(64, 780000);
  if (size > 780000) k64_panic("80: plane blob too big");
  k64_pi_read(plane_ram, (u32)(uintptr_t)plane_blob[c], size);
  if (!k64_plane_from_blob(&plane, plane_ram)) k64_panic("80: bad plane blob");
  for (int i = 0; i < 256; i++) tlut[i] = plane.tlut[i];
  k64_dcache_writeback(tlut, sizeof tlut);
  plane.tlut = tlut;
  veh = veh_sel ? vsel_cat[veh_sel] : cc->veh;
  otex = &tex_objs[cc->veh];
  for (int o = 0; o < cc->nobj; o++) {
    int best = 0;
    float bd = 1e30f;
    for (int i = 0; i < cc->nwp; i++) {
      float dx = cc->wp[i][0] - cc->obj[o][0], dy = cc->wp[i][1] - cc->obj[o][1], d = dx * dx + dy * dy;
      if (d < bd) { bd = d; best = i; }
    }
    oidx[o] = (u8)best;
  }
  nocl = 0;
  for (int o = 0; o < cc->nobj; o++)
    if (!(c == ARENA && cc->obj[o][2] <= O_BUSH)) ocl[nocl++] = (u16)o;   // the arena's trees are outside the wall
  place_boxes();
}

static int gcd_i(int a, int b) { while (b) { int t = a % b; a = b; b = t; } return a; }

static void race_reset(void) {
  nk = battle ? nplayers + nbots : 8;
  int stride = nk / 3;
  while (gcd_i(stride, nk) != 1) stride++;
  for (int i = 0; i < nk; i++) {
    kart_t *k = &kart[i];
    *k = (kart_t){ 0 };
    if (battle) {   // a ring of spawn points facing the centre; humans spread around it
      int slot = (i * stride) % nk;
      float a = (float)slot * (2.f * K64_PI / (float)nk), R = (slot & 1) ? 300.f : 385.f, s, c;
      k64_sincosf(a, &s, &c);
      k->x = 512.f + s * R;
      k->y = 512.f - c * R;
      k->yaw = wrapf(a + K64_PI);
      k->bal = 3;
      k->lat = (float)((i * 7) % 5 - 2) * 9.f;
    } else {
      int slot = (i + 6) % nk;
      int row = slot / 2, col = slot & 1;
      int wi = cc->nwp - 2 - row * 2;
      const s16 *p = cc->wp[wi];
      float yaw = wp_yaw(wi), s, c;
      k64_sincosf(yaw, &s, &c);
      float lat = col ? 16.f : -16.f;
      k->x = p[0] + c * lat;
      k->y = p[1] + s * lat;
      k->yaw = yaw;
      k->wp = wi;
    }
    k->acc = racer_stat[rid[i]].acc;
    k->turn = racer_stat[rid[i]].turn;
    k->top = (i < nplayers ? 132.f : 118.f + (float)((i * 5) % 14)) + (float)racer_stat[rid[i]].top;
    k->line = (float)((i * 7) % 5 - 2) * 9.f;
    k->tgt = (u8)i;
    k->ai_t = 1.5f + (float)(i % 5);
  }
  for (int i = 0; i < NPROJ; i++) projs[i].life = 0;
  for (int i = 0; i < NHAZ; i++) hazs[i].life = 0;
  for (int i = 0; i < NFX; i++) fxs[i].t = 9.f;
  for (int i = 0; i < nbox; i++) boxes[i].t = 0;
  battle_left = 150.f;
  alive = nk;
  for (int i = 0; i < cc->nobj; i++) ostate[i] = (obj_state_t){ 0 };
  for (int i = 0; i < 6; i++) waves[i].life = 0;
  for (int i = 0; i < NWAKE; i++) wake[i].t = wake[i].life = 1.f;
  for (int i = 0; i < MAXOBJ; i++) ohgt[i] = 0.f;
  sea_t = 0.f;
  wave_t_next = 2.f;
  for (int p = 0; p < NPLAY; p++) pc[p] = (pcam_t){ 0, 150.f, 0, -1.f };
  state = ST_INTRO;
  st_t = 0;
  race_t = 0;
  stand_scored = false;
}

static void start_race(int c) {
  load_course(c);
  race_reset();
  scene = SC_RACE;
}

static void progress(kart_t *k) {
  int n = cc->nwp, best = k->wp;
  float bd = 1e30f;
  for (int d = -4; d <= 10; d++) {
    int i = (k->wp + d + n) % n;
    float dx = cc->wp[i][0] - k->x, dy = cc->wp[i][1] - k->y, dd = dx * dx + dy * dy;
    if (dd < bd) { bd = dd; best = i; }
  }
  if (k->wp > n * 3 / 4 && best < n / 4) k->lap++;
  else if (k->wp < n / 4 && best > n * 3 / 4) k->lap--;
  k->wp = best;
  const s16 *a = cc->wp[best], *b = cc->wp[(best + 1) % n];
  float tx = b[0] - a[0], ty = b[1] - a[1];
  float f = ((k->x - a[0]) * tx + (k->y - a[1]) * ty) / (tx * tx + ty * ty);
  f = clampf(f, -1.f, 1.f);
  k->hf = f;   // -1..1: seg_h takes the segment before the waypoint when negative (no height steps)
  k->prog = (float)k->lap * n + best + f;
}

static void drive(kart_t *k, float throttle, float steer, float dt, int idx) {
  int s = surface(k->x, k->y);
  float vmax = k->top * surf_fac[veh][s];
  if (s == S_BOOST && k->boost < 0.4f) { k->boost = 1.1f; if (idx < nplayers) sfx_world(A_SFX_BOOST, k->x, k->y, 0.8f); }
  if (hasdt()) {   // slopes: uphill slows, downhill pushes
    int a = k->wp % cc->nwp, b = (k->wp + 1) % cc->nwp;
    vmax *= clampf(1.f - (float)(cc->h[b] - cc->h[a]) * (1.f / 16.f) * 2.6f, 0.75f, 1.25f);
  }
  if (k->boost > 0) {
    k->boost -= dt;
    if (s == S_ROAD || s == S_BOOST || s == S_KERB) vmax = k->top * 1.5f;
    throttle = 1.f;
  }
  if (k->spin > 0) {
    k->spin -= dt;
    throttle = 0;
    steer = 0;
  }
  float drag = veh == 1 ? 0.7f : veh == 2 ? 0.9f : 1.2f;
  if (throttle > 0) k->speed += (vmax - k->speed) * k->acc * throttle * dt;
  else if (throttle < 0) k->speed += 170.f * throttle * dt;
  else k->speed -= k->speed * drag * dt;
  if (k->speed > vmax) k->speed -= (k->speed - vmax) * 2.5f * dt;
  if (k->speed < -30.f) k->speed = -30.f;
  float grip = clampf(k->speed / 70.f, -1.f, 1.f);
  float turn = k->turn * (veh == 1 ? 1.15f : veh == 2 ? 0.95f : 1.f);
  k->yaw = wrapf(k->yaw + steer * turn * grip * dt);
  float sn, c;
  k64_sincosf(k->yaw, &sn, &c);
  k->x += sn * k->speed * dt;
  k->y -= c * k->speed * dt;
  (void)idx;
  if (veh == 0 && s == S_KERB && k->z <= 0 && k->speed > 60.f) k->vz = 22.f;
  k->vz -= 200.f * dt;
  k->z += k->vz * dt;
  if (k->z < 0) { k->z = 0; k->vz = 0; }
  if (battle) {   // the arena wall
    if (k->x < 80.f || k->x > 944.f || k->y < 80.f || k->y > 944.f) k->speed *= 1.f - 3.f * dt;
    k->x = clampf(k->x, 78.f, 946.f);
    k->y = clampf(k->y, 78.f, 946.f);
  } else {
    k->x = clampf(k->x, 8.f, 1016.f);
    k->y = clampf(k->y, 8.f, 1016.f);
  }
}

static void ai(kart_t *k, int idx, float *throttle, float *steer) {
  int ahead = (k->wp + 4) % cc->nwp;
  float yaw = wp_yaw(ahead), s, c;
  k64_sincosf(yaw, &s, &c);
  float tx = cc->wp[ahead][0] + c * k->line, ty = cc->wp[ahead][1] + s * k->line;
  float want = k64_atan2f(tx - k->x, -(ty - k->y));
  float d = wrapf(want - k->yaw);
  // solid obstacles (not cones) up to 40 units ahead and close to the path: aim past their side
  {
    float fs, fc;
    k64_sincosf(k->yaw, &fs, &fc);
    for (int oi = 0; oi < nocl; oi++) {
      int o = ocl[oi];
      int oty = cc->obj[o][2];
      if (ostate[o].hit || oty == O_CONE) continue;
      float ox = cc->obj[o][0] - k->x, oy = cc->obj[o][1] - k->y;
      if (ox > 40.f || ox < -40.f || oy > 40.f || oy < -40.f) continue;
      float fwd = fs * ox - fc * oy, lat = fc * ox + fs * oy, r = orad[oty] + 7.f;
      if (fwd <= 0.f || fwd > 40.f || k64_fabsf(lat) > r) continue;
      d += (lat > 0.f ? -1.f : 1.f) * (r - k64_fabsf(lat)) / r * (1.f - fwd / 48.f) * 0.9f;
    }
  }
  *steer = clampf(d * 2.8f, -1.f, 1.f);
  *throttle = k64_fabsf(d) > 0.7f ? 0.5f : 1.f;
  // stalled against an obstacle (half a second under walking pace): back off for 0.6 s with
  // the wheel turned the other way, then try again
  if (k->stuck > 30) {
    *throttle = -1.f;
    *steer = -*steer;
    if (++k->stuck > 66) k->stuck = 0;
  } else if (k->speed < 12.f && k->spin <= 0.f) {
    k->stuck++;
  } else {
    k->stuck = 0;
  }
  if (idx >= nplayers) {   // rubber band against the lead human
    float gap = kart[0].prog - k->prog;
    k->top = 118.f + (float)((idx * 5) % 14) + (float)racer_stat[rid[idx]].top + clampf(gap * 0.6f, -8.f, 14.f);
  }
}

// ---- battle bots: cheap and staggered. A bot decides every 3rd frame (the others reuse the last
// decision), looks for a new goal every 24 frames: an item box while it holds nothing, else the nearest
// rival. Boxes are few, rivals are found by a squared distance scan (no sqrt, no sort).
static void ai_battle(kart_t *k, int idx, float *throttle, float *steer) {
  if ((frame + (u32)idx) % 3) { *throttle = k->ai_th; *steer = k->ai_st; return; }
  if (((frame / 3 + (u32)idx) & 7) == 0 || kart[k->tgt].out || k->tgt == idx) {
    float bd = 1e30f;
    int best = idx;
    for (int j = 0; j < nk; j++) {
      if (j == idx || kart[j].out) continue;
      float dx = kart[j].x - k->x, dy = kart[j].y - k->y, d = dx * dx + dy * dy;
      if (d < bd) { bd = d; best = j; }
    }
    k->tgt = (u8)best;
  }
  float tx = kart[k->tgt].x, ty = kart[k->tgt].y;
  if (k->item == IT_NONE || k->item == IT_MINE || k->item == IT_OIL) {   // go for a box
    float bd = 1e30f;
    for (int b = 0; b < nbox; b++) {
      if (boxes[b].t > 0) continue;
      float dx = boxes[b].x - k->x, dy = boxes[b].y - k->y, d = dx * dx + dy * dy;
      if (d < bd) { bd = d; tx = boxes[b].x; ty = boxes[b].y; }
    }
  }
  if (k->x < 130.f || k->x > 894.f || k->y < 130.f || k->y > 894.f) { tx = 512.f; ty = 512.f; }   // turn from the wall
  float want = k64_atan2f(tx - k->x, -(ty - k->y));
  float d = wrapf(want - k->yaw);
  *steer = clampf(d * 2.8f, -1.f, 1.f);
  *throttle = k64_fabsf(d) > 0.9f ? 0.5f : 1.f;
  k->ai_th = *throttle;
  k->ai_st = *steer;
}


static void spawn_fx(float x, float y, float z) {
  for (int i = 0; i < NFX; i++)
    if (fxs[i].t >= 1.2f) { fxs[i] = (fx_t){ x, y, z, 0 }; return; }
}

// A rival is hit (rocket / mine): spins out; in a battle it loses a balloon and may be knocked out.
static void hurt(int vi, int by) {
  kart_t *k = &kart[vi];
  if (k->out || k->shield > 0 || k->hit_cd > 0) return;
  k->spin = 1.1f;
  k->speed *= 0.25f;
  k->hit_cd = 1.6f;
  sfx_world(A_SFX_HIT, k->x, k->y, 1.f);
  spawn_fx(k->x, k->y, 8.f);
  if (!battle) return;
  if (by >= 0 && by != vi) kart[by].hits++;
  if (k->bal) k->bal--;
  if (!k->bal) {
    k->out = 1;
    k->elim_t = race_t;
    k->speed = 0;
    alive--;
    spawn_fx(k->x, k->y, 14.f);
  }
}

static int roll_item(int i) {
  static const u8 tab[16] = { IT_ROCKET, IT_ROCKET, IT_ROCKET, IT_SHIELD, IT_SHIELD, IT_BOOST, IT_BOOST, IT_OIL,
                              IT_MINE, IT_MINE, IT_MAGNET, IT_ROCKET, IT_BOOST, IT_MINE, IT_SHIELD, IT_ROCKET };
  int r = (int)(rnd() & 15);
  if (!battle && kart[i].place > nk / 2 && (r & 1)) return (r & 2) ? IT_ROCKET : IT_BOOST;   // the back gets help
  if (!battle && kart[i].place <= 2 && tab[r] == IT_ROCKET) return IT_OIL;
  return tab[r];
}

static void use_item(int i) {
  kart_t *k = &kart[i];
  int it = k->item;
  if (!it) return;
  k->item = IT_NONE;
  float s, c;
  k64_sincosf(k->yaw, &s, &c);
  switch (it) {
  case IT_ROCKET:
    for (int p = 0; p < NPROJ; p++) {
      if (projs[p].life > 0) continue;
      int best = -1;
      float bd = 340.f * 340.f;
      for (int j = 0; j < nk; j++) {   // homing target: the nearest rival in front
        if (j == i || kart[j].out) continue;
        float dx = kart[j].x - k->x, dy = kart[j].y - k->y, d2 = dx * dx + dy * dy;
        if (d2 < bd && s * dx - c * dy > 0.8f * k64_sqrtf(d2)) { bd = d2; best = j; }
      }
      projs[p] = (proj_t){ k->x + s * 12.f, k->y - c * 12.f, k->yaw, 3.5f, i, best };
      sfx_world(A_SFX_LAUNCH, k->x, k->y, 0.9f);
      break;
    }
    break;
  case IT_SHIELD: k->shield = 6.f; sfx_world(A_SFX_PICKUP, k->x, k->y, 0.7f); break;
  case IT_BOOST: k->boost = 1.6f; sfx_world(A_SFX_BOOST, k->x, k->y, 0.9f); break;
  case IT_OIL:
  case IT_MINE:
    for (int h = 0; h < NHAZ; h++)
      if (hazs[h].life <= 0) {
        hazs[h] = (haz_t){ k->x - s * 14.f, k->y + c * 14.f, it == IT_OIL ? 18.f : 25.f, i, (u8)it };
        sfx_world(A_SFX_DROP, k->x, k->y, 0.8f);
        break;
      }
    break;
  case IT_MAGNET: k->magnet = 4.f; sfx_world(A_SFX_PICKUP, k->x, k->y, 0.7f); break;
  }
}

// boxes, rockets, oil and mines, magnets: a few dozen records, nothing per pixel
static void update_items(float dt) {
  for (int b = 0; b < nbox; b++) {
    box_t *bx = &boxes[b];
    if (bx->t > 0) { bx->t -= dt; continue; }
    for (int i = 0; i < nk; i++) {
      kart_t *k = &kart[i];
      if (k->item || k->out) continue;
      float dx = k->x - bx->x, dy = k->y - bx->y;
      if (dx > 11.f || dx < -11.f || dx * dx + dy * dy > 121.f) continue;
      k->item = (u8)roll_item(i);
      if (i < nplayers) sfx_world(A_SFX_PICKUP, k->x, k->y, 0.9f);
      k->ai_t = 0.8f + (float)(rnd() & 255) * (1.f / 100.f);
      bx->t = 7.f;
      break;
    }
  }
  for (int p = 0; p < NPROJ; p++) {
    proj_t *r = &projs[p];
    if (r->life <= 0) continue;
    r->life -= dt;
    if (r->tgt >= 0 && !kart[r->tgt].out) {
      float want = k64_atan2f(kart[r->tgt].x - r->x, -(kart[r->tgt].y - r->y));
      r->yaw = wrapf(r->yaw + clampf(wrapf(want - r->yaw), -3.2f * dt, 3.2f * dt));
    }
    float s, c;
    k64_sincosf(r->yaw, &s, &c);
    r->x += s * 270.f * dt;
    r->y -= c * 270.f * dt;
    if (r->x < 70.f || r->x > 954.f || r->y < 70.f || r->y > 954.f) r->life = 0;
    for (int j = 0; j < nk && r->life > 0; j++) {
      if (j == r->owner || kart[j].out) continue;
      float dx = kart[j].x - r->x, dy = kart[j].y - r->y;
      if (dx > 9.f || dx < -9.f || dx * dx + dy * dy > 81.f) continue;
      r->life = 0;
      if (kart[j].shield > 0) spawn_fx(r->x, r->y, 6.f);
      hurt(j, r->owner);
    }
  }
  for (int h = 0; h < NHAZ; h++) {
    haz_t *z = &hazs[h];
    if (z->life <= 0) continue;
    z->life -= dt;
    for (int j = 0; j < nk && z->life > 0; j++) {
      kart_t *k = &kart[j];
      if (j == z->owner || k->out || k->z > 5.f) continue;
      float dx = k->x - z->x, dy = k->y - z->y;
      if (dx > 9.f || dx < -9.f || dx * dx + dy * dy > 81.f) continue;
      if (k->shield > 0) continue;
      if (z->type == IT_MINE) { z->life = 0; hurt(j, z->owner); }
      else if (k->spin <= 0) { k->spin = 0.9f; k->speed *= 0.6f; }
    }
  }
  for (int i = 0; i < nk; i++) {
    kart_t *k = &kart[i];
    if (k->shield > 0) k->shield -= dt;
    if (k->hit_cd > 0) k->hit_cd -= dt;
    if (k->magnet > 0) {   // pulls the rivals close in and slows them
      k->magnet -= dt;
      for (int j = 0; j < nk; j++) {
        if (j == i || kart[j].out) continue;
        float dx = k->x - kart[j].x, dy = k->y - kart[j].y;
        if (dx > 80.f || dx < -80.f || dx * dx + dy * dy > 6400.f) continue;
        kart[j].x += dx * 0.8f * dt;
        kart[j].y += dy * 0.8f * dt;
        kart[j].speed -= kart[j].speed * 0.6f * dt;
      }
    }
  }
  for (int i = 0; i < NFX; i++) if (fxs[i].t < 1.2f) fxs[i].t += dt;
}

static void collide(void) {
  for (int i = 0; i < nk; i++) {
    kart_t *k = &kart[i];
    if (k->out) continue;
    for (int oi = 0; oi < nocl; oi++) {
      int o = ocl[oi];
      if (ostate[o].hit) continue;
      float dx = k->x - cc->obj[o][0], dy = k->y - cc->obj[o][1];
      if (dx > 12.f || dx < -12.f) continue;
      int ty = cc->obj[o][2];
      float r = orad[ty] + 5.f;
      float d2 = dx * dx + dy * dy;
      if (d2 >= r * r || k->z > 6.f) continue;
      if (ty == O_CONE) {
        ostate[o].hit = true;
        ostate[o].vz = 120.f;
        if (k->spin <= 0 && k->speed > 40.f) k->spin = 0.9f;
        continue;
      }
      float d = k64_sqrtf(d2) + 1e-3f;
      k->x = cc->obj[o][0] + dx / d * r;
      k->y = cc->obj[o][1] + dy / d * r;
      k->speed *= -0.3f;
    }
    for (int j = i + 1; j < nk; j++) {
      kart_t *q = &kart[j];
      float dx = q->x - k->x;
      if (dx > 11.f || dx < -11.f || q->out) continue;
      float dy = q->y - k->y, d2 = dx * dx + dy * dy;
      if (d2 >= 11.f * 11.f) continue;
      float d = k64_sqrtf(d2) + 1e-3f, push = (11.f - d) * 0.5f;
      k->x -= dx / d * push; k->y -= dy / d * push;
      q->x += dx / d * push; q->y += dy / d * push;
      float m = (k->speed + q->speed) * 0.5f;
      k->speed = k->speed * 0.7f + m * 0.3f;
      q->speed = q->speed * 0.7f + m * 0.3f;
    }
    // sea: wave crests throw the boats up
    if (veh == 2 && cc->veh == 2)
      for (int w = 0; w < 6; w++) {
        if (waves[w].life <= 0 || (waves[w].kicked & (1 << i))) continue;
        float dx = k->x - waves[w].x, dy = k->y - waves[w].y;
        if (dx * dx + dy * dy < 16.f * 16.f && k->z < 3.f) {
          waves[w].kicked |= (u8)(1 << i);
          k->vz = 62.f;
          k->speed *= 0.93f;
        }
      }
  }
}

static void score_standings(void) {
  if (stand_scored) return;
  stand_scored = true;
  if (champ)
    for (int i = 0; i < nk; i++) pts[i] += pts_table[kart[i].place - 1];
}

static void sea_update(float dt) {
  sea_t += dt;
  k64_swell_t *w = &sea_sw;
  w->nwaves = 3;
  w->wave[0] = (k64_swell_wave_t){ 2.0f, 230.f, 0.35f, 20.f };
  w->wave[1] = (k64_swell_wave_t){ 1.2f, 150.f, 1.9f, 26.f };
  w->wave[2] = (k64_swell_wave_t){ 0.7f, 180.f, -1.0f, 15.f };
  w->t = sea_t;
  w->shade = 0.55f;
  w->nbumps = 0;
  for (int i = 0; i < 6; i++)   // the crests are the big swell: a hill that fades in and out
    if (waves[i].life > 0)
      w->bump[w->nbumps++] = (k64_swell_bump_t){ waves[i].x, waves[i].y, 46.f, 4.5f * clampf(waves[i].life, 0.f, 1.f) };
  for (int o = frame & 3; o < cc->nobj; o += 4) ohgt[o] = sea_at((float)cc->obj[o][0], (float)cc->obj[o][1]);
  for (int i = 0; i < nk; i++) {
    kart_t *k = &kart[i];
    if (k->out) continue;
    float sn, c;
    k64_sincosf(k->yaw, &sn, &c);
    // the hull rides the mean of the water at bow and stern
    k->wz = (sea_at(k->x + sn * 6.f, k->y - c * 6.f) + sea_at(k->x - sn * 6.f, k->y + c * 6.f)) * 0.5f;
  }
  for (int i = 0; i < NWAKE; i++)
    if (wake[i].t < wake[i].life) {
      wake[i].t += dt;
      wake[i].x += wake[i].vx * dt;
      wake[i].y += wake[i].vy * dt;
    }
  if (state != ST_RACE && state != ST_FINISH) return;
  for (int i = 0; i < nk; i++) {   // the V behind a boat: two arms, more and wider with speed
    const kart_t *k = &kart[i];
    if (k->out || k->z > 2.f || k->speed < 25.f) continue;
    int every = k->speed > 100.f ? 3 : k->speed > 60.f ? 4 : 6;
    if ((frame + i) % every) continue;
    bool near = false;
    for (int p = 0; p < nplayers; p++) {
      float dx = kart[p].x - k->x, dy = kart[p].y - k->y;
      if (dx * dx + dy * dy < 280.f * 280.f) near = true;
    }
    if (!near) continue;
    float sn, c;
    k64_sincosf(k->yaw, &sn, &c);
    float lat = 8.f + k->speed * 0.12f;
    for (int a = -1; a <= 1; a += 2) {
      wake_t *p = &wake[wake_next];
      wake_next = (wake_next + 1) % NWAKE;
      p->x = k->x - sn * 7.f + c * 3.f * a;
      p->y = k->y + c * 7.f + sn * 3.f * a;
      p->z = k->wz;
      p->vx = c * lat * a - sn * k->speed * 0.1f;
      p->vy = sn * lat * a + c * k->speed * 0.1f;
      p->t = 0.f;
      p->life = 0.45f + k->speed * 0.002f;
    }
  }
}

static void update(float dt) {
  st_t += dt;
  if (scene == SC_MENU) return;
  if (frame % (cur_course == 3 ? 3 : 6) == 0) k64_pal_cycle(tlut, PAL_WATER, 8, 1);
  if (frame % 2 == 0) k64_pal_cycle(tlut, PAL_BOOST, 8, 1);
  if (cc->veh == 2) sea_update(dt);
  for (int o = 0; o < cc->nobj; o++)
    if (ostate[o].hit && ostate[o].z > -100.f) {
      ostate[o].vz -= 300.f * dt;
      ostate[o].z += ostate[o].vz * dt;
    }
  if (scene == SC_STAND) return;
  if (state == ST_INTRO) {
    if (st_t > 2.6f) { state = ST_COUNT; st_t = 0; }
    return;
  }
  if (state == ST_COUNT) {
    if (st_t > 3.f) { state = ST_RACE; st_t = 0; }
    return;
  }
  race_t += dt;
  if (cc->veh == 2) {   // spawn a wave crest ahead of the leader now and then
    wave_t_next -= dt;
    for (int w = 0; w < 6; w++) if (waves[w].life > 0) waves[w].life -= dt;
    if (wave_t_next <= 0) {
      wave_t_next = 2.2f + (float)(rnd() & 255) * (1.f / 90.f);
      for (int w = 0; w < 6; w++)
        if (waves[w].life <= 0) {
          int lead = 0;
          for (int i = 1; i < nk; i++) if (kart[i].prog > kart[lead].prog) lead = i;
          int wi = (kart[lead].wp + 5 + (int)(rnd() % 5)) % cc->nwp;
          float yaw = wp_yaw(wi), s, c, lat = (float)((int)(rnd() % 41) - 20);
          k64_sincosf(yaw, &s, &c);
          waves[w] = (wave_t){ cc->wp[wi][0] + c * lat, cc->wp[wi][1] + s * lat, 5.f, 0 };
          break;
        }
    }
  }
  for (int i = 0; i < nk; i++) {
    kart_t *k = &kart[i];
    if (k->out) continue;
    float th = 0, stv = 0;
    bool human = i < nplayers && manual[i] && !k->done;
    if (human) {
      const k64_pad_t *p = &k64_pads[i];
      th = (p->held & K64_PAD_A) ? 1.f : (p->held & K64_PAD_B) ? -1.f : 0.f;
      stv = clampf(p->x / 64.f, -1.f, 1.f);
      if (p->held & K64_PAD_LEFT) stv = -1.f;
      if (p->held & K64_PAD_RIGHT) stv = 1.f;
      if (p->pressed & (K64_PAD_Z | K64_PAD_R)) use_item(i);
    } else {
      if (battle) ai_battle(k, i, &th, &stv);
      else ai(k, i, &th, &stv);
      if (k->item && (k->ai_t -= dt) <= 0) {   // the computer uses what it holds after a short while
        bool ok = true;
        if (k->item == IT_ROCKET && battle) {   // a rocket needs a rival ahead
          const kart_t *t = &kart[k->tgt];
          float s, c;
          k64_sincosf(k->yaw, &s, &c);
          float dx = t->x - k->x, dy = t->y - k->y, d2 = dx * dx + dy * dy;
          ok = !t->out && d2 < 320.f * 320.f && s * dx - c * dy > 0.7f * k64_sqrtf(d2);
        }
        if (ok) use_item(i);
        else k->ai_t = 0.35f;
      }
    }
    drive(k, th, stv, dt, i);
  }
  update_items(dt);
  collide();
  if (battle) {
    battle_left -= dt;
    bool humans = false;
    for (int p = 0; p < nplayers; p++) humans = humans || !kart[p].out;
    if (state == ST_RACE && (alive <= 1 || battle_left <= 0 || !humans)) {
      // ranking: the last ones standing, then by hits and balloons; knocked-out karts by how late they fell
      for (int i = 0; i < nk; i++) {
        const kart_t *a = &kart[i];
        float sa = a->out ? a->elim_t : 1000.f + (float)(a->hits * 10 + a->bal);
        int p = 1;
        for (int j = 0; j < nk; j++) {
          const kart_t *b = &kart[j];
          float sb = b->out ? b->elim_t : 1000.f + (float)(b->hits * 10 + b->bal);
          if (sb > sa || (sb == sa && j < i)) p++;
        }
        kart[i].place = p;
      }
      state = ST_FINISH;
      st_t = 0;
    }
    if (state == ST_FINISH && st_t > 3.5f) { scene = SC_STAND; st_t = 0; }
    return;
  }
  for (int i = 0; i < nk; i++) {
    kart_t *k = &kart[i];
    progress(k);
    if (!k->done && k->lap > laps) { k->done = true; k->finish_t = race_t; }
  }
  for (int i = 0; i < nk; i++) {
    int p = 1;
    for (int j = 0; j < nk; j++) {
      if (j == i) continue;
      const kart_t *a = &kart[i], *b = &kart[j];
      bool ahead = a->done || b->done ? (b->done && (!a->done || b->finish_t < a->finish_t))
                                      : b->prog > a->prog;
      if (ahead) p++;
    }
    kart[i].place = p;
  }
  for (int p = 0; p < nplayers; p++) {
    if (kart[p].lap == laps && pc[p].final_shown == 0) { pc[p].final_shown = 1; pc[p].banner = 0; }
    if (pc[p].banner >= 0) pc[p].banner += dt;
  }
  bool all = true;
  for (int p = 0; p < nplayers; p++) all = all && kart[p].done;
  if (state == ST_RACE && all) { state = ST_FINISH; st_t = 0; }
  if (state == ST_FINISH && st_t > 3.5f) { score_standings(); scene = SC_STAND; st_t = 0; }
}

// ---- camera ----
typedef struct { int x0, y0, x1, y1, hz; } vrect_t;
static vrect_t vr;                 // the view being drawn
static float cam_cur_yaw;

// The kart a view follows: its player, or (battle, knocked out) the next one still in.
static int view_kart(int p) {
  if (!kart[p].out) return p;
  for (int j = 0; j < nk; j++) if (!kart[j].out && (j < nplayers || alive > 0)) return j;
  return p;
}

static void camera(k64_plane_cam_t *c, int p, float dt) {
  const kart_t *k = &kart[view_kart(p)];
  pcam_t *pcm = &pc[p];
  float want = k->yaw;
  if (state == ST_INTRO) pcm->yaw = want;
  else pcm->yaw = wrapf(pcm->yaw + wrapf(want - pcm->yaw) * clampf(5.f * dt, 0.f, 1.f));
  float boost = k->boost > 0 ? clampf(k->boost * 2.f, 0.f, 1.f) : 0.f;
  float target = 150.f - 34.f * boost;
  pcm->focal += (target - pcm->focal) * clampf(6.f * dt, 0.f, 1.f);
  float dist = 44.f, height = 21.f, yaw = pcm->yaw, focal = pcm->focal;
  if (state == ST_INTRO) {
    float e = smooth(st_t / 2.4f);
    height = 520.f + (21.f - 520.f) * e;
    dist = 44.f + 140.f * (1.f - e);
    yaw = pcm->yaw + K64_PI * (1.f - e);
    focal = 150.f + 60.f * (1.f - e);
  }
  if (state == ST_FINISH) {
    float e = smooth(st_t / 3.f);
    yaw = pcm->yaw + 2.f * K64_PI * e * 0.75f;
    dist = 44.f + 30.f * e;
    height = 21.f + 25.f * e;
  }
  float s, co;
  k64_sincosf(yaw, &s, &co);
  c->x = k->x - s * dist;
  c->y = k->y + co * dist;
  c->height = height;
  if (view3d && state != ST_INTRO) c->height += seg_h(k->wp, k->hf);
  c->yaw = yaw;
  float fsc = (float)(vr.x1 - vr.x0) * (1.15f / W);   // narrower views keep roughly the same angle
  c->focal = focal * (fsc > 1.f ? 1.f : fsc);
  c->cx = (float)(vr.x0 + vr.x1) * 0.5f;
  c->horizon = vr.y0 + vr.hz;
  c->near = 6.f;
  c->far = height > 100.f ? 1600.f : 780.f;
  c->roll = 0;
  cam_cur_yaw = yaw;
}

// ---- drawing ----
static s16 bclip[4] = { 0, 0, W, H };

static void gradient_rows(int y0, int y1, const u32 *cols, u32 n) {
  k64_raster_gradient(&rs, y0, y1, cols, n);
}

static void after_raster(void) {
  k64_raster_flush(&rs);
  k64_rmode_forget();
  k64_tex_tmem_forget();
}

static void blit_ranges(float yaw) {
  k64_2d_mode_blend(255);
  float turn = yaw * (1.f / (2.f * K64_PI));
  float om = -turn * 1024.f, oh = -turn * 2048.f;
  om -= 256.f * k64_floorf(om / 256.f);
  oh -= 256.f * k64_floorf(oh / 256.f);
  float sc = (float)vr.hz / 78.f;
  for (float x = vr.x0 + om - 256.f; x < vr.x1; x += 256.f) {
    k64_blit_t b = k64_blit_init(x, vr.y0 + vr.hz - 46.f * sc);
    b.sy = sc;
    k64_2d_blit(&tex_mount, &b);
  }
  for (float x = vr.x0 + oh - 256.f; x < vr.x1; x += 256.f) {
    k64_blit_t b = k64_blit_init(x, vr.y0 + vr.hz - 28.f * sc);
    b.sy = sc;
    k64_2d_blit(&tex_hills, &b);
  }
}

static void draw_backdrop(float yaw) {
  k64_split_rect_t r = { (s16)vr.x0, (s16)vr.y0, (s16)vr.x1, (s16)vr.y1 };
  k64_raster_view(&rs, vr.x0, vr.y0, vr.x1, vr.y1);
  int hy = vr.y0 + vr.hz;
  float turn = yaw * (1.f / (2.f * K64_PI));
  static const u32 sky_blue[3] = { 0x2448B4FF, 0x6094E0FF, 0xA8CEF4FF };
  static const u32 sky_warm[3] = { 0x4060B8FF, 0xA0A8D8FF, 0xF0C890FF };
  static const u32 sky_air[3] = { 0x1C58D0FF, 0x5CA0F0FF, 0xBCE0FFFF };
  static const u32 sky_sea[3] = { 0x3868C0FF, 0x90B4E8FF, 0xFFD8A8FF };
  static const u32 ground[2] = { 0x3E8632FF, 0x3E8632FF };
  // the plane ends at its draw distance a few lines under the horizon: fill that band with
  // the far colour of the floor so nothing of the previous frame shows through
  static const u32 far_land[2] = { 0x3E8632FF, 0x3E8632FF };
  static const u32 far_air[2] = { 0xBCE0FFFF, 0xBCE0FFFF };
  static const u32 far_sea[2] = { 0x286096FF, 0x286096FF };
  if (!(cur_course == 1 && view3d)) {
    int fy = hy + 14 < vr.y1 ? hy + 14 : vr.y1;
    gradient_rows(hy, fy, cur_course == 2 ? far_air : cur_course == 3 ? far_sea : far_land, 2);
  }
  switch (cur_course) {
  case 0:
  case 1:
  case ARENA:
    gradient_rows(vr.y0, hy, cur_course == 1 ? sky_warm : sky_blue, 3);
    if (cur_course == 1 && view3d) gradient_rows(hy, vr.y1, ground, 2);
    after_raster();
    k64_split_scissor(&r);
    blit_ranges(yaw);
    k64_split_scissor_full(W, H);
    break;
  case 2: {
    gradient_rows(vr.y0, hy, sky_air, 3);
    float off = -turn * 2048.f;
    u32 n = (u32)vr.hz;
    for (u32 i = 0; i < n; i++)
      ln[i] = (k64_raster_line_t){ (s16)(((int)(off * (0.6f + 0.9f * (1.f - (float)i / n)) + frame * 0.35f)) & 511),
                                   (s16)(i * 63 / n), 0, 0, 0 };
    k64_raster_layer(&rs, &s_clouds, ln, vr.y0, hy, 255);
    after_raster();
    break;
  }
  default: {
    gradient_rows(vr.y0, hy, sky_sea, 3);
    // the sun: a circle window
    float sun_x = 230.f - turn * 640.f;
    sun_x -= 960.f * k64_floorf(sun_x / 960.f) - 100.f;
    float rad = 16.f * vr.hz / 78.f;
    k64_raster_iris(sp, 0, vr.hz, (float)vr.x0 + sun_x, vr.hz * 0.45f, rad);
    k64_raster_window(&rs, sp, vr.y0, hy, 0xFFF0C0FF, false);
    u32 nl = vr.hz < 40 ? (u32)vr.hz : 40;
    float off = -turn * 1536.f;
    k64_raster_lines_set(ln, nl, (int)off & 511, 0);
    for (u32 i = 0; i < nl; i++) ln[i].sy = (s16)(i + 40 - nl);
    k64_raster_wave_x(ln, nl, 1.5f, 9.f, frame * 0.07f);
    k64_raster_layer(&rs, &s_coast, ln, hy - (int)nl, hy, 255);
    after_raster();
    break;
  }
  }
}

typedef struct {
  float key;
  s16 x, y;
  u16 scale;
  u8 tex, s, t, w, h, flags, color;
} spr_t;
static spr_t spr[MAXSPR];
static int nspr;
static u8 segvis[256];

// Queues a sprite; returns its size factor (0: culled).
static float push_sprite(const k64_plane_view_t *v, float u, float vv, float z, float world, u8 tex, u8 s, u8 t,
                         u8 w, u8 h, u8 flags, u8 color) {
  float sx, sy, sc;
  if (nspr >= MAXSPR || !k64_plane_project(v, u, vv, z, &sx, &sy, &sc)) return 0.f;
  float k = sc * world;
  if (k < 0.09f || k > 12.f) return 0.f;   // under 0.09: a pixel or two at the horizon, noise
  float pw = w * k, ph = h * k;
  float ytop = view3d ? (float)vr.y0 : (float)(vr.y0 + vr.hz - 4);
  if (sx + pw * 0.5f < vr.x0 || sx - pw * 0.5f > vr.x1 || sy < ytop || sy - ph > vr.y1) return 0.f;
  spr_t *p = &spr[nspr++];
  p->key = sc;
  p->x = (s16)k64_floori(sx - pw * 0.5f);
  p->y = (s16)k64_floori(sy - ph);
  p->scale = (u16)(k * 256.f + 0.5f);
  p->tex = tex; p->s = s; p->t = t; p->w = w; p->h = h; p->flags = flags; p->color = color;
  return k;
}

static k64_kgfx_sprites_t *batch_begin(u32 flags) {
  k64_kgfx_sprites_t *b = (k64_kgfx_sprites_t *)batch_mem;
  b->count = 0;
  b->tile = K64_SPRITE_TILE;
  b->flags = (u8)flags;
  for (int i = 0; i < 4; i++) b->clip[i] = bclip[i];
  for (int i = 0; i < 16; i++) b->pal[i] = racer_rgba[i & 7];
  return b;
}

static void batch_flush(k64_kgfx_sprites_t *b) {
  if (!b->count) return;
  k64_k2d_sprites(b);
  k64_k2d_wait();
}

#define TX_OBJ 8     // scenery sheet
#define TX_ITEMS 9   // items sheet (boxes, rockets, puddles, rings, balloons)
#define TX_DOT 10    // far racers: the scenery sheet's ellipse as a team-coloured dot

static void group_flush(int from, int to) {
  int tex = spr[from].tex;   // 0..7 the racer's vehicle, 8 the scenery
  k64_kgfx_sprites_t *b = batch_begin(tex == TX_DOT ? K64_SPR_COLOR : 0);
  if (tex == TX_DOT) k64_2d_mode_tint(0xFFFFFFFF);
  else k64_2d_mode_blend(255);
  k64_2d_sprites_begin(tex < 8 ? &tex_veh[veh * 8 + tex] : tex == TX_ITEMS ? &tex_items : otex);
  for (int i = from; i < to; i++) {
    const spr_t *p = &spr[i];
    b->spr[b->count++] = k64_kgfx_sprite(p->x, p->y, p->scale, p->s, p->t, p->w, p->h, p->flags, p->color);
  }
  batch_flush(b);
}

#define VW 0.42f   // world size of the vehicle sprites (32 px frames)
#define VEH_BASE 0.80f   // ground row of the vehicle frames (fraction of the height)

static float hover_of(int i) {
  if (veh == 1) return 11.f + 2.5f * k64_sinf(frame * 0.12f + i * 1.7f);
  if (veh == 2 && cc->veh == 2) return kart[i].wz;
  return 0.f;
}

#define LOD_K 0.2f   // battle: racers smaller than this (in screen scale) are drawn as dots

static void draw_world(const k64_plane_view_t *v, const k64_plane_cam_t *cam, int viewer) {
  nspr = 0;
  viewer = view_kart(viewer);
  for (int i = 0; i < nk; i++) {
    if (kart[i].out) continue;
    float h = view3d ? seg_h(kart[i].wp, kart[i].hf) : cc->veh == 2 ? kart[i].wz : 0.f;
    if (view3d && !segvis[kart[i].wp % cc->nwp]) continue;
    float kk = push_sprite(v, kart[i].x, kart[i].y, h, VW, 8, 96, 24, 24, 8, 0, 0);
    if (battle && kk > 0.f && kk < LOD_K) nspr--;   // far racers: no shadow (they are dots)
  }
  if (nspr) {
    k64_kgfx_sprites_t *b = batch_begin(0);
    k64_2d_mode_tint(0x00000070);
    k64_2d_sprites_begin(otex);
    for (int i = 0; i < nspr; i++)
      b->spr[b->count++] = k64_kgfx_sprite(spr[i].x, spr[i].y + (s16)(spr[i].h * spr[i].scale / 512),
                                           spr[i].scale, 96, 24, 24, 8, 0, 0);
    batch_flush(b);
  }

#ifdef NO_WAKE
  if (0) {
#else
  if (cc->veh == 2) {   // foam of the boats' wakes // three fades, under the racers
#endif
    nspr = 0;
    for (int i = 0; i < NWAKE; i++) {
      const wake_t *p = &wake[i];
      if (p->t >= p->life) continue;
      float a = p->t / p->life;
      push_sprite(v, p->x, p->y, p->z, 0.12f + a * 0.2f, 8, 96, 24, 24, 8, 0, a < 0.33f ? 0 : a < 0.66f ? 1 : 2);
    }
    static const u32 foam[3] = { 0xE8F4FFC0, 0xE8F4FF80, 0xE8F4FF40 };
    for (int f = 0; f < 3; f++) {
      k64_kgfx_sprites_t *b = batch_begin(0);
      for (int i = 0; i < nspr; i++)
        if (spr[i].color == f)
          b->spr[b->count++] = k64_kgfx_sprite(spr[i].x, spr[i].y, spr[i].scale, 96, 24, 24, 8, 0, 0);
      if (!b->count) continue;
      k64_2d_mode_tint(foam[f]);
      k64_2d_sprites_begin(otex);
      batch_flush(b);
    }
  }

  nspr = 0;
  static const u8 osrc[6][4] = { { 0, 0, 24, 32 }, { 24, 0, 16, 16 }, { 40, 0, 8, 12 }, { 48, 0, 16, 16 },
                                 { 64, 0, 16, 32 }, { 80, 0, 32, 16 } };
  static const float oworld[6] = { 1.f, 0.9f, 0.7f, 0.8f, 0.9f, 1.f };
  for (int o = 0; o < cc->nobj; o++) {
    if (ostate[o].hit && ostate[o].z < -40.f) continue;
    if (view3d && !segvis[oidx[o]]) continue;
    int ty = cc->obj[o][2];
    float z = (ostate[o].hit ? ostate[o].z : 0.f) + (view3d ? (float)cc->h[oidx[o]] : 0.f) + (cc->veh == 2 ? ohgt[o] : 0.f);
    push_sprite(v, cc->obj[o][0], cc->obj[o][1], z, oworld[ty], 8, osrc[ty][0], osrc[ty][1], osrc[ty][2],
                osrc[ty][3], 0, 0);
  }
  if (cc->veh == 2)
    for (int w = 0; w < 6; w++)
      if (waves[w].life > 0)
        push_sprite(v, waves[w].x, waves[w].y, sea_at(waves[w].x, waves[w].y), oworld[5], 8, osrc[5][0], osrc[5][1], osrc[5][2], osrc[5][3], 0, 0);
  // items on the course: boxes, oil / mines on the ground, rockets (under the racers)
  int it0 = nspr;
  for (int b = 0; b < nbox; b++)
    if (boxes[b].t <= 0)
      push_sprite(v, boxes[b].x, boxes[b].y, (cc->veh == 2 ? sea_at(boxes[b].x, boxes[b].y) : 0.f) + 7.f + 2.f * k64_sinf(frame * 0.1f + b), 0.8f, TX_ITEMS, SL_BOX * 16 % 128,
                  SL_BOX / 8 * 16, 16, 16, 0, 0);
  for (int h = 0; h < NHAZ; h++)
    if (hazs[h].life > 0) {
      int sl = hazs[h].type == IT_OIL ? SL_PUDDLE : SL_MINE;
      push_sprite(v, hazs[h].x, hazs[h].y, cc->veh == 2 ? sea_at(hazs[h].x, hazs[h].y) : 0.f, 0.8f, TX_ITEMS, sl % 8 * 16, sl / 8 * 16, 16, 16, 0, 0);
    }
  for (int p = 0; p < NPROJ; p++)
    if (projs[p].life > 0)
      push_sprite(v, projs[p].x, projs[p].y, 6.f, 0.8f, TX_ITEMS, SL_MISSILE % 8 * 16, SL_MISSILE / 8 * 16, 16, 16, 0, 0);
  for (int i = it0; i < nspr; i++) spr[i].key = -0.8f;   // items go under the racers
  for (int i = 0; i < nk; i++) {
    const kart_t *k = &kart[i];
    if (k->out) continue;
    if (view3d && !segvis[k->wp % cc->nwp]) continue;
    float view = k64_atan2f(k->x - cam->x, -(k->y - cam->y));
    float a = wrapf(k->yaw - view + (k->spin > 0 ? k->spin * 14.f : 0.f));
    if (i == viewer && k->spin <= 0) a = 0;
    float aa = k64_fabsf(a);   // views: behind, 40, 90 and 150 degrees (the other side is flipped)
    int idx = aa < 0.35f ? 0 : aa < 1.13f ? 1 : aa < 2.1f ? 2 : 3;
    u8 flags = a > 0 ? K64_SPR_FLIPX : 0;
    if (i == viewer && k->spin <= 0 && manual[viewer]) {
      float st = clampf(k64_pads[viewer].x / 64.f, -1.f, 1.f);
      if (k64_fabsf(st) > 0.5f) { idx = 1; flags = st > 0 ? K64_SPR_FLIPX : 0; }
    }
    float z = k->z + hover_of(i) + (view3d ? seg_h(k->wp, k->hf) : 0.f);
    float kk = push_sprite(v, k->x, k->y, z, VW, rid[i], (u8)(idx * 32), 0, 32, 32, flags, 0);
    if (kk <= 0.f) continue;
    spr_t *p = &spr[nspr - 1];
    // the vehicle frames stand on row VEH_BASE of 32 (make_vehicles.py base=0.80), not on the
    // bottom edge: drop the sprite so the wheels / hull touch the ground point
    s16 sink = (s16)(32.f * (1.f - VEH_BASE) * kk + 0.5f);
    p->y += sink;
    if (veh == 2 && cc->veh == 2) {   // the hull sits in the water: lower it and cut it at the waterline
      p->y += (s16)(3.f * kk + 0.5f);
      p->h = 22;
    }
    if (!battle) continue;
    if (kk < LOD_K) {   // far racer: a dot (same batch for all of them), no texture switch
      int dw = (int)(p->scale * 32 / 256) , sc = (int)(p->scale * 3 / 2) + 24;
      p->x = (s16)(p->x + dw / 2 - sc * 24 / 512);
      p->y = (s16)(p->y - sink + dw - sc * 8 / 256);
      p->scale = (u16)sc;
      p->tex = TX_DOT; p->s = 96; p->t = 24; p->w = 24; p->h = 8; p->flags = 0; p->color = rid[i] & 7;
      p->key = -0.5f;
    } else {   // racers of the same model together (a texture switch costs more than a depth error)
      p->key = 1000.f + (float)rid[i] * 100.f + (p->key > 99.f ? 99.f : p->key);
      if (k->bal) {   // balloons above the nearer ones
        int nb = k->bal;
        for (int b = 0; b < nb; b++) {
          int n0 = nspr;
          float a = ((float)b - (float)(nb - 1) * 0.5f) * 5.f;
          float sn, cs;
          k64_sincosf(cam->yaw, &sn, &cs);
          if (push_sprite(v, k->x + cs * a, k->y + sn * a, z + 17.f + (b == 1 ? 4.f : 0.f), 0.5f, TX_ITEMS,
                          SL_BALLOON * 16 % 128, SL_BALLOON / 8 * 16, 16, 16, 0, 0) > 0.f)
            spr[n0].key = 5000.f;
        }
      }
    }
  }
  for (int i = 0; i < nk; i++)   // shields around the racers (blinking when about to end)
    if (kart[i].shield > 0 && !kart[i].out && (kart[i].shield > 1.5f || (frame & 4))) {
      int n0 = nspr;
      if (push_sprite(v, kart[i].x, kart[i].y, kart[i].z + hover_of(i) + 6.f, 0.9f, TX_ITEMS, SL_RING % 8 * 16,
                      SL_RING / 8 * 16, 16, 16, 0, 0) > 0.f)
        spr[n0].key = 5000.f;
    }
  for (int i = 0; i < NFX; i++)   // pops
    if (fxs[i].t < 1.2f) {
      int n0 = nspr, sl = fxs[i].t < 0.35f ? SL_POP0 : SL_POP1;
      if (push_sprite(v, fxs[i].x, fxs[i].y, fxs[i].z + fxs[i].t * 14.f, 0.3f + fxs[i].t * 0.5f, TX_ITEMS, sl % 8 * 16,
                      sl / 8 * 16, 16, 16, 0, 0) > 0.f)
        spr[n0].key = 5000.f;
    }
  // small views (3-4 players) and battles: the scenery goes first in one batch instead of between the racers
  if (nplayers >= 3 || battle)
    for (int i = 0; i < nspr; i++)
      if (spr[i].tex == 8) spr[i].key = -1.f;
  for (int i = 1; i < nspr; i++) {
    spr_t t = spr[i];
    int j = i - 1;
    while (j >= 0 && spr[j].key > t.key) { spr[j + 1] = spr[j]; j--; }
    spr[j + 1] = t;
  }
  int from = 0;
  for (int i = 1; i <= nspr; i++)
    if (i == nspr || spr[i].tex != spr[from].tex) {
      group_flush(from, i);
      from = i;
    }
}

// Pseudo-3D road: each screen line of the strip comes from the projected centre line. Returns
// via segvis which waypoints are seen (crests hide the road behind them).
static void road3d(const k64_plane_view_t *v, const k64_plane_cam_t *cam, const kart_t *k) {
  int n = cc->nwp, vy0 = vr.y0, vy1 = vr.y1, hy = vr.y0 + vr.hz;
  int rows = vy1 - vy0;
  for (int i = 0; i < rows; i++) ln[i] = (k64_raster_line_t){ 0, 1, 0, 1, 0 };
  for (int i = 0; i < n; i++) segvis[i] = 0;
  float px[NSEG], py[NSEG], pr[NSEG];
  u8 pok[NSEG];
  int idx[NSEG];
  for (int j = 0; j < NSEG; j++) {
    int i = (k->wp - 7 + j + n * 2) % n;
    idx[j] = i;
    float sc;
    pok[j] = k64_plane_project(v, cc->wp[i][0], cc->wp[i][1], (float)cc->h[i], &px[j], &py[j], &sc);
    pr[j] = TRACK_ROAD * sc / ROAD_K;
  }
  // the chain starts at the camera: in tight bends the road behind it (points before the
  // camera along the course) can still be in front of the eye, and starting there hides the
  // road ahead (its segments come out "behind a crest")
  int j0 = 0;
  {
    float bd = 1e30f;
    for (int j = 0; j <= 7; j++) {
      float dx = cc->wp[idx[j]][0] - cam->x, dy = cc->wp[idx[j]][1] - cam->y, d = dx * dx + dy * dy;
      if (d < bd) { bd = d; j0 = j; }
    }
    if (j0 > 0) j0--;
  }
  while (j0 < NSEG && !pok[j0]) j0++;
  if (j0 >= NSEG - 1) return;
  int clip = vy1;
#define PUT(Y, XC, R, SEG) do { int yy = (Y) - vy0; \
    ln[yy].sx = (s16)((512 - (int)(XC) + vr.x0) & 1023); \
    int rr = (int)(R); ln[yy].sy = (s16)(rr < 1 ? 1 : rr > ROAD_ROWS - 1 ? ROAD_ROWS - 1 : rr); \
    ln[yy].pal = (u8)(((SEG) >> 1) & 1); ln[yy].skip = 0; } while (0)
  // below the nearest projected point: widen towards the screen bottom
  int ya0 = (int)py[j0];
  if (ya0 < vy1) {
    int ys = ya0 < vy0 ? vy0 : ya0;
    float den = py[j0] - hy;
    for (int y = ys; y < vy1; y++) {
      float r = den > 1.f ? pr[j0] * (float)(y - hy) / den : pr[j0];
      PUT(y, px[j0], r, idx[j0]);
    }
    segvis[idx[j0]] = 1;
    clip = ys;
  }
  for (int j = j0 + 1; j < NSEG; j++) {
    if (!pok[j]) break;
    float ya = py[j - 1], yb = py[j];
    int ybi = (int)(yb + 0.999f), yai = (int)(ya + 0.999f);
    if (yb >= ya || ybi >= clip) continue;
    int top = ybi < vy0 ? vy0 : ybi;
    int bot = yai < clip ? yai : clip;
    if (bot > vy1) bot = vy1;
    float inv = 1.f / (ya - yb);
    for (int y = top; y < bot; y++) {
      float t = ((float)y - yb) * inv;
      PUT(y, px[j] + (px[j - 1] - px[j]) * t, pr[j] + (pr[j - 1] - pr[j]) * t, idx[j - 1]);
    }
    if (top < bot) segvis[idx[j - 1]] = 1;
    clip = top;
    if (clip <= vy0) break;
  }
#undef PUT
  k64_raster_layer(&rs, &s_road, ln, vy0, vy1, 255);
  after_raster();
}

static void glyph_text(const char *s, float cx, float cy, float scale, float angle, u32 rgba, float wobble) {
  k64_kgfx_sprites_t *b = batch_begin(K64_SPR_COLOR | K64_SPR_ROT);
  b->pal[0] = rgba;
  b->pal[1] = 0x000000C0;
  k64_kgfx_sprite_rot_t *r = k64_kgfx_sprites_rot(b);
  int n = 0;
  while (s[n]) n++;
  float adv = 13.f * scale, cs, sn;
  k64_sincosf(angle, &sn, &cs);
  for (int pass = 0; pass < 2; pass++) {
    for (int i = 0; i < n; i++) {
      int gi = 0;
      while (GLYPHS[gi] && GLYPHS[gi] != s[i]) gi++;
      if (!GLYPHS[gi] || s[i] == ' ') continue;
      float off = (i - (n - 1) * 0.5f) * adv;
      float wy = wobble * k64_sinf(frame * 0.2f + i * 0.9f);
      float x = cx + off * cs - wy * sn, y = cy + off * sn + wy * cs;
      float d = pass == 0 ? 2.f * scale : 0.f;
      if (b->count < MAXSPR - 1 &&
          k64_kgfx_sprite_rot(&r[b->count], x + d, y + d, scale, scale, angle, (gi % 8) * 16, (gi / 8) * 16, 16, 16,
                              pass == 0 ? 1 : 0, b->clip))
        b->count++;
    }
  }
  if (!b->count) return;
  k64_2d_mode_tint(0xFFFFFFFF);
  k64_2d_sprites_begin(&tex_glyph);
  batch_flush(b);
}

static void draw_minimap(const s16 *clip) {
  const kart_t *p = &kart[view_kart(0)];
  k64_plane_view_t v;
  k64_rdp_set_other_modes(K64_OM_FILL);
  k64_rdp_set_fill_color(k64_fill_color(16, 20, 40));
  k64_rdp_fill_rect(clip[0] - 2, clip[1] - 2, clip[2] + 2, clip[3] + 2);
  k64_rmode_forget();
  if (battle)   // the whole arena, north up
    k64_plane_view_affine(&v, 512.f, 512.f, 0.f, 0.075f, 0.075f, (clip[0] + clip[2]) * 0.5f, (clip[1] + clip[3]) * 0.5f,
                          clip);
  else
    k64_plane_view_affine(&v, p->x, p->y, -p->yaw, 0.075f, 0.075f, (clip[0] + clip[2]) * 0.5f,
                          (clip[1] + clip[3]) * 0.5f + 12.f, clip);
  v.detail = 2.f;
  k64_plane_draw(&plane, &v);
  k64_tex_tmem_forget();
  // one team-coloured dot per kart (the scenery sheet's shadow ellipse as the mask)
  k64_kgfx_sprites_t *b = batch_begin(K64_SPR_COLOR);
  for (int i = 0; i < 4; i++) b->clip[i] = clip[i];
  for (int i = nk - 1; i >= 0; i--) {
    float sx, sy;
    if (kart[i].out) continue;
    if (!k64_plane_project(&v, kart[i].x, kart[i].y, 0, &sx, &sy, 0)) continue;
    b->spr[b->count++] = k64_kgfx_sprite((s16)(sx - 4), (s16)(sy - 1), 96, 96, 24, 24, 8, 0, rid[i] & 7);
  }
  if (!b->count) return;
  k64_2d_mode_tint(0xFFFFFFFF);
  k64_2d_sprites_begin(otex);
  batch_flush(b);
}

static const char *ordinal(int p) {
  static const char *const s[9] = { "", "1ST", "2ND", "3RD", "4TH", "5TH", "6TH", "7TH", "8TH" };
  return s[p < 1 ? 1 : p > 8 ? 8 : p];
}

static void draw_hud(int p) {
  const kart_t *k = &kart[p];
  float cx = (vr.x0 + vr.x1) * 0.5f, cy = vr.y0 + (vr.y1 - vr.y0) * 0.43f;
  float gs = nplayers == 1 ? 1.f : nplayers == 2 ? 0.6f : 0.42f;
  if (state == ST_COUNT) {
    int n = (int)st_t;
    float f = st_t - n;
    static const char *const num[3] = { "3", "2", "1" };
    float sc = f < 0.35f ? 9.f - 6.f * smooth(f / 0.35f) : 3.f - 1.5f * smooth((f - 0.65f) / 0.35f);
    float ang = f < 0.35f ? (1.f - smooth(f / 0.35f)) * 2.f * K64_PI : 0.f;
    glyph_text(num[n < 3 ? n : 2], cx, cy, sc * gs, ang, 0xF8E040FF, 0);
  }
  if (state == ST_RACE && st_t < 1.2f)
    glyph_text("GO!", cx, cy, (2.f + 4.f * smooth(st_t / 1.2f)) * gs, 0, 0x60F060FF, 3.f);
  if (pc[p].banner >= 0 && pc[p].banner < 2.5f) {
    float e = smooth(pc[p].banner / 0.5f), out = smooth((pc[p].banner - 2.f) / 0.5f);
    float x = cx + (1.f - e) * 260.f - out * 300.f;
    glyph_text("FINAL LAP", x, vr.y0 + (vr.y1 - vr.y0) * 0.25f, (1.6f + 0.4f * k64_sinf(pc[p].banner * 8.f)) * gs, 0,
               0xF04040FF, 2.f);
  }
  if (state == ST_FINISH && !battle)
    glyph_text("FINISH", cx, vr.y0 + (vr.y1 - vr.y0) * 0.3f, (1.5f + 1.5f * smooth(st_t / 0.6f)) * gs,
               0.15f * k64_sinf(st_t * 3.f), 0xF8F8F8FF, 4.f);
  if (nplayers == 1) draw_minimap((const s16[4]){ W - 92, 150, W - 12, 230 });
  int lap = k->lap < 1 ? 1 : k->lap > laps ? laps : k->lap;
  int ty = vr.y0 + 6;
  if (battle) {
    int left = (int)battle_left < 0 ? 0 : (int)battle_left;
    k64_text_printf(vr.x0 + 10, ty, 0xFFFFFFFF, "LEFT %d", alive);
    if (p == 0 || nplayers == 1) {
      if (nplayers == 1) k64_text_printf(W / 2 - 16, ty, 0xFFE060FF, "%d:%02d", left / 60, left % 60);
      else k64_text_printf(vr.x0 + 10, ty + 20, 0xFFE060FF, "%d:%02d", left / 60, left % 60);
    }
    k64_text_printf(vr.x1 - 52, ty, racer_rgba[rid[p]], "HITS %d", k->hits);
    if (k->out && state == ST_RACE) k64_text_printf((vr.x0 + vr.x1) / 2 - 36, vr.y1 - 30, 0xF08080FF, "KNOCKED OUT");
    if (state == ST_FINISH) {
      bool win = k->place == 1;
      k64_text_printf((vr.x0 + vr.x1) / 2 - (win ? 28 : 44), vr.y0 + (vr.y1 - vr.y0) / 3, win ? 0x60F060FF : 0xF8F8F8FF,
                      win ? "YOU WIN" : "BATTLE OVER");
    }
    // balloons left
    k64_kgfx_sprites_t *bb = batch_begin(0);
    u16 bs = nplayers > 2 ? 256 : 384;
    for (int b = 0; b < k->bal; b++)
      bb->spr[bb->count++] = k64_kgfx_sprite(vr.x0 + 8 + b * (nplayers > 2 ? 11 : 18), vr.y0 + (nplayers > 2 ? 40 : 34),
                                             bs, SL_BALLOON % 8 * 16, SL_BALLOON / 8 * 16, 16, 16, 0, 0);
    if (bb->count) {
      k64_2d_mode_blend(255);
      k64_2d_sprites_begin(&tex_items);
      batch_flush(bb);
    }
  } else {
    k64_text_printf(vr.x0 + 10, ty, 0xFFFFFFFF, "LAP %d/%d", lap, laps);
    if (p == 0) {
      int ms = (int)(race_t * 1000.f);
      if (nplayers == 1) k64_text_printf(W / 2 - 32, ty, 0xFFE060FF, "%d'%02d\"%02d", ms / 60000, ms / 1000 % 60, ms / 10 % 100);
      else k64_text_printf(vr.x0 + 10, ty + 20, 0xFFE060FF, "%d'%02d\"%02d", ms / 60000, ms / 1000 % 60, ms / 10 % 100);
    }
    k64_text_printf(vr.x1 - 44, ty, racer_rgba[rid[p]], "%s", ordinal(k->place));
  }
  // the item slot (top right, under the place): a frame and the icon of what the player holds
  {
    int sz = nplayers > 2 ? 16 : 32, x = vr.x1 - sz - 10, y = vr.y0 + 18;
    k64_rdp_set_other_modes(K64_OM_FILL);
    k64_rdp_set_fill_color(k64_fill_color(230, 230, 245));
    k64_rdp_fill_rect(x - 2, y - 2, x + sz + 2, y + sz + 2);
    k64_rdp_set_fill_color(k64_fill_color(20, 24, 48));
    k64_rdp_fill_rect(x, y, x + sz, y + sz);
    k64_rmode_forget();
    if (k->item) {
      k64_kgfx_sprites_t *ib = batch_begin(0);
      int sl = k->item - 1;
      ib->spr[ib->count++] = k64_kgfx_sprite(x, y, sz == 32 ? 512 : 256, sl % 8 * 16, sl / 8 * 16, 16, 16, 0, 0);
      k64_2d_mode_blend(255);
      k64_2d_sprites_begin(&tex_items);
      batch_flush(ib);
      if (nplayers <= 2) k64_text_printf(x - 4, y + sz + 4, 0xE0E8FFFF, "%s", item_name[k->item]);
    }
  }
  if (nplayers > 1) k64_text_printf(vr.x0 + 10, ty + 10, racer_rgba[rid[p]], "P%d %s", p + 1, racer_name[rid[p]]);
  k64_text_printf(vr.x0 + 10, vr.y1 - 16, 0xC0D0FFFF, "%3d KM/H", (int)(k->speed * 0.9f));
  if (!manual[p] && nplayers == 1) k64_text_printf(10, 20, 0x90B0FFFF, "DEMO - PRESS A");
}

static void render_view(int p, float dt) {
  k64_plane_cam_t cam;
  camera(&cam, p, dt);
  bclip[0] = (s16)vr.x0; bclip[1] = (s16)vr.y0; bclip[2] = (s16)vr.x1; bclip[3] = (s16)vr.y1;
  draw_backdrop(cam.yaw);
  s16 floor_clip[4] = { (s16)vr.x0, (s16)(vr.y0 + (view3d ? 0 : vr.hz)), (s16)vr.x1, (s16)vr.y1 };
  k64_plane_view_t v;
  k64_plane_view_floor(&v, &cam, floor_clip);
  if (view3d) {
    road3d(&v, &cam, &kart[view_kart(p)]);
  } else {
#ifndef NO_SWELL
    if (cc->veh == 2) v.swell = &sea_sw;
#endif
    k64_plane_draw(&plane, &v);
    k64_tex_tmem_forget();
  }
  draw_world(&v, &cam, p);
  draw_hud(p);
}

// ---- menu / standings ----
static float menu_t;

static void draw_panel(int x0, int y0, int x1, int y1) {
  k64_rdp_set_other_modes(K64_OM_FILL);
  k64_rdp_set_fill_color(k64_fill_color(220, 220, 240));
  k64_rdp_fill_rect(x0 - 2, y0 - 2, x1 + 2, y1 + 2);
  k64_rdp_set_fill_color(k64_fill_color(16, 20, 44));
  k64_rdp_fill_rect(x0, y0, x1, y1);
  k64_rmode_forget();
}

// Vehicle texture `tx` (category * 8 + racer), view 0..3 (flipped for 4..6), 32 px frames.
static void preview_vehicle(float cx, float cy, float scale, int tx, int view) {
  k64_kgfx_sprites_t *b = batch_begin(0);
  b->clip[0] = 0; b->clip[1] = 0; b->clip[2] = W; b->clip[3] = H;
  u16 sc = (u16)(scale * 256.f);
  b->spr[b->count++] = k64_kgfx_sprite((s16)(cx - 16.f * scale), (s16)(cy - 32.f * scale), sc,
                                       (u8)((view < 4 ? view : 6 - view) * 32), 0, 32, 32,
                                       view < 4 ? 0 : K64_SPR_FLIPX, 0);
  k64_2d_mode_blend(255);
  k64_2d_sprites_begin(&tex_veh[tx]);
  batch_flush(b);
}

// Portrait of racer r (32 x 32 frame, two per sheet) at (x, y), scale 8.8.
static void draw_portrait(int r, int x, int y, u32 scale) {
  k64_kgfx_sprites_t *b = batch_begin(0);
  b->clip[0] = 0; b->clip[1] = 0; b->clip[2] = W; b->clip[3] = H;
  b->spr[b->count++] = k64_kgfx_sprite(x, y, scale, (r & 1) * 32, 0, 32, 32, 0, 0);
  k64_2d_mode_blend(255);
  k64_2d_sprites_begin(&tex_port[r >> 1]);
  batch_flush(b);
}

static void start_select(void);

static void menu_update(void) {
  const k64_pad_t *p = &k64_pads[0];
  u16 pr = p->pressed;
  if (pr & K64_PAD_UP) m_row = (m_row + 6) % 7;
  if (pr & K64_PAD_DOWN) m_row = (m_row + 1) % 7;
  int d = ((pr & K64_PAD_RIGHT) ? 1 : 0) - ((pr & K64_PAD_LEFT) ? 1 : 0);
  if (d || (pr & K64_PAD_A && m_row < 6)) {
    if (!d) d = 1;
    switch (m_row) {
    case 0: m_mode = (m_mode + d + 3) % 3; break;
    case 1: m_players = (m_players - 1 + d + 4) % 4 + 1; break;
    case 2: m_course = (m_course + d + 4) % 4; break;
    case 3: m_veh = (m_veh + d + 4) % 4; break;
    case 4: m_view3d ^= 1; break;
    case 5: m_bots = (m_bots + d + 5) % 5; break;
    }
  }
  if ((pr & K64_PAD_START) || ((pr & K64_PAD_A) && m_row == 6)) {
    nplayers = m_players;
    layout = k64_split_for(nplayers);
    veh_sel = m_veh;
    battle = m_mode == 2;
    nbots = bots_tab[m_bots];
    nk = battle ? nplayers + nbots : 8;
    champ = m_mode == 1;
    champ_race = 0;
    for (int i = 0; i < NKMAX; i++) pts[i] = 0;
    sel_course = battle ? ARENA : champ ? 0 : m_course;
    view3d = m_view3d && sel_course == 1;
    start_select();
  }
}

// ---- racer select ----
static void start_select(void) {
  scene = SC_SELECT;
  st_t = 0;
  for (int p = 0; p < NPLAY; p++) {
    sel_cur[p] = (p * 2) & 7;
    sel_ok[p] = false;
    sel_touch[p] = p == 0;
  }
  load_course(sel_course);
}

static bool racer_taken(int r, int except) {
  for (int p = 0; p < nplayers; p++)
    if (p != except && sel_ok[p] && sel_cur[p] == r) return true;
  return false;
}

// Humans take their racers (the ones who did not choose get the next free one and the computer
// drives them), the computer fills the other karts.
static void select_finish(void) {
  bool used[NKMAX] = { 0 };
  for (int p = 0; p < nplayers; p++) {
    int r = sel_cur[p];
    if (!sel_ok[p]) while (used[r] || racer_taken(r, p)) r = (r + 1) & 7;
    used[r] = true;
    rid[p] = (u8)r;
    sel_cur[p] = r;
    manual[p] = sel_ok[p];
  }
  manual[0] = true;
  int r = 0;
  nk = battle ? nplayers + nbots : 8;
  for (int i = nplayers; i < nk; i++) {
    while (r < 8 && used[r]) r++;
    if (r < 8) used[r] = true;
    rid[i] = (u8)(r < 8 ? r : i & 7);
  }
  start_race(sel_course);
}

static void select_update(void) {
  for (int p = 0; p < nplayers; p++) {
    u16 pr = k64_pads[p].pressed;
    if (pr & (K64_PAD_A | K64_PAD_B | K64_PAD_LEFT | K64_PAD_RIGHT | K64_PAD_UP | K64_PAD_DOWN)) sel_touch[p] = true;
    if (sel_ok[p]) {
      if (pr & K64_PAD_B) sel_ok[p] = false;
      continue;
    }
    int c = sel_cur[p];
    if (pr & K64_PAD_LEFT) c = (c & 4) | ((c + 3) & 3);
    if (pr & K64_PAD_RIGHT) c = (c & 4) | ((c + 1) & 3);
    if (pr & (K64_PAD_UP | K64_PAD_DOWN)) c ^= 4;
    sel_cur[p] = c;
    if ((pr & K64_PAD_A) && !racer_taken(c, p)) sel_ok[p] = true;
    else if ((pr & K64_PAD_B) && p == 0) { scene = SC_MENU; menu_t = 0; return; }
  }
  bool all = true;
  for (int p = 0; p < nplayers; p++) all = all && (sel_ok[p] || (p > 0 && !sel_touch[p] && sel_ok[0]));
  if (all || (k64_pads[0].pressed & K64_PAD_START)) select_finish();
}

#define SEL_X0 54
#define SEL_Y0 32
#define SEL_DX 58
#define SEL_DY 62

static void draw_select(void) {
  k64_rdp_set_other_modes(K64_OM_FILL);
  k64_rdp_set_fill_color(k64_fill_color(20, 30, 60));
  k64_rdp_fill_rect(0, 0, W, H);
  k64_rmode_forget();
  draw_panel(24, 12, W - 24, H - 12);
  bclip[0] = 0; bclip[1] = 0; bclip[2] = W; bclip[3] = H;
  k64_text_printf(W / 2 - 68, 17, 0xF8E040FF, "CHOOSE YOUR RACER");
  static const u8 pcol[4][3] = { { 240, 80, 60 }, { 70, 130, 255 }, { 80, 220, 90 }, { 250, 220, 60 } };
  for (int r = 0; r < 8; r++) {
    int x = SEL_X0 + (r & 3) * SEL_DX, y = SEL_Y0 + (r >> 2) * SEL_DY;
    k64_rdp_set_other_modes(K64_OM_FILL);
    k64_rdp_set_fill_color(k64_fill_color(40, 48, 86));
    k64_rdp_fill_rect(x - 1, y - 1, x + 47, y + 47);
    for (int p = nplayers - 1; p >= 0; p--)
      if (sel_cur[p] == r && (sel_ok[p] || ((int)(menu_t * 6.f) & 1) || p > 0)) {
        int o = p * 2;
        k64_rdp_set_fill_color(k64_fill_color(pcol[p][0], pcol[p][1], pcol[p][2]));
        k64_rdp_fill_rect(x - 3 - o, y - 3 - o, x + 49 + o, y + 49 + o);
        k64_rdp_set_fill_color(k64_fill_color(40, 48, 86));
        k64_rdp_fill_rect(x - 1 - o, y - 1 - o, x + 47 + o, y + 47 + o);
      }
    k64_rmode_forget();
  }
  for (int r = 0; r < 8; r++) {
    int x = SEL_X0 + (r & 3) * SEL_DX, y = SEL_Y0 + (r >> 2) * SEL_DY;
    draw_portrait(r, x, y, 352);
    int n = 0;
    while (racer_name[r][n]) n++;
    k64_text_printf(x + (48 - 8 * n) / 2, y + 50, racer_taken(r, -1) ? 0x808890FF : 0xE0E8FFFF, "%s", racer_name[r]);
  }
  for (int p = 0; p < nplayers; p++)
    k64_text_printf(200, 166 + p * 11, (u32)(pcol[p][0] << 24 | pcol[p][1] << 16 | pcol[p][2] << 8 | 255), "P%d %-6s %s",
                    p + 1, racer_name[sel_cur[p]], sel_ok[p] ? "OK" : sel_touch[p] ? "..." : "CPU");
  // the first player's racer on a vehicle of the course
  int r = sel_cur[0], cat = veh_sel ? vsel_cat[veh_sel] : courses[sel_course].veh;
  preview_vehicle(70.f, 214.f, 1.5f, cat * 8 + r, ((int)(menu_t * 3.f)) % 7);
  k64_text_printf(104, 166, racer_rgba[r], "%s  %s", racer_name[r], racer_kind[r]);
  k64_text_printf(104, 177, 0x90B0FFFF, "%s", veh_model_name[cat][r]);
  k64_text_printf(104, 188, 0x8090B0FF, "SPEED %+d", racer_stat[r].top);
  k64_text_printf(104, 199, 0x8090B0FF, "ACCEL %d TURN %d", (int)(racer_stat[r].acc * 10.f), (int)(racer_stat[r].turn * 10.f));
  k64_text_printf(104, 214, 0x707A98FF, "A PICK  B BACK  START GO");
}

static void draw_menu(void) {
  const k64_surface_t *fb = NULL;
  (void)fb;
  if (cur_course != m_course) load_course(m_course);
  k64_rdp_set_other_modes(K64_OM_FILL);
  k64_rdp_set_fill_color(k64_fill_color(20, 30, 60));
  k64_rdp_fill_rect(0, 0, W, H);
  k64_rmode_forget();
  static const s16 full[4] = { 0, 0, W, H };
  k64_plane_view_t v;
  k64_plane_view_affine(&v, 512.f + 300.f * k64_sinf(menu_t * 0.2f), 512.f + 300.f * k64_sinf(menu_t * 0.13f + 1.f),
                        menu_t * 0.15f, 0.9f, 0.9f, W * 0.5f, H * 0.5f, full);
  v.detail = 1.5f;
  k64_plane_draw(&plane, &v);
  k64_tex_tmem_forget();
  draw_panel(34, 26, W - 34, H - 26);
  bclip[0] = 0; bclip[1] = 0; bclip[2] = W; bclip[3] = H;
  glyph_text("START", W / 2, 46, 1.3f, 0, 0xF8E040FF, 2.f);
  static const char *const rows[7] = { "MODE", "PLAYERS", "TRACK", "VEHICLE", "VIEW", "BOTS", "START" };
  static const char *const pl[4] = { "1", "2", "3", "4" };
  static const char *const bn[5] = { "8", "16", "24", "32", "40" };
  static const char *const mn[3] = { "SINGLE RACE", "CHAMPIONSHIP", "BATTLE" };
  const char *val[7] = { mn[m_mode], pl[m_players - 1],
                         m_mode == 2 ? "ARENA" : m_mode ? "ALL FOUR" : courses[m_course].name, vsel_name[m_veh],
                         (m_course == 1 && !m_mode) ? (m_view3d ? "PSEUDO 3D" : "FLAT") : "-",
                         m_mode == 2 ? bn[m_bots] : "-", "GO" };
  for (int i = 0; i < 7; i++) {
    u32 col = i == m_row ? 0xFFE060FF : 0xB0B8D8FF;
    k64_text_printf(52, 70 + i * 12, col, "%s%s", i == m_row ? "> " : "  ", rows[i]);
    k64_text_printf(130, 70 + i * 12, col, "%s", val[i]);
  }
  int cv = m_mode == 1 ? courses[(int)(menu_t / 2.f) % 4].veh : courses[m_course].veh;
  if (m_veh) cv = vsel_cat[m_veh];
  int pr = ((int)(menu_t * 0.7f)) & 7;   // the models of the category, one after the other
  k64_text_printf(52, 164, 0x90B0FFFF, "%s: %s", veh_name[cv], veh_model_name[cv][pr]);
  preview_vehicle(236.f, 168.f, 2.5f, cv * 8 + pr, ((int)(menu_t * 3.f)) % 7);
  k64_text_printf(52, 188, 0x8090B0FF, "UP DOWN LEFT RIGHT  A START");
}

static void draw_stand(void) {
  k64_rdp_set_other_modes(K64_OM_FILL);
  k64_rdp_set_fill_color(k64_fill_color(20, 30, 60));
  k64_rdp_fill_rect(0, 0, W, H);
  k64_rmode_forget();
  draw_panel(40, 20, W - 40, H - 20);
  bool final = champ && champ_race >= 3;
  k64_text_printf(60, 30, 0xF8E040FF, "%s", final ? "CHAMPIONSHIP FINAL" : champ ? "RACE RESULT" : "RESULT");
  k64_text_printf(60, 42, 0x90B0FFFF, "%s", battle ? "BATTLE ARENA" : cc->name);
  int order[NKMAX];
  for (int i = 0; i < nk; i++) order[i] = i;
  if (final) {   // by points
    for (int i = 1; i < nk; i++) {
      int t = order[i], j = i - 1;
      while (j >= 0 && pts[order[j]] < pts[t]) { order[j + 1] = order[j]; j--; }
      order[j + 1] = t;
    }
  } else {
    for (int i = 0; i < nk; i++) order[kart[i].place - 1] = i;
  }
  int nrow = battle && nk > 8 ? 8 : nk;
  for (int r = 0; r < nrow; r++) {
    int i = order[r];
    k64_rdp_set_other_modes(K64_OM_FILL);
    u32 rc = racer_rgba[rid[i]];
    k64_rdp_set_fill_color(k64_fill_color(rc >> 24, (rc >> 16) & 255, (rc >> 8) & 255));
    k64_rdp_fill_rect(62, 60 + r * 16, 74, 70 + r * 16);
    k64_rmode_forget();
    u32 col = i < nplayers ? 0xFFE060FF : 0xD0D8F0FF;
    k64_text_printf(80, 60 + r * 16, col, "%s %-6s", ordinal(r + 1), racer_name[rid[i]]);
    if (i < nplayers) k64_text_printf(150, 60 + r * 16, col, "P%d", i + 1);
    if (champ) k64_text_printf(196, 60 + r * 16, col, "%3d PTS", pts[i]);
    else if (battle) k64_text_printf(196, 60 + r * 16, col, "%d HITS", kart[i].hits);
    else k64_text_printf(196, 60 + r * 16, col, "%s", kart[i].done ? "FINISHED" : "");
  }
  if (battle && nk > 8)
    for (int p = 0; p < nplayers; p++)
      if (kart[p].place > 8) k64_text_printf(80, 190 - 0, 0xFFE060FF, "P%d: %d%s PLACE", p + 1, kart[p].place, "TH");
  k64_text_printf(60, 196, 0x90B0FFFF, final ? "A: MENU" : champ ? "A: NEXT RACE" : "A: MENU");
}

static void stand_update(void) {
  u16 pr = k64_pads[0].pressed;
  bool go = (pr & (K64_PAD_A | K64_PAD_START)) != 0;
#ifdef KART_TEST
  go = go || st_t > 3.f;
#endif
  if (!go) return;
  if (champ && champ_race < 3) {
    champ_race++;
    view3d = m_view3d && champ_race == 1;
    start_race(champ_race);
  } else {
    scene = SC_MENU;
    menu_t = 0;
  }
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  audio_init();
  static u8 *const veh_blob[24] = { t_veh0, t_veh1, t_veh2, t_veh3, t_veh4, t_veh5, t_veh6, t_veh7, t_veh8,
                                    t_veh9, t_veh10, t_veh11, t_veh12, t_veh13, t_veh14, t_veh15, t_veh16,
                                    t_veh17, t_veh18, t_veh19, t_veh20, t_veh21, t_veh22, t_veh23 };
  for (int i = 0; i < 24; i++) k64_tex_from_blob(&tex_veh[i], veh_blob[i]);
  k64_tex_from_blob(&tex_port[0], t_port0);
  k64_tex_from_blob(&tex_port[1], t_port1);
  k64_tex_from_blob(&tex_port[2], t_port2);
  k64_tex_from_blob(&tex_port[3], t_port3);
  k64_tex_from_blob(&tex_objs[0], t_objs);
  k64_tex_from_blob(&tex_objs[1], t_objs2);
  k64_tex_from_blob(&tex_objs[2], t_objs3);
  k64_tex_from_blob(&tex_glyph, t_glyph);
  k64_tex_from_blob(&tex_mount, t_mount);
  k64_tex_from_blob(&tex_hills, t_hills);
  k64_tex_from_blob(&tex_clouds, t_clouds);
  k64_tex_from_blob(&tex_coast, t_coast);
  k64_tex_from_blob(&tex_road, t_road);
  k64_tex_from_blob(&tex_items, t_items);
  if (!k64_raster_src_tex(&s_clouds, &tex_clouds) || !k64_raster_src_tex(&s_coast, &tex_coast) ||
      !k64_raster_src_tex(&s_road, &tex_road))
    k64_panic("80: raster textures");
  build_road_pal();
  s_road.tlut[0] = road_pal[0];
  s_road.tlut[1] = road_pal[1];
  k64_raster_init(&rs, recs, 512, rlist, 16384, 0, 0, W, H);
  vr = (vrect_t){ 0, 0, W, H, 78 };
  load_course(0);
#ifdef KART_TEST
  {
    int t = KART_TEST;
    nplayers = ((t >> 8) & 7) ? (int)((t >> 8) & 7) : ((t >> 2) & 1) + 1;
    layout = k64_split_for(nplayers);
    champ = (t >> 3) & 1;
    m_view3d = (t >> 4) & 1;
    veh_sel = (t >> 6) & 3;   // 0 AUTO, 1 CAR, 2 BOAT, 3 AIR
    laps = 1;
    int c = t & 3;
    if (t & 0x8000) {   // battle: bits 16-18 = bots index
      battle = true;
      nbots = bots_tab[((t >> 16) & 7) % 5];
      c = ARENA;
    }
    view3d = m_view3d && c == 1;
    m_course = battle ? 0 : c;
    sel_course = c;
    nk = battle ? nplayers + nbots : 8;
    // racer of player 1: bits 11-13; the others follow it; the computer takes the rest
    int r0 = (t >> 11) & 7;
    for (int p = 0; p < nplayers; p++) { sel_cur[p] = (r0 + p) & 7; sel_ok[p] = true; sel_touch[p] = true; }
    if (t & 32) { scene = SC_MENU; }
    else if (t & 0x4000) start_select();
    else {
      select_finish();
      for (int p = 0; p < NPLAY; p++) manual[p] = false;   // autopilot for every player
    }
  }
#else
  scene = SC_MENU;
#endif

  u32 last = k64_count();
  for (frame = 0;; frame++) {
    k64_pad_poll_start();
    u32 now = k64_count();
    u32 frame_us = K64_US(now - last);
    float dt = clampf((float)frame_us * 1e-6f, 1.f / 60.f, 1.f / 20.f);
    last = now;
    menu_t += dt;
    if (scene == SC_MENU) menu_update();
    else if (scene == SC_SELECT) select_update();
    else if (scene == SC_STAND) stand_update();
    update(dt);
    audio_control();

    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, NULL);
    u32 t0 = k64_count();
    k64_raster_begin(&rs);
    if (scene == SC_MENU) {
      draw_menu();
    } else if (scene == SC_SELECT) {
      draw_select();
    } else if (scene == SC_STAND) {
      draw_stand();
    } else {
      for (int p = 0; p < nplayers; p++) {
        k64_split_rect_t *r = &view_rect[p];
        k64_split_rect(layout, p, W, H, r);
        vr = (vrect_t){ r->x0, r->y0, r->x1, r->y1, 78 * (r->y1 - r->y0) / H };
        render_view(p, dt);
      }
      if (nplayers > 1) {
        has_panel = k64_split_rect(layout, nplayers, W, H, &panel_rect);
        if (has_panel) {   // the free quarter of a 3 player screen: the map
          k64_rdp_set_other_modes(K64_OM_FILL);
          k64_rdp_set_fill_color(k64_fill_color(8, 10, 24));
          k64_rdp_fill_rect(panel_rect.x0, panel_rect.y0, panel_rect.x1, panel_rect.y1);
          k64_rmode_forget();
          draw_minimap((const s16[4]){ (s16)(panel_rect.x0 + 20), (s16)(panel_rect.y0 + 12), (s16)(panel_rect.x1 - 20),
                                       (s16)(panel_rect.y1 - 12) });
        }
        k64_split_borders(layout, W, H, 0x000000FF);
      }
    }
    u32 cpu_us = K64_US(k64_count() - t0);
    if ((frame & 127) == 100)
      k64_printf("[80] scene %d course %d players %d frame %u us, cpu %u us%s\n", scene, cur_course, nplayers,
                 (unsigned)frame_us, (unsigned)cpu_us, rs.over ? " RASTER-LIST-OVER" : "");
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    audio_mix();
    k64_display_show(fb);

    u16 pr = k64_pads[0].pressed;
    if (scene == SC_RACE) {
      if (pr & (K64_PAD_A | K64_PAD_B)) manual[0] = true;
      for (int p = 1; p < nplayers; p++)
        if (k64_pads[p].pressed & (K64_PAD_A | K64_PAD_B)) manual[p] = true;
      if ((pr & K64_PAD_START) && (state == ST_RACE || state == ST_FINISH) && st_t > 1.f) { scene = SC_MENU; menu_t = 0; }
    }
  }
}
