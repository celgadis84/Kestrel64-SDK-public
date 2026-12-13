# Bullet-pattern kit (`k64/bullets.h`, demo 107)

A bullet hell on one k2d batch: a fixed pool of up to 1024 bullets, emitters with baked patterns (ring,
spiral, aimed fan, sine stream, laser-like stream), timing scripts, one update pass (move + curve + cull +
collision) and a draw that appends k2d sprite records. Sources: `include/k64/bullets.h`,
`src/game/bullets.c`, demo `demos/107_bullets` (`make_assets.py` makes the procedural atlas, PNG committed).

## Space and units

Screen pixels, y down. Angles are turns / 65536 (`u16`), 0 = down, 16384 = right, 32768 = up, 49152 = left;
the direction of angle `a` is `(sin a, cos a)`. Speeds are px / s, `k64_bul_update(p, dt)` takes seconds.

## Pool

`k64_bul_t` holds two dense sets (`set[0]` player, `set[1]` hostile, any team != 0), each an array of 24-byte records
`{x, y, vx, vy, die, birth, turn, type, flags}` in `[0, n)`: a dead bullet is swapped out by the last one, so the update walks only
live bullets. Everything is integer: positions Q16 px, velocities Q16 px per tick of the pool's dt (a dt change rescales them),
turn Q19 rad per tick. Life is a `die` tick (mod 65536, equality check, no per-bullet age counter). Direction (sin / cos) comes from a
2048-step Q15 LUT at spawn only, the per-bullet path has no float op, no divide and no call. The cull rectangle is clamped to
[-250, 570] and tested as one unsigned range per axis. The cap is per set and the total pool is capped too.

## Collision

* Hostile bullets x the ship: one circle test inline in the update pass (`k64_bul_set_hitbox(x, y, r, graze_r)`;
  `r < 0` = invulnerable). A coarse square bound skips the multiply for far bullets. `hits`, `grazes` count.
* Player bullets x enemies: `k64_bul_targets_begin`, `k64_bul_target_add(x, y, r)` per enemy, then the update
  walks a 32 px grid (10 x 8 cells, node lists); results in `tgt_dmg[]` / `tgt_hits[]`. The shared
  `col/hash.h` is not used because it needs radius <= cell / 2 (bosses do not fit).
* `k64_bul_clear(mask, x, y, r)`: bombs (`r < 0` = the whole team).

## Draw

`k64_bul_draw(p, team, out, n, max, ox, oy)` appends one 16-byte k2d record per bullet to the batch
(`k64_kgfx_sprites_t.spr[]`, `K64_SPR_COLOR` palette tint per type): per type and frame the record words are
precomputed, so a bullet costs x, y plus three `u32` stores. Hostile bullets last (on top). One batch,
`k64_k2d_sprites`, the RSP builds the texrects.

## Numbers (kestrel64, demo 107, CPU only, no cache cost model)

| bullets live | update us (before -> now) | draw us (before -> now) |
|---|---|---|
| ~170 | 112 -> ~100 | 107 -> ~70 |
| ~540 | 531 -> 300-340 | 524 -> 210-255 |

That is ~0.6 us per bullet in update (was ~1.0) and ~0.43 us in draw (was ~1.0). The 0.3 us target is not reached: update includes
the emitters, scripts and spawns (about 25 bullets per tick) and the target grid for player bullets, draw is 1 record of 4 words
per bullet (the 64-bit store of words 2-3 and the template lookup are already minimal). The demo runs 3 script runners + the ship's
emitter; the unit self-test checks ring balance, aimed fan, hitbox and target-grid results against brute force, scripts and `clear`.

## XBUS / RSP-simulated bullets: does it pay off?

Decision: the existing k2d batch path stays (CPU fills 16-byte records, the RSP builds texrects). XBUS is
not built. Reasoning with the numbers above:

* RDRAM traffic of the current path: 16 B / bullet draw record (9.7 KB for 608 bullets per frame, one DMA
  to DMEM in k2d chunks). The state (24 B / bullet) never leaves the CPU side.
* An RSP bullet sim keeps x, y, vx, vy in DMEM (8 lanes per vector op); capacity is the issue: 1024 bullets
  x 16 B of state is 16 KB and DMEM is 4 KB, so state streams from RDRAM both ways (read + write = 32 B
  per bullet per frame, more than the 16 B record it would save), and the hitbox and target tests plus
  spawns (pattern emitters, scripts) need the CPU anyway. The XBUS ring would carry the RDP texrects from
  DMEM to the RDP, but the k2d path already builds them on the RSP and the RDP reads its list from RDRAM.
* What it would save is the ~1 ms of CPU per 500 bullets. Re-evaluated with the new numbers (~0.55 ms per 500 bullets, i.e. 1.1 us per bullet for both phases): the saving is smaller still, so it is worth it only for well over 2000 bullets
  (above the 1024 cap) or when the CPU budget is gone (3D game plus bullets). The cheaper step (an integer pool, 24 B per
  bullet) is done and took update + draw from ~1 ms to ~0.55 ms per 500 bullets.

So: no for 500-1000 bullets; revisit if a preset needs far more than the pool.
