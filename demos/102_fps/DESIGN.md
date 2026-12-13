# Demo 102 — FPS showcase (work in progress)

Status 2026-10-26: done (`main.c`, self-test PASS 34 checks; docs/WORKPLAN.md 5c). Deviations
from this plan: stairs collide as one ramp (not per-step boxes: grid-cell gather limit); 21
steps of 0.2 m.

Type: single-player skirmish against 6 AI soldiers in a walled container yard + warehouse
(not deathmatch, not split screen). Autopilot attract mode until the pad is touched.

## Build / run

```sh
export PATH=$MSYS2_ROOT/clang64/bin:$PATH   # Windows: MSYS2 install dir
cmake -S . -B build-nologo && ninja -C build-nologo demos/102_fps/102_fps.z64
LOG_LINES=400 timeout 590 sh tools/run_kestrel.sh build-nologo/demos/102_fps/102_fps.z64 <scratch>/fps.png 500000000
```
Expect `[102] self-test PASS`. Then update docs/WORKPLAN.md 5c, commit, push origin compat/demos.

## Assets
- Textures (CMakeLists): t_asphalt, t_concrete, t_brick, t_roof, t_grass (../60_assets, rgba16+mips),
  t_crate, t_metal (rgba16+mips), t_fence, t_hazard (rgba16; hazard is 32x8, rest 32x32).
  `make_textures.py` regenerates assets/*.png.
- `soldier.glb` from `make_soldier.py`, baked `--materials` (flat batches, vertex colours).
  Joints: 0 hips, 1 spine, 2 head (bind y 1.50), 3 arm_l, 4 fore_l, 5 arm_r, 6 fore_r, 7-10 legs.
  Clips (30 fps, n = dur*30+1, last = first): idle 2.0, walk 1.0, run .6, aim 1.0, aimwalk 1.0,
  hit .4, die 1.2 (hold last frame). Faces +z, +x is its left.
  Muzzle: joint 6 origin + normalize(joint 6 y axis) * (-0.88 * upm) (bind: fore_r pivot y 1.16,
  muzzle y 0.28). `upm = k64_model_joint(m,2)->m[3][1] / 1.50` after pose_clip(idle, 0).
  World matrix: basis(feet, ax = cross(up,f), up, az = f) * scale(1/upm), f = (sin a, 0, -cos a).
  Each enemy: own 16-aligned HEAP copy of the blob (`__builtin_memcpy`, writeback) then
  `k64_model_load` (patches in place). Fog: matmode_default, om = K64_OM_2C_FOG_SHADE|K64_OM_ZBUF,
  cc_flat = K64_CC_2C_SHADE, set_matmode. prepare() writes back itself; draw leaves its own
  matrix + lights loaded (reload world mtx/lights after).

## Precision scheme
- World: UNIT 32, `mvp_fixed(viewproj, model)` applies scale(1/UNIT); w and fog in metres.
  NEAR .2 FAR 200, FOG 60..190, W 320 H 240.
- Enemies: CS = 16: prepare with viewproj * CS (all 16 entries), viewport `vp_u` wnorm(NEAR*CS,
  FAR*CS), fog(fog0*CS, fog1*CS); restore `vp` + fog after. Same Z as world.
- Gun: geo unit GU 1024, view-space metres, mvp = SG * Pg * T(offset) * Rx(kick) * S(1/GU), SG 256,
  Pg = perspective(60 deg, ar, .03, 4), viewport `vp_g` wnorm(.03*SG, 4*SG). Lit flat mat, no fog;
  lights_set(&lt_gun, lt, 2, amb, &gm), gm = inverse_affine(vmx) * T * R * S.
  Before the gun: raw RDP Z clear (static u64[], rebuilt per frame since fb alternates):
  sync_pipe, color_image(zbuf), other_modes(FILL), fill_color(0xFFFCFFFC),
  fill_rect(80*4, 96*4, 319*4, 239*4), sync_pipe, color_image(fb->pixels); `k64_kgfx_rdp`.
  After kgfx_wait call `k64_rmode_forget()` (CPU fill colour cache goes stale).
- Muzzle flash: world position (camera space -> inverse_affine(vmx)), separate glow batch drawn
  last with viewport vp, mtx_world, depth false.
- Hip offset (.13,-.085,-.40), ADS (0,-.047,-.32): hands land in x 160-320, y 140-240.
  Gun parts (m): receiver x+-.025 y[-.03,.035] z[-.18,.12]; barrel to z -.62; handguard
  z[-.42,-.18]; magazine y[-.17,-.03] z[-.12,-.05]; grip; stock z[.12,.34]; sights; skin hands
  (grip z .02..10, handguard z -.34..-.24) with camo sleeves. Bob from cam._bob (radians), sway,
  kick, reload dip.

## Map (metres, arena +-40)
- Chunks: inside +-40 a 4x4 grid of 20 m (iz*4+ix), outside 8 angular sectors (16+s): 24.
  Build runs once per chunk with `cur_chunk`; emitters only emit objects whose centre is in it
  (collision too, so each object once). quad/wbox/wcyl call grow(). chunk_q[M][25]; draw merges
  runs of visible chunks per material.
- Materials: ASPH, CONC, BRICK, ROOF, GRASS, CRATE, METAL, FENCE (CUTOUT|TWO), HAZARD, SOLID
  (flat), POOL (ADD|UNLIT glow.pool); decals XLU|ZREAD|UNLIT; barrel mat; gun mat.
- Asphalt 10 m tiles +-40 (collision 20 m quads); grass 40 m tiles to +-160 minus inner;
  skyline dark boxes 90-150 m.
- Perimeter: concrete walls h4 t.4 in <=10 m pieces N/S/W; east fence h3 at x 40, posts every
  4 m, collision quad facing -x.
- Warehouse x[-30,0] z[-36,-14]: metal walls h8 t.3; east door z[-26,-23.5] h2.6; south door
  x[-18,-12] h5; lintels; roof y 8..8.3; concrete floor y .05 (collision); pillars (-20,-25),
  (-10,-25) .5 wide with hazard band y .6..1.2; trusses x -24/-15/-6 y 7.2-7.6; catwalk y 4..4.2
  x[-29.7,-8] z[-35.7,-32.5], railing z -32.5 (invisible collision y 4.2..5.2); stairs i 0..14:
  x[-8+.4i, -8+.4(i+1)] top 4.2-(i+1)*.2625 z[-35.7,-33.7]; crates (-28,-22) (-28,-20.6)+stack,
  (-7,-20) (-7,-21.3); 6 lights x -24/-15/-6 z -30/-20 y 7.6 (glow + pool .35+.5*lamp_k).
- Containers 6x2.6x2.4 metal tinted: red (10,-30) along x + blue stacked; green (22,-30) x;
  blue (33,-12) z; orange (-20,8) x; red (-26,20) z + green stacked; green (14,14) z; blue (20,28) x.
- Crates 1.2 m: (3,-6) (4.3,-6) stack (3.6,-6); (-6,24); (26,-2) (27.3,-2); (-12,-11).
- Brick office x[26,34] z[18,24] h3, gable roof h1.5 ov .3.
- Lamps (-6,-6) (18,-6) (-6,20) (18,20) (34,0) (-36,-6): pole r.1 h6, arm, glow, ADD pool 6 m y .06.
- Barrels (one cyl geo, 8 sides, per-barrel mtx): (2,-10) (2.8,-10.6) (-4,10) (12,22)
  (-22,-15.5) (28,-4). 2 hits -> explode 5 m (enemy 150, player 80 falloff), chain .15 s,
  particles, shake, boom; respawn 25 s.

## AI (6 enemies, routes [0,0,1,2,3,4], all checked collision-free)
R0 (6,-20)(30,-20)(30,4)(6,4); R1 (-10,4)(-30,4)(-30,30)(-10,30); R2 (-26,-17)(-4,-17)(-4,-28)
(-26,-28); R3 (8,34)(37,34)(37,10)(8,10); R4 (-34,-8)(-8,-8)(-8,0)(-34,0). Ground y by ray down.
- PATROL walk 1.4 m/s. COMBAT on LOS (colmesh ray eye->eye), 120 deg cone, <= 30 m: > 14 m keep
  route with aimwalk facing player, else stand aim; bursts 3 x .12 s, pause 1-1.5 s; hit chance
  clamp(.6 - d*.012 - .15*moving), damage 8. SEARCH 4 s facing last seen -> PATROL. HIT .4 s.
  DIE hold, respawn 8 s later when out of view. Clip cross-fade .2 s, turn-rate limit, STAR muzzle.
  Player pushed out of enemy circles r .4.

## Player
Spawn (0,0,36) yaw 0; mover r .35 h 1.75; speed 4.5, strafe 3.5, gravity -20, jump 6.
stick y move, stick x turn, C-l/r strafe, C-u/d look, Z fire 10/s, R aim (fov 70->45), A jump,
B reload, D-pad l/r time, D-pad up weather, START autopilot. Mag 30 / reserve 210, health 100,
regen after 4 s, respawn 3 s. Hitscan 120 m: spread hip 1.2, ADS .3, +.8 moving, + bloom (deg);
recoil +.6 deg pitch with recovery. Targets: head sphere feet+1.62 r .14 (100), body spheres
r .28 at .45/.75/1.05/1.3 (34), barrels; nearest of world/enemy/barrel. FX: sparks, dust,
48 decals (.12 m, +.01 along normal), tracers.
Autopilot route (0,30)(0,4)(16,-8)(-15,-8)(-15,-24)(-15,-8)(0,4); engages enemies <= 30 m
within +-60 deg, fires under 3 deg error, reloads empty; any input disables ("DEMO - take the pad").

## Audio (RATE 22050, FRAMES 1104)
Voices V_SHOT0/1, V_ESHOT0/1 (panned), V_STEP, V_CLICK, V_BOOM, V_WIND, V_RAIN, V_BLIP, V_HURT.
Samples: shot ~5500, step 1300, click 300, boom 22000, noise 4096, blip 1100 (1800 Hz), hurt 3300.

## Multiplayer (k64/split.h, docs/SPLIT.md)
`player_t pl[4]` (mover, camera, body = `enemy_t` posed from the view, weapon state,
kills / deaths). Combatant ids: 0-3 players, 4.. soldiers (`ENT(k)`); `hostile(a, b)` = any
two in deathmatch, players vs soldiers otherwise. START menu (`game_menu`) edits a copy and
`game_start` applies it: layout, viewports, spawns (`spawn_xz`, farthest from the living
for respawns). SOLO = original patrol. DEATHMATCH: `nbots` soldiers (0-6) fight everyone,
nearest visible hostile, respawn after 4 s (players 3 s); first to `DM_FRAGS` (10) wins, banner 6 s,
restart. HORDE: wave n = n + players soldiers (capped to NENEMY), hp +15 per wave, break
of 3 / 5 s; a downed player waits for the wave to end; all down = game over (6 s, restart).
Bots in DM / horde move on the colmesh (`enemy_t.mv`), detour sideways when stuck.
Drawing: one kgfx list per view (`draw(v, ...)`), scissor + viewport per view, rain box
follows the view, flare / motion blur 1P only. HUD per view (`hud_rects` / `hud_text`),
3GRID panel (`panel_draw`: map from the collision boxes, or sorted scores).

## HUD / self-test
HUD: crosshair (gap from spread), hit marker, health bar, ammo, kills, red damage flash, 48x48
radar rotated by yaw, lines "kestrel64-sdk  102 fps  PASS", time/weather, "q cpu rsp".
CPU checks: colmesh built; stairs climb to catwalk (y > 4); south wall stops mover; ground and
wall rays; LOS blocked by warehouse wall (x -25); head/body hit on a fake enemy; all clips found;
upm sane; audio level; no geo full; every split layout tiles the screen (views + panel area
= W*H), 3GRID has a panel and 3TOP has none. Frame 0: > 40 skin pixels (r>g>b) in x 160-320 y 140-240;
most of x 20-140 y 150-230 differs from the clear colour (1P only).

## Perf (2026-11-27, kestrel64 HW model, no CACHECOST, 70 s attract run)

Per-unit average (heavy frame): cpu 3.5 ms, rsp_wait 16.8 ms, rdp 20.9 ms (35.7 ms at spawn
looking across the yard), 35.4 fps. Bottleneck is the RDP: per-scanline cost of ~2500 small
Z triangles. RDP share by section (skip test): baked level world 8.3 ms, gun 4.2, soldiers 3.8,
sky 1.45, chunks 1.4, props 0.95, decals 0.6. The level PVS does not cull (open yard: 70 of
72 sectors seen; 5 m cells: 243 of 271), so finer cells don't help.
Soldier LOD switch tightened 12/30 m -> 7/16 m: rdp 19.5 ms avg, 28.7 max, 35.7 fps.
Round 2: ground materials (asphalt, conc_floor: flat, never overlapping) drawn first with Z
written but not compared (`k64_world_set_base`, world opaque pass before the chunks):
rdp 18.9 avg / 28.3 max. Guns from a baked LOD (`--lods 350`, 404-426 tris, pistol 250):
rdp 18.5 avg / 27.1 max, 38.9 fps. Gun without Z left out: it covers itself (stock, rail, mag).
