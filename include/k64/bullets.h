// kestrel64-sdk — bullet-pattern kit (docs/BULLETS.md): a fixed pool of hundreds of bullets, emitters with
// baked patterns (ring, spiral, aimed fan, sine stream, laser-like stream), timing scripts, one-pass
// update (move + cull + collision, fixed point, one team per dense set) and a draw that appends k2d sprite records
// (k2d.h, one batch).
//
// Space: screen pixels, y down (a shoot 'em up plays on the screen). Angles are turns / 65536 (u16, one
// full turn = 65536) with 0 = down (+y), 16384 = right (+x), 32768 = up, 49152 = left: the direction of an
// angle a is (sin a, cos a). Speeds are pixels per second; the update takes dt.
//
// Everything a level needs is DATA: k64_bul_pat_t (patterns) and k64_bul_step_t (scripts) are plain
// big-endian structs with a fixed layout (below), so a baker writes them straight into a blob.
#pragma once
#include "k2d.h"

#define K64_BUL_CAP     1024   // bullets per team set (pool total also capped at this; dead ones are swapped out)
#define K64_BUL_EMITS   48     // live emitters
#define K64_BUL_GROUPS  16     // emitter groups (one origin each: a boss, an enemy, the ship)
#define K64_BUL_TYPES   16     // bullet types (look + radius + damage)
#define K64_BUL_TARGETS 64     // targets for player bullets (enemies)
#define K64_BUL_GRID_W  10     // target grid: 32 px cells over 320 x 240 (+ margins clamp to the edge cells)
#define K64_BUL_GRID_H  8
#define K64_BUL_NODES   256

// ---- pattern record: 36 bytes, big endian, 4-aligned (offsets in the comments) ----
enum {
  K64_BP_RING = 0,     // n bullets evenly over `spread` (0 = whole circle), the start angle turns by `spin` every shot
  K64_BP_SPIRAL = 1,   // n arms evenly over the circle, the angle advances by `spin` per shot (flip: spin sign flips every `flip` shots)
  K64_BP_AIMED = 2,    // fan of n centred on the direction to the target, `spread` wide, `spin` per shot sweeps it
  K64_BP_WAVE = 3,     // stream: angle = base + amp * sin(phase), phase += freq per shot (n parallel bullets fan over `spread`)
  K64_BP_STREAM = 4,   // laser-like: a fast dense stream, fan of n over `spread`, `spin` per shot sweeps it
};
enum {
  K64_BPF_AIM = 1,     // the base angle is added to the direction to the target (RING / SPIRAL / WAVE / STREAM; AIMED always aims)
  K64_BPF_ONCE = 2,    // emitter group follows nothing: position frozen at the start
};
typedef struct {
  u8  kind, type, n, layers;      //  0: K64_BP_*, bullet type, bullets per shot, speed layers (0 / 1 = one)
  u8  flags, team, flip, pad;     //  4: K64_BPF_*, 0 = player's / 1 = hostile, spiral flip period (shots, 0 = none)
  u16 angle, spread;              //  8: base angle, fan width (turns / 65536)
  s16 spin, turn;                 // 12: angle step per shot; bullet curve (turns / 65536 per SECOND, 0 = straight)
  u16 speed; s16 dspeed;          // 16: px / s; speed added per layer
  u16 period, shots;              // 20: ticks between shots (min 1), shots (0 = until stopped)
  u16 delay, life;                // 24: ticks before the first shot; bullet life in ticks (0 = until it leaves)
  u16 amp; s16 freq;              // 28: WAVE: angle amplitude (turns / 65536), phase step per shot (turns / 65536)
  s16 ox, oy;                     // 32: muzzle offset from the group origin, px
} k64_bul_pat_t;
#define K64_BUL_PAT_SIZE 36

// ---- script step: 8 bytes, big endian ----
enum {
  K64_BS_END = 0,      // script over (the runner goes idle)
  K64_BS_START = 1,    // start an emitter of pattern `a` in the runner's group
  K64_BS_STOP = 2,     // stop every emitter of the runner's group
  K64_BS_JOIN = 3,     // wait until the group has no live emitter
  K64_BS_LOOP = 4,     // jump to step `a`
  K64_BS_SET = 5,      // marker for the owner: `a`, `b` are free values (phase changes, spawns); the runner records it in `mark`
};
typedef struct { u16 delay; u8 op, pad; s16 a, b; } k64_bul_step_t;   // delay: ticks to wait before the step
#define K64_BUL_STEP_SIZE 8

// ---- bullet types: look + collision ----
// Frames sit side by side on the atlas (stride w texels), `nframes` 1, 2 or 4, played by bullet age
// (frame = (age >> anim_shift) % nframes). Sprites are s, t, w, h of the batch's atlas, centred on the bullet
// with the offsets ox, oy (usually -w/2, -h/2). `color` = batch palette entry (K64_SPR_COLOR).
typedef struct {
  u16 s, t, w, h;
  s8 ox, oy;
  u8 nframes, anim_shift;
  u8 color;
  u8 dmg;                         // damage of a player bullet to a target
  u8 rad4;                        // collision radius * 4 (px)
  u8 pad;
} k64_bul_look_t;

// Per type draw template (packed by k64_bul_looks): the two last words of the k2d record per animation
// frame as one 64-bit value, the offset to the sprite corner and the frame shift. 64 bytes.
typedef struct {
  u64 w23[4];                     // (w2 << 32) | w3 per frame
  s32 oxs;                        // look ox << 16 (added to the Q16 x before the mask)
  s32 oy;                         // look oy
  u32 shift;                      // frame = ((tick - birth) >> shift) & 3 (15 for a single-frame type)
  u32 pad[5];
} k64_bul_tmpl_t;

// One bullet, 24 bytes. Positions are Q16 pixels, velocities Q16 pixels PER TICK (of the dt the pool
// runs at: a dt change rescales them), `turn` Q19 radians per tick (0 = straight).
typedef struct {
  s32 x, y, vx, vy;
  u16 die;                        // tick (mod 65536) at which the bullet's life ends
  u16 birth;                      // tick of the spawn (animation frame)
  s16 turn;
  u8 type, flags;                 // flags bit 0: already grazed
} k64_bul_rec_t;

// One team's bullets, dense in [0, n): a dead bullet is swapped out by the last one.
typedef struct {
  u32 n;
  k64_bul_rec_t b[K64_BUL_CAP];
} k64_bul_set_t;

typedef struct {
  u16 pat;                        // 0xFFFF = free
  u8 group, shots_done;
  u16 timer, shots_left;          // ticks to the next shot, shots left (0xFFFF = unlimited)
  float phase;
  float spin;                     // accumulated angle offset
  s16 flip_n;
  s16 dir;                        // sweep direction: spin steps are added with this sign (0 = +)
} k64_bul_emit_t;

typedef struct {
  float x, y;
  bool on;
} k64_bul_group_t;

// Runner of a script (the pattern table comes with it).
typedef struct {
  const k64_bul_step_t *steps;
  const k64_bul_pat_t *pats;
  u16 pc, wait;
  u8 group, active;
  s16 mark_a, mark_b;             // last K64_BS_SET values
  u16 mark_n;                     // SET steps passed so far (the owner watches it change)
} k64_bul_run_t;

#define K64_BUL_FX 65536.f        // Q16 scale of positions / velocities

typedef struct {
  u32 n;                          // live bullets of both teams
  u32 tick;                       // update counter (mod 2^32; the records use the low 16 bits)
  float dt;                       // the dt the velocities are scaled for
  k64_bul_set_t set[2];           // [0] the player's, [1] hostile (any team != 0)
  // types
  const k64_bul_look_t *look;
  u32 ntypes;
  u32 rad8[K64_BUL_TYPES];        // collision radius, Q8 px
  k64_bul_tmpl_t tmpl[K64_BUL_TYPES];
  // emitters, groups, the aim target
  k64_bul_emit_t em[K64_BUL_EMITS];
  k64_bul_group_t grp[K64_BUL_GROUPS];
  const k64_bul_pat_t *pats;      // pattern table of the owner (K64_BS_START / k64_bul_start index it)
  float tx, ty;                   // aim target (the ship)
  float tx2, ty2;                 // second aim target (coop): an emitter aims at the nearer one; tgt2 = 0 off
  u32 tgt2;
  // cull rectangle (bullets whose centre leaves it die), Q16: origin + extent (unsigned range test)
  s32 cx0, cy0;
  u32 cw, ch;
  // the ship's hitbox against hostile bullets: r < 0 = off (invulnerable); graze ring radius gr (Q16 / Q8)
  s32 hx, hy;
  u32 hr8, gr8;
  s32 hg;                         // coarse square bound (Q16 half-width); hlim = 0 when off
  u32 hlim;
  u32 hits, grazes, culled, spawned, dropped;    // since the last k64_bul_reset_stats
  // second ship's hitbox (coop): hlim2 = 0 off
  s32 hx2, hy2, hg2;
  u32 hr82, gr82, hlim2;
  u32 hits2, grazes2;
  // targets of player bullets
  u32 nt;
  s32 tgx[K64_BUL_TARGETS], tgy[K64_BUL_TARGETS];
  u32 tgr8[K64_BUL_TARGETS];
  s32 tbx0, tby0;                 // bounding box of every target (+ margin): bullets outside skip the grid
  u32 tbw, tbh;
  u16 tgt_dmg[K64_BUL_TARGETS];   // damage accumulated by the last update (read, then clear with k64_bul_targets_begin)
  u16 tgt_hits[K64_BUL_TARGETS];
  u16 gh[K64_BUL_GRID_H * K64_BUL_GRID_W];       // grid heads (node + 1, 0 = empty)
  u16 node_next[K64_BUL_NODES];
  u8 node_tgt[K64_BUL_NODES];
  u8 ctab[32], rtab[32];          // (Q16 >> 21) + 8 -> grid column / row * GRID_W (clamped)
  u32 nnodes;
} k64_bul_t;

// Clears the pool and sets the cull rectangle (x0, y0, x1, y1: bullets die when their centre leaves it, so
// give a margin of a few pixels around the screen).
void k64_bul_init(k64_bul_t *p, const k64_bul_pat_t *pats, float x0, float y0, float x1, float y1);
// Bullet types: look table (kept by pointer) -> radius table and draw templates. n <= K64_BUL_TYPES.
void k64_bul_looks(k64_bul_t *p, const k64_bul_look_t *look, u32 n);
// Removes every bullet and emitter.
void k64_bul_reset(k64_bul_t *p);
void k64_bul_reset_stats(k64_bul_t *p);

// Aim target and ship hitbox (r < 0: hostile bullets pass through). Call every tick before the update.
void k64_bul_set_target(k64_bul_t *p, float x, float y);
void k64_bul_set_hitbox(k64_bul_t *p, float x, float y, float r, float graze_r);
// Coop: second ship. Emitters aim at the nearer target (set_target2 on = 1), hostile bullets also test the second hitbox
// (r < 0 off); its hits / grazes count in hits2 / grazes2. Cost with it off: one test per hostile bullet and tick.
void k64_bul_set_target2(k64_bul_t *p, float x, float y, bool on);
void k64_bul_set_hitbox2(k64_bul_t *p, float x, float y, float r, float graze_r);

// Group origin (an emitter group follows it: set it every tick); group_off stops its emitters' shots.
void k64_bul_group_move(k64_bul_t *p, u32 group, float x, float y);
// Starts an emitter of pattern `pat` (index in the pattern table) in `group`. Returns the emitter slot or -1.
int k64_bul_start(k64_bul_t *p, u32 pat, u32 group);
// Stops the emitters of a group (the bullets stay). Returns how many were live.
u32 k64_bul_stop(k64_bul_t *p, u32 group);
// True while the group has a live emitter.
bool k64_bul_group_busy(const k64_bul_t *p, u32 group);
// One shot right now of pattern `pat` from (x, y), aimed at the current target; for scripted owners that
// fire on their own timing. Returns the bullets added.
u32 k64_bul_fire(k64_bul_t *p, const k64_bul_pat_t *pat, float x, float y);
// Adds one bullet (angle in turns / 65536). false: pool full.
bool k64_bul_add(k64_bul_t *p, float x, float y, u16 angle, float speed, u8 type, u8 team, float turn, u16 life);

// Script runner: steps an owner's timeline (call once per tick; the runner moves nothing itself: set the
// group origin with k64_bul_group_move). Restart with k64_bul_run_start.
void k64_bul_run_start(k64_bul_run_t *r, const k64_bul_step_t *steps, const k64_bul_pat_t *pats, u32 group);
void k64_bul_run_tick(k64_bul_t *p, k64_bul_run_t *r);

// Target list of the player's bullets: begin (clears the damage counters), add each enemy (circle, returns
// its index), then k64_bul_update uses the grid. Targets need radius <= 40.
void k64_bul_targets_begin(k64_bul_t *p);
int k64_bul_target_add(k64_bul_t *p, float x, float y, float r);

// One tick: emitters shoot, bullets move / age / curve, leave-or-die cull, hostile bullets x the hitbox
// (hits++, graze), player bullets x targets (tgt_dmg, tgt_hits). dt in seconds.
void k64_bul_update(k64_bul_t *p, float dt);

// Removes the bullets of a team (bit 0 = player's, bit 1 = hostile) inside the circle (x, y, r) (r < 0: all).
// Returns the number removed (a bomb clears the hostile ones).
u32 k64_bul_clear(k64_bul_t *p, u32 team_mask, float x, float y, float r);

// Appends the records of the live bullets of `team` to out[n ..] (at most max in all); (ox, oy) shifts them
// (screen shake). Returns the new n. Hostile ones should be drawn last (on top).
u32 k64_bul_draw(const k64_bul_t *p, u8 team, k64_kgfx_sprite_t *out, u32 n, u32 max, int ox, int oy);
