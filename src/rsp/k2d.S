// kestrel64-sdk — k2d: standalone 2D sprite microcode (RSP). docs/K2D.md, C side src/gfx/k2d.c.
//
// Draws a sprite batch (k64_kgfx_sprites_t, include/k64/kgfx.h: 80-byte header, 16-byte records)
// as RDP TEXRECTs written straight into the RDP ring, the same commands as kgfx's SPRITES
// overlay and the CPU's k64_2d_sprites (bit-identical for coordinates in -16384..16383 and
// sources under 256 texels). Flag ROT is not handled (the C side refuses it).
//
// Eight sprites per pass, one per vector lane: the records are transposed (lqv + stv + ltv) so
// that register v16 + j holds field j of the eight sprites, the whole TEXRECT is computed as
// eight vectors (one per half-word of the command), transposed back into eight 16-byte rows
// (v16..v23) and stored out with sdv by unrolled code that drops the empty sprites and inserts
// PRIM_COLOR on a colour change. The pass's vector part is scheduled with tools/rsp_sched.mjs
// (region k2dv). Records come in 32-sprite chunks, double buffered: the next chunk's DMA runs while
// this one is worked.
//
// Per sprite (lanes), the rule of k64_2d_sprites (src/gfx/sprite.c):
//   W = vmulf(w7, scale), H likewise; right = min(x + W, cx1), left = max(x, cx0), same in y;
//   kept if left < right and top < bottom; dx = left - x;
//   a = 2 dx + 1; q = ((a * step + 32 + m) >> 6) mod 2^16 (m = -1 flipped, else 0), computed as
//   the accumulator's middle half of (a * step + 32 + m) * 1024; s = 32 * s0 + (q ^ m) - m;
//   dsdx = ((step ^ m) - m) * (4 with COPY, else 1); t, dtdy likewise with flip Y.
//   TEXRECT = 0x24 | right' << 14 | bottom' << 2, tile << 24 | left << 14 | top << 2,
//             s << 16 | t, dsdx << 16 | dtdy        (right', bottom' one less with COPY)
// Arithmetic that the scalar code does modulo 2^32 / 2^16 uses vaddc / vsubc (no saturation).

    .equ CHUNK,      32                 // records per DMA
    .equ HDR,        0x080              // batch header (80 bytes); palette at HDR + 16
    .equ TSCR,       0x0D0              // transpose scratch: 8 rows of 16 bytes
    // 0x150..0x1CF free (was a pass's TEXRECT rows; now copied out from the registers)
    .equ FLAGS,      0x1D0              // per lane: colour index, -1 = dropped
    .equ IN0,        0x200              // record chunks (CHUNK x 16 bytes each)
    .equ IN1,        0x400
    .equ OUTBUF,     0x600              // RDP command staging, two halves
    .equ OUTBUF_HALF, 0x500
    .equ GMAX,       8 * 24             // a pass's largest output (TEXRECT + PRIM_COLOR each)
    .equ RING_BLOCK_BYTES, 2048 * 8     // src/gfx/rdp.c: RDP_BLOCK_WORDS * 8
    .assert OUTBUF + 2 * OUTBUF_HALF <= 0x1000, "OUTBUF must fit DMEM"

    .data
    .org 0x000                          // parameters, written by the CPU
    .global RING
RING:   .word 0, 0, 0, 0                // k64_rdp_ring_t: block[4], idx, cur, end, started
    .equ RING_IDX,     RING + 16
    .equ RING_CUR,     RING + 20
    .equ RING_END,     RING + 24
    .equ RING_STARTED, RING + 28
        .word 0, 0, 0, 0
    .global RING_SYNCF
RING_SYNCF: .word 0                     // DPC_STATUS bits to wait out before DPC_START / END
RING_PUB:   .word 0                     // ring position up to which DPC_END has been written
    .global BATCH
BATCH:  .word 0                         // RDRAM address of the batch (header)
    .global COUNT
COUNT:  .word 0                         // sprites in it
    .global SLAST
SLAST:  .word 0                         // -1 with COLOR (the first sprite sends its colour), else 0
OUTLIMIT: .word 0                       // OUTBUF half being filled: start + OUTBUF_HALF - GMAX
    .org 0x040
kc0:    .half 1, 4, 32, 64, 1024, 16384, 0x3FF, 0x2400
kc1:    .half 0x8000, 0xFFFF, 0, 2, 0, 0, 0, 0
    .global KB
KB:                                     // cx0 cy0 cx1 cy1 copy(0/1) dsdx mul(1/4) cmask(15/0) tile << 8
    .half 0, 0, 0, 0, 0, 0, 0, 0
KSTEP:                                  // TILE fast path: TEXRECT step word per XLU bit (stride 8)
    .word 0x10000400                    //   copy: 4 texels per step
KTXI:   .word 0x3D48001F                // TEX_IMAGE CI8, width 32 (high word)
    .word 0x04000400                    //   1-cycle
KLT:    .word 0x0707F200                // LOAD_BLOCK 7 low word: dxt 512, + ((t1 - t0) / 4) << 19 - 4096 gives sh 32 (t1 - t0) - 1
    .assert KSTEP + 16 <= HDR, "KSTEP overlaps the batch header"

// Blit lists (BSTART, k64_k2d_blits): parameters, one DMA from the CPU (k64_k2d_blitjob_t).
    .org 0x150
    .global BPARAM
BPARAM:
BSRC:   .word 0                         // RDRAM records (32 bytes each)
BCOUNT: .word 0                         // records
BDST:   .word 0                         // RDRAM output: next free byte
BDEND:  .word 0                         // RDRAM output end (exclusive)
BVIEW:  .half 0, 0, 0, 0                // view x0 y0 x1 y1 (surface)
BORG:   .half 0, 0, 0, 0                // surface origin in the framebuffer x, y
    .global BSTATE
BSTATE: .word 0, 0, 0, 0                // emitter state: mode, TLUT, line pitch, tile size
BMODES: .word 0, 0, 0, 0, 0, 0, 0, 0    // per mode 1..4: SET_OTHER_MODES, SET_COMBINE (0: none)
        .word 0, 0, 0, 0, 0, 0, 0, 0
    .global BOUT
BOUT:   .word 0                         // result: RDRAM output end
BOVER:  .word 0                         // result: 1 = output did not fit (stops at the last fit)
    .assert BOVER + 4 <= 0x1D0, "blit parameters overlap FLAGS"
// blit scratch (the sprite path's TSCR, free while a blit task runs)
    .equ BXL,   0x0D0                   // TEX: FX2(X << 2) << 12
    .equ BXR,   0x0D4                   // TEX: 0x24 << 24 | FX2((X + w - e) << 2) << 12
    .equ BE,    0x0D8                   // TEX: 1 copy (inclusive ends), 0 1-cycle
    .equ BCS,   0x0DC                   // TEX: (cs << 5) << 16
    .equ BSTEP, 0x0E0                   // TEX / TILE: TEXRECT second word, low half
    .equ BFX0,  0x0E4                   // TILE fast path (set by BSTART): view x0
    .equ BFY0,  0x0E8                   //   view y0
    .equ BFXW,  0x0EC                   //   dx - x0 < BFXW (unsigned): the tile is inside in x
    .equ BRS,   0x0F0                   // TILE: kept rects, y0 y1 x0 x1 halves (8 x 8 bytes)
    .equ BFYW,  0x130                   //   dy - y0 < BFYW: inside in y (0: no fast path)
    .equ BKLO,  0x134                   //   (ox << 14) + (oy << 2): TEXRECT low word base
    .equ BKH,   0x138                   //   per XLU bit: high word base (stride 8; steps in KSTEP)
    .assert BKH + 16 <= 0x150, "TILE fast path constants overlap BPARAM"
    .equ BROOM, 256                     // a record's largest output (a TILE: 30 words)
    .equ BCHUNK, 16                     // records per DMA (16 x 32 bytes = IN0 / IN1)

// ---- registers -------------------------------------------------------------------------------
    .def vzero  $v0
    .def vk0    $v1
    .def vk1    $v2
    .def vkb    $v3
    .def vones  $v7
    .def vx     $v16                    // fields after the transpose (lane = sprite)
    .def vy     $v17
    .def vsc    $v18
    .def vst    $v19
    .def vs     $v20
    .def vt     $v21
    .def vw7    $v22
    .def vh7    $v23
    .def vo0    $v24                    // TEXRECT half-words 0..7 (lane = sprite)
    .def vo1    $v25
    .def vo2    $v26
    .def vo3    $v27
    .def vo4    $v28
    .def vo5    $v29
    .def vo6    $v30
    .def vo7    $v31

    .def outptr $s0                     // OUTBUF write pointer
    .def sleft  $s1                     // records not yet requested
    .def cnt    $s2                     // records in the current chunk
    .def ncnt   $s3                     // records in the next chunk
    .def cbuf   $s4                     // current chunk buffer
    .def slast  $s5                     // last PRIM_COLOR index sent
    .def ssrc   $s6                     // next records in RDRAM
    .def solim  $s7                     // OUTLIMIT
    .def gptr   $k0                     // pass: first record
    .def gleft  $k1                     // records left in the chunk from gptr

// Copy-out of one lane: \row = its TEXRECT, \cur = its flag (colour index, < 0 dropped); the
// next lane's flag is loaded into \nxt in the delay slot, PRIM_COLOR goes out through out_prim
// on a colour change.
.macro OUTSPR lane, row, cur, nxt, lrect, lskip
    bltz    \cur, \lskip
    lh      \nxt, FLAGS + 2 * \lane + 2($zero)  // lane 7 reads FLAGS + 16: unused DMEM
    beq     \cur, slast, \lrect
    sll     $t8, \cur, 2
    jal     out_prim
    lui     $t7, 0x3A00                 // PRIM_COLOR
\lrect:
    sdv     \row[0], 0(outptr)
    sdv     \row[8], 8(outptr)
    addiu   outptr, outptr, 16
\lskip:
.endm

    .text
    .global START
START:
    vxor    vzero, vzero, vzero
    lqv     vk0[0], kc0($zero)
    lqv     vk1[0], kc1($zero)
    lqv     vkb[0], KB($zero)
    vor     vones, vzero, vk0[0]        // vor: VCO from the last task must not leak in
    li      outptr, OUTBUF
    li      $t0, OUTBUF + OUTBUF_HALF - GMAX
    sw      $t0, OUTLIMIT($zero)
    move    solim, $t0
    lw      $t0, RING_CUR($zero)
    sw      $t0, RING_PUB($zero)
    lw      slast, SLAST($zero)
    lw      sleft, COUNT($zero)
    lw      $t1, BATCH($zero)
    li      $t2, HDR                    // header + palette
    addiu   ssrc, $t1, 80
    li      $t3, 79
    jal     dma_issue
    li      cbuf, IN0
    beqz    sleft, done
    nop
    jal     next_dma                    // first chunk into IN0
    move    $t2, cbuf
    move    cnt, ncnt
chunk:
    jal     dma_wait
    nop
    xori    $t2, cbuf, IN0 ^ IN1        // prefetch the next chunk into the other buffer
    jal     next_dma
    nop
    move    gptr, cbuf
    move    gleft, cnt

// ---- one pass: up to 8 sprites at gptr ---------------------------------------------------------
pass:
    sltu    $t0, solim, outptr          // room for GMAX bytes in this half?
    beqz    $t0, pass_ld
    nop
    jal     flush_out
    nop
    lw      solim, OUTLIMIT($zero)
pass_ld:
    lqv     $v10[0], 0x20(gptr)
    lqv     $v11[0], 0x30(gptr)
    lqv     $v15[0], 0x70(gptr)
    lqv     $v13[0], 0x50(gptr)
    lqv     $v14[0], 0x60(gptr)
    lqv     $v8[0],  0x00(gptr)         // records as rows: v8 + r = sprite r
    lqv     $v12[0], 0x40(gptr)
    lqv     $v9[0],  0x10(gptr)
    stv     $v8[0],  TSCR + 0x00($zero)  // row k, half m = sprite m + k, field m
    stv     $v8[2],  TSCR + 0x10($zero)
    stv     $v8[4],  TSCR + 0x20($zero)
    stv     $v8[6],  TSCR + 0x30($zero)
    stv     $v8[8],  TSCR + 0x40($zero)
    stv     $v8[10], TSCR + 0x50($zero)
    stv     $v8[12], TSCR + 0x60($zero)
    stv     $v8[14], TSCR + 0x70($zero)
    ltv     $v16[4],  TSCR + 0x60($zero)
    ltv     $v16[8],  TSCR + 0x40($zero)
    ltv     $v16[10], TSCR + 0x30($zero)
    ltv     $v16[12], TSCR + 0x20($zero)
    ltv     $v16[2],  TSCR + 0x70($zero)
    ltv     $v16[14], TSCR + 0x10($zero)
    ltv     $v16[0],  TSCR + 0x00($zero) // v16 + j, lane i = sprite i, field j

// Phase A: saturating adds and compares (VCO clear), multiplies.
    vadd    $v4, vzero, vzero           // clears VCO (left by the last pass's vaddc / vsubc)
    ltv     $v16[6],  TSCR + 0x50($zero)
    vmulf   $v8, vw7, vsc               // W
    vmulf   $v9, vh7, vsc               // H
    vadd    $v10, vx, $v8               // x + W
    vadd    $v11, vy, $v9               // y + H
    vge     $v12, vx, vkb[0]            // left = max(x, cx0)
    vge     $v13, vy, vkb[1]            // top
    vlt     $v10, $v10, vkb[2]          // right = min(x + W, cx1)
    vlt     $v11, $v11, vkb[3]          // bottom
    vsub    $v14, $v12, vx              // dx
    vsub    $v15, $v13, vy              // dy
    vsub    $v4, $v10, $v12             // width, height left
    vsub    $v5, $v11, $v13
    vlt     $v4, $v4, $v5
    vmudl   $v5, vs, vk0[3]             // s >> 10
    vlt     $v4, vzero, $v4             // VCC: kept
    vand    $v5, $v5, vkb[6]            // colour index
    vmrg    $v6, $v5, vk1[1]            // or -1: dropped
    vadd    $v14, $v14, $v14
    vand    $v5, vs, vk0[6]
    vadd    $v14, $v14, vk0[0]          // ax = 2 dx + 1
    sqv     $v6[0], FLAGS($zero)
    vadd    $v15, $v15, $v15
    vand    $v6, vt, vk0[6]
    vmudn   $v5, $v5, vk0[2]            // 32 * s0
    vadd    $v15, $v15, vk0[0]          // ay
    vsub    $v8, $v10, vkb[4]           // right', bottom' (COPY: inclusive)
    vsub    $v9, $v11, vkb[4]
    vmudm   $v10, vs, vk1[3]            // flip X mask: (2 s) >> 16 = -1 / 0
    vmudm   $v11, vt, vk1[3]            // flip Y mask
    vmudn   $v4, $v8, vk0[5]            // acc = right' << 14 + bottom' << 2
    vmadn   vo1, $v9, vk0[1]            //   low half: word 0 bits 15..0
    vsar    vo0, vo0, vo0[1]            //   middle: right' >> 2
    vmudn   $v4, $v12, vk0[5]           // the same for left, top
    vmadn   vo3, $v13, vk0[1]

// Copy out the kept sprites straight from the rows (OUTSPR, unrolled). In the last pass of a
// chunk (gleft under 8) the lanes past gleft are marked dropped first.
    sltiu   $t1, gleft, 8
    vsar    vo2, vo2, vo2[1]
    vmudl   $v12, vst, vk0[4]           // step >> 6
    vmudn   $v13, vst, vk0[4]           // (step << 10) & 0xFFFF (accl, not saturated)
    vadd    vo0, vo0, vk0[7]            //   | 0x24 << 8
    vmudn   $v6, $v6, vk0[2]            // 32 * t0
    vmudh   $v4, $v14, $v12             // acc = (a * step + 32 + m) << 10
    vmadn   $v4, $v13, $v14
    vmadm   $v4, vones, vk1[0]
    vmadm   $v4, $v10, vk0[4]
    vsar    $v14, $v14, $v14[1]         // qx = bits 21..6
    vmudh   $v4, $v15, $v12
    vmadn   $v4, $v13, $v15
    vmadm   $v4, vones, vk1[0]
    vmadm   $v4, $v11, vk0[4]
    vsar    $v15, $v15, $v15[1]         // qy
// Phase C: modulo 2^16 (VCO set from here on).
    vxor    $v14, $v14, $v10
    vxor    $v4, vst, $v10
    vadd    vo2, vo2, vkb[7]            //   | tile << 8
    vxor    $v15, $v15, $v11
    vsubc   $v14, $v14, $v10            // (qx ^ m) - m
    vsubc   $v4, $v4, $v10
    vsubc   $v15, $v15, $v11
    vaddc   vo4, $v5, $v14              // s
    vxor    $v5, vst, $v11
    vmudn   vo6, $v4, vkb[5]            // dsdx (x 4 with COPY)
    vaddc   vo5, $v6, $v15              // t
    vsubc   vo7, $v5, $v11              // dtdy

// Back to rows: v16 + j = sprite j's TEXRECT.
    stv     vo0[0],  TSCR + 0x00($zero)
    stv     vo0[2],  TSCR + 0x10($zero)
    stv     vo0[4],  TSCR + 0x20($zero)
    stv     vo0[6],  TSCR + 0x30($zero)
    stv     vo0[8],  TSCR + 0x40($zero)
    stv     vo0[10], TSCR + 0x50($zero)
    stv     vo0[12], TSCR + 0x60($zero)
    stv     vo0[14], TSCR + 0x70($zero)
    ltv     $v16[6],  TSCR + 0x50($zero)
    lh      $t0, FLAGS($zero)
    ltv     $v16[10], TSCR + 0x30($zero)
    ltv     $v16[8],  TSCR + 0x40($zero)
    ltv     $v16[2],  TSCR + 0x70($zero)
    ltv     $v16[12], TSCR + 0x20($zero)
    ltv     $v16[4],  TSCR + 0x60($zero)
    ltv     $v16[14], TSCR + 0x10($zero)
    ltv     $v16[0],  TSCR + 0x00($zero)
    bnez    $t1, out_tail
    nop
out_go:
    OUTSPR  0, $v16, $t0, $t1, os_r0, os_s0
    OUTSPR  1, $v17, $t1, $t0, os_r1, os_s1
    OUTSPR  2, $v18, $t0, $t1, os_r2, os_s2
    OUTSPR  3, $v19, $t1, $t0, os_r3, os_s3
    OUTSPR  4, $v20, $t0, $t1, os_r4, os_s4
    OUTSPR  5, $v21, $t1, $t0, os_r5, os_s5
    OUTSPR  6, $v22, $t0, $t1, os_r6, os_s6
    OUTSPR  7, $v23, $t1, $t0, os_r7, os_s7

    addiu   gleft, gleft, -8
    bgtz    gleft, pass
    addiu   gptr, gptr, 0x80
    xori    cbuf, cbuf, IN0 ^ IN1
    move    cnt, ncnt
    bnez    cnt, chunk
    nop
done:
    jal     flush_out
    nop
    jal     flush_publish
    nop
    break
    nop

// Last pass of a chunk: lanes gleft..7 (gleft 1..7) dropped, then back to the copy-out.
out_tail:
    sll     $t2, gleft, 1
    li      $t3, -1
ot_loop:
    sh      $t3, FLAGS($t2)
    addiu   $t2, $t2, 2
    sltiu   $t4, $t2, 16
    bnez    $t4, ot_loop
    nop
    j       out_go
    nop

// PRIM_COLOR ($t7 = its first word) for palette entry $t8 / 4; slast = it, outptr += 8.
out_prim:
    sw      $t7, 0(outptr)
    lw      $t6, HDR + 16($t8)
    sra     slast, $t8, 2
    addiu   outptr, outptr, 8
    jr      $ra
    sw      $t6, -4(outptr)

// Requests the next chunk (up to CHUNK records from ssrc) into DMEM $t2; ncnt = its size (0:
// none left). The DMA queue is empty (after dma_wait / START). Clobbers t0, t3.
next_dma:
    sltiu   $t0, sleft, CHUNK
    li      ncnt, CHUNK
    beqz    $t0, nd_n
    nop
    move    ncnt, sleft
nd_n:
    beqz    ncnt, dma_done
    subu    sleft, sleft, ncnt
    move    $t1, ssrc
    sll     $t3, ncnt, 4
    addu    ssrc, ssrc, $t3
    addiu   $t3, $t3, -1
// DMA RDRAM $t1 -> DMEM $t2, length - 1 in $t3, not waited for. Clobbers t0.
dma_issue:
    mfc0    $t0, SP_DMA_FULL
    bnez    $t0, dma_issue
    nop
    mtc0    $t2, SP_MEM_ADDR
    mtc0    $t1, SP_DRAM_ADDR
    jr      $ra
    mtc0    $t3, SP_RD_LEN

// Waits for every DMA in flight. Clobbers t0.
dma_wait:
    mfc0    $t0, SP_DMA_BUSY
    bnez    $t0, dma_wait
    nop
dma_done:
    jr      $ra
    nop

// ---- RDP ring (the protocol of kgfx's flush_out, src/rsp/kgfx/runtime.S) -----------------------
// Sends the filled OUTBUF half to the ring without waiting for the DMA; DPC_END for it is
// written by the next flush (or flush_publish at the end), once the DMA is known complete.
// Moves to the next ring block when the data does not fit. Clobbers t0-t6.
    .def fhalf   $t0
    .def fbytes  $t1
    .def rcur    $t2
    .def rend    $t3
    .def rpub    $t6
flush_out:
    lw      fhalf, OUTLIMIT($zero)
    addiu   fhalf, fhalf, GMAX - OUTBUF_HALF // start of the half
    subu    fbytes, outptr, fhalf
    beqz    fbytes, dma_done            // nothing to send
flush_wait:
    mfc0    $t5, SP_DMA_BUSY            // (also the delay slot above: harmless)
    bnez    $t5, flush_wait
    lw      rpub, RING_PUB($zero)
    lw      rcur, RING_CUR($zero)
    beq     rcur, rpub, flush_pub_done
    lw      $t4, RING_SYNCF($zero)
// A running SYNC_FULL must finish before DPC_START / DPC_END; a new block also needs the
// previous START latched (0x400). With a half to send the publish is deferred instead.
    lw      $t5, RING_STARTED($zero)
    sltiu   $t5, $t5, 1
    sll     $t5, $t5, 10
    b       flush_pub_start
    or      $t4, $t4, $t5
flush_pub_busy:
    bnez    fbytes, flush_pub_done      // defer
flush_pub_start:
    mfc0    $t5, DPC_STATUS             // (also the delay slot above: harmless)
    and     $t5, $t5, $t4
    bnez    $t5, flush_pub_busy
    lw      $t5, RING_STARTED($zero)
    bnez    $t5, flush_pub_end
    sw      $zero, RING_SYNCF($zero)
    li      $t5, 1
    mtc0    rpub, DPC_START
    sw      $t5, RING_STARTED($zero)
flush_pub_end:
    sw      rcur, RING_PUB($zero)
    mtc0    rcur, DPC_END
flush_pub_done:
    beqz    fbytes, dma_done            // flush_publish ends here
    lw      rend, RING_END($zero)
    addu    $t4, rcur, fbytes
    sltu    $t4, rend, $t4
    beqz    $t4, flush_dma
    mtc0    fhalf, SP_MEM_ADDR          // (flush_dma's; no DMA in flight: harmless here)
flush_next_block:                       // a deferred tail goes out first, and the RDP must
    lw      $t5, RING_PUB($zero)        // have latched the current block's START
    bne     $t5, rcur, flush_wait
    mfc0    $t5, DPC_STATUS
    andi    $t5, $t5, 0x400
    bnez    $t5, flush_next_block
    lw      $t5, RING_IDX($zero)
    addiu   $t5, $t5, 1
    andi    $t5, $t5, 3
    sw      $t5, RING_IDX($zero)
    sll     $t5, $t5, 2
    lw      rcur, RING($t5)
    sw      $zero, RING_STARTED($zero)
    sw      rcur, RING_PUB($zero)
    li      rend, RING_BLOCK_BYTES
    addu    rend, rcur, rend
    sw      rend, RING_END($zero)
    mtc0    fhalf, SP_MEM_ADDR
flush_dma:                              // the DMA queue is empty (flush_wait)
    mtc0    rcur, SP_DRAM_ADDR
    addiu   $t5, fbytes, -1
    mtc0    $t5, SP_WR_LEN
    addu    rcur, rcur, fbytes
    sw      rcur, RING_CUR($zero)
    xori    outptr, fhalf, OUTBUF ^ (OUTBUF + OUTBUF_HALF) // other half
    addiu   $t0, outptr, OUTBUF_HALF - GMAX
    jr      $ra
    sw      $t0, OUTLIMIT($zero)

// Waits for the DMAs in flight, then hands the ring up to RING_CUR to the RDP.
flush_publish:
    j       flush_wait
    move    fbytes, $zero

// ==== blit lists (BSTART, k64_k2d_blits) ==========================================================
// Turns compact 32-byte records (k64_k2d_blit_t, include/k64/k2d.h) into RDP commands written to
// an RDRAM list (not the ring: the CPU replays or appends to it). State (mode, TLUT, line pitch,
// tile size) is carried in BSTATE across tasks, so a long list goes in several batches. The
// output matches the CPU emitter it replaces word for word. Records come in BCHUNK chunks, double
// buffered; output in two OUTBUF halves, the full one DMA'd out while the other fills.
    .def bdst   $s5                     // RDRAM output: next byte
    .def rptr   $k0                     // current record
    .def rleft  $k1                     // records left in the chunk from rptr
    .def smode  $a0                     // BSTATE copies
    .def stlut  $a1
    .def sline  $a2
    .def stsize $a3

.macro PUT hi, lo
    sw      \hi, 0(outptr)
    sw      \lo, 4(outptr)
    addiu   outptr, outptr, 8
.endm
// d = max(a, b) / min(a, b), signed; d must not be a (it may be b). Clobbers tmp.
.macro SMAX d, a, b, tmp, l
    slt     \tmp, \a, \b
    bnez    \tmp, \l
    move    \d, \b
    move    \d, \a
\l:
.endm
.macro SMIN d, a, b, tmp, l
    slt     \tmp, \b, \a
    bnez    \tmp, \l
    move    \d, \b
    move    \d, \a
\l:
.endm
// FX2(\r << 2) in place (10.2 field, 12 bits)
.macro FX2 r
    sll     \r, \r, 2
    andi    \r, \r, 0xFFF
.endm

    .global BSTART
BSTART:
    li      outptr, OUTBUF
    li      solim, OUTBUF + OUTBUF_HALF - BROOM
    sw      $zero, BOVER($zero)
    lw      bdst, BDST($zero)
    lw      smode, BSTATE + 0($zero)
    lw      stlut, BSTATE + 4($zero)
    lw      sline, BSTATE + 8($zero)
    lw      stsize, BSTATE + 12($zero)
    lw      sleft, BCOUNT($zero)
    lw      ssrc, BSRC($zero)
    // TILE fast path: a tile wholly inside the view needs no clipping, and when every on-screen
    // coordinate fits the 10.2 fields (no FX2 wrap) the TEXRECT words are sums of per-tile
    // constants and the packed rect fields.
    lh      $t0, BVIEW + 0($zero)
    lh      $t1, BVIEW + 2($zero)
    lh      $t2, BVIEW + 4($zero)
    lh      $t3, BVIEW + 6($zero)
    lh      $t4, BORG + 0($zero)
    lh      $t5, BORG + 2($zero)
    sw      $t0, BFX0($zero)
    sw      $t1, BFY0($zero)
    addu    $t7, $t0, $t4               // ox + vx0 >= 0, ox + vx1 < 1024
    bltz    $t7, bs_nox
    addu    $t7, $t2, $t4
    slti    $t7, $t7, 1024
    beqz    $t7, bs_nox
    subu    $t6, $t2, $t0               // dx in vx0 .. vx1 - 32
    addiu   $t6, $t6, -31
    bgez    $t6, bs_x
    nop
bs_nox:
    move    $t6, $zero
bs_x:
    sw      $t6, BFXW($zero)
    addu    $t7, $t1, $t5
    bltz    $t7, bs_noy
    addu    $t7, $t3, $t5
    slti    $t7, $t7, 1024
    beqz    $t7, bs_noy
    subu    $t6, $t3, $t1
    addiu   $t6, $t6, -31
    bgez    $t6, bs_y
    nop
bs_noy:
    move    $t6, $zero
bs_y:
    sw      $t6, BFYW($zero)
    sll     $t4, $t4, 14
    sll     $t5, $t5, 2
    addu    $t4, $t4, $t5
    sw      $t4, BKLO($zero)
    li      $t0, 0x2400C00C             // copy: 0x24 << 24, + (1, 1) << 2 for x1 / y1, - e
    addu    $t0, $t0, $t4
    sw      $t0, BKH + 0($zero)
    li      $t0, 0x24010010             // 1-cycle: exclusive ends
    addu    $t0, $t0, $t4
    sw      $t0, BKH + 8($zero)
    li      cbuf, IN0
    beqz    sleft, bdone
    nop
    jal     bnext_dma                   // first chunk into IN0
    move    $t2, cbuf
    move    cnt, ncnt
bchunk:
    jal     dma_wait
    nop
    xori    $t2, cbuf, IN0 ^ IN1        // prefetch the next chunk into the other buffer
    jal     bnext_dma
    nop
    move    rptr, cbuf
    move    rleft, cnt
brec:
    lw      $t9, 0(rptr)                // phys | kind
    sltu    $t0, solim, outptr          // room for BROOM bytes in this half?
    bnez    $t0, brec_fl
    lw      $t8, 4(rptr)                // TLUT | visible halves (FILL colour: the colour)
brec_go:
    andi    $t0, $t9, 2                 // kinds by frequency: TILE, TEX, FILL, RECT
    bnez    $t0, btile
    andi    $t0, $t9, 12
    bnez    $t0, bfill_dark
    andi    $t0, $t9, 8

// ---- TEX: CI8 texture, texel (0,0) at (dx, dy), tw x th, clipped to the view, in TMEM bands ----
btex:
    lh      $t2, 8(rptr)                // dx
    lh      $t3, 10(rptr)               // dy
    lhu     $t4, 12(rptr)               // tw
    lhu     $t5, 14(rptr)               // th
    addu    $t4, $t2, $t4               // dx + tw
    addu    $t5, $t3, $t5               // dy + th
    lh      $t0, BVIEW + 0($zero)
    SMAX    $gp, $t2, $t0, $t1, bt_c0   // x0
    lh      $t0, BVIEW + 2($zero)
    SMAX    $fp, $t3, $t0, $t1, bt_c1   // y0 (the band loop's y)
    lh      $t0, BVIEW + 4($zero)
    SMIN    $t6, $t4, $t0, $t1, bt_c2   // x1
    lh      $t0, BVIEW + 6($zero)
    SMIN    $sp, $t5, $t0, $t1, bt_c3   // y1
    slt     $t0, $gp, $t6
    beqz    $t0, bnext_rec
    slt     $t0, $fp, $sp
    beqz    $t0, bnext_rec
    lh      $t0, BORG + 0($zero)        // ox
    subu    $t1, $gp, $t2               // cs = x0 - dx
    sll     $t1, $t1, 21                // TEXRECT s = cs << 5, upper half
    sw      $t1, BCS($zero)
    addu    $gp, $gp, $t0               // gp = BXL: X = x0 + ox
    FX2     $gp
    sll     $gp, $gp, 12
    andi    $t7, $t9, 1                 // xlu
    xori    $t4, $t7, 1                 // e: copy mode ends are inclusive
    sw      $t4, BE($zero)
    addu    $t1, $t6, $t0               // x1 + ox - e
    subu    $t1, $t1, $t4
    FX2     $t1
    sll     $t1, $t1, 12
    lui     $t2, 0x2400
    or      $t1, $t1, $t2
    li      $t2, -16
    and     $t6, $t9, $t2               // t6 = texels (until TEX_IMAGE)
    move    $t9, $t1                    // t9 = BXR
    sll     $t1, $t7, 3                // step word: copy 4 texels, 1-cycle 1
    lw      $t1, KSTEP($t1)
    sw      $t1, BSTEP($zero)
    move    $t5, $t3                    // dy
    jal     bmode
    addiu   $t0, $t7, 1                 // M_COPY / M_XLU
    li      $t0, -16
    jal     btlut
    and     $t0, $t8, $t0
    jal     bline
    lhu     $t0, 16(rptr)               // pitch (bline keeps t0)
    addiu   $t0, $t0, -1
    lui     $t1, 0x3D48                 // TEX_IMAGE CI8, width pitch
    or      $t1, $t1, $t0
    PUT     $t1, $t6
    FX2     $t0                         // (pitch - 1) << 2, LOAD_TILE / TILE_SIZE s1
    sll     $t6, $t0, 12
    lhu     $t7, 18(rptr)               // band: rows per TMEM load
bt_band:
    sltu    $t0, solim, outptr
    beqz    $t0, bt_go
    nop
    jal     bflush
    nop
bt_go:
    subu    $t1, $sp, $fp               // n = min(y1 - y, band)
    SMIN    $t4, $t1, $t7, $t0, bt_n
    subu    $t2, $fp, $t5               // t = y - dy
    lui     $t0, 0x2600                 // SYNC_LOAD
    PUT     $t0, $zero
    move    $t3, $t2                    // FX2(t << 2)
    FX2     $t3
    addu    $t1, $t2, $t4
    addiu   $t1, $t1, -1
    FX2     $t1
    lhu     $t8, 20(rptr)               // c[2]: log2(pitch), 0 = not a power of two
    beqz    $t8, bt_lt
    or      $t1, $t1, $t6
    li      $t0, 16384                  // LOAD_BLOCK 7, 0, t, (n << lg) - 1, 16384 >> lg:
    srlv    $t0, $t0, $t8               // the band is contiguous, dxt exact (2048 / words per row)
    addiu   $t8, $t8, 12
    sllv    $t8, $t4, $t8
    addu    $t0, $t0, $t8
    addiu   $t0, $t0, -4096
    lui     $t8, 0x0700
    or      $t8, $t8, $t0
    lui     $t0, 0x3300
    j       bt_ld
    or      $t0, $t0, $t2
bt_lt:
    lui     $t0, 0x3400                 // LOAD_TILE 7, 0, t, pitch - 1, t + n - 1
    or      $t0, $t0, $t3
    lui     $t8, 0x0700
    or      $t8, $t8, $t1
bt_ld:
    PUT     $t0, $t8
    sll     $t0, $t2, 16                // tile size key t << 16 | n
    or      $t0, $t0, $t4
    beq     $t0, stsize, bt_rect
    move    stsize, $t0
    lui     $t0, 0x2800                 // SYNC_TILE
    PUT     $t0, $zero
    lui     $t0, 0x3200                 // TILE_SIZE 0, 0, t, pitch - 1, t + n - 1
    or      $t0, $t0, $t3
    PUT     $t0, $t1
bt_rect:
    lh      $t0, BORG + 2($zero)
    sll     $t2, $t2, 5                 // t << 5, lower half
    lw      $t1, BE($zero)
    andi    $t2, $t2, 0xFFFF
    addu    $t0, $t0, $fp               // Y = y + oy
    addu    $t3, $t0, $t4               // Y + n - e
    subu    $t3, $t3, $t1
    FX2     $t3
    FX2     $t0
    lw      $t1, BCS($zero)
    addu    $fp, $fp, $t4
    or      $t0, $t0, $gp               // BXL
    or      $t2, $t2, $t1
    lw      $t1, BSTEP($zero)
    or      $t3, $t3, $t9               // BXR
    PUT     $t3, $t0
    slt     $t0, $fp, $sp
    sw      $t2, 0(outptr)
    sw      $t1, 4(outptr)
    bnez    $t0, bt_band
    addiu   outptr, outptr, 8
// next record
bnext_rec:
    addiu   rleft, rleft, -1
    bgtz    rleft, brec
    addiu   rptr, rptr, 32
bnext_chunk:
    xori    cbuf, cbuf, IN0 ^ IN1
    move    cnt, ncnt
    bnez    cnt, bchunk
    nop
bdone:
    jal     bflush
    nop
    jal     dma_wait
    nop
    sw      bdst, BOUT($zero)
    sw      smode, BSTATE + 0($zero)
    sw      stlut, BSTATE + 4($zero)
    sw      sline, BSTATE + 8($zero)
    sw      stsize, BSTATE + 12($zero)
    break
    nop

// ---- FILL (kind 8): rect in fill mode; FILL | 1: SET_FILL_COLOR w1 -------------------------------
// ---- DARK (kind 4): rect in the darken mode. Both: dx dy a b = x0 y0 x1 y1, inclusive ends. ----
brec_fl:
    jal     bflush
    nop
    j       brec_go
    nop
bfill_dark:
    bnez    $t0, bfill
    andi    $t0, $t9, 1
    b       brect
    li      $t0, 4                      // M_DARK
bfill:
    beqz    $t0, brect
    li      $t0, 3                      // M_FILL
    jal     bmode
    nop
    lui     $t1, 0x3700
    PUT     $t1, $t8
    j       bnext_rec
    nop
brect:
    jal     bmode
    nop
    lh      $t0, BORG + 0($zero)
    lh      $t1, BORG + 2($zero)
    lh      $t2, 8(rptr)
    lh      $t3, 10(rptr)
    lh      $t4, 12(rptr)
    lh      $t5, 14(rptr)
    addu    $t2, $t2, $t0
    addu    $t4, $t4, $t0
    addu    $t3, $t3, $t1
    addu    $t5, $t5, $t1
    FX2     $t4                         // FILL_RECT: x1 y1 high, x0 y0 low
    sll     $t4, $t4, 12
    FX2     $t5
    or      $t4, $t4, $t5
    lui     $t0, 0x3600
    or      $t4, $t4, $t0
    FX2     $t2
    sll     $t2, $t2, 12
    FX2     $t3
    or      $t2, $t2, $t3
    PUT     $t4, $t2
    j       bnext_rec
    nop

// ---- TILE (kind 2): a 32 x 32 tile; a = rect count, b = first bottom-half rect, c[] = rects ----
// (y0/4 | (y1/4 - 1) << 4 | x0/4 << 8 | (x1/4 - 1) << 12). w1 & 3: visible halves (1 rows 0-15,
// 2 rows 16-31). The kept rects, clipped to the view, take one load and a TEXRECT each.
// Fast path: the tile lies wholly inside the view (BFXW / BFYW, set by BSTART). Rects never
// cross row 16, so a visible half keeps its rects whole: no clipping, and the TEXRECT words are
// the per-tile bases plus the packed fields moved into place (BSTART checked nothing wraps).
btile:
    lh      $t2, 8(rptr)                // dx
    lh      $t3, 10(rptr)               // dy
    lw      $t0, BFX0($zero)
    lw      $t1, BFY0($zero)
    lw      $t4, BFXW($zero)
    lw      $t6, BFYW($zero)
    lhu     $t5, 12(rptr)               // e = rect count
    subu    $t0, $t2, $t0
    subu    $t1, $t3, $t1
    sltu    $t0, $t0, $t4
    sltu    $t1, $t1, $t6
    and     $t0, $t0, $t1
    beqz    $t0, bs_clip                // touches the view's edge: clipping path
    andi    $t7, $t8, 3                 // vis
    xori    $t4, $t7, 3
    bnez    $t4, bs_half
    move    $t6, $zero                  // k = 0
// t2 / t3 = dx / dy and t7 = vis from btile. w1 = TLUT | vis and w0 = texels | TILE | XLU (the
// other low bits zero), so the TLUT and the texels are a subtraction each.
bs_ke:
    beq     $t6, $t5, bnext_rec         // no rect in the visible halves
    subu    $t1, $t8, $t7               // TLUT
    andi    $t7, $t9, 3                 // TILE | XLU
    addiu   $t0, $t7, -1                // emitter state as emitRects sets it: mode, TLUT, line 32,
    addu    $t6, $t6, $t6               // 2 k                                   tile size 32
    addu    $t5, $t5, $t5               // 2 e
    addu    $gp, rptr, $t6              // &c[k] - 16
    addu    $t6, rptr, $t5              // &c[e] - 16
    bne     $t0, smode, bs_state
    li      $t4, 32
    bne     $t1, stlut, bs_state
    subu    $t5, $t9, $t7               // texels
    bne     $t4, sline, bs_state
    sll     $t7, $t7, 3                 // (2 + XLU) * 8
    bne     $t4, stsize, bs_state
    sll     $t2, $t2, 14
bs_go:                                  // gp, t6: first / end rect - 16; t7 = (2 + XLU) * 8;
    lhu     $t1, 14($t6)                // last rect
    sll     $t3, $t3, 2
    lw      $t9, KSTEP - 16($t7)        // TEXRECT step word
    lw      $sp, BKLO($zero)
    lw      $fp, BKH - 16($t7)          // TEXRECT high word base (ox, oy, ends, command)
    lhu     $t0, 16($gp)                // t5 = texels; t2 = dx << 14, t3 = dy. First rect
    addu    $t2, $t2, $t3
    lw      $t4, KTXI($zero)            // TEX_IMAGE CI8, width 32
    sw      $t5, 4(outptr)
    andi    $t1, $t1, 0xF0              // (t1 / 4 - 1) << 4
    sw      $t4, 0(outptr)
    addu    $sp, $sp, $t2               // low word base: bx << 14 + by << 2
    lui     $t4, 0x2600                 // SYNC_LOAD
    sw      $t4, 8(outptr)
    lui     $t4, 0x3300                 // LOAD_BLOCK 7, 0, t0, 32 (t1 - t0) - 1, 512
    andi    $t5, $t0, 15                // t0 / 4: first rect's y0
    sll     $t8, $t5, 7
    sll     $t5, $t5, 2
    addu    $t4, $t4, $t5
    sw      $zero, 12(outptr)
    sw      $t4, 16(outptr)
    lw      $t4, KLT($zero)
    subu    $t8, $zero, $t8             // TEXRECT t base: -(t0 << 5)
    addu    $fp, $fp, $t2
    sll     $t5, $t5, 17                // (t0 / 4) << 19
    subu    $t4, $t4, $t5
    sll     $t1, $t1, 15                // (t1 / 4 - 1) << 19
    addu    $t4, $t4, $t1
    sw      $t4, 20(outptr)
    addiu   outptr, outptr, 24
// q = y0/4 | (y1/4 - 1) << 4 | x0/4 << 8 | (x1/4 - 1) << 12: x0 << 14 = (q & 0xF00) << 8,
// y0 << 2 = (q & 15) << 4, (x1 << 14) - base = (q >> 12) << 16, (y1 << 2) - base = q & 0xF0.
bs_q:
    lhu     $t0, 16($gp)
    sw      $t9, 12(outptr)
    addiu   $gp, $gp, 2
    andi    $t2, $t0, 15
    andi    $t1, $t0, 0xF00
    sll     $t3, $t1, 8                 // x0 << 14
    sll     $t1, $t1, 15                // s = x0 << 5
    sll     $t2, $t2, 4                 // y0 << 2
    addu    $t3, $t3, $t2
    srl     $t4, $t0, 12
    andi    $t5, $t0, 0xF0
    sll     $t4, $t4, 16
    addu    $t4, $t4, $t5
    addu    $t4, $t4, $fp               // high: bx + x1 - e, by + y1 - e
    addu    $t3, $t3, $sp               // TEXRECT low: bx + x0, by + y0
    sll     $t2, $t2, 3                 // t = (y0 - t0) << 5
    sw      $t4, 0(outptr)
    addu    $t1, $t1, $t2
    addu    $t1, $t1, $t8
    sw      $t1, 8(outptr)
    sw      $t3, 4(outptr)
    bne     $gp, $t6, bs_q
    addiu   outptr, outptr, 16
    addiu   rleft, rleft, -1            // next record (bnext_rec inline)
    bgtz    rleft, brec
    addiu   rptr, rptr, 32
    j       bnext_chunk
    nop
bs_half:                                // one half: vis 1 = rects [0, b), vis 2 = [b, a)
    lhu     $t1, 14(rptr)
    andi    $t0, $t7, 1
    beqz    $t0, bs_ke
    move    $t6, $t1
    move    $t6, $zero
    j       bs_ke
    move    $t5, $t1
bs_state:                               // a state change: the generic emitters, then back
    andi    $t7, $t9, 1
    jal     bmode
    addiu   $t0, $t7, 1
    li      $t0, -16
    jal     btlut
    and     $t0, $t8, $t0
    jal     bline
    li      $t0, 32
    li      $t0, 32
    beq     $t0, stsize, bs_st_done
    move    stsize, $t0
    lui     $t0, 0x2800                 // SYNC_TILE
    PUT     $t0, $zero
    lui     $t0, 0x3200                 // TILE_SIZE 0, 0, 0, 31, 31
    li      $t1, 0x0007C07C
    PUT     $t0, $t1
bs_st_done:                             // bs_go's inputs again (t0-t3 clobbered, t5 / t7 maybe)
    lh      $t2, 8(rptr)
    lh      $t3, 10(rptr)
    andi    $t7, $t9, 3
    subu    $t5, $t9, $t7
    sll     $t2, $t2, 14
    j       bs_go
    sll     $t7, $t7, 3
bs_clip:
    andi    $t7, $t8, 3                 // vis
    lh      $t2, 8(rptr)                // dx
    lh      $t3, 10(rptr)               // dy
    andi    $t0, $t7, 1                 // r0 = max(vis & 1 ? 0 : 16, vy0 - dy)
    sltiu   $t0, $t0, 1
    sll     $t0, $t0, 4
    lh      $t1, BVIEW + 2($zero)
    subu    $t1, $t1, $t3
    SMAX    $gp, $t0, $t1, $t4, bs_c0
    andi    $t0, $t7, 2                 // r1 = min(vis & 2 ? 32 : 16, vy1 - dy)
    sll     $t0, $t0, 3
    addiu   $t0, $t0, 16
    lh      $t1, BVIEW + 6($zero)
    subu    $t1, $t1, $t3
    SMIN    $fp, $t0, $t1, $t4, bs_c1
    slt     $t0, $gp, $fp
    beqz    $t0, bnext_rec
    lhu     $t5, 12(rptr)               // e = snr
    lhu     $t6, 14(rptr)               // ssplit
    andi    $t0, $t7, 1                 // k = vis & 1 ? 0 : ssplit
    bnez    $t0, bs_k
    move    $t4, $zero
    move    $t4, $t6
bs_k:
    andi    $t0, $t7, 2                 // e = vis & 2 ? snr : ssplit
    bnez    $t0, bs_e
    nop
    move    $t5, $t6
bs_e:
    lh      $t6, BVIEW + 0($zero)       // c0 = vx0 - dx
    subu    $t6, $t6, $t2
    lh      $t7, BVIEW + 4($zero)       // c1 = vx1 - dx
    subu    $t7, $t7, $t2
    li      $sp, BRS
bs_loop:
    slt     $t0, $t4, $t5
    beqz    $t0, bs_end
    sll     $t0, $t4, 1
    addu    $t0, $t0, rptr
    lhu     $t9, 16($t0)                // q
    andi    $t8, $t9, 15                // ya = max(y0, r0)
    sll     $t8, $t8, 2
    SMAX    $t2, $t8, $gp, $t0, bs_m0
    srl     $t8, $t9, 4                 // yb = min(y1, r1)
    andi    $t8, $t8, 15
    addiu   $t8, $t8, 1
    sll     $t8, $t8, 2
    SMIN    $t3, $t8, $fp, $t0, bs_m1
    slt     $t0, $t2, $t3
    beqz    $t0, bs_skip
    srl     $t8, $t9, 8                 // xa = max(x0, c0)
    andi    $t8, $t8, 15
    sll     $t8, $t8, 2
    SMAX    $t1, $t8, $t6, $t0, bs_m2
    srl     $t8, $t9, 12                // xb = min(x1, c1)
    addiu   $t8, $t8, 1
    sll     $t8, $t8, 2
    SMIN    $t9, $t8, $t7, $t0, bs_m3
    slt     $t0, $t1, $t9
    beqz    $t0, bs_skip
    nop
    sh      $t2, 0($sp)
    sh      $t3, 2($sp)
    sh      $t1, 4($sp)
    sh      $t9, 6($sp)
    addiu   $sp, $sp, 8
bs_skip:
    b       bs_loop
    addiu   $t4, $t4, 1
bs_end:
    li      $t0, BRS
    beq     $sp, $t0, bnext_rec
    lw      $t9, 0(rptr)
    andi    $t7, $t9, 1                 // xlu
    jal     bmode
    addiu   $t0, $t7, 1
    lw      $t8, 4(rptr)
    li      $t0, -16
    jal     btlut
    and     $t0, $t8, $t0
    jal     bline
    li      $t0, 32
    li      $t0, 32
    beq     $t0, stsize, bs_ts
    move    stsize, $t0
    lui     $t0, 0x2800                 // SYNC_TILE
    PUT     $t0, $zero
    lui     $t0, 0x3200                 // TILE_SIZE 0, 0, 0, 31, 31
    li      $t1, 0x0007C07C
    PUT     $t0, $t1
bs_ts:
    lw      $t0, KTXI($zero)            // TEX_IMAGE CI8, width 32
    li      $t1, -16
    and     $t1, $t9, $t1
    PUT     $t0, $t1
    lui     $t0, 0x2600                 // SYNC_LOAD
    PUT     $t0, $zero
    lhu     $t2, BRS + 0($zero)         // t0: first rect's y0
    lhu     $t3, -6($sp)                // t1: last rect's y1
    lui     $t1, 0x3300                 // LOAD_BLOCK 7, 0, t0, 32 (t1 - t0) - 1, 512
    or      $t0, $t2, $t1
    subu    $t3, $t3, $t2
    sll     $t3, $t3, 17
    li      $t1, 0x06FFF200
    addu    $t1, $t1, $t3
    PUT     $t0, $t1
    lh      $t4, 8(rptr)                // bx = dx + ox
    lh      $t0, BORG + 0($zero)
    addu    $t4, $t4, $t0
    lh      $t5, 10(rptr)               // by = dy + oy
    lh      $t0, BORG + 2($zero)
    addu    $t5, $t5, $t0
    xori    $t6, $t7, 1                 // e
    sll     $t8, $t7, 3                 // step word
    lw      $t8, KSTEP($t8)
    lui     $fp, 0x2400                 // TEXRECT command
    li      $gp, BRS
bs_rect:
    lhu     $t0, 0($gp)                 // y0
    lhu     $t1, 2($gp)                 // y1
    lhu     $t3, 6($gp)                 // x1
    lhu     $t7, 4($gp)                 // x0
    addu    $t1, $t1, $t5               // TEXRECT: bx + x1 - e, by + y1 - e high
    subu    $t1, $t1, $t6
    FX2     $t1
    addu    $t3, $t3, $t4
    subu    $t3, $t3, $t6
    FX2     $t3
    sll     $t3, $t3, 12
    or      $t1, $t1, $t3
    or      $t1, $t1, $fp
    addu    $t9, $t7, $t4              // bx + x0, by + y0 low
    FX2     $t9
    sll     $t9, $t9, 12
    addu    $t3, $t0, $t5
    FX2     $t3
    or      $t9, $t9, $t3
    PUT     $t1, $t9
    sll     $t7, $t7, 21                // s = x0 << 5, t = (y0 - t0) << 5
    subu    $t0, $t0, $t2
    sll     $t0, $t0, 5
    or      $t7, $t7, $t0
    sw      $t7, 0(outptr)
    sw      $t8, 4(outptr)
    addiu   $gp, $gp, 8
    bne     $gp, $sp, bs_rect
    addiu   outptr, outptr, 8
    j       bnext_rec
    nop

// ---- emitter state: each puts its commands only on a change; clobber t0-t3 -----------------------
// bmode: $t0 = mode 1..4: SYNC_PIPE, SET_OTHER_MODES, SET_COMBINE (when given).
bmode:
    beq     $t0, smode, bm_ret
    sll     $t1, $t0, 4
    move    smode, $t0
    lui     $t2, 0x2700                 // SYNC_PIPE
    PUT     $t2, $zero
    lw      $t2, BMODES - 16 + 0($t1)
    lw      $t3, BMODES - 16 + 4($t1)
    PUT     $t2, $t3
    lw      $t2, BMODES - 16 + 8($t1)
    beqz    $t2, bm_ret
    lw      $t3, BMODES - 16 + 12($t1)
    PUT     $t2, $t3
bm_ret:
    jr      $ra
    nop
// btlut: $t0 = TLUT address: SYNC_LOAD, TEX_IMAGE RGBA16 width 1, LOAD_TLUT 6, 0, 255.
btlut:
    beq     $t0, stlut, bm_ret
    move    stlut, $t0
    lui     $t1, 0x2600
    PUT     $t1, $zero
    lui     $t1, 0x3D10
    PUT     $t1, $t0
    lui     $t1, 0x3000
    li      $t2, 0x063FC000
    PUT     $t1, $t2
    jr      $ra
    nop
// bline: $t0 = line pitch (bytes, 8-aligned): SYNC_TILE, SET_TILE CI8 for tiles 7 and 0.
bline:
    beq     $t0, sline, bm_ret
    move    sline, $t0
    li      stsize, -1
    lui     $t1, 0x2800
    PUT     $t1, $zero
    sll     $t1, $t0, 6                 // line (pitch / 8) << 9
    lui     $t3, 0x3548
    addiu   $t2, $t0, -1
    and     $t2, $t2, $t0
    beqz    $t2, bl_7                   // power-of-two pitch: loads are LOAD_BLOCK, which moves
    or      $t1, $t1, $t3               // by T * line of the load tile: tile 7 line 0
    move    $t3, $t1                    // else LOAD_TILE: tile 7 line = pitch / 8
bl_7:
    lui     $t2, 0x0700
    PUT     $t3, $t2
    PUT     $t1, $zero
    jr      $ra
    nop

// Sends the filled OUTBUF half to bdst (BOVER instead when it does not fit before BDEND) and
// switches halves. Waits for every DMA in flight first. Clobbers t0-t3.
bflush:
    addiu   $t0, solim, BROOM - OUTBUF_HALF // start of the half
    subu    $t1, outptr, $t0
    beqz    $t1, dma_done
    lw      $t2, BOVER($zero)
    bnez    $t2, bf_swap                // already over: drop
    addu    $t3, bdst, $t1
    lw      $t2, BDEND($zero)
    sltu    $t2, $t2, $t3
    beqz    $t2, bf_wait
    li      $t2, 1
    b       bf_swap
    sw      $t2, BOVER($zero)
bf_wait:
    mfc0    $t2, SP_DMA_BUSY
    bnez    $t2, bf_wait
    nop
    mtc0    $t0, SP_MEM_ADDR
    mtc0    bdst, SP_DRAM_ADDR
    addiu   $t2, $t1, -1
    mtc0    $t2, SP_WR_LEN
    move    bdst, $t3
bf_swap:
    xori    outptr, $t0, OUTBUF ^ (OUTBUF + OUTBUF_HALF)
    jr      $ra
    addiu   solim, outptr, OUTBUF_HALF - BROOM

// Requests the next chunk (up to BCHUNK records from ssrc) into DMEM $t2; ncnt = its size.
bnext_dma:
    sltiu   $t0, sleft, BCHUNK
    li      ncnt, BCHUNK
    beqz    $t0, bnd_n
    nop
    move    ncnt, sleft
bnd_n:
    beqz    ncnt, dma_done
    subu    sleft, sleft, ncnt
    move    $t1, ssrc
    sll     $t3, ncnt, 5
    addu    ssrc, ssrc, $t3
    j       dma_issue
    addiu   $t3, $t3, -1
