# Demo 104 — open city showcase

Status 2026-10-26: done (`main.c`, self-test PASS 56 checks; docs/WORKPLAN.md 5c).

Type: GTA-style open city. Walk (third person), take any car, drive in traffic. Last of the
1xx showcase demos; uses the showcase layer (`../common/showcase.h`: L = graphics options).

## Build / run

```sh
export PATH=$MSYS2_ROOT/clang64/bin:$PATH   # Windows: MSYS2 install dir
cmake -S . -B build-nologo && ninja -C build-nologo demos/104_city/104_city.z64
LOG_LINES=400 timeout 590 sh tools/run_kestrel.sh build-nologo/demos/104_city/104_city.z64 <scratch>/city.png 600000000
```
Expect `[104] self-test PASS`. `START_HOUR` (default 17) moves the boot time; the first-frame
pixel check runs only by day. The log prints position, mode, speed and timings every 64 frames.

## Assets
- Textures from ../60_assets (asphalt, paving, concrete, grass, facade, facade_glass, brick,
  roof_flat, bark, leaves rgba16 no mips: cutout + two-sided). Cars and wheels are untextured.
- `soldier.glb` (../102_fps) for pedestrians, `hero.glb` (../103_tps) for the player.

## Map
- Streets at `rc(i) = -120 + 48 i` (i = 0..5) both ways, carriageway +-6 m, lanes at +3 m to
  the right of travel, centre line strips. Blocks centred at `-96 + 48 i`, +-18 m, raised
  0.12 m (`ground_h`), buildings within +-15 m.
- Block kinds: (2,2) plaza (fountain, benches, trees), (1,3) / (3,1) parks (grass, 9 trees),
  four tower blocks (glass 40-60 m on a 4 m podium), the rest four plastered / brick buildings
  8-30 m with parapets and flat roofs; 64 random windows glow at night.
- 2 lamps per block (corners at +-17.2), traffic light pole at the NE corner of each inner
  crossing (1..4 x 1..4), barriers at +-129, grass to +-224, 16 skyline towers 175-205 m out.
- Built per chunk (25 blocks + 8 outer sectors) with frustum culling; one more pass collects
  the collision boxes (`k64_city_build`, cell 16 m).

## Traffic
- Segment = (node, direction) + next direction (60 % straight, 20 % left / right, inside the
  grid, no U-turn). Look-ahead point 9 m down the lane until 36 m in, then a waypoint 8 m into
  the next street; switch segment when past the crossing.
- Speed 11 m/s, 5 in turns; red / amber stops at 38.5 m; gap of 6 m to a car (or the walker)
  ahead in the lane. Stuck: back off 1.5 s steering the other way; AI cars respawn > 60 m
  from the player after 9 s or when flipped.
- Lights: 20 s cycle, N-S green 0-8, amber 8-10, E-W green 10-18, amber 18-20.

## Player
- On foot: stick moves camera relative, C buttons orbit, `k64_city_sphere_push` keeps out of
  boxes. B takes the nearest car within 3 m. Driving: stick steer, A throttle, Z brake /
  reverse, R handbrake, C-down horn, B gets out (below 3 m/s) to the left (right if blocked).
- Autopilot (START, on at boot): walk to the nearest car, drive 40 s with the traffic AI, get
  out, walk 15 s, again.

## Decals
`k64/fx/decal.h`: blob shadows under cars (body size, along the heading) and people, alpha
from day light and fog, rebuilt each frame within 90 / 60 m; skid trails from the rear wheels
(slip > 4 m/s, handbrake above 5 m/s, hard brake above 9 m/s), 384-quad ring fading over 20 s.
`k64/fx/ribbon.h`: tail-light streaks (0.3 s, additive) behind cars above 6 m/s at night.
Fountain water: 32x32 I8 ripple generated at boot, scrolled with `k64_mat_scroll`.

## Audio
Engine of the driven car (saw + pulse, pitch from speed), engine of the nearest other car,
horn, crashes, steps, wind / rain by weather. RSP mixer.

## Self-test
City grid built, geometry / boxes not full, 50 lamps; street / pavement / wall rays; a car
settles on four wheels and pulls away straight; hash pairs; light cycle; chase camera pulled in
by a wall; soldier clips and scale; engine level; decal ring / trail / fade; ribbon points / facing / expiry; material scroll words; city pixels in
the first frame.
