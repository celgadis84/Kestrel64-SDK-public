# Getting started

From an empty folder to a ROM that runs, then where each part of the SDK lives.

## 1. What you need

| Tool | Why |
|------|-----|
| LLVM: `clang`, `ld.lld`, `llvm-objcopy` (any recent release) | assembles CPU assembly, links, makes the ROM. Compiles C too with `-DK64_GCC=OFF`. |
| `mips64-elf-gcc` | compiles the C/C++ by default (`K64_GCC=ON`); see the README, "Setting up your environment". |
| CMake >= 3.20 and Ninja | build |
| Python 3 | host tools: RSP assembler (`tools/k64rsp.py`), ROM builder, asset bakers |
| Pillow (`pip install pillow`) | textures, fonts, the boot logo |
| numpy (`pip install numpy`) | models, impostors, video (only when a ROM bakes them) |

The same files build on Windows (MSYS2 `clang64` works), Linux and macOS. If the LLVM tools
are not on `PATH`, point `K64_LLVM_DIR` (CMake variable or environment) at their `bin`
folder.

## 2. Build the SDK and its demos

```sh
cmake -S . -B build -G Ninja
ninja -C build
```

Every demo lands in `build/demos/<name>/<name>.z64`. `demos/01_hello` is the smallest;
the README lists what each one shows.

## 3. Your own game

`template/` is a complete project outside the SDK tree: copy it anywhere and point it at
the SDK.

```sh
cp -r kestrel64-sdk/template mygame
cmake -S mygame -B mygame/build -G Ninja -DK64_SDK=/path/to/kestrel64-sdk
ninja -C mygame/build
```

Its `CMakeLists.txt` sets the SDK toolchain before `project()`, pulls the SDK in with
`add_subdirectory` (demos off) and declares the ROM:

```cmake
k64_add_rom(NAME mygame SOURCES main.c TITLE "MY GAME")
```

`k64_add_rom` also takes the save type (`SAVE eeprom4k|eeprom16k|sram256k|sram768k|sram1m|flash1m`),
extra microcode (`UCODE`), assets (`TEXTURES`, `SOUNDS`, `FONTS`, `MODELS`, `MUSIC`, `FILES`,
`ROMFS` ...) and `NO_LOGO`. The full list, with what each asset kind becomes in C, is the
comment at the top of `cmake/k64.cmake`.

Every ROM gets the n64brew [Advanced Homebrew ROM Header](https://n64brew.dev/wiki/ROM_Header):
game ID `ED`, the save type and the region-free bit in byte 0x3F, and the controller types
in 0x34-0x37 (`CONTROLLERS 01,00,ff,ff`: 01 Rumble Pak, 02 Controller Pak, 03 Transfer Pak,
80 mouse, ff nothing). Flashcart menus and emulators (ares, mupen64plus, gopher64...) pick
the save type from it, and so does `k64_save_init()`.

## 4. Running it

- **Emulator**: the SDK is developed against kestrel64; `tools/run_kestrel.sh rom.z64 out.png`
  runs a ROM headless, prints its debug log and saves the last frame. Any accurate emulator
  that boots homebrew should run the ROMs.
- **Hardware**: copy the `.z64` to a flashcart (64Drive, EverDrive-64, SummerCart64). Debug
  output (`k64_printf`) goes to the ISViewer port, which those carts and emulators forward to
  a host console.

## 5. What happens before `main`

`crt0` copies nothing (IPL3 loaded the image), clears BSS and calls `k64_runtime_init`:
exception vectors (a crash prints a register dump and backtrace on screen), RDRAM detection
and zones (`k64/mem.h`), every RCP interrupt masked. The boot logo plays next unless the ROM
was built with `NO_LOGO`. Then `main()` runs. Returning from it calls `k64_exit`.

The core runtime has **no threads and no interrupts**: everything is polled from your loop.
Threads, message queues and RCP events with libultra semantics are opt-in (`k64/thread.h`,
`docs/SCHEDULER.md`).

## 6. The frame loop (template/main.c)

```c
k64_display_init(&(k64_display_cfg_t){ .width = 320, .height = 240, .bpp = K64_BPP16, .buffers = 2 });
k64_rdp_init();                 // RDP command ring
k64_text_init();                // built-in debug font
for (;;) {
  k64_pad_poll_start();         // controller read runs on the SI while we draw
  const k64_surface_t *fb = k64_display_acquire();   // a buffer the VI is not showing
  k64_rdp_attach(K64_FMT_RGBA, K64_SIZ_16, fb->width, fb->height, fb->pixels, NULL);
  k64_rdp_clear(color * 0x10001u, false);
  ...draw...
  k64_pad_poll_end();           // k64_pads[] updated
  k64_rdp_wait_idle();          // RDP done with fb
  k64_display_show(fb);         // swapped in at the next vblank
}
```

Three rules that every N64 program has to follow, and that the SDK does not hide:

1. **Cache.** The CPU caches RDRAM, the RCP does not see the cache. Before the RSP, RDP, VI or
   a DMA reads data the CPU wrote: `k64_dcache_writeback(ptr, len)`. Before the CPU reads
   what they wrote: `k64_dcache_invalidate(ptr, len)`. Keep such buffers 16-byte aligned and
   padded to 16 (`K64_ALIGN(16)`), see `k64/cpu.h`.
2. **Addresses.** The RCP takes physical addresses. SDK functions accept KSEG0 pointers and
   convert; raw command encoders (`k64_rdpc_*`) do not.
3. **Memory banks.** Framebuffers, Z buffer and textures each get their own 1 MiB region
   (`K64_ZONE_FB`, `K64_ZONE_Z`, heap), so the RDP's reads and writes do not fight over one
   RDRAM bank. `k64_mem_alloc(zone, size, align)` places them.
   Development RDRAM: `k64_mem_init` accepts 4, 8 and (devkit-sized machines, emulator
   `KESTREL_RDRAM=12|16|32`) up to 32 MiB; past 8 MiB it probes in 2 MiB steps. A real console
   has 8 MiB, so fit it there before release.

## 7. 3D: the kgfx microcode

kgfx is the SDK's RSP microcode: it transforms, lights, clips and culls vertices and writes
RDP triangles straight into the RDP ring. The CPU builds a short command list per frame
(`demos/05_kgfx_cube`):

```c
k64_kgfx_list_t l;
k64_kgfx_begin(&l, list_buf, K64_ARRAY_LEN(list_buf));
k64_kgfx_viewport(&l, &vp);
k64_kgfx_geommode(&l, K64_TRI_SHADE | K64_TRI_Z, 0, K64_KGFX_CULL_BACK);
k64_mtx_to_fixed(&mtx, &mvp);              // whole model-view-projection, s15.16
k64_kgfx_mtx(&l, &mtx);
k64_kgfx_vtx(&l, verts, 8, 0);             // into the vertex cache, slot 0
k64_kgfx_tri2(&l, 0, 2, 1, 0, 3, 2);       // two triangles by cache slot
k64_kgfx_end(&l);
k64_dcache_writeback(&mtx, sizeof mtx);    // rule 1: the RSP reads it
k64_kgfx_run(&l);                          // starts the RSP, returns at once
...CPU work...
k64_kgfx_wait();
```

**Pipeline the frame.** CPU, RSP and RDP run in parallel; a loop that updates, draws, then
waits at once serialises them (frame = CPU + RSP/RDP). Overlap instead: update frame N on the
CPU while the list of frame N-1 still runs, then wait, finish N-1 (post, HUD, show) and kick N
(`demos/100_sea`):

```c
for (;;) {
  input, game logic, camera, k64_water_update ...  // CPU-only state, or double-buffered
  if (prev_fb) { k64_kgfx_wait(); post / HUD on prev_fb; k64_display_show(prev_fb); }
  sky / wind / glow / audio buffers the list reads    // after the wait: the last list read them
  fb = k64_display_acquire(); ... draw(); k64_kgfx_run(); prev_fb = fb;   // no wait here
}
```

Anything the RSP reads (vertices, particle blocks, matrices) must not be rewritten while the
previous list is in flight: build it after the wait, or keep two copies (`k64_water_t` keeps
two vertex buffers and alternates them in `k64_water_update`).

The RSP has no matrix stack: each `mtx` is the full transform. Compose hierarchies on the CPU
with `k64/mtxstack.h` (below). Commands, limits and the vertex format are in `docs/KGFX.md`;
render modes in `docs/RDP-MODES.md`.

### CPU math (demo 33)

All column-major `m[col][row]`, right-handed, clip z -w..w, no libm.

- `k64/fmath.h`: `k64_vec3_*` (add, sub, scale, dot, cross, len, normalize, lerp);
  `k64_atan2f` / `k64_asinf` / `k64_acosf` (error < 1e-3 rad); `k64_mat4_ortho`,
  `k64_mat4_inverse_affine`, `k64_mat4_inverse` (0 if singular), `k64_mat4_mul_vec3` (w=1) /
  `k64_mat4_mul_dir` (w=0); quaternions `k64_quat_*` (from_axis_angle, mul, normalize, nlerp,
  slerp, rotate_vec3, to_mat4) and `k64_mat4_from_trs`; `k64_project` (world point + MVP +
  viewport -> pixels, y down; 0 when behind the camera).
- `k64/frustum.h`: `k64_frustum_from_matrix(&f, &viewproj)`, then `k64_frustum_sphere` /
  `k64_frustum_aabb` (0 outside, 1 inside or cutting), `k64_frustum_aabb_xform` for a box moved
  by a model matrix and `k64_model_visible(&f, &model, &world)` for baked models (uses the
  header bounds, valid for every animation frame).
- `k64/lod.h`: `k64_lod_px(&viewproj, centre, radius, H)` (projected radius in pixels), then
  `lvl = k64_lod_pick(&table, lvl, px)` with per-level pixel thresholds, a hysteresis band and
  a global detail scale. Feed it to `k64_model_draw_lod` or to your own procedural levels (101).
- `k64/mtxstack.h`: 16-level `k64_mtxstack_t` with push / pop / load / mul / translate /
  rotate_x|y|z / scale / top (post-multiplying, like glTranslate). Emit the result with
  `k64_mtxstack_to_fixed(&mtx, &s, &viewproj, 1.f / UNIT)` and `k64_kgfx_mtx`.

### Heap and minimal libc (demo 36)

`k64/heap.h`. The zones of `mem.h` never give memory back; the heap adds `free` / `realloc`
on top of one block of them (or any RDRAM range).

- `k64_heap_init(&h, base, size)` then `k64_heap_malloc / calloc / memalign / realloc / free(&h, ...)`:
  boundary tags (16-byte header, 16-byte aligned payloads, no header shares a D$ line with a
  payload), coalescing on free, 32 segregated free lists + bitmap. They return NULL when full.
  `k64_heap_stats` (used / free / largest block) and `k64_heap_check` (0 = healthy) for debugging;
  double free and foreign pointers panic. Not thread-safe: mask IRQs around calls if several
  contexts allocate.
- Default heap: `k64_malloc / calloc / memalign / realloc / free`. The first call (or
  `k64_heap_init_default(size)`) takes `size` bytes from the planner's heap zone (0 = half of the
  largest free chunk, so `k64_mem_alloc(K64_ZONE_HEAP, ...)` keeps working). `k64_mem_init` drops it.
  `k64_heap_add_default(base, size)` adds up to 3 more ranges (e.g. what the colour-buffer zone
  leaves free): allocation tries the main region first, free / realloc find the owner by address.
- `k64_heap_set_oom(fn)`: out-of-memory hook of the default heap. When an allocation finds no
  room, `fn(size)` may give memory back and return true: the allocation is retried (and `fn`
  asked again while it returns true). Typical use: a pool that grew from the heap lends its
  memory back, e.g. the paged data region (`k64/vm.h`): pieces added with
  `k64_vm_data_add_heap_pool` (from a grow hook) are handed back by `k64_vm_data_shrink()`,
  which moves the newest piece's units to free / clean / zero frames or to the swap and frees
  it. `fn` is never re-entered (its own allocations fail plainly).
- `k64_memalign_top(align, size)` (`k64_heap_memalign_top` per heap): carved from the end of the
  highest free block that fits. Big buffers that live long (caches, pools, a presenter's copy)
  go there, so the short-lived allocations of a level load fill the low part without holes
  between them. It walks every block: for a few big calls, not per-frame use.
- `k64_malloc_uncached(size)`: block returned through its KSEG1 alias for RCP mailboxes; the lines
  are written back + invalidated first. Release it with `k64_free`. Big RCP buffers stay cached:
  `k64_dcache_writeback` before the RCP reads, `k64_dcache_invalidate` before the CPU reads.
- libc (all `k64_`-prefixed; the standard names belong to `compat/libc`): `k64_strcpy / strncpy /
  strcat / strnlen / strchr / strrchr / strstr / memchr / strdup`, `k64_strtol / strtoul / atoi`,
  `k64_abs`, `k64_qsort` (in place, O(n log n) worst case). `mem*`, `strlen`, `strcmp`, `strncmp`
  already exist (`src/rt/string.c`); `k64_snprintf` / `k64_vsnprintf` handle `%d %i %u %x %X %p %c
  %s[.prec] %f`, flags `-` `0`, width, precision, `l` `ll` `z`.

## 8. Where things are

| Header | Covers | Docs / demo |
|--------|--------|-------------|
| `k64/k64.h` | umbrella: includes everything below | |
| `vi.h` | display init, framebuffer chain, vblank | 01, 24 |
| `rdp.h`, `tex.h`, `tri.h` | RDP command ring, modes, textures + TMEM, CPU triangle setup | RDP-MODES.md, 02, 03, 09, 30 |
| `kgfx.h` | kgfx microcode: command lists, lights, texgen, particles | KGFX.md, PARTICLES.md, 05-08, 21 |
| `model.h`, `impostor.h` | baked glTF models (skinned, LODs), impostor billboards | MODELS.md, 10, 12, 23 |
| `font.h` | proportional fonts, UTF-8, word wrap | FONTS.md, 20 |
| `audio.h`, `music.h` | AI output, voice mixer, VADPCM, MIDI sequencer | AUDIO.md, MUSIC.md, 11, 22 |
| `video.h` | K64V video playback (RSP decode) | VIDEO.md, 29 |
| `pad.h`, `joybus.h`, `pak.h`, `tpak.h`, `rtc.h` | controllers, raw joybus, Controller/Rumble/Transfer Pak, cartridge clock | PAK.md, 15, 27, 28 |
| `save.h` | EEPROM / SRAM / FlashRAM | 14 |
| `save_slots.h` | versioned slots + CRC32 over `save.h` or a Controller Pak note | 14 |
| `pi.h`, `pack.h`, `romfs.h`, `sd.h` | cartridge DMA, LZ4 assets, ROM file system, flashcart SD + FAT | PACK.md, 19, 26 |
| `usb.h`, `debug.h` | flashcart USB link (SummerCart64, 64drive), `k64_debugf`, asserts, IS-Viewer | 39 |
| `mem.h`, `heap.h` | RDRAM zones and arenas, malloc/free heap + minimal libc | 31, 36 |
| `cpu.h`, `timer.h`, `fmath.h` | COP0, cache, Count timing, deadline timers, float math without libm | 17, 33 |
| `frustum.h`, `mtxstack.h`, `lod.h` | CPU frustum culling, matrix stack for hierarchies, level of detail pick | 33, 101 |
| `thread.h`, `reset.h` | opt-in threads + message queues, reset button / NMI | SCHEDULER.md, 18, 25 |
| `rsp.h`, `hw.h` | load and run your own microcode, raw register map | RSP-RESIDENCY.md, 04 |
| `debug.h` | `k64_printf`, asserts, panic, crash screen | 32 |

Every public function has a comment above its prototype stating units, ranges, what it
allocates and how it fails; the headers are the reference.

## 9. Tests

- Demos marked *self-test* in the README check themselves against a CPU model or known data
  and print `self-test PASS` / `FAIL` to the debug log (and on screen).
  `tools/test/run_selftests.sh build` runs all 14 of them headless in kestrel64 (build first;
  about 6 minutes in all, 4-70 s per ROM; 27_tpak gets synthetic Game Boy carts from
  `demos/27_tpak/mkgbrom.py`). A ROM far slower than that is hung, not slow.
- `tools/test/check_k64rsp.py` (RSP assembler vs armips golden output) and
  `tools/test/check_k64pack.py` (LZ4 packer round trip) cover the host tools.

## Debug output over USB (`k64/usb.h`, demo 39)

`k64_debugf(fmt, ...)` writes to the IS-Viewer port (emulators) and, if `k64_usb_init()` found a
SummerCart64 or 64drive, to the PC as `K64_USB_TEXT` frames; `K64_ASSERT` and `k64_panic` messages
go the same way. Read them with `python tools/k64usb.py COMx` (pyserial). Raw API:
`k64_usb_write(type, buf, len)` (frames `'K64' type len32be data`, up to 4080 bytes each, D$ and PI
alignment handled), `k64_usb_poll()` / `k64_usb_read()` (SC64 only). Every wait times out, so a
missing host never hangs the game. Status: SC64 detection and the failure path are exercised in
kestrel64 (it emulates the SC64 SD registers, not USB, so writes return false there); the data path
of both carts, and 64drive detection, are written from the vendor register docs and untested on
hardware. 64drive stages data in the last 8 KiB of the first 64 MiB of cart SDRAM (keep ROMs under
63 MiB). EverDrive USB is not supported.
