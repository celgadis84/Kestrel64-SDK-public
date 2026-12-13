// Demo 87 — PURGE: an own first-person shooter on the BSP engine (k64/bsp.h), played on
// Freedoom's maps with Freedoom's sprites (BSD), all baked offline by `k64bake.py bsp --actors`.
//
// Rules: purge each level of hostiles and reach the exit. Kills chained within three seconds
// multiply their score (combo); the intermission adds a purge bonus (share of hostiles down) and a
// time bonus. Pistol, shotgun and chaingun (picked up), barrels explode.
//
// The world, the things and the actors (monsters, missiles, puffs, pickups) are kgfx sublists
// and quads transformed by the RSP; the weapon is a screen overlay of the same sprites
// (k64_bsp_overlay). Game logic runs at 35 tics a second.
//
// Stick: walk / turn. C left / right: strafe. C up / down: walk. Z: fire. A: use (doors,
// switches, exits). B: next weapon. R: run. Nobody at the pad: a bot plays.
#include <k64/k64.h>
#include <k64/font.h>
#include <k64/ui.h>
#include <k64/bsp.h>
#include <k64/audio.h>
#include <k64/music.h>
#include "music_ids.h"
#include "actors.h"
#include "sounds.h"

#define MAP_SYMS(n) extern u8 map##n[], map##n##_end[];
MAP_SYMS(01) MAP_SYMS(02) MAP_SYMS(03) MAP_SYMS(04) MAP_SYMS(05) MAP_SYMS(06)
MAP_SYMS(07) MAP_SYMS(08) MAP_SYMS(09) MAP_SYMS(10) MAP_SYMS(11) MAP_SYMS(12)
extern u8 lato12[], lato20[], sounds[], sounds_end[];
#define MAP_ROM(n) { map##n, map##n##_end },
// MAP10 on are baked with a near world budget (k64bsp --near-budget): its one heap block
static u8 *const map_rom[][2] = { MAP_ROM(01) MAP_ROM(02) MAP_ROM(03) MAP_ROM(04) MAP_ROM(05) MAP_ROM(06)
                                  MAP_ROM(07) MAP_ROM(08) MAP_ROM(09) MAP_ROM(10) MAP_ROM(11) MAP_ROM(12) };
#define NMAPS K64_ARRAY_LEN(map_rom)
#ifndef K64_PURGE_MAP
#define K64_PURGE_MAP 0   // first level (tests: -DK64_PURGE_MAP=<index>)
#endif
#ifndef K64_PURGE_LOD
#define K64_PURGE_LOD 400.f   // far version distance (tests: -DK64_PURGE_LOD=<units>)
#endif

#define EYE 41.f
#define FOVY 1.2f
#define MAXENT 768
#define MAXDRAW 320
#define TICS_HZ 35u

static u64 list_buf[32768] K64_ALIGN(16);
static u64 list_buf2[8192] K64_ALIGN(16);
static k64_k2d_blit_t sky_recs[256] K64_ALIGN(16);
static u64 sky_list[4096] K64_ALIGN(16);
static k64_raster_t rs;
static k64_viewport_t vp;
static k64_bsp_t bsp;
static void *zbuf;
static k64_font_t font, big;

// ---- random

static u32 seed = 12345;
static u32 rnd(void) { seed = seed * 1664525u + 1013904223u; return seed >> 16; }   // 0..65535
static float frnd(void) { return (float)rnd() * (1.f / 65536.f); }

static float wrap_angle(float a) {
  while (a > K64_PI) a -= 2.f * K64_PI;
  while (a < -K64_PI) a += 2.f * K64_PI;
  return a;
}

// ---- tables

enum { C_NONE, C_MON, C_BARREL, C_ITEM, C_BALL, C_FX };
enum { S_IDLE, S_CHASE, S_ATTACK, S_PAIN, S_DIE, S_DEAD };
enum { A_BULLET, A_SHOTGUN, A_CHAIN, A_IMP, A_BITE };

// Monster: kind, health, speed (units / tic), radius, pain chance (/256), attack, frames
// (attack first / count / the one that strikes, pain, death first / count), score.
typedef struct {
  u16 kind;
  s16 hp;
  float speed, radius;
  u8 painchance, attack, atk0, natk, fire, pain, death0, ndeath;
  u16 score;
  u8 ssight, spain, sdeath;
} mon_info_t;
static const mon_info_t mons[] = {
  { K64_ACT_ZOMBIE, 20, 2.f, 20.f, 200, A_BULLET, 4, 2, 5, 6, 7, 5, 100, K64_SND_ZSIGHT, K64_SND_ZPAIN, K64_SND_ZDEATH },
  { K64_ACT_SHOTGUY, 30, 2.f, 20.f, 170, A_SHOTGUN, 4, 2, 5, 6, 7, 5, 200, K64_SND_ZSIGHT, K64_SND_ZPAIN, K64_SND_ZDEATH },
  { K64_ACT_CHAINGUY, 70, 2.f, 20.f, 170, A_CHAIN, 4, 2, 0xFF, 6, 7, 7, 400, K64_SND_ZSIGHT, K64_SND_ZPAIN, K64_SND_ZDEATH },
  { K64_ACT_IMP, 60, 2.4f, 20.f, 200, A_IMP, 4, 3, 6, 7, 8, 5, 300, K64_SND_ISIGHT, K64_SND_MPAIN, K64_SND_IDEATH },
  { K64_ACT_DEMON, 150, 3.6f, 30.f, 180, A_BITE, 4, 3, 6, 7, 8, 6, 500, K64_SND_DSIGHT, K64_SND_MPAIN, K64_SND_DDEATH },
};
static int mon_of_type(u16 t) {
  switch (t) {
    case 3004: return 0;
    case 9: return 1;
    case 65: return 2;
    case 3001: return 3;
    case 3002: case 58: return 4;
  }
  return -1;
}

enum { E_BULLETS, E_SHELLS, E_HEALTH, E_HEALTH200, E_ARMOR, E_ARMOR_BONUS, E_SOUL, E_SHOTGUN, E_CHAINGUN,
       E_BACKPACK, E_SCORE, E_KEY };
typedef struct { u16 type, kind; u8 frames, effect; s16 amount; const char *name; } item_info_t;
static const item_info_t items[] = {
  { 2007, K64_ACT_CLIP, 1, E_BULLETS, 10, "clip" },
  { 2048, K64_ACT_AMMO, 1, E_BULLETS, 50, "box of bullets" },
  { 2008, K64_ACT_SHELLS, 1, E_SHELLS, 4, "shells" },
  { 2049, K64_ACT_SBOX, 1, E_SHELLS, 20, "box of shells" },
  { 2011, K64_ACT_STIM, 1, E_HEALTH, 10, "stimpack" },
  { 2012, K64_ACT_MEDI, 1, E_HEALTH, 25, "medikit" },
  { 2014, K64_ACT_BON1, 4, E_HEALTH200, 1, "health shard" },
  { 2015, K64_ACT_BON2, 4, E_ARMOR_BONUS, 1, "armor shard" },
  { 2018, K64_ACT_ARM1, 2, E_ARMOR, 100, "armor" },
  { 2019, K64_ACT_ARM2, 2, E_ARMOR, 200, "heavy armor" },
  { 2013, K64_ACT_SOUL, 4, E_SOUL, 100, "OVERCHARGE!" },
  { 2001, K64_ACT_SHOT, 1, E_SHOTGUN, 8, "SHOTGUN" },
  { 82, K64_ACT_SGN2, 1, E_SHOTGUN, 8, "SHOTGUN" },
  { 2002, K64_ACT_MGUN, 1, E_CHAINGUN, 20, "CHAINGUN" },
  { 8, K64_ACT_BPAK, 1, E_BACKPACK, 0, "backpack" },
  { 2005, K64_ACT_CSAW, 1, E_SCORE, 1000, "salvage +1000" },
  { 5, K64_ACT_BKEY, 2, E_KEY, K64_BSP_KEY_BLUE, "blue keycard" },
  { 6, K64_ACT_YKEY, 2, E_KEY, K64_BSP_KEY_YELLOW, "yellow keycard" },
  { 13, K64_ACT_RKEY, 2, E_KEY, K64_BSP_KEY_RED, "red keycard" },
  { 40, K64_ACT_BSKU, 2, E_KEY, K64_BSP_KEY_BLUE, "blue skull key" },
  { 39, K64_ACT_YSKU, 2, E_KEY, K64_BSP_KEY_YELLOW, "yellow skull key" },
  { 38, K64_ACT_RSKU, 2, E_KEY, K64_BSP_KEY_RED, "red skull key" },
};

// Weapons: a sequence of (frame, tics, fires); step 0 is the ready frame.
typedef struct { u8 frame, tics, fire; } wstep_t;
static const wstep_t seq_pistol[] = { { 0, 1, 0 }, { 0, 4, 0 }, { 1, 6, 1 }, { 2, 4, 0 }, { 1, 5, 0 } };
static const wstep_t seq_shotgun[] = { { 0, 1, 0 }, { 0, 3, 0 }, { 0, 7, 1 }, { 1, 5, 0 }, { 2, 5, 0 }, { 3, 4, 0 },
                                       { 2, 5, 0 }, { 1, 5, 0 }, { 0, 3, 0 }, { 0, 7, 0 } };
static const wstep_t seq_chain[] = { { 0, 1, 0 }, { 0, 4, 1 }, { 1, 4, 1 } };
typedef struct {
  u16 kind, flash;
  const wstep_t *seq;
  u8 nseq, ammo, pellets, nflash;
  float spread;
  const char *name;
} weapon_t;
static const weapon_t weapons[] = {
  { K64_ACT_PISTOL, K64_ACT_PISTOLF, seq_pistol, K64_ARRAY_LEN(seq_pistol), 0, 1, 1, 0.04f, "pistol" },
  { K64_ACT_SHOTGUN, K64_ACT_SHOTGUNF, seq_shotgun, K64_ARRAY_LEN(seq_shotgun), 1, 7, 2, 0.2f, "shotgun" },
  { K64_ACT_CHAINGUN, K64_ACT_CHAINGF, seq_chain, K64_ARRAY_LEN(seq_chain), 0, 1, 2, 0.06f, "chaingun" },
};

// ---- the world's state

typedef struct {
  u8 cls, type, state, frame;   // type: monster / item index, or the effect's frame count
  s16 hp;
  u16 timer, cool, dirt;        // dirt: tics left on the chosen walking direction
  float x, y, z, vx, vy, vz, dir;
  u16 angle, kind;
  u8 bright, ftics;
} ent_t;
static ent_t ents[MAXENT];
static u32 nents;
static k64_bsp_actor_t draw_list[MAXDRAW];

static struct {
  float x, y, z, vz, ang, bob;
  s16 health, armor;
  u16 ammo[2];
  u8 weapon, has;               // has: bit per weapon
  u8 wstep, wtics, flash, flashf;
  u8 dmg, bonus;
  u16 dead_t;
  u8 pain_t;
} pl;
static const k64_bsp_body_t player_body = { 16.f, 56.f, 24.f };

static u32 tic, map_no, score, level_score, combo, combo_t, kills, total_kills, got_items, total_items;
static u32 level_tics;
static const char *msg;
static u32 msg_t;
static char msg_buf[48];
enum { G_PLAY, G_DEAD, G_INTER };
static u32 gstate, gstate_t, bonus_purge, bonus_time;

static void say(const char *s) {
  msg = s;
  msg_t = 70;
}

// ---- sound: Freedoom's sounds baked as s16 (k64wadsnd.py), mixed by the RSP in the frame's list

#define RATE 22050
#define FRAMES 1104                      // ~50 ms a buffer, multiple of 4
#define MAXREC (K64_MIXER_VOICES * ((FRAMES + 127) / 128) * 2 + (FRAMES + 127) / 128 + 1)
typedef struct { u32 off, len, rate, pad; } snd_ent_t;
static u8 *snd_blob;
static const snd_ent_t *snd_tab;
static k64_mixer_t mixer;
static k64_mixrec_t recs[MAXREC] K64_ALIGN(16);
static u32 snd_next;
static s16 *cur_abuf;                    // the AI buffer this frame's list fills (or none)
enum { V_WEAPON, V_PLAYER, V_WORLD, V_MUS = 7 };  // world sounds take V_WORLD..V_MUS-1 in turn, the music the rest

static void snd_voice(u32 v, u32 id, float vl, float vr) {
  const snd_ent_t *s = &snd_tab[id];
  s16 l = (s16)(vl < 0.f ? 0.f : vl > 1.f ? 16000.f : vl * 16000.f);
  s16 r = (s16)(vr < 0.f ? 0.f : vr > 1.f ? 16000.f : vr * 16000.f);
  k64_voice_play(&mixer.v[v], (const s16 *)(snd_blob + s->off), s->len, K64_NO_LOOP, k64_mixer_step(s->rate, k64_audio_rate()), l, r);
}
static void snd_local(u32 v, u32 id) { snd_voice(v, id, 0.8f, 0.8f); }

// Doom's falloff (full up to 160 units, silent past 1200) and a pan from the listener's right.
static void snd_at(u32 id, float x, float y) {
  float dx = x - pl.x, dy = y - pl.y, d = k64_sqrtf(dx * dx + dy * dy);
  if (d > 1200.f) return;
  float k = d < 160.f ? 1.f : (1200.f - d) / 1040.f;
  float pan = d > 1.f ? (dx * k64_sinf(pl.ang) - dy * k64_cosf(pl.ang)) / d : 0.f;
  snd_voice(V_WORLD + snd_next, id, k * 0.8f * (1.f - 0.6f * pan), k * 0.8f * (1.f + 0.6f * pan));
  snd_next = (snd_next + 1) % (V_MUS - V_WORLD);
}

// ---- music (make_music.py): original songs, sequenced on the CPU (a few events per frame) and
// mixed on the RSP in the same list as the effects, on the voices from V_MUS up. Instruments
// and drums are looped tones / one-shots in ROM (music_rom), read with the sounds.
extern const u8 music_rom[], music_rom_end[], mus_a[], mus_b[], mus_c[], mus_d[], mus_inter[];
typedef struct { u32 off, len, loop, rate; } mus_ent_t;
static k64_music_t mus;
static k64_bank_t mbank;
static k64_instrument_t m_inst[4], m_drum[5];
static int mus_cur = -1;
static u32 mus_us, mus_n, mus_f;
static u8 mus_vol;

static void music_init(u8 *blob) {
  k64_pi_read(blob, (u32)(uintptr_t)music_rom, (u32)(music_rom_end - music_rom));
  k64_dcache_writeback(blob, (u32)(music_rom_end - music_rom));
  if (blob[0] != 'K' || blob[1] != '8' || blob[2] != '7' || blob[3] != 'M') k64_panic("87: bad music blob");
  const mus_ent_t *t = (const mus_ent_t *)(blob + 8);
  // programs: 0 bass, 1 stab, 2 lead, 3 pad
  static const u8 root[4] = { 45, 69, 69, 57 }, sus[4] = { 100, 25, 100, 127 }, vol[4] = { 100, 80, 70, 60 };
  static const u16 att[4] = { 3, 2, 8, 180 }, dec[4] = { 200, 150, 300, 0 }, rel[4] = { 40, 40, 90, 320 };
  for (int i = 0; i < 4; i++) {
    const mus_ent_t *e = &t[M_TONE_BASS + i];
    m_inst[i] = (k64_instrument_t){ .pcm = (const s16 *)(blob + e->off), .len = e->len, .loop_start = e->loop,
                                    .rate = e->rate, .root = root[i], .volume = vol[i], .attack = att[i],
                                    .decay = dec[i], .release = rel[i], .sustain = sus[i] };
    mbank.program[i] = &m_inst[i];
  }
  static const u8 dvol[5] = { 127, 100, 60, 70, 90 }, dkey[5] = { 36, 38, 42, 49, 45 };
  static const s8 dpan[5] = { 0, 6, -16, 14, -8 };
  for (int i = 0; i < 5; i++) {
    const mus_ent_t *e = &t[M_DRUM_KICK + i];
    m_drum[i] = (k64_instrument_t){ .pcm = (const s16 *)(blob + e->off), .len = e->len, .loop_start = K64_NO_LOOP,
                                    .rate = e->rate, .root = 60, .volume = dvol[i], .pan = dpan[i], .sustain = 127,
                                    .release = 30 };
    mbank.drum[dkey[i]] = &m_drum[i];
  }
  k64_music_init(&mus, &mixer, V_MUS, K64_MIXER_VOICES - V_MUS, NULL, &mbank, k64_audio_rate());
}

static ent_t *spawn(u8 cls, u16 kind, float x, float y, float z) {
  ent_t *e = 0;
  for (u32 i = 0; i < nents; i++)
    if (ents[i].cls == C_NONE) { e = &ents[i]; break; }
  if (!e) {
    if (nents >= MAXENT) return 0;
    e = &ents[nents++];
  }
  *e = (ent_t){ .cls = cls, .kind = kind, .x = x, .y = y, .z = z };
  return e;
}

static void spawn_fx(u16 kind, u8 frames, u8 ftics, float x, float y, float z, float vz) {
  ent_t *e = spawn(C_FX, kind, x, y, z);
  if (!e) return;
  e->type = frames;
  e->ftics = ftics;
  e->timer = ftics;
  e->vz = vz;
  e->bright = kind == K64_ACT_PUFF;
}

static float floor_at(float x, float y) { return (float)k64_bsp_sector_at(&bsp, x, y)->floor; }

// ---- damage

static void hurt_player(int dmg) {
  if (pl.health <= 0) return;
  int saved = dmg / 3;
  if (saved > pl.armor) saved = pl.armor;
  pl.armor -= saved;
  pl.health -= dmg - saved;
  if (pl.health > 0 && !pl.pain_t) { snd_local(V_PLAYER, K64_SND_PPAIN); pl.pain_t = 12; }
  u32 d = pl.dmg + dmg * 3;
  pl.dmg = d > 120 ? 120 : (u8)d;
  if (pl.health <= 0) {
    pl.health = 0;
    gstate = G_DEAD;
    gstate_t = 0;
    snd_local(V_PLAYER, K64_SND_PDEATH);
  }
}

static void kill_score(const mon_info_t *m) {
  combo = combo_t ? combo + 1 : 1;
  combo_t = 3 * TICS_HZ;
  level_score += m->score * combo;
  kills++;
  if (combo >= 2) {
    k64_snprintf(msg_buf, sizeof msg_buf, "COMBO x%u", combo);
    say(msg_buf);
  }
}

static void damage(ent_t *e, int dmg) {
  if (e->cls == C_BARREL) {
    if (e->state != S_IDLE) return;
    e->hp -= dmg;
    if (e->hp <= 0) {
      e->state = S_DIE;
      e->kind = K64_ACT_BEXP;
      e->frame = 0;
      e->timer = 5;
      e->bright = 1;
    }
    return;
  }
  if (e->cls != C_MON || e->state >= S_DIE) return;
  const mon_info_t *m = &mons[e->type];
  e->hp -= dmg;
  if (e->hp <= 0) {
    e->state = S_DIE;
    e->frame = m->death0;
    e->timer = 5;
    kill_score(m);
    snd_at(m->sdeath, e->x, e->y);
    return;
  }
  if ((rnd() & 255) < m->painchance) {
    e->state = S_PAIN;
    snd_at(m->spain, e->x, e->y);
    e->frame = m->pain;
    e->timer = 6;
  } else if (e->state == S_IDLE) {
    e->state = S_CHASE;
  }
}

static bool shootable(const ent_t *e) {
  return (e->cls == C_MON && e->state < S_DIE) || (e->cls == C_BARREL && e->state == S_IDLE);
}
static float radius_of(const ent_t *e) { return e->cls == C_MON ? mons[e->type].radius : 10.f; }

// Barrel blast: everything shootable (and the player) within 128 units that the blast sees.
static void blast(const ent_t *src) {
  for (u32 i = 0; i < nents; i++) {
    ent_t *e = &ents[i];
    if (e == src || !shootable(e)) continue;
    float dx = e->x - src->x, dy = e->y - src->y;
    float d = k64_sqrtf(dx * dx + dy * dy) - radius_of(e);
    if (d < 128.f && k64_bsp_sight(&bsp, src->x, src->y, e->x, e->y, src->z + 24.f)) damage(e, 128 - (int)(d < 0 ? 0 : d));
  }
  float dx = pl.x - src->x, dy = pl.y - src->y;
  float d = k64_sqrtf(dx * dx + dy * dy) - 16.f;
  if (d < 128.f && k64_bsp_sight(&bsp, src->x, src->y, pl.x, pl.y, src->z + 24.f)) hurt_player(128 - (int)(d < 0 ? 0 : d));
}

// ---- hitscan

// Nearest shootable along the ray (x, y, z) + t (cos a, sin a, slope) that the shooter sees;
// `assist` widens the target by that much per unit of distance (aim help).
static ent_t *trace_target(float x, float y, float z, float a, float slope, float assist, float *along) {
  float c = k64_cosf(a), s = k64_sinf(a);
  ent_t *best = 0;
  float bd = 2048.f;
  for (u32 i = 0; i < nents; i++) {
    ent_t *e = &ents[i];
    if (!shootable(e)) continue;
    float dx = e->x - x, dy = e->y - y;
    float t = dx * c + dy * s;
    if (t <= 0.f || t >= bd) continue;
    float perp = dx * s - dy * c;
    if (perp < 0.f) perp = -perp;
    if (perp > radius_of(e) + t * assist) continue;
    float zz = z + slope * t;
    float h = e->cls == C_MON ? 56.f : 32.f;
    if (zz < e->z - t * assist || zz > e->z + h + t * assist) continue;
    // a ray climbing to a ledge clears the walls at its higher end (as the monsters see)
    if (!k64_bsp_sight(&bsp, x, y, e->x, e->y, zz > z ? zz : z)) continue;
    best = e;
    bd = t;
  }
  *along = bd;
  return best;
}

// Vertical aim help: the shootable nearest the shooter within `assist` of the crosshair
// sideways, at any height up to a slope of 0.7; its centre's slope in *slope (0: none).
static ent_t *aim_target(float x, float y, float z, float a, float assist, float *slope) {
  float c = k64_cosf(a), s = k64_sinf(a), bd = 2048.f;
  ent_t *best = 0;
  *slope = 0.f;
  for (u32 i = 0; i < nents; i++) {
    ent_t *e = &ents[i];
    if (!shootable(e)) continue;
    float dx = e->x - x, dy = e->y - y, t = dx * c + dy * s;
    if (t <= 0.f || t >= bd) continue;
    float perp = dx * s - dy * c;
    if ((perp < 0.f ? -perp : perp) > radius_of(e) + t * assist) continue;
    float mz = e->z + (e->cls == C_MON ? 32.f : 16.f), sl = (mz - z) / t;
    if (sl > 0.7f || sl < -0.7f) continue;
    if (!k64_bsp_sight(&bsp, x, y, e->x, e->y, mz > z ? mz : z)) continue;
    best = e;
    bd = t;
    *slope = sl;
  }
  return best;
}

// How far the ray goes before a wall (sight halving), up to 2048.
static float trace_wall(float x, float y, float z, float a) {
  float c = k64_cosf(a), s = k64_sinf(a), lo = 0.f, hi = 2048.f;
  if (k64_bsp_sight(&bsp, x, y, x + c * hi, y + s * hi, z)) return hi;
  for (int i = 0; i < 9; i++) {
    float m = 0.5f * (lo + hi);
    if (k64_bsp_sight(&bsp, x, y, x + c * m, y + s * m, z)) lo = m; else hi = m;
  }
  return lo;
}

static void wake_all(float x, float y, float range) {
  for (u32 i = 0; i < nents; i++) {
    ent_t *e = &ents[i];
    if (e->cls != C_MON || e->state != S_IDLE) continue;
    float dx = e->x - x, dy = e->y - y;
    if (dx * dx + dy * dy < range * range) e->state = S_CHASE;
  }
}

static void player_fire(void) {
  const weapon_t *w = &weapons[pl.weapon];
  if (!pl.ammo[w->ammo]) return;
  pl.ammo[w->ammo]--;
  pl.flash = 6;
  snd_local(V_WEAPON, pl.weapon == 1 ? K64_SND_SHOTGUN : K64_SND_PISTOL);
  pl.flashf = (u8)(pl.flashf + 1);
  wake_all(pl.x, pl.y, 900.f);
  float ez = pl.z + EYE, along;
  // vertical aim: the slope to the target nearest the crosshair
  float slope;
  aim_target(pl.x, pl.y, ez, pl.ang, 0.08f, &slope);
  for (u32 p = 0; p < w->pellets; p++) {
    float a = pl.ang + (w->pellets > 1 || pl.wstep > 2 ? (frnd() - 0.5f) * w->spread : 0.f);
    ent_t *e = trace_target(pl.x, pl.y, ez, a, slope, 0.025f, &along);
    int dmg = 5 * (1 + (int)(rnd() % 3));
    if (e) {
      damage(e, dmg);
      float px = pl.x + k64_cosf(a) * (along - 8.f), py = pl.y + k64_sinf(a) * (along - 8.f);
      spawn_fx(e->cls == C_MON ? K64_ACT_BLOOD : K64_ACT_PUFF, e->cls == C_MON ? 3 : 4, 5, px, py,
               ez + slope * along - 16.f, 0.4f);
    } else {
      float d = trace_wall(pl.x, pl.y, ez, a) - 6.f;
      if (d > 16.f) spawn_fx(K64_ACT_PUFF, 4, 4, pl.x + k64_cosf(a) * d, pl.y + k64_sinf(a) * d, ez + slope * d - 16.f, 0.4f);
    }
  }
}

// ---- monsters

static bool overlaps(const ent_t *self, float x, float y, float r) {
  for (u32 i = 0; i < nents; i++) {
    const ent_t *e = &ents[i];
    if (e == self || !shootable(e)) continue;
    float dx = e->x - x, dy = e->y - y, rr = r + radius_of(e);
    if (dx * dx + dy * dy < rr * rr) return true;
  }
  return false;
}

static void mon_shoot(ent_t *e, int pellets, int dmg_mul) {
  float dx = pl.x - e->x, dy = pl.y - e->y, d = k64_sqrtf(dx * dx + dy * dy);
  for (int i = 0; i < pellets; i++) {
    float err = (frnd() - frnd()) * 0.4f;              // aim error (radians)
    float miss = (err < 0 ? -err : err) * d;
    if (miss < 18.f) hurt_player(dmg_mul * (1 + (int)(rnd() % 5)));
  }
}

static void mon_strike(ent_t *e) {
  const mon_info_t *m = &mons[e->type];
  float dx = pl.x - e->x, dy = pl.y - e->y, d = k64_sqrtf(dx * dx + dy * dy);
  bool melee = d < m->radius + 16.f + 28.f;
  switch (m->attack) {
    case A_BULLET: snd_at(K64_SND_PISTOL, e->x, e->y); mon_shoot(e, 1, 3); break;
    case A_SHOTGUN: snd_at(K64_SND_SHOTGUN, e->x, e->y); mon_shoot(e, 3, 3); break;
    case A_CHAIN: snd_at(K64_SND_PISTOL, e->x, e->y); mon_shoot(e, 1, 3); break;
    case A_BITE: snd_at(K64_SND_BITE, e->x, e->y); if (melee) hurt_player(4 * (1 + (int)(rnd() % 10))); break;
    case A_IMP:
      if (melee) {
        snd_at(K64_SND_CLAW, e->x, e->y);
        hurt_player(3 * (1 + (int)(rnd() % 8)));
      } else {
        snd_at(K64_SND_FIRE, e->x, e->y);
        ent_t *b = spawn(C_BALL, K64_ACT_BALL, e->x, e->y, e->z + 32.f);
        if (!b) break;
        float sp = 10.f / (d > 1.f ? d : 1.f);
        b->vx = dx * sp;
        b->vy = dy * sp;
        b->vz = (pl.z + 32.f - b->z) * sp;
        b->bright = 1;
        b->timer = 4;
        b->angle = (u16)((s32)(k64_atan2f(dy, dx) * (180.f / K64_PI)) + 360) % 360;
      }
      break;
  }
}

static bool can_attack(ent_t *e) {
  const mon_info_t *m = &mons[e->type];
  float dx = pl.x - e->x, dy = pl.y - e->y, d = k64_sqrtf(dx * dx + dy * dy);
  if (!k64_bsp_sight(&bsp, e->x, e->y, pl.x, pl.y, (e->z > pl.z ? e->z : pl.z) + 40.f)) return false;
  if (d < m->radius + 16.f + 28.f) return true;
  if (m->attack == A_BITE) return false;
  float p = 0.9f - d / 1400.f;
  if (p < 0.12f) p = 0.12f;
  return frnd() < p * 0.5f;
}

static void face_player(ent_t *e) {
  e->angle = (u16)((s32)(k64_atan2f(pl.y - e->y, pl.x - e->x) * (180.f / K64_PI)) + 360) % 360;
}

static void mon_tick(ent_t *e, u32 idx) {
  const mon_info_t *m = &mons[e->type];
  switch (e->state) {
    case S_IDLE: {
      e->frame = (u8)((tic / 10 + idx) & 1);
      if (((tic + idx) & 7) != 0) break;
      float dx = pl.x - e->x, dy = pl.y - e->y, d2 = dx * dx + dy * dy;
      if (d2 > 1600.f * 1600.f || pl.health <= 0) break;
      float fa = (float)e->angle * (K64_PI / 180.f);
      bool front = dx * k64_cosf(fa) + dy * k64_sinf(fa) > 0.f;
      if ((front || d2 < 200.f * 200.f) && k64_bsp_sight(&bsp, e->x, e->y, pl.x, pl.y, e->z + 40.f)) {
        e->state = S_CHASE;
        e->cool = 20;
        snd_at(m->ssight, e->x, e->y);
      }
      break;
    }
    case S_CHASE: {
      e->frame = (u8)((tic / 6 + idx) & 3);
      if (e->cool) e->cool--;
      if (pl.health > 0 && !e->cool && ((tic + idx) & 3) == 0 && can_attack(e)) {
        e->state = S_ATTACK;
        e->frame = m->atk0;
        e->timer = m->attack == A_CHAIN ? 4 : 8;
        face_player(e);
        if (m->fire == m->atk0 || m->fire == 0xFF) mon_strike(e);
        break;
      }
      if (!e->dirt) {
        float want = k64_atan2f(pl.y - e->y, pl.x - e->x);
        if (pl.health <= 0) want += K64_PI;                // the player is dead: wander off
        e->dir = want + (frnd() - 0.5f) * 1.4f;
        e->dirt = (u16)(10 + rnd() % 24);
      }
      e->dirt--;
      k64_vec3_t p = { e->x, e->y, e->z };
      k64_bsp_body_t body = { m->radius, 56.f, 24.f };
      k64_bsp_contact_t hit;
      k64_bsp_move(&bsp, &p, k64_cosf(e->dir) * m->speed, k64_sinf(e->dir) * m->speed, &body, &hit);
      float pdx = pl.x - p.x, pdy = pl.y - p.y, pr = m->radius + 16.f;
      if (overlaps(e, p.x, p.y, m->radius) || (pl.health > 0 && pdx * pdx + pdy * pdy < pr * pr)) {
        e->dirt = 0;
      } else {
        float mx = p.x - e->x, my = p.y - e->y;
        if (hit.blocked && mx * mx + my * my < 0.25f * m->speed * m->speed) e->dirt = 0;
        e->x = p.x;
        e->y = p.y;
        e->z = hit.floor;
      }
      e->angle = (u16)((s32)(e->dir * (180.f / K64_PI)) + 720) % 360;
      break;
    }
    case S_ATTACK:
      if (--e->timer) break;
      if (e->frame + 1 < m->atk0 + m->natk) {
        e->frame++;
        e->timer = m->attack == A_CHAIN ? 4 : 8;
        face_player(e);
        if (e->frame == m->fire || m->fire == 0xFF) mon_strike(e);
      } else if (m->attack == A_CHAIN && pl.health > 0 && (rnd() & 255) < 200 &&
                 k64_bsp_sight(&bsp, e->x, e->y, pl.x, pl.y, e->z + 40.f)) {
        e->frame = m->atk0;
        e->timer = 4;
        mon_strike(e);
      } else {
        e->state = S_CHASE;
        e->cool = (u16)(30 + rnd() % 50);
        e->dirt = 0;
      }
      break;
    case S_PAIN:
      if (!--e->timer) {
        e->state = S_CHASE;
        e->dirt = 0;
      }
      break;
    case S_DIE:
      if (--e->timer) break;
      if (e->frame + 1 < m->death0 + m->ndeath) {
        e->frame++;
        e->timer = 5;
      } else {
        e->state = S_DEAD;
      }
      break;
  }
  if (e->state != S_CHASE) e->z = floor_at(e->x, e->y);   // lifts carry them
}

// ---- other actors

static void ball_tick(ent_t *e) {
  if (e->state == S_DIE) {
    if (--e->timer) return;
    if (++e->frame > 4) e->cls = C_NONE; else e->timer = 6;
    return;
  }
  if (!--e->timer) {
    e->frame ^= 1;
    e->timer = 4;
  }
  k64_vec3_t p = { e->x, e->y, e->z };
  static const k64_bsp_body_t body = { 6.f, 8.f, 4096.f };
  k64_bsp_contact_t hit;
  k64_bsp_move(&bsp, &p, e->vx, e->vy, &body, &hit);
  e->x = p.x;
  e->y = p.y;
  e->z += e->vz;
  float dx = pl.x - e->x, dy = pl.y - e->y;
  bool hit_pl = pl.health > 0 && dx * dx + dy * dy < 24.f * 24.f && e->z > pl.z - 8.f && e->z < pl.z + 56.f;
  if (hit_pl) hurt_player(3 * (1 + (int)(rnd() % 8)));
  if (hit_pl || hit.blocked || e->z < hit.floor || e->z + 8.f > hit.ceil) {
    snd_at(K64_SND_FIREXP, e->x, e->y);
    e->state = S_DIE;
    e->frame = 2;
    e->timer = 6;
  }
}

static void barrel_tick(ent_t *e) {
  if (e->state == S_IDLE) {
    e->frame = (u8)((tic / 12) & 1);
    e->z = floor_at(e->x, e->y);
    return;
  }
  if (--e->timer) return;
  if (++e->frame == 2) blast(e);
  if (e->frame == 1) snd_at(K64_SND_BARREL, e->x, e->y);
  if (e->frame > 4) e->cls = C_NONE; else e->timer = 5;
}

static void fx_tick(ent_t *e) {
  e->z += e->vz;
  if (--e->timer) return;
  if (++e->frame >= e->type) e->cls = C_NONE; else e->timer = e->ftics;
}

// Whether walking over the item now would take it (the bot skips the rest).
static bool can_take(const item_info_t *it) {
  switch (it->effect) {
    case E_BULLETS: return pl.ammo[0] < 200;
    case E_SHELLS: return pl.ammo[1] < 50;
    case E_HEALTH: return pl.health < 100;
    case E_ARMOR: return pl.armor < it->amount;
  }
  return true;
}

static bool pickup(ent_t *e) {
  const item_info_t *it = &items[e->type];
  switch (it->effect) {
    case E_BULLETS: if (pl.ammo[0] >= 200) return false; pl.ammo[0] = (u16)(pl.ammo[0] + it->amount > 200 ? 200 : pl.ammo[0] + it->amount); break;
    case E_SHELLS: if (pl.ammo[1] >= 50) return false; pl.ammo[1] = (u16)(pl.ammo[1] + it->amount > 50 ? 50 : pl.ammo[1] + it->amount); break;
    case E_HEALTH: if (pl.health >= 100) return false; pl.health = (s16)(pl.health + it->amount > 100 ? 100 : pl.health + it->amount); break;
    case E_HEALTH200: if (pl.health < 200) pl.health++; break;
    case E_SOUL: pl.health = (s16)(pl.health + 100 > 200 ? 200 : pl.health + 100); break;
    case E_ARMOR: if (pl.armor >= it->amount) return false; pl.armor = it->amount; break;
    case E_ARMOR_BONUS: if (pl.armor < 200) pl.armor++; break;
    case E_SHOTGUN:
      pl.ammo[1] = (u16)(pl.ammo[1] + it->amount > 50 ? 50 : pl.ammo[1] + it->amount);
      if (!(pl.has & 2)) { pl.has |= 2; pl.weapon = 1; pl.wstep = 0; }
      break;
    case E_CHAINGUN:
      pl.ammo[0] = (u16)(pl.ammo[0] + it->amount > 200 ? 200 : pl.ammo[0] + it->amount);
      if (!(pl.has & 4)) { pl.has |= 4; pl.weapon = 2; pl.wstep = 0; }
      break;
    case E_BACKPACK:
      pl.ammo[0] = (u16)(pl.ammo[0] + 10 > 200 ? 200 : pl.ammo[0] + 10);
      pl.ammo[1] = (u16)(pl.ammo[1] + 4 > 50 ? 50 : pl.ammo[1] + 4);
      break;
    case E_SCORE: level_score += (u32)it->amount; break;
    case E_KEY: bsp.keys |= (u8)it->amount; break;
  }
  level_score += 10;
  got_items++;
  pl.bonus = 10;
  say(it->name);
  snd_local(V_PLAYER, it->effect == E_SHOTGUN || it->effect == E_CHAINGUN ? K64_SND_WEAPON : K64_SND_ITEM);
  return true;
}

static void item_tick(ent_t *e) {
  const item_info_t *it = &items[e->type];
  e->frame = (u8)((tic / 6) % it->frames);
  e->z = floor_at(e->x, e->y);
  float dx = pl.x - e->x, dy = pl.y - e->y;
  if (pl.health > 0 && dx * dx + dy * dy < 36.f * 36.f && e->z - pl.z < 24.f && pl.z - e->z < 24.f && pickup(e))
    e->cls = C_NONE;
}

// ---- level

static void load_map(u32 n) {
  if (bsp.hdr) k64_bsp_free(&bsp);
  u8 *src = map_rom[n][0];
  u32 size = (u32)(map_rom[n][1] - src + 1) & ~1u;
  // read in parts: a level is bigger than any one free block
  if (!k64_bsp_load_rom(&bsp, (u32)(uintptr_t)src, size)) k64_panic("87: level does not fit");
  k64_heap_stats_t hs;
  k64_heap_default_stats(&hs);
  k64_printf("[87_purge] %u parts%s, heap free %u largest %u, things %u quads, image %u quads\n", bsp.nparts,
             bsp.lod.hdr ? "" : " (no far version)", hs.free, hs.largest_free, bsp.things_quads, bsp.image_quads);
  // actors drawn at once: 96, fewer on the fullest levels (the rest skip a frame's drawing)
  u32 nact = 96;
  while (!k64_bsp_reserve(&bsp, nact))
    if ((nact -= 16) < 32) k64_panic("87: no memory for actors");
  if (nact < 96) k64_printf("[87_purge] room for %u actors drawn\n", nact);
  if (K64_BSP_LIST_WORDS(&bsp) + 64 > K64_ARRAY_LEN(list_buf)) k64_panic("87: list too small");
  // far version from 400 units (not the default 640): the cut walls cost RDP lines
  bsp.lod_dist = K64_PURGE_LOD;
#ifndef K64_PURGE_TRIS
  // things as Z rectangles (one TEXRECT per band) instead of Z triangle pairs
  k64_bsp_things_rects(&bsp, &vp);
#endif
}

// Fresh level n: the map from ROM, its things as actors, the player at the start (keeping
// weapons and ammo when `keep`).
// the bot (attract mode): what it is after
static struct {
  int target, goal;                       // goal: entity, -2 the exit, -1 none
  float wander, gx, gy, wx, wy;           // goal and the waypoint walked to
  u32 goal_t, ignore_n, use_t;
  u16 goal_len, wp_n;
  bool flee;                              // hurt, on the way to health
  u8 crowd;                               // hostiles close by when it last fought
  s16 ignore[8];
} bot;

static void start_level(u32 n, bool keep) {
  bot.target = bot.goal = -1;
  bot.wp_n = 0;
  bot.flee = false;
  bot.ignore_n = 0;
  for (u32 k = 0; k < K64_ARRAY_LEN(bot.ignore); k++) bot.ignore[k] = -1;
  map_no = n;
  load_map(n);
  nents = 0;
  kills = total_kills = got_items = total_items = 0;
  level_score = 0;
  level_tics = 0;
  combo = combo_t = 0;
  if (!keep || pl.health <= 0) {
    pl.health = 100;
    pl.armor = 0;
    pl.ammo[0] = 50;
    pl.ammo[1] = 0;
    pl.weapon = 0;
    pl.has = 1;
  }
  pl.wstep = 0;
  pl.flash = pl.dmg = pl.bonus = 0;
  pl.vz = 0.f;
  for (u32 i = 0; i < bsp.hdr->nthings; i++) {
    const k64_bsp_thing_t *t = &bsp.things[i];
    if (t->type == 1) {
      pl.x = t->x;
      pl.y = t->y;
      pl.ang = t->angle * (K64_PI / 180.f);
      continue;
    }
    if (!(t->flags & 4) || (t->flags & 0x10)) continue;   // skill 4 (the baker's), single player
    float x = t->x, y = t->y, z = floor_at(x, y);
    int m = mon_of_type((u16)t->type);
    if (m >= 0) {
      ent_t *e = spawn(C_MON, mons[m].kind, x, y, z);
      if (!e) continue;
      e->type = (u8)m;
      e->hp = mons[m].hp;
      e->angle = (u16)(t->angle % 360);
      total_kills++;
      continue;
    }
    if (t->type == 2035) {
      ent_t *e = spawn(C_BARREL, K64_ACT_BARREL, x, y, z);
      if (e) e->hp = 20;
      continue;
    }
    for (u32 k = 0; k < K64_ARRAY_LEN(items); k++)
      if (items[k].type == t->type) {
        ent_t *e = spawn(C_ITEM, items[k].kind, x, y, z);
        if (e) {
          e->type = (u8)k;
          total_items++;
        }
        break;
      }
  }
  pl.z = floor_at(pl.x, pl.y);
  gstate = G_PLAY;
  gstate_t = 0;
  k64_printf("[87_purge] MAP%02u: %u hostiles, %u items, %u actors\n", n + 1, total_kills, total_items, nents);
}

// Exit lines: 11 / 51 switch, 52 / 124 walk over.
static bool is_exit(u32 s, bool walk) { return walk ? (s == 52 || s == 124) : (s == 11 || s == 51); }

static bool exit_near(float x, float y, float ang) {
  float c = k64_cosf(ang), s = k64_sinf(ang);
  for (u32 i = 0; i < bsp.hdr->nlines; i++) {
    const k64_bsp_line_t *l = &bsp.lines[i];
    if (!is_exit(l->special, false)) continue;
    const k64_bsp_vert_t *a = &bsp.verts[l->v1], *b = &bsp.verts[l->v2];
    float lx = b->x - a->x, ly = b->y - a->y, len2 = lx * lx + ly * ly;
    float t = ((x - a->x) * lx + (y - a->y) * ly) / (len2 > 0.f ? len2 : 1.f);
    if (t < 0.f) t = 0.f;
    if (t > 1.f) t = 1.f;
    float px = a->x + lx * t - x, py = a->y + ly * t - y;
    if (px * px + py * py < 80.f * 80.f && px * c + py * s > 0.f) return true;
  }
  return false;
}

static bool exit_crossed(float x0, float y0, float x1, float y1) {
  for (u32 i = 0; i < bsp.hdr->nlines; i++) {
    const k64_bsp_line_t *l = &bsp.lines[i];
    if (!is_exit(l->special, true)) continue;
    const k64_bsp_vert_t *a = &bsp.verts[l->v1], *b = &bsp.verts[l->v2];
    float d0 = (b->x - a->x) * (y0 - a->y) - (b->y - a->y) * (x0 - a->x);
    float d1 = (b->x - a->x) * (y1 - a->y) - (b->y - a->y) * (x1 - a->x);
    float e0 = (x1 - x0) * (a->y - y0) - (y1 - y0) * (a->x - x0);
    float e1 = (x1 - x0) * (b->y - y0) - (y1 - y0) * (b->x - x0);
    if ((d0 < 0.f) != (d1 < 0.f) && (e0 < 0.f) != (e1 < 0.f)) return true;
  }
  return false;
}

static void finish_level(void) {
  bonus_purge = total_kills ? 5000u * kills / total_kills : 0;
  u32 secs = level_tics / TICS_HZ;
  bonus_time = secs < 300 ? (300 - secs) * 20 : 0;
  if (total_kills && kills == total_kills) bonus_purge += 5000;
  score += level_score + bonus_purge + bonus_time;
  gstate = G_INTER;
  gstate_t = 0;
  k64_printf("[87_purge] MAP%02u done: kills %u/%u items %u/%u time %us score %u\n", map_no + 1, kills, total_kills,
             got_items, total_items, secs, score);
}

// ---- the bot (attract mode)


static void bot_think(float *fwd, float *side, float *turn, bool *fire, bool *use, bool blocked) {
  // the best weapon with ammo; "armed": at least a few shots left
  for (u32 w = 3; w-- > 0;)
    if ((pl.has & (1u << w)) && pl.ammo[weapons[w].ammo] && w != pl.weapon && (w > pl.weapon || !pl.ammo[weapons[pl.weapon].ammo])) {
      pl.weapon = (u8)w;
      pl.wstep = 0;
      break;
    }
  bool armed = pl.ammo[weapons[pl.weapon].ammo] >= 5;
  if ((tic & 7) == 0) {
    bot.target = -1;
    float best = 1400.f * 1400.f;
    for (u32 i = 0; i < nents; i++) {
      const ent_t *e = &ents[i];
      if (e->cls != C_MON || e->state >= S_DIE) continue;
      float dx = e->x - pl.x, dy = e->y - pl.y, d2 = dx * dx + dy * dy;
      float mz = e->z + 32.f, ez = pl.z + EYE;
      if (d2 < best && (mz - ez) * (mz - ez) < 0.49f * d2 && k64_bsp_sight(&bsp, pl.x, pl.y, e->x, e->y, mz > ez ? mz : ez)) {
        best = d2;
        bot.target = (int)i;
      }
    }
    if (bot.target < 0) bot.crowd = 0;
  }
  // hurt: break off for the nearest health within reach and fight on once healed
  if ((tic & 7) == 0) {
    bool was = bot.flee;
    bot.flee = false;
    if ((pl.health < 35 || (pl.health < 60 && bot.crowd >= 3)) && k64_bsp_flood(&bsp, pl.x, pl.y)) {
      float pts[2];
      u32 best = 48;
      for (u32 i = 0; i < nents; i++) {
        const ent_t *e = &ents[i];
        if (e->cls != C_ITEM || !can_take(&items[e->type])) continue;
        u8 fx = items[e->type].effect;
        if (fx != E_HEALTH && fx != E_SOUL && fx != E_HEALTH200) continue;
        u32 len = k64_bsp_route(&bsp, e->x, e->y, pts, 1);
        if (len && len < best) { best = len; bot.flee = true; if (bot.goal != (int)i) { bot.goal = (int)i; bot.goal_t = 0; bot.goal_len = 0xFFFF; } }
      }
    }
    if (was && !bot.flee) bot.goal = -1;
  }
  if (!bot.flee && bot.target >= 0 && ents[bot.target].cls == C_MON && ents[bot.target].state < S_DIE && pl.ammo[weapons[pl.weapon].ammo]) {
    const ent_t *e = &ents[bot.target];
    float dx = e->x - pl.x, dy = e->y - pl.y, d = k64_sqrtf(dx * dx + dy * dy);
    float err = wrap_angle(k64_atan2f(dy, dx) - pl.ang);
    // a crowd close by: keep the distance (back off while firing), shotgun for the spread
    u32 crowd = 0;
    for (u32 i = 0; i < nents; i++) {
      const ent_t *m = &ents[i];
      if (m->cls != C_MON || m->state >= S_DIE) continue;
      float mx = m->x - pl.x, my = m->y - pl.y;
      crowd += mx * mx + my * my < 520.f * 520.f;
    }
    if (d < 450.f && pl.weapon != 1 && (pl.has & 2u) && pl.ammo[weapons[1].ammo] && (crowd >= 2 || pl.weapon == 0)) {
      pl.weapon = 1;
      pl.wstep = 0;
    }
    *turn = err > 0.09f ? 0.09f : err < -0.09f ? -0.09f : err;
    *fire = (err < 0 ? -err : err) < 0.05f + 20.f / (d + 1.f);
    if (crowd >= 3) {
      *fwd = d < 420.f ? -1.f : 0.f;
      *side = k64_sinf((float)tic * 0.06f) * 1.f;
      if (blocked) *side = (tic & 64) ? 1.f : -1.f;   // backed into a wall: slide along it
    } else {
      *fwd = d > 380.f ? 0.6f : d < 160.f ? -0.6f : 0.f;
      *side = k64_sinf((float)tic * 0.04f) * 0.7f;
    }
    bot.crowd = (u8)(crowd > 255 ? 255 : crowd);
    return;
  }
  // no one in sight: walk the navigation grid to the cheapest goal (keys, items, hostiles
  // anywhere on the level, then the exit). A goal whose way stops shrinking for 6 s goes on
  // a short ignore list (an item it cannot take, a ledge the grid thinks it can reach).
  float pts[16];
  if ((tic & 7) == 0 && k64_bsp_flood(&bsp, pl.x, pl.y)) {
    bool pick = ((tic & 31) == 0 && !bot.flee) || bot.goal == -1 || (bot.goal >= 0 && ents[bot.goal].cls == C_ITEM && !can_take(&items[ents[bot.goal].type])) ||
                (bot.goal >= 0 && ents[bot.goal].cls != C_ITEM && (ents[bot.goal].cls != C_MON || ents[bot.goal].state >= S_DIE));
    if (pick) {
      int goal = -1;
      float best = 1e9f;
      for (u32 i = 0; i < nents; i++) {
        const ent_t *e = &ents[i];
        float wgt;
        u8 fx = e->cls == C_ITEM ? items[e->type].effect : 0xFF;
        if (e->cls == C_ITEM && can_take(&items[e->type]))
          wgt = fx == E_KEY ? 0.4f
              : (fx == E_BULLETS || fx == E_SHELLS || fx == E_SHOTGUN || fx == E_CHAINGUN || fx == E_BACKPACK) && !armed ? 0.2f
              : (fx == E_HEALTH || fx == E_SOUL || fx == E_HEALTH200) && pl.health < 50 ? 0.3f : 1.f;
        else if (e->cls == C_MON && e->state < S_DIE && armed) wgt = 1.3f;
        else continue;
        bool skip = false;
        for (u32 k = 0; k < K64_ARRAY_LEN(bot.ignore); k++) skip |= bot.ignore[k] == (s16)i;
        if (skip) continue;
        u32 len = k64_bsp_route(&bsp, e->x, e->y, pts, 1);
        if (len && len * wgt < best) { best = len * wgt; goal = (int)i; }
      }
      if (goal < 0) {   // nothing left to take: the exit
        for (u32 i = 0; i < bsp.hdr->nlines; i++) {
          const k64_bsp_line_t *l = &bsp.lines[i];
          if (!is_exit(l->special, false) && !is_exit(l->special, true)) continue;
          const k64_bsp_vert_t *a = &bsp.verts[l->v1], *b = &bsp.verts[l->v2];
          float lx = b->x - a->x, ly = b->y - a->y, len = k64_sqrtf(lx * lx + ly * ly) + 0.001f;
          // 32 units out on the front (right) side; walk exits: on the line itself
          float o = is_exit(l->special, true) ? 0.f : 32.f;
          float gx = (a->x + b->x) * 0.5f + ly / len * o, gy = (a->y + b->y) * 0.5f - lx / len * o;
          u32 n = k64_bsp_route(&bsp, gx, gy, pts, 1);
          if (n && n < best) { best = (float)n; goal = -2; bot.gx = gx; bot.gy = gy; }
        }
      }
      if (goal != bot.goal) { bot.goal = goal; bot.goal_t = 0; bot.goal_len = 0xFFFF; }
    }
    if (bot.goal >= 0) { bot.gx = ents[bot.goal].x; bot.gy = ents[bot.goal].y; }
    bot.wp_n = 0;
    if (bot.goal != -1) {
      u32 n = k64_bsp_route(&bsp, bot.gx, bot.gy, pts, 8);
      if (!n) bot.goal = -1;
      else {
        if (n < bot.goal_len) { bot.goal_len = (u16)n; bot.goal_t = 0; }
        // farthest waypoint in sight
        u32 k = n < 8 ? n : 8;
        bot.wx = pts[0];
        bot.wy = pts[1];
        for (u32 i = k; i-- > 1;)
          if (k64_bsp_sight(&bsp, pl.x, pl.y, pts[2 * i], pts[2 * i + 1], pl.z + EYE)) { bot.wx = pts[2 * i]; bot.wy = pts[2 * i + 1]; break; }
        bot.wp_n = (u16)n;
      }
    }
  }
  if (bot.goal != -1 && bot.wp_n) {
    if (++bot.goal_t > 6 * TICS_HZ) {   // no progress
      if (bot.goal >= 0) bot.ignore[bot.ignore_n++ % K64_ARRAY_LEN(bot.ignore)] = (s16)bot.goal;
      bot.goal = -1;
    } else {
      float dx = bot.wx - pl.x, dy = bot.wy - pl.y;
      float err = wrap_angle(k64_atan2f(dy, dx) - pl.ang), ae = err < 0 ? -err : err;
      *turn = err > 0.14f ? 0.14f : err < -0.14f ? -0.14f : err;
      *fwd = ae < 0.6f ? 1.f : ae < 1.4f ? 0.4f : 0.f;
      if (blocked) {
        *use = true;
        *side = (bot.goal_t & 32) ? 0.8f : -0.8f;   // slide off what holds it
      }
      if (bot.goal == -2 && bot.wp_n <= 4) {      // at the exit: face it and press
        float e2 = wrap_angle(k64_atan2f(bot.gy - pl.y, bot.gx - pl.x) - pl.ang);
        *turn = e2 > 0.14f ? 0.14f : e2 < -0.14f ? -0.14f : e2;
        *use = true;
      }
      return;
    }
  }
  *fwd = 0.8f;
  *turn = 0.03f * k64_sinf(bot.wander);
  bot.wander += 0.021f;
  if (blocked) {
    *turn += 0.2f;
    *use = true;
  }
}

// ---- drawing

static void draw_world(const k64_surface_t *fb, u32 sky) {
  float eyez = pl.health > 0 ? pl.z + EYE + k64_sinf(pl.bob * 2.f) * 2.f : pl.z + 10.f;
  k64_mat4_t proj, view, viewproj;
  k64_vec3_t eye = { pl.x, eyez, -pl.y };
  k64_vec3_t at = { eye.x + k64_cosf(pl.ang), eye.y, eye.z - k64_sinf(pl.ang) };
  k64_mat4_perspective(&proj, FOVY, 320.f / 240.f, 4.f, 6000.f);
  k64_mat4_lookat(&view, eye, at, (k64_vec3_t){ 0.f, 1.f, 0.f });
  k64_mat4_mul(&viewproj, &proj, &view);
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, zbuf);
  k64_rdp_clear(sky * 0x10001u, true);
  k64_raster_begin(&rs);
  float t = k64_sinf(0.5f * FOVY) / k64_cosf(0.5f * FOVY) * (320.f / 240.f);
  float hfov = 2.f * k64_atan2f(t, 1.f);
  // el sky solo si el cuadro anterior lo vio (arranca en paralelo con el walk); tras el walk se
  // confirma: sin cluster con cielo a la vista no hay pixel que lo muestre (interior): se tira
  static bool sky_hint = true;
  bool sky_on = sky_hint && k64_bsp_sky(&bsp, &rs, pl.ang, hfov, 320, 0, 240);
  if (sky_on) k64_raster_flush_kick(&rs);
  k64_bsp_view(&bsp, &viewproj, eye);
  sky_hint = k64_bsp_sky_visible(&bsp);
  if (sky_hint && !sky_on && k64_bsp_sky(&bsp, &rs, pl.ang, hfov, 320, 0, 240)) k64_raster_flush_kick(&rs);
  if (!sky_hint) k64_raster_flush_discard(&rs);
  // actors
  // (behind the eye: left out here, so a level's hundreds of actors fit the list)
  u32 n = 0;
  float fc = k64_cosf(pl.ang), fs = k64_sinf(pl.ang);
  for (u32 i = 0; i < nents && n < MAXDRAW; i++) {
    const ent_t *e = &ents[i];
    if (e->cls == C_NONE || (e->x - pl.x) * fc + (e->y - pl.y) * fs < -64.f) continue;
    draw_list[n++] = (k64_bsp_actor_t){ e->x, e->y, e->z, e->angle, e->kind, e->frame, e->bright ? K64_BSP_BRIGHT : 0, 0 };
  }
  k64_raster_flush_finish(&rs);   // el sky (RSP k2d) corrio en paralelo con el walk
  k64_kgfx_list_t l;
  k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
  k64_kgfx_viewport(&l, &vp);
  k64_bsp_draw(&bsp, &l);
  // mundo ya en el RSP: things/arma/audio van en una segunda lista mientras corre
  k64_kgfx_end(&l);
  k64_kgfx_run(&l);
  k64_kgfx_begin(&l, list_buf2, K64_ARRAY_LEN(list_buf2));
  k64_kgfx_viewport(&l, &vp);
  k64_bsp_things(&bsp, &l, pl.ang, tic, draw_list, n);
  if (pl.health > 0) {
    const weapon_t *w = &weapons[pl.weapon];
    float bx = k64_cosf(pl.bob) * 6.f, by = 6.f + k64_sinf(pl.bob * 2.f) * 3.f;
    if (by < 3.f) by = 3.f;
    u8 shade = k64_bsp_sector_at(&bsp, pl.x, pl.y)->light;
    if (pl.flash) shade = 255;
    k64_bsp_overlay(&bsp, &l, w->kind, w->seq[pl.wstep].frame, 1.f + bx, 32.f + by, 320, 200, shade);
    if (pl.flash) k64_bsp_overlay(&bsp, &l, w->flash, pl.flashf % w->nflash, 1.f + bx, 32.f + by, 320, 200, 255);
  }
  if (cur_abuf) {
    u32 m0 = k64_count();
    k64_mixer_build_ex(&mixer, recs, MAXREC, cur_abuf, FRAMES, k64_music_tick, &mus);   // sfx + music voices
    mus_us += K64_US(k64_count() - m0);
    mus_n++;
    k64_kgfx_audio(&l, recs);
  }
  k64_kgfx_end(&l);
  k64_kgfx_wait();
  k64_kgfx_run(&l);
}

static void draw_hud(void) {
  if (pl.dmg) k64_ui_rect(0, 0, 320, 240, 0xFF000000u | (pl.dmg > 100 ? 100u : pl.dmg));
  if (pl.bonus) k64_ui_rect(0, 0, 320, 240, 0xFFE04000u | (u32)pl.bonus * 4u);
  if (gstate == G_INTER) {
    k64_ui_rect(0, 0, 320, 240, 0x000000A0);
    k64_font_printf(&big, 70, 40, 0xFFE040FF, "MAP%02u PURGED", map_no + 1);
    k64_font_printf(&font, 70, 80, 0xFFFFFFFF, "hostiles  %u / %u", kills, total_kills);
    k64_font_printf(&font, 70, 96, 0xFFFFFFFF, "items     %u / %u", got_items, total_items);
    k64_font_printf(&font, 70, 112, 0xFFFFFFFF, "time      %u:%02u", level_tics / TICS_HZ / 60, level_tics / TICS_HZ % 60);
    k64_font_printf(&font, 70, 136, 0xFFFFFFFF, "kills     %u", level_score);
    k64_font_printf(&font, 70, 152, 0xFFFFFFFF, "purge     %u", bonus_purge);
    k64_font_printf(&font, 70, 168, 0xFFFFFFFF, "time      %u", bonus_time);
    k64_font_printf(&big, 70, 190, 0xFFE040FF, "SCORE %u", score);
    return;
  }
  // bottom bar
  k64_ui_rect(0, 212, 320, 28, 0x00000080);
  u32 hc = pl.health > 50 ? 0x60FF60FF : pl.health > 25 ? 0xFFE040FF : 0xFF4040FF;
  k64_font_printf(&big, 10, 214, hc, "%d", pl.health);
  k64_font_printf(&font, 50, 220, 0xC0C0C0FF, "HP");
  k64_font_printf(&big, 80, 214, 0x60A0FFFF, "%d", pl.armor);
  k64_font_printf(&font, 120, 220, 0xC0C0C0FF, "AR");
  const weapon_t *w = &weapons[pl.weapon];
  k64_font_printf(&big, 200, 214, 0xFFFFFFFF, "%u", pl.ammo[w->ammo]);
  k64_font_printf(&font, 240, 220, 0xC0C0C0FF, "%s", w->name);
  // keys
  static const u32 key_col[3] = { 0x4060FFFF, 0xFFE040FF, 0xFF4040FF };
  for (u32 k = 0; k < 3; k++)
    if (bsp.keys & (1u << k)) k64_ui_rect(160, 214 + (s32)k * 8, 10, 6, key_col[k]);
  // top
  k64_font_printf(&font, 8, 6, 0xFFE040FF, "SCORE %u", score + level_score);
  if (combo >= 2 && combo_t) k64_font_printf(&font, 8, 20, 0xFF8040FF, "x%u", combo);
  k64_font_printf(&font, 220, 6, 0xFFFFFFFF, "HOSTILES %u", total_kills - kills);
  if (msg_t) k64_font_printf(&font, 160 - k64_font_width(&font, msg) / 2, 40, 0xFFFFFFFF, "%s", msg);
  if (gstate == G_DEAD) k64_font_printf(&big, 100, 100, 0xFF4040FF, "YOU DIED");
  // crosshair
  k64_ui_rect(159, 118, 2, 4, 0xFFFFFF80);
  k64_ui_rect(157, 119, 6, 2, 0xFFFFFF80);
}

// ---- one tic of the game

static void game_tic(const k64_pad_t *pad, bool touched) {
  tic++;
  if (msg_t) msg_t--;
  if (combo_t) combo_t--;
  if (pl.dmg) pl.dmg = pl.dmg > 4 ? (u8)(pl.dmg - 4) : 0;
  if (pl.bonus) pl.bonus--;
  if (pl.pain_t) pl.pain_t--;
  if (gstate == G_INTER) {
    if (++gstate_t > 5 * TICS_HZ || (touched && gstate_t > TICS_HZ && (pad->pressed & (K64_PAD_A | K64_PAD_START))))
      start_level((map_no + 1) % NMAPS, true);
    return;
  }
  level_tics++;
  float fwd = 0.f, side = 0.f, turn = 0.f;
  bool fire = false, use = false;
  static bool blocked;
  if (gstate == G_DEAD) {
    if (++gstate_t > 3 * TICS_HZ && (!touched || (pad->pressed & (K64_PAD_A | K64_PAD_START | K64_PAD_Z))))
      start_level(map_no, false);
  } else if (touched) {
    fwd = pad->y / 80.f;
    turn = -pad->x / 80.f * 0.07f;
    if (pad->held & K64_PAD_CLEFT) side -= 1.f;
    if (pad->held & K64_PAD_CRIGHT) side += 1.f;
    if (pad->held & K64_PAD_CUP) fwd = 1.f;
    if (pad->held & K64_PAD_CDOWN) fwd = -1.f;
    if (pad->held & K64_PAD_R) { fwd *= 1.7f; side *= 1.7f; }
    fire = (pad->held & K64_PAD_Z) != 0;
    use = (pad->pressed & K64_PAD_A) != 0;
    if (pad->pressed & K64_PAD_B) {
      for (u32 i = 1; i <= 3; i++) {
        u32 w = (pl.weapon + i) % 3;
        if (pl.has & (1u << w)) { pl.weapon = (u8)w; pl.wstep = 0; break; }
      }
    }
  } else {
    bot_think(&fwd, &side, &turn, &fire, &use, blocked);
    // one press a second: held, the use key would shut the door it just opened
    if (bot.use_t) bot.use_t--;
    if (use) { if (bot.use_t) use = false; else bot.use_t = TICS_HZ; }
  }
  if (gstate == G_PLAY) {
    pl.ang = wrap_angle(pl.ang + turn);
    float speed = 6.f;
    float dx = (k64_cosf(pl.ang) * fwd + k64_sinf(pl.ang) * side) * speed;
    float dy = (k64_sinf(pl.ang) * fwd - k64_cosf(pl.ang) * side) * speed;
    k64_vec3_t p = { pl.x, pl.y, pl.z };
    k64_bsp_contact_t hit;
    k64_bsp_move(&bsp, &p, dx, dy, &player_body, &hit);
    blocked = hit.blocked;
    if (overlaps(0, p.x, p.y, 16.f)) {
      blocked = true;
    } else {
      k64_bsp_cross(&bsp, pl.x, pl.y, p.x, p.y);
      if (exit_crossed(pl.x, pl.y, p.x, p.y)) { pl.x = p.x; pl.y = p.y; finish_level(); return; }
      pl.x = p.x;
      pl.y = p.y;
    }
    if (pl.z > hit.floor) {
      pl.vz -= 1.f;
      pl.z += pl.vz;
      if (pl.z <= hit.floor) { pl.z = hit.floor; pl.vz = 0.f; }
    } else {
      pl.z += (hit.floor - pl.z) * 0.5f;
      pl.vz = 0.f;
    }
    float mv = fwd * fwd + side * side;
    pl.bob += mv > 0.01f ? 0.18f : 0.f;
    if (use) {
      if (exit_near(pl.x, pl.y, pl.ang)) { snd_local(V_PLAYER, K64_SND_SWITCH); finish_level(); return; }
      if (k64_bsp_use(&bsp, pl.x, pl.y, pl.ang, 64.f)) snd_at(K64_SND_DOOR, pl.x + k64_cosf(pl.ang) * 48.f, pl.y + k64_sinf(pl.ang) * 48.f);
      else if (bsp.locked) {
        say(bsp.locked == K64_BSP_KEY_BLUE ? "you need a blue key" : bsp.locked == K64_BSP_KEY_YELLOW ? "you need a yellow key" : "you need a red key");
        snd_local(V_PLAYER, K64_SND_OOF);
      } else if (touched) snd_local(V_PLAYER, K64_SND_OOF);
    }
    // weapon
    const weapon_t *w = &weapons[pl.weapon];
    if (pl.flash) pl.flash--;
    if (pl.wstep == 0) {
      if (fire && pl.ammo[w->ammo]) {
        pl.wstep = 1;
        pl.wtics = w->seq[1].tics;
        if (w->seq[1].fire) player_fire();
      } else if (fire && !pl.ammo[w->ammo] && pl.weapon) {
        pl.weapon = 0;                                   // out of ammo: back to the pistol
      }
    } else if (!--pl.wtics) {
      pl.wstep++;
      if (pl.wstep >= w->nseq) pl.wstep = (fire && pl.ammo[w->ammo]) ? 1 : 0;
      if (pl.wstep) {
        pl.wtics = w->seq[pl.wstep].tics;
        if (w->seq[pl.wstep].fire) player_fire();
      }
    }
  }
  for (u32 i = 0; i < nents; i++) {
    ent_t *e = &ents[i];
    switch (e->cls) {
      case C_MON: mon_tick(e, i); break;
      case C_BARREL: barrel_tick(e); break;
      case C_ITEM: item_tick(e); break;
      case C_BALL: ball_tick(e); break;
      case C_FX: fx_tick(e); break;
    }
  }
  k64_bsp_tick(&bsp, pl.x, pl.y);
}

#ifdef K64_PURGE_BENCH
// Fixed views for A/B of the renderer (tests: -DK64_PURGE_BENCH): the eye at up to 24 of the
// level's actors as spawned, 4 headings each; prints the mean and worst 3D time.
static void bench_world(void) {
  u32 step = nents / 24 + 1, views = 0, sum = 0, worst = 0, wi = 0, cn = 0, cf = 0;
  for (u32 i = 0; i < nents; i += step) {
    if (ents[i].cls == C_NONE) continue;
    pl.x = ents[i].x;
    pl.y = ents[i].y;
    pl.z = ents[i].z;
    for (u32 h = 0; h < 4; h++) {
      pl.ang = (float)h * 1.5707963f + 0.3f;
#ifdef K64_PURGE_VIEW                     // one view held for rdpframe
      if (i * 4 + h != K64_PURGE_VIEW) continue;
      for (u32 f = 0;; f++) {
        const k64_surface_t *vf = k64_display_acquire();
        u32 v0 = k64_count();
        draw_world(vf, k64_rgba16(90, 110, 150, 255));
        u32 v1 = k64_count();
        k64_kgfx_wait();
        u32 v2 = k64_count();
        k64_tex_tmem_forget();
        k64_display_show(vf);
        if ((f & 63) == 63)
          k64_printf("[87_purge] view cpu %u us, total %u us, clusters %u+%u, things %u\n", K64_US(v1 - v0),
                     K64_US(v2 - v0), bsp.nnear, bsp.nfar, bsp.nthings_drawn);
      }
#endif
      const k64_surface_t *fb = k64_display_acquire();
      u32 t0 = k64_count();
      draw_world(fb, k64_rgba16(90, 110, 150, 255));
      k64_kgfx_wait();
      k64_tex_tmem_forget();
      u32 us = K64_US(k64_count() - t0);
      k64_display_show(fb);
      sum += us;
      views++;
      cn += bsp.nnear;
      cf += bsp.nfar;
      if (us > worst) { worst = us; wi = i * 4 + h; }
    }
  }
  k64_printf("[87_purge] bench %u views: mean %u us, worst %u us (view %u), clusters near %u far %u\n", views,
             sum / views, worst, wi, cn / views, cf / views);
  for (;;) k64_display_show(k64_display_acquire());
}
#endif

// One song per map group (MAP01-03, 04-06, 07-09, 10-12), one for the intermission; quieter
// when dead. Called once a frame. Every 256 frames the mixer-build CPU cost is logged.
static void music_update(void) {
  static const u8 *const song[5] = { mus_a, mus_b, mus_c, mus_d, mus_inter };
  int want = gstate == G_INTER ? 4 : (int)(map_no / 3 > 3 ? 3 : map_no / 3);
  if (want != mus_cur) {
    mus_cur = want;
    if (!k64_music_play(&mus, song[want])) k64_panic("87: bad song");
  }
  u8 v = gstate == G_DEAD ? 20 : gstate == G_INTER ? 34 : 28;
  if (v != mus_vol) { mus_vol = v; k64_music_volume(&mus, v); }
  if ((++mus_f & 255) == 0 && mus_n) {
    k64_printf("[87_purge] audio build %u us/buf (%u bufs), music steals %u deferred %u\n", mus_us / mus_n, mus_n,
               (unsigned)mus.stats.steals, (unsigned)mus.stats.deferred);
    mus_us = mus_n = 0;
  }
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  zbuf = k64_mem_alloc(K64_ZONE_Z, 320 * 240 * 2, 64);
  k64_viewport_set(&vp, 320, 240);
  k64_raster_init(&rs, sky_recs, K64_ARRAY_LEN(sky_recs), sky_list, K64_ARRAY_LEN(sky_list), 0, 0, 320, 240);
  k64_audio_init(RATE, FRAMES);
  k64_heap_init_default(k64_mem_largest_free(K64_ZONE_HEAP));
  // what the colour, Z and texture banks leave free (2.5 MB here): the sounds go in one of
  // them (the main region stays whole for the levels), the rest joins the heap
  u32 sread = (u32)(sounds_end - sounds + 1) & ~1u, moff = (sread + 15) & ~15u;
  u32 ssize = moff + (u32)(music_rom_end - music_rom);   // the music blob follows the sounds
  static const k64_zone_t spare[] = { K64_ZONE_TEX, K64_ZONE_Z, K64_ZONE_FB };
  for (u32 i = 0; i < K64_ARRAY_LEN(spare); i++) {
    u32 n = k64_mem_largest_free(spare[i]);
    if (!snd_blob && n >= ssize + 64 * 1024) {
      snd_blob = k64_mem_alloc(spare[i], ssize, 16);
      n = k64_mem_largest_free(spare[i]);
    }
    if (n < 128 * 1024) continue;
    n -= 64 * 1024;                                      // headroom for the SDK's own zone use
    void *m = k64_mem_alloc(spare[i], n, 16);
    if (m) k64_heap_add_default(m, n);
  }
  // sounds: one read, written back once; the RSP mixer reads them from RDRAM
  if (!snd_blob) snd_blob = k64_memalign(16, ssize);
  if (!snd_blob) k64_panic("87: no memory for the sounds");
  k64_pi_read(snd_blob, (u32)(uintptr_t)sounds, sread);
  music_init(snd_blob + moff);
  k64_dcache_writeback(snd_blob, ssize);
  snd_tab = (const snd_ent_t *)(snd_blob + 8);
  if (!k64_font_from_blob(&font, lato12) || !k64_font_from_blob(&big, lato20)) k64_panic("87: bad font");
  k64_font_set_shadow(1, 1, 0x000000C0);
  start_level(K64_PURGE_MAP, false);
#ifdef K64_PURGE_BENCH
  bench_world();
#endif

  bool touched = false;
  u32 last = k64_count(), acc = 0, rsp_us = 0, cpu_us = 0;
  const u32 tic_len = K64_COUNT_HZ / TICS_HZ;
  for (u32 frame = 0;; frame++) {
    k64_pad_poll();
    const k64_pad_t *pad = &k64_pads[0];
    if (pad->held || pad->x > 20 || pad->x < -20 || pad->y > 20 || pad->y < -20) touched = true;
    u32 now = k64_count();
    acc += now - last;
    last = now;
    u32 n = acc / tic_len;
    if (n > 4) { n = 4; acc = 0; } else acc -= n * tic_len;
    for (u32 i = 0; i < n; i++) game_tic(pad, touched);

    const k64_surface_t *fb = k64_display_acquire();
    music_update();
    cur_abuf = k64_audio_next();
    u32 t0 = k64_count();
    draw_world(fb, k64_rgba16(90, 110, 150, 255));
    cpu_us = K64_US(k64_count() - t0);
    u32 st = k64_kgfx_wait();
    k64_tex_tmem_forget();
    if (cur_abuf) k64_audio_submit(cur_abuf);
    rsp_us = K64_US(k64_count() - t0);
    k64_ui_begin();
    if (st) k64_printf("[87_purge] kgfx status %x\n", st);
    draw_hud();
    k64_rdp_wait_idle();
    k64_display_show(fb);
    if ((frame & 127) == 127)
      k64_printf("[87_purge] f%u tic %u MAP%02u hp %d ammo %u/%u kills %u/%u score %u actors %u drawn %u 3d %u us (cpu %u) cl %u+%u\n", frame,
                 tic, map_no + 1, pl.health, pl.ammo[0], pl.ammo[1], kills, total_kills, score + level_score, nents,
                 bsp.nthings_drawn, rsp_us, cpu_us, bsp.nnear, bsp.nfar);
  }
}
