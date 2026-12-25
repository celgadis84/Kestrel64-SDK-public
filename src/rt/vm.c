// kestrel64-sdk — demand-paged code from ROM through the TLB (k64/vm.h).
//
// TLB entries map an even/odd pair of 4 KiB pages (PageMask 0), so the paging unit is 8 KiB
// and a unit is always loaded whole: no entry ever has an invalid half, every TLB exception
// in the range is a refill (ExcCode 2/3, through any of the vectors crt0 installs), except
// stores to a data unit mapped read-only because it still equals its ROM bytes (ExcCode 1,
// TLB modification: the unit turns dirty). k64_exception_entry jumps to k64_vm_refill /
// k64_vm_mod when this file is linked.
#include <k64/pack.h>
#include <k64/vm.h>
#include <k64/cpu.h>
#include <k64/debug.h>
#include <k64/mem.h>
#include <k64/heap.h>

#define UNIT     0x2000u
#define NONE     0xFFFFFFFFu
#define TLB_N    32
#define REF      0xFF000000u

extern const u8 __k64_vm_start[] __attribute__((weak));
extern const u8 __k64_vm_end[] __attribute__((weak));
extern const u8 __k64_vm_rom[] __attribute__((weak));

// Read by the assembly fast path: base VA, unit count, the unit -> EntryLo0 table (0 = not
// resident). EntryLo1 is EntryLo0 + one 4 KiB PFN step. Code entries carry a referenced flag
// in their top byte (REF; frames sit below 16 MiB, so PFN bits 29:24 are always 0 there):
// the refill fast path sets it, the replacement hand clears it (CLOCK, second chance).
u32 k64_vm_base, k64_vm_units;
u32 *k64_vm_table;
u64 k64_vm_frame[24] K64_ALIGN(16);
u64 k64_vm_stack[1024] K64_ALIGN(16);   // 8 KiB: fill / grow hooks may print

static u32 *owner;            // frame -> unit (NONE = free)
static u32 *fphys;            // frame -> physical address (k64_vm_add: not contiguous)
static u16 *hits;             // per unit: copies from ROM since k64_vm_keep_reset
static u8 *keep;              // per unit: not replaced (k64_vm_keep_hot)
static u32 nframes, hand, rom_cart, rom_len;
static k64_vm_stats_t stats;
// Code unit: UNIT (a TLB pair, one frame run) or, after k64_vm_code_4k, one 4 KiB page. Then the
// table is per page and a TLB entry may have one valid half (the refill writes both from the table).
u32 k64_vm_code4k;                 // read by the fast path and crash.c
static u32 cunit = UNIT;

// Data region (writable, demand-filled, evicted to the swap once k64_vm_data_swap is on):
// same table format, read by the assembly fast path after the code range check misses.
u32 k64_vmd_base, k64_vmd_units;
u32 *k64_vmd_table;
#define VMD_PIECES 96
#define VMD_MAX_FRAMES 1024   // 8 MiB of frames
static k64_vm_grow_t vmd_grow;   // asked for one more piece when the pool runs out
static u32 vmd_piece_phys[VMD_PIECES], vmd_piece_end[VMD_PIECES];   // frame index ranges
static void *vmd_piece_mem[VMD_PIECES];   // k64_malloc block of a heap piece (k64_vm_data_shrink frees it)
static u32 vmd_pieces;   // pieces given
static k64_vm_fill_t vmd_fill;
void (*k64_vm_restore_hook)(u32 va);   // TEMP swaphist
static k64_vm_data_stats_t vmd_stats;
static bool tlb_ready;

static void tlb_kill(u32 idx) {
  // an EntryHi in kseg0 never matches: unmapped addresses skip the TLB
  K64_C0_WRITE(10, 0x80000000u + idx * UNIT);
  K64_C0_WRITE(2, 0);
  K64_C0_WRITE(3, 0);
  K64_C0_WRITE(0, idx);
  __asm__ volatile("nop\n\ttlbwi\n\tnop\n\tnop");
}

static void tlb_drop(u32 va) {
  K64_C0_WRITE(10, va & ~(UNIT - 1));
  __asm__ volatile("nop\n\ttlbp\n\tnop\n\tnop");
  u32 idx = K64_C0_READ(0);
  if (!(idx & 0x80000000u)) tlb_kill(idx & 31);
}

void k64_vm_refill(void);   // the assembly fast path below
void k64_vm_refill4(void);  // the same with 4 KiB code units

static void tlb_reset(void) {
  K64_C0_WRITE(5, 0);   // PageMask: 4 KiB
  K64_C0_WRITE(6, 0);   // Wired: none
  for (u32 i = 0; i < TLB_N; i++) tlb_kill(i);
  // The TLB refill vector (0x80000000, taken with EXL clear) only ever sees TLB misses: jump
  // straight to the fast path instead of the general entry's ExcCode dispatch (~20
  // instructions and a second jump on every refill). Misses with EXL set still go there.
  u32 a = k64_vm_code4k ? (u32)k64_vm_refill4 : (u32)k64_vm_refill, *v = (u32 *)0x80000000u;
  v[0] = 0x3C1A0000u | ((a + 0x8000u) >> 16);   // lui   $k0, %hi(k64_vm_refill)
  v[1] = 0x275A0000u | (a & 0xFFFFu);            // addiu $k0, $k0, %lo(k64_vm_refill)
  v[2] = 0x03400008u;                            // jr    $k0
  v[3] = 0;                                      // nop
  k64_dcache_writeback(v, 16);
  k64_icache_invalidate(v, 16);
  tlb_ready = true;
}

// ---- data region swap: evicted units kept compressed in pool frames -----------------------
// vmd_swap[unit]: 0 = never touched (fill), SWAP_ZERO = evicted all-zero, else a slab block
// (LZ stream), a k64_malloc block (bit 1 set: the raw 8 KiB), or a PI cart address (below 0x80000000:
// SWAP_ROM) the unit's bytes are in (k64_vm_data_map_rom). Not resident: where the unit's
// bytes are. Resident: 0, or the cart address while the unit still equals it (mapped
// read-only; the first store marks it dirty and clears the entry). The LZ format (own): token = literal count (4 bits) | match length - 4 (4 bits),
// 15 = more in extension bytes (255 = continue); literals; 16-bit LE offset back. The last
// sequence has literals only and ends exactly at the end of the unit.
#define SWAP_ZERO 1u
#define SWAP_RAW  2u
#define SWAP_ROM(sw) ((sw) > SWAP_ZERO && (sw) < 0x80000000u)
// Inside SWAP_ROM (same clean / drop rules): PACK_FIRST + i = block i of the LZ4 range
// (k64_vm_data_map_lz4), no PI address is that low.
#define PACK_FIRST 16u
#define PACK_END   0x10000000u
static const u32 *pack_tab;               // (offset, size) pairs
static u32 pack_cart;
static u8 *pack_buf;                      // one unit from the heap, allocated by the first map
static const u32 *pack_xtab;              // second range XORed over the first (k64_vm_data_map_lz4_xor), or null
static u32 pack_xcart;
static u8 *pack_xbuf;                     // its unit unpacked, allocated by the first such map
static u32 *vmd_swap;
static u8 *vmd_pin;                       // per unit: pin count (k64_vm_data_pin)
static bool g_preloaded;                   // a preloaded set is in force
static u8 *vmd_hot;                       // per unit: 1 = referenced (preload / came back), 2 = was in once
static u32 vmd_owner[VMD_MAX_FRAMES];     // frame -> unit
static u32 vmd_hand;                      // next eviction candidate (FIFO over frames)
static u32 vmd_nfree;                     // frames given back by k64_vm_data_discard
static u16 lz_tab[4096];                  // hash of 4 bytes -> position + 1

static inline u32 rd32(const u8 *p) { u32 v; __builtin_memcpy(&v, p, 4); return v; }

static bool lz_ext(u8 *d, u32 *op, u32 cap, u32 v) {
  for (; v >= 255; v -= 255) { if (*op >= cap) return false; d[(*op)++] = 255; }
  if (*op >= cap) return false;
  d[(*op)++] = (u8)v;
  return true;
}

// One sequence: lit literals from s, then (mlen != 0) a match mlen bytes long off back.
static bool lz_seq(u8 *d, u32 *op, u32 cap, const u8 *s, u32 lit, u32 off, u32 mlen) {
  if (*op + lit + 4 > cap) return false;
  u32 t = (*op)++;
  d[t] = (u8)((lit >= 15 ? 15 : lit) << 4);
  if (lit >= 15 && !lz_ext(d, op, cap, lit - 15)) return false;
  if (*op + lit + 3 > cap) return false;
  for (u32 i = 0; i < lit; i++) d[(*op)++] = s[i];
  if (!mlen) return true;
  d[(*op)++] = (u8)off, d[(*op)++] = (u8)(off >> 8);
  u32 m = mlen - 4;
  d[t] |= (u8)(m >= 15 ? 15 : m);
  return m < 15 || lz_ext(d, op, cap, m - 15);
}

// Packs one unit into d (cap bytes); 0 if it does not fit.
static u32 lz_pack(const u8 *s, u8 *d, u32 cap) {
  for (u32 i = 0; i < 4096; i++) lz_tab[i] = 0;
  u32 ip = 0, anchor = 0, op = 0;
  while (ip + 8 <= UNIT) {
    u32 v = rd32(s + ip), h = (v * 2654435761u) >> 20;
    u32 ref = lz_tab[h];
    lz_tab[h] = (u16)(ip + 1);
    if (ref && rd32(s + ref - 1) == v) {
      ref--;
      u32 m = 4;
      while (ip + m < UNIT && s[ref + m] == s[ip + m]) m++;
      if (!lz_seq(d, &op, cap, s + anchor, ip - anchor, ip - ref, m)) return 0;
      ip += m;
      anchor = ip;
    } else
      ip++;
  }
  return lz_seq(d, &op, cap, s + anchor, UNIT - anchor, 0, 0) ? op : 0;
}

// Copies n bytes 4 at a time (lwl/lwr, swl/swr), then the tail; never touches a byte past
// either range. Safe for an overlapping match copy when dst - src >= 4: each word reads
// bytes already written.
static inline __attribute__((always_inline)) void lz_copy(u8 *d, const u8 *s, u32 n) {
  for (; n >= 8; n -= 8, d += 8, s += 8) {
    u32 a, b;
    __builtin_memcpy(&a, s, 4);
    __builtin_memcpy(d, &a, 4);
    __builtin_memcpy(&b, s + 4, 4);
    __builtin_memcpy(d + 4, &b, 4);
  }
  if (n >= 4) {
    u32 a;
    __builtin_memcpy(&a, s, 4);
    __builtin_memcpy(d, &a, 4);
    n -= 4, d += 4, s += 4;
  }
  while (n--) *d++ = *s++;
}

// Unpacks one unit; returns the stream's length.
static u32 lz_unpack(const u8 *s, u8 *d) {
  const u8 *s0 = s;
  u8 *op = d, *const end = d + UNIT;
  for (;;) {
    u32 t = *s++, l = t >> 4, b;
    if (l == 15) do l += b = *s++; while (b == 255);
    lz_copy(op, s, l);
    op += l;
    s += l;
    if (op >= end) return (u32)(s - s0);
    u32 off = s[0] | (u32)s[1] << 8, m = t & 15;
    s += 2;
    if (m == 15) do m += b = *s++; while (b == 255);
    m += 4;
    if (off >= 4)
      lz_copy(op, op - off, m);
    else if (off == 1)
      __builtin_memset(op, op[-1], m);
    else
      for (u32 i = 0; i < m; i++) op[i] = op[(int)i - (int)off];
    op += m;
  }
}

static u32 frame_phys(u32 f) {
  u32 i = 0;
  while (f >= vmd_piece_end[i]) i++;
  return vmd_piece_phys[i] + (f - (i ? vmd_piece_end[i - 1] : 0)) * UNIT;
}

static u8 lz_buf[UNIT];
u32 g_packT, g_packN, g_faultT, g_faultN, g_dropT, g_fillN;   // TEMP spike
static inline u32 tnow(void) { u32 v; __asm__ volatile("mfc0 %0,$9" : "=r"(v)); return v; }

// Swap slabs: packed units live in pool frames, not in the heap (thousands of small blocks
// would fragment it until the program's own allocations fail). When the open slab is full, the
// frame being evicted becomes the next one (owner SLAB) and holds the packed copies of the
// next evictions, bump-allocated. Packed units are small, so one frame keeps several units out
// of the pool. A slab frame goes back to the pool when its last copy is restored or dropped.
#define SLAB 0xFFFFFFFEu
static u32 slab_f = NONE, slab_off;
static u16 slab_live[VMD_MAX_FRAMES];
static u16 slab_bytes[VMD_MAX_FRAMES];   // live packed bytes per slab (4-aligned), for compaction

// Length of one packed stream (the bytes lz_unpack would read), without unpacking it.
static u32 lz_len(const u8 *s) {
  const u8 *s0 = s;
  u32 op = 0;
  for (;;) {
    u32 t = *s++, l = t >> 4, b;
    if (l == 15) do l += b = *s++; while (b == 255);
    s += l;
    op += l;
    if (op >= UNIT) return (u32)(s - s0);
    u32 m = t & 15;
    s += 2;
    if (m == 15) do m += b = *s++; while (b == 255);
    op += m + 4;
  }
}

static u32 frame_of_phys(u32 phys) {   // pool frame holding phys, NONE if outside the pool
  for (u32 i = 0; i < vmd_pieces; i++) {
    u32 first = i ? vmd_piece_end[i - 1] : 0, b = vmd_piece_phys[i];
    if (phys >= b && phys < b + (vmd_piece_end[i] - first) * UNIT) return first + (phys - b) / UNIT;
  }
  return NONE;
}

static u32 slab_frame_of(u32 sw) {   // the slab frame a swap blob lives in, NONE for a heap blob
  u32 f = frame_of_phys((sw & ~SWAP_RAW) & 0x1FFFFFFFu);
  return f != NONE && f < VMD_MAX_FRAMES && vmd_owner[f] == SLAB ? f : NONE;
}

static void swap_free(u32 sw) {
  u32 f = slab_frame_of(sw);
  if (f == NONE) {
    k64_free((void *)(sw & ~SWAP_RAW));
    return;
  }
  slab_bytes[f] -= (lz_len((const u8 *)sw) + 3) & ~3u;
  if (!--slab_live[f] && f != slab_f) {   // empty slab: back to the pool
    vmd_owner[f] = NONE;
    vmd_nfree++;
    vmd_stats.slabs--;
  }
}

static u8 *slab_alloc(u32 n) {   // 4-byte aligned (bit 1 of a swap word is SWAP_RAW)
  n = (n + 3) & ~3u;
  if (slab_f == NONE || slab_off + n > UNIT) return 0;
  u8 *p = (u8 *)K64_KSEG0(frame_phys(slab_f)) + slab_off;
  slab_off += n;
  slab_live[slab_f]++;
  slab_bytes[slab_f] += n;
  return p;
}

// Packed copies freed out of older slabs leave holes that only an empty slab gives back. When
// a new slab opens, the sparsest older one moves its copies into it (when they fit) and returns
// to the pool, so slabs stay close to the bytes they hold instead of one frame per few copies.
static void slab_compact(void) {
  u32 s = NONE, best = UNIT;
  for (u32 f = 0; f < vmd_stats.used && f < VMD_MAX_FRAMES; f++)
    if (vmd_owner[f] == SLAB && f != slab_f && slab_bytes[f] < best) best = slab_bytes[f], s = f;
  if (s == NONE || best > UNIT - slab_off) return;
  u32 from = (u32)K64_KSEG0(frame_phys(s));
  for (u32 v = 0; v < k64_vmd_units && slab_live[s]; v++) {
    u32 sw = vmd_swap[v];
    if (sw < 0x80000000u || (sw & SWAP_RAW) || sw - from >= UNIT) continue;
    u32 n = lz_len((const u8 *)sw);
    u8 *p = slab_alloc(n);
    if (!p) break;   // (cannot happen: the bytes fit)
    __builtin_memcpy(p, (const u8 *)sw, n);
    vmd_swap[v] = (u32)p;
    slab_live[s]--;
    slab_bytes[s] -= (n + 3) & ~3u;
  }
  if (!slab_live[s]) {
    vmd_owner[s] = NONE;
    vmd_nfree++;
    vmd_stats.slabs--;
  }
}

static void slab_start(u32 f) {   // frame f (its unit already packed to lz_buf) becomes the slab
  if (slab_f != NONE && !slab_live[slab_f]) {
    vmd_owner[slab_f] = NONE;
    vmd_nfree++;
    vmd_stats.slabs--;
  }
  slab_f = f;
  slab_off = 0;
  slab_live[f] = 0;
  slab_bytes[f] = 0;
  vmd_owner[f] = SLAB;
  vmd_stats.slabs++;
}

// Fills the frame at phys with the UNIT ROM bytes at PI address cart. The PI DMA needs an even
// cart address: an odd one is fetched from cart - 1, shifted down one byte through kseg0 and
// its last byte read over PI I/O (reads of byte-reversed files of odd size land there).
#ifdef K64_VM_ROMTRACE
static bool vmd_trace_quiet;   // k64_vm_data_map_rom's eager fill is not a touch
#endif
// The n-byte stream at PI address cart, unpacked (n == UNIT: stored raw) into the unit at dst.
static void pack_read(u8 *dst, u32 cart, u32 n) {
  u8 *to = n == UNIT ? dst : pack_buf;
  k64_dcache_writeback_invalidate(to, (n + 1) & ~1u);
  while (PI_STATUS & (PI_ST_DMA_BUSY | PI_ST_IO_BUSY)) {}
  PI_DRAM_ADDR = (u32)to & 0x1fffffffu;
  PI_CART_ADDR = cart;
  PI_WR_LEN = ((n + 1) & ~1u) - 1;
  while (PI_STATUS & (PI_ST_DMA_BUSY | PI_ST_IO_BUSY)) {}
  PI_STATUS = PI_WR_CLR_INTR;
  if (n != UNIT) k64_lz4_decode(dst, UNIT, pack_buf, n);
}

// Unpacks block i of the LZ4 range into the frame at phys.
static void pack_fetch(u32 phys, u32 i) {
  u32 t0 = K64_C0_READ(9);
  u8 *dst = (u8 *)K64_KSEG0(phys);
  u32 off = pack_tab[2 * i], n = pack_tab[2 * i + 1];
  k64_dcache_writeback_invalidate(dst, UNIT);   // the evicted unit's lines
  if (n == 0) {
    for (u32 k = 0; k < UNIT; k += 8) *(u64 *)(dst + k) = 0;
  } else
    pack_read(dst, pack_cart + off, n);
  if (pack_xtab && pack_xtab[2 * i + 1]) {
    pack_read(pack_xbuf, pack_xcart + pack_xtab[2 * i], pack_xtab[2 * i + 1]);
    for (u32 k = 0; k < UNIT; k += 8) *(u64 *)(dst + k) ^= *(const u64 *)(pack_xbuf + k);
  }
  k64_dcache_writeback_invalidate(dst, UNIT);
  vmd_stats.lz_loads++;
  vmd_stats.lz_ticks += K64_C0_READ(9) - t0;
}

static void rom_fetch(u32 phys, u32 cart) {
  if (cart < PACK_END) {
    pack_fetch(phys, cart - PACK_FIRST);
    return;
  }
  u8 *dst = (u8 *)K64_KSEG0(phys);
  k64_dcache_writeback_invalidate(dst, UNIT);   // the evicted unit's lines
  while (PI_STATUS & (PI_ST_DMA_BUSY | PI_ST_IO_BUSY)) {}
  PI_DRAM_ADDR = phys;
  PI_CART_ADDR = cart & ~1u;
  PI_WR_LEN = UNIT - 1;
  while (PI_STATUS & (PI_ST_DMA_BUSY | PI_ST_IO_BUSY)) {}
  PI_STATUS = PI_WR_CLR_INTR;
  vmd_stats.rom_loads++;
#ifdef K64_VM_ROMTRACE
  if (!vmd_trace_quiet) k64_printf("[romf] %08x\n", cart);   // measurement builds only (page access trace)
#endif
  if (!(cart & 1)) return;
  u32 last = cart + UNIT - 1;
  u32 w = *(volatile const u32 *)K64_KSEG1(last & ~3u);
  for (u32 i = 0; i < UNIT - 1; i++) dst[i] = dst[i + 1];
  dst[UNIT - 1] = (u8)(w >> (8 * (3 - (last & 3))));
  // the frame is read through its mapped address next: nothing may stay under the alias
  k64_dcache_writeback_invalidate(dst, UNIT);
}

// Frees a frame: its unit goes to the swap (compressed in the heap). NONE if none can go.
// A frame k64_vm_data_discard gave back, NONE if none.
static u32 vmd_take_free(void) {
  for (u32 f = 0; vmd_nfree && f < vmd_stats.used; f++)
    if (vmd_owner[f] == NONE) {
      vmd_nfree--;
      return f;
    }
  vmd_nfree = 0;
  return NONE;
}

static u32 vmd_slab_budget;   // frames one eviction may turn into slabs before giving up
static u32 vmd_evict(void) {
  bool nomem = false;   // the heap refused a swap blob: dirty frames are not packed again this pass
  for (u32 tries = vmd_stats.frames * 2; tries--;) {   // second turn: the preloaded set too
    u32 f = vmd_hand;
    vmd_hand = vmd_hand + 1 == vmd_stats.frames ? 0 : vmd_hand + 1;
    u32 u = vmd_owner[f];
    if (u == NONE) return f;
    if (u == SLAB || vmd_pin[u]) continue;
    // second chance: the hand takes a referenced unit's mark and passes; it goes the next turn
    // unless it faulted again. A mark that stayed for good left one frame for everything else,
    // and two units outside the set evicted each other on every touch (150 ms frames).
    if (vmd_hot[u] == 1) {
      vmd_hot[u] = 2;
      continue;
    }
    if (SWAP_ROM(vmd_swap[u])) {   // clean: dropped, refetched from ROM on its next touch
      tlb_drop(k64_vmd_base + u * UNIT);
      k64_vmd_table[u] = 0;
      vmd_stats.evicted++;
      return f;
    }
    // the frame's lines are tagged by physical address and the unit is 8 KiB aligned: kseg0
    // reads hit the same lines the mapped accesses left, no flush needed first
    const u8 *src = (const u8 *)K64_KSEG0(frame_phys(f));
    u32 any = 0;
    for (u32 i = 0; i < UNIT; i += 8) any |= *(const u32 *)(src + i) | *(const u32 *)(src + i + 4);
    u32 sw = SWAP_ZERO;
    if (any) {
      if (nomem) {   // (packing 8 KiB only to fail the allocation again cost more than the fault)
        vmd_stats.swap_full++;
        continue;
      }
      u32 tp = tnow();
      u32 n = lz_pack(src, lz_buf, UNIT - 64);
      g_packT += tnow() - tp, g_packN++;
      // packed units go to slabs (guest frames), never the host heap: thousands of small
      // blobs fragment it until the host's own allocations fail; raw ones still use the heap
      u8 *blob = n ? slab_alloc(n) : k64_malloc(UNIT);
      bool to_slab = false;
      if (!blob && n && f < VMD_MAX_FRAMES) {   // slab full: this frame becomes the next slab
        tlb_drop(k64_vmd_base + u * UNIT);
        slab_start(f);
        blob = slab_alloc(n);
        to_slab = true;
      }
      if (!blob) {   // heap full: leave this one resident, a clean / all-zero frame may still go
        vmd_stats.swap_full++;
        nomem = true;
        continue;
      }
      __builtin_memcpy(blob, n ? lz_buf : src, n ? n : UNIT);
      if (to_slab) {   // the unit is in the swap, but this frame is no longer free: go on
        k64_vmd_table[u] = 0;
        vmd_swap[u] = (u32)blob;
        vmd_stats.swap_bytes += n;
        vmd_stats.evicted++;
        slab_compact();   // the sparsest older slab may go back to the pool (the hand finds it)
        // units over half a slab give no frame back: a row of them is one pack per frame (23
        // packs, 70 ms in one reserve), so the caller that can wait takes it up next time
        if (!--vmd_slab_budget) return NONE;
        continue;
      }
      sw = (u32)blob | (n ? 0 : SWAP_RAW);
      vmd_stats.swap_bytes += n ? n : UNIT;
      if (!n) vmd_stats.swap_raw++;
    }
    tlb_drop(k64_vmd_base + u * UNIT);
    k64_vmd_table[u] = 0;
    vmd_swap[u] = sw;
    vmd_stats.evicted++;
    return f;
  }
  return NONE;
}

// Slow path, called from k64_vm_refill with EXL still set (interrupts masked, no nested
// exception possible: everything here is resident). Returns the unit's EntryLo0, 0 = not ours.
static u32 vmd_fault0(u32 va);
static u32 vmd_fault(u32 va) {
  u32 t = tnow();
  u32 r = vmd_fault0(va);
  g_faultT += tnow() - t, g_faultN++;
  return r;
}
static u32 vmd_fault0(u32 va) {
  u32 unit = (va - k64_vmd_base) / UNIT;
  if (!k64_vmd_table || unit >= k64_vmd_units) return 0;
  bool store = (K64_C0_READ(13) & 0x7C) != (2u << 2);   // Mod or store miss
  u32 lo = k64_vmd_table[unit];
  if (lo) {   // resident: only a store to a clean ROM unit gets here
    if (!(lo & 4u)) {
      tlb_drop(va);   // its read-only entry (Mod) must not stay beside the new one
      lo |= 4u;
      k64_vmd_table[unit] = lo;
      vmd_swap[unit] = 0;
    }
    return lo;
  }
  u32 f;
  if (vmd_nfree && (f = vmd_take_free()) != NONE) {
  } else if (vmd_stats.used < vmd_stats.frames || (vmd_grow && vmd_grow() && vmd_stats.used < vmd_stats.frames)) {
    f = vmd_stats.used++;
  } else if (!vmd_swap || (vmd_slab_budget = ~0u, f = vmd_evict()) == NONE) {
    return 0;   // pool exhausted: fault
  }
  vmd_owner[f] = unit;
  u32 phys = frame_phys(f);
  u8 *dst = (u8 *)K64_KSEG0(phys);
  u32 sw = vmd_swap ? vmd_swap[unit] : 0;
  if (SWAP_ROM(sw)) {   // ROM-backed: one PI DMA straight into the frame
    // a clean unit that faults again is referenced, one that faults for the first time is not
    if (g_preloaded && vmd_hot[unit] != 1) vmd_hot[unit] = vmd_hot[unit] ? 1 : 2;
    rom_fetch(phys, sw);
    // PFN | C=3 | V | G, read-only while clean; D at once for a store
    lo = ((phys >> 12) << 6) | (3u << 3) | 2u | 1u;
    if (store) {
      lo |= 4u;
      vmd_swap[unit] = 0;
    }
    k64_vmd_table[unit] = lo;
    return lo;
  }
  if (sw > SWAP_ZERO) {   // back from the swap
    if (sw & SWAP_RAW) {
      __builtin_memcpy(dst, (void *)(sw & ~SWAP_RAW), UNIT);
      vmd_stats.swap_bytes -= UNIT;
      vmd_stats.swap_raw--;
    } else {
      k64_unpack_count++;
      vmd_stats.swap_bytes -= lz_unpack((const u8 *)sw, dst);
    }
    swap_free(sw);
    vmd_stats.restored++;
    // after a preload a unit that had to come back is preferred too: without this the units the
    // list missed swap among themselves while listed ones that are never used stay resident
    if (g_preloaded) vmd_hot[unit] = 1;
    if (k64_vm_restore_hook) k64_vm_restore_hook(k64_vmd_base + unit * UNIT);   // TEMP swaphist
  } else if (sw == 0 && vmd_fill && ++g_fillN)
    vmd_fill(k64_vmd_base + unit * UNIT, dst, UNIT);
  else
    for (u32 i = 0; i < UNIT; i += 8) *(u64 *)(dst + i) = 0;
  if (vmd_swap) vmd_swap[unit] = 0;
  // the frame is reached through its mapped address from now on: no line may stay under
  // the kseg0 alias
  k64_dcache_writeback_invalidate(dst, UNIT);
  // PFN | C=3 | D | V | G: writable
  lo = ((phys >> 12) << 6) | (3u << 3) | 4u | 2u | 1u;
  k64_vmd_table[unit] = lo;
  return lo;
}

u32 k64_vm_fault(u32 va) {
  u32 unit = (va - k64_vm_base) / cunit;
  if (!k64_vm_table || unit >= k64_vm_units) return vmd_fault(va);
  if ((K64_C0_READ(13) & 0x7C) == (1u << 2)) return 0;   // store to the paged code: fault
  if (k64_vm_table[unit]) {           // resident but refilled here (cannot happen via asm)
    stats.refills++;
    if (!k64_vm_code4k) return k64_vm_table[unit] & ~REF;
    tlb_drop(va);
    return 1;
  }
  u32 t0 = k64_count();
  // CLOCK: a frame whose unit was refilled since the hand last passed gets a second chance
  // (flag cleared, TLB entry dropped so its next use refills and marks it again); the first
  // unreferenced one goes. Two turns at most: the first clears every flag.
  u32 f, old;
  for (;;) {
    f = hand;
    hand = hand + 1 == nframes ? 0 : hand + 1;
    u32 u = old = owner[f];
    if (u == NONE) break;
    if (keep[u]) continue;
    if (k64_vm_table[u] & REF) {
      k64_vm_table[u] &= ~REF;
      tlb_drop(k64_vm_base + u * cunit);
      stats.second++;
      continue;
    }
    k64_vm_table[u] = 0;
    tlb_drop(k64_vm_base + u * cunit);
    break;
  }
  u32 phys = fphys[f], off = unit * cunit;
  u32 len = rom_len - off < cunit ? rom_len - off : cunit;
  // Only the frame's own lines go. D-cache (8 KiB, index = VA bits 12:4): a unit and its
  // frame are both 8 KiB aligned, so the KSEG0 alias hits the same lines; the code is never
  // stored to (D=0), so nothing is dirty and the hit ops never write back other data.
  for (u32 a = (u32)K64_KSEG0(phys); a < (u32)K64_KSEG0(phys) + cunit; a += K64_DCACHE_LINE)
    K64_CACHE_OP(K64_D_HIT_WB_INV, a);   // (the helper turns 8 KiB into a whole sweep)
  // 4 KiB units: the old unit's (clean) D lines may sit at the other colour of its mapped address
  if (k64_vm_code4k && old != NONE) {
    u32 dx = 0x80000000u | ((k64_vm_base + old * cunit) & (K64_DCACHE_SIZE - 1));
    for (u32 a = dx; a < dx + cunit; a += K64_DCACHE_LINE) K64_CACHE_OP(K64_D_INDEX_WB_INV, a);
  }
  while (PI_STATUS & (PI_ST_DMA_BUSY | PI_ST_IO_BUSY)) {}
  PI_DRAM_ADDR = phys;
  PI_CART_ADDR = rom_cart + off;
  PI_WR_LEN = ((len + 1) & ~1u) - 1;
  while (PI_STATUS & (PI_ST_DMA_BUSY | PI_ST_IO_BUSY)) {}
  PI_STATUS = PI_WR_CLR_INTR;
  // I-cache (16 KiB, index = VA bits 13:5): the old unit's lines sit at the indices of its
  // mapped address, which no longer translates. Index-invalidate those 8 KiB of indices
  // (256 lines) through KSEG0 instead of the whole cache.
  if (old != NONE) {
    u32 ix = 0x80000000u | ((k64_vm_base + old * cunit) & (K64_ICACHE_SIZE - 1));
    for (u32 a = ix; a < ix + cunit; a += K64_ICACHE_LINE) K64_CACHE_OP(K64_I_INDEX_INVALIDATE, a);
  }
  owner[f] = unit;
  if (hits[unit] != 0xFFFFu) hits[unit]++;
  stats.loads++;
  stats.rom_bytes += len;
  // PFN | C=3 (cacheable noncoherent) | V | G; D=0: read-only
  u32 lo = ((phys >> 12) << 6) | (3u << 3) | 2u | 1u;
  k64_vm_table[unit] = lo;
  stats.load_ticks += k64_count() - t0;
  if (!k64_vm_code4k) return lo;
  tlb_drop(va);   // the pair's entry with this half invalid
  return 1;       // the fast path writes both halves from the table
}

void k64_vm_code_4k(bool on) { k64_vm_code4k = on; }

bool k64_vm_init(void *pool, u32 size) {
  if (!__k64_vm_start || __k64_vm_end <= __k64_vm_start) return false;
  k64_vm_base = (u32)__k64_vm_start & ~(UNIT - 1);
  cunit = k64_vm_code4k ? 0x1000u : UNIT;
  rom_len = (u32)(__k64_vm_end - (const u8 *)k64_vm_base);
  rom_cart = 0x10000000u + (u32)__k64_vm_rom - ((u32)__k64_vm_start - k64_vm_base);
  k64_vm_units = (rom_len + cunit - 1) / cunit;
  if (k64_vm_code4k) k64_vm_units = (k64_vm_units + 1) & ~1u;   // the refill reads pairs
  u32 p = ((u32)pool + UNIT - 1) & ~(UNIT - 1);   // 8 KiB: the fault's D$ ops go through the KSEG0 alias
  size -= p - (u32)pool;
  nframes = size / cunit;
  K64_ASSERT(nframes >= 2);
  if (nframes > k64_vm_units) nframes = k64_vm_units;
  static u32 *tab;
  tab = k64_malloc(k64_vm_units * 4 * 3);   // table; owner and fphys: room for k64_vm_add
  hits = k64_malloc(k64_vm_units * 3);
  K64_ASSERT(tab && hits);
  keep = (u8 *)(hits + k64_vm_units);
  k64_vm_keep_reset();
  owner = tab + k64_vm_units;
  fphys = owner + k64_vm_units;
  for (u32 i = 0; i < k64_vm_units; i++) tab[i] = 0;
  for (u32 i = 0; i < nframes; i++) owner[i] = NONE, fphys[i] = K64_PHYS(p) + i * cunit;
  hand = 0;
  stats = (k64_vm_stats_t){ .units = k64_vm_units, .frames = nframes };
  u32 sr = k64_status();
  k64_set_status(sr & ~1u);
  tlb_reset();
  k64_vm_table = tab;
  k64_set_status(sr);
  return true;
}

void k64_vm_keep_reset(void) {
  if (!hits) return;
  for (u32 u = 0; u < k64_vm_units; u++) hits[u] = 0, keep[u] = 0;
}

u32 k64_vm_keep_hot(u32 size) {
  if (!hits) return 0;
  u32 n = size / cunit, got = 0;
  if (n > nframes / 2) n = nframes / 2;   // the policy needs frames left to replace
  for (u32 u = 0; u < k64_vm_units; u++) keep[u] = 0;
  for (; got < n; got++) {
    u32 best = NONE, top = 1;   // a single load is not a repeat fault
    for (u32 u = 0; u < k64_vm_units; u++)
      if (!keep[u] && hits[u] > top) best = u, top = hits[u];
    if (best == NONE) break;
    keep[best] = 1;
  }
  return got;
}

bool k64_vm_add(void *mem, u32 size) {
  u32 n = size / cunit;
  if (!k64_vm_table || (u32)mem & (cunit - 1) || !n || n > k64_vm_units - nframes) return false;
  u32 sr = k64_status();
  k64_set_status(sr & ~1u);
  for (u32 i = 0; i < n; i++) owner[nframes + i] = NONE, fphys[nframes + i] = K64_PHYS(mem) + i * cunit;
  nframes += n;
  stats.frames = nframes;
  k64_set_status(sr);
  return true;
}

// drops the preloaded set's hold on the pools
static void preload_release(void) {
  g_preloaded = false;
  if (keep)
    for (u32 u = 0; u < k64_vm_units; u++) keep[u] = 0;
  if (vmd_hot)
    for (u32 u = 0; u < k64_vmd_units; u++) vmd_hot[u] = 0;
}
void k64_vm_remove(u32 size) {
  u32 n = size / cunit;
  if (!k64_vm_table) return;
  preload_release();   // the phase that preloaded is over
  u32 sr = k64_status();
  k64_set_status(sr & ~1u);
  for (; n && nframes > 2; n--) {
    u32 u = owner[--nframes];
    if (u == NONE) continue;
    k64_vm_table[u] = 0;
    tlb_drop(k64_vm_base + u * cunit);
    // no line may outlive the frame: D-cache (clean, but the memory gets a new owner) and,
    // as in the fault, the I-cache lines of the unit
    for (u32 a = (u32)K64_KSEG0(fphys[nframes]); a < (u32)K64_KSEG0(fphys[nframes]) + cunit; a += K64_DCACHE_LINE)
      K64_CACHE_OP(K64_D_HIT_WB_INV, a);
    u32 dx = 0x80000000u | ((k64_vm_base + u * cunit) & (K64_DCACHE_SIZE - 1));
    if (k64_vm_code4k)
      for (u32 a = dx; a < dx + cunit; a += K64_DCACHE_LINE) K64_CACHE_OP(K64_D_INDEX_WB_INV, a);
    u32 ix = 0x80000000u | ((k64_vm_base + u * cunit) & (K64_ICACHE_SIZE - 1));
    for (u32 a = ix; a < ix + cunit; a += K64_ICACHE_LINE) K64_CACHE_OP(K64_I_INDEX_INVALIDATE, a);
  }
  if (hand >= nframes) hand = 0;
  stats.frames = nframes;
  k64_set_status(sr);
}

bool k64_vm_pin(void *mem, u32 size) {
  const u32 PAIR = 0x80000u;   // one wired entry: even + odd 256 KiB pages
  u32 n = size / PAIR;
  if (!k64_vm_table || k64_vm_code4k || !n || n > 8 || size % PAIR || (u32)mem & (PAIR / 2 - 1) ||
      k64_vm_base & (PAIR - 1) || size > k64_vm_units * UNIT)
    return false;
  u32 phys = K64_PHYS(mem), len = rom_len < size ? rom_len : size;
  u32 sr = k64_status();
  k64_set_status(sr & ~1u);
  // drop whatever the range already has: TLB entries and pool frames (their units now live here)
  for (u32 f = 0; f < nframes; f++)
    if (owner[f] != NONE && owner[f] < size / UNIT) {
      tlb_drop(k64_vm_base + owner[f] * UNIT);
      owner[f] = NONE;
    }
  k64_dcache_writeback_invalidate(mem, size);
  while (PI_STATUS & (PI_ST_DMA_BUSY | PI_ST_IO_BUSY)) {}
  PI_DRAM_ADDR = phys;
  PI_CART_ADDR = rom_cart;
  PI_WR_LEN = ((len + 1) & ~1u) - 1;
  while (PI_STATUS & (PI_ST_DMA_BUSY | PI_ST_IO_BUSY)) {}
  PI_STATUS = PI_WR_CLR_INTR;
  // the range's old I-cache lines sit at its virtual indices: index-invalidate every line
  for (u32 a = 0x80000000u; a < 0x80000000u + K64_ICACHE_SIZE; a += K64_ICACHE_LINE)
    K64_CACHE_OP(K64_I_INDEX_INVALIDATE, a);
  // the table keeps each unit's EntryLo0 (crash.c / prof_cpu.py translate through it)
  for (u32 u = 0; u < size / UNIT; u++) k64_vm_table[u] = ((phys + u * UNIT) >> 12 << 6) | (3u << 3) | 2u | 1u;
  for (u32 i = 0; i < n; i++) {
    u32 lo = ((phys + i * PAIR) >> 12 << 6) | (3u << 3) | 2u | 1u;   // PFN | C=3 | V | G, read-only
    K64_C0_WRITE(5, 0x7E000u);   // PageMask: 256 KiB pages
    K64_C0_WRITE(10, k64_vm_base + i * PAIR);
    K64_C0_WRITE(2, lo);
    K64_C0_WRITE(3, lo + (0x40000u >> 12 << 6));
    K64_C0_WRITE(0, i);
    __asm__ volatile("nop\n\ttlbwi\n\tnop\n\tnop");
  }
  K64_C0_WRITE(5, 0);
  K64_C0_WRITE(6, n);   // Wired: tlbwr never picks them
  stats.rom_bytes += len;
  k64_set_status(sr);
  return true;
}

void k64_vm_stats(k64_vm_stats_t *st) { *st = stats; }

bool k64_vm_data_init(u32 va, u32 size, void *pool, u32 pool_size, k64_vm_fill_t fill) {
  if (k64_vmd_table || (va | size) & (UNIT - 1) || !size) return false;
  if (va < 0xC0000000u || va - 1 + size < va) return false;   // kseg2/kseg3, no wrap
  if (k64_vm_table && va < k64_vm_base + k64_vm_units * UNIT &&
      k64_vm_base < va + size) return false;
  u32 p = ((u32)pool + UNIT - 1) & ~(UNIT - 1);   // 8 KiB: the fault's D$ ops go through the KSEG0 alias
  if (pool_size < p - (u32)pool + UNIT) return false;
  pool_size -= p - (u32)pool;
  u32 units = size / UNIT;
  u32 *tab = k64_malloc(units * 4);
  K64_ASSERT(tab);
  for (u32 i = 0; i < units; i++) tab[i] = 0;
  u32 n = pool_size / UNIT;
  if (n > VMD_MAX_FRAMES) n = VMD_MAX_FRAMES;
  vmd_piece_phys[0] = K64_PHYS(p);
  vmd_piece_end[0] = n;
  vmd_pieces = 1;
  vmd_fill = fill;
  vmd_stats = (k64_vm_data_stats_t){ .units = units, .frames = n };
  u32 sr = k64_status();
  k64_set_status(sr & ~1u);
  if (!tlb_ready) tlb_reset();
  k64_vmd_base = va;
  k64_vmd_units = units;
  k64_vmd_table = tab;
  k64_set_status(sr);
  return true;
}

bool k64_vm_data_add_pool(void *pool, u32 pool_size) {
  if (!k64_vmd_table || vmd_pieces == VMD_PIECES) return false;
  u32 p = ((u32)pool + UNIT - 1) & ~(UNIT - 1);   // 8 KiB: the fault's D$ ops go through the KSEG0 alias
  if (pool_size < p - (u32)pool + UNIT) return false;
  u32 n = (pool_size - (p - (u32)pool)) / UNIT;
  if (n > VMD_MAX_FRAMES - vmd_stats.frames) n = VMD_MAX_FRAMES - vmd_stats.frames;
  if (!n) return false;
  u32 sr = k64_status();
  k64_set_status(sr & ~1u);   // the fault path reads the pieces
  vmd_piece_phys[vmd_pieces] = K64_PHYS(p);
  vmd_piece_end[vmd_pieces] = vmd_stats.frames + n;
  vmd_piece_mem[vmd_pieces] = 0;
  vmd_pieces++;
  vmd_stats.frames += n;
  k64_set_status(sr);
  return true;
}

bool k64_vm_data_add_heap_pool(void *pool, u32 pool_size) {
  if (!k64_vm_data_add_pool(pool, pool_size)) return false;
  vmd_piece_mem[vmd_pieces - 1] = pool;
  return true;
}

// Frame below `lim` that can take another unit at no swap cost: free, or holding an unpinned
// unit that is clean ROM-backed (dropped, refetched on touch) or all zero (SWAP_ZERO). The
// victim's unit is evicted here. NONE if there is none.
static u32 vmd_cheap_frame(u32 lim) {
  for (u32 f = 0; f < lim && f < vmd_stats.used; f++) {
    u32 u = vmd_owner[f];
    if (u == NONE) return f;
    if (u == SLAB || vmd_pin[u]) continue;
    u32 sw = vmd_swap[u];
    if (!SWAP_ROM(sw)) {
      const u8 *s = (const u8 *)K64_KSEG0(frame_phys(f));
      u32 any = 0;
      for (u32 i = 0; i < UNIT && !any; i += 8) any = *(const u32 *)(s + i) | *(const u32 *)(s + i + 4);
      if (any) continue;
      sw = SWAP_ZERO;
    }
    tlb_drop(k64_vmd_base + u * UNIT);
    k64_vmd_table[u] = 0;
    vmd_swap[u] = sw;
    vmd_owner[f] = NONE;
    vmd_stats.evicted++;
    return f;
  }
  return NONE;
}

// Piece L (not the first) leaves the region; the frames of the pieces after it renumber.
static bool vmd_busy;   // frames are being moved or evicted outside a fault
static u32 vmd_drop_piece(u32 L) {
  if (vmd_busy || !vmd_swap || !L) return 0;
  u32 sr = k64_status();
  if (sr & 2u) return 0;   // EXL: inside the fault path / grow hook
  k64_set_status(sr & ~1u);
  vmd_busy = true;
  u32 lo = vmd_piece_end[L - 1], hi = vmd_piece_end[L];
  u32 top = vmd_stats.used < hi ? vmd_stats.used : hi;
  u32 ret = 0;
  for (u32 f = lo; f < top; f++)
    if (vmd_owner[f] != NONE && vmd_owner[f] != SLAB && vmd_pin[vmd_owner[f]]) goto out;   // a DMA uses it
  for (u32 f = lo; f < top; f++) {
    u32 u = vmd_owner[f];
    if (u == NONE) continue;
    if (u == SLAB) {   // swap slab: its packed copies move to a cheap frame below, swap words follow
      u32 g = vmd_cheap_frame(lo);
      if (g == NONE) goto out;
      u32 from = (u32)K64_KSEG0(frame_phys(f)), to = (u32)K64_KSEG0(frame_phys(g));
      __builtin_memcpy((void *)to, (const void *)from, UNIT);
      k64_dcache_writeback_invalidate((void *)to, UNIT);
      for (u32 v = 0; v < k64_vmd_units; v++) {
        u32 sw = vmd_swap[v];
        if (sw >= 0x80000000u && (sw & ~SWAP_RAW) - from < UNIT) vmd_swap[v] = sw - from + to;
      }
      slab_live[g] = slab_live[f];
      slab_bytes[g] = slab_bytes[f];
      vmd_owner[g] = SLAB;
      vmd_owner[f] = NONE;
      if (slab_f == f) slab_f = g;
      continue;
    }
    u32 va = k64_vmd_base + u * UNIT, old = k64_vmd_table[u];
    if (SWAP_ROM(vmd_swap[u])) {   // clean ROM unit: dropped
      tlb_drop(va);
      k64_vmd_table[u] = 0;
      vmd_owner[f] = NONE;
      vmd_stats.evicted++;
      continue;
    }
    u32 g = vmd_cheap_frame(lo);
    const u8 *src = (const u8 *)K64_KSEG0(frame_phys(f));
    if (g != NONE) {   // moved: same bytes, another frame (lines are tagged by physical address)
      u32 phys = frame_phys(g);
      u8 *dst = (u8 *)K64_KSEG0(phys);
      __builtin_memcpy(dst, src, UNIT);
      k64_dcache_writeback_invalidate(dst, UNIT);
      tlb_drop(va);
      k64_vmd_table[u] = ((phys >> 12) << 6) | (old & 0x3Fu);
      vmd_owner[g] = u;
      vmd_owner[f] = NONE;
      continue;
    }
    // no cheap frame left: to the swap (the open slab, else a heap block; the OOM hook is not
    // re-entered)
    u32 n = lz_pack(src, lz_buf, UNIT - 64);
    u8 *blob = n ? slab_alloc(n) : 0;
    if (!blob) blob = k64_malloc(n ? n : UNIT);
    if (!blob) {
      vmd_stats.swap_full++;
      goto out;   // the units handled so far stay valid where they went
    }
    __builtin_memcpy(blob, n ? lz_buf : src, n ? n : UNIT);
    vmd_swap[u] = (u32)blob | (n ? 0 : SWAP_RAW);
    vmd_stats.swap_bytes += n ? n : UNIT;
    if (!n) vmd_stats.swap_raw++;
    tlb_drop(va);
    k64_vmd_table[u] = 0;
    vmd_owner[f] = NONE;
    vmd_stats.evicted++;
  }
  // the piece leaves: no line of it may be written back over its next owner's data
  k64_dcache_writeback_invalidate((void *)K64_KSEG0(vmd_piece_phys[L]), (hi - lo) * UNIT);
  k64_free(vmd_piece_mem[L]);
  vmd_piece_mem[L] = 0;
  ret = (hi - lo) * UNIT;
  {
    const u32 n = hi - lo, total = vmd_stats.frames;
    for (u32 f = hi; f < total; f++) {
      vmd_owner[f - n] = vmd_owner[f];
      slab_live[f - n] = slab_live[f];
      slab_bytes[f - n] = slab_bytes[f];
    }
    for (u32 f = total - n; f < total; f++) vmd_owner[f] = NONE;
    if (slab_f != NONE && slab_f >= hi) slab_f -= n;
    for (u32 i = L; i + 1 < vmd_pieces; i++) {
      vmd_piece_phys[i] = vmd_piece_phys[i + 1];
      vmd_piece_end[i] = vmd_piece_end[i + 1] - n;
      vmd_piece_mem[i] = vmd_piece_mem[i + 1];
    }
    vmd_piece_mem[--vmd_pieces] = 0;
    vmd_stats.frames = total - n;
    if (vmd_stats.used >= hi) vmd_stats.used -= n;
    else if (vmd_stats.used > lo) vmd_stats.used = lo;
  }
  if (vmd_hand >= lo) vmd_hand = 0;
  vmd_stats.shrunk++;
out:   // frames emptied here (and victims taken) change the free count
  vmd_nfree = 0;
  for (u32 f = 0; f < vmd_stats.used; f++) vmd_nfree += vmd_owner[f] == NONE;
  vmd_busy = false;
  k64_set_status(sr);
  return ret;
}

static u32 shrink0(void);
void k64_vm_data_reserve(u32 want) {
  if (vmd_busy || !vmd_swap || vmd_nfree >= want || vmd_stats.used < vmd_stats.frames) return;
  u32 sr = k64_status();
  if (sr & 2u) return;
  k64_set_status(sr & ~1u);
  vmd_busy = true;
  vmd_slab_budget = 2;
  u32 f = vmd_evict();
  if (f != NONE && vmd_owner[f] != NONE) {
    vmd_owner[f] = NONE;
    vmd_nfree++;
  }
  vmd_busy = false;
  k64_set_status(sr);
}

u32 k64_vm_data_shrink(void) {
  u32 t = tnow();
  u32 r = shrink0();
  g_dropT += tnow() - t;
  return r;
}
static u32 shrink0(void) {
  // the newest heap piece leaves; static pieces given after it stay
  u32 L = vmd_pieces ? vmd_pieces - 1 : 0;
  while (L && !vmd_piece_mem[L]) L--;
  return vmd_drop_piece(L);
}

u32 k64_vm_data_take_pool(void *pool) {
  u32 L = vmd_pieces ? vmd_pieces - 1 : 0;
  while (L && vmd_piece_phys[L] != K64_PHYS(pool)) L--;
  return vmd_drop_piece(L);
}

void k64_vm_data_set_grow(k64_vm_grow_t grow) { vmd_grow = grow; }

bool k64_vm_data_swap(void) {
  if (!k64_vmd_table) return false;
  if (vmd_swap) return true;
  u32 *sw = k64_calloc(k64_vmd_units, 4);
  u8 *pin = k64_calloc(k64_vmd_units, 1), *hot = k64_calloc(k64_vmd_units, 1);
  if (!sw || !pin || !hot) {
    k64_free(sw);
    k64_free(pin);
    k64_free(hot);
    return false;
  }
  vmd_pin = pin;
  vmd_hot = hot;
  vmd_swap = sw;   // last: the fault path tests vmd_swap
  return true;
}

void k64_vm_data_pin(u32 va, u32 len, bool pin) {
  if (!vmd_pin || !len) return;
  u32 u = (va - k64_vmd_base) / UNIT, end = (va + len - 1 - k64_vmd_base) / UNIT;
  for (; u <= end && u < k64_vmd_units; u++) vmd_pin[u] += pin ? 1 : -1;
}

bool k64_vm_data_map_rom(u32 va, u32 cart) {
  u32 u = (va - k64_vmd_base) / UNIT;
  if (!vmd_swap || va & (UNIT - 1) || u >= k64_vmd_units || cart >= 0x80000000u ||
      cart < 0x10000000u || vmd_pin[u])
    return false;
  u32 sr = k64_status();
  k64_set_status(sr & ~1u);   // the fault path reads and writes these entries
  u32 lo = k64_vmd_table[u], sw = vmd_swap[u];
  if (lo) {   // resident: the frame takes the ROM bytes now and turns clean
    u32 phys = (lo >> 6) << 12;
    tlb_drop(va);
#ifdef K64_VM_ROMTRACE
    vmd_trace_quiet = true;
#endif
    rom_fetch(phys, cart);
#ifdef K64_VM_ROMTRACE
    vmd_trace_quiet = false;
#endif
    vmd_stats.rom_loads--;   // counted as a fetch on touch only
    k64_vmd_table[u] = lo & ~4u;
  } else if (sw > SWAP_ZERO && !SWAP_ROM(sw)) {   // its old bytes in the swap are dead
    if (sw & SWAP_RAW) {
      vmd_stats.swap_bytes -= UNIT;
      vmd_stats.swap_raw--;
    } else   // LZ stream lengths are not kept: walking it gives the length
      vmd_stats.swap_bytes -= lz_len((const u8 *)sw);
    swap_free(sw);
  }
  vmd_swap[u] = cart;
  k64_set_status(sr);
  return true;
}

bool k64_vm_data_map_lz4(u32 va, u32 units, u32 cart, const u32 *tab) {
  u32 u0 = (va - k64_vmd_base) / UNIT;
  if (!vmd_swap || va & (UNIT - 1) || u0 >= k64_vmd_units || units > k64_vmd_units - u0 ||
      units >= PACK_END - PACK_FIRST || cart >= 0x80000000u || cart < PACK_END)
    return false;
  for (u32 i = 0; i < units; i++)
    if (vmd_pin[u0 + i]) return false;
  if (!pack_buf && !(pack_buf = k64_memalign(16, UNIT))) return false;
  k64_vm_data_discard(va, units * UNIT);
  u32 sr = k64_status();
  k64_set_status(sr & ~1u);
  pack_tab = tab;
  pack_cart = cart;
  pack_xtab = 0;
  for (u32 i = 0; i < units; i++) vmd_swap[u0 + i] = PACK_FIRST + i;
  k64_set_status(sr);
  return true;
}

bool k64_vm_data_map_lz4_xor(u32 va, u32 units, u32 cart, const u32 *tab, u32 xcart, const u32 *xtab) {
  if (xcart >= 0x80000000u || xcart < PACK_END) return false;
  if (!pack_xbuf && !(pack_xbuf = k64_memalign(16, UNIT))) return false;
  if (!k64_vm_data_map_lz4(va, units, cart, tab)) return false;
  pack_xcart = xcart;   // no unit of the range is resident yet, none has been unpacked
  pack_xtab = xtab;
  return true;
}

u32 k64_vm_data_discard(u32 va, u32 len) {
  if (!vmd_swap || len < UNIT || va < k64_vmd_base) return 0;
  u32 u = (va - k64_vmd_base + UNIT - 1) / UNIT, end = (va + len - k64_vmd_base) / UNIT;
  if (end > k64_vmd_units) end = k64_vmd_units;
  u32 n = 0;
  u32 sr = k64_status();
  k64_set_status(sr & ~1u);   // the fault path reads and writes these entries
  for (; u < end; u++) {
    if (vmd_pin[u]) continue;
    u32 lo = k64_vmd_table[u], sw = vmd_swap[u];
    if (lo) {   // resident: its frame goes back to the pool (lines tagged by the frame's
                // physical address stay valid; the next owner overwrites them)
      tlb_drop(k64_vmd_base + u * UNIT);
      k64_vmd_table[u] = 0;
      for (u32 f = 0; f < vmd_stats.used; f++)
        if (vmd_owner[f] == u) {
          vmd_owner[f] = NONE;
          vmd_nfree++;
          break;
        }
    } else if (sw > SWAP_ZERO && !SWAP_ROM(sw)) {
      if (sw & SWAP_RAW) {
        vmd_stats.swap_bytes -= UNIT;
        vmd_stats.swap_raw--;
      } else
        vmd_stats.swap_bytes -= lz_len((const u8 *)sw);
      swap_free(sw);
    } else if (sw == SWAP_ZERO)
      continue;
    vmd_swap[u] = SWAP_ZERO;
    n++;
  }
  k64_set_status(sr);
  return n;
}

bool k64_vm_data_untouched(u32 va) {
  u32 u = (va - k64_vmd_base) / UNIT;
  return u < k64_vmd_units && !k64_vmd_table[u] && !(vmd_swap && vmd_swap[u]);
}

k64_vmd_state_t k64_vm_data_state(u32 va, u32 *bytes) {
  u32 u = (va - k64_vmd_base) / UNIT;
  u32 sw = vmd_swap && u < k64_vmd_units ? vmd_swap[u] : 0;
  if (bytes) *bytes = 0;
  if (u >= k64_vmd_units) return K64_VMD_UNTOUCHED;
  if (k64_vmd_table[u]) return SWAP_ROM(sw) ? K64_VMD_CLEAN : K64_VMD_DIRTY;
  if (!sw) return K64_VMD_UNTOUCHED;
  if (sw == SWAP_ZERO) return K64_VMD_SWAP_ZERO;
  if (SWAP_ROM(sw)) return K64_VMD_ROM;
  if (bytes) *bytes = sw & SWAP_RAW ? UNIT : (slab_frame_of(sw) != NONE ? lz_len((const u8 *)sw) : k64_heap_usable_size((void *)(sw & ~SWAP_RAW)));
  return K64_VMD_SWAP;
}

u32 k64_vm_data_phys(u32 va) {
  u32 unit = (va - k64_vmd_base) / UNIT;
  K64_ASSERT(k64_vmd_table && unit < k64_vmd_units);
  if (!k64_vmd_table[unit]) (void)*(volatile u8 *)va;   // fault it in
  return ((k64_vmd_table[unit] >> 6) << 12) + (va & (UNIT - 1));
}

void k64_vm_data_stats(k64_vm_data_stats_t *st) { *st = vmd_stats; }

// Fast path with k0/k1 only: unit resident -> write a random TLB entry and return. Otherwise
// the caller-saved registers go to k64_vm_frame and k64_vm_fault runs on its own stack.
__asm__(
  "  .section .text.exc, \"ax\", @progbits\n"
  "  .set push\n  .set noreorder\n  .set noat\n  .set mips3\n"
  "  .global k64_vm_refill\n"
  "k64_vm_refill:\n"
  "  lui   $k1, %hi(k64_vm_code4k)\n"      // general vector with 4 KiB units (invalid half)
  "  lw    $k1, %lo(k64_vm_code4k)($k1)\n"
  "  bnez  $k1, k64_vm_refill4\n"
  "  nop\n"
  "  lui   $k1, %hi(k64_vm_table)\n"
  "  lw    $k1, %lo(k64_vm_table)($k1)\n"
  "  beqz  $k1, 3f\n"                     // code pager not initialised
  "  mfc0  $k0, $8\n"
  "  lui   $k1, %hi(k64_vm_base)\n"
  "  lw    $k1, %lo(k64_vm_base)($k1)\n"
  "  subu  $k0, $k0, $k1\n"
  "  srl   $k0, $k0, 13\n"
  "  lui   $k1, %hi(k64_vm_units)\n"
  "  lw    $k1, %lo(k64_vm_units)($k1)\n"
  "  sltu  $k1, $k0, $k1\n"
  "  beqz  $k1, 3f\n"                     // not the paged code: try the data region
  "  sll   $k0, $k0, 2\n"
  "  lui   $k1, %hi(k64_vm_table)\n"
  "  lw    $k1, %lo(k64_vm_table)($k1)\n"
  "  addu  $k1, $k1, $k0\n"
  "  lw    $k0, 0($k1)\n"
  "  beqz  $k0, 2f\n"
  "  nop\n"
  "  sb    $k0, 0($k1)\n"                 // referenced: low byte (V|G set) into the top byte
  "  sll   $k0, $k0, 8\n"
  "  srl   $k0, $k0, 8\n"
  "1:\n"
  "  mtc0  $k0, $2\n"
  "  addiu $k0, $k0, 0x40\n"
  "  mtc0  $k0, $3\n"
  "  mfc0  $k0, $8\n"
  "  srl   $k0, $k0, 13\n"
  "  sll   $k0, $k0, 13\n"
  "  mtc0  $k0, $10\n"
  "  mtc0  $zero, $5\n"
  "  nop\n  nop\n"
  "  tlbwr\n"
  "  nop\n  nop\n"
  "  eret\n"
  "3:\n"                                  // data region
  "  lui   $k1, %hi(k64_vmd_table)\n"
  "  lw    $k1, %lo(k64_vmd_table)($k1)\n"
  "  beqz  $k1, k64_exc_fault\n"
  "  mfc0  $k0, $8\n"
  "  lui   $k1, %hi(k64_vmd_base)\n"
  "  lw    $k1, %lo(k64_vmd_base)($k1)\n"
  "  subu  $k0, $k0, $k1\n"
  "  srl   $k0, $k0, 13\n"
  "  lui   $k1, %hi(k64_vmd_units)\n"
  "  lw    $k1, %lo(k64_vmd_units)($k1)\n"
  "  sltu  $k1, $k0, $k1\n"
  "  beqz  $k1, k64_exc_fault\n"          // in neither range: a real fault
  "  sll   $k0, $k0, 2\n"
  "  lui   $k1, %hi(k64_vmd_table)\n"
  "  lw    $k1, %lo(k64_vmd_table)($k1)\n"
  "  addu  $k1, $k1, $k0\n"
  "  lw    $k0, 0($k1)\n"
  "  beqz  $k0, 2f\n"                     // not resident
  "  andi  $k1, $k0, 4\n"
  "  bnez  $k1, 1b\n"                     // writable: refill
  "  mfc0  $k1, $13\n"
  "  andi  $k1, $k1, 0x7C\n"
  "  xori  $k1, $k1, 2 << 2\n"
  "  beqz  $k1, 1b\n"                     // clean ROM unit, load miss: refill read-only
  "  nop\n"                               // store miss on a clean unit: C marks it dirty
  "  .global k64_vm_mod\n"
  "k64_vm_mod:\n"                         // ExcCode 1: store to a clean (read-only) unit
  "2:\n"
  "  lui   $k0, %hi(k64_vm_frame)\n"
  "  addiu $k0, $k0, %lo(k64_vm_frame)\n"
  "  sd $1, 0($k0)\n  sd $2, 8($k0)\n  sd $3, 16($k0)\n  sd $4, 24($k0)\n"
  "  sd $5, 32($k0)\n  sd $6, 40($k0)\n  sd $7, 48($k0)\n  sd $8, 56($k0)\n"
  "  sd $9, 64($k0)\n  sd $10, 72($k0)\n  sd $11, 80($k0)\n  sd $12, 88($k0)\n"
  "  sd $13, 96($k0)\n  sd $14, 104($k0)\n  sd $15, 112($k0)\n  sd $24, 120($k0)\n"
  "  sd $25, 128($k0)\n  sd $31, 136($k0)\n  sd $29, 144($k0)\n"
  "  mfhi $1\n  sd $1, 152($k0)\n  mflo $1\n  sd $1, 160($k0)\n"
  "  lui   $sp, %hi(k64_vm_stack + 8192)\n"
  "  addiu $sp, $sp, %lo(k64_vm_stack + 8192)\n"
  "  jal   k64_vm_fault\n"
  "  mfc0  $a0, $8\n"
  "  move  $k1, $v0\n"
  "  lui   $k0, %hi(k64_vm_frame)\n"
  "  addiu $k0, $k0, %lo(k64_vm_frame)\n"
  "  ld $1, 152($k0)\n  mthi $1\n  ld $1, 160($k0)\n  mtlo $1\n"
  "  ld $1, 0($k0)\n  ld $2, 8($k0)\n  ld $3, 16($k0)\n  ld $4, 24($k0)\n"
  "  ld $5, 32($k0)\n  ld $6, 40($k0)\n  ld $7, 48($k0)\n  ld $8, 56($k0)\n"
  "  ld $9, 64($k0)\n  ld $10, 72($k0)\n  ld $11, 80($k0)\n  ld $12, 88($k0)\n"
  "  ld $13, 96($k0)\n  ld $14, 104($k0)\n  ld $15, 112($k0)\n  ld $24, 120($k0)\n"
  "  ld $25, 128($k0)\n  ld $31, 136($k0)\n  ld $29, 144($k0)\n"
  "  beqz  $k1, k64_exc_fault\n"
  "  move  $k0, $k1\n"
  "  addiu $k1, $k1, -1\n"
  "  beqz  $k1, 5f\n"                     // 1: a 4 KiB code unit, write the pair from the table
  "  nop\n"
  "  b     1b\n"
  "  nop\n"
  // ---- 4 KiB code units: per-page table, a pair of pages per TLB entry
  "  .global k64_vm_refill4\n"
  "k64_vm_refill4:\n"
  "  lui   $k1, %hi(k64_vm_table)\n"
  "  lw    $k1, %lo(k64_vm_table)($k1)\n"
  "  beqz  $k1, 3b\n"
  "  mfc0  $k0, $8\n"
  "  lui   $k1, %hi(k64_vm_base)\n"
  "  lw    $k1, %lo(k64_vm_base)($k1)\n"
  "  subu  $k0, $k0, $k1\n"
  "  srl   $k0, $k0, 12\n"
  "  lui   $k1, %hi(k64_vm_units)\n"
  "  lw    $k1, %lo(k64_vm_units)($k1)\n"
  "  sltu  $k1, $k0, $k1\n"
  "  beqz  $k1, 3b\n"                     // not the paged code: the data region
  "  sll   $k0, $k0, 2\n"
  "  lui   $k1, %hi(k64_vm_table)\n"
  "  lw    $k1, %lo(k64_vm_table)($k1)\n"
  "  addu  $k1, $k1, $k0\n"
  "  lw    $k0, 0($k1)\n"
  "  beqz  $k0, 2b\n"                     // page not resident
  "  nop\n"
  "  sb    $k0, 0($k1)\n"                 // referenced
  "  b     6f\n"
  "  nop\n"
  "5:\n"                                  // back from the slow path
  "  mfc0  $k0, $8\n"
  "  lui   $k1, %hi(k64_vm_base)\n"
  "  lw    $k1, %lo(k64_vm_base)($k1)\n"
  "  subu  $k0, $k0, $k1\n"
  "  srl   $k0, $k0, 12\n"
  "  sll   $k0, $k0, 2\n"
  "  lui   $k1, %hi(k64_vm_table)\n"
  "  lw    $k1, %lo(k64_vm_table)($k1)\n"
  "  addu  $k1, $k1, $k0\n"
  "6:\n"
  "  srl   $k1, $k1, 3\n"                 // the even page's entry (table 8-byte aligned)
  "  sll   $k1, $k1, 3\n"
  "  lw    $k0, 0($k1)\n"
  "  sll   $k0, $k0, 8\n"
  "  bnez  $k0, 7f\n"
  "  srl   $k0, $k0, 8\n"
  "  li    $k0, 1\n"                      // invalid half, G set (global needs it in both)
  "7:\n"
  "  mtc0  $k0, $2\n"
  "  lw    $k0, 4($k1)\n"
  "  sll   $k0, $k0, 8\n"
  "  bnez  $k0, 8f\n"
  "  srl   $k0, $k0, 8\n"
  "  li    $k0, 1\n"
  "8:\n"
  "  mtc0  $k0, $3\n"
  "  mfc0  $k0, $8\n"
  "  srl   $k0, $k0, 13\n"
  "  sll   $k0, $k0, 13\n"
  "  mtc0  $k0, $10\n"
  "  mtc0  $zero, $5\n"
  "  nop\n  nop\n"
  "  tlbwr\n"
  "  nop\n  nop\n"
  "  eret\n"
  "  .set pop\n"
  "  .previous\n");

void k64_vm_preload(const u16 *code, u32 ncode, const u16 *data, u32 ndata) {
  // the whole set is marked before the first touch, so loading it does not push parts of it out
  preload_release();
  if (keep)
    for (u32 i = 0, got = 0; i < ncode && got + 24 < nframes; i++)   // some frames stay replaceable
      if (code[i] < k64_vm_units) keep[code[i]] = 1, got++;
  if (vmd_hot)
    for (u32 i = 0; i < ndata; i++)
      if (data[i] < k64_vmd_units) vmd_hot[data[i]] = 1;
  for (u32 i = 0; i < ncode; i++)
    if (k64_vm_table && code[i] < k64_vm_units) (void)*(volatile u8 *)(k64_vm_base + code[i] * 4096u);
  for (u32 i = 0; i < ndata; i++)
    if (k64_vmd_table && data[i] < k64_vmd_units) (void)*(volatile u8 *)(k64_vmd_base + data[i] * UNIT);
  if (vmd_hot)   // loading the set may have taken marks as the hand passed
    for (u32 i = 0; i < ndata; i++)
      if (data[i] < k64_vmd_units) vmd_hot[data[i]] = 1;
  g_preloaded = vmd_hot != 0;
}
