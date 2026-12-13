# Demo 103 — TPS showcase

Status 2026-10-26: done (`main.c`, self-test PASS 46 checks; docs/WORKPLAN.md 5c).

Type: single-player skirmish against 6 AI soldiers in a town square at dusk, third person over
the shoulder. Derived from demo 102 (same soldiers, AI, audio, glows, chunks, colmesh); the FPS
weapon pass is gone, the player is a visible skinned soldier.

## Build / run

```sh
export PATH=$MSYS2_ROOT/clang64/bin:$PATH   # Windows: MSYS2 install dir
cmake -S . -B build-nologo && ninja -C build-nologo demos/103_tps/103_tps.z64
LOG_LINES=200 timeout 590 sh tools/run_kestrel.sh build-nologo/demos/103_tps/103_tps.z64 <scratch>/tps.png 150000000
```
Expect `[103] self-test PASS`. `START_HOUR` (default 17) moves the boot time; the first-frame
check (hero pixels, square pixels) runs only by day.

## Assets
- Textures from ../60_assets (paving, concrete as plaster, brick, roof_tiles, grass, bark,
  leaves rgba16 no mips: cutout + two-sided) and ../102_fps (crate, metal).
- `soldier.glb` from ../102_fps. `hero.glb` = `python ../102_fps/make_soldier.py --hero
  ../103_tps/hero.glb` (same rig and clips, navy jacket, grey trousers, red pack). Baked as
  symbol `hero_glb` (the C variable `hero` is the player's enemy_t).

## Map (square x/z -36..36, centre fountain)
- Paving 8x8 tiles of 12 m (collision 4x4 of 24 m), grass ring, skyline 75-125 m out.
- House rows 8 m deep on the four sides (fronts at +-36), 7-11 m wide, 6.5 / 9.5 m high, gable
  roofs; plaster in five tints or brick every third. Fronts: plinth, door, framed windows,
  shutters upstairs; 40 random windows store a glow for night.
- North: church x -8..8 (12 m, gable along z, door, rose window) + bell tower x 8..13 (19 m,
  clock, belfry); three steps 0.15 m each out to z -33.5.
- Fountain basin r 3.2 / column / bowl, water disc, spray particles. Four market stalls at
  x +-31 (crate table, fruit, posts, striped awning). Eight trees, three parked sedans (z 31.5),
  four concrete barriers, three sandbag walls, crates, six explosive barrels, eight lamps with
  light pools.
- Chunks: 4x4 cells of 24 m over +-48 + 8 outer sectors (24), drawn material by material.

## Player / camera
- Stick moves relative to the camera (full tilt runs 5.2 m/s, else 2.4; aiming walks), C
  buttons orbit, R aims, Z fires, A jumps, B reloads, D-pad time / weather, START autopilot.
- Hero faces the camera yaw while aiming or 0.6 s after a shot, else turns to the move
  direction (12 rad/s). Clips idle / walk / run / aim / aimwalk / die, walk and run rate scaled
  by speed.
- `k64/cam/tps.h`: dist 3.6 -> 2.0, shoulder 0.45 -> 0.65, fov 65 -> 48 deg with the aim blend;
  pitch_max 35 deg; pull-in by colmesh ray.
- Shot: camera ray through the (spread) crosshair from the hero's depth on gives the aim point;
  the muzzle ray to it decides the hit (corners block), tracer from the muzzle. Firing only when
  the hero faces within 20 deg of the camera.

## Self-test
Colmesh built, caps, church steps climb (y > 0.4 before z -36), house front stops the player at
z 35..36, ground / wall rays, house blocks LOS and the square does not, camera pull-in in front
of a wall, hit spheres, soldier + hero clips, scale, gun sound; first frame: navy hero pixels
in the middle, square drawn at the bottom.
