# Work plan (agreed 2026-10-23)

Order, one item at a time (shared build dir), each with a targeted test and its own commit:

1. **SDK CPU-side gaps** — ~~USB debug~~ (done, `k64/usb.h`, demo 39), ~~multi-material + large textures~~ (done, `--materials`, demo 40). Done: math/frustum/
   mtxstack (fa45326), multi-clip animation (12e5083), baker mipmaps (f2217f9), heap + minimal
   libc (a7a824e), ROM audio streams (ff2cfb8), sprites flip/scale/rotate (4e7ffd2).
1a. **Cheap RDP modes for geometry** (core done: `k64/rdpmode.h`, demos 41 + 42, measurements in `docs/RDP-MODES.md`; high-res texture modes done: SUB/DETAIL/CI4 regions/LUM, `docs/TEXTURE-HQ.md`, demo 41 pages 6-11, showcase demo 67_hqtex (part 1 + part 2 = result vs half-res); open: HW calibration, skip-Z-clear layering) — verify what FILL/COPY do with triangles (MiSTer
   RDP VHDL as oracle; ask the kestrel64 session if the emulator differs). FILL triangles hang
   the RDP on HW (2026-10-24, f452c72): flat colour is now 1-cycle + PRIM (`K64_RM_FLAT`);
   FILL only for rectangles. Idea kept for later: find triangle sizes/shapes where FILL is safe
   (~4x fill rate; start with one big triangle on HW). Layered scenes (far = FILL/COPY, near =
   1-cycle + Z, skip Z clear where covered), COPY for backgrounds/HUD/unscaled sprites, mode
   chosen per object by distance/screen size and batched by mode. Demos: `41_rdpmodes` (same
   mesh in FILL / COPY / 1-cycle gouraud / 1-cycle tex / 2-cycle, HUD with CPU/RSP/RDP µs) and
   `42_stress` (pad: A/B add/remove models, D-pad shape, L/R RDP mode incl. mixed, Z freeze; HUD
   with model count, tris/frame, fps, CPU/RSP/RDP µs).
   Plus high-res texture modes from `docs/TEXTURE-HQ.md` (subtractive I4+colour, detail-path,
   detail/sharpen, CI4 per-region palettes, luminance x vertex/material colour), shown in 41.
1b. **Audio** (`docs/AUDIO-REVIEW.md`) — ~~stereo streams, RSP-decoded stream VADPCM (per-stream
   CPU/RSP choice), stream preload + seek points~~ done (demo 43_audio, `docs/AUDIO.md` Streams).
   Later, after SDF: XM tracker, Opus/CELT. Open: stereo waveforms in the mixer (not streams),
   RSP stream refill pipelining (decode of chunk N while the DMA of N+1 runs).
2. **kgfx microcode gaps** — point lights, RSP matrix stack, interleaved VTX, reschedule triangle
   setup (59% of RSP time in 17_culling). Use `tools/rsp_sched.mjs` (RSPL scheduler) and
   `KESTREL_RSP_TIMING=1`; keep output bit-identical unless the change is meant to alter it.
   Also RSP paths for bulk work, selectable vs the CPU path (RSP is often the 3D bottleneck,
   the CPU is often idle): sprite batch overlay (sprite list → RDP rects/tris, like PARTICLES),
   optional bone-pose nlerp on RSP for crowds. Few-object/decision-heavy work stays on CPU.
   Progress 2026-10-23 (KGFX.md "Interleaved vertex pairs"): interleaved VTX done
   (`k64_kgfx_vtx_ilv`, 04_rsp self-test; compat not wired yet); triangle setup re-scheduled,
   -0.56% RSP on 17_culling, scheduler finds no stalls left (the rest is scalar work).
   Progress 2026-10-24 (KGFX.md "Point lights", "Matrix stack"): RSP matrix stack done
   (COLD overlay with GEOMMODE, VIEWPORT sub-ops, 04_rsp) and point lights done (PLIGHT
   overlay, 4 per object, bit exact vs CPU model in 04_rsp, demo 44_lights); unused paths
   bit-identical, RSP within ±0.4%. IMEM 80 B free. Open: compat wiring of both.
   Progress 2026-10-24 (KGFX.md "Sprite batches"): RSP sprite batch overlay done (SPRITES, 712 B,
   ~96 RSP cycles/sprite vs ~2.2 us CPU; bit-identical to the CPU path in 04_rsp, demo 46_sprites).
   IMEM resident +16 B (64 B free). COPY mode and rotation done 2026-10-26 (K64_SPR_COPY, K64_SPR_ROT).
3. **SDF 2D** — distance-field fonts and shapes: RDP bilinear + alpha threshold, outline,
   shadow, glow; baker tool for SDF atlases.
   Progress 2026-10-24 (SDF.md): baker (k64sdf.py, own numpy EDT), runtime sdf.h (HARD 1-cycle
   opaque compare, SMOOTH/SHARP/SOFT/GLOW blended; outline, shadow, glow as extra passes),
   RSP sprite batch path bit-identical to CPU, demo 47_sdf with self-check. Open: cross-sheet
   pass ordering, rotation, hardware timings.
4. **SDF 3D meshing** — RSP evaluates an SDF scene (spheres, boxes, capsules, smooth union
   `smin` for the clay look) on a grid and emits triangles (surface nets / marching cubes) into
   kgfx: full resolution, normal lighting/texturing, real-time deformation.
   Done 2026-10-24 (SDF3D.md): microcode ksdf (field + surface nets, 2.6 KB), `k64/sdf3d.h`,
   bit-exact CPU reference, demo 48_sdf3d with RSP==CPU self-test. 24x16x24 / 7 prims: 20.5 ms
   RSP (field phase dominates; speed-ups listed in SDF3D.md for 5b). 5b: -31.4% modelled RSP (incl. RSPL pass)
   cycles, bit-exact (SDF3D.md "Optimisation").
5. **SDF raymarcher** — RSP overlay, 8 pixels per vector op, low resolution (80x60-160x120)
   scaled up; few primitives; effects and backgrounds.
   Done 2026-10-24 (SDF3D.md "Raymarcher"): microcode ksdfr (1.4 KB), `k64_sdf3_ray_*`,
   bit-exact CPU reference, demo 49_sdfray with RSP==CPU image self-test. 80x60 / 7 prims /
   20 steps: 99 ms RSP, 42 ms after 5b (exact early stop + per-group primitive culling),
   then -16.8% modelled RSP at instruction level incl. RSPL pass (SDF3D.md).
   SDF 3D (items 4-5) is for occasional use, so it stays out of kgfx entirely: its own RSP
   microcode (decided 2026-10-23; full 4 KB IMEM + DMEM, own overlays if needed), run as a
   separate RSP task between kgfx tasks. Meshing writes a vertex + triangle buffer to RDRAM
   that a normal kgfx list then draws; the raymarcher writes a small texture that the RDP
   scales up. Zero IMEM cost for games that don't use it. SDF 2D (item 3) needs no microcode.
5a. **Later-generation effects** (agreed 2026-10-23) — cel shading, outline (inverted hull,
   1-cycle PRIM hull, not FILL: FILL triangles hang on HW) and fresnel/rim come with compat step 8 (vertex FX). New here:
   emboss bump mapping (2-cycle `height(uv) - height(uv + light offset)`, offset per vertex on
   RSP, same subtractive combiner as the HQ textures); palette lighting (CI texture of quantised
   normal indices, the TLUT recomputed per frame with N.L + specular for the current light =
   per-pixel diffuse/specular); projected texture shadows; then a separate post-process RSP
   microcode (colour LUT grading, bloom, Z-edge outlines, cheap DOF; motion blur via alpha
   blend of the previous frame). Not possible: dot3 normal maps, shadow volumes/maps.
   **Done 2026-10-26:** emboss as a material (`k64_mat_init_emboss` / `k64_mat_emboss_draw`,
   textured RGBA32 variant), on brick / concrete / plaster walls of 102 and 103 (`SC_BUMP`).
   **Done 2026-10-24:** emboss (docs/EMBOSS.md, demo 50, ~83k RDP clk), palette lighting
   (docs/PALLIGHT.md, demo 51, ~450 µs per TLUT), projected shadows (docs/SHADOW.md, demo 52,
   shadow pass ~1.4 ms), kpost post-process microcode (docs/POST.md, demo 53: copy 6.6 ms,
   grade 9.0, curve 9.6, edge 10.7, DOF 16.8, bloom 13.0, all ~32 ms; RSP == CPU bit-exact).
   No LUT (no RSP gather): 3×4 colour matrix + per-channel cubic tone curve instead.
   5b: kpost -31.9% modelled RSP cycles incl. RSPL pass, bit-exact (POST.md "Optimisation"); pallight
   461 -> 243 us per palette, bit-exact (PALLIGHT.md); shadow demo frame -11.7% by recording
   the main pass during the shadow task (SHADOW.md); kvid -51.0% modelled RSP cycles,
   bit-exact, RSPL pass done (VIDEO.md "Optimisation").
   **Second batch** (asked 2026-10-26, "all the post effects the N64 allows"). Already there:
   motion trails (kpost MIX with the previous frame), lens flare with z-buffer occlusion
   (`fx/flare.h`), emboss pseudo-bump (real dot3 bump mapping is not possible on the RDP).
   Done 2026-10-26: heat-haze / shockwave distortion (`fx/distort.h`, demo 64: cells drawn back
   through TMEM with per-cell offsets, copy mode for whole pixels, in place; POST.md
   "Distortion"); render-to-texture planar reflections (`fx/mirror.h`, demo 65: mirrored
   camera into a small image, laid on the plane with screen-linear UVs per 32x32-texel tile,
   Schlick Fresnel alpha, z-tested; MIRROR.md). Second batch closed.
5b. **Optimisation phase** (after all features/microcode are written). Includes: kgfx triangle
   setup scalar work (decode, flags, sort, dispatch: 59% of RSP in t3d 17_culling; rescheduling
   alone gave 0.5%; inline flush + TRI chaining: -1.9% cycles per triangle, KGFX.md "Dispatch
   and flush"; re-profiled 2026-10-26: ~20k TRI per frame, ~half culled, ~260 cycles per drawn
   triangle at IPC ~1.0 — dependency chains, no stalls left; compat's RSP time per frame is
   ~5% above tiny3d's (65 vs 62 ms), no cheap change left, closed), RDP timing calibration (2026-10-24: the 45_tritiming HW CSV is NOT valid
   for it — single photo-transcribed pass, one N per cell, no spread; re-measure with a new
   timing ROM: several N per config -> slope + intercept, separate height and width sweeps,
   SYNC_FULL around each batch, repeats with min/median/max, DPC_STATUS per batch, drawn to the
   visible screen, FILL only as rectangles — FILL triangles hang the RDP on HW; ROM done:
   demo 54_rdptiming, CSV to SD, docs/RDP-MODES.md — HW run pending), and
   the overlay layout pass below.
   **RSP overlay layout pass** — regroup code between the
   resident part and the overlays so a typical frame does the fewest overlay switches: profile
   switch counts per frame on reference demos (3D, audio, particles, sprites; SDF excluded, it
   has its own task), co-locate
   commands used together, keep the hottest resident. Until then new features go in overlays
   without layout tuning. **Done 2026-10-24** (KGFX.md "Overlay layout pass"): 1-2 switches
   per frame everywhere except point lights (58 in demo 44); PLIGHT moved to the slot's end with
   a partial VTX reload: demo 44 −1.3% RSP. Not profiled: 43_audio (prof_rsp caught no kgfx task in its window).
   **RSPL scheduling pass** (asked 2026-10-24) — every microcode goes through the RSPL scheduler
   (`tools/rsp_sched.mjs`, one region per hot loop) as soon as its own 5b work is finished:
   kvid, kpost, ksdf, ksdfr, pallight, audio... Macros are inlined first (the scheduler does
   not expand them). Keep the result only if bit-exact and fewer modelled cycles
   (`KESTREL_RSP_TIMING=1`). kgfx gets it last, as part of the final overlay reordering
   above, since moving code between resident part and overlays changes the regions.
   **kgfx done 2026-10-24** (KGFX.md "RSPL scheduling pass"): 6 overlay regions rescheduled,
   bit-exact; audio −4.9% (22_music) / −5.6% (11_audio), 3D −0.1..−0.7%; overlay switches
   unchanged (only demo 44 point lights is high, 58 per task).
5c. **Genre skeleton demos** (asked 2026-10-24) — small playable skeletons of what a game could
   be, own/procedural assets only: FPS, TPS, driving, open-city ("GTA-like"). Numbered `1xx_`
   (demos 0-99 stay for isolated components). They exercise the SDK end to end (camera, pad,
   collision, kgfx, LOD, audio) after the optimisation phase.
   **1xx are the Patreon showcase** (user, 2026-10-24): they must show everything the SDK can
   do, not flat boxes. Advanced FPS, advanced TPS, driving (GT / Ridge Racer style), GTA-like
   city (cars, buildings). Textured, lit, detailed models and environments (own procedural /
   generated assets, k64bake), skinned characters, particles, sky, fog, LOD, HUD, audio. The
   0xx component demos (55 camera, 56 tile2d, 57 colmesh, ...) stay plain: they only prove
   one kit.
   **Collision kits** (asked 2026-10-24): several small opt-in modules, one per gameplay style,
   instead of one physics engine (ROADMAP: physics stays with the game, these are helpers):
   2D tile/AABB (platformer: swept AABB vs tilemap, slopes, one-way platforms); 3D character vs
   static mesh (FPS/TPS: swept sphere/capsule vs triangles in a uniform grid / BVH baked offline,
   slide + step-up, ground snap, ray casts for shooting / camera); vehicle (driving: wheel ray
   casts vs ground mesh + height field, simple suspension, car vs walls as OBB/sphere); open
   city (GTA-like: static world in a 2D sector grid streamed with the map, dynamic actors as
   spheres / AABBs in a spatial hash, broad phase shared by all). Fixed/float maths on the CPU,
   collision data baked by k64bake (simplified meshes, grid). Each kit gets a 0xx component demo
   before the 1xx skeleton that uses it. Same layout as the cameras: `k64/col/core.h` (shared
   shapes, ray / sweep results) + one header and source per kit (`k64/col/<kit>.h`,
   `src/col/<kit>.c`) + umbrella `k64/collision.h`; a game links only the kits it calls.
   Done: core (AABB, segment vs box/triangle/sphere, closest points, sphere push-out, slide) and
   tile2d (demo 56), mesh (demo 57); see `docs/COLLISION.md`. Vehicle (demo 58, own
   namespace `k64/veh/`, `docs/VEHICLE.md`): two models as the user asked, arcade (Ridge Racer)
   and simulation (Gran Turismo: rigid body, tyre slip, drivetrain). City (demo 59): building
   boxes in a sector grid + ground plane (`k64/col/city.h`) and the per-frame actor hash
   (`k64/col/hash.h`, shared broad phase). Streaming sectors with the map: later, with the
   assets. Assets (demo 60): `k64/mat.h` (one prebuilt RDP block + geommode per material:
   texture load, mip / fog / cutout / two-sided / unlit / no-z, bound inside a kgfx list),
   `k64/geo.h` (load-time procedural textured quads: tiled quads, boxes, gable roofs,
   cylinders, discs, crossed billboards, sky dome with vertex gradient, car hulls from a side
   profile; placement by yaw or basis) and `tools/k64texgen.py` (own deterministic 32x32
   textures: road, asphalt, paving, grass, brick, facades, roofs, concrete, bark, leaves, tyre,
   wheel). Demo 60: crossing with four blocks, ~1200 quads, 17 materials, 3 cars, sky + fog,
   RSP ~10 ms (no per-block culling yet: add with the sector grid). After a list with material
   blocks call `k64_rmode_forget()` so CPU-side RDP setters (text) re-emit their modes.
   The city is shared code in `demos/common/city.{h,c}` (demos 60, 61, later the 1xx).
   Next: the 1xx demos (water, toon, wind done; 100_sea done).
   **fx kit — done (2026-10-24, demo 61):** `k64/fx.h` = `fx/sky.h` (24 h keyframed dome
   gradient, sun halo, moon, stars as FILL particles, key / fill / ambient lights and fog colour
   from the time of day, overcast greying, lightning), `fx/weather.h` (clear / cloudy / fog /
   rain / storm / snow presets, glide between them, random mode, rain streak / snow particles
   in a box around the eye, fog ramp), `fx/glow.h` (I8 sprite atlas soft / ring / streak / star,
   additive camera-facing glow batches, soft disc for additive light pools), `fx/flare.h` (sun
   projection, occlusion from the previous frame's z-buffer, halo + star + ghosts + veil);
   `K64_MAT_ADD` / `K64_MAT_XLU` materials. Demo 61: lamp heads + pools, headlights (white) with
   beam pools, tail lights (red), wet-road streaks, START menu (time cycle / fixed, hour, speed,
   weather random / preset). Fog: clear ramp 80..195 m (just hides the far clip, keeps the
   console's short-fog look away); only the FOG preset pulls it in hard, rain / snow a little.
   Street lamps are glows + pools, not kgfx point lights yet. RSP 13..16 ms (no culling).
   **Atmosphere / lights for the open-city showcase** (asked 2026-10-24, the last and most
   complete 1xx demo): day-night cycle (sun / moon direction, sky gradient, ambient and fog
   colour by time of day, stars); random weather (clear, cloudy, fog, rain, storm with lightning,
   snow) with smooth transitions; START menu to pick time + weather fixed or random. Lens flare
   when looking at the sun (2D ghosts along the sun-to-centre line, faded by occlusion: city ray
   or a z-buffer read at the sun pixel). Night car lights: headlights (white, front) and tail /
   brake lights (red, back) as emissive quads + glow halos (additive billboards), headlight
   beams as projected light pools on the road (additive decals) and soft cones; street lamps as
   kgfx point lights (`K64_KGFX_POINTLIGHTS`) on nearby geometry. Rain: streak particles, wet
   darker road with sky reflection tint. Planned as kit `k64/fx/*` (sky, weather, flare, glow,
   decal) with a 0xx component demo, then used by the GTA-like 1xx.
   **Sea / water + stylised look** (asked 2026-10-24): open sea as a displaced grid mesh
   (Wave Race style): sum of Gerstner waves animated per frame, camera-centred grid with
   coarser rings far away, the same wave function sampled on the CPU for buoyancy (boats /
   jet ski pitch and roll on the swell), foam on crests (vertex colour by height / steepness),
   specular sun glint via texgen env map, Fresnel tint (deeper colour looking down, sky colour
   at grazing angles). Cel shading (Wind Waker style): toon ramp lighting (light intensity
   quantised by a 1D ramp texture, texgen / per-vertex), ink outlines by inverted hull (backface
   extruded copy in black). Wind effect: animated white wind-line ribbons that trace the wind
   direction and curl, plus sway on grass / sails / flags. Kit `k64/fx/water`, `k64/fx/toon`,
   `k64/fx/wind`; 0xx component demo, then a 1xx sea showcase (boat or jet ski racing).
   **water kit — done (2026-10-24, demo 62):** `k64/fx/water.h`: camera-centred grid (n 16..61,
   bands of 15 quads, cells growing away from the eye, snapped to the near cell), 6 Gerstner
   waves from wind + roughness, short waves faded where the grid is too coarse, per-vertex
   colour on the CPU (sky reflection by Fresnel, key light, sun / moon glint, crest scatter,
   foam, fog), world-locked drifting ripple texture, height / normal queries for buoyancy
   (`k64_water_height`, cheaper `_approx` for wakes). Demo 62: boat riding the swell (pitch /
   roll from 4 samples), wake glows, buoys, running lights at night; hour / sea state / weather
   on the pad (A: calm / moderate / rough / storm with the storm sky, C up / down: wave height,
   gliding). Cost (kestrel physical model: cache + FPU latencies): sea CPU 19.8 -> 11.3 ms
   (cull band rows first from band-edge outcodes, then displace / shade only drawn rows;
   per-row / per-column sin-cos tables combined by the angle sum; per-frame colour constants;
   k64_rsqrtf), whole CPU 16.9 ms, RSP ~8 ms. Next if needed: shade far rows at half rate or
   move the wave sum to the RSP.
   **fmath fast paths (2026-10-24):** inline `k64_sincosf` (one range reduction, no table: the
   D-cache is 8 KB), `k64_rsqrtf` (0x5F3759DF + one Newton step, < 0.18 %),
   `k64_vec3_normalize_fast`, `k64_saturatef` / `lerpf` / `smoothstepf` / `powif` /
   `f2u8_sat`, `k64_exp2f` / `log2f` / `powf`. Measure CPU work with the physical model
   (`KESTREL_CPI=1.0`, `KESTREL_DCACHECOST=44`, `KESTREL_FPUCOST=block`... as in
   kestrel's validate.py `PHYS`): the default model charges neither cache misses nor FPU latency.
   **toon + wind kits — done (2026-10-24, demo 63):** `k64/fx/toon.h`: cel shading for free on
   the RSP — a 32x32 RGBA16 matcap (lit tone, cool shadow, optional mid band, highlight spot,
   lit rim) regenerated on the CPU only when the light moves in view space (double buffered),
   picked per vertex by kgfx texgen from the view-space normal; vertex colour x band. Ink
   outlines by inverted hull (`k64_toon_hull`: push along position-averaged normals, front faces
   culled, load time). `k64_kgfx_unpack_normal` decodes to the middle of each truncated step.
   `k64/fx/wind.h`: wind state (direction, speed, gusts) driving wind lines (analytic ribbons,
   some curl into a loop, camera-facing quads, alpha blend: additive overflowed over a bright
   sky), `k64_wind_push` / `k64_wind_bend` (grass, plants, sails: offset ~ h^2) and
   `k64_wind_flag` (ripple + normals). Demo 63: meadow, 4 toon shapes with outlines, 420 blades,
   2 flags; CPU ~6 ms, RSP ~15 ms (kestrel default timing). Controls: A toon / Gouraud, B ink,
   C up / down wind speed, C left / right wind direction.
   **100_sea — first 1xx showcase (2026-10-24):** speedboat race, 3 boats (player + 2 AI), 3
   laps round 8 buoy gates and a lighthouse island. Uses water (Gerstner sea, buoyancy: pitch /
   roll / airborne off crests, splash on landing), toon + ink hulls (`k64_toon_tint` follows the
   sky's key / ambient so the bands dim at night), sky + weather (rain / storm with lightning),
   glows (wakes, spray, running lights, buoy blinks, lighthouse beam, next-gate marker), wind
   lines, chase cam (speed FOV, look-ahead) + TV cam, RSP-mixed audio (synth engine per boat
   with pitch from speed and pan from the camera, water rush, splash one-shot). Attract mode
   (autopilot) until the pad is touched. Controls: stick steer, A throttle, B brake, Z camera,
   C up / down sea state (storm switches the sky to storm), C left weather, C right toon /
   Gouraud, L / R hour, START restart. Self-test 9 checks (physics, gates / laps, AI lap, audio
   level, frame: water + boat outline); passes at 17:12 moderate and at 21:30 storm. Kestrel
   default timing: CPU 15-16 ms, RSP 13-16 ms; night storm CPU ~17.5 ms (rain), to trim.
   **101_drive — circuit race showcase (2026-10-24):** 6 cars, 3 laps of a 1.24 km hill circuit
   (closed Catmull-Rom, 154 segments of 8 m) swept into road / kerbs / verges / armco /
   embankments, a covered section with ceiling lights, grandstand with crowd, start gantry, 36
   street lamps with light pools, 70 trees, mountain ring and ground tiles. 20 culling chunks
   drawn material by material behind the frustum. Same sweep as a one-sided collision mesh (924
   tris, 27 KB). Arcade model for all, player toggles to the simulation model (L; automatic /
   manual gearbox). AI: curvature speed caps with a backward braking pass, look-ahead aim cutting
   to the inside, rescue when flipped / stuck / out. Car-car contact, skid marks, smoke, sparks,
   wet spray, head / tail / brake lights and headlight beams, sky + weather (wet cuts grip),
   flare, RSP audio (engine with fake gears, 2 nearest AI panned, squeal, wind, rain, crash).
   Cameras chase / bumper / TV. HUD: lap, place, times, km/h, gear, rpm bar, minimap. Attract
   mode until the pad is touched. Self-test 22 checks (sweep rays, settle / accel both models,
   wall impact, AI lap ~57 s, audio, frame). Kestrel: CPU ~4.5 ms, RSP 21-25 ms (30 fps).
   Note: arcade cars reverse on brake at a stop, so the grid holds them with the handbrake.
   Classes (Virtua Racing style): STOCK (sedan / coupe / big sedan, 60-65 m/s), SPORTS (wedge,
   F40-like, GT, 82-88 m/s), FORMULA (open-wheel with wings, 90-94 m/s); 9 cars with invented
   names, per-class lateral grip / decel / brake / engine pitch and per-class AI speed caps.
   Start menu (START): class, car, colour, level; rivals are random cars of the same class with
   unused colours; level scales AI skill and power (0.97 / 1 / 1.05). Attract auto-starts after
   4 s. Self-test 34 checks: every car builds without overflowing its geo slot, one AI lap per
   class (stock 44.5 s, sports 40.1 s, formula 34.8 s; formula < sports < stock).
   Car LODs via `k64/lod.h` (projected radius, hysteresis): 0 full, 1 six-sided wheels, 2 far
   body (hull + silhouette, no details) and 4-sided wheels without hubs, 3 no wheels. Saves
   ~3% RSP in race views; the 25 ms grid peak is scenery (track, grandstand, crowd), not cars.
   Self-test 46 checks.
   Scenery LODs: the crowd is one cut-out strip per terrace (`crowd.png`, 240 boxes -> 5 quads);
   each chunk keeps three quad ranges per material (common / near-only / far-only) and picks
   near or far with `k64_lod_pick` on the projected size of 1 m at its closest point (3.5 px).
   Far level: segment pairs merged into one road / verge / armco / embankment quad per side, no
   kerbs, no lamp arms, 3-sided trunks (near 2364 track quads, far 1196). Grid 2111 -> 1309
   quads, RSP 23.5 -> 15.8 ms; race peak 16.7 ms on the start straight, 10-11 ms elsewhere
   (was 13.6); TV camera up to 21.6 ms. Fixed the grandstand being built upside down below the
   ground (its up axis was az x ax). Self-test 48 checks.
   **101 art pass — PAUSED 2026-10-30 (user: too long on the cars; resume later).** Done:
   asphalt (28956c0); own generated cars `make_cars.py` (lofted bodies, 64x64 I4 detail atlas,
   paint / glass split off the near mesh for the sky reflection, blobs DMA-loaded from ROM;
   913f5f4). Open, in this order: (1) the user sees the own cars broken in game, "pixelated as
   if not solid" (see-through speckles / holes): check inward faces (make_cars flags coupe
   272/2640, super 228/2352), holes from the NEAR 900 decimation, culling, the paint / glass
   submeshes vs the rest. (2) Formula: the CC0 car looks bad; `formula()` in make_cars.py
   (superellipse lofts for tub / engine cover + airbox / sidepods, wings, floor, wishbones,
   halo, helmet) is written but not in ORDER and untested in game: add it to ORDER, add
   CC_OWN_FORMULA in main.c, put it in cc_style slots 6-8, drop CC0 from cc_style and the
   credit. (3) Showroom mode (refl on, studio light), metallic flake. Then 100_sea boats,
   102-104 models / textures, megatextures, compat/demos merge.
   **102_fps — FPS skirmish showcase (2026-10-26):** walled 80 m container yard + warehouse
   (catwalk, stairs, trusses, pillars), 9 containers, crates, brick office, 6 street lamps with
   light pools, 6 explosive barrels (chain reaction), skyline. 24 culling chunks drawn material
   by material (1030 quads), collision mesh 828 tris / 19 KB (stairs collide as a ramp through
   the step noses: 21 steps x 10 tris overflowed the 160-triangle gather of a 4 m grid cell).
   6 skinned soldiers (multi-material blob per soldier, 7 clips cross-faded 0.2 s, clip space
   x16 for w precision) with PATROL / COMBAT (3-shot bursts, hit chance by distance and player
   speed) / SEARCH / HIT / DIE, LOS by colmesh ray, respawn out of sight. Player: FPS camera
   (bob, stair smoothing), hitscan vs head / body spheres, ADS, bloom, recoil, reload, jump,
   regen. Weapon drawn last over a depth band cleared with raw RDP fill (own projection, near
   0.03 m, never clips into walls), lit in world space. Glows: muzzle flashes, tracers, sparks,
   smoke, blood, explosions, lamp halos; bullet decals; sky + weather; RSP audio (gun, enemy
   guns panned, steps, reload, explosion, hit blip, hurt, wind, rain). HUD: crosshair with
   bloom, hit marker, health, ammo, radar, damage flash. Autopilot (route + engage) until the
   pad is touched. Self-test 34 checks. Kestrel: CPU ~3 ms, RSP 11-17 ms (30 fps).
   **103_tps — TPS skirmish showcase (2026-10-26):** town square at dusk (house rows with
   plastered / brick fronts, doors, framed windows, shutters, tiled gables; church + bell tower
   with clock; fountain with spray; market stalls; trees; parked sedans; barriers, sandbags,
   crates, barrels; 8 lamps with light pools, lit windows at night). Built on 102's kits
   (chunks, colmesh 814 tris / 20 KB, soldiers + AI, glows, decals, audio). Player = visible
   skinned soldier (`hero.glb`, `make_soldier.py --hero`, navy) with clip by state and speed,
   `k64/cam/tps.h` over the shoulder pulled in by the colmesh ray, aim blend (closer, narrower,
   faces the crosshair). Shots: camera ray finds the aim point, muzzle ray decides the hit.
   Self-test 46 checks. Kestrel: 2440 quads, CPU ~3.5-4.5 ms, RSP 16-24 ms (30 fps).
   **Showcase layer (2026-10-26)** `demos/common/showcase.{h,c}`, used by 101-103: L opens a
   GRAPHICS OPTIONS menu (mode QUALITY / PERFORMANCE, CUSTOM when single effects are toggled:
   reflections, lens flare, motion blur, bloom, colour grade, vignette; show FPS). FPS box with
   cpu / rsp / post ms. Quality draws the scene off-screen and runs the kpost chain (bloom at
   1/4 size, grade, MIX with the previous frame for motion blur driven by speed / camera turn)
   into the framebuffer, then the RDP vignette. Reflections: a 32x32 sphere map rebuilt on the
   CPU each frame (sky gradient, ground, key-light glint, street lights at night), car paint /
   glass bound to a material whose combiner adds map x PRIM to the lit colour, kgfx TEXGEN per
   car (101) or once for the world (103's parked cars). Variable dt from the measured frame
   time (clamped 1/60..1/15). 101: car switch moved from L to D-pad down. Kestrel, quality
   mode: ~19 fps, post 15-18 ms (final GLOW|GRADE pass ~10.7 ms, small bloom passes 2.2 ms,
   up4 1.5 ms); performance mode keeps the old 30 fps path.
   **Split-screen + 102 multiplayer (2026-10-26)** `k64/split.h` (`docs/SPLIT.md`): 1-4 views
   (2P top/bottom or left/right; 3P 2x2 grid with a free panel, or player 1 on half the
   screen; 4P), viewport + scissor + aspect per view, seams; `k64_weather_follow` for the
   rain box per view. 102: START game setup (SOLO PATROL / DEATHMATCH with soldier bots,
   first to 10 frags / HORDE, waves of soldiers that grow, the fallen return when a wave is
   cleared), 1-4 players with visible soldier bodies, bots walk the colmesh (stuck detour),
   barrel kills credited, per-view HUD + radar, panel map / scores, banners. One kgfx list
   per view run back to back. Kestrel: 3P ~15-19 fps, 4P ~11-14 fps (RSP bound).
   **104_city — open city showcase (2026-10-26):** 5x5 blocks of 48 m cut by six streets each
   way (ring + avenues), raised pavements, plastered / brick blocks, glass towers on podiums,
   plaza with fountain spray, two parks, 50 street lamps (light pools, RSP point lights on the
   asphalt and pavements at night: 4 nearest lamps + the driven car's headlights), traffic
   lights at the 16 inner crossings (20 s cycle, glow heads), far skyline. Static collision =
   `k64/col/city.h` (178 boxes, 2 KB grid) + flat ground raised on the blocks; moving actors
   meet in `k64/col/hash.h` (car-car `k64_veh_arcade_collide` + crash sound / sparks, cars
   knock pedestrians down, push the walker). 10 arcade cars (sedan / coupe hulls, steering
   spinning wheels, head / brake lights, sphere-map paint): lane following with look-ahead,
   random turns through a waypoint, stop at red / amber and behind the car ahead, back off
   when stuck, respawn out of sight. 8 soldier pedestrians walk round the blocks. Player on
   foot (TPS, city ray) takes any car with B; driving uses the chase cam, now with a wall
   ray. Autopilot walks to a car, drives 40 s, walks about. Minimap HUD. Self-test 44 checks.
   Kestrel, quality mode: 2440 quads, CPU ~8 ms, RSP 6-21 ms, ~19 fps.
   **Decal kit (2026-10-26):** `k64/fx/decal.h` (docs/DECAL.md): blob shadows rebuilt per
   frame, ring of lasting marks with fade, trails (skid marks) as closed strips. 104 uses it
   for shadows under cars and people and rear-wheel skid marks; self-test 48 checks.
   **Ribbon kit (2026-10-26):** `k64/fx/ribbon.h` (docs/RIBBON.md): camera-facing strips
   following a moving point (light streaks, swooshes, smoke / missile trails). 104: tail-light
   streaks at night; self-test 50 checks.
   **Material UV scroll (2026-10-26):** `k64_mat_scroll` (k64/mat.h) moves SL / TL of the
   render tile sizes in a material block (wrapped, per mip level): flowing water, conveyor
   belts, signs at no per-vertex cost. 104: procedural ripple on the fountain; 52 checks.
   **Particle kit (2026-10-26):** `k64/fx/part.h` (docs/PART.md): ring of point particles,
   ballistic stars / smoke with drag, rise and growth, self-lit flag, appended to a glow
   batch. Replaces the four copies in 101-104 (same motion and colours); 104 self-tests it.
   **PI read queue (2026-10-26):** `k64/piq.h`, demo 19 self-test.
   **Camera controllers** — done (demo 55, `docs/CAMERA.md`): one module per camera type, not
   one camera with modes. `k64/cam/core.h` (view, springs, stick curves, input, blend, spline,
   ray callback) + `k64/cam/<type>.h` / `src/cam/<type>.c` for fps, tps, orbit, chase,
   cockpit, topdown (+ iso), side, fixed (trigger-box spots), rail, lockon, fly, shake;
   umbrella `k64/camera.h`. TPS pull-in takes any `k64_cam_ray_fn` (the 3D kit will supply it).
   **Game engine (future, separate repo)** (asked 2026-10-24, note only, needs a proper plan
   first): engine on top of the SDK that makes games easy to build, shipping preconfigured
   modes per gameplay type (FPS, TPS, driving, platformer, open city) = collision kit + camera
   + input + scene / entity layer. Ideas only (no code) from Pyrite64 (N64 engine + editor by
   HailToDodongo, the tiny3d author; built on libdragon + tiny3d, so design ideas only, check its
   licence before reading code),
   Godot (scene tree, nodes, signals) and Unity (components, prefabs, inspector); take the
   best of each. Plan before starting.
5d. **Per-game kgfx build** (asked 2026-10-24) — today one kgfx with 8 fixed overlays (VTX,
   CLIP, AUDIO, ADPCM, PART, COLD, PLIGHT, SPRITE) serves every game. Generate it per game:
   leave out what the game never uses (e.g. no point lights -> no PLIGHT) and spend the freed
   IMEM making its hot paths resident (demo 44's 58 switches per task would drop to 0 with
   PLIGHT resident), grouping commands the game uses together. Steps:
   1. Manual feature set: CMake option (`K64_KGFX_FEATURES=plight;part;audio;...`) + `.if`
      blocks in kgfx.S; a left-out command dispatches to a trap that raises the crash screen.
   2. Automatic detection: after a first link (`--gc-sections`), the surviving SDK emitter
      symbols in the ELF tell which commands the game can send; regenerate kgfx with that set,
      relink. Link-based, no guessing from C sources.
   3. Profile-guided layout: run the game in kestrel (`prof_rsp.py`), record command
      sequences, weights and overlay switches; a script picks resident vs overlay and groups
      by co-use (the 5b overlay layout pass, automated per game).
   Needs: a layout generator computing overlay addresses and OVL_TABLE (today hand-placed with
   `.assert`s, e.g. PLIGHT ending at OVL_VTX_END); stable command ids across variants (C API
   and tiny3d compat unchanged); bit-exact check of the full build plus each generated one.
   tiny3d games unmodified use most commands, so step 2 gains little there; step 3 still
   applies. The 1xx skeletons of 5c (different feature mixes) are the test cases.
   **Deferred (2026-10-30), by the numbers:** every optional feature is already an overlay
   in RDRAM, so leaving one out frees no resident IMEM by itself; the gain is only the
   switches avoided by making a hot overlay resident. Measured (KGFX.md "Overlay switch
   cost"): <= 6 switches per task outside 44_lights (~1.6k of 500k+ RSP cycles, < 0.3%),
   44_lights 58 (4.2% before the partial VTX reload, less now). Revisit when a game shows
   more than ~3% of its RSP time in `ovl_dma` waits (`prof_rsp.py --fields`).
   **2026-11-01:** done by script, not by hand: variants GBIRES / GBIGEOM (KGFX.md) +
   `tools/kgfx_layout.py`, now `kgfx_pieces.py --layout` (replays a frame's command trace per variant, ranks by overlay DMA).
   On a ported libultra game: DMA 534 -> 357 KB/frame, FPS unchanged (RSP not the bottleneck);
   GBIGEOM's shading mismatch was a capture-pairing false positive (2026-11-02, KGFX.md).
6. **tiny3d compat migration** — steps 1-8 of `docs/COMPAT-PLAN.md`, A/B per demo.
   **Done 2026-10-26** (tpx -> PARTICLES, lighting mode, cull invert, unlit exposure last).
   Not built: 06_offscreen (libdragon video), 22/24 (C++ / out of scope).
7. **1xx art pass (asked 2026-10-26 after the first HW run)** — the 1xx demos must look like
   small games, at the level of the tiny3d examples, not boxes. Own assets only (generated
   offline by scripts in the demo folders, committed; no third-party art):
   a. Options menu (L, shared showcase): Time of day (auto cycle / fixed hours) and Weather
      (random / each type), so day / night and climate are reachable without key combos.
   b. Sky: cloud layer in `k64/fx/sky.h` (own tiling cloud texture on the dome, scrolling,
      cover from the weather, tint from the hour) — a real skybox instead of a bare gradient.
   c. Cars (101, 104): `make_cars.py` lofts a smooth body per shape from the side profiles
      (stations x superellipse sections, wheel arches) and paints per-view textures (side /
      top / front / rear: panel seams, glass with reflections, lights, grille, livery and
      number); one `.glb` per car baked with `k64bake.py model --materials`, LODs.
   d. Characters (102-104): soldier / hero / pedestrians modelled with limbs and painted
      textures (face, uniform, gear) instead of boxes.
   e. Environment textures: higher quality generated sets (asphalt, facades, brick, terrain)
      with detail variation; props (barrels, crates, signs) as models.
   f. CC0 third-party models (asked 2026-10-28): allowed only as per-demo downloads, never
      committed. Each demo that uses them has `assets.txt` (URL, licence, author) and a
      `fetch_assets.py` the build runs when the files are missing (gitignored `assets_cc0/`
      inside the demo); a credits screen in the demo lists them. Without the download the
      demo falls back to its generated models.
   g. Audio: procedural engines (`k64/sfx.h`, done 2026-10-28), original looping music per
      showcase demo, FX review of 102/103 (shots, steps, boom).
   h. User review 2026-10-30: 100's boats are flat (need modelled, textured hulls); 101's
      cars look poor, wheels distorted, courses too narrow / small to play; 102-104 still
      read as procedural. Done the same day in 101: courses x2 (CSCALE, Ardenne hairpin
      7 -> 15 m radius), road 12 -> 15 m, steered wheels square to their axle (the skew was
      the distortion). Open: car look in 101, boats in 100, 7d/7e for 102-104.
   Then megatextures (item from 2026-10-25) and the merge of compat/demos.
8. **Video selection (asked 2026-10-28)** — review every demo for what reads well on video:
   advanced techniques whose demo is poor get a better scene before recording (the technique
   exists, the presentation does not sell it). Shortlist and per-demo verdict in
   `docs/VIDEOS.md`.
   **Demo 99 "technique gallery"** (user decision 2026-10-28): one living demo where the
   advanced techniques get added one by one as stations of a courtyard (mirror floor, point
   lights, projected shadow, toon + wind, heat haze, emboss, ...), replacing the reworks of
   44/50/51/52/53/63/64/65 as video material. Every new advanced technique lands there too.
   Menus: `sc_panel` overlay windows (L options, START menus); telemetry off by default.
   Megatextures: first version on branch `feat/megatex` (2026-10-27; docs/MEGATEX.md,
   demo 68_megatex, self-test PASS in kestrel64), to merge with or after compat/demos.

## State at end of 2026-10-24

- Confirmed working on HW: 41_rdpmodes, 42_stress (FLAT), 32_crash panic backtrace (ebf440e).
  No more HW photo rounds: verify in kestrel64, move the SDK forward.
- 5a done (demos 50-53); second batch done: haze/shockwave (demo 64), RTT planar reflections (demo 65). Next: item 5b
  (optimisation phase); then 5c genre skeleton demos. 5b done: kgfx PARTICLES rejects
  against the viewport and moves s, t of cut rectangles in the vector pass (the scalar
  bit-serial multiply was 37% of t3d 18's RSP): t3d 18 RSP 29.9% -> 16.9% (tiny3d 19.5%),
  19 14.6% -> 7.0%, demo 21 -9%, pixels unchanged (PARTICLES.md).
- Compat loose ends closed 2026-10-26: ilv VTX stays unwired (a window's vertices are rarely
  one even-aligned run; the RSP de-interleave costs more than the CPU unpack in RSP-bound
  scenes, t3d.c load_runs); point lights already go to kgfx PLIGHT (CPU only past 8 or in
  a non-MUL lighting mode); the matrix stack stays on the CPU (RSP-bound, and projection x
  modelview is premultiplied there since 7546d6a). "Measure F3DEX2": no Nintendo microcode
  in the repo, so there is no direct comparison.
- Loose ends done 2026-10-26: SDF 2D blotches at 8x (3-point filter; HARD2 pass), pass order
  across sheets, rotation (style.angle; SDF.md). RSP sprites COPY + rotation done
  2026-10-26 (demo 46: COPY RDP 5.9 -> 0.47 ms; ROT CPU 8.9 -> 2.0 ms + RSP 2.65 ms).
- Post-processing coverage reviewed 2026-10-26 (POST.md "Screen passes"): added RDP screen
  passes `fx/screen.h` (tint / fade / flash, vignette, scanlines, mosaic; demo 66 self-test).
  Bump mapping: emboss + palette lighting (true per-pixel normal map via TLUT) already in.
  Not done: chromatic aberration, hue-selective grading.
