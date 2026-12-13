# Porting libdragon / tiny3d games

How a game written for libdragon (and usually tiny3d) is brought to kestrel64-sdk. There are
two options; every port follows one of them, always with the same steps, so ports stay
comparable and whatever one game needs ends up helping the next.

| | Option A: compat layer | Option B: full native port |
|---|---|---|
| Game code | unmodified (its own sources, its tag) | the game's own logic kept, its rendering / audio / IO rewritten on `k64/*.h` |
| libdragon / tiny3d | only their **headers** (the API); the implementation is ours (`compat/`) | gone: no libdragon or tiny3d header, type or call left |
| Assets | converted to our formats before the build (`compat/tools/`) | baked straight to SDK formats (`tools/k64bake.py`, `k64pack`, `k64stream`, `k64font`…) |
| Cost | low per game; fixes go to the layer once | high per game; best frame time and memory |
| Use when | getting a game running, A/B against its original ROM, testing the layer | a game worth shipping on the SDK, or one the layer cannot make fast enough |

Option A comes first for every game: it gives a running build, a baseline against the
original ROM and the list of what the game really uses. Option B starts from that, if wanted.

Common rules (both options):

- No libdragon or tiny3d code runs. The compat layer reimplements their API from its
  documentation and observed behaviour; it never copies their sources (tiny3d's MIT model /
  animation loaders are the exception documented in `compat/README.md`).
- Game assets are local only: never in a repo, never in a public video. A game whose code
  licence is unclear is not ported.
- Assets are converted **before** the build, never at run time.
- Targeted tests only: the one ROM, a few hundred fields in kestrel64.

## Option A — compat layer

The game builds against `compat/` (libc subset + libdragon API + our tiny3d, `t3d.c` emitting
kgfx directly). What the game uses and the layer lacks is **added to the layer**, generically:
no `#ifdef GAME`, no per-game patch, no edit to the game's sources.

1. **Source.** Clone the game at its latest release tag next to the SDK (`../_ext/<game>`). Keep
   its original ROM (same tag) locally as the reference.
2. **Assets.**
   - Game with a Makefile asset pipeline: run its own rules with our tools in place of
     libdragon's (`compat/tools/t3d_assets.sh`: `mksprite`, `mkfont`, `audioconv64`, `mkdfs`).
   - Game whose assets come pre-built (a DragonFS): convert the tree with
     `compat/tools/k64c_import.py src_dir out_dir` (DCA decompression, sprites, fonts, wav64).
   - A generator the game runs at build time is reimplemented as our own tool from its input
     format (e.g. `compat/tools/k64c_jrglobals.py`), not run.
3. **Build target.** An opt-in block in `compat/CMakeLists.txt`: `-DK64_<GAME>_DIR=<checkout>`
   (+ `_FS` for converted assets), sources as the game's Makefile lists them, `LIBS k64_compat`,
   its save type, its compile flags. Own build dir (`build-<game>`), GCC.
   Check which tiny3d the game was built against (its Dockerfile / submodule date): the layer
   follows current tiny3d, and API behaviour that changed upstream is selected per game by
   linking a small source. So far: `compat/t3d/src/fog_legacy.c` for tiny3d before 2026-09,
   whose `t3d_fog_set_range()` took its range in clip Z instead of view distance.
4. **Run.** kestrel64 with `--run` + `timeout` and the Expansion Pak (8 MB, the default) if the
   original needs it. Reach real gameplay, not only menus: script the inputs (pad.set pulses
   spaced so the game's own fades/timers finish) and capture the VI.
5. **Baseline.** Same scene in both ROMs: ms/flip (`rdp.stats`), CPU profile
   (`tools/prof_cpu.py`), RSP profile (`tools/prof_rsp.py --timing`), heap use. The goal is the
   port **faster and lighter** than the original on libdragon, not merely running.
6. **Gaps.** Each missing feature / crash / slowdown is fixed in the layer (or in the SDK when
   it is SDK-level), with a small test under `compat/tests/` when it is API behaviour. Typical
   ones so far: asset formats (wav64 versions, sprite extensions), libc pieces (buffered
   `fread`, `realloc` shrink), memory (gfx buffers on the heap, block-cache eviction), the
   rspq submission model (queued lists, callbacks on completion).
7. **Record.** `compat/README.md` (what the layer now covers), `docs/ROADMAP.md` (port status,
   numbers vs original), the CMake comment (source URL, licences, local-only assets).

## Option B — full native port

Only the game's own code remains; libdragon and tiny3d are removed entirely.

1. **Start from a working Option A build** and its profile: it shows which libdragon / tiny3d
   calls the game really makes and where the time goes.
2. **Inventory.** List every libdragon / tiny3d symbol the game references (`nm -u` of its
   objects against the compat library) and group them: display / rdpq, rspq blocks, tiny3d
   models / skeletons / animations, sprites / fonts / text, audio (mixer, wav64, xm64), files
   (DFS, asset_load), joypad, timers / VI handlers, saves.
3. **Map each group to the SDK.** Display and modes → `k64/display.h`, `k64/rdp.h`; 3D → kgfx
   (`k64/kgfx.h`, models baked by `tools/k64bake.py`, skinning, matrix stack, lights); 2D →
   `k64/sprite.h`, fonts → `k64/font.h`; audio → `k64/audio.h`, `k64/stream.h`, `k64/music.h`;
   files → romfs / `k64/pack.h`; input → `k64/pad.h`; threads / VI → `k64/thread.h`; saves →
   `k64/save.h`. Where the SDK lacks something, it is added to the SDK (with a demo), not to
   the game.
4. **Rewrite module by module**, keeping the game playable after each step: the compat layer
   still covers the modules not converted yet (both can link together while the port is in
   progress). Order: files / assets → audio → 2D / UI → 3D rendering → frame loop.
5. **Assets** re-baked from the game's sources (or from the Option A converted tree) straight to
   SDK formats; the compat converters are no longer used.
6. **Done** when the game links without `k64_compat` and without any libdragon / tiny3d
   header. Then re-measure against the original and the Option A build.
7. **Record** the same way (ROADMAP, CMake comment), plus what was added to the SDK.

## Status

| Game | Option | State |
|---|---|---|
| tiny3d examples | A | build unmodified; A/B in `docs/TINY3D-AB.md` |
| Junkrunner 64 (v3.2.1) | A | gameplay runs; title scene matches the original (fog, light); flyover 63.35 ms/flip at field 1800 on both (`KESTREL_CACHECOST=1`), RSP-bound; status in `ROADMAP.md` |
| Driving Strikers 64 | A | builds (opt-in target) |
