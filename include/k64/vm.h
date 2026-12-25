// kestrel64-sdk — demand-paged code from ROM through the TLB.
//
// A program whose code does not fit in RDRAM next to its data links part of its .text at a
// mapped virtual address (kseg2, 0xC0000000) with the load address in ROM, and keeps only a
// pool of page frames resident. An instruction fetch (or a load) from a page that is not
// mapped raises a TLB miss; the handler either refills the TLB from the page table (page
// already in the pool) or copies the 8 KiB unit (an even/odd pair of 4 KiB pages, one TLB
// entry) from ROM with a PI DMA into a frame picked by CLOCK (second chance: a unit used since
// the hand last passed is spared once), drops the evicted unit's TLB entry, writes back +
// invalidates the frame's D-cache lines, index-invalidates the I-cache lines at the old unit's
// virtual indices (the I-cache is virtually indexed) and retries the faulting instruction.
//
// Linker contract (a program's own script):
//   .ktext 0xC0000000 : AT(<rom offset>) ALIGN(16) { __k64_vm_start = .; <code> __k64_vm_end = .; }
//   __k64_vm_rom = LOADADDR(.ktext);          // offset in the ROM image (cart 0x10000000 + it)
// The paged code reaches the resident code (0x80000000) and back only through register
// jumps, so it is built with -mlong-calls, and so is any resident code that calls into it
// directly (function pointers and virtual calls need nothing).
//
// Constraints: the paged range holds code / read-only data only (pages are mapped read-only);
// exception and interrupt handlers, and anything that runs while a PI transfer is half set
// up, stay resident. A fault takes one PI DMA (~8 KiB) with interrupts masked.
#pragma once
#include "hw.h"

// Maps the paged range and hands it `pool` (at least two units; trimmed to 8 KiB alignment so a
// frame and its unit share D-cache indices through the kseg0 alias). Returns false when the program has no paged range (the symbols are missing).
bool k64_vm_init(void *pool, u32 size);

// Makes the first `size` bytes of the paged range resident for good: copies them from ROM into
// `mem` and maps them with wired TLB entries of two 256 KiB pages each, so the hottest code
// (a link order that puts it first) never refills the TLB nor takes a frame. Call after
// k64_vm_init. `mem` must be 256 KiB aligned, `size` a multiple of 512 KiB (at most 4 MiB),
// the paged range 512 KiB aligned. Returns false (nothing pinned) otherwise.
bool k64_vm_pin(void *mem, u32 size);

// Adds `size` bytes of frames at `mem` (8 KiB aligned) to the paged code's pool at run time, e.g.
// memory a loading phase has released. False when there is no paged code or no unit would use them.
bool k64_vm_add(void *mem, u32 size);
// Takes the `size` newest frame bytes out of the pool again (at least two frames stay); the memory
// added for them belongs to the caller once this returns.
void k64_vm_remove(u32 size);

// Keeps the units that were copied from ROM most often (at most `size` bytes of them, and half
// of the pool) once resident: the replacement passes them over, no link order or wired entry
// involved. Replaces the previous choice; returns how many units are kept.
u32 k64_vm_keep_hot(u32 size);
// Clears the kept set and the per-unit load counts k64_vm_keep_hot reads (e.g. a new phase).
void k64_vm_keep_reset(void);

typedef struct {
  u32 units;    // 8 KiB units in the paged range
  u32 frames;   // units the pool holds
  u32 loads;    // faults that copied a unit from ROM
  u32 refills;  // TLB refills of a unit already in the pool (C slow path only)
  u32 second;   // replacement passes that spared a unit used since the last pass (CLOCK)
  u32 rom_bytes;
  u32 load_ticks;   // CPU count ticks spent in the faults that copied a unit
} k64_vm_stats_t;
// Before k64_vm_init: code units of one 4 KiB page instead of 8 KiB (k64_vm_add / remove then
// take 4 KiB multiples; k64_vm_pin is refused).
void k64_vm_code_4k(bool on);
// Copies the paging counters into st.
void k64_vm_stats(k64_vm_stats_t *st);

// ---- writable demand-filled data region --------------------------------------------------
// A mapped range (kseg2/kseg3, 8 KiB aligned) whose 8 KiB units get a frame from `pool` the
// first time they are touched (load or store), filled by `fill` (NULL: zeroed). Without the
// swap (k64_vm_data_swap) frames are never evicted: the pool bounds the units ever touched,
// and a touch past it is a fault (crash screen, BadVAddr in the range). With it, the oldest
// unit is compressed into pool frames (slabs) to free its frame. For big sparse address spaces (an emulated
// machine's memory, a large mostly-unused array): only the pages used cost RDRAM.
// `fill` runs inside the TLB exception (interrupts masked) and must be resident code; it
// gets the unit's mapped address, a kseg0 pointer to the frame and the length (8 KiB).
typedef void (*k64_vm_fill_t)(u32 va, void *dst, u32 len);
// Maps [va, va + size) as the data region. One per program. Returns false if va/size are
// not 8 KiB aligned, not in kseg2/kseg3 or overlap the paged code.
bool k64_vm_data_init(u32 va, u32 size, void *pool, u32 pool_size, k64_vm_fill_t fill);
// Gives the data region one more piece of RDRAM for frames (any zone's leftover), used once
// the earlier pieces are full. Up to 47 extra pieces; false if full, too small or no region.
bool k64_vm_data_add_pool(void *pool, u32 pool_size);
// Like k64_vm_data_add_pool for a block from k64_malloc / k64_memalign: the region may give it
// back to the heap later (k64_vm_data_shrink).
bool k64_vm_data_add_heap_pool(void *pool, u32 pool_size);
// Gives the last piece back to the heap if it came from k64_vm_data_add_heap_pool: its units
// move to frames of the other pieces that cost nothing to take (free, clean ROM-backed or all
// zero units, which are dropped), the rest go to the swap. Returns the bytes given back, 0 if
// nothing went (no heap piece last, a pinned unit in it, no swap, no heap for a swap blob, or
// called from the fault path / grow hook). Meant for a k64_heap_set_oom hook: the heap lends
// RDRAM to the region while it is free and takes it back when host code needs it.
u32 k64_vm_data_shrink(void);
// The same for the piece that starts at `pool` (8 KiB aligned, given with k64_vm_data_add_pool,
// not the region's first): the memory is the caller's again. Returns its bytes, 0 if it stayed.
u32 k64_vm_data_take_pool(void *pool);
// Called (inside the TLB exception, interrupts masked) when a touch finds the pool full: it
// may give one more piece with k64_vm_data_add_pool (e.g. a block taken from the heap; safe
// as long as heap code never touches the data region) and return true; false = fault.
typedef bool (*k64_vm_grow_t)(void);
// Installs the grow hook (NULL: none, a full pool faults).
void k64_vm_data_set_grow(k64_vm_grow_t grow);
// Turns on the swap: once the pool is full (and the grow hook gives nothing), a touch of a new
// unit evicts the oldest resident one (FIFO, pinned units skipped): all-zero units cost
// nothing, the rest are kept LZ-compressed in k64_malloc blocks (typically 1/4 of the size)
// and unpacked on their next touch. Allocates 5 bytes per unit. False if no region / no memory.
bool k64_vm_data_swap(void);
// Pins (pin = true) or unpins the units under [va, va + len): pinned units are never evicted.
// Pin what a DMA reads or writes through k64_vm_data_phys until it is done. Counted.
void k64_vm_data_pin(u32 va, u32 len, bool pin);
// Evicts ahead: while fewer than `want` frames are free, one unit leaves (at most one per call),
// so later faults take a free frame without paying the eviction. Call once per frame.
// Fault in a known working set at load time: 4 KB code units of the paged image, 8 KB data region units
// (indices past the end are ignored). The set stays: its code units are not replaced and its data
// units are evicted last, until the next preload or k64_vm_remove.
void k64_vm_preload(const u16 *code, u32 ncode, const u16 *data, u32 ndata);
void k64_vm_data_reserve(u32 want);
// Makes the 8 KiB unit at va (unit aligned) hold the ROM bytes at PI address cart (odd too),
// replacing what it held: a resident unit takes them at once (one PI DMA), otherwise they
// come on its next touch. Until a store, the unit is mapped read-only and costs nothing to
// evict (dropped, refetched from ROM); the first store makes it an ordinary dirty unit. For
// reads of files that sit in ROM in the region's byte order. Needs the swap on; false if the
// unit is pinned or the arguments are off (the caller copies instead).
bool k64_vm_data_map_rom(u32 va, u32 cart);
// Backs `units` 8 KiB units from va (unit aligned) with LZ4 blocks in ROM. Unit i is the
// stream of tab[2i + 1] bytes at PI address cart + tab[2i] (offsets 8-byte aligned): size 0 =
// the unit reads as zero, size 8192 = stored raw. A unit is unpacked on its first touch and
// stays clean (dropped on eviction, unpacked again) until a store. What the units held is
// lost. tab must stay resident (not in the data region) while any of them is backed; one
// backed range at a time. Needs the swap on; false if a unit is pinned or the arguments are off.
bool k64_vm_data_map_lz4(u32 va, u32 units, u32 cart, const u32 *tab);
// The same, with a second range over the first: a unit reads as unit i of (cart, tab) XOR unit i
// of (xcart, xtab), xtab size 0 = no change. For variants of one blob that differ in few bytes.
// Both tables stay resident; needs a second 8 KiB heap buffer.
bool k64_vm_data_map_lz4_xor(u32 va, u32 units, u32 cart, const u32 *tab, u32 xcart, const u32 *xtab);
// Tells the region the bytes in [va, va + len) are dead (memory the program freed): every unit
// wholly inside (pinned ones excepted) drops its frame or swap copy and reads as zero on its
// next touch. Needs the swap on. Returns the units discarded.
u32 k64_vm_data_discard(u32 va, u32 len);
// True if the unit at va was never touched: not resident and not in the swap.
bool k64_vm_data_untouched(u32 va);
// State of the unit at va, for diagnostics. *bytes: bytes its swap copy holds.
typedef enum {
  K64_VMD_UNTOUCHED, K64_VMD_ROM,        // not resident: never touched / ROM-backed
  K64_VMD_CLEAN, K64_VMD_DIRTY,          // resident: still equal to its ROM bytes / written
  K64_VMD_SWAP_ZERO, K64_VMD_SWAP,       // evicted: all zero / compressed in a slab, or raw on the heap
} k64_vmd_state_t;
// Returns the state of the data unit holding va; *bytes (when not NULL) gets its swap copy's size.
k64_vmd_state_t k64_vm_data_state(u32 va, u32 *bytes);
// Physical address of the byte at va in the data region, touching the unit first if needed
// (for DMA into or out of it; a DMA must not cross an 8 KiB unit; with the swap on, pin it).
u32 k64_vm_data_phys(u32 va);
typedef struct {
  u32 units;     // 8 KiB units in the data region
  u32 frames;    // frames the pool holds
  u32 used;      // frames handed out
  u32 evicted;   // units sent to the swap
  u32 restored;  // units unpacked back from the swap
  u32 swap_bytes;   // bytes the swapped units hold now (slabs + raw blocks in the heap)
  u32 swap_raw;     // swapped units kept uncompressed (did not pack)
  u32 rom_loads;    // ROM-backed units fetched (k64_vm_data_map_rom)
  u32 lz_loads;     // units unpacked from ROM (k64_vm_data_map_lz4)
  u32 lz_ticks;     // CPU count ticks spent on them
  u32 swap_full;    // eviction candidates skipped: no room left for their swap copy
  u32 shrunk;       // pieces given back to the heap (k64_vm_data_shrink)
  u32 slabs;        // frames holding packed swap copies now (taken from the pool, not the heap)
} k64_vm_data_stats_t;
// Copies the data region counters into st.
void k64_vm_data_stats(k64_vm_data_stats_t *st);
