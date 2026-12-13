# kgfx XBUS output

`XBUS` is a kgfx piece (`src/rsp/kgfx/PIECES`, docs/KGFX.md "Pieces"): the RDP reads kgfx's
commands straight from DMEM over the XBUS instead of from the RDRAM output ring. There is no
output DMA and no RDRAM traffic for the RDP command stream. Added 2026-11-19.

## Design

- **Ring.** `OUTBUF` (both halves of the RDRAM mode's double buffer, 1344 B at 0x900..0xE3F)
  is one circular buffer `[XB_RB, XB_RE)` (`state.S`). The RSP fills it and the RDP drains it.
- **Incremental publish** (`flush_out`, `src/rsp/kgfx/runtime.S`). Writers flush once `outptr`
  passes `OUTLIMIT`, which is `XB_STEP` (176 B, one largest triangle) past the last flush:
  1. The RSP waits for the DMAs in flight, because the raw RDP blocks (`cmd_rdp`) are DMAed
     into the ring.
  2. It writes `DPC_END` = `outptr`. With `START_VALID` clear that extends the transfer in
     progress, so the RDP never runs more than ~176 B behind the producer.
  3. It sets the next `OUTLIMIT` only once at least `XB_ROOM` = `XB_STEP + TRI_MAX` bytes are
     free after `outptr`: that is the writers' bound (a flush may be followed by up to 351 B
     unchecked, the point-light block; asserted in `state.S`).
- **Free room.** While the RDP is still in the previous lap (`DPC_CURRENT` > `outptr`) the room
  ends at `DPC_CURRENT - 8`; otherwise at `XB_RE`. Not enough room: the RSP spins on
  `DPC_CURRENT`.
- **Wrap.** At the end of the ring, with everything published, the RSP waits until
  `DPC_CURRENT` is past `XB_RB + XB_ROOM + 8` and goes on at `XB_RB`. The next flush writes
  `DPC_START = XB_RB` plus `DPC_END`: a transfer queued behind the one in progress. The flush
  after that waits until the pair is latched (`DPC_STATUS` 0x600 clear) before extending it.
- **State** lives in the low 3 bits of `RING_PUB` (the last `DPC_END` written): 0 XBUS off,
  1 streaming, 2 wrapped (next publish is `START` + `END`), 3 pair queued.
- **Entering XBUS.** The first publish of a task:
  1. Waits until the RDRAM stream in flight (the CPU's commands queued before the task) is
     fully fetched: `DMA_BUSY`, `END_VALID` and `START_VALID` clear (0x700) and
     `DPC_CURRENT == DPC_END`.
  2. Sets XBUS (`DPC_STATUS` write 0x2).
  3. Records it in `RING_PUB`, which this piece does not otherwise use. `START` clears it.
- **SYNC_FULL.**
  - The existing rule still applies: no `DPC_START` / `DPC_END` write while a `SYNC_FULL` runs.
    kgfx waits for `CMD_BUSY` clear after one (`RING_SYNCF`).
  - `rdp_syncf` no longer calls `flush_wait`, because there is no RDRAM DMA to wait for.
- **Leaving XBUS** (`xb_go` with `$t1 = -1`, at `END`):
  1. It publishes what is left. If this task switched to XBUS, the RSP then waits until the
     DMEM stream is fully fetched (same test as entering).
  2. It clears XBUS (`DPC_STATUS` write 0x1).
  3. It zeroes `RING_STARTED`.
- **Handing the stream back to the CPU.** The CPU's next `k64_rdp_flush` / `k64_rdp_more` issues
  a fresh `DPC_START` at its own cursor in the RDRAM ring (`ring_import`, `src/gfx/rdp.c`). The
  CPU API is unchanged:
  - CPU commands always go through RDRAM.
  - A kgfx task always starts and ends with the RDP on RDRAM.
  - The RDP never sees a range mixing the two.
- **Everything else is untouched:** sublists (`CALL` / `RET`), the matrix stack, lights, every
  overlay and `cmd_rdp` raw blocks. The piece changes only `flush_out`, `END`,
  `START`'s ring setup and `rdp_syncf`.
- **IMEM.** std + XBUS is 4080 / 4096 bytes (std is 4096 / 4096). To make room for the ring
  code, the VTX input passes for COLIDX / interleaved vertices (`vtx_colidx`, `colidx.S`) move
  from resident IMEM into the VTX overlay under XBUS, in place of that overlay's padding. The
  overlay slot stays the size of the sprites overlay. RDRAM builds are unchanged.

## How to enable

Build time, per library:

```cmake
k64_library(MYLIB KGFX std XBUS)          # any preset / pieces + XBUS
k64_add_rom(NAME mygame SOURCES ... K64LIB ${MYLIB})
```

- **Standard libk64:** `-DK64_KGFX="std;XBUS"`.
- **C side:** code built on the library sees `K64_KGFX_XBUS=1`.
- **A/B twins:** `-DK64_XBUS_TWINS="demo_a;demo_b"`. Every listed ROM that uses the standard
  libk64 also builds a `<name>_xb` twin on a std + XBUS library. Its baked assets and ucode go
  to `assets_xb/` and `ucode_xb/`.

The mode is per microcode build. Nothing changes at run time: the CPU side is the same.

## Validation (kestrel64, build-nologo)

**Framebuffer A/B.** Each demo ran RDRAM against XBUS at the same flip
(`KESTREL_MAXFLIPS=120`, `KESTREL_FBDUMP`, soft RDP), with `KESTREL_THREADS=0` and with the
default threads:

| Demo | Kind | Result |
|---|---|---|
| 59_city | city collision self-test | fb md5 identical, both thread modes; the ROM does not link the kgfx microcode, so both builds are the same binary |
| 08_kgfx_room | 3D, lights, clipping | identical outside the on-screen timing HUD (rows 208-226) |
| 44_lights | 3D, point lights | identical outside the timing HUD (rows 208-226) |
| 46_sprites | 2D sprites (RSP sprite overlay) plus CPU `k64_rdp_*` | identical outside the timing HUD (rows 208-215); its own CPU / RSP framebuffer self-test passes in both modes (same hashes) |
| 21_particles | particle overlay plus CPU rectangles | identical outside the timing HUD (rows 220-226); self-test PASS |

**04_rsp.** The lighting, point lights, texgen, indexed colours, interleaved VTX, matrix stack
and view lights tests pass under XBUS. The tests that read kgfx's RDP words back from the
RDRAM ring fail by design: under XBUS those words never reach RDRAM. These are triangle setup,
clipping, sprites words, GBI raw and jump.

**RDRAM mode.** It stays bit-identical. Assembled from HEAD and from the work tree, three piece
selections give the same `.text` / `.data` / `.ovl` binaries. The XBUS code sits only under
`.ifdef XBUS`.

## Measurements

Same ROMs, kestrel64 soft RDP (`KESTREL_GPURDP=0`), default threads, flip 63. `rdp` is the
demo's own `DPC_CLOCK` timer: RCP clocks from the frame's first RDP command to the end of the
RDP's work, so RDP idle time inside the frame (starvation) counts. `rsp` is CPU kick to RSP done.
RSP cycles: `KESTREL_RSP_TIMING=1`, `tools/prof_rsp.py --timing --warmup 2 --fields 120`,
modelled cycles per task.

**Incremental ring (this design), ring 1344 B, `XB_STEP` 176 B:**

| Demo | RDP RDRAM | RDP XBUS | RSP RDRAM -> XBUS | RSP cyc/task RDRAM -> XBUS |
|---|---|---|---|---|
| 08_kgfx_room | 412.6 K clk (6.60 ms) | 439.6 K clk (7.03 ms), +6.5% | 1.31 -> 6.52 ms | 75.8 K -> 626.0 K |
| 44_lights | 295.7 K clk (4.73 ms) | 396.7 K clk (6.35 ms), +34.2% | 3.68 -> 5.74 ms | 186.9 K -> 389.5 K |
| 46_sprites | 5.894 ms | 5.856 ms, -0.6% | 0.38 -> 5.86 ms | 25.2 K -> 562.3 K |
| 21_particles (3 tasks) | 419.1 K clk (6.71 ms) | 439.9 K clk (7.04 ms), +5.0% | 1.33 -> 1.86 ms | 21.4 K -> 164.7 K |

**Variants tried (RDP XBUS, 08 / 44):**

| Variant | 08_kgfx_room | 44_lights |
|---|---|---|
| Two halves, publish per half (first version, 8c3a68bc) | 437-462 K | 395.7 K |
| Incremental, ring 1344 B, step 176 (kept) | 439.6 K | 396.7 K |
| Incremental, ring 1024 B, step 176 | 446.8 K | 398.8 K |
| Incremental, ring 1344 B, step 384 | 441.2 K | 405.6 K |
| Incremental + write on without publishing while a wrap pair waits for its latch | 439.7 K | 396.0 K |

A 2 KB or 3 KB ring was not reachable. DMEM is full: vertex cache 0x100..0x5FF (32 slots,
part of the API), INBUF 0x600..0x7FF (also the clip pool), CMDBUF 0x800..0x8FF, ring, then
state, lights and texgen from 0xE40. Growing the ring past ~1.4 KB means fewer vertex cache
slots or a smaller command chunk. The trend above shows it would not pay: -320 B of ring costs
only +0.5-1.6% RDP time.

**Reading.** The XBUS starvation is not caused by publish granularity, the latch wait or the
ring depth at these sizes. It comes from coupling the RSP to the RDP:

- In the RDRAM mode the RSP produces the whole frame ahead into the RDRAM ring (1.3 ms of RSP
  work against 6.6 ms of RDP in 08), so the RDP never waits.
- With XBUS the RSP can only be one ring (~8 triangles) ahead. Every stretch where the RSP is
  slower than the RDP, such as point-light vertex batches in 44, becomes RDP idle time.
- The task boundaries also serialise. A task enters XBUS only after the CPU's RDRAM stream is
  fetched, and the CPU's commands after the task wait until the RSP has drained the DMEM
  stream. In the RDRAM mode both overlap.

So XBUS RDP time <= RDRAM was not reached on kestrel64 in RSP-heavy frames (44: +34%). It
breaks even in fill-bound frames (46: -0.6%). What XBUS saves is RDRAM bandwidth: the output
DMA and the RDP's RDRAM command fetch. Output DMAs per 120 fields drop, for example, from 16671
to 11522 in 08 and from 29483 to 16680 in 44. kestrel64 does not model RDRAM contention between
the RDP fetch and other masters, so it cannot show a gain from that. Use XBUS per game, after
measuring on hardware. The RDRAM ring stays the default.

**GPU-RDP.** 44_lights XBUS on the Vulkan RDP (`KESTREL_GPURDP=1`, 120 flips) runs clean and
gives the same frame timer (396.6 K clk).

## Untested on hardware

All of this was validated on kestrel64 only, which follows the n64brew register semantics. The
points below rest on those semantics and have not been checked on a real console:

- **Latch semantics.** `START_VALID` / `END_VALID` clearing means the new range is latched and
  the previous range is fully fetched. The ring relies on it after each wrap: the flush after a
  wrap extends the queued pair only once it is latched.
- **`DPC_END` extension.** Writing `DPC_END` with `START_VALID` clear extends the transfer in
  progress, including one the RDP had finished (idle at the old `END`): it resumes from there.
  The RSP publishes every ~176 B this way.
- **`DPC_CURRENT` as the fetch position.** The RSP overwrites ring bytes once `DPC_CURRENT` is
  past them (8 B margin). This assumes `DPC_CURRENT` never runs ahead of what the RDP has
  read from DMEM, and that a pair written to an idle RDP is latched at once. Right after the
  first publish of a task `DPC_CURRENT` must already be in DMEM: an RDRAM `CURRENT` read there
  would give a wrong free-room bound.
- **End of fetch.** `DPC_CURRENT == DPC_END` with `DMA_BUSY` clear is taken as "everything
  fetched into the RDP's command buffer". It is used before toggling XBUS in both directions.
- **Toggling XBUS mid-stream.** XBUS is set or cleared while the RDP pipeline may still be
  executing commands it already fetched from the other memory, but not while it is fetching.
  The assumption is that the bit only affects later fetches.
- **SYNC_FULL.** The `DPC_START` / `DPC_END` writes after a `SYNC_FULL` wait for `CMD_BUSY`
  clear, as in the RDRAM ring. The RDP hang this avoids is known for RDRAM. The same is assumed
  for DMEM.
- **CPU handover.** The CPU's `DPC_START` for its RDRAM ring after a task that ran on XBUS
  assumes that the RSP's clear (bit 0x1) reached the RDP before the CPU's next write.
- **Timing.** The RDP's real fetch timing from DMEM, and its DMEM read contention with the RSP's
  own DMEM accesses, are not modelled.

## Hardware measurements (2026-11-20)

First runs on a real console (photos of each demo's own timing HUD, same scene, RDRAM ring
against the `_xb` twin):

| Demo | CPU RDRAM / XBUS | RSP RDRAM / XBUS | RDP RDRAM / XBUS |
|---|---|---|---|
| 21_particles | 2768 / 2753 us | 1090 / 5201 us | 795.2 K / 818.5 K clk (+2.9%) |
| 46_sprites | 668 / 668 us | ~0.3 ms (digits blurred) / 7254 us | 2386 / 7463 us (x3.1) |

The latch, `DPC_END` extension and handover assumptions above hold: both twins draw the same
picture. Speed does not: on 46_sprites the RDP takes three times as long, held to the RSP's
pace through the ring (RSP and RDP times nearly equal), where kestrel64 measured a tie
(-0.6%). kestrel64 also overestimates this demo's RDRAM-mode RDP time (5.9 ms against 2.4 ms on
the console), so its RDP timings are not a guide for this choice. The RDRAM ring stays the
default; XBUS is not worth using until the coupling is gone.
