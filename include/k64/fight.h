// kestrel64-sdk — fighting-game kit (docs/FIGHT.md): input ring buffer + motion parser, baked move data
// (frame data, boxes, cancels), the fighter state machine, the match (rounds, timer, hitstop, projectiles)
// and a CPU opponent. Logic only: the game draws `f->sprite` at the fighter's position and reads the
// event list for sparks, sounds and screen shake.
//
// Space ("line space"): x is the position along the line that joins the two fighters, y the height over
// the ground (up is positive, 0 = standing). Positions and speeds are 1/256 px (K64_FIGHT_ONE), per tick.
// A 2D game maps x to the screen; a 3D game places the line in the world and maps (x, y) on it. Boxes are
// whole pixels relative to the fighter's origin (feet, centre), +x = the way the fighter faces.
//
// Everything is integer and depends only on the inputs: the same input words give the same match.
// The character (moves, frames, boxes, projectiles, state animations) is DATA: big-endian structs with
// the fixed layouts below, written by tools/k64fight.py (k64bake.py fight, FIGHTERS in k64_add_rom).
#pragma once
#include "hw.h"

#define K64_FIGHT_ONE    256    // one pixel
#define K64_FIGHT_INLEN  64     // input ring: ticks kept (power of two)
#define K64_FIGHT_BUFFER 6      // a button press stays usable this many ticks (input buffer)
#define K64_FIGHT_SHOTS  4      // live projectiles
#define K64_FIGHT_EVENTS 12     // events kept per tick
#define K64_FIGHT_JUGGLE 4      // juggle points a launched fighter can take

// ---- input word (u16) ----
// What the game feeds per tick: absolute directions + held buttons.
enum {
  K64_FI_LEFT = 1, K64_FI_RIGHT = 2, K64_FI_UP = 4, K64_FI_DOWN = 8,
  K64_FB_LP = 0x010, K64_FB_MP = 0x020, K64_FB_HP = 0x040,     // punches: light, medium, heavy
  K64_FB_LK = 0x080, K64_FB_MK = 0x100, K64_FB_HK = 0x200,     // kicks
  K64_FB_ALL = 0x3F0,
  K64_FB_SIDE_IN = 0x400,     // 3D: sidestep into the screen (towards +P, see the axis below)
  K64_FB_SIDE_OUT = 0x800,    // 3D: sidestep out of the screen (towards the camera)
  K64_FB_SIDE = 0xC00,
};
// What the ring stores: the direction as a numpad digit RELATIVE to the facing (6 = forward, 4 = back,
// 2 = down, 8 = up, 5 = neutral) in bits 0..3 + the same button bits.

// Input ring of one player.
typedef struct {
  u16 buf[K64_FIGHT_INLEN];   // newest at `head`
  u8  head;                   // index of the newest word
  u8  fresh;                  // ticks since a command consumed the buffer (older presses are spent)
} k64_fin_t;

// ---- motions ----
enum {
  K64_FM_NONE = 0,
  K64_FM_QCF,        // 236   quarter circle forward
  K64_FM_QCB,        // 214   quarter circle back
  K64_FM_DP,         // 623   dragon punch
  K64_FM_RDP,        // 421   reverse dragon punch
  K64_FM_HCF,        // 41236 half circle forward (4, 2, 6 required)
  K64_FM_HCB,        // 63214 half circle back
  K64_FM_CHARGE_BF,  // hold back, then forward
  K64_FM_CHARGE_DU,  // hold down, then up
  K64_FM_DASH_F,     // 66    double tap forward
  K64_FM_DASH_B,     // 44    double tap back
  K64_FM_QCF2,       // 236236 double quarter circle forward
  K64_FM_QCB2,       // 214214
  K64_FM_COUNT
};
// A motion: up to 6 steps, each a set of accepted numpad digits (bit n = digit n), oldest first.
typedef struct {
  u8  n, charge, window, pad;   // steps; ticks the first step must be held (charge moves); max ticks between steps
  u16 mask[6];
  u8  seq[6];                   // canonical digits (what the CPU opponent plays)
} k64_fmotion_t;
// The built-in motions, indexed by K64_FM_*.
extern const k64_fmotion_t k64_fight_motions[K64_FM_COUNT];

// ---- character data (big endian; offsets from the start of the blob) ----
// Box: whole pixels from the origin; x0 < x1 along the facing, y0 < y1 up. 8 bytes.
typedef struct { s16 x0, y0, x1, y1; } k64_fbox_t;

// Animation frame: 20 bytes.
enum {
  K64_FFF_INVUL = 1,     // no hurt boxes at all (wake-up, dragon punch start)
  K64_FFF_REHIT = 2,     // the move may hit again from this frame (multi-hit)
  K64_FFF_SETVY = 4,     // entering the frame sets the vertical speed to `vy` (leaves the ground)
  K64_FFF_NOTHROW = 8,   // cannot be thrown
  K64_FFF_KNOCK = 16,    // a hit from this frame knocks down (the last hit of a multi-hit move)
  K64_FFF_NOCANCEL = 32, // the move cannot cancel while this frame shows (closes the cancel window; none flagged = open until the end)
};
enum { K64_FEV_NONE = 0, K64_FEV_SHOT = 1, K64_FEV_RELEASE = 2, K64_FEV_USER = 3 };   // frame events (>= USER: free, reported)
typedef struct {
  u16 sprite;             //  0: frame id the game draws
  u8  dur, flags;         //  2: ticks shown; K64_FFF_*
  s16 vx, vy;             //  4: forward speed while it shows (1/256 px per tick); vy for K64_FFF_SETVY
  u16 hurt, hit;          //  8: first hurt / hit box (box table index)
  u8  nhurt, nhit;        // 12: box counts
  u8  push, ev;           // 14: push box: 0 standing, 1 crouching, 2 none; K64_FEV_* fired on entry
  s16 ox, oy;             // 16: where the sprite canvas' bottom centre goes: px from the origin (forward, up)
} k64_fframe_t;
#define K64_FIGHT_FRAME_SIZE 20

// Move: 32 bytes. Moves are tried in table order (the baker sorts: supers, specials with the longer
// motion first, throws, normals), so the order is the priority.
enum { K64_FK_NORMAL = 0, K64_FK_SPECIAL = 1, K64_FK_SUPER = 2, K64_FK_THROW = 3 };
enum { K64_FS_STAND = 1, K64_FS_CROUCH = 2, K64_FS_AIR = 4 };
enum {
  K64_FMF_LOW = 1,        // must be blocked crouching
  K64_FMF_HIGH = 2,       // overhead: must be blocked standing (air attacks)
  K64_FMF_KNOCKDOWN = 4,  // a hit knocks down (launch vector)
  K64_FMF_LAUNCH = 8,     // a hit launches for a juggle (knockdown that can be hit again)
  K64_FMF_NEGEDGE = 16,   // releasing the button also triggers it (negative edge)
  K64_FMF_ALLBTN = 32,    // every button of the mask together (throws, EX); default: any of them
  K64_FMF_ANTIAIR = 64,   // CPU hint: use against jump-ins
  K64_FMF_TRACK = 128,    // 3D: tracking move (a sweep / circular strike): a sidestep does not evade it
};
typedef struct {
  u16 frame0;             //  0: first frame
  u8  nframes, kind;      //  2: frames; K64_FK_*
  u8  motion, stance;     //  4: K64_FM_*; K64_FS_* mask of where it starts
  u16 buttons;            //  6: K64_FB_* mask
  u8  flags, cancel;      //  8: K64_FMF_*; bit K64_FK_x set = on contact it cancels into moves of that kind
  u8  damage, chip;       // 10: on hit; on block
  u8  hitstun, blockstun; // 12: ticks
  u8  hitstop, juggle;    // 14: freeze ticks on contact; juggle points it costs
  s16 push_hit, push_block; // 16: pushback speed of the victim (1/256 px per tick, decays)
  s16 launch_vx, launch_vy; // 20: knockdown / launch vector
  u8  meter_gain, meter_cost; // 24
  u8  shot, startup;      // 26: projectile fired by K64_FEV_SHOT (0xFF none); ticks before the first hit box
  u8  active, recovery;   // 28: ticks with a hit box; ticks after it
  u8  range, sfx;         // 30: forward reach in px (CPU opponent); free id (reported in the WHIFF event)
} k64_fmove_t;
#define K64_FIGHT_MOVE_SIZE 32

// Projectile: 16 bytes. Its hit takes damage / stun / pushback from the move that fired it.
typedef struct {
  u16 sprite;             //  0: first frame id
  u8  nframes, rate;      //  2: frames; ticks per frame
  s16 vx;                 //  4: speed, 1/256 px per tick (forward)
  s16 ox, oy;             //  6: spawn offset, px
  u8  hw, hh;             // 10: half size of its box, px
  u8  life, hits;         // 12: life in 4-tick units; hits it can land
  u16 pad;
} k64_fshotdef_t;
#define K64_FIGHT_SHOT_SIZE 16

// State animation: 4 bytes. One per K64_FA_*.
enum {
  K64_FA_IDLE = 0, K64_FA_WALK_F, K64_FA_WALK_B, K64_FA_CROUCH, K64_FA_JUMP, K64_FA_JUMP_F, K64_FA_JUMP_B,
  K64_FA_DASH_F, K64_FA_DASH_B, K64_FA_BLOCK_ST, K64_FA_BLOCK_CR, K64_FA_HIT_ST, K64_FA_HIT_CR,
  K64_FA_FALL, K64_FA_DOWN, K64_FA_WAKE, K64_FA_THROWN, K64_FA_WIN, K64_FA_LAND, K64_FA_INTRO,
  K64_FA_BASE,                                  // a character needs at least these
  K64_FA_SIDE_IN = K64_FA_BASE, K64_FA_SIDE_OUT,   // 3D sidesteps (missing: idle)
  K64_FA_COUNT
};
typedef struct { u16 frame0; u8 nframes, loop; } k64_fanim_t;

// Character header: 80 bytes, then the tables.
#define K64_FIGHT_MAGIC 0x4B364654u   // 'K6FT'
typedef struct {
  u32 magic;                            //  0
  u16 version, nmoves;                  //  4
  u16 nframes, nboxes;                  //  8
  u8  nshots, nanims;                   // 12
  u16 health;                           // 14
  u32 o_moves, o_frames, o_boxes, o_shots, o_anims;   // 16
  s16 walk_f, walk_b, dash_f, dash_b;   // 36: speeds, 1/256 px per tick
  u8  dash_tf, dash_tb, prejump, land;  // 44: dash ticks forward / back, jump squat ticks, landing ticks
  s16 jump_vy, jump_vx, gravity;        // 48
  u16 meter_max;                        // 54
  k64_fbox_t push_stand, push_crouch;   // 56: push boxes
  u8  down_ticks, tech_ticks;           // 72: ticks lying after a knockdown; throw tech window
  s16 throw_x;                          // 74: where a thrown opponent is held, px forward
  u32 name;                             // 76: free (name hash)
} k64_fchar_t;
#define K64_FIGHT_CHAR_SIZE 80

// ---- run time ----
enum {
  K64_FST_IDLE = 0,    // stand / walk / crouch: can act and block
  K64_FST_DASH, K64_FST_PREJUMP, K64_FST_AIR, K64_FST_LAND,
  K64_FST_ATTACK,      // a move runs (also in the air when it left the ground itself)
  K64_FST_BLOCKSTUN, K64_FST_HITSTUN,
  K64_FST_LAUNCH,      // knocked into the air
  K64_FST_DOWN, K64_FST_WAKE,
  K64_FST_THROW, K64_FST_THROWN,
  K64_FST_WIN,
  K64_FST_SIDESTEP,    // 3D: stepping around the opponent (cannot block; linear strikes lose their aim)
  K64_FST_RINGOUT,     // 3D: knocked over the ring edge, falling / lying outside (y < 0)
};

// One fighter.
typedef struct {
  const k64_fchar_t *ch;
  const k64_fmove_t *moves;
  const k64_fframe_t *frames;
  const k64_fbox_t *boxes;
  const k64_fshotdef_t *shots;
  const k64_fanim_t *anims;
  k64_fin_t in;
  s32 x, y, vx, vy, kb;       // 1/256 px (kb: pushback speed, decays)
  s8  face;                   // +1 faces +x, -1 faces -x
  u8  state, anim;            // K64_FST_*, K64_FA_* (anim valid when move < 0)
  s16 move;                   // running move, -1 none
  u16 run0, fi;               // frame run: first frame, index in it
  u8  runn, loop, ft, crouch; // frames in the run, loops, ticks in the frame, crouching
  u8  hit_done, contact;      // the move already hit; 1 = it hit, 2 = it was blocked
  u8  air_used, juggle;       // air move used this jump; juggle points taken
  u8  combo, tinv;            // hits taken in the running combo; throw immunity ticks
  u8  ko, wins, kbhit, seq;   // knocked out; rounds won; pushback comes from a strike (corner push); move counter
  u16 stun, st;               // stun ticks left; state timer
  s16 health, trail, meter;   // trail: the delayed health of the red damage bar
  s16 jdir;                   // jump direction (-1 back, 0, 1 forward)
  u16 sprite;                 // frame id to draw this tick
  s16 ox, oy;                 // its draw offset
  u16 n_hit, n_block, n_special, n_super, n_throw, max_combo;   // counters of what this fighter landed
  // 3D (cfg.side_ticks): how far the opponent stepped off this fighter's running move, 1/16 px towards +P
  // (the game can turn the model by atan(miss / distance)); the move was evaded; step direction (+1 in)
  s16 miss;
  u8  evaded;
  s8  sdir;
  u16 n_side, n_evade;        // sidesteps done; opponent strikes evaded by stepping
} k64_fighter_t;

// Live projectile.
typedef struct {
  u8  on, owner, move, hits;   // live; side that fired; its move; hits left
  u8  cool, evaded;            // ticks until it can hit again (multi-hit); 3D: the victim stepped off its path
  s16 miss;                    // 3D: how far the victim stepped aside since it was fired, 1/16 px towards +P
  u16 t, sprite;               // age in ticks; frame id to draw
  s32 x, y, vx;
  const k64_fshotdef_t *def;
} k64_fshot_t;

// Events of the last tick (sparks, sounds, shake): who = side it happened to / who did it; x, y in px.
enum {
  K64_FE_HIT = 1,      // who was hit; a = damage dealt, b = hitstop
  K64_FE_BLOCK,        // who blocked; a = chip, b = hitstop
  K64_FE_WHIFF,        // who started a move; a = move index, b = its sfx id
  K64_FE_JUMP, K64_FE_LAND, K64_FE_DASH,
  K64_FE_KNOCKDOWN,    // who hit the ground
  K64_FE_SHOT,         // who fired; a = projectile slot
  K64_FE_SHOT_END,     // a projectile ended at x, y (hit, clash or out)
  K64_FE_THROW,        // who was grabbed
  K64_FE_TECH,         // who escaped a throw
  K64_FE_KO,           // who was knocked out
  K64_FE_PHASE,        // the match phase changed; a = new phase
  K64_FE_USER,         // frame event >= K64_FEV_USER; a = the event id
  K64_FE_SIDESTEP,     // 3D: who stepped; a = 1 into the screen, 0 out
  K64_FE_EVADE,        // 3D: who stepped off a strike (it whiffs); x, y = where it would have hit
  K64_FE_RINGOUT,      // 3D: who was knocked over the ring edge (loses the round)
};
typedef struct { u8 type, who, a, b; s16 x, y; } k64_fev_t;

// Match setup. Zero fields take the defaults in the comments.
typedef struct {
  s16 half;          // half width of the stage, px (240)
  s16 maxsep;        // largest distance between the fighters, px (260: both stay on a 320 px screen)
  s16 start;         // start distance from the centre, px (60)
  u16 round_secs;    // round time in counts (99)
  u16 count_ticks;   // ticks per count (60)
  u8  rounds;        // rounds to win the match (2)
  u8  intro_ticks;   // "ROUND n" phase (90)
  u8  ko_ticks;      // K.O. / time-up phase (200)
  u8  pad;
  // 3D arena (all 0 = the 2D stage above). The line lives on a round ring: see the axis in k64_fight_t.
  s16 ring;          // ring radius, px (0: none, `half` is the stage)
  u8  side_ticks;    // ticks a sidestep lasts (0: no sidestep)
  u8  side_speed;    // its sideways speed, 1/16 px per tick (36)
  u8  side_width;    // px the opponent has to be off a linear strike for it to whiff (12)
  u8  ring_out;      // 1: a fighter launched over the edge loses the round; 0: the edge is a wall
  s16 ring_drop;     // ring-out: height of the ring over the floor outside, px (40)
} k64_fight_cfg_t;

enum { K64_FP_INTRO = 0, K64_FP_FIGHT, K64_FP_KO, K64_FP_TIMEUP, K64_FP_OVER };

// The match.
typedef struct {
  k64_fighter_t f[2];
  k64_fshot_t shot[K64_FIGHT_SHOTS];
  k64_fev_t ev[K64_FIGHT_EVENTS];
  k64_fight_cfg_t cfg;
  u8  nev, phase, round, hitstop;   // events this tick; K64_FP_*; round number from 1; freeze ticks left
  s8  winner;                       // of the last round: 0 / 1, -1 draw
  u8  pad[3];
  u16 pt;                           // ticks in the phase
  s32 timer;                        // ticks left in the round
  u32 tick;
  // 3D axis (constant in a 2D match: dx = 1, dz = 0, lat = 0, half = cfg.half). The line's direction on the
  // floor is the unit vector D = (dx, dz) (Q14); P = (dz, -dx) is "into the screen" for a camera that looks
  // along +P with +x to its right. The line passes at `lat` (1/256 px, along P) from the ring centre and
  // x = 0 is its closest point to the centre: world = x * D + lat * P (k64_fight_world). A sidestep turns
  // D around the opponent. `half` = half length of the line inside the ring, px (what the walls use).
  s16 dx, dz;
  s32 lat;
  s16 half, pad2;
} k64_fight_t;

// CPU opponent state (one per controlled side).
typedef struct {
  u32 rng;
  u8  level;                  // 0 easy .. 3 hard
  u8  wait, hold_t, qn, qi, qt;
  u8  seen, blocking, punished, confirmed;
  u16 hold;                   // relative input being held
  u8  qdir[16], qlen[16];     // macro: numpad digit + ticks
  u16 qbtn[16];
} k64_fai_t;

// Checks a character blob (magic, version, table bounds). Returns false if it is not usable.
bool k64_fight_char_ok(const void *blob, u32 size);

// Starts a match between two character blobs (the same blob twice is a mirror match). cfg may be NULL.
void k64_fight_init(k64_fight_t *m, const void *char0, const void *char1, const k64_fight_cfg_t *cfg);

// One tick (60 Hz): in0 / in1 are the players' absolute input words (K64_FI_* | K64_FB_*).
void k64_fight_tick(k64_fight_t *m, u32 in0, u32 in1);

// The round count shown on the clock (ticks left rounded up to counts).
u32 k64_fight_clock(const k64_fight_t *m);

// Pushes one absolute input word into a ring, turned relative to `face`.
void k64_fight_in_push(k64_fin_t *in, u32 abs_word, int face);

// The ring word `t` ticks ago (0 = newest).
static inline u32 k64_fight_in_at(const k64_fin_t *in, u32 t) { return in->buf[(in->head - t) & (K64_FIGHT_INLEN - 1)]; }

// True when the motion ends at most `grace` ticks before tick `t0` (ticks ago) of the ring.
bool k64_fight_motion(const k64_fin_t *in, const k64_fmotion_t *mo, u32 t0, u32 grace);

// Box of a fighter in line space px (facing applied, origin added). Returns the box through out[4] = x0, y0, x1, y1.
void k64_fight_box(const k64_fighter_t *f, const k64_fbox_t *b, s32 out[4]);

// Hurt / hit / push boxes of the frame the fighter shows: fills out (x0, y0, x1, y1 each) and returns the count
// (kind 0 = hurt, 1 = hit, 2 = push).
u32 k64_fight_boxes(const k64_fighter_t *f, u32 kind, s32 out[][4], u32 max);

// 3D: floor position (1/256 px, ring centre = 0, 0) of line position x (1/256 px). In a 2D match wx = x, wz = 0.
void k64_fight_world(const k64_fight_t *m, s32 x, s32 *wx, s32 *wz);

// Starts the CPU opponent state: level 0 (easy) .. 3 (hard), any seed.
void k64_fight_ai_init(k64_fai_t *ai, u32 level, u32 seed);

// The CPU opponent's absolute input word for `side` this tick (call before k64_fight_tick).
u32 k64_fight_ai(const k64_fight_t *m, u32 side, k64_fai_t *ai);
