// kestrel64-sdk — runtime init + crash screen.
#include <k64/debug.h>
#include <k64/cpu.h>
#include <k64/mem.h>
#include <k64/vi.h>

extern const u8 k64_vector_stub[], k64_vector_stub_end[];

k64_exc_frame_t k64_exc_frame K64_ALIGN(16);
// The DP interrupt acknowledged by the thread ISR (K64_EVENT_DP): the rdp layer, which polls MI_INTR_DP, also
// takes it as a finished SYNC_FULL. Cleared with every acknowledge there.
volatile u8 k64_dp_irq;
u64 k64_crash_stack[512] K64_ALIGN(16);   // crt0 switches to its top on exceptions

// The RCP is not reset when a flashcart menu (or the reset button) starts the ROM: the RSP / RDP of the previous program
// can still run (DMA into RDRAM over the freshly loaded image, an RDP in XBUS mode or frozen) and its interrupts can be
// pending. Stop and acknowledge everything before anything else runs (crt0 already halted the RSP before its load).
static void rcp_quiesce(void) {
  SP_STATUS = SP_WR_SET_HALT | SP_WR_CLR_BROKE | SP_WR_CLR_INTR | SP_WR_CLR_SSTEP | SP_WR_CLR_INTR_BREAK;
  while (SP_STATUS & (SP_ST_DMA_BUSY | SP_ST_DMA_FULL)) {}
  // a list the old program left half way: let it drain (bounded: an RDP waiting on a missing SYNC stays busy)
  DPC_STATUS = DPC_WR_CLR_XBUS | DPC_WR_CLR_FREEZE | DPC_WR_CLR_FLUSH;
  for (u32 n = 0; n < 1000000 && (DPC_STATUS & (DPC_ST_CMD_BUSY | DPC_ST_PIPE_BUSY | DPC_ST_DMA_BUSY)); n++) {}
  // Still busy: the RDP sits in the middle of a command whose remaining words were never sent (the old list was cut
  // by the reset). Feed it a list of NOPs (zero words, at least as long as the longest command: a shaded, textured,
  // z-buffered triangle is 22 words) and a SYNC_FULL: they complete the cut command (a degenerate primitive) and leave
  // the RDP idle at a command boundary for the first real list.
  if (DPC_STATUS & (DPC_ST_CMD_BUSY | DPC_ST_PIPE_BUSY | DPC_ST_DMA_BUSY)) {
    static u64 flush[32] K64_ALIGN(8);
    u64 *f = (u64*)K64_KSEG1(flush);
    for (u32 i = 0; i < 31; i++) f[i] = 0;
    f[31] = (u64)0x29 << 56;   // SYNC_FULL
    DPC_START = K64_PHYS(flush);
    DPC_END = K64_PHYS(flush) + sizeof flush;
    for (u32 n = 0; n < 1000000 && (DPC_STATUS & (DPC_ST_CMD_BUSY | DPC_ST_PIPE_BUSY | DPC_ST_DMA_BUSY)); n++) {}
  }
  while (PI_STATUS & 3) {}   // a PI DMA still in flight
  MI_MODE = MI_MODE_CLR_DP;
  SI_STATUS = 0;             // writes acknowledge the SI / AI / VI / PI interrupts
  AI_STATUS = 0;
  VI_V_CURRENT = 0;
  PI_STATUS = 2;
}

void k64_runtime_init(void) {
  rcp_quiesce();
  // Install the exception vectors (TLB refill 0x000, XTLB 0x080, cache error 0x100,
  // general 0x180). Write through KSEG0, then make I$ coherent with what we wrote.
  static const u32 vec[] = { 0x80000000, 0x80000080, 0x80000100, 0x80000180 };
  u32 n = (u32)(k64_vector_stub_end - k64_vector_stub);
  for (u32 i = 0; i < K64_ARRAY_LEN(vec); i++) {
    u32 *dst = (u32*)vec[i]; const u32 *src = (const u32*)k64_vector_stub;
    for (u32 w = 0; w < n / 4; w++) dst[w] = src[w];
    // The stub was written through the D$: write it back so the I$ refill reads it from RDRAM.
    k64_dcache_writeback((void*)vec[i], n);
    k64_icache_invalidate((void*)vec[i], n);
  }
  // Mask every RCP interrupt line; the core runtime polls.
  MI_MASK = MI_MASK_CLR(0) | MI_MASK_CLR(1) | MI_MASK_CLR(2) | MI_MASK_CLR(3) | MI_MASK_CLR(4) | MI_MASK_CLR(5);
  // Tell the PIF boot is over (bit 3 of the PIF RAM control byte). Without it the PIF
  // halts the CPU ~5 s after power-on; libultra does the same in osInitialize.
  while (SI_STATUS & (SI_ST_DMA_BUSY | SI_ST_IO_BUSY)) {}
  // PIF RAM is reached through SI: wait for it to be idle around each access.
  u32 ctl = K64_REG(K64_KSEG1(PIF_RAM_PHYS + 0x3C));
  while (SI_STATUS & (SI_ST_DMA_BUSY | SI_ST_IO_BUSY)) {}
  K64_REG(K64_KSEG1(PIF_RAM_PHYS + 0x3C)) = ctl | 0x08;
  while (SI_STATUS & (SI_ST_DMA_BUSY | SI_ST_IO_BUSY)) {}
  k64_mem_init();
}
