# Roadmap

Work queue, top first. Done items move to the stage tables in the topic docs (KGFX.md, …).

## Now — SDK v1 completeness

Order (each item: API in `include/k64/`, a demo, checked in kestrel64):

1. **Saves**: done for EEPROM 4K/16K, SRAM 256K/768K/1M and FlashRAM 1M (`k64/save.h`,
   `k64/joybus.h`, demo 14_save; `k64_add_rom(... SAVE <type>)` writes the Advanced Homebrew
   ROM Header). FlashRAM follows libultra: chip ID picks the old (page * 64) or new array
   addressing, writes program erased bytes in place and rewrite the 16 KiB sector otherwise.
   Banked 768K SRAM: three 32 KiB chips at 0x08000000/0x08040000/0x08080000 (address bits
   18-19), one linear 96 KiB range in the API, transfers split at the bank edges; demo
   14_save_sram768 also writes across each 32 KiB edge and one marker per bank (PASS in
   kestrel64 5c5b83a, persists across runs).
2. **Controller accessories**: done (`k64/pak.h`, demo 15_pak): probe (Controller / Rumble /
   Transfer Pak), raw 32-byte transfers with address and data CRC, Controller Pak bytes,
   rumble motor. Notes (docs/PAK.md): the libultra file system layout (mount with repair of
   lost pages / damaged copies, format, create / delete / find, note read / write), multi-bank
   paks up to 4 banks (bank count detected at format; only 1-bank paks tested, kestrel64 has
   no bank select).
3. **Timers** (done): 64-bit time base extending COP0 Count (`k64_time`), deadline/periodic
   timers polled from the main loop (`k64_timer_*`, phase-locked, overruns skipped and
   counted), demo 17_timers with a self-test. Game clock `k64_gtime` (2026-11-12): what k64sdl
   time reads; `k64_gtime_fixed(step)` = fixed step per shown frame, for reproducible A/B runs.
4. **Threads / scheduler** (done, docs/SCHEDULER.md): core stays single-threaded and
   polled; opt-in `k64/thread.h` with libultra semantics (priorities, preemption on
   interrupts/messages, message queues, RCP + Count/Compare events) for code written for libultra threads.
   Demo 18_threads self-tests it.
5. **Asset compression** (done, docs/PACK.md): `.k64z` = LZ4 block with an optimal-parse
   packer (`tools/k64pack.py`), `PACKED` keyword in the CMake helpers (models/textures baked
   first), `k64_unpack_rom` decodes in place behind the PI DMA (no scratch buffer; T-rex
   loads 2.5x faster than raw). Demo 19_pack self-tests it.
6. **Text / UI** (done, docs/FONTS.md): `.k64f` proportional fonts baked from TTF/OTF
   (`tools/k64font.py`, own GPOS/kern reader), I4 sheets = one TMEM load, kerning,
   UTF-8, color codes, shadow, word-wrapped boxes. `FONTS` CMake keyword. Demo 20_fonts.
   HUD kit (done, docs/UI.md): `k64_ui_time_fmt`, digit counters (right aligned, zeros, odometer roll),
   timers, dial + RSP-rotated needle (`k64_ui_gauge`; `k64_ui_needle` no longer CPU), segmented arc gauge.
7. **Particles / billboards** (done, docs/PARTICLES.md): kgfx `PARTICLES` overlay (point
   through the matrix -> one TEXRECT/FILL_RECT sized by 1/w, prim z, prim color, edge cuts),
   `k64_kgfx_billboard_y` for trees through the triangle path. Demo 21_particles self-tests
   both. Particle loop software pipelined (~72 RSP cycles per particle, was
   ~139). Impostors (`k64bake.py impostor` -> `.k64i`, `k64_impostor_draw`, demo
   23_impostor).
8. **Music sequencer** (done, docs/MUSIC.md): MIDI -> `.k64q` (`tools/k64music.py`, `MUSIC`
   keyword; notes carry durations, loop markers, tempo map), player stepped per 128-frame
   mixer block through `k64_mixer_build_ex` (events on 4 ms boundaries), instruments =
   VADPCM or s16 sample + root + ADSR on the volume ramps, drum map, bend, sustain pedal,
   voice stealing. Demo 22_music self-tests the note timing and RSP == CPU.

9. **High resolution** (done): `k64_display_init` takes 320/640 x 240/480; 480 lines are
   interlaced (VI serrate, V_SYNC one half-line shorter). The vblank interrupt loads the
   per-field VI_ORIGIN (field 0 one line down) and, on MPAL, V_BURST: a k0/k1-only ISR in
   crt0 without threads, a hook in the thread module's handler with it. Two 640x480x16
   buffers spill from the FB bank into the texture bank. Demo 24_hires self-tests both ISR
   paths. kestrel64 models the field bit of VI_V_CURRENT (2026-10-06); demo 72 passes on it.

Still missing from the SDK itself (top first):

10. **Reset** (done): `k64/reset.h` enables the pre-NMI
    interrupt; the crt0 ISR (or the thread module, which also posts `K64_EVENT_PRENMI`)
    records the press and masks IP4. `k64_reset_warm` / `k64_reset_buffer` give the boot
    type and the 64-byte NMI buffer. Demo 25_reset, verified in kestrel64 with its RESET
    button (Ctrl+R or MCP `reset.soft`): cold boot, then warm boots counting 1, 2 with the
    pre-NMI seen ~484 ms before the NMI.
11. **ROM file system** (done): `ROMFS dir [ROMFS_PACK glob ...]` in `k64_add_rom` packs a
    tree with `tools/k64fs.py` (FNV-1a hashed, sorted directory; files 16-aligned; glob
    matches stored as .k64z when that shrinks them). `k64/romfs.h`: open by path, read at
    any RAM/ROM alignment (straight PI DMA when aligned, 512-byte bounce otherwise), seek,
    whole-file load (decoded when packed), listing. Demo 26_romfs self-tests it.
12. **Joybus accessories** (partly done): `k64_joybus_identify` (controller / mouse / VRU /
    keyboard / EEPROM), cartridge RTC `k64/rtc.h` (date/time get/set with stop handshake,
    8-byte SRAM), mouse through `k64_pads[]` (x/y = relative motion). Demo 28_joybus,
    verified in kestrel64 with `KESTREL_RTC=1 KESTREL_PADTYPE=0200` (clock read/set/SRAM,
    mouse identified on port 2). **Blocked**: Randnet keyboard and VRU drivers — n64brew documents only
    their identifiers and command numbers, not the packet layouts; not reimplemented from
    other projects' code (provenance rule).
13. **Transfer Pak** (done): `k64/tpak.h` — pak power/access/status, raw GB bus, and a
    cartridge layer (header + checksum, MBC1/MBC2/MBC3+RTC/MBC5 banking) for linear ROM/RAM
    access and the MBC3 clock. Demo 27_tpak self-tests four synthetic carts (docs/PAK.md).
14. **Video playback** (done, docs/VIDEO.md): own K64V codec (YUV 4:2:0, 8x8
    IDCT defined by the RSP arithmetic, Exp-Golomb run/level, skip/inter/intra/motion), encoder
    `tools/k64vid.py`, `k64/video.h` with a CPU reference back end bit-exact with the
    encoder (demo 29_video). RSP back end done (microcode `kvid`): IDCT + prediction +
    YUV -> RGBA5551 straight to the framebuffer, overlapped with the CPU parse of the next
    macroblock row, bit-exact with the CPU reference. Whole-pixel motion vectors (RSP
    fetches the displaced block; -22% bits on the demo clip). Table-driven parse
    (8.7 -> 3.6 ms/frame in kestrel64; the RSP stage is now the longer one). VADPCM audio
    decoded by the mixer's RSP overlay (~0.11 ms/frame, 3.6x smaller than PCM). Half-pixel
    motion (header flag, bilinear on the RSP, 2026-10-30).

Collision/physics stay with the game.

## Documentation site (2026-10-31)

`tools/build_docs.sh` builds an HTML site (mkdocs, readthedocs theme, search) from the repo:
the guides in `docs/` plus an API reference generated from `include/k64` by
`tools/k64apidoc.py` (headers rendered as written, so it cannot drift).
- Done 5c81c93: every public function has a comment (`build_docs.sh --check` = 0); every
  guide is linked from `docs/index.md`; every demo has a README.
- Done 2026-11-06: the demo READMEs are in the site (`tools/k64demodocs.py` copies them into
  `docs/demos/`, gitignored, with an index page linked from `docs/index.md`); READMEs added
  for 74_blocks and 77_ulc; `--check` back to 0 (8 newer declarations had no comment).
- Left: publish on the public repo's GitHub Pages (the private docs already live outside
  `docs/`, so the public site needs no scrubbing).

## Demo assets review (2026-10-31)

Rule: demos use their own generated models / textures; third-party packs do not go into the
repo. Demo 101 dropped its optional CC0 car packs (formula class drives the built cars; bake
helpers kept as `demos/101_drive/car_bake.py`). Left to review:
- 10_trex and 23_impostor: Sketchfab "Tyrannosaurus Rex Lowpoly" (CC BY 4.0) committed in
  `assets/trex/` → kept for now (CC BY allows it, credited; Sketchfab has no anonymous
  download, so no fetch at build). Later: an own generated model.
- 70_chapel: needs an external n64brew2023 checkout (MIT) for its data → decide keep / own data.
- ~~101_drive formula cars~~: done 2026-11-08, own lofted open-wheel body in `make_cars.py`
  (`formula()`, near 899 quads, coarse far body 363, wheel 110); coupe / super exported from
  Blender, so all five Blender styles ship.
- Showcase demos 100-104 (user, 2026-11-06): real 3D models missing. Today boats, cars,
  soldier, hero and city are procedural / generated stand-ins (`make_boat.py`,
  `make_soldier.py`, built cars, geo.h boxes); each needs a proper own model (skinned
  characters, vehicles, weapons, props) made for the demo, no third-party packs.
  Done: soldier / hero rebuilt with `demos/common/meshkit.py` (+ LODs), 102 first-person
  carbine (`art/make_guns.py`), 104 traffic on 101's own lofted cars (`demos/common/owncars.c`,
  shared with 101). Props done 2026-11-08 (`demos/common/props.h`, each a near + far level
  drawn as instances with one matrix, translated only, or baked per quarter turn so the world
  lights serve them): crate (64 q), container (160), barrel, street lamp (38 + 14), park
  bench (75 + 14), traffic signal with two 3-lens heads (82 + 14). 102: crates + containers;
  103: crates, lamps, benches; 104: lamps, signals, plaza benches. Near distances: crate 7 m,
  container 12 m (corrugation every 0.25 m), bench 15, lamp / signal 20. RSP vs before: 104
  lower (19.5 / 19.2 / 15.3 / 17.2 ms against 20.7 / 19.9 / 16.0 / 18.5 at frames 63-255),
  102 level (18.95 / 20.04 / 17.47 against 19.02 / 19.98 / 17.43), 103 within ±0.3 ms. The
  per-instance cost (matrix + draw) measured ~0: the near detail is what costs. 100 boats reviewed: own lofted textured hull (`make_boat.py`), kept.
- Cars look broken / flat (user, 2026-11-08): the Blender styles are high-detail bodies
  decimated with projected texture pages, so they melt (soft surfaces, no arch definition),
  read worst from behind, and the paged path skips the sky reflection. New route: hand-built
  low-poly bodies in the late-90s console style, `blender/lowpoly_car.py` (bmesh loft of
  11-vertex sections, arches cut by raising the sill points over the axles, intakes / grille /
  tail clusters / diffuser inset into the volume, thick wing with end plates; flat faces, one
  colour per zone, 734 tris with wheels) → `cars/<style>/lowpoly.json` (body only, paint and
  glass keyed) → `make_cars.py bake_lowpoly` (near = model as is, far decimated, same blob as
  the procedural cars, so paint / glass get the env reflection in quality mode). Supercar done
  (near 582, far 332; tail lenses tilted 20° up so they catch the sky light from behind).
  Done 2026-11-08: saloon, hatch, estate, coupe and formula as textured low-poly models
  (same script, `STYLES` per body; `hero_tex.py` liveries per style: touring #12, rally #7,
  pinstripe estate, GT #5, formula #1 with the helmet), centre bisect so no triangle spans the
  mirrored livery halves. Paint is CLUT only: `owncar_recolor()` re-tints the paint entries of
  a slot's page palettes (no rebuild, zero per-frame cost). 101: rivals get a random paint
  (saturated hue or white / grey / black), the player picks one of 16 colours (COLOUR row
  repaints only the player's car); 104: random paint per car, C-left / C-right cycles the
  driven car's colour. Left (polish): ground shadow blob under the models.
- 102_fps (user, 2026-11-06): a modern military FPS mode in the genre's style (own design and
  assets, not a copy of any game): to be specified (campaign-like mission, loadouts, ADS /
  recoil feel, killstreak-style rewards, multiplayer modes on top of the current ones).
  User 2026-11-09: modern military shooter style; every weapon a real own 3D model (today
  only the carbine). Have: ADS, kick + bloom spread, muzzle flash, sparks,
  smoke, tracers, bullet-hole decals. Next, by impact: arsenal of own models (pistol, SMG,
  shotgun, sniper with scope, LMG, frag / smoke grenades) with per-weapon stats, sound and
  view animation (reload, switch); shot FX pass (shell ejection, impact by material: dust /
  sparks / blood, muzzle smoke, scope glint); loadout menu; killstreak rewards; a mission.
  Done 2026-11-09 (7c27273): arsenal v1, six procedural models (carbine, SMG, shotgun,
  sniper + scope overlay, LMG, pistol; generator since replaced by `art/make_guns.py`), per-weapon
  stats, semi / auto, pellets, primary <-> pistol (D-pad down), reload / draw animation, START
  menu WEAPON row. Self-test PASS 51/51 with each primary.
  **User 2026-11-09: quality bar = the best N64 first-person shooters of the era.** Today the
  demos look poor next to them (vertex-coloured boxes, empty yard, RSP 17-20 ms for ~1.5k tris
  at 30 fps). The showcase must sell the SDK. Plan, in order:
  1. Done: measured the bar (250-470 tris per weapon, ~450 for the hands, 8-16 CI4 textures).
  2. Done 2026-11-10: Blender pipeline, `demos/102_fps/art/` (`build.sh`: `paint_tex.py` paints
     the CI4-sized textures, `make_guns.py` models and exports every `gun_*.glb` + `guns.h`,
     headless Blender 5.2).
  3. Done 2026-11-10: the six weapons with textured gloved hands: 160-356 tris per weapon,
     202-404 for the hands, 9-18 textures each; carbine / LMG red dot, SMG iron sights, sniper
     scope, shotgun pump. The hip pose turns the muzzle in 8 degrees so the flank shows and
     the stock leaves the screen. Self-test PASS 51/51 with each primary and with the pistol.
  4. RSP profile of 102 (`prof_rsp.py`). Measured on the new level at the autopilot frame:
     RSP 1,245,444 cycles per task (19.9 ms), RDP estimate 28.60 ms (2445 Z tris, line cost
     61%). Still over budget for 30 fps; no libultra comparison measured yet.
  5. One flagship level instead of the yard: real architecture (warehouse interior, offices,
     corridors), textures everywhere, vertex lighting baked by the baker; then the shot FX
     pass, and an on-screen tris / RSP ms HUD for side-by-side video.
     Done 2026-11-10: level (5970 tris, 31 materials, baked light, world blob with PVS); impacts
     by surface class baked per box face (concrete, metal, wood, dirt, glass), blood, spent
     cases, muzzle smoke, scope glint towards the other players; tris / verts / cpu, rsp, rdp ms
     in the telemetry HUD (showcase menu). Left: RDP and RSP cost, loadout, killstreaks.
  6. Front end for every 1xx demo (user, 2026-11-10: "a first attempt at a complete game"):
     `demos/common/front.h` (title over the attract game, data-driven menu pages, cards,
     pause). Done 2026-11-10 in 102 ("Iron Vanguard": campaign of three missions with
     objective, lives, difficulty, loadout; multiplayer deathmatch / horde with map, players,
     split, bots, frag limit, weapon). Done 2026-11-10 in the rest: 100 "Tide Runners"
     (quick race, three-race championship, time trial), 101 "Apex Circuit" (arcade race,
     championship, time attack), 103 "Last Stand" (story of three missions, survival),
     104 "Metro Drive" (free roam, checkpoint run against the clock), 105 "Model Gallery"
     (view all / by category, LOD, auto turn). The world freezes while paused.
  7. 100 "Tide Runners" second pass for a water demoscene (user, 2026-11-16). Done: SELECT
     TRACK menu with two tracks. LIGHTHOUSE BAY (realistic powerboats): day cycle afternoon →
     sunset → night with clouds, rain and storm after dark, blinking buoy lamps and lighthouse
     beam at night, wave groups (`k64_water_chaos`), spreading wakes, droplets, new sound
     effects, techno track, dashboard with a speed arc, big digits and boost column. TOON
     VOYAGE (cel shaded): Blender yacht, toon sea, veering wind with a sailing polar, compass
     tape and wind dial, net-hauling and treasure-hook minigames, three beach islands to run
     ashore on with breaking surf, swell that follows the wind, calm tune, logbook card.
     Free modes in both tracks (FREE ROAM / FREE SAIL: no race, no clock, just the scenery;
     pause rows for time / weather / sea / camera via `fe_pause_extra`, C-button orbit camera,
     Z sun view for the glitter path). VI antialias + dither filter on; softer toon net lines.
     Voyage perf: 20 → 30 fps sailing (CPU ~21 → ~16 ms: the three toon sines of
     `k64_water_update` come from per-column / per-row tables, buoys not sampled in the voyage,
     hulls culled; wind lines measured at 3.6% of the CPU, not the cost).
     Minigames and free modes hold 30 fps. Left: the attract scenes run at 20 fps (regatta:
     RSP 14–15 ms, each inked yacht ~4 ms: needs a far LOD; race: CPU 17.4 + RSP 7.3 ms).
     **Open, uncommitted (2026-11-16): toon surf rework.** User: the foam dots at the shore were
     not waves, the islands were too small and the toon sea only rocked. In the working tree
     (`demos/100_sea/main.c`, `src/fx/water.c`): shore glow dots removed; beach islands x1.5–1.9;
     rollers of the nearest island (< 190 m) rebuilt every frame on the sea surface
     (`roll_build`: 3 fronts x 24 segments x 3 bands, grow to ~3 m as they shoal, break in
     stretches) + wash ring on the sand cone (`build_surf`); island matrix reloaded before the ink
     pass; toon sea with more swell (0.85) and stronger slope tone / white crests. First pass
     captured: right shape, 30 fps (CPU ~19 + RSP ~11 ms), but the roller read as a flat teal
     ribbon (toon ramp tints the vertex colours). Second pass (taller, white crest, bluer) built
     but NOT reviewed. Left: review it with the user, self-test, header/README text (still says
     foam fronts), commit.

## Near term — SDK CPU pass (user, 2026-11-02)

Global pass over the SDK's CPU code (profiles first, `tools/prof_cpu.py`; then per hot
function, measured before / after, output unchanged):
- Binary-angle sine / cosine without a table: done (`k64/trigb.h`, `k64_sinb` / `k64_cosb`,
  inline, plus `*_call` out of line for code with hundreds of call sites).
- Cache maintenance: done. `k64_kgfx_mstack_init` and the RDP ring invalidation after
  RSP-made commands use one Hit writeback-invalidate per line (whole-cache index walk past the
  D-cache size). Not measurable on its own (a few ops per frame).
- Skinned models: done. `k64_model_prepare` quantises light colours / ambient once per call
  (integer divides) instead of per virtual bone, light-rotation matrices 3x3 only, leaner
  `affine_mul`: 41-joint model CPU 3030 -> 2359 us/frame, pixels identical.
- Quad lists: done. `k64_geo_draw` copies prebuilt quad commands (one bounds check per
  batch): its samples -60 % in a third-person demo.
- Sky: done. Colour loads hoisted out of the dome loop; dome / cloud recolour skipped when
  hour and weather are unchanged (stars still twinkle).
- Looped VADPCM pre-decode (CPU, at a sample-cache miss): left on the CPU. The decoder is
  ~5.5 multiply-adds per sample, it runs once per loaded sample, and an RSP decode would need
  a sync before the PCM is used.
- Remaining in the profiles is mostly waiting (RSP / VI); fmath matrix product is already
  register-resident. Next CPU work comes from new profiles (mixer build, per-game code).

## In progress — RSP microcode optimisation pass with RSPL (user, 2026-12-15)

Engine presets, `prof_rsp.py --timing`, 120 fields, base SDK bb8caa0d: plat3d 30.80M cycles
(tri setup 56%, vtx 21%), fps 30.62M (tri 39%, vtx 23%, clip 21%), city_2p 73.62M (tri 37%,
clip 26%, vtx 19%), tps_2p 87.57M, shmup 4.74M (non-kgfx ucode 44%, audio 24%). The RSPL
scheduler already covered the hot regions (KGFX.md), so wins now come from algorithm changes.
- Done: clip t by vector reciprocal (8df8b148), inline branchless plane distance (26cc0131):
  city_2p −6.9%, fps −5.8%, plat3d −3.1%.
- Done (2026-12-15, second round):
  - 04_rsp prints an FNV hash of the RSP setup / clip words, so a ucode change can be checked
    bit for bit (668e5d9d).
  - Partial VTX reload after the clip overlay (71cb8821): city_2p 68.42M (−0.15%), tps_2p
    87.27M, bit-identical.
  - plat3d's 66.7 ms `pmax` is already at bb8caa0d: one frame at the game-over / continue scene
    change in the self-test gameflow, not the clip.
  - Validation: 04_rsp PASS (hashes `b841ddaf` / `a0a0ebfe`), demo 11 4608/4608 buffers ok, and
    the plat3d / fps / city_2p / tps_2p / shmup / fight3d self-tests PASS.
- Round 3 (2026-12-15, KGFX.md "CMD2 and per-game composition"):
  - CMD2 piece (eafdcf58). `CMDBUF` is split into two 128-byte halves, one per call depth parity,
    so `RET` resumes the caller with no DMA. Cost: +32 B IMEM.
  - Engine ROMs each link their own libk64 + kgfx (engine d275270), default NOCOLIDX CMD2.
  - Results against std: fps −1.9%, city_2p −2.2%, tps_2p −0.8%, shmup −1.4%; plat3d and
    fight3d unchanged. RDP output bit-identical.
  - Measured and not built: tri snakes (≤1-1.5% RSP); occlusion plane (city_2p 3.2% of
    triangles and 1.2% of RDP with the best occluder per view, tps_2p 0.4%); automatic NOFOG; REJ.
- Round 4 (2026-12-15, KGFX.md "Per-variant scheduling"):
  - `tools/kgfx_sched.py` (d4ccf842) builds each `k64_library` variant as a flat source. The
    piece ifdefs are resolved and `vtx` / `light` are rescheduled by RSPL. Deterministic, cached
    by hash. The std output is unchanged.
  - NOFOG `vtx_iter`: 56 → 53 model cycles. Measured −0.9..−1.4% on the same workload, and
    −1.3..−2.5% per triangle against the default. Round 3's "NOFOG is slower" was the field
    mix. Engine (5cf16df): plat3d, tps and fight3d take NOFOG; RDP output is identical.
  - `aud_gather` rescheduled (b085e62f): −9.8% in that loop, demo 11 RSP −5.6%, bit-exact.
  - REJ: hot loops identical, no change. Two-triangle setup: still doesn't fit; at most 304 B
    free vs ~480 B.
- Left:
  - Two-triangle lane-parallel setup: needs ~480 B. It would need something moved out of
    resident IMEM into an overlay first.
  - The AUDIO DMEM slot (1136/1144 B, wrapping voices); `aud_pos_ok` (9% of demo 11).

## Idea — baked geometry format for the RSP (user, 2026-11-02; not started)

Static geometry is baked offline (models, ported static lists), so the command format is
free. Proposal, by expected gain on RSP-bound scenes:
1. **Meshlets with cluster culling**: the baker cuts meshes into clusters (<= 32 vertices,
   ~40-60 triangles) with a bounding sphere and a normal cone. A kgfx op tests sphere vs
   frustum and cone vs eye (a few vector ops) and skips the cluster before any `VTX`:
   back-facing and off-screen clusters cost neither vertex transform nor triangle setup
   (today they are transformed, then culled per triangle after the NZ sign).
2. **Snake / strip indices** inside a cluster (in the style of a "tri snake": each new index
   makes a triangle with the previous two, one direction bit, restart marker): ~1 byte per
   triangle instead of ~4, less command DMA (`dma_wait` ~10 % in RSP-bound ports). Setup is
   not shared between neighbours (measured: edge / gradient reuse does not pay, KGFX.md).
3. **Vertex cache order** at bake (Forsyth-style) so each cluster loads each vertex once.
Measure with `prof_rsp.py --timing` on a model demo and a ported level before / after.

## Done — core audit and performance pass (user, 2026-12-08; done 2026-12-09)

Core only: the showcase demos (100-104, 68) were the fixed load for the measurements, they are
examples, not the target. Details and numbers in the internal audit / baseline notes.

- **Audit** (six read passes over hal, rdp, kgfx C + ucode, tex, audio, crt0, threads, heap, models,
  streams, SDF / video / post ucodes; 111 findings: 3 high, 23 medium, 85 low), fixed in ten
  batches: SYNC_FULL of `k64_rdp_finish` no longer races DPC_END, `MI_INTR_DP` cleared after the
  RSP's SYNC_FULL, kgfx lists keep a reserved word so END / RET are never dropped (a command that
  does not fit is dropped whole); texture state caches forgotten with `k64_rdp_forget` and after
  kgfx tasks, TMEM residency invalidated by the real range, TLUT residency; PI queue invalidates
  the destination on completion; `k64_dcache_invalidate` writes back the edge lines; heap under an
  IRQ lock; kernel stack canary in threads; bounded CALL / RET / VTX in the ucode; emitter asserts
  and bounds in models, BSP, megatex, streams, tracker, video, ULC, SDF, post.
  `k64_f2fx16` stays floor on purpose (rounding moved the clip results of 04_rsp through
  `k64_mtx_to_fixed`).
- **Frame pipeline** (KGFX.md "Frame pipeline"): triple buffering by default,
  `k64_display_next(prev)` (build list N+1 while the RDP drains N), frame cap
  `k64_display_set_min_fields(n)`.
- **Geometry / materials**: `k64_geo_cells_*` (quad ranges split by frustum cells: sky dome and
  cloud cap send only the azimuth sectors in view), model LOD by size on screen with welded far
  LODs (`k64bake model --lods ...w`), `K64_MAT_ZFIRST` (depth write without test for the first
  ground layer: cheapest Z mode on the console), bakers `k64world --draw-facing` / `--draw-pvs`,
  `k64bake model --painter` (Z-less baked painter's order).
- **kgfx audio**: software-pipelined gather loop (`aud_gather` -43 %, output bit-identical).
- **CPU (2026-12-09)**: `k64_sky_update` -63 % (dome colour once per distinct point, clouds rewritten
  only when their colour / cover change), `k64_dcache_writeback` / `_writeback_invalidate` four
  `cache` ops per pass (-52 %), `k64_geo_faces_mask` unrolled (-58 %), water height queries without
  divides or unused sums.
- **Tried and dropped**: kgfx command-list prefetch (two 128 B CMDBUF halves): < 0.2 % RSP in
  kestrel64 (the RSP DMA queue is in order, the wait moves to the output write). The IMEM it needed
  (std without CULL, 208 B) was reverted with it: `std` = CULL GBICC, IMEM as before. Also dropped
  with numbers: mixer SRCBUF double buffer, sky in one pass.

Open, hardware only (kestrel64 does not reproduce them; fidelity work pending there too):
- RDP hang when DPC_END is extended during a SYNC_FULL, and the stale `MI_INTR_DP` flag: fixed,
  to confirm on a console under load (101_drive / 104_city, 10 min).
- AI DMA buffers ending on an 8 KB boundary: workaround in, to confirm (22_reverb / 37_stream).
- kvid unaligned `lw` (kvid.S): assumed to work on the RSP; fallback = widen `mode` to 32 bits.
- SYNCs per texture load in `k64_tex_load_cmds`: kept; trimming them needs a console check.
- Any ucode DMA-latency work (prefetch, ksdf / kvid / kpost waits): the emulator models neither RSP
  DMA latency nor RCP bus contention, so it is measured on hardware or not at all.

## Done — RDP command stream optimisation (user, 2026-11-04; done 2026-11-05, docs/RDP-STREAM.md)

Heavy 3D scenes are RDP-bound (fill rate, TMEM reloads, RDRAM latency). Scope: only what
changes the 64-bit RDP stream that kgfx / the SDK emit (no high-level wrappers, no
libultra-style macros). Measure every item with `kestrel64/tools/rdpframe.py` (area per
render state, redundant loads, estimated HW cost) and on a console where it matters.
1. **16-bit formats**: RGBA16 colour buffer and 16-bit textures by default (half the RDRAM
   traffic of 32 bpp, cheaper blender RMW). Z is always 16 bit on the RDP; audit that the Z
   path costs no extra pass (Z compare + update only where the material needs them;
   `Z_SOURCE_PRIM` for flat decals / 2D).
2. **TMEM / TLUT**: sort draws by texture + TLUT before emission (bake time for static
   geometry, per-bucket at run time) so `LOAD_BLOCK` / `LOAD_TILE` / `LOAD_TLUT` only go out
   on a change; tile lines and TMEM addresses on 64-bit boundaries; `LOAD_BLOCK` over
   `LOAD_TILE` where the texture is contiguous.
3. **Fill rate / RMW**: draw order opaque (1-cycle, no blender read) -> coverage-AA opaque ->
   translucent last; opaque front to back so Z rejects before the blender; 1-cycle by
   default, 2-cycle only when the combiner/blender equation needs it (fog, mip LOD, two
   passes).
4. **Syncs**: emit `SYNC_PIPE` / `SYNC_TILE` / `SYNC_LOAD` only on a real hazard (state or
   TMEM written while a primitive may still read it), tracked in the emitter; rdpframe audit
   of the redundant ones. One `SYNC_FULL` per frame.
5. **DPC submission**: feed the RDP in large chunks (`DPC_END` bumps, not one per command),
   keeping the command FIFO busy without CPU spin; respect the DPC_START/END vs SYNC_FULL
   hazard (no restart while a SYNC_FULL is in flight).
6. **Combiner**: simplest equation per material (flat, shaded, textured, textured*shade),
   unused inputs zeroed so 1-cycle fits; one combiner state per sorted bucket.
Deliverable: concrete word layouts / emitter changes in kgfx and the SDK list routines, with
before/after RDP cost per scene.

## Done — k2d 2D sprite microcode (user, 2026-11-05; done 2026-11-06, docs/K2D.md)

Standalone RSP task for `k64_kgfx_sprites_t` batches (`k64/k2d.h`): eight sprites per vector
pass, bit-identical to `k64_2d_sprites` / kgfx SPRITES (demo 78, in the self-tests). 480
scaled sprites: RSP 338 us vs 698 us for the kgfx overlay, CPU 324 us vs 1257 us on the CPU
path. Rotated batches go to kgfx's SPRITES overlay (2026-11-08). Next: k64sdl blits / sprite batches on it.
Showcase: the default 2D boot logo of 2026-11-08 (in git history). Since 2026-12-25 both boot logos are
asset-free relief lit per pixel through the TLUT (docs/LOGO.md): 2D ~21 KB, RDP only; 3D ~29 KB, kgfx.

Done 2026-11-08 (docs/K2D.md "Rotated sprites", "Planes"): **rotation on the RSP** (ROT
batches through kgfx SPRITES) and **planes** (`k64/plane.h`): SNES mode 7 affine view, Saturn
RBG perspective floor and "screen over" infinite plane, as a homography drawn by kgfx (CPU
quadtree walk only); `tools/k64plane.py` baker, `k64_pal_cycle` palette cycling. Demo 80: an
original kart racer (8 karts, 3 laps, 60 fps; plane 4.0 ms CPU incl. 2.4 ms RSP wait).

Done 2026-11-12 (demo 80 kart racer, full game): four courses with their own vehicle (asphalt
circuit with cars, hills with cars + FLAT / PSEUDO 3D view (per-line raster road with height,
crest occlusion), sky lanes with drones over clouds, sea with boats and waves), start menu
(single race: track + vehicle AUTO / CAR / DRONE / BOAT, usable on any track (boats bob on the
waves only on the sea) + class LIGHT / MEDIUM / HEAVY; championship over the 4 tracks with points
and standings), 2-player split screen. All art procedural (`make_assets.py`), planes in ROM
(copied to the heap per course), everything drawn by kgfx / k2d / raster. kestrel64, 60 fps:
1P 8-12 ms CPU, 2P 10-14 ms CPU (no cache cost). Left: sound, ghost/time trials, 3-4 players.

Done 2026-11-12 (demo 80, second pass): split screen for 1-4 players (`k64/split.h`; 3 players
leave a free quarter with the minimap; a pad that is not touched = autopilot), racer select
panel with 8 original racers (humans, standing animals, a robot; portraits, per-player cursor,
AI takes the rest), 24 original vehicles (8 racers x car / aircraft / boat, same rider in each
category, 32x32 CI4 sheets with 4 views + flip), vehicle choice AUTO / CAR / BOAT / AIR, per-racer
stats. Generated by `make_vehicles.py`.

Done 2026-11-12 (demo 80, third pass): items (item boxes on the courses: homing / straight rocket
that spins the rival out, timed shield, boost, oil, mine, magnet; HUD slot per player, AI uses
them) and BATTLE mode (menu MODE = BATTLE, BOTS 8/16/24/32/40, new procedural arena, 3 balloons
each, last one standing or most hits at the time limit; 1-4 humans in split screen). Cheap
crowds: staggered AI, dx fast-reject for collisions, off-screen cull, far racers as colour dots,
scenery + same-model racers batched. kestrel64, no cache cost, CPU ms: race 1P 7.8, 2P 11.0, 4P
15.5; battle 40 bots 1P 9 (60 fps), 4P 16.9 (just over: 24 bots 15.5, 32 bots 16.5); in 4P
the cost is mostly the 4 views, bots add ~0.07 ms each. Items sheet + arena: `make_items.py`.

Done 2026-11-08 (docs/K2D.md "Raster effects"): **raster effects** (`k64/raster.h`) as k2d blit
lists: per-line scroll / line select / palette split, column scroll, windows (iris, diamond,
band; solid or translucent, inside / outside), dithered gradients, `k64_pal_fade`, sprite
flash mode. Demo 81: lake / arena / flag scenes with wipes, 60 fps, 1.7-3.2 ms CPU.

Done 2026-11-15 (docs/K2D.md "Big sprites"): **big sprites** (`k64/bsprite.h`, `k64bake.py sheet`):
64..128 px CI8 frames with their own texels, one 32-byte TEX record each, texels loaded by the RSP
in TMEM bands, flip baked into the sheet, palette swaps as extra TLUTs. Demo 108: parallax +
about 30 shaded animated sprites, CPU 1.4 ms, RSP 0.5 ms. Procedural art (`demos/common/spr*.py`).

## Done — big scenes and UI (user, 2026-11-10)

Swap slabs in `k64/vm.h` (demo 79). `+split` in the model baker: textures over TMEM cut into
tiles at full resolution (docs/MODELS.md). `k64/world.h` + `k64bake.py world`: static scenes in
sectors, kgfx sublists per material, baked PVS (docs/WORLD.md). `k64/ui.h`: menus, panels, bars,
dials (docs/UI.md). Demo 82, an original circuit, covers the last three: PVS and frustum images
identical at 24 points of the lap, 3D 12-25 ms in kestrel64. Not run on hardware yet.

## Done — dialogue text box (2026-11-15)

`k64/textbox.h` (skinned typewriter box, pages, choices, speaker tab, portrait, all textured, drawn by the RSP) + `k64/dlg.h` / `tools/k64dlg.py` (baked dialogue graph, cmake `DIALOGUES`). Demo 106, docs/TEXTBOX.md.

## Done — CPU to RSP audit of the public API (user, 2026-11-10)

Every public function that emits RDP commands, measured against the demos (CPU and RDP stream
sweeps over the 104 ROMs).

Moved or fixed: mirror (`k64_mirror_emit`, demo 65 CPU 1.77 to 1.20 ms), text and fonts
(`k64_font_target`, docs/FONTS.md, demo 20 CPU 2.0 to 0.02 ms for static text), palette loads
through their own tile (dead SYNC_TILE gone: chapel 12996 to 324 clk of waste).

Stays on the CPU, on purpose:
- `k64_distort_grid/apply`: the offset field changes each frame and deciding the pieces is about
  three quarters of the cost. Emission is the rest, so a list saves nothing. Not for per-frame use
  in ports.
- `k64_2d_blit`: one texture load per sprite. Batches of one atlas have `k64_kgfx_sprites`.
- `k64_rdp_tri` and `k64_rdp_tex_rect` used directly by the RDP tests (demos 03, 09, 54).
- Setup-only paths and boot logos.

`k64_model_draw_mats`: batches with no triangles at the LOD are skipped, and a batch with the same
load / modes / geometry mode as the last one drawn sends only what changes. The model block also
lost its second SYNC_PIPE (the load starts with one). 40_materials 100 to 0 clk of waste, 100_sea
400 to 100, image identical.

`k64_toon_rebind` (with `k64_mat_bind_modes`): from the second toon object on, only the
untextured ink was bound in between, so the matcap stays in TMEM. 63_toon texture loads 6 to 3,
image identical.

Regression found by the sweep: when the perspective W headroom went from 0.5 to 0.25 (a7d5c16),
triangles with perspective off (2D) got s and t halved. That hit rotated sprites, both the CPU
path (`k64_rdp_tri`) and the kgfx sprite overlay. On the CPU, equal 1/w now keeps W = 1.0. In kgfx,
the rotated-sprite vertices get 1/w = 2.0, which costs no extra instruction (it is set in a branch
delay slot). 38_sprites self-test passes again (0/70) and so does 47_sdf "turned" (CPU vs RSP
864 to 28 px). 3D images are identical (10_trex, 40_materials, 61_fx).

Left because it does not pay: redundant texture loads across baked sublists (105_models 9 of 71,
61_fx 6 of 81, 76_rdpstress 24 of 265, about 0.04-0.08 ms). In 105_models they are page loads of
chunks whose triangles the RSP culls (nothing is drawn between two loads) and a page the caller
already bound. The `KGFX LAZYTEX` variant (docs/KGFX.md) already holds such blocks until a
triangle survives culling. It does not fit in the standard build next to CULL and GBICC.

## Near term — demo 80 kart racer, left (user, 2026-11-12)

Main game done 2026-11-12 (see the "Done" entry above). Left:
- pseudo-3D view only on the hills track;
- ~~no sound~~ (done 2026-11-15: music, engines and sfx mixed on the RSP); no time trial / ghost;
- 4 players: the scenery of each small view is drawn in one batch before the racers (no depth
  interleave) to save texture switches;
- battle 4P with 40 bots is ~0.2 ms over 60 fps (a cheaper LOD / fewer views' scenery would fix it);
  items and battle not played by hand with a pad (autopilot only); no battle teams, no item
  balance pass;
- check by hand with a pad (tested headless with `K64_KART_TEST` only): the standings
  screens, 2P on courses 0/1/3, tight bends (minimum radius 17-26 vs track half-width 46).

## Open — scaled text shows slivers of neighbouring glyphs (2026-12-24)

Seen in a game HUD made with the engine: text drawn with `k64_font_set_scale` shows bits of other letters at the glyph
edges. Probable cause: the bilinear filter reads the next glyph's texels in the atlas. Options: one empty texel around
every glyph in the font baker, or a half-texel inset of the rectangle. Not investigated.

## Near term — kgfx

**k2d: LOAD_BLOCK for full-pitch bands — done 2026-11-14.** TILE records (32 × 32 CI8) and TEX
bands with a power-of-two pitch load with one LOAD_BLOCK (CI8, dxt = 16384 >> log2 pitch, exact);
other pitches keep LOAD_TILE. The CPU passes log2(pitch) in TEX `c[2]` (0 = LOAD_TILE: the RSP
has no multiply / divide). The load tile (7) gets line 0 for those pitches: LOAD_BLOCK moves its
TMEM pointer by T × line, so a non-zero line spreads the rows apart (the first try striped every
odd row). 0 px diff on the 2D logo, demos 80 and 81 (60 frames each). RDP TMEM GCLK per frame:
logo 12730 → 3406 (total RDP −13 %), demo 81 29337 → 23990 per flip, but its loads per flip fell too (234 → 205): per load
~125 → 117 GCLK, ≈ −6 % (many 1-row line-scroll bands). RSP cycles:
logo +0.3 %, demo 81 +4 % (≈ 0.04 ms, the per-band LOAD_BLOCK words). k2d IMEM 4088 / 4096.

**Modular microcode (user, 2026-11-05) — done 2026-11-05 (docs/KGFX.md, "Pieces").** kgfx is
`src/rsp/kgfx/`: one file per section (IMEM / DMEM order) + one piece file per optional
piece (CULL, TRI4, AUTOSYNC, GBIGEOM, VTX12, GBICC), manifest `src/rsp/kgfx/PIECES` (pieces
with needs / excludes, presets std / libultra, command table as `op` lines).
`tools/kgfx_pieces.py` builds each game's top file and `cmd_table`; a game lists presets /
pieces in `k64_library(... KGFX ...)`; IMEM / DMEM / slot overflow fails at assembly
(`.assert`). Every earlier variant assembles bit-identical. `kgfx_pieces.py --budget` prints
the IMEM / DMEM / overlay cost of each piece, `--layout` ranks the neighbour selections on a
game's command trace (was `tools/kgfx_layout.py`).

1. **Cheaper triangles** (docs/RDP-MODES.md): triangle setup is ~75% of kgfx RSP cycles.
   Coplanar QUAD gradient reuse measured as a net loss, edge 1/dy reuse saves ~0 (the
   reciprocals are dual-issued with scalar work), both in KGFX.md.
   (Done: s/w, t/w carry 16 fraction bits; they were rounded to whole s10.5 units, off by
   tens of percent at the far vertex of a high W ratio triangle. The 08 "purple wall"
   streaks are the texture's own diagonal noise, magnified. 2026-10-31: 1/NZ x8 folded into
   the Newton-Raphson step, −5 instructions per triangle, 17_culling −1.0% RSP instructions; the
   1/w x2 likewise in vtx_iter, −3 per vertex pair, −0.6%; clip flags repacked (new bit
   layout), −8 per vertex pair.)
2. **RSP cycle budget** (`tools/prof_rsp.py --timing`, `--fields N` for a deterministic
   window): done so far — asynchronous MTX/LIGHT/TEXGEN DMA, double-buffered OUTBUF flush,
   face cull overlapped with the reject tests, pipelined `light_loop` and `texgen_loop`,
   branch-free NZ bit length, early horizontal-edge mask, dispatch without load-use stall
   VTX prologue (overlay check folded into the dispatch table, precomputed pass jump,
   loop constants set during the DMA wait; ~135 -> ~120 cycles per `VTX`), triangle setup
   scheduled around the store-after-load stall, branch-free smallest W, face cull right
   after the NZ sign (one branch for reject + clip), vertex references as DMEM addresses
   with an OR-only flag test (the AND only out of line)
   (T-Rex 801k -> 538.8k cycles, envmap 225.7k -> 166.0k, both with the 16 fraction bit
   s/w, t/w). Left: the `tri_nok` store tail is scalar-bound (packing the Z block into one
   vector breaks the DY accumulator chain, ~0.5%); overlapping or sharing the cull product
   across the two triangles of a `TRI` does not pay (KGFX.md). The `VTX` loop (2026-10-31,
   after the clip flag repack) is vector-bound: 56 VU + 45 SU ops, modelled 60 cycles per
   pair; moving z / 1/w out of the 4 `vmov` (ssv stores: 66, vmrg: 67) models worse. The rest
   of its fixed cost is mostly the input DMA wait.
3. **Audio** (docs/AUDIO.md): mixer overlay done (RSP-RESIDENCY step 4), VADPCM decode
   overlay + encoder + CMake SOUNDS done, volume ramps done, effects bus (aux sends +
   low-pass / echo / stereo reverb; CPU 1.71 ms or RSP fx overlay 0.45 ms per buffer). RSP-RESIDENCY step 2 (region
   tags) waits for a second microcode.
   **Compressed music codecs** (user, 2026-11-02; not started): a generic MP3 decoder in the
   SDK, as much of it on the RSP as possible (IMDCT, polyphase synthesis filterbank, stereo
   and requantisation as vector stages; the CPU keeps only the bitstream / Huffman side), fed
   by `k64/stream.h` from ROM or SD. Own implementation from the ISO spec, nothing copied.
   Next to it, a high-ratio low-bitrate codec in the style of what other N64 SDKs ship (an
   Opus-like MDCT codec), to weigh against MP3 and VADPCM on ratio / RSP cost / quality.
   **ULC reviewed 2026-11-06** (https://phoboslab.org/log/2026/11/n64-ulc-codec, format
   github.com/Aikku93/ulc-codec `FormatSpecs.md`, Unlicense): full-band MDCT (sine window,
   block 2048, transient sub-blocks N/2..N/8 with overlap scaling), M/S stereo, no entropy
   coding: a nibble syntax (coefficient = x*|x| * 2^-(5+q), zero runs, quantizer change, noise
   fill, stop), CBR / ABR / VBR, 32-256 kbps at 44.1 kHz stereo. Reported on HW for a 44.1 kHz
   stereo track: ~4 % CPU (nibble unpack) + ~5 % RSP (IMDCT, lapping, interleave), ~4x
   ADPCM's cost, 16-bit Q1.14, DMEM 3 KB (1024 block + 512 lap), its RSP code fills a whole
   4 KB IMEM. Against our VADPCM (3.56:1 = ~144 kbps mono 32 kHz, ~400 kbps stereo 44.1 kHz;
   RSP 128 us per 2048 samples, ~0.55 % of the RSP for a stereo 44.1 kHz stream):
   - **Does not replace VADPCM**: sound effects, instruments and voices need random access,
     pitch, frame-exact loops and many voices at once; VADPCM does that at a quarter of the
     cost. ULC is a music / long-stream codec only (2048-sample blocks + a block of delay).
   - **Its gain is size** (3-6x below VADPCM at equal or better quality, per the article; no
     A/B of our own yet). Music and voices go in the ROM by default (SD streaming is a
     workaround, not the default path), so size does matter: a 3-min stereo 44.1 kHz track is
     ~9 MB as VADPCM, ~2.2 MB as ULC at 96 kbps. **Verdict: ULC is the codec for music /
     long streams in ROM**, VADPCM stays for sound effects and instruments. ~5 % RSP + ~4 % CPU
     for one stereo stream is affordable next to the size win.
   - **Built 2026-11-06** (`k64/ulc.h`, demo 77, docs/AUDIO.md "ULC music"): own CPU decoder
     from FormatSpecs.md (Q24 / Q31 fixed point, 74-79 dB SNR against the reference), player
     on the stream pattern, baker `tools/k64ulc.py` over the reference encoder (`K64_ULCENC`).
     44.1 kHz stereo: 9.6 ms per 2048-sample block (20.7 % CPU), 21.6 ms (46.5 %) with
     `KESTREL_CACHECOST=1` (D-cache bound).
   - **DCT-IV on the RSP: done 2026-11-06** (`k64_ulc_rsp`, standalone ucode `src/rsp/kulc.S`,
     own six-step FFT design, nothing from libdragon; docs/AUDIO.md "ULC music"). First version
     synchronous (RSP idle required, like k2d); **RSP arbiter done 2026-11-12** (`k64/rsp.h`
     jobs, docs/AUDIO.md "RSP arbiter"): ULC runs with kgfx tasks in flight. Bit exact against its C model (`ulc_host --rsp`, demo 77);
     79 dB / max 6 LSB against the CPU path. 9.6 -> 6.6 ms per block (14.2 %); stereo
     overlap (RSP runs one channel while the CPU unpacks / windows the other) -> 5.9 ms (12.6 %);
     32-bit word packing in ulcr_prep / ulcr_fetch -> 5.6 ms (12.1 %); M/S mix fused into the side channel's window -> 5.5 ms (11.9 %). Left: post-twiddle / window / lap
     on the RSP.
     Earlier plan, kept for the record: IMDCT on the RSP (nothing taken from
     libdragon's `rsp_ulc.S`): one kgfx overlay cannot hold it (slot ~1.1 KB), so split into
     overlays (pre-twiddle + FFT passes, post-twiddle + window / lap) run as records in the
     kgfx list like the ADPCM decode, lap state in RDRAM; the nibble unpack stays on the CPU.
     Reviewed 2026-11-06: kgfx IMEM is full (cold overlay at margin 0, all 8 overlay slots
     and opcodes 0x10-0x1F used), so the overlay route needs a sub-op scheme first. The other
     route, a standalone ucode like k2d (docs/K2D.md), needs the RSP idle when it starts, and
     the ULC player runs from the main loop while kgfx gfx / audio tasks are in flight: it
     waits for an RSP arbiter (gap #2, residency step 2: queue standalone tasks between
     kgfx tasks). Order then: arbiter first, then `kulc.S` (in the end kulc went first, with
     the RSP-idle rule; the arbiter is still what games with kgfx tasks in flight need).
   - **Against the MP3 plan above**: the article argues an RSP MP3 costs more (Huffman, bit
     reads, hybrid filterbank) and compresses worse than ULC; if a compressed music codec is
     ever built, ULC first.
   - Pending: the A/B listening test (ULC 96 / 128 kbps vs VADPCM vs PCM16 on the same tracks;
     WAVs made, waiting for the user's ears).
   - **Lossless pass over VADPCM streams** (user, 2026-11-12; DONE 2026-11-12): `.k64s` format 2,
     static canonical Huffman per stream (header byte / payload byte tables), blocks of 128 frames
     coded independently, block table for seek / loop, ON by default in the baker
     (`k64bake.py stream --no-compress` for plain). 0.67-0.77 of the VADPCM size on 6 game-music
     22 kHz tracks (0.668-0.774; zlib per block gave 0.79-0.84), bit-identical decode (host test
     + demos 37 / 43), ~186 VR4300 cycles per frame = 0.27 % CPU per 22 kHz mono voice (about
     0.8 % for 32 kHz stereo). Details: docs/AUDIO.md "Lossless pass". Sound-effect banks loaded
     whole are not covered yet. ULC stays the high-ratio route for music (`k64_ulc_rsp`).
4. **Model path cost** (docs/MODELS.md, demo 10_trex): fewer `VTX` (chunk group order
   done: 347 -> 310 switches; chunker fill: 420 -> 374 `VTX`), static-mesh variant of the baker
   (done: demo 12_static), 2-cycle presets (done: kgfx FOG + `K64_OM_2C_FOG_SHADE`,
   `K64_CC_2C_*`, demo 12), LODs (done: `--lods`, `k64_model_draw_lod`, demo 10 with
   four; the decimator's floor went from ~1070 to ~370 T-Rex triangles with cross-bone
   collapses after the floor, the texture seams are what stops it now).
   CPU prepare under the RSP (double-buffered model buffers) is done.
5. **tiny3d adaptation layer** for A/B comparisons (tiny3d on libdragon vs the same scene here).
   Done for 00_quad, 01_model, 03_objects (docs/TINY3D-AB.md): 60 fps on both sides; under
   stress the compat is CPU-bound (rspq interpreted on the CPU) and its RSP part ~18% slower
   per triangle. Since 2026-10-31 the layer emits kgfx straight into the list (no rspq words
   interpreted on the CPU) and all tiny3d examples were A/B'd (docs/TINY3D-AB.md); next:
   Junkrunner / SpookyIluha targets below. Block memoization
   (rspq block runs replayed as kgfx sub-lists) is parked on branch `wip/compat-memo`
   (03_objects matches, 01_model breaks after a partial recording).
6. **Megatextures** (docs/MEGATEX.md, branch `feat/megatex`): `k64/megatex.h` streams one
   large unique texture from ROM in TMEM-sized pages (per-page palettes, gutter for seamless
   bilinear, quadtree LOD with ancestor fallback, LRU slots, DMA budget per frame), baker
   `k64bake.py megatex` + CMake `MEGATEX`, demo 68_megatex (2048² CI4 terrain flyover).
   Open: hardware numbers (node sort by page dropped: 0-1 fallback nodes per frame; patch build
   cost hidden since demo 68 is RSP-bound, MEGATEX.md).
   Surface mode + demo 70 (chapel of the N64 Megatextures Tech Demo): RDP 40% busy at 640x480
   against the original's 69% (MEGATEX.md); the record is cached per node (CPU 18.5 -> 8.1 ms, 60 fps at 640x480); the per-node texture bind no longer stalls the RSP (async `RDP` command, -8.1% RSP, KGFX.md).
   **Megatex from SD** (user idea, 2026-10-30): ROM size (~40 MB per 4096² CI8 atlas) is what
   keeps the technique out of games; reading pages from the SD card (`k64/sd.h`, FatFs fast
   seek) lifts it for flashcart users. The streaming is small (<= 16 KB per frame, ~480 KB/s at
   30 fps) but SD latency is far above PI: read runs of pages, prefetch, keep pinned levels.
   Page-source hook done (`cfg.read`, synchronous, demo `70_chapel_sd`: same picture as the ROM
   build from a 2 MB ROM). Packed pages done too (`--pack`, LZ4 per page, demo `70_chapel_pk`:
   ROM 40.9 -> 15.7 MB, same picture). Runs of pages done (one read per run of consecutive
   pages: altar view 832 pages in 662 reads, same picture). Left: a hardware measurement
   (SC64 / EverDrive) only; prefetch / pinned levels if the card turns out slow.

## Done — network play over the cart's USB (user, 2026-12-17; done 2026-12-17, docs/NET.md)

Online games through a PC that relays the cart's USB packets, speaking **N64-NetLib** (github.com/buu342/N64-NetLib, WTFPL; our own wire-compatible code).
Checked in the NetLib / UNFLoader sources; corrections to the first summary: the console library does **no** sequencing (the PC client and the servers run seq / ack / resend; the
console writes zeros there), the PC client never resends what the console sends, connect / disconnect are game defined (only type 0 = heartbeat / ack is reserved),
and a client number is 1..32 (bit n-1 of the recipients mask; the original console `netlib_send` uses bit n by mistake).

- `k64/net.h`, `src/rt/net.c`: header, sequence arithmetic with wrap-around, the UDPHandler engine (`k64_net_link_t`), session API with big-endian write / bounds-checked read helpers,
  output queue, UP / LOST state, tethered (real console) and direct modes; transport through a callback struct, no heap, no blocking. Host test `tools/test/net_host_test.c` (PASS).
- `src/rt/net_usb.c` + `k64_usb_send` / `k64_usb_recv`: UNFLoader datatype 0x27 and heartbeat on the SummerCart64 / 64drive (untested on hardware; the SC64 read-status decode now follows
  UNFLoader). Demo 39 and `tools/k64usb.py` unchanged. EverDrive: not written, requirements in docs/NET.md.
- kestrel64 `--net host:port` / `KESTREL_NET`: the emulated SC64 USB is a FIFO bridged to UDP with the PC client's behaviour (off = no code runs, no cost).
- `tools/k64netserver.py` (UDP relay with up to 32 player slots, 127.0.0.1 by default), demo `112_netroom`, `tools/k64netsim.py`.
- Measured (4 emulators + server on one PC, scripted pads, 40 s): 2 and 4 players PASS clean and with 80 ms RTT + 20 ms jitter + 5 % loss each way (all consoles end with the same hash);
  794 B/s up per player (24-byte state packet at 30 Hz), 795 down per other player; net CPU per frame 41 us (2 players) / 75 us (4), worst 166 us.
- Left: a ROM built with NetLib's own `netlib.c` + `usb.c` against `kestrel64 --net`; real hardware (SC64 / 64drive); the EverDrive 64 (needs its USB register description and
  proof that the cart has USB at all); NetLib's real server and browser; a port that uses it.

## Idea — picolibc instead of newlib (noted 2026-12-17; not started)

The C++ toolchain (`gcc-cxx`, GCC 16.2) ships newlib, and its libstdc++ is built against it. picolibc is smaller (tinystdio
printf, no per-thread reent block, lighter malloc): a few to tens of KB of code and RAM, not measured. Speed hardly changes (the
C library is about 1-2 % of a game frame, mostly memory copies). Cost: rebuild libstdc++ for picolibc and check what the ports
use of newlib (errno slot, file calls, the thread stand-ins). Worth it first for C-only ports or when a port runs short of RAM.

## Medium term

### Canvas renderers (docs/RDP-MODES.md)

Low-res canvas computed on the RSP, upscaled by the RDP (1-cycle bilinear strips, or COPY of
CI8 + TLUT). Demos: Comanche-style voxel terrain, then the SDF ray marcher below. Run
09_rdp_bench on hardware to calibrate FILL/COPY and per-primitive costs.
Voxel terrain done on the CPU first (demo 71_voxel, 2026-10-30: 160x120, ~15 ms in kestrel64,
self-test PASS). An RSP version is gather-bound (one scalar load per map sample, and the map
does not fit DMEM, so depth lines would be DMA'd in strips): measure the CPU one on hardware first.

### Fur shells (idea, user 2026-10-30; do not start without an order)

Shell fur: the mesh drawn N times pushed out along its normals (kgfx vertex offset per pass),
each pass an alpha-tested noise texture with fewer strands surviving as the shell grows, shade
darker at the root; fins on the silhouette optional. Budget: fill rate (N layers of coverage),
so few shells (4-8) on small screen areas, cut by LOD. Showcase with own generated models: a
bumblebee, a fox, a squirrel, a cat, and a grass patch (the same shells on a ground plane).

### SDF microcode + demo

**Done**: 2D SDF fonts / shapes on the RDP (`k64/sdf.h`, CMake `SDFS`, demo 47_sdf), SDF
meshing on the RSP (microcode ksdf, demo 48_sdf3d) and the low-res ray marcher (ksdfr, demo
49_sdfray, RSP = CPU reference pixel for pixel). The plan as first written:

Signed distance fields on the RSP. Budget: 62.5 MHz, 8 lanes. Full-screen per-pixel ray
marching is out of reach (320×240 × ~32 steps × ~20 ops / 8 lanes ≈ 6 M cycles/frame), but:

- **3D ray marching at low resolution**: 80×60 (4800 px → 600 lane groups × 32 steps × ~20
  ops ≈ 0.4 M cycles ≈ 6 ms) or 160×120 at ~4× that; the RSP writes an RGBA16/I8 texture,
  the RDP upscales it with bilinear texture rectangles (and can composite polygons over it
  with z). Scene SDFs as a small instruction list (sphere, box, torus, smooth union) the
  ucode interprets per lane group; normals by central differences or analytic per primitive.
- **2D SDFs**: SDF glyphs/shapes rendered by the RDP itself (I8 distance texture + alpha
  compare / combiner threshold) — crisp scalable text and UI at no RSP cost; the ucode only
  needed for generating/animating fields.
- Demo: animated raymarched blob scene (smooth union of spheres) at 80×60 → 320×240, plus
  SDF text overlay. Measure fps on kestrel64 with RSP timing.

### Raycast module (`k64/raycast.h`) — registered 2026-11-13, columns backend done 2026-11-14 (demo 84, docs/RAYCAST.md)

Native helper for Wolf3D-style engines (the SDL path above only covers software-rendered
ports). Pieces: (1) grid map + DDA on the CPU (cells, doors, thin walls), (2) wall columns as
compact records (x, top, height, texture, u, shade) turned into TEX_RECTs with dtdy by the RSP
(k2d blit list style; the CPU never builds RDP commands), (3) a 1D per-column depth buffer to
clip billboards (`k64/sprite.h`) against walls. Floor / ceiling reuse `k64/plane.h`, sky
`k64/raster.h`. Demo: small textured maze with doors and sprites.

Done 2026-11-14: grid map + DDA, `krc` standalone microcode (records -> PRIM / column load /
TEXRECT_FLIP, shared loads), transposed CI8 atlas, distance / side shading, fill-band floor and
ceiling, billboards with a per-column depth buffer. Done later 2026-11-14: sliding doors / thin
walls with jambs (`K64_RC_DOOR`, `map.open[]`, `k64_rc_free`), sky panorama over open cells
(`map.sky[]`, `rc.sky_first/sky_cols`; specialised cast, DDA with incremental map index).
Done 2026-11-14: textured floor / ceiling (`rc.floor_plane/ceil_plane`, plane.h with a
ray-visibility cell mask, depth cue, RDP state inside the kgfx list, async draws overlapping
the CPU; demo 85 ~0.9 ms per plane, docs/RAYCAST.md). Left: `K64_RC_WORLD` backend.

Demo design (user, 2026-11-14) — own game, ancient Egypt, all assets original:
- Setting: temple / tomb grid map with arches, sandstone walls, hieroglyph panels, torches,
  doors; sky over open courtyards.
- Player weapons: sword (melee), spear (throw / thrust), bow (arrows).
- Enemies: animal-headed god warriors (jackal, falcon, crocodile...), sacred cats, mummies,
  scarabs; whatever reads well as billboards.
- Final boss: the pharaoh in a large central arena. Phase 1 on a horse-drawn chariot circling
  the arena shooting arrows, with a health bar; when it is empty the horse bolts, the pharaoh
  falls and phase 2 is on foot with lightning magic (bolts / strikes).

Done 2026-11-14 (demo 85 "Tomb of the Sun King"): 32x32 tomb, khopesh / spears / bow, jackal
gods, cats, mummies, scarabs, falcon archers, ankh / quiver / spear / key pickups, bronze gate
opened by the key, two-phase pharaoh (chariot circling with arrow fans -> horse bolts, wreck,
pharaoh on foot with lightning strikes and orb fans), health bars, damage / lightning palette
flashes, attract mode that plays the level and the boss. SDK side: `k64_rc_overlay`
(screen-space columns: weapon view, HUD bars), sprite flags `K64_RC_BRIGHT` / `K64_RC_FLIP`.
60 fps in kestrel64 (cast 1.5-2.8 ms, sprites + HUD + krc 0.6-2.3 ms, up to ~930 records); one
33 ms frame seen with the chariot close. Then: sliding doors between the tomb halls (open
when the player or an enemy is near), the bronze gate as a door, dusk panorama over the
courtyard and the arena (cast 3.2-3.8 ms there). Left: textured floor in the game.

### BSP levels (`k64/bsp.h`) — registered and first version done 2026-11-14 (demo 86, docs/BSP.md)

Own BSP engine for Doom-format maps (user, 2026-11-14: "motor BSP y un juego propio sobre eso"):
baker turns a WAD map into kgfx sublists grouped in clusters + the map data for game code.
Freedoom (BSD) as test data, WAD outside the repo.

Done 2026-11-14: baker (walls / pegging / flats / sector light, clusters from node subtrees,
REJECT PVS, near version cut in whole-width rows + far version with shrunk textures), runtime
(leaf lookup, PVS + frustum, Doom-style front-to-back occlusion walk over screen columns,
near / far per cluster, blockmap collision with steps / openings, sight). MAP01 long view
50 -> 14 ms worst; occlusion pixel-exact (0 differing px over 1856 frames).
Left:
the own game on top of it. Done later 2026-11-14: masked middles, sky, doors and lifts, things, light changes, animated textures.

Done 2026-11-14: **demo 87 PURGE**, the own game on the engine (Freedoom MAP01-02, sprites
baked as actor kinds with `--actors`, weapon via `k64_bsp_overlay`). 35 Hz tics; 5 monster
classes (hitscan / fireball / melee, sight wake-up, pain, death), barrels with chained
blasts, 16 pickups, pistol / shotgun / chaingun, exits by switch or walk-over, score with kill
combos + purge and time bonuses, intermission, death and restart, attract bot. MAP01: 28
hostiles, 84 actors; 3D 4-23 ms a frame. Sound: 22 Freedoom DS* lumps baked by
`tools/k64wadsnd.py` (787 KB, s16 at native rates), mixed on the RSP in the frame's kgfx list,
panned by position; the free parts of the FB / Z / TEX zones (~2.5 MB) join the heap via
`k64_heap_add_default`. MAP03 (89 hostiles, 5.9 MB blob) loads in parts with `k64_bsp_load_rom`.
Keys: blue / yellow / red cards and skulls picked up into `bsp.keys`; locked doors refuse the use key and say which key. Bot (attract mode): navigation grid baked per map, flood + route every 8 tics to keys, items it can take, hostiles, then the exit; weapon switch, breaks off for health when hurt. MAP01-12 in the ROM (56 MB; all load, MAP11 572 actors, MAXENT 768); 3D us per frame avg / max: MAP01 9.2 / 12.3 ms, MAP04 15.2 / 19.8, MAP05 21.0 / 38.9, MAP06 12.1 / 19.6, MAP07 7.2 / 12.8, MAP08 10.1 / 19.7, MAP09 10.1 / 16.2. MAP10-12 (2026-11-14): `--near-budget` (MAP10 2.2 MB, MAP11/12 1.7 MB), MAP11/12 load without far version, MAP11 draws 64 actors at once (heap); 3D samples MAP10 13.6-19.0 ms, MAP11 7.5-16.2, MAP12 10.7-27.5. Vertical aim help (2026-11-14): hitscan and the bot see and hit hostiles on ledges up to a 0.7 slope, sight at the higher end like the monsters; bot MAP01 15/28 kills alive at tic 2300 (was dead at 1160 with 5). MAP05 cost (2026-11-14): RDP-line bound (Z tri 75 clk + 49 per line: walls cut in 16-row strips, x10 tris; far walls thin and full height); demo 87 draws the far version from 400 units (was 640) and a fixed-view bench (`-DK64_PURGE_BENCH`, 92 views: eye at the spawned actors, 4 headings) went mean 11.2 -> 10.1 ms, worst 30.4 -> 22.0; things are culled by cluster, 86 drawn cost ~3.4 ms; `-DK64_PURGE_VIEW=<n>` holds one view for rdpframe. Left: bot from a pistol start on MAP11 (241 hostiles) still dies; MAP05 still 25-27 ms with 80+ actors in view. Gap (2026-11-14): things and actors are drawn as Z triangles (two per TMEM band, each paying 75 clk + 49 per line); they face the view plane under a yaw-only camera, so each band is a screen rectangle at one depth: a TEXRECT with `K64_OM_Z_SOURCE_PRIM` + PRIM_DEPTH (the PARTICLES way) built by the RSP would halve the lines and drop the triangle setup. kgfx sprite batches (`k64_kgfx_sprites`, k2d) have no Z option; PARTICLES has Z but only power-of-two texel squares; the SPRITES overlay has 0 B spare, PARTICLES 72 B. Expected ~1.5 ms of the ~3.4 ms on the worst MAP05 view. **Done** (2026-11-14): `k64_bsp_things_rects` draws each band as a PARTICLES block (new `K64_PART_K` flag: any texel width, height through the y scale; part overlay 1088 B), mirrored views baked as images. MAP05 worst view: RDP estimate 27.2 -> 24.1 ms; bench mean 10.14 -> 10.05 ms, worst 22.0 -> 21.4 ms.

### Next — gameplay kits per genre, then kestrel64-engine (user, 2026-11-14; engine started 2026-11-15)

Order: (1) 2.5D platformer audit, (2) physics / controller kits per genre, (3) the engine.
Start after the BSP game's left items, in this order.

**1. 2.5D platformers — what the SDK lacks.** Have: `cam/side.h` (side-scroller camera, dead
window, look-ahead), `col/tile2d.h` (box vs tilemap, one-way, slopes), `col/mesh.h` (capsule vs
static mesh, step-up, snap), k2d / kgfx for drawing. Missing:
- **Character controller kit** shared by 2D / 2.5D / 3D (`k64/ctl/platformer.h` or so): jump
  with buffer + coyote time, variable height, gravity / terminal speed curves, air control,
  wall slide / jump, ledge grab, crouch, ladders; tuned by a parameter struct, collision kit
  plugged underneath (tile2d or mesh). **Done** (2026-11-14): `k64/ctl/platformer.h`
  (docs/CONTROLLER.md, demo 88): all of the above + air jumps, one-way drop-through; adapters
  tile2d (box, y down, px) and mesh (capsule, ledges by two rays); demo 88 self-test covers
  every mechanic on both adapters, autopilot clears a 64 x 15 level; ~9 us CPU per tick.
- **Plane lock** for 2.5D on a 3D mesh (move on x/y, z fixed or on a path spline for
  Klonoa-style curved tracks; path-relative camera for `cam/side.h`). **Done** (2026-11-14):
  `k64/ctl/path.h` (polyline, corner-blended frame, projection, `k64_path_cam_side`) +
  `k64_plat_mesh_path`; demo 88 self-test on a bent path (lane within 1 mm, wall stop).
- **Kinematic colliders**: moving / rotating platforms in `col/mesh` (ride: carry the
  character by the platform's delta), crumbling / one-way mesh faces, triggers / volumes.
  **Done** (2026-11-14): kinematic bodies in `col/mesh` (`k64_colkin_t`, attach, carry by
  translation + yaw, push-out in local space, rays see them, `on` for crumbling; one-way =
  one-sided faces already) + `k64/col/trigger.h` (volumes, enter / stay / exit, can ride a
  body); demo 88 self-test.
- Baked level format for 2.5D (tile layers or mesh + plane path) from an editor export.
  **Done** (2026-11-14): `.k64l` (`k64/level.h`, `src/ctl/level.c`, `tools/k64level.py`,
  docs/LEVEL.md): from Blender names col* / kin_* / path_* / trig_* / spawn_*, collision grids
  prebuilt offline, loader only points at the blob. Demo 89 (2.5D side-scroller: path lock
  through a bend, lift + spinning disc, goal trigger) self-test PASS, move ~136 µs / tick.

**2. Physics per game type — standards within N64 limits** (93.75 MHz VR4300, single-precision
FPU, 4/8 MB, RSP vector unit free for batches). Rules for every kit: fixed tick (30 / 60 Hz) +
render interpolation, metres and y up, kinematic first (no general rigid-body solver where a
game does not need one), broadphase by grid / spatial hash (`col/hash.h`), body counts capped
per kit, sub-steps instead of continuous collision, sleeping bodies. Own code from published
methods (papers / GDC talks), never copied.

| Game type | Kit | Have |
|---|---|---|
| 2D platformer / metroidvania | tile AABB kinematic + controller kit | tile2d + ctl/platformer |
| 2D physics puzzles | small impulse 2D rigid bodies (boxes / circles / polygons, ~50) | phys/body2d (demo 90, docs/PHYSICS2D.md; 30 bodies ~3.5 ms / step) |
| Mode 7 / scaling racer | arcade car on a plane, grip curves, wall bounce | veh/arcade; sprite-scaler road `k64/road.h` (demo 92, docs/ROAD.md: segments with curve / hill, k2d scaled sprites far to near, ~1.5 ms CPU) |
| Top-down / shmup | many bullets, hash broadphase, cross queries | k2d + `col/hash.h` `k64_hash_cross` (demo 94, docs/TOPDOWN.md; ~600 sprites, 1.8-2.6 ms CPU) |
| Bullet hell | pooled bullets, baked patterns + scripts, one-pass update + collision | `k64/bullets.h` (demo 107, docs/BULLETS.md; ~540 bullets: update 0.52 ms + draw 0.52 ms CPU, k2d batch) |
| Fighting (2D, 3D on a line) | input buffer + motions, baked frame data and boxes, state machine, rounds, CPU opponent | `k64/fight.h` + `tools/k64fight.py` (demo 109, docs/FIGHT.md; 30 us per tick for two fighters and two CPU opponents) |
| Raycast FPS | circle vs grid, hitscan by DDA | raycast.h |
| BSP FPS | blockmap, steps, sight | bsp.h |
| 2.5D / 3D platformer | capsule vs mesh + controller kit, kinematic platforms | col/mesh + ctl/platformer + ctl/path + col/trigger + level.h (demos 88, 89); 3D preset with orbit cam (demo 95, docs/PLATFORMER3D.md; ~1-1.3 ms CPU / frame) |
| FPS / TPS | capsule vs mesh, hitscan rays, swept-sphere projectiles | col/mesh + `k64_colmesh_sweep_sphere` (continuous, faces / edges / vertices, kinematic bodies; demo 95 orbs and camera) |
| Cars arcade / simulation | vehicle kits | veh/arcade, veh/sim |
| Open city | boxes in sector grid | col/city |
| Props, debris, ragdoll-lite, ropes | 3D rigid bodies sphere / box vs mesh (~16-32) + Verlet particles / constraints | phys/body3d + phys/verlet (demo 91, docs/PHYSICS3D.md; 20 bodies + rope ~1.8 ms / step avg, 6.4 ms peak on mass landing; 2026-12-08: fast verlet step `k64_vf_*`, no leaning edge normals on mesh seams) |

**3. kestrel64-engine** — abstraction layer over the SDK for making games (Godot / Unity /
Unreal philosophy; pyrite64 on libdragon + tiny3d as reference for the idea and UX only, no
code). A **wizard of presets**: 2D or 3D first, then the gameplay type, and each preset wires
renderer + camera + collision / physics kit + controller + scene format:
- 2D: platformer (k2d + tile2d + controller), Mode 7 / scaling racer (raster / k2d +
  veh/arcade), raycast FPS (raycast.h), top-down / shmup (k2d + hash).
- 3D: 2.5D platformer (kgfx + plane lock + side cam), 3D platformer (mesh + controller + orbit
  cam), FPS / TPS (mesh + cam/fps / tps), BSP shooter (bsp.h), cars arcade / sim (veh +
  chase / cockpit cam), open city (col/city).
Pieces: scene / entity format baked offline (rules of the ports apply: no run-time
conversion, render through the RSP), entity lite components (transform, model / sprite,
collider, script hook), material layer (see kgfx "Engine material layer"), asset pipeline
on k64bake, project templates from the wizard. Editor (desktop) later. Own repo (user,
2026-11-14): folder `kestrel64-engine`, its own git repo, using the SDK from outside.

**Pre-engine checklist (2026-11-15; engine started the same day, see below).**
Done — one kit + one demo per preset, each with a self-test:
- 2D platformer: ctl/platformer + tile2d (demo 88). 2.5D: ctl/path + level.h (demo 89).
- 2D physics puzzles: phys/body2d (demo 90). Props / ropes: phys/body3d + verlet (demo 91).
- Scaling racer: road.h (demo 92); Mode 7 racer: plane.h + veh/arcade (demo 80, with audio).
- Top-down / shmup: k2d + col/hash cross queries (demo 94).
- Bullet hell: bullets.h pool + baked patterns + scripts (demo 107, docs/BULLETS.md); 2026-11-15.
- Fighting: fight.h (motion parser, baked moves / boxes, state machine, projectiles, rounds, CPU opponent; line space, so a 3D fighter reuses it) + k64fight.py baker (cmake `FIGHTERS`; `ROM_SHEETS` for sheets over bank 0) + sprfight.py procedural fighters (demo 109, docs/FIGHT.md); 2026-11-16.
- 3D platformer: col/mesh swept sphere + orbit cam + body3d crates (demo 95).
- Raycast FPS: raycast.h (demos 84, 85; 85 holds 60 fps after the column merge).
- BSP shooter: bsp.h (demos 86, 87; 87 with music).
- Materials: material.h + k64mat.py (demo 93), the engine's material entry point.
- Cars / city: veh/arcade, veh/sim, col/city (existing demos).

Pending, to settle in the engine session or alongside it:
- HW: far-texture corruption in 86 / 87 (only on console). Two fixes are in, not yet confirmed
  on HW: SYNC_PIPE after LOAD_TLUT, then libultra sync placement around every load. If it
  persists, test with the far world off (lod) and with a minimum far texture width of 8 px.
- 80 SEA swell done (60 fps 1P / 2P, 2P peak 15.1 ms CPU: little margin).
- 86 / 87 not yet 60 fps everywhere: 87 worst view 19.7 ms (MAP01 view 256 21.9 ms), world on
  RSP / RDP ~12 ms there (Z-writing chunks + lines dominate, ~422 redundant texture loads per
  frame, CPU walk 2.9 ms). Next: sort loads by texture, cut wall overdraw, cheaper walk.
- 87 music mix level to check by ear on HW.
- 93: xlu / add cells faint, delta bind for emboss / shine.
- 95: crate pushing has no self-test assert; HUD title clipped.
- Engine itself: scene / entity blob format + baker, wizard, presets wiring the kits above,
  project templates. Start with one 2D preset (platformer, demo 88 pieces) and one 3D (demo 95).

**Engine status (2026-11-15).** Repo `kestrel64-engine` (own git, SDK used from
outside via `K64_SDK`); plan in its `docs/PLAN.md`, format `docs/SCENE.md`, presets
`docs/PRESETS.md`. Done: `.k64s` scene blob + baker `tools/k64scene.py` (calls k64bake tex /
world, k64level), entity world with lite components + script hooks, run loop, wizard
`tools/k64e_new.py`, presets **plat2d** (demo 88 kit: k2d batch + tile2d + ctl/platformer;
self-test PASS, 0.62 ms CPU / frame) and **plat3d** (demo 95 kit: k64_world + kgfx + level mesh +
orbit cam; self-test PASS, 0.57-1.17 ms vs demo 95 1.13 ms). Next: material layer, animation
states, audio / HUD hooks, then the remaining presets.

### SDL2 adaptation layer (`k64sdl`) for quick PC ports

A subset of SDL2 over the SDK so 2D / software-rendered PC games (OpenTyrian, NXEngine,
Wolf3D, Doom-likes) port with little code change. Noted 2026-10-05. Mapping:

- `SDL_Surface` / `SDL_UpdateWindowSurface` → framebuffer + VI (CPU-drawn, DMA'd to the
  scanned buffer).
- `SDL_Renderer` (textures, `RenderCopy(Ex)`, alpha, colour mod) → RDP texrect / triangles;
  textures over 4 KiB of TMEM drawn in tiles.
- Input (`SDL_GameController`, keyboard events) → pad, keys mapped to buttons.
- Audio (`SDL_AudioSpec` callback) → SDK audio thread feeding the mixer / AI.
- `SDL_GetTicks`, `SDL_Delay`, timers → SDK timers; `SDL_Thread`, mutex, cond → `k64/thread.h`.
- `SDL_RWops` + a stdio shim (`fopen`/`fread`) → read-only file system in ROM.

Order: surface, input, audio, time, threads, RWops first; `SDL_Renderer` on the RDP next.

**Status 2026-11-05 — stage 1 done (SDL 1.2 API, `sdl/`, `docs/SDL.md`, demo 75_sdl):**
surfaces + blits, 8-bit palettized display presented by the RDP (CI8 + TLUT, copy mode; 640x480
in 2.4 ms vs 36.9 ms for the CPU expand path, bit-identical), events / keymap / stick mouse /
joystick, polled audio callback, ticks / timers, cooperative threads + mutex / sem / cond,
RWops over ROM fs + SD. Next: SDL2 entry points (window / renderer / texture over the same
core), a C++ toolchain with newlib for C++ ports, and a large SDL 1.2 game as proof.
SDL + OpenGL (most 3D PC games) needs a GL 1.x fixed-function layer on kgfx: a separate,
larger project, done only if a port justifies it (run-time API translation costs CPU, as the
tiny3d A/B showed). Limits that apply to every port: PC code and data assume little-endian
(convert data at build time or swap on load), 8 MiB RAM, 93 MHz CPU without SIMD. Storage:
everything that can stream (cinematics, music, bulk data) loads from the SD card
(`k64/sd.h`); the ROM holds only the code and the gameplay data that cannot stream.

### Junkrunner (tiny3d game) on the compat layer

Noted 2026-10-27. A complete tiny3d game: https://github.com/lambertjamesd/n64brew2025
(the ROM is in `test_roms/homebrew/`, never in a public repo). Fire test of the tiny3d compat
layer beyond the examples. Not started; prerequisites:

- Check the licence of the repository and of every asset before taking any code or data.
- Inventory the libdragon APIs it uses beyond tiny3d (audio / mixer / wav64, joypad, DFS,
  fonts, sprites, rdpq, display): each one needs an SDK equivalent behind a thin shim
  (reimplemented, not copied) or a rewrite in the port.
- kgfx VTX cost first: 17_culling (dense geometry) is the one tiny3d scene still ~9% slower.
- After the compat/demos merge.

Inventory 2026-10-31 (source e04b1e7 in `_ext/junkrunner`, outside the repo):
- Licence: code MIT (James Lambert). Assets carry no licence of their own: local tests
  only, never in a repo / video. Asset build = Blender 4.5.8 + the game's Python exporters
  (`tools/mesh_export`, own binary formats), `mksprite` (ours), `audioconv64` (wav64),
  `mkasset` (compression: our loader has none, build uncompressed). Save type SRAM 256K.
- 163 C files, 30k lines. Every rdpq / rspq / t3d / tpx / display / joypad identifier it
  uses is already in compat. Missing (uses): **wav64** open/load/play/close + **mixer**
  init / try_play / ch_play / stop / set_vol / set_freq / playing / get_pos (audio.c, 44
  sites: biggest piece, over the SDK mixer); `dfs_open/read/tell/close` (animation clips
  stream from DFS); `dma_read_async` / `dma_write_raw_async` on SRAM 0x08000000
  (savefile, rewind); `vi_delay`, `vi_set_timing_preset`, `register_VI_handler`,
  `timer_ticks`, `console_init/set_debug/set_render_mode`, `ANTIALIAS_RESAMPLE`;
  `<GL/gl.h>` / `<GL/glu.h>` only for `GLenum`, `GL_LINEAR`, `GL_NEAREST` (no GL calls);
  `<setjmp.h>` in the test framework only.

Progress 2026-10-31 (test ROM `compat_sys`, `[sys] ok`): every missing API above is in
compat. dfs handle API (8 slots); `dma_read_async` / `dma_write_raw_async` (SRAM domain-2
timing set on first use); `register_VI_handler` (starts the SDK kernel: a VI thread calls
the handlers, so a game spinning on a volatile flag is preempted); `timer_ticks`; console
no-ops; old ANTIALIAS names; GL enum headers; audio / mixer / wav64 over the SDK mixer and
streams (`compat/libdragon/src/audio_mixer.c`, CPU mixing). Asset side: `audioconv64` is
ours (`compat/tools/k64c_audioconv.py`, mp3 via soundfile); the ADPCM encoder got a C kernel
(a game's 24 min of music in minutes, not hours).

Code builds 2026-10-31: opt-in target `compat/junkrunner.z64` (`-DK64_JUNKRUNNER_DIR=<checkout>
-DK64_JUNKRUNNER_GEN=<inventory_mapping.c>`; the generated file comes from the game's
globals.py, here a local compile-only stub with zeroed locations). Added for it: `sram.h`
(sram_init/detect/read/write), `get_tv_type`, `KSEG0_START_ADDR`; libc math is now
`extern inline` + weak out-of-line copies (the game declares `sqrtf` and defines its own
`floorf`/`ceilf`/`fabsf`, as newlib allows); the recorder's 640 KB of list buffers moved from
bss to the heap (bank 0 overflowed). It boots to its first `asset_load` (intro sprite) and
stops there. **Blocker: assets.** 359 .blend files need Blender 4.5 (not installed) plus the
game's own exporter scripts (`tools/mesh_export`, untrusted external code: not run without
the user's say). Options for the user: install Blender and allow the exporters, or write our
own exporter for its formats.
Third option (noted 2026-10-31, waiting for the user): the released ROM
(`test_roms/homebrew/junkrunner64.z64`, 16.2 MiB) already carries the exported assets in its
DragonFS: a read-only string scan finds 1814 `.sprite`, 1416 `.mat`, 54 `.wav64`, 24 `.scene`,
22 `.anim`, 2 `.font64` names. Extracting is the easy part (DFS layout, or libdragon's own
`dumpdfs` host tool); the work is the formats: libdragon sprite / font64 / wav64 (and
`mkasset` compression, if used) must be converted to K6SP / .k64f / SDK streams, or the
compat loaders taught to read them. Local tests only, never in a repo / video.
Done generically (2026-10-31, compat/README.md "Assets"), all OFFLINE per the ports rule
(convert before the build, never at run time): `compat/tools/k64c_import.py src out` decodes
DCA level 1 (the only compression the ROM uses), repacks `mksprite` sprites (ext v4, as
Junkrunner ships, or v6) into K6SP, font64 into .k64f, wav64 (all 27 are VADPCM + Huffman;
decoder checked against the files' own skip points) into SDK streams. The compat runtime
lost its DCA / sprite / wav64 decoders and aborts on those formats. Importer speed done
(93ee09e: VADPCM decode in the C kernel, whole ROM import 74 s).

**Runs 2026-10-31 (bce7649, 51722b8): title menu, then in game (garage room, player model).**
- Source version: the ROM data matches tag-less commit **766d526 "v1.0"** (newest ROM asset
  39f733e, 2026-02-01); HEAD e04b1e7 has a newer .scene layout (garbage cutscene names on
  ROM data). Local worktree `_ext/junkrunner-v1` at 766d526.
- Data: `k64c_import.py` over the ROM's DFS, plus a local fill script (scratchpad `jrfill.py`)
  for the sprites / sounds the source wants and the ROM lacks (repo PNG -> `k64c_mksprite`
  with the .json format; wav/mp3 -> `k64c_audioconv`). The game's .mat / .tmesh / .scene /
  .anim load raw (parsed by the game's own C). Configure with `-DK64_JUNKRUNNER_FS=<dir>`
  (passed as ROMFS).
- Added for it: `audio_write_begin/end` + `mixer_poll`; compat malloc spills into the TEX
  and FB banks once the heap zone is gone (5.4 MB used, 2 MB idle before);
  `sys_get_heap_stats`; `K64_COMPAT_PADSCRIPT` scripted input for headless runs
  (`"100=8000 105=0 ..."`, A pulses).
- `inventory_mapping.c` is generated by our own `compat/tools/k64c_jrglobals.py` from
  `assets/scripts/globals.script` (layout from the format; its globals.dat output is
  byte-identical to the ROM's `scripts/globals.dat`). `K64_JUNKRUNNER_GEN` now optional.
- A/B vs the original ROM in kestrel (same pad script, intro dialog scene): 33.37 ms/flip
  both (30 fps), RDP 31.0% / 31.6%, identical frames after 6c0375d (NUL inside
  `rdpq_text_printn`'s length).
- **Phase 1 closed 2026-10-31** (v1.0 boots, plays, parity). Paused for other fronts.
- **Phase 2 (later):** latest version, tag v3.2.1 (3a1fe38). Its release ROM is local
  (`test_roms/homebrew/junkrunner64-3.2.1.z64`, 40 MB): data via `k64c_import.py` as in phase
  1, no Blender needed (fallback: Blender + the game's exporters, user OK given); playthrough checks (rooms, cutscenes, audio, save); gameplay-scene A/B.
- **Phase 2 started 2026-10-31** (v3.2.1, Expansion Pak). Boots, shop interior and overworld
  play. Layer gaps fixed generically: wav64 v10 input in `k64c_audioconv.py`, gfx buffers
  shrunk + block-cache LRU eviction (rec live ~607 KB, no eviction in play), buffered `fread`
  (1 KB ROM window per FILE: `k64_pi_read` CPU share 13.8% → 2.9%), and rspq submission made
  a queue: up to 3 recorded lists, run one after another from the SP interrupt (gfx thread
  over the SDK kernel), `rspq` callbacks / `display_show` deferred to the completion of their
  list, `display_get` waits only while all buffers are unshown. A/B (overworld, menu open):
  58.9 → **39.3 ms/flip**, original libdragon ROM 48.8; interior 33.4 both (vsync cap).
  tiny3d examples keep their frames except scenes that animate by `get_ticks` (03), shifted
  one tick: the virtual clock counts frames shown, and the show now lands a list later.
  Next: short wav64 sounds VADPCM in RAM / mixer + ADPCM on the RSP (~22% CPU), remaining
  39 → 33.3 ms gap (RSP ~74% busy, vtx_iter 32%), playthrough checks.
  Note: the 39 / 48.8 figures came without `KESTREL_CACHECOST`, which flatters CPU code;
  from here on measure with `KESTREL_CACHECOST=1` (title flyover, field 600 + 1200 window
  and field 1800 + 600 window).
- **2026-10-31, later:** mixer + VADPCM on the RSP between gfx lists (0734fcd: static audio
  buffer, a lazy `memalign` had fragmented the heap); block cache kept alive on a fragmented
  heap (009961b: total-free reserve, `malloc` reclaim hook that drops recordings, `rec_end`
  keeps its data chunks instead of a second contiguous copy; before it the field-1800 scene
  had 0 replays, 11k interpreted tris/flip); gfx list pool grows to 8 sets while the heap
  has room (e4e679d: the CPU no longer waits 26 ms/flip for a set). CACHECOST=1: field 600
  63.6 → **53.5 ms/flip**, field 1800 182 → **61.4 ms/flip**, now RSP-bound (~78% busy).
  Next: RSP time per flip (prof_rsp at field 1800), `flush_tris` `__popcountdi2`, original
  ROM A/B under CACHECOST.
- **2026-10-31, fidelity:** title terrain was white-fogged and over-bright. Fixes, generic:
  reversed fog ranges (near > far) kept as given (b5d3ec0); light sum saturates at 1.0 like
  tiny3d, not kgfx's 2.0 (57d2cb3); the game is built against tiny3d of 2026-08, whose fog
  range is in clip Z (alpha 255 at z = 2 near), so it links `compat/t3d/src/fog_legacy.c`.
  Per-pixel fog alpha of the near terrain now equals the original's RDP dump. Field 1800,
  CACHECOST=1: **63.35 ms/flip both**. Next: RSP-bound flyover (vtx_iter, light_loop, tri),
  audio and playthrough checks.
- **2026-10-31, triangle count:** we drew ~3730 triangles/flip against ~2500 for the
  original: kgfx cut every triangle crossing the far plane into a clip fan (all extra ones
  flat at z = 1), tiny3d only rejects past far. New geommode flag `K64_KGFX_NO_FAR_CLIP`,
  always set by the tiny3d layer (f21a90f, KGFX.md): ~2300 triangles/flip. Field 1800 + 600,
  CACHECOST=1: **62.2 ms/flip vs 65.0** for the original ROM (17.8% / 17.9% RDP busy).
  Checked: RDP state commands per flip match the original's (SET_OTHER_MODES 234/240,
  SET_COMBINE 183/188), block entry/exit state is already elided (`cache_enter`), RSP state
  commands < 3% of its cycles: per-block state reconfiguration is not our cost.
- **Paused 2026-10-31** for other fronts. Where it stands: RSP ~72% busy (vtx_iter 32%,
  light_loop 11%, triangle setup ~25%), the CPU waits ~42% of its samples for a free list
  set (`__k64c_gfx_submit` / `gfx_poll`). Next, in order: vertices transformed per flip vs
  tiny3d (reloads, cached blocks re-transforming, lighting repeated); CPU/RSP overlap;
  periodic hitches (windows of 5-9 flips); non-blocking `display_try_get`; deferred-show
  wait without `k64_rdp_wait_idle` in `gfx_poll`; audio, playthrough and gameplay A/B.

### More tiny3d games by SpookyIluha (compat test targets + our own versions)

Noted 2026-10-30. Both are tiny3d games, so they are compat-layer targets first (they must
build unmodified, like Junkrunner); the user also wants our own native-SDK version of each,
taking the techniques, not the code. Not started; the prerequisites of Junkrunner apply
(licence of code and every asset first, libdragon API inventory, after the compat/demos merge).

- **Driving Strikers 64** — https://github.com/SpookyIluha/Driving-Strikers-64 (car football).
  Study its rendering techniques for our own version.
- **BrewReality** — https://github.com/SpookyIluha/BrewReality. Port target.

Inventory 2026-10-31 (clones in `_ext/{ds64,brewreality}`, read as text only):
- **DS64**: code public domain (Unlicense); assets are the original Driving Strikers ones from
  its release (licence unclear: local only). tiny3d `no_light` branch + tpx particles, eeprom4k.
  Static scan of every libdragon / tiny3d identifier against compat: all present now. Added
  for it (test ROM `compat_save`, `[save] ok`): `eeprom.h` / `eepromfs.h` over `k64/save.h`
  (own filesystem layout: signature block + fixed files), `display_get_current_framebuffer`,
  `mixer_ch_set_limits` / `wav64_init_compression` / `rdpq_debug_*` (accepted, no-ops),
  libc `sscanf`, `strspn` / `strcspn` / `strpbrk`, `<ctype.h>`, `<unistd.h>`.
  **Code builds 2026-10-31** (user's go-ahead): opt-in target `compat/ds64.z64`
  (`-DK64_DS64_DIR=<checkout>`), unmodified sources. It needed `dir.h` (`dir_glob` / `dir_walk`
  / `dir_findfirst` over the flat romfs, sorted, implied directories; tested in `compat_sys`),
  `getentropy32` and the `vi_set_aa_mode` / `vi_set_dedither` / `vi_init` family (VI_CTRL patched
  in place). It boots through init to its first `asset_load` (`models/exp/exp3d.t3dm`).
  Also done 2026-10-31 for it and Junkrunner: rdpq_text `height` / `valign` / tab stops /
  `WRAP_ELLIPSES`, and the on-screen console (`console.h`, DS64's EEPROM warning); test ROM
  `compat_text`. Then Rumble Pak (`joypad_set_rumble_active` / accessory type over `k64_pak`),
  `display_set_fps_limit`, and framebuffer reuse across `display_close` / `display_init`
  (DS64 reopens 640x480 around every match: `k64_display_init` used to bump-allocate each
  time and ran the FB zone dry). Left as no-ops: `vi_set_timing_preset` (Junkrunner's PAL60
  toggle), `t3d_state_set_vertex_fx_scale` (kgfx TEXGEN has no screen-position term; IMEM
  full, and only Junkrunner uses SPHERICAL).
  **Blocker: assets.** The GitHub repo has none (no `assets/` directory: only code); they come
  from the released game, so the user supplies them locally. Then `.glb` -> `gltf_to_t3d`, the
  rest through t3d_assets-style tools (music `--wav-compress 1,bits=3` = VADPCM here).
- **BrewReality**: no LICENSE file and no tiny3d (plain libdragon + own quaternion code):
  not a compat target; skip unless the author licenses it.
- **480i rendered per field** (done 2026-10-30, own design from the VI docs):
  `k64_display_cfg_t.per_field` with height 480 allocates width x 240 buffers, sets serrate
  and scans the same buffer in both fields; the frame for field 0 (scanned half a line
  lower) moves the picture up half a line (`k64_display_field`, `k64_display_field_dy` on the
  viewport). Demo 70_chapel_fd: same self-test view, RDP busy 40.0% -> 26.5% against
  70_chapel_hi over 120 fields in kestrel64 (RSP 43% both; the tour is CPU-bound there,
  33.4 ms per frame on both; 16.7 with the record cache). Half the framebuffer memory. The alternation itself is
  unverified until kestrel64 models the field bit (P9) or it runs on hardware.
- **Bump mapping in the style of SpookyIluha's blog** (renderu.com spookyiluhablog post 23631).
  Analysed 2026-10-30, and it differs from ours:
  - **Ours (docs/EMBOSS.md):** a directional emboss. Two height taps, the second one offset
    toward the light, per quad.
  - **Theirs:** one I4 64x64 texture. Its colour is the diffuse and its alpha is the height /
    specular mask, which saves TMEM. A 2-cycle combiner adds an env-map specular, which is a
    second RGBA16 texture scrolled with SetTileSize from the camera angles. The blender lerps
    to the blend colour by the CC alpha, which is the height x the per-vertex N.L placed in
    the vertex alpha.
  - **Trade-offs:** theirs is cheaper (one load, no per-quad offsets), but the bumps do not
    move with the light direction across a face, and there is no fog. Possible cheap material
    flag next to K64_MAT_EMBOSS: height-in-alpha lit by vertex alpha, plus an optional
    env-map specular.
  - **Done 2026-10-30 (SDK):** vertex-gain emboss (`k64_emboss_va_cmds`,
    `k64_emboss_vertex_gain`, demo 50 torus, EMBOSS.md). Shine layer = the metallic / wet look:
    texgen env pass for curved meshes, masked per-face env pass for flat faces
    (`k64_shine_tg_cmds`, `k64_shine_cmds`, demo 50 grey sphere metal / wet, EMBOSS.md "Shine").
    Material flag done 2026-10-31: `K64_MAT_SHINE` (`k64_mat_init_shine`, texgen variant; demo 50
    uses it, sphere pixels identical).
- **Engine material layer (after SDK v1).** A future engine works with materials; a material
  names a technique (plain, cutout, add, emboss, emboss + shine, toon, fur, water, ...) plus its
  textures and parameters, and the engine emits the SDK calls underneath (`k64/mat.h` flags are
  the seed: FOG / CUTOUT / ADD / XLU / EMBOSS). Every effect added from now on ships as an SDK
  API (`k64/fx/*`, `rdpmode.h`) plus a material flag, so the engine only dispatches.
  Tags done 2026-10-31: `K64_MAT_TOON` / `K64_MAT_INK` (toon.h materials), `K64_MAT_WATER`
  (water.h); set after `k64_mat_init`, RDP blocks unchanged (63_toon, 62_water pixels identical).
  **Done 2026-11-15:** `k64/material.h` + `tools/k64mat.py` (docs/MATERIAL.md, demo 93):
  `materials.json` baked to `.k64mat` (11 techniques, 96 B records, enum header), runtime
  `k64_matset_*` resolves to `k64_mat_t`; `k64_material_bind` with state cache (same material 0
  words, delta binds otherwise), ~4 us / 1.75 words per bind. Left: delta bind for emboss /
  shine, scrolled water reloads the texture on every bind, xlu / add cells faint in demo 93.
- **Fur / grass shells — done 2026-10-30.** `k64/fx/fur.h` (strand texture, shell vertices with
  droop, per-shell alpha-compare threshold + root..tip PRIM), demo 73 (grass in the wind +
  bumblebee). Fill-bound: ~100 k RDP clocks per grass shell at 2/3 screen. Done 2026-10-31:
  `K64_MAT_FUR` material (`k64_mat_init_fur`, `k64_mat_fur_shell`) and distance LOD of the shell
  count (`k64_mat_fur_lod`); demo 73 uses them, scene pixels identical. Fox, squirrel and tabby cat done 2026-10-31
  (demo 73, B / every 256 frames switches; same budget, RDP 2.6-2.7 M clocks with fur).
- **Voxel APIs (registered 2026-10-30).** Demo 71's heightmap ray-caster (Comanche style, CPU
  into a canvas) gives two different APIs:
  - `k64/voxel.h` — **done 2026-10-30**: height-map terrain canvas renderer (`k64_voxel_render`,
    `_height`, `_blit`; map builders `_pack`, `_ramp`, `_fog`). Demo 71 ported, picture hash
    unchanged; inner loop specialised per map size (constant shift / mask), 16.5 ms vs 16.3 ms
    for the demo-local code at 160 x 120.
  - `k64/blocks.h` = block-world chunks (Minecraft-like): chunk storage, greedy meshing into
    kgfx triangles, per-chunk display lists, frustum culling, edit / remesh one chunk at a time.
    **First version committed 2026-11-03:** `include/k64/blocks.h`,
    `src/gfx/blocks.c`, `k64.h` include, `demos/74_blocks` (island 64x32x64, 9/9 self-tests
    PASS, picture OK; rebuilt 2026-11-03: PASS, whole-world mesh 137.8 ms). Done: padded-copy greedy mesher, quads grouped by face direction
    (`start[7]`), `k64_blocks_draw(w, l, frustum, eye, &quads)` skips back-facing groups
    (2718 -> 1799 quads, RSP 28.8 -> ~23 ms), DDA raycast, dig / place. Measured: the cost is
    RSP triangle setup (~180 RSP instr / tri), not RDP fill (Z off, texture off, far camera:
    same time); tiny3d's BVH is frustum-only, no help for a chunk grid. Last mask-loop edit
    restored to the 138 ms (whole world) j/i form. README done (1f19b2e). Open: chunk occlusion, a cheaper kgfx quad path, far-chunk LOD,
    transparent water, remesh hitch (10-18 ms for 4 chunks/frame; D$ thrash pad+masks > 8 KB).

### Display modes between 320x240 and 640x480 (2026-12-04, for kestrel64-engine docs/VIDEO.md)
- `k64_display_init` takes any progressive height 8..479 (before: <= 240 or exactly 480 interlaced): above 240 the VI skims the lines (`VI_Y_SCALE = h * 1024 / 240`),
  so 400x300 / 480x360 fill the whole screen like 320x240 does (`VI_X_SCALE = w * 1024 / 640`, any width up to 640, 16 bpp: a multiple of 4). Buffers bigger than 320x240x16bpp
  are allocated from the heap zone's extra RAM when there is an Expansion Pak (`src/hal/vi.c`), keeping the 4 MB layout (framebuffer bank, Z, textures) untouched; a later init at a
  smaller size reuses them. Not touched: kgfx, audio, ULC. Open: `k64_font` / `k64_ui` have no horizontal scale (rotated records would do it), so an anamorphic 16:9 HUD
  (x 0.75) is not compensated in the engine yet.

### Deferred hardware ideas (measure on a console before building)

- **XBUS as a primary option (user directive 2026-11-15, TO EVALUATE).** When the RSP is a
  pure RDP command generator (the CPU never reads the generated commands), evaluate first a
  small circular command buffer in DMEM (512 B - 1 KB) fed to the RDP over the RCP's internal
  bus (`DPC_STATUS` set XBUS_DMEM_DMA; flow control on `DPC_START` / `DPC_END` /
  `DPC_CURRENT`) instead of writing the display list to RDRAM and having the RDP read it
  back. Why: saves both RDRAM passes of the commands (RSP write + RDP read; RDRAM bandwidth
  is the main N64 bottleneck), near-zero latency, frees RDRAM; kgfx owns IMEM/DMEM so the
  ring pointer can be managed deterministically. Priority cases: (1) GPU command translators
  on the RSP (foreign GPU packets -> RDP converted on the fly, thousands of prims a frame);
  (2) procedural geometry / terrain (voxels, heightmaps, subdivision computed in DMEM);
  (3) massive particle systems (vector simulation on the RSP, rects / tris straight out).
  Rule when designing render pipelines / RSP microcode: do NOT default to dumping RDP lists
  to RDRAM unless the list is replayed several times in a frame or across frames; evaluate
  the DMEM ring over XBUS and spell out the flow control. Counterpoint to measure (entry
  below): RSP/RDP coupling (the RSP stalls while the ring is full) and the share of command
  bytes in total RDRAM traffic (texels + framebuffer + Z dominate); needs hardware or a
  finer RDRAM contention model in kestrel64 to judge.
- **XBUS (RDP commands from DMEM).** Saves only the command bytes on RDRAM (RSP write +
  RDP read); costs the RSP/RDP decoupling: with a small DMEM buffer the RSP waits for the
  RDP and does nothing else meanwhile. For 2D (8x8 tex rects: ~16-24 command bytes vs 128
  written + texels) commands are ~10-15% of the traffic, so the best case is small and only
  when RDRAM bandwidth is the limit. Candidate: an RSP-built tilemap/particle path with an
  idle RSP. kestrel64 does not model RDRAM contention finely enough to judge it.
- **RDRAM 9th bit for video**: see docs/VIDEO.md (nothing beyond Z/alpha masking).
- **Alternative compressor (to evaluate)**: misa77 (MIT, LZ77-style "light" format with no tables, byte-oriented; x86/ARM benchmarks only, 2.3x LZ4 decode but with SIMD/asm and a slightly worse ratio). Pending: reimplement the light decoder from the format doc (big-endian, 32-bit, ROM streaming) and compare ratio + speed against the current LZ on N64 assets. Only add it as an option if it clearly wins; the current LZ stays.
- **Fast build for every port and the core (pending)**: a port proved the pattern (WSL build on an rsync mirror in the WSL native disk with mtimes kept, shared PCH for large C++, `-j$(nproc)`, object dirs per define-variant tag): ~2 min full, <16 s incremental. Turn it into a common SDK tool (e.g. `tools/fastbuild.sh <src> <target>`) usable by the core, demos and every port, and document it in the build guide.
