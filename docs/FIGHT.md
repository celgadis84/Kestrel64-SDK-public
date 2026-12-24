# Fighting kit

`k64/fight.h` (`src/game/fight.c`) is the logic of a one-on-one fighting game: the input buffer and
the motion parser, the moves as baked data, the fighter state machine, the match (rounds, clock,
hitstop, projectiles) and a CPU opponent. It draws nothing: each tick it leaves the frame id to show
for every fighter and a list of events (hit, block, landing...) for sparks, sounds and screen shake.
Demo: `demos/109_fight`.

## Line space

The kit works in **line space**: `x` is the position along the line that joins the two fighters and
`y` the height over the ground. A 2D game maps `x` straight to the screen; a 3D game places the line
in the world (the axis between the two characters) and puts each fighter at `(x, y)` on it, so the
same data and the same logic serve both. Positions and speeds are 1/256 px (`K64_FIGHT_ONE`) per
tick; boxes are whole pixels from the fighter's origin (feet, centre), `+x` the way it faces.

Everything is integer and depends only on the input words: the same inputs replay the same match
(demo 109 runs its match twice and compares a hash of every tick).

## A match

```c
#include <k64/fight.h>
extern u8 kiro_ft[], bront_ft[];              // FIGHTERS kiro_ft=... in k64_add_rom

static k64_fight_t m;
static k64_fai_t cpu;

k64_fight_init(&m, kiro_ft, bront_ft, NULL);  // NULL: default stage, 99 counts, best of 3
k64_fight_ai_init(&cpu, 2, seed);             // level 0 easy .. 3 hard

// 60 times per second
u32 in0 = pad_word();                         // K64_FI_LEFT.. | K64_FB_LP.. from the controller
u32 in1 = k64_fight_ai(&m, 1, &cpu);          // or a second pad
k64_fight_tick(&m, in0, in1);
for (u32 i = 0; i < m.nev; i++) react(&m.ev[i]);     // sparks, sounds, shake
for (int s = 0; s < 2; s++) draw(m.f[s].sprite, m.f[s].x, m.f[s].y, m.f[s].face, m.f[s].ox, m.f[s].oy);
```

`k64_fight_cfg_t` sets the stage half width, the largest distance between the fighters (so that both
stay on screen), the start distance, the clock, the rounds to win and the lengths of the intro and
K.O. phases. `m.phase` goes `K64_FP_INTRO` → `FIGHT` → `KO` / `TIMEUP` → next round or `OVER`;
`m.round`, `m.winner`, `f->wins` and `k64_fight_clock()` feed the HUD, with `f->health`, `f->trail`
(the delayed value of the red damage bar), `f->meter` and `f->combo`.

## Input

One `u16` per tick and player: four directions + six buttons (LP MP HP LK MK HK). The kit keeps the
last 64 words per player, with the direction stored as a numpad digit relative to the facing
(6 forward, 4 back, 2 down), so a motion is the same on both sides.

| Motion | Digits | Notes |
|---|---|---|
| `qcf` / `qcb` | 236 / 214 | quarter circles |
| `dp` / `rdp` | 623 / 421 | the last step also accepts the diagonal |
| `hcf` / `hcb` | 41236 / 63214 | the diagonals are optional |
| `charge_bf` / `charge_du` | hold 4 then 6 / hold 2 then 8 | charge time in the motion table |
| `dash_f` / `dash_b` | 66 / 44 | built-in dashes use them too |
| `qcf2` / `qcb2` | 236236 / 214214 | supers |

A press stays usable for `K64_FIGHT_BUFFER` ticks (input buffer: a button pressed a little before
the recovery ends still comes out), each motion step has a time window, and a move that starts
spends the buffer so that one press gives one move. Moves are tried in table order, which the baker
sorts by priority: supers, specials (longer motion first), throws, normals. `negedge` moves also
start on the button release; `allbtn` moves need all their buttons together (throws).
`k64_fight_motion()` is public for games with their own commands.

## Character data

A character is one JSON baked by `tools/k64fight.py` (`k64bake.py fight src.json out.k64ft`, or
`FIGHTERS name=file.json` in `k64_add_rom`) into the big-endian layout documented in the header
(`k64_fchar_t` 80 bytes, `k64_fmove_t` 32, `k64_fframe_t` 20, `k64_fbox_t` 8, `k64_fshotdef_t` 16).
The format is in the baker's docstring; in short:

- **Parameters**: health, meter size, walk / dash speeds and lengths, jump squat, jump vector,
  gravity, push boxes (standing, crouching), time on the ground, throw tech window.
- **State animations** (`anims`): idle, walk_f, walk_b, crouch, jump, dash, blocks, hit reactions,
  fall, down, wake, thrown, win, land. Each is a list of frames; a missing one falls back to idle.
- **Moves**: kind (normal, special, super, throw), motion, stance (stand, crouch, air), buttons,
  damage and chip, hitstun / blockstun, hitstop, pushback on hit and on block, flags (`low`, `high`,
  `knockdown`, `launch`, `negedge`, `allbtn`, `antiair`), cancel rules (the kinds of move it cancels
  into on contact), launch vector, juggle cost, meter gain / cost, the projectile it fires and a free
  `sfx` id. The baker derives startup / active / recovery and the reach from the frames.
- **Frames**: sprite, ticks, forward speed, flags (`invul`, `rehit` for multi-hit moves, `setvy` to
  leave the ground, `nothrow`, `knock`: this hit knocks down, `nocancel`: the move cannot cancel while this
  frame shows = the end of the cancel window; a move with no flagged frame cancels from contact to its end), hurt and hit boxes, the push box used,
  an event (`shot` fires the projectile, `release` ends a throw, a number is reported to the game)
  and the sprite offset `ox`, `oy`.
- **Projectiles** (`shots`): sprites, speed, spawn point, box, life, hits.

`sheet` names a big-sprite manifest (`k64/bsprite.h`): sprite names are then the frame file names.

## Rules the kit applies

- **Blocking**: holding back when the hit arrives; `low` moves need a crouching block, `high` moves
  (air attacks) a standing one. Blocked specials do chip damage, which never knocks out.
- **Hitstop** freezes the match for the move's value (inputs keep being read, so buffering works).
- **Pushback** moves the victim; against the stage edge it goes to the attacker instead (strikes
  only). Push boxes keep the fighters apart and nobody walks through the other.
- **Combos**: the counter grows while the victim stays in hitstun; damage scales down from the third
  hit (16, 16, 14, 12, 10, 9, 8, 7, 6, 5 sixteenths). Cancels follow the move's `cancel` mask.
- **Launch / juggle**: a `launch` hit sends the victim up and it can be hit again until
  `K64_FIGHT_JUGGLE` points are spent; `knockdown` leaves it on the ground, then it wakes up
  invulnerable.
- **Throws** connect on a standing, not stunned opponent in range; pressing the throw buttons inside
  the tech window escapes.
- **Projectiles**: up to `K64_FIGHT_SHOTS`; two that meet cancel each other.
- **Meter** grows on hit, on block and when hit; a super costs what its move says.
- **Round end**: K.O. or time up (more health wins, equal is a draw); the winner plays `win`.

## 3D arena: sidestep, tracking moves, ring

The same match runs a 3D fighter: the gameplay stays on the line, and the line turns on the floor.
Everything here is off (and a 2D match is bit-identical) while the `k64_fight_cfg_t` fields are 0.

```c
k64_fight_cfg_t cfg = { .ring = 300, .start = 60, .maxsep = 230,
                        .side_ticks = 16, .side_speed = 36, .side_width = 12,
                        .ring_out = 1, .ring_drop = 40 };
k64_fight_init(&m, a_ft, b_ft, &cfg);
// input: K64_FB_SIDE_IN / K64_FB_SIDE_OUT next to the directions and the six buttons
s32 wx, wz;
k64_fight_world(&m, m.f[0].x, &wx, &wz);     // floor position, 1/256 px, ring centre = origin
```

- **Axis**: `m.dx, m.dz` (Q14 unit vector `D`) is the direction of the line on the floor,
  `P = (dz, -dx)` is "into the screen" for a camera that looks along `+P` with `+x` to its right, and
  `m.lat` is how far the line passes from the ring centre. `world = x * D + lat * P`; `x = 0` is the
  point of the line closest to the centre. Each round starts with `D = (1, 0)`, `lat = 0`.
- **Sidestep** (`side_ticks` > 0): a fresh press of `K64_FB_SIDE_IN` (towards `+P`) or
  `K64_FB_SIDE_OUT` (towards the camera) from the neutral state starts `K64_FST_SIDESTEP` for
  `side_ticks` ticks, with the `side_in` / `side_out` animation. While it lasts the stepper circles
  the opponent at `side_speed` (1/16 px per tick): the axis turns around the opponent's position,
  the distance between the two stays. A stepping fighter cannot block or be thrown.
- **Linear and tracking moves**: while a fighter's move runs, every px the opponent steps aside is
  added to its `miss`. A strike (or a projectile) that would connect on the line whiffs when
  `|miss|` is over `side_width` px: the event `K64_FE_EVADE` fires once and the evader's `n_evade`
  counts it. Moves with the `track` flag (`K64_FMF_TRACK`: sweeps, round kicks) never lose their aim,
  so they are the answer to a sidestep. `f->miss` also tells the game how far to turn the attacker
  off the axis (`atan(miss / distance)`), so that the whiff shows.
- **Ring** (`ring` > 0): the stage is a circle of that radius; the walls of the line are where it
  crosses the circle (`m.half`, recomputed every tick), so the room behind a fighter depends on where
  the line sits. With `ring_out = 0` the edge is a wall like the 2D stage's. With `ring_out = 1` a
  fighter in control still stops at the edge, but one **launched** over it (knockdown, launcher, air
  hit) falls outside: `K64_FST_RINGOUT`, event `K64_FE_RINGOUT`, the round is lost like a knockout
  and the fighter drops to `y = -ring_drop` px (the floor outside the ring) and stays down.
- **CPU opponent**: steps off linear strikes that are still starting up and off projectiles (by
  level), circles now and then at mid range, and prefers a tracking move while the opponent steps.

`f->n_side` counts the sidesteps done.

## CPU opponent

`k64_fight_ai()` returns an input word like a player's, so it uses the same parser and the same
moves: it reads the character's own move table (reach, startup, flags) to choose. By distance it
throws projectiles, walks or dashes in, pokes, sweeps, throws or jumps in; it blocks (high or low),
answers jump-ins with `antiair` moves, punishes a blocked or whiffed move, confirms a hit into a
special or a super. The four levels change how often each of those reactions happens. With both
sides on the CPU it is an autopilot for tests and attract modes.

## Demo 109

Two original characters built procedurally (`demos/common/sprfight.py`: a 2D skeleton posed with IK
and shaded by `sprgen.py`; the same poses give the hurt and hit boxes of the fighter JSON), a four
layer stage, sparks and dust from the event list. It first runs a whole match without drawing,
twice, and prints the counters, the cost per tick and `[109] fight PASS`.
