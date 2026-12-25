# kestrel64-sdk

Bare-metal Nintendo 64 SDK built around its own RSP microcode (**kgfx**) and a direct RDP
command stream. C on the CPU, hand-written RSP vector code, host tools in Python; builds
with clang + CMake/Ninja and runs on hardware and on the kestrel64 emulator.

Development happens in a private repository. This public repository receives the parts
considered mature enough to release, as squashed snapshots, so its history is a list of
releases, not of the work.

**New here?** [docs/GETTING-STARTED.md](docs/GETTING-STARTED.md): requirements, your first
ROM from `template/`, the frame loop, the cache rules, and a map of every header.

## Demos

| ROM | Shows |
|-----|-------|
| 01_hello | boot, VI, double buffer, CPU drawing, debug print |
| 02_sprites | 2D on the RDP: tiled CI4 background, sprites, TLUT |
| 03_cube | first 3D: Gouraud, Z-buffer, transform + setup on the CPU |
| 04_rsp | kgfx self-test (vertex + triangle setup checked against a C model) |
| 05_kgfx_cube | the 03 cubes through kgfx |
| 06_kgfx_lit | RSP lighting (directional lights + ambient, packed normals) |
| 07_kgfx_envmap | texture coordinate generation (sphere map) |
| 08_kgfx_room | camera inside geometry, near-plane clipping, textured + lit |
| 09_rdp_bench | FILL / COPY / 1-cycle / 2-cycle costs |
| 10_trex | skinned, animated model baked from glTF (`k64bake.py model`) |
| 11_audio | mixer voices: looped waveforms at several pitches, one-shot drum, VADPCM |
| 12_static | static (unskinned) glTF scene on kgfx |
| 13_fillgeo | flat-shaded geometry in FILL mode versus 1-cycle |
| 14_save | cartridge saves (EEPROM / SRAM / FlashRAM): boot counter that survives power-off |
| 15_pak | controller accessories: Controller Pak, Rumble Pak, Transfer Pak probe |
| 16_stress | geometry stress test: N lit, z-buffered objects |
| 17_timers | 64-bit time base and polled deadline timers (self-test) |
| 18_threads | opt-in libultra-style threads, message queues, RCP events (self-test) |
| 19_pack | compressed `.k64z` assets decoded behind the PI DMA (self-test) |
| 20_fonts | proportional kerned fonts, UTF-8, color codes, word wrap (self-test) |
| 21_particles | kgfx PARTICLES command and Y billboards (self-test) |
| 22_music | MIDI song through the sequencer (self-test) |
| 23_impostor | T-Rex herd as baked impostor billboards |
| 24_hires | 640x480 interlaced, per-field origin from the vblank interrupt (self-test) |
| 25_reset | reset button: pre-NMI warning, warm-boot counter in the NMI buffer |
| 26_romfs | ROM file system: paths, listing, reads at any alignment, packed files (self-test) |
| 27_tpak | Transfer Pak: Game Boy carts (MBC1/2/3+RTC/5) header, ROM, RAM, clock (self-test) |
| 28_joybus | joybus device identification, cartridge RTC, mouse motion (self-test) |
| 29_video | K64V video + VADPCM audio from ROM, RSP decode into the framebuffer, video/audio CRCs + RGB vs CPU (self-test) |
| 30_texfmt | every baked texture format (RGBA16/32, YUV16, CI4/8 with RGBA16 or IA16 palettes, I4/8, IA4/8/16) drawn by the RDP vs a CPU decode (self-test) |
| 31_memfill | k64_mem_fill (MI repeat mode) at every alignment, RDRAM checked, timing vs memset (self-test) |
| 32_crash | crash screen: CPU exception, `k64_panic` and `K64_ASSERT` with register dump and backtrace |
| 33_math | vec3, atan2/acos/asin, matrix inverse / ortho / project, quaternions, frustum culling, matrix stack (self-test) |

## Setting up your environment

### Requirements

| Tool | Used for |
|------|----------|
| `mips64-elf-gcc` (GCC cross compiler, MIPS III / n32 capable) | compiles all C/C++ (default, `K64_GCC=ON`); `-DK64_GCC=OFF` compiles with clang instead |
| LLVM: `clang`, `ld.lld`, `llvm-objcopy` (`llvm-nm` for the profiling tools) | assembles `.S` files, links, builds the ROM image |
| CMake >= 3.20 and Ninja | build |
| Python 3 + `pillow` + `numpy` | host tools: RSP assembler, ROM builder, asset bakers |
| An emulator (optional) | kestrel64 is what the helper scripts call; any accurate N64 emulator or a flashcart runs the `.z64` |

The GCC driver is looked up on `PATH` (`mips64-elf-gcc`). On Windows a native `mips64-elf-gcc.exe` is used
when there is one; otherwise the SDK runs GCC inside WSL (`tools/gccwrap.py` translates the paths).

### Windows (native, no WSL)

1. Install CMake, Ninja, LLVM and Python (`winget install Kitware.CMake Ninja-build.Ninja LLVM.LLVM Python.Python.3.13`),
   then `pip install pillow numpy`.
2. Unpack a Windows build of `mips64-elf` GCC, put its `bin` on `PATH` or set
   `K64_GCC_BIN=C:/path/to/bin/mips64-elf-gcc.exe`.

### Windows (MSYS2 + WSL)

1. Install [MSYS2](https://www.msys2.org/) and, in the *MSYS2 CLANG64* shell:
   `pacman -S mingw-w64-clang-x86_64-{clang,lld,llvm,cmake,ninja,python,python-pillow,python-numpy}`.
   Put `<MSYS2 root>\clang64\bin` on `PATH` (or set `K64_LLVM_DIR` to it).
2. Install WSL (`wsl --install -d Ubuntu`) and a `mips64-elf` GCC inside it (build binutils + GCC
   with `--target=mips64-elf`, or use a prebuilt cross toolchain). The driver is
   `<prefix>/bin/mips64-elf-gcc`; assembling goes through the host `mips-linux-gnu` binutils
   (`sudo apt install binutils-mips-linux-gnu`, see `tools/gccwrap.py`).
3. Tell CMake where it is (see the table below), e.g. in a Git Bash / MSYS2 shell:
   `export K64_WSL_DISTRO=Ubuntu K64_GCC_BIN=/opt/mips64-elf/bin/mips64-elf-gcc`.

### Linux

```sh
sudo apt install cmake ninja-build clang lld llvm python3 python3-pip   # or your distro's equivalents
pip install pillow numpy
# a mips64-elf-gcc on PATH (self-built cross toolchain, or K64_GCC_BIN=/path/to/mips64-elf-gcc)
```

macOS works the same way with Homebrew (`brew install cmake ninja llvm`); LLVM is keg-only, so
set `K64_LLVM_DIR=$(brew --prefix llvm)/bin`.

### Environment variables

Nothing is mandatory when the tools are on `PATH`. The variables the build and the helper
tools read:

| Variable | Meaning |
|----------|---------|
| `K64_LLVM_DIR` | folder with `clang`, `ld.lld`, `llvm-objcopy`, `llvm-nm` when they are not on `PATH` (also a CMake `-D` variable) |
| `K64_GCC_BIN` | GCC driver (default `mips64-elf-gcc`). On Windows a drive path (`C:/.../mips64-elf-gcc.exe`) is a native GCC, any other value a path inside WSL; with no value a native `mips64-elf-gcc` on `PATH` is used before WSL |
| `K64_FIX4300` | CMake option, default OFF. ON = GCC `-mfix4300`, the workaround for the multiply bug of early VR4300 CPUs (slightly larger code) |
| `K64_WSL_DISTRO` | Windows only: WSL distro that holds the GCC toolchain (default `Ubuntu`) |
| `KESTREL_EXE` | `kestrel64.exe` (GPU build, gpuRDP) used by `tools/run_kestrel.sh`, `tools/prof_*.py`, `tools/test/*` (default: `kestrel64` on `PATH`); `KESTREL_GPURDP=0` selects SoftRDP |
| `KESTREL_PADPY` | `prof_cpu.py --steps` only: path to the emulator's `pad.py` input script |
| `PYTHON` | interpreter used by `tools/run_kestrel.sh` (default `python`) |
| `MSYS2_ROOT` | not read by any tool; the demo design notes use it to name the MSYS2 install folder |

### Configure and build

```sh
cmake -S . -B build -G Ninja                  # GCC for C/C++ (default)
cmake -S . -B build -G Ninja -DK64_GCC=OFF    # clang only, no GCC needed
ninja -C build                                # every demo
ninja -C build demos/01_hello/01_hello.z64    # a single demo
```

ROMs land in `build/demos/<name>/<name>.z64`. Useful options: `-DK64_BUILD_DEMOS=OFF`
(library only, for your own project, see `template/`), `-DK64_LOGO=OFF` (no boot logo),
`-DCMAKE_BUILD_TYPE=Debug`.

### Run a ROM

- **Emulator**: `KESTREL_EXE=/path/to/kestrel64 tools/run_kestrel.sh build/demos/01_hello/01_hello.z64 out.png`
  runs it headless, prints the debug log and saves the last frame. `tools/test/run_selftests.sh build`
  runs every self-test ROM and prints PASS / FAIL. Or open the `.z64` in any N64 emulator.
- **Hardware**: copy the `.z64` to a flashcart (64Drive, EverDrive-64, SummerCart64).

Docs: [docs/KGFX.md](docs/KGFX.md) (microcode),
[docs/MODELS.md](docs/MODELS.md) (models/animation), [docs/RDP-MODES.md](docs/RDP-MODES.md),
[docs/RSP-RESIDENCY.md](docs/RSP-RESIDENCY.md), [docs/ROADMAP.md](docs/ROADMAP.md).

## Credits

- **T-Rex model (demo 10_trex)**: "Tyrannosaurus Rex Lowpoly" by **pikabobalex**,
  <https://sketchfab.com/3d-models/tyrannosaurus-rex-lowpoly-516dbe9717554e74b0bfcbb77a431b17>,
  licensed under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). Obtained via the
  LibSaturn project's dino_demo. Converted (decimated, texture atlas, quantized animation) by
  kestrel64-sdk; see [assets/trex/LICENSE.txt](assets/trex/LICENSE.txt). The credit is also
  shown on screen in the demo.
- LZ4 decoder `src/rt/lz4_dec_fast.S`: derived from [libdragon](https://github.com/DragonMinded/libdragon), Unlicense.
- **[libdragon](https://github.com/DragonMinded/libdragon)** (Unlicense): the kgfx triangle
  setup method comes from `rsp_rdpq_tri.inc` by Giovanni Bajo (`src/rsp/kgfx/tri.S`) and the VI
  timing values from its `vi.c` (`src/hal/vi.c`). Its rdpq and the n64brew docs were a
  reference for RDP sync rules and render modes.
- **[tiny3d](https://github.com/HailToDodongo/tiny3d)** by HailToDodongo: reference for the 3D
  pipeline, the packed 5.6.5 normal encoding, and the scenes used in the A/B comparisons.
- IPL3: libdragon's open-source IPL3, see [third_party/ipl3](third_party/ipl3/LICENSE-libdragon.md).
- Megatextures (`k64/megatex.h`): the technique (ROM-streamed 32x32 tile pyramid, LRU tile
  cache, per-tile load blocks, distance-picked mip levels) follows the n64brew 2023 game jam
  demo by **James Lambert** (<https://github.com/lambertjamesd>,
  <https://github.com/lambertjamesd/n64brew2023>, MIT). Influence only: kestrel64-sdk's
  implementation is its own, no code taken.

## License

MIT, see [LICENSE](LICENSE). Third-party code and assets keep their own licenses
(`third_party/`, `assets/`, credits above).
