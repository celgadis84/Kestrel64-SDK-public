// Demo 85 — "Tomb of the Sun King": a small first-person game on the raycaster (k64/raycast.h).
// Ancient Egypt: sword, spear and bow against jackal gods, sacred cats, mummies, scarabs and
// falcon archers; find the key, open the bronze gate, beat the pharaoh in the central arena:
// first on his horse chariot shooting arrows, then (the horse bolts, he falls) on foot with
// lightning magic. All art is original and procedural (make_assets.py).
//
// Stick: turn / walk; C left / right: strafe; Z or B: attack; R / L: next / previous weapon;
// A: open the gate. With no input for a few seconds an attract mode plays itself (a walk through
// the tomb, then the boss fight); touching the pad restarts a real game.
#include <k64/k64.h>
#include <k64/raycast.h>
#include "atlas.h"

#define W 320
#define H 240

extern u8 t_atlas[];

// ---- map ------------------------------------------------------------------------------------
// walls: 1 sandstone, 2 / 3 glyph panels, 4 dark stone, 5 torch, 6 arena, 7 bronze gate, 8 pillar
// things: P start, j jackal, c cat, m mummy, s scarab, f falcon, B pharaoh, a ankh, q quiver,
// p spears, k key, T palm, U urn, O obelisk, F brazier, C cat statue, S sarcophagus, D gate
#define MW 32
#define MH 32
static const char rows[MH][MW + 1] = {
  "11111111111111111111111111111111",
  "1T....5..F.......F...5..U...O..1",
  "1.....5.....j........5....f....1",
  "1..U..2...a......q...2....m....1",
  "1.....2..............2.........1",
  "1..c..5..............5....k....1",
  "1.....5..............5.........1",
  "111.1111111dd1111111111..1111111",
  "1...........m..................1",
  "1........66666666666666........1",
  "1........6F..........F6........1",
  "1.S....S.6............6.2....2.1",
  "1........6..8......8..6...j....1",
  "133.33.336............6.2....2.1",
  "1........6............6........1",
  "1.m....m.6............6.C....C.1",
  "1........6......B.....6....f...1",
  "1.S..a.S.6............6.2....2.1",
  "1........6............6...q....1",
  "133.33.336..8......8..6.2....2.1",
  "1...c....6............6..j.....1",
  "1........6F..........F6........1",
  "1........666666DD666666........1",
  "1..............................1",
  "1..U.....F.........F.....U.....1",
  "1.....s.....................s..1",
  "1111.11111.1111dd1111.11111.1111",
  "1..T.......O.....O.........T...1",
  "1.P....c......s.......c........1",
  "1..........U.......p...........1",
  "1..T...........C...........T...1",
  "11111111111111111111111111111111",
};
static u8 cells[MW * MH];
static u8 door_open[MW * MH];   // per cell: how far a door has slid (0 shut .. 255 gone)
static u8 sky_cells[MW * MH];   // open to the sky: the start courtyard and the arena

static k64_tex_t atlas_tex;
static k64_rc_map_t map = { cells, MW, MH, door_open, sky_cells, 4 };   // jambs: dark stone
static k64_rc_art_t art;
static k64_rc_t rc;
// floor and ceiling (make_planes.py -> k64plane.py) live in the ROM, copied to RAM at boot
extern const u8 floor_plane[], floor_plane_end[], ceil_plane[], ceil_plane_end[];
static k64_plane_t planes[2];

static void load_plane(k64_plane_t *p, const u8 *b, const u8 *e) {
  u32 size = (u32)(e - b + 1) & ~1u;
  void *ram = k64_memalign(64, size);
  k64_pi_read(ram, (u32)(uintptr_t)b, size);
  if (!k64_plane_from_blob(p, ram)) k64_panic("85: bad plane blob");
}
#define NREC 2048
static k64_rc_col_t recs[NREC] K64_ALIGN(16);
static u64 rlist[16384] K64_ALIGN(16);
static float depth[W];
static u32 pal_base[16];

// ---- small helpers ----------------------------------------------------------------------------
static u32 rng = 0x2545F491;
static u32 rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static float frnd(void) { return (float)(rnd() & 0xFFFF) / 65536.f; }
static float sq(float a) { return a * a; }
static float wrap_pi(float a) {
  while (a > 3.14159265f) a -= 6.2831853f;
  while (a < -3.14159265f) a += 6.2831853f;
  return a;
}
static bool solid(float x, float y) { return !k64_rc_free(&map, (int)k64_floorf(x), (int)k64_floorf(y)); }
static bool free_at(float x, float y, float r) {
  return !solid(x - r, y - r) && !solid(x + r, y - r) && !solid(x - r, y + r) && !solid(x + r, y + r);
}
// Clear line of sight between two points (cells).
static bool los(float ax, float ay, float bx, float by) {
  float d = k64_sqrtf(sq(bx - ax) + sq(by - ay));
  if (d < 0.01f) return true;
  return k64_rc_trace(&map, ax, ay, k64_atan2f(by - ay, bx - ax), d) >= d - 0.05f;
}
// Moves (x, y) by (dx, dy) sliding along the walls.
static void move(float *x, float *y, float dx, float dy, float r) {
  if (free_at(*x + dx, *y, r)) *x += dx;
  if (free_at(*x, *y + dy, r)) *y += dy;
}

// ---- game state -------------------------------------------------------------------------------
enum { WP_SWORD, WP_SPEAR, WP_BOW, WP_N };
static const char *wp_name[WP_N] = { "KHOPESH", "SPEARS", "BOW" };

enum { EN_JACKAL, EN_CAT, EN_MUMMY, EN_SCARAB, EN_FALCON };
typedef struct {
  float hp, speed, dmg, reach, sight;
  u16 walk0, walk1, attack, hurt, dead;
} etype_t;
static const etype_t etypes[] = {
  [EN_JACKAL] = { 60, 1.7f, 10, 0.9f, 10, A_JACKAL_WALK0, A_JACKAL_WALK1, A_JACKAL_ATTACK, A_JACKAL_HURT, A_JACKAL_DEAD },
  [EN_CAT]    = { 25, 2.9f, 6, 0.7f, 9, A_CAT_WALK0, A_CAT_WALK1, A_CAT_POUNCE, A_CAT_POUNCE, A_CAT_DEAD },
  [EN_MUMMY]  = { 110, 0.9f, 16, 0.9f, 8, A_MUMMY_WALK0, A_MUMMY_WALK1, A_MUMMY_ATTACK, A_MUMMY_WALK0, A_MUMMY_DEAD },
  [EN_SCARAB] = { 15, 2.3f, 5, 0.6f, 7, A_SCARAB0, A_SCARAB1, A_SCARAB0, A_SCARAB1, A_SCARAB_DEAD },
  [EN_FALCON] = { 50, 1.3f, 8, 6.0f, 11, A_FALCON_IDLE, A_FALCON_IDLE, A_FALCON_SHOOT, A_FALCON_IDLE, A_FALCON_DEAD },
};
enum { ST_IDLE, ST_CHASE, ST_ATTACK, ST_HURT, ST_DEAD };
typedef struct {
  float x, y, hp, t, cd, anim;
  u8 type, state;
} enemy_t;
#define MAXEN 48
static enemy_t en[MAXEN];
static int nen;

enum { PR_ARROW, PR_SPEAR, PR_ORB };
typedef struct {
  float x, y, vx, vy, dmg, life;
  u8 kind, mine;
} proj_t;
#define MAXPR 32
static proj_t pr[MAXPR];

enum { FX_SPARK, FX_BLOOD, FX_BOLT, FX_MARK };
typedef struct {
  float x, y, t, life;
  u8 kind;
} fx_t;
#define MAXFX 24
static fx_t fx[MAXFX];

enum { PK_ANKH, PK_QUIVER, PK_SPEARS, PK_KEY };
typedef struct {
  float x, y;
  u8 kind, alive;
} pick_t;
#define MAXPK 16
static pick_t pk[MAXPK];
static int npk;

typedef struct {
  float x, y, size;
  u16 first, cols, flags, anim;   // anim: second frame row (braziers), 0 = none
} decor_t;
#define MAXDC 48
static decor_t dc[MAXDC];
static int ndc;

// boss
enum { BS_SLEEP, BS_CHARIOT, BS_FALL, BS_FOOT, BS_DEAD };
static struct {
  u8 phase;
  float x, y, ang, hp, maxhp, t, cd, cast, fdir;
  float hx, hy, hvx, hvy, ht;     // the runaway horse
  bool horse, wreck;
  float wx, wy;
} boss;

static struct {
  float x, y, ang, hp, bob, hurt, flash, atk, cd;
  int weapon, arrows, spears;
  bool key, dead;
  float dead_t;
} pl;

static bool attract, won, gate_open;
static float attract_t, won_t, msg_t;
static const char *msg;
static float gate_cells[2][2];

static void say(const char *m) { msg = m; msg_t = 2.5f; }

static void add_fx(float x, float y, u8 kind, float life) {
  for (int i = 0; i < MAXFX; i++)
    if (fx[i].life <= 0.f) { fx[i] = (fx_t){ x, y, 0.f, life, kind }; return; }
}

static void shoot(float x, float y, float ang, float speed, u8 kind, float dmg, bool mine) {
  for (int i = 0; i < MAXPR; i++)
    if (pr[i].life <= 0.f) {
      float s, c;
      k64_sincosf(ang, &s, &c);
      pr[i] = (proj_t){ x + c * 0.3f, y + s * 0.3f, c * speed, s * speed, dmg, 3.f, kind, mine };
      return;
    }
}

static void hurt_player(float d) {
  if (attract || pl.dead || won) return;
  pl.hp -= d;
  pl.hurt = 0.35f;
  if (pl.hp <= 0.f) { pl.hp = 0.f; pl.dead = true; pl.dead_t = 0.f; }
}

static void game_reset(void) {
  nen = npk = ndc = 0;
  for (int i = 0; i < MAXPR; i++) pr[i].life = 0.f;
  for (int i = 0; i < MAXFX; i++) fx[i].life = 0.f;
  boss = (__typeof__(boss)){ 0 };
  pl = (__typeof__(pl)){ 0 };
  pl.hp = 100.f; pl.arrows = 15; pl.spears = 3; pl.ang = -1.57f;
  won = gate_open = false;
  int ng = 0;
  for (int y = 0; y < MH; y++)
    for (int x = 0; x < MW; x++) {
      char c = rows[y][x];
      float fx_ = (float)x + 0.5f, fy = (float)y + 0.5f;
      u8 v = 0;
      door_open[y * MW + x] = 0;
      sky_cells[y * MW + x] = (y >= 27 && y <= 30) || (x >= 10 && x <= 21 && y >= 10 && y <= 21);
      if (c >= '1' && c <= '8') v = (u8)(c - '0');
      else if (c == 'd') v = K64_RC_DOOR | 7;           // bronze doors in the passages
      else if (c == 'D') {
        v = K64_RC_DOOR | 7;
        if (ng < 2) { gate_cells[ng][0] = (float)x; gate_cells[ng][1] = (float)y; ng++; }
      } else if (c == 'P') { pl.x = fx_; pl.y = fy; }
      else if (c == 'B') { boss.x = fx_; boss.y = fy; }
      else if (k64_strchr("jcmsf", c) && nen < MAXEN) {
        u8 t = c == 'j' ? EN_JACKAL : c == 'c' ? EN_CAT : c == 'm' ? EN_MUMMY : c == 's' ? EN_SCARAB : EN_FALCON;
        en[nen++] = (enemy_t){ fx_, fy, etypes[t].hp, 0.f, 0.f, frnd(), t, ST_IDLE };
      } else if (k64_strchr("aqpk", c) && npk < MAXPK) {
        u8 k = c == 'a' ? PK_ANKH : c == 'q' ? PK_QUIVER : c == 'p' ? PK_SPEARS : PK_KEY;
        pk[npk++] = (pick_t){ fx_, fy, k, 1 };
      } else if (k64_strchr("TUOFCS", c) && ndc < MAXDC) {
        decor_t d = { fx_, fy, 1.f, 0, 64, 0, 0 };
        switch (c) {
        case 'T': d.first = A_PALM; d.size = 1.3f; break;
        case 'U': d.first = A_URN; d.size = 0.6f; break;
        case 'O': d.first = A_OBELISK; d.size = 1.6f; break;
        case 'F': d.first = A_BRAZIER0; d.anim = A_BRAZIER1; d.size = 0.8f; d.flags = K64_RC_BRIGHT; break;
        case 'C': d.first = A_CAT_STATUE; d.size = 0.9f; break;
        case 'S': d.first = A_SARCOPHAGUS; d.size = 1.0f; break;
        }
        dc[ndc++] = d;
      }
      cells[y * MW + x] = v;
    }
  boss.maxhp = boss.hp = 300.f;
  boss.phase = BS_SLEEP;
}

static void set_gate(bool open) { gate_open = open; }

// Slides the doors: the gate follows gate_open; passage doors open while someone stands within
// 1.6 cells and shut again once nobody is near and the doorway is clear.
static void update_doors(float dt) {
  int step = (int)(dt * 400.f) + 1;
  for (int y = 0; y < MH; y++)
    for (int x = 0; x < MW; x++) {
      u8 c = cells[y * MW + x];
      if (!(c & K64_RC_DOOR)) continue;
      float cx = (float)x + 0.5f, cy = (float)y + 0.5f;
      bool want, inside = false;
      bool gate = (x == (int)gate_cells[0][0] || x == (int)gate_cells[1][0]) && y == (int)gate_cells[0][1];
      if (sq(pl.x - cx) + sq(pl.y - cy) < 0.9f) inside = true;
      for (int i = 0; i < nen && !inside; i++)
        if (en[i].state != ST_DEAD && sq(en[i].x - cx) + sq(en[i].y - cy) < 0.9f) inside = true;
      if (gate) want = gate_open;
      else {
        want = sq(pl.x - cx) + sq(pl.y - cy) < 2.6f;
        for (int i = 0; i < nen && !want; i++)
          if (en[i].state != ST_DEAD && sq(en[i].x - cx) + sq(en[i].y - cy) < 2.6f) want = true;
      }
      int o = door_open[y * MW + x];
      if (want) o = o + step > 255 ? 255 : o + step;
      else if (!inside) o = o - step < 0 ? 0 : o - step;
      door_open[y * MW + x] = (u8)o;
    }
}

// ---- player attacks ---------------------------------------------------------------------------
static bool boss_target(void) { return boss.phase == BS_CHARIOT || boss.phase == BS_FOOT; }

static void damage_boss(float d) {
  boss.hp -= d;
  add_fx(boss.x, boss.y, FX_SPARK, 0.2f);
  if (boss.hp > 0.f) return;
  if (boss.phase == BS_CHARIOT) {            // the horse bolts, the pharaoh falls
    boss.phase = BS_FALL;
    boss.t = 0.f;
    boss.horse = true;
    boss.hx = boss.x; boss.hy = boss.y;
    float s, c;
    k64_sincosf(boss.ang + 1.5708f, &s, &c);
    boss.hvx = c * 5.f; boss.hvy = s * 5.f; boss.ht = 0.f;
    boss.wreck = true; boss.wx = boss.x; boss.wy = boss.y;
    boss.x -= c * 0.8f; boss.y -= s * 0.8f;
    boss.maxhp = boss.hp = 400.f;
    say("THE HORSE BOLTS!");
  } else {
    boss.phase = BS_DEAD;
    boss.t = 0.f;
    won = true; won_t = 0.f;
    say("THE SUN KING HAS FALLEN");
  }
}

static void hit_enemy(enemy_t *e, float d) {
  if (e->state == ST_DEAD) return;
  e->hp -= d;
  add_fx(e->x, e->y, FX_BLOOD, 0.25f);
  if (e->hp <= 0.f) { e->state = ST_DEAD; e->t = 0.f; return; }
  e->state = ST_HURT; e->t = 0.f;
}

static void attack(void) {
  if (pl.cd > 0.f || pl.dead) return;
  float s, c;
  k64_sincosf(pl.ang, &s, &c);
  if (pl.weapon == WP_SWORD) {
    pl.cd = 0.45f; pl.atk = 0.25f;
    for (int i = 0; i < nen; i++) {
      enemy_t *e = &en[i];
      float dx = e->x - pl.x, dy = e->y - pl.y, fwd = dx * c + dy * s, lat = dy * c - dx * s;
      if (e->state != ST_DEAD && fwd > 0.f && fwd < 1.4f && k64_fabsf(lat) < 0.6f) hit_enemy(e, 34.f);
    }
    if (boss_target()) {
      float dx = boss.x - pl.x, dy = boss.y - pl.y, fwd = dx * c + dy * s, lat = dy * c - dx * s;
      if (fwd > 0.f && fwd < 1.9f && k64_fabsf(lat) < 1.0f) damage_boss(34.f);
    }
  } else if (pl.weapon == WP_SPEAR) {
    if (!pl.spears) { say("NO SPEARS"); pl.weapon = WP_SWORD; return; }
    pl.spears--; pl.cd = 0.7f; pl.atk = 0.3f;
    shoot(pl.x, pl.y, pl.ang, 9.f, PR_SPEAR, 55.f, true);
  } else {
    if (!pl.arrows) { say("NO ARROWS"); pl.weapon = WP_SWORD; return; }
    pl.arrows--; pl.cd = 0.5f; pl.atk = 0.4f;
    shoot(pl.x, pl.y, pl.ang, 14.f, PR_ARROW, 22.f, true);
  }
}

// ---- simulation -------------------------------------------------------------------------------
static void update_enemies(float dt) {
  for (int i = 0; i < nen; i++) {
    enemy_t *e = &en[i];
    const etype_t *t = &etypes[e->type];
    e->t += dt;
    if (e->cd > 0.f) e->cd -= dt;
    if (e->state == ST_DEAD) continue;
    float dx = pl.x - e->x, dy = pl.y - e->y, d = k64_sqrtf(dx * dx + dy * dy);
    bool sees = d < t->sight && los(e->x, e->y, pl.x, pl.y);
    switch (e->state) {
    case ST_IDLE:
      if (sees && !pl.dead) e->state = ST_CHASE;
      break;
    case ST_HURT:
      if (e->t > 0.22f) { e->state = ST_CHASE; e->t = 0.f; }
      break;
    case ST_ATTACK:
      if (e->t > 0.45f) { e->state = ST_CHASE; e->t = 0.f; }
      break;
    case ST_CHASE: {
      if (pl.dead) { e->state = ST_IDLE; break; }
      e->anim += dt * t->speed * 2.f;
      if (e->type == EN_FALCON) {
        if (sees && d < t->reach && e->cd <= 0.f) {
          shoot(e->x, e->y, k64_atan2f(dy, dx) + (frnd() - 0.5f) * 0.1f, 7.f, PR_ARROW, t->dmg, false);
          e->cd = 2.0f; e->state = ST_ATTACK; e->t = 0.f;
          break;
        }
        float want = d > 4.5f ? 1.f : d < 3.f ? -1.f : 0.f;
        if (d > 0.01f) move(&e->x, &e->y, dx / d * want * t->speed * dt, dy / d * want * t->speed * dt, 0.25f);
        break;
      }
      if (d < t->reach) {
        if (e->cd <= 0.f) {
          e->state = ST_ATTACK; e->t = 0.f; e->cd = 0.9f;
          hurt_player(t->dmg);
        }
        break;
      }
      if (d > 0.01f) {
        // a little sideways wobble so packs spread out
        float wob = 0.4f * k64_sinf(e->anim * 1.3f + (float)i);
        float mx = (dx - dy * wob) / d, my = (dy + dx * wob) / d;
        move(&e->x, &e->y, mx * t->speed * dt, my * t->speed * dt, 0.25f);
      }
      break;
    }
    }
  }
}

static void update_boss(float dt) {
  const float cx = 16.f, cy = 16.f;
  boss.t += dt;
  if (boss.cd > 0.f) boss.cd -= dt;
  if (boss.horse) {
    boss.ht += dt;
    boss.hx += boss.hvx * dt; boss.hy += boss.hvy * dt;
    if (boss.ht > 0.4f && solid(boss.hx, boss.hy)) boss.horse = false;   // gone through a passage
    if (boss.ht > 4.f) boss.horse = false;
  }
  float dx = pl.x - boss.x, dy = pl.y - boss.y, d = k64_sqrtf(dx * dx + dy * dy);
  switch (boss.phase) {
  case BS_SLEEP:
    if (pl.x > 10.f && pl.x < 22.f && pl.y > 10.f && pl.y < 21.5f) {
      boss.phase = BS_CHARIOT; boss.t = 0.f; boss.ang = 0.f;
      if (gate_open && pl.y < 20.5f) set_gate(false);
      say("THE SUN KING RIDES!");
    }
    break;
  case BS_CHARIOT: {
    if (gate_open && pl.y < 20.5f) set_gate(false);   // shut the gate behind the player
    boss.ang += dt * 0.55f;
    float s, c;
    k64_sincosf(boss.ang, &s, &c);
    boss.x = cx + c * 3.4f; boss.y = cy + s * 3.4f;
    boss.fdir = boss.ang + 1.5708f;                   // moving along the tangent
    if (boss.cd <= 0.f && los(boss.x, boss.y, pl.x, pl.y)) {
      float a = k64_atan2f(dy, dx);
      shoot(boss.x, boss.y, a, 8.f, PR_ARROW, 9.f, false);
      if (boss.hp < boss.maxhp * 0.5f) {             // angry: a fan of three
        shoot(boss.x, boss.y, a - 0.18f, 8.f, PR_ARROW, 9.f, false);
        shoot(boss.x, boss.y, a + 0.18f, 8.f, PR_ARROW, 9.f, false);
      }
      boss.cd = 1.1f;
    }
    if (d < 1.2f) hurt_player(20.f * dt * 3.f);       // trampled
    break;
  }
  case BS_FALL:
    if (boss.t > 1.6f) { boss.phase = BS_FOOT; boss.t = 0.f; boss.cd = 1.f; say("HE RISES WITH THE STORM"); }
    break;
  case BS_FOOT: {
    if (boss.cast > 0.f) {
      boss.cast -= dt;
      break;
    }
    float want = d > 5.f ? 1.f : d < 3.f ? -0.6f : 0.f;
    if (d > 0.01f) move(&boss.x, &boss.y, dx / d * want * 1.1f * dt, dy / d * want * 1.1f * dt, 0.35f);
    if (boss.cd <= 0.f) {
      boss.cast = 0.7f;
      if (rnd() & 1) {                                 // lightning: a mark at the player, then the strike
        add_fx(pl.x, pl.y, FX_MARK, 0.75f);
      } else {
        float a = k64_atan2f(dy, dx);
        for (int k = -2; k <= 2; k++) shoot(boss.x, boss.y, a + 0.22f * (float)k, 5.5f, PR_ORB, 10.f, false);
      }
      boss.cd = boss.hp < boss.maxhp * 0.4f ? 1.6f : 2.4f;
    }
    break;
  }
  default: break;
  }
}

static void update_projectiles(float dt) {
  for (int i = 0; i < MAXPR; i++) {
    proj_t *p = &pr[i];
    if (p->life <= 0.f) continue;
    p->life -= dt;
    for (int k = 0; k < 4 && p->life > 0.f; k++) {   // substeps: fast arrows do not skip walls
      p->x += p->vx * dt * 0.25f; p->y += p->vy * dt * 0.25f;
      if (solid(p->x, p->y)) { add_fx(p->x - p->vx * 0.02f, p->y - p->vy * 0.02f, FX_SPARK, 0.2f); p->life = 0.f; break; }
      if (p->mine) {
        for (int e = 0; e < nen; e++)
          if (en[e].state != ST_DEAD && sq(en[e].x - p->x) + sq(en[e].y - p->y) < 0.16f) {
            hit_enemy(&en[e], p->dmg); p->life = 0.f; break;
          }
        if (p->life > 0.f && boss_target() && sq(boss.x - p->x) + sq(boss.y - p->y) < 0.7f) {
          damage_boss(p->dmg); p->life = 0.f;
        }
      } else if (sq(pl.x - p->x) + sq(pl.y - p->y) < 0.12f) {
        hurt_player(p->dmg); add_fx(p->x, p->y, FX_SPARK, 0.2f); p->life = 0.f;
      }
    }
  }
}

static void update_fx(float dt) {
  for (int i = 0; i < MAXFX; i++) {
    fx_t *f = &fx[i];
    if (f->life <= 0.f) continue;
    f->t += dt;
    if (f->t < f->life) continue;
    f->life = 0.f;
    if (f->kind == FX_MARK) {                         // the strike lands where the mark was
      add_fx(f->x, f->y, FX_BOLT, 0.35f);
      pl.flash = 0.15f;
      if (sq(pl.x - f->x) + sq(pl.y - f->y) < 0.8f) hurt_player(25.f);
    }
  }
}

static void update_pickups(void) {
  for (int i = 0; i < npk; i++) {
    pick_t *p = &pk[i];
    if (!p->alive || sq(p->x - pl.x) + sq(p->y - pl.y) > 0.36f) continue;
    switch (p->kind) {
    case PK_ANKH: if (pl.hp >= 100.f) continue; pl.hp = pl.hp + 30.f > 100.f ? 100.f : pl.hp + 30.f; say("ANKH: LIFE"); break;
    case PK_QUIVER: pl.arrows += 12; say("ARROWS"); break;
    case PK_SPEARS: pl.spears += 4; say("SPEARS"); break;
    case PK_KEY: pl.key = true; say("THE SUN KEY"); break;
    }
    p->alive = 0;
  }
}

static void try_gate(void) {
  if (gate_open || boss.phase != BS_SLEEP) return;
  for (int i = 0; i < 2; i++)
    if (sq(gate_cells[i][0] + 0.5f - pl.x) + sq(gate_cells[i][1] + 0.5f - pl.y) < 2.6f) {
      if (pl.key) { set_gate(true); say("THE GATE OPENS"); }
      else say("THE GATE NEEDS THE SUN KEY");
      return;
    }
}

// ---- attract mode -----------------------------------------------------------------------------
// Steers the player: fights what it sees, otherwise wanders; after a while it jumps to the arena.
static void attract_input(float *turn, float *walk, bool *fire, float dt) {
  attract_t += dt;
  if (attract_t > 25.f && boss.phase == BS_SLEEP) {   // the tour moves on to the boss
    pl.x = 16.5f; pl.y = 20.f; pl.ang = -1.57f; pl.key = true;
    pl.arrows = 99; pl.spears = 20;
  }
  float best = 1e9f, tx = 0.f, ty = 0.f;
  for (int i = 0; i < nen; i++) {
    const enemy_t *e = &en[i];
    float d = sq(e->x - pl.x) + sq(e->y - pl.y);
    if (e->state != ST_DEAD && d < best && d < 64.f && los(pl.x, pl.y, e->x, e->y)) { best = d; tx = e->x; ty = e->y; }
  }
  if (boss_target() && los(pl.x, pl.y, boss.x, boss.y)) { best = sq(boss.x - pl.x) + sq(boss.y - pl.y); tx = boss.x; ty = boss.y; }
  if (best < 1e9f) {
    float da = wrap_pi(k64_atan2f(ty - pl.y, tx - pl.x) - pl.ang);
    *turn = k64_clampf(da * 3.f, -1.f, 1.f);
    float d = k64_sqrtf(best);
    pl.weapon = d < 1.6f ? WP_SWORD : pl.arrows ? WP_BOW : WP_SWORD;
    *walk = pl.weapon == WP_SWORD ? (d > 1.0f ? 0.8f : 0.f) : d < 2.5f ? -0.5f : 0.f;
    *fire = k64_fabsf(da) < 0.15f;
    return;
  }
  float ahead = k64_rc_trace(&map, pl.x, pl.y, pl.ang, 3.f);
  *turn = ahead < 1.2f ? 1.f : 0.2f * k64_sinf(attract_t * 0.7f);
  *walk = ahead < 1.2f ? 0.f : 0.8f;
}

// ---- drawing ----------------------------------------------------------------------------------
#define MAXSPR 160
static k64_rc_sprite_t cand[MAXSPR];
static float cand_d[MAXSPR];
static int ncand;

static void spr(float x, float y, float size, float lift, u32 first, u32 cols, u32 flags) {
  float d = sq(x - pl.x) + sq(y - pl.y);
  if (d > 22.f * 22.f || ncand == MAXSPR) return;
  float s, c;
  k64_sincosf(pl.ang, &s, &c);
  if ((x - pl.x) * c + (y - pl.y) * s < 0.05f) return;   // behind
  cand[ncand] = (k64_rc_sprite_t){ x, y, size, lift, (u16)first, (u16)cols, (u16)flags, 0 };
  cand_d[ncand++] = d;
}

// Is a sprite moving along `dir` seen moving to the right on screen?
static bool moving_right(float dir) {
  float s, c, ps, pc;
  k64_sincosf(dir, &s, &c);
  k64_sincosf(pl.ang, &ps, &pc);
  return c * -ps + s * pc > 0.f;
}

static void gather_sprites(float time) {
  ncand = 0;
  for (int i = 0; i < ndc; i++) {
    const decor_t *d = &dc[i];
    u32 first = d->anim && ((int)(time * 8.f + (float)i) & 1) ? d->anim : d->first;
    spr(d->x, d->y, d->size, 0.f, first, d->cols, d->flags);
  }
  if (boss.wreck) spr(boss.wx, boss.wy, 0.9f, 0.f, A_CHARIOT_WRECK, A_CHARIOT_WRECK_W, 0);
  for (int i = 0; i < npk; i++) {
    const pick_t *p = &pk[i];
    if (!p->alive) continue;
    static const u16 pf[4] = { A_ANKH, A_QUIVER, A_SPEARS, A_KEY };
    spr(p->x, p->y, 0.55f, 0.04f * (1.f + k64_sinf(time * 3.f + (float)i)), pf[p->kind], 64, p->kind == PK_KEY ? K64_RC_BRIGHT : 0);
  }
  for (int i = 0; i < nen; i++) {
    const enemy_t *e = &en[i];
    const etype_t *t = &etypes[e->type];
    u32 f = t->walk0;
    switch (e->state) {
    case ST_CHASE: f = ((int)(e->anim * 2.f) & 1) ? t->walk1 : t->walk0; break;
    case ST_ATTACK: f = t->attack; break;
    case ST_HURT: f = t->hurt; break;
    case ST_DEAD: f = t->dead; break;
    default: break;
    }
    spr(e->x, e->y, 1.f, 0.f, f, 64, 0);
  }
  switch (boss.phase) {
  case BS_SLEEP:
    spr(boss.x, boss.y, 1.3f, 0.f, A_CHARIOT0, A_CHARIOT0_W, 0);
    break;
  case BS_CHARIOT:
    spr(boss.x, boss.y, 1.3f, 0.f, ((int)(time * 6.f) & 1) ? A_CHARIOT1 : A_CHARIOT0, A_CHARIOT0_W,
        moving_right(boss.fdir) ? K64_RC_FLIP : 0);
    break;
  case BS_FALL:
    spr(boss.x, boss.y, 1.f, 0.f, boss.t < 1.f ? A_PHARAOH_DEAD : A_PHARAOH_HURT, 64, 0);
    break;
  case BS_FOOT:
    spr(boss.x, boss.y, 1.15f, 0.f, boss.cast > 0.f ? A_PHARAOH_CAST : A_PHARAOH_IDLE, 64,
        boss.cast > 0.f ? K64_RC_BRIGHT : 0);
    break;
  case BS_DEAD:
    spr(boss.x, boss.y, 1.f, 0.f, A_PHARAOH_DEAD, 64, 0);
    break;
  }
  if (boss.horse)
    spr(boss.hx, boss.hy, 1.2f, 0.f, A_HORSE_RUN, A_HORSE_RUN_W, moving_right(k64_atan2f(boss.hvy, boss.hvx)) ? K64_RC_FLIP : 0);
  for (int i = 0; i < MAXPR; i++) {
    const proj_t *p = &pr[i];
    if (p->life <= 0.f || sq(p->x - pl.x) + sq(p->y - pl.y) < 0.5f) continue;   // not in the eye
    if (p->kind == PR_ORB) spr(p->x, p->y, 0.4f, 0.3f, A_ORB, 64, K64_RC_BRIGHT);
    else {
      // seen along its flight: the tail going away, the point coming at the eye; across the
      // view the side frame (drawn pointing right), mirrored when it flies to the left
      bool sp = p->kind == PR_SPEAR;
      float dx = p->x - pl.x, dy = p->y - pl.y, v = k64_sqrtf(p->vx * p->vx + p->vy * p->vy) + 1e-4f;
      float along = (dx * p->vx + dy * p->vy) / (k64_sqrtf(dx * dx + dy * dy) * v);
      u32 f = along > 0.85f ? (sp ? A_SPEAR_TAIL : A_ARROW_TAIL) : along < -0.85f ? (sp ? A_SPEAR_HEAD : A_ARROW_HEAD)
            : (sp ? A_SPEAR_FLY : A_ARROW);
      u32 fl = (f == A_ARROW || f == A_SPEAR_FLY) && !moving_right(k64_atan2f(p->vy, p->vx)) ? K64_RC_FLIP : 0;
      spr(p->x, p->y, 0.35f, 0.35f, f, 64, fl);
    }
  }
  for (int i = 0; i < MAXFX; i++) {
    const fx_t *f = &fx[i];
    if (f->life <= 0.f) continue;
    switch (f->kind) {
    case FX_SPARK: if (sq(f->x - pl.x) + sq(f->y - pl.y) > 0.5f) spr(f->x, f->y, 0.25f, 0.35f, A_SPARK, 64, K64_RC_BRIGHT); break;
    case FX_BLOOD: spr(f->x, f->y, 0.5f, 0.25f, A_BLOOD, 64, 0); break;
    case FX_BOLT: spr(f->x, f->y, 1.0f, 0.f, ((int)(f->t * 20.f) & 1) ? A_BOLT1 : A_BOLT0, 64, K64_RC_BRIGHT); break;
    case FX_MARK: if ((int)(f->t * 12.f) & 1) spr(f->x, f->y, 0.35f, 0.f, A_SPARK, 64, K64_RC_BRIGHT); break;
    }
  }
  // keep the nearest 64 (the raycaster sorts them far to near itself)
  if (ncand > 64) {
    for (int i = 1; i < ncand; i++) {
      k64_rc_sprite_t t = cand[i];
      float d = cand_d[i];
      int j = i;
      for (; j > 0 && cand_d[j - 1] > d; j--) { cand[j] = cand[j - 1]; cand_d[j] = cand_d[j - 1]; }
      cand[j] = t; cand_d[j] = d;
    }
    ncand = 64;
  }
}

static void bar(int x, int y, int w, int h, float f, u32 row) {
  k64_rc_overlay(&rc, x, y, w, h, A_HUD_DARK, 1, 0);
  int fw = (int)((float)(w - 2) * k64_clampf(f, 0.f, 1.f));
  if (fw > 0) k64_rc_overlay(&rc, x + 1, y + 1, fw, h - 2, row, 1, 0);
}

static void draw_hud(float time) {
  // weapon in hand, bobbing with the walk
  static const u16 idle[WP_N] = { A_SWORD_IDLE, A_SPEAR_IDLE, A_BOW_IDLE };
  static const u16 act[WP_N] = { A_SWORD_SWING, A_SPEAR_THRUST, A_BOW_DRAW };
  if (!pl.dead) {
    int bx = (int)(6.f * k64_sinf(pl.bob)), by = (int)(4.f * k64_fabsf(k64_cosf(pl.bob)));
    u32 f = pl.atk > 0.f ? act[pl.weapon] : idle[pl.weapon];
    k64_rc_overlay(&rc, W / 2 - 40 + bx, H - 128 + 6 + by, 128, 128, f, 64, 0);
  }
  bar(12, H - 20, 100, 9, pl.hp / 100.f, A_HUD_RED);
  if (boss.phase == BS_CHARIOT || boss.phase == BS_FOOT || boss.phase == BS_FALL)
    bar(60, 22, 200, 8, boss.hp / boss.maxhp, boss.phase == BS_CHARIOT ? A_HUD_GOLD : A_HUD_BLUE);
  (void)time;
}

static void tint(void) {
  // base palette + damage (red) / lightning (blue-white) flashes
  for (int i = 0; i < 16; i++) {
    u32 c = pal_base[i];
    int r = (int)(c >> 24), g = (int)(c >> 16 & 255), b = (int)(c >> 8 & 255);
    if (pl.hurt > 0.f) { r = r + 80 > 255 ? 255 : r + 80; g = g * 2 / 3; b = b * 2 / 3; }
    if (pl.flash > 0.f) { r = (r + 255) / 2; g = (g + 255) / 2; b = 255; }
    if (pl.dead) { r = r / 2 + 40; g /= 3; b /= 3; }
    rc.pal[i] = (u32)r << 24 | (u32)g << 16 | (u32)b << 8 | 255;
  }
}

int main(void) {
  k64_display_init(&(k64_display_cfg_t){ .width = W, .height = H, .bpp = K64_BPP16, .buffers = 2 });
  k64_rdp_init();
  k64_text_init();
  k64_tex_from_blob(&atlas_tex, t_atlas);
  art = (k64_rc_art_t){ atlas_tex.pixels, atlas_tex.tlut, 64 };
  k64_rc_init(&rc, &map, &art, recs, NREC, rlist, 16384, depth, 0, 0, W, H);
  k64_rc_colors(&rc, 0x4A3828FF, 0x1A120CFF, 0x7A6040FF, 0xC8A468FF, 11.f);
  rc.sky_first = A_SKY; rc.sky_cols = A_SKY_W;
  load_plane(&planes[0], floor_plane, floor_plane_end);
  load_plane(&planes[1], ceil_plane, ceil_plane_end);
  rc.floor_plane = &planes[0]; rc.ceil_plane = &planes[1];
  for (int i = 0; i < 8; i++) {                       // warm torchlight falloff
    u32 b = 255 - (u32)i * 30, g = b * 15 / 16, bl = b * 12 / 16;
    rc.pal[i] = b << 24 | g << 16 | bl << 8 | 255;
    rc.pal[8 + i] = (b * 13 / 16) << 24 | (g * 13 / 16) << 16 | (bl * 13 / 16) << 8 | 255;
  }
  for (int i = 0; i < 16; i++) pal_base[i] = rc.pal[i];
  game_reset();
  attract = true;

  u32 last = k64_count(), frame = 0, idle = 0;
  float time = 0.f;
  for (;; frame++) {
    k64_pad_poll_start();
    u32 now = k64_count();
    u32 frame_us = K64_US(now - last);
    last = now;
    float dt = (float)frame_us * 1e-6f;
    if (dt > 0.05f) dt = 0.05f;
    time += dt;

    const k64_pad_t *p = &k64_pads[0];
    float turn = (float)p->x / 80.f, walk = (float)p->y / 80.f, strafe = 0.f;
    if (k64_fabsf(turn) < 0.1f) turn = 0.f;
    if (k64_fabsf(walk) < 0.1f) walk = 0.f;
    if (p->held & K64_PAD_CLEFT) strafe -= 1.f;
    if (p->held & K64_PAD_CRIGHT) strafe += 1.f;
    bool fire = (p->held & (K64_PAD_Z | K64_PAD_B)) != 0;
    bool any = turn != 0.f || walk != 0.f || strafe != 0.f || p->held;
    if (any) {
      idle = 0;
      if (attract) { attract = false; game_reset(); say("FIND THE SUN KEY"); }
      if (p->pressed & K64_PAD_R) pl.weapon = (pl.weapon + 1) % WP_N;
      if (p->pressed & K64_PAD_L) pl.weapon = (pl.weapon + WP_N - 1) % WP_N;
      if (p->pressed & K64_PAD_A) try_gate();
    } else if (++idle > 600 && !attract) {            // 10 s idle: back to the attract tour
      attract = true; attract_t = 0.f; game_reset();
    }
    if (attract) {
      attract_input(&turn, &walk, &fire, dt);
      if (boss.phase == BS_DEAD && won_t > 5.f) { game_reset(); attract_t = 0.f; }
    }

    // player
    if (!pl.dead && !won) {
      pl.ang += turn * 2.4f * dt;
      float s, c;
      k64_sincosf(pl.ang, &s, &c);
      move(&pl.x, &pl.y, (c * walk - s * strafe) * 3.f * dt, (s * walk + c * strafe) * 3.f * dt, 0.22f);
      if (walk != 0.f || strafe != 0.f) pl.bob += dt * 9.f;
      if (fire) attack();
    }
    if (pl.cd > 0.f) pl.cd -= dt;
    if (pl.atk > 0.f) pl.atk -= dt;
    if (pl.hurt > 0.f) pl.hurt -= dt;
    if (pl.flash > 0.f) pl.flash -= dt;
    if (msg_t > 0.f) msg_t -= dt;
    if (won) won_t += dt;
    if (pl.dead && (pl.dead_t += dt) > 3.f) game_reset();
    if (!gate_open && boss.phase == BS_SLEEP && pl.key)   // walking up to the gate with the key opens it
      try_gate();

    update_doors(dt);
    update_enemies(dt);
    update_boss(dt);
    update_projectiles(dt);
    update_fx(dt);
    update_pickups();

    // draw
    k64_rc_cam_t cam = { pl.x, pl.y, pl.ang, pl.dead ? 0.15f : 0.5f + 0.015f * k64_sinf(pl.bob * 2.f), 0.66f };
    tint();
    const k64_surface_t *fb = k64_display_acquire();
    k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, W, H, fb->pixels, NULL);
    u32 t0 = k64_count();
    k64_rc_begin(&rc, &cam);
    u32 t1 = k64_count();
    gather_sprites(time);
    k64_rc_sprites(&rc, cand, (u32)ncand);
    draw_hud(time);
    u32 nrec = rc.n;
    bool ok = k64_rc_end(&rc);
    u32 t2 = k64_count();
    k64_text_printf(14, H - 32, 0xFFE0A0FF, "%s  %d", wp_name[pl.weapon],
                    pl.weapon == WP_BOW ? pl.arrows : pl.weapon == WP_SPEAR ? pl.spears : 0);
    if (pl.key) k64_text_printf(W - 60, H - 32, 0xFFD040FF, "KEY");
    if (boss.phase == BS_CHARIOT || boss.phase == BS_FOOT || boss.phase == BS_FALL)
      k64_text_printf(112, 10, 0xFFD040FF, "THE SUN KING");
    if (msg_t > 0.f) k64_text_printf(W / 2 - (int)k64_strnlen(msg, 64) * 4, 60, 0xFFFFFFFF, "%s", msg);
    if (pl.dead) k64_text_printf(W / 2 - 40, H / 2, 0xFF4040FF, "YOU DIED");
    if (attract && ((int)(time * 2.f) & 1)) k64_text_printf(W / 2 - 64, 34, 0xFFFFFFFF, "PRESS ANY BUTTON");
    if ((frame & 127) == 100)
      k64_printf("[85] frame %u us, cast %u us, sprites+hud+rsp %u us: %u records %u words, %d sprites, boss %u hp %d%s\n",
                 (unsigned)frame_us, (unsigned)K64_US(t1 - t0), (unsigned)K64_US(t2 - t1), (unsigned)nrec,
                 (unsigned)(rc.lp - rc.list), ncand, (unsigned)boss.phase, (int)boss.hp, ok ? "" : " OVER");
    k64_pad_poll_end();
    k64_rdp_wait_idle();
    k64_display_show(fb);
  }
}
