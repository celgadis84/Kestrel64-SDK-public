// kestrel64-sdk — kvid: K64V reconstruct microcode (RSP). docs/VIDEO.md, C side src/video/.
//
// One run reconstructs one macroblock row: it streams the row's work list (k64/video.h)
// from RDRAM, and for each strip of up to 4 macroblocks DMAs the previous frame's Y/U/V
// pixels in (strided), overwrites the prediction of motion macroblocks with the displaced
// source block, rebuilds the coded blocks (IDCT + prediction + clamp), fills uncoded intra
// blocks with 128 and DMAs the strip out to the current frame's planes. Bit-exact with
// k64_video_reconstruct_cpu.
//
// Motion: the source block starts at any byte, DMA wants 8-byte alignment. The aligned
// window around it (16 rows x 24 bytes luma, 8 x 16 per chroma plane) is DMAed to RGBBUF
// (free until the colour conversion) and each row moved into the strip with lqv + lrv (a
// 16-byte load from any address) and sqv / sdv. Half-pixel vectors (bits 31 / 30 of an
// offset: x / y fraction) take one more column and row: each row and its copy one byte
// later go through an aligned scratch to luv, and vmulf + 4 x vmacf with the case's Q15
// weights (MCW) give (a + b + 1) >> 1 or (a + b + c + d + 2) >> 2 in the << 7 domain (the
// last vmacf adds 0x4000 * 128: half a pixel), stored with suv.
//
// IDCT, no transposes. With Mc_u the vector (M[0][u] .. M[7][u]) and X_v the coefficient
// row v (lanes u):
//   pass 1  T_i = sum_v X_v * Mc_v[i]        (lanes u, element i of Mc_v broadcast)
//   pass 2  D_i = sum_u Mc_u * T_i[u]        (lanes j = pixel row i)
// each as vmulf + 7 x vmacf: sat16((2 * sum + 0x8000) >> 16), the products of the
// reference in the same accumulator. Then d = vmulf by 0x1000 (round /8), and the pixel
// works in the luv/suv domain (<< 7): sat16(d * 128) + pred << 7, clamped to 0 .. 255 << 7.
// That is exact: saturation only happens where the final clamp would decide anyway.
//
// Then, if FB is set, the strip is converted to RGBA5551 and DMAed to the framebuffer, two
// luma rows (one chroma row) at a time. Full-range BT.601 in the << 7 domain (y7 = Y << 7,
// e7 / d7 = (U / V - 128) << 7), per 8 chroma samples:
//   rc = vmulf(d7, 0.402) + d7    gc = vmulf(e7, -0.344) + vmacf(d7, -0.714)    bc = vmulf(e7, 0.772) + e7
// each chroma value belongs to two luma pixels: e7 and d7 are first expanded so sample k of a
// half sits on lanes 2k, 2k + 1 (vmudh / vmadh through 0/1 lane masks: exact copies), the
// chroma terms computed on the expanded halves, and both luma rows of the group reuse them:
// channel = vadd(y7, term) (saturating, as the accumulator readout of y7 + term would be),
// clamped to 0 .. 255 << 7 and its top five bits packed
// (R >> 10) << 11 | (G >> 10) << 6 | (B >> 10) << 1 | 1. k64_video_blit is the same
// computation on the CPU.

// ---- DMEM ------------------------------------------------------------------------------------
    .equ COEF,   0x100          // 8x8 s16 coefficients of the current block
    .equ WBUF,   0x280          // work list window
    .equ WCHUNK, 0x380
    .equ WNEED,  260            // largest item: count + 64 x {offset, level}
    .equ STEPM,  0x200          // 8x8 s16 dequantiser steps (natural order), written by the CPU
    .global STEPM               // once per frame
    .equ YBUF,   0x600          // strip: 16 rows x 16n bytes
    .equ UBUF,   0xA00          // 8 rows x 8n
    .equ VBUF,   0xB00
    .equ RGBBUF, 0xC00          // 4 x 256: two output rows of 16n pixels each
    .equ MCY,    0xC00          // motion windows (in RGBBUF): 16 (17 at half-pel y) x 24 luma,
    .equ MCU,    0xDA0          // 8 (9) x 16 U,
    .equ MCV,    0xE30          // 8 (9) x 16 V,
    .equ MCS,    0xEC0          // half-pel scratch: a row and the row one byte later (x2 chroma)
    .equ STRIP,  4              // macroblocks per strip

    .data
    .org 0x000
mcol:                           // Mc_u, u = 0..7 (the transpose of the Q15 IDCT matrix)
    .half  11585,  11585,  11585,  11585,  11585,  11585,  11585,  11585
    .half  16069,  13623,   9102,   3196,  -3196,  -9102, -13623, -16069
    .half  15137,   6270,  -6270, -15137, -15137,  -6270,   6270,  15137
    .half  13623,  -3196, -16069,  -9102,   9102,  16069,   3196, -13623
    .half  11585, -11585, -11585,  11585,  11585, -11585, -11585,  11585
    .half   9102, -16069,   3196,  13623, -13623,  -3196,  16069,  -9102
    .half   6270, -15137,  15137,  -6270,  -6270,  15137, -15137,   6270
    .half   3196,  -9102,  13623, -16069,  16069, -13623,   9102,  -3196
    .org 0x080
kconst:                         // /8 rounding, << 7, 128 << 7, 255 << 7
    .half 0x1000, 128, 16384, 32640, 0, 0, 0, 0

    .org 0x090                  // parameters, written by the CPU before each run (physical)
    .global WORK
WORK:   .word 0                 // work list of the row (8-byte aligned)
    .global YROW
YROW:   .word 0                 // first byte of the row in each plane
    .global UROW
UROW:   .word 0
    .global VROW
VROW:   .word 0
    .global WIDTH
WIDTH:  .word 0                 // luma width in bytes (multiple of 16)
    .global FB
FB:     .word 0                 // RGBA5551 destination of the row's first pixel, 0 = none
    .global FBSTRIDE
FBSTRIDE: .word 0               // framebuffer bytes per line

    .org 0x0B0
kc0:                            // 0.402 -0.344 -0.714 0.772 (Q15), 128 << 7, 255 << 7, -, 1
    .half 13173, -11277, -23401, 25297, 16384, 32640, 0, 1
kc1:                            // G >> 5, B >> 10 (vmudm), R / G masks, alpha, << 1 (vmudn)
    .half 2048, 64, 0x7C00, 0x03E0, 1, 2, 0, 0

    .org 0x0D0                  // more parameters: the previous frame (physical)
    .global RYROW
RYROW:  .word 0                 // first byte of the row in each plane (same layout as YROW)
    .global RUROW
RUROW:  .word 0
    .global RVROW
RVROW:  .word 0
    .global RYBASE
RYBASE: .word 0                 // first byte of each plane (motion offsets are from these)
    .global RUBASE
RUBASE: .word 0
    .global RVBASE
RVBASE: .word 0

    .org 0x180                  // after COEF
smask:                          // chroma k of a half goes to lanes 2k, 2k + 1
    .half 1, 1, 0, 0, 0, 0, 0, 0
    .half 0, 0, 1, 1, 0, 0, 0, 0
    .half 0, 0, 0, 0, 1, 1, 0, 0
    .half 0, 0, 0, 0, 0, 0, 1, 1
mcw:                            // half-pel weights of a, b (x + 1), c (y + 1), d (both), per
    .half 0x4000, 0, 0x4000, 0, 0, 0, 0, 0          // fraction x << 1 | y: 1 (y),
    .half 0x4000, 0x4000, 0, 0, 0, 0, 0, 0          // 2 (x),
    .half 0x2000, 0x2000, 0x2000, 0x2000, 0, 0, 0, 0  // 3 (x and y)

// ---- registers -------------------------------------------------------------------------------
    .def vzero  $v0
    .def vk     $v25            // kconst
    .def vfill  $v26            // 128 << 7 in every lane
    // IDCT
    .def vrow0  $v1            // X_v coefficient row v, then D_i pixel row i
    .def vrow1  $v2
    .def vrow2  $v3
    .def vrow3  $v4
    .def vrow4  $v5
    .def vrow5  $v6
    .def vrow6  $v7
    .def vrow7  $v8
    .def vtr0   $v9            // T_i, pass 1 result
    .def vtr1   $v10
    .def vtr2   $v11
    .def vtr3   $v12
    .def vtr4   $v13
    .def vtr5   $v14
    .def vtr6   $v15
    .def vtr7   $v16
    .def vmc0   $v17            // Mc_u, u = 0..7, loaded once at START
    .def vmc1   $v18
    .def vmc2   $v19
    .def vmc3   $v20
    .def vmc4   $v21
    .def vmc5   $v22
    .def vmc6   $v23
    .def vmc7   $v24
    // colour conversion (reuses the IDCT registers, which are free by then)
    // (v28-v31 are not used anywhere else)
    .def vrc0   $v1             // chroma terms of R, G, B, expanded: half 0 (samples 0-3) and
    .def vrc1   $v2             // half 1 (samples 4-7), sample k of a half on lanes 2k, 2k + 1
    .def vgc0   $v3
    .def vgc1   $v4
    .def vbc0   $v5
    .def vbc1   $v6
    .def vya    $v7             // 8 luma samples << 7, top row of the pair
    .def vyb    $v8             // bottom row
    .def vkc0   $v9             // kc0: conversion factors, 128 << 7, 255 << 7, 1
    .def vkc1   $v10            // kc1: packing shifts and masks
    .def vsm0   $v11            // smask rows: chroma k -> lanes 2k, 2k + 1
    .def vsm1   $v12
    .def vsm2   $v13
    .def vsm3   $v14
    .def vra    $v15            // channels of 8 pixels (a: top row, b: bottom row), then the
    .def vga    $v16            // packed RGBA5551 in vra / vrb
    .def vba    $v28
    .def vrb    $v29
    .def vgb    $v30
    .def vbb    $v31
    .def ve7    $v7             // group start only (dead before vya / vyb): (U - 128) << 7,
    .def vd7    $v8             // (V - 128) << 7,
    .def veu0   $v15            // e7 and d7 expanded per half (dead before the channels)
    .def veu1   $v16
    .def vev0   $v28
    .def vev1   $v29

    .def cur    $s0             // work list cursor (DMEM)
    .def wend   $s1             // end of the valid window
    .def wbase  $s2             // RDRAM address of WBUF
    .def mx     $s3             // first macroblock of the strip
    .def nmb    $s4             // macroblocks in the row
    .def n      $s5             // macroblocks in the strip
    .def m      $s6             // macroblock in the strip
    .def ystr   $s7             // strip strides: 16n, 8n
    .def cstr   $t8
    .def ylen   $a3             // SP_RD/WR_LEN words of the strip DMAs
    .def clen   $fp
    .def mode   $k0
    .def cbp    $k1
    .def blk    $gp             // block 0..5 (Y0 Y1 Y2 Y3 U V)
    .def dst    $t6             // block pixels, row stride
    .def stride $t7
    .def dmastat $t9            // SP_DMA_FULL / SP_DMA_BUSY polls
    // strip DMA convention (strip_addr, dma_rd, dma_wr)
    .def rowtab $sp             // in: YROW or RYROW, the three plane row addresses
    .def dmem   $t3             // in: DMEM side of the next DMA
    .def dram0  $t4             // RDRAM side of the next DMA, then the two after it
    .def dram1  $t5
    .def dram2  $a2
    .def dlen   $a1             // length word of the next DMA
    // $t0-$t5 are scratch unless a routine's header says otherwise

// ---- code ------------------------------------------------------------------------------------
    .text
    .global START
START:
    vxor    vzero, vzero, vzero
    ctc2    $zero, vco
    lqv     vmc0[0], mcol + 0x00($zero)
    lqv     vmc1[0], mcol + 0x10($zero)
    lqv     vmc2[0], mcol + 0x20($zero)
    lqv     vmc3[0], mcol + 0x30($zero)
    lqv     vmc4[0], mcol + 0x40($zero)
    lqv     vmc5[0], mcol + 0x50($zero)
    lqv     vmc6[0], mcol + 0x60($zero)
    lqv     vmc7[0], mcol + 0x70($zero)
    lqv     vk[0], kconst($zero)
    vor     vfill, vzero, vk[2]
    lw      wbase, WORK($zero)
    li      cur, WBUF + WCHUNK          // empty window just before WORK: the first
    li      wend, WBUF + WCHUNK         // ensure loads it from WORK
    addiu   wbase, wbase, -WCHUNK
    lw      $t0, WIDTH($zero)
    srl     nmb, $t0, 4
    li      mx, 0

    .def width  $t0             // strip setup: luma, then chroma width in bytes
    .def skip   $t1             // bytes skipped per DMA line, at the SKIP field (<< 20)
strip_loop:
    subu    n, nmb, mx
    slti    $t0, n, STRIP + 1
    bnez    $t0, strip_n
    nop
    li      n, STRIP
strip_n:
    sll     ystr, n, 4
    sll     cstr, n, 3
    lw      width, WIDTH($zero)
    addiu   ylen, ystr, -1              // 16 rows of 16n, skipping the rest of the line
    ori     ylen, ylen, 15 << 12
    subu    skip, width, ystr
    sll     skip, skip, 20
    or      ylen, ylen, skip
    srl     width, width, 1
    addiu   clen, cstr, -1              // 8 rows of 8n
    ori     clen, clen, 7 << 12
    subu    skip, width, cstr
    sll     skip, skip, 20
    or      clen, clen, skip
    .undef width
    .undef skip

    jal     strip_addr
    li      rowtab, RYROW               // in: the previous frame
    jal     dma_rd
    li      dmem, YBUF
    jal     dma_rd
    li      dmem, UBUF
    jal     dma_rd
    li      dmem, VBUF
    jal     dma_wait
    li      m, 0

mb_loop:
    jal     ensure
    nop
    lhu     mode, 0(cur)
    addiu   cur, cur, 2
    srl     cbp, mode, 2
    andi    mode, mode, 3
    beqz    mode, mb_next               // skip: the previous frame stays
    li      blk, 0
    xori    $t0, mode, 3
    bnez    $t0, blk_loop
    nop
    jal     motion                      // then it is inter on the moved pixels
    li      mode, 1

    .def colofs $t1             // block address terms: column (m), row half, half column
    .def rowmsk $t2
    .def rowofs $t3
    .def hcol   $t4
    .def plane  $t2             // chroma: 0 = U, 1 = V, then its offset
    .def inter  $t1             // blk_have on: mode - 2, nonzero for inter
blk_loop:
    slti    $t0, blk, 4
    beqz    $t0, blk_chroma
    sll     colofs, m, 4
    srl     rowmsk, blk, 1              // luma: YBUF + (blk >> 1) * 8 rows + m * 16 + (blk & 1) * 8
    subu    rowmsk, $zero, rowmsk       // 0 or all ones
    sll     rowofs, ystr, 3
    and     rowofs, rowofs, rowmsk
    andi    hcol, blk, 1
    sll     hcol, hcol, 3
    addu    dst, colofs, rowofs
    addu    dst, dst, hcol
    addiu   dst, dst, YBUF
    b       blk_have
    move    stride, ystr
blk_chroma:
    sll     colofs, m, 3                // chroma: UBUF / VBUF + m * 8
    addiu   plane, blk, -4              // 0 = U, 1 = V (VBUF = UBUF + 0x100)
    sll     plane, plane, 8
    addu    dst, colofs, plane
    addiu   dst, dst, UBUF
    move    stride, cstr
blk_have:
    li      $t0, 0x20                   // cbp bit of the block: 0x20 >> blk
    srlv    $t0, $t0, blk
    and     $t0, $t0, cbp
    bnez    $t0, blk_coded
    addiu   inter, mode, -2             // 0 = intra
    bnez    inter, blk_next             // inter, not coded: unchanged
    nop
    jal     fill128
    nop
    b       blk_next
    nop
blk_coded:
    bnez    inter, blk_idct             // inter predicts from the pixels in place,
    nop
    jal     fill128                     // intra from 128
    nop
blk_idct:
    jal     ensure
    nop
    sqv     vzero[0], COEF + 0x00($zero)
    sqv     vzero[0], COEF + 0x10($zero)
    sqv     vzero[0], COEF + 0x20($zero)
    sqv     vzero[0], COEF + 0x30($zero)
    sqv     vzero[0], COEF + 0x40($zero)
    sqv     vzero[0], COEF + 0x50($zero)
    sqv     vzero[0], COEF + 0x60($zero)
    sqv     vzero[0], COEF + 0x70($zero)
    .undef colofs
    .undef rowmsk
    .undef rowofs
    .undef hcol
    .undef plane
    .undef inter
    .def ncoef  $t0
    .def cidx   $t1             // byte offset of the coefficient in COEF
    .def cval   $t2             // its quantised level (dequantised in blk_rows)
    .def cidx2  $t3
    .def cval2  $t4
    lhu     ncoef, 0(cur)               // count (even, 2..64), then {offset, level}
    addiu   cur, cur, 2
scatter:                                // two per iteration (an odd count's last pair is doubled)
    lhu     cidx, 0(cur)
    lh      cval, 2(cur)
    lhu     cidx2, 4(cur)
    lh      cval2, 6(cur)
    addiu   ncoef, ncoef, -2
    addiu   cur, cur, 8                 // before the first store: a store 2 cycles after a load stalls 1
    sh      cval, COEF(cidx)
    bnez    ncoef, scatter
    sh      cval2, COEF(cidx2)
    .undef ncoef
    .undef cidx
    .undef cval
    .undef cidx2
    .undef cval2
    .def pptr   $t1             // prediction row pointer (loads), dst is the store pointer
    .def vpr0   $v27            // prediction rows 0-4 (v28-v31 are colour-phase only);
    .def vpr1   $v28            // rows 5-7 reuse T_0..T_2, dead after their pass 2
    .def vpr2   $v29
    .def vpr3   $v30
    .def vpr4   $v31
blk_rows:
    lqv     vtr3[0], STEPM + 0x30($zero)
    lqv     vrow3[0], COEF + 0x30($zero)
    lqv     vrow6[0], COEF + 0x60($zero)
    lqv     vrow2[0], COEF + 0x20($zero)
    // 8x8 IDCT as two matrix passes, then reconstruction. Instruction order comes from
    // tools/rsp_sched.mjs (region rows); logical steps:
    //   pass 1: T_i = sum_v X_v * Mc_v[i]   (vmulf + 7 vmacf, accumulator chain)
    //   pass 2: D_i = sum_u Mc_u * T_i[u]   (pixel row i)
    //   rows:   pred_i = the 8 pixels in place (128 for intra, filled before), then
    //           d = sat16(round(D_i / 8) << 7) + pred_i (VCO is clear: no carry-in),
    //           clamped to 0 .. 255 << 7 and stored back as 8 unsigned bytes.
    // Every prediction row is loaded before the first store (the scheduler keeps loads and
    // stores through dst / pptr in source order). Re-run the scheduler after any edit
    // here and check bit-exactness (demo 29 RGB self-test).
    lqv     vrow0[0], COEF + 0x00($zero)
    lqv     vtr2[0], STEPM + 0x20($zero)
    lqv     vtr0[0], STEPM + 0x00($zero)
    lqv     vtr6[0], STEPM + 0x60($zero)
    lqv     vrow5[0], COEF + 0x50($zero)
    lqv     vrow4[0], COEF + 0x40($zero)
    vmudh   vrow2, vrow2, vtr2               // dequantise: sat16(level * step)
    lqv     vtr5[0], STEPM + 0x50($zero)
    lqv     vtr1[0], STEPM + 0x10($zero)
    lqv     vrow1[0], COEF + 0x10($zero)
    vmudh   vrow6, vrow6, vtr6               // dequantise: sat16(level * step)
    vmudh   vrow0, vrow0, vtr0               // dequantise: sat16(level * step)
    lqv     vtr4[0], STEPM + 0x40($zero)
    vmudh   vrow5, vrow5, vtr5               // dequantise: sat16(level * step)
    lqv     vtr7[0], STEPM + 0x70($zero)
    lqv     vrow7[0], COEF + 0x70($zero)
    vmudh   vrow3, vrow3, vtr3               // dequantise: sat16(level * step)
    move    pptr, dst
    vmudh   vrow1, vrow1, vtr1               // dequantise: sat16(level * step)
    vmudh   vrow4, vrow4, vtr4               // dequantise: sat16(level * step)
    vmudh   vrow7, vrow7, vtr7               // dequantise: sat16(level * step)
    luv     vpr0[0], 0(pptr)
    addu    pptr, pptr, stride
    vmulf   vtr0, vrow0, vmc0[0]
    vmacf   vtr0, vrow1, vmc1[0]
    vmacf   vtr0, vrow2, vmc2[0]
    vmacf   vtr0, vrow3, vmc3[0]
    vmacf   vtr0, vrow4, vmc4[0]
    luv     vpr1[0], 0(pptr)
    vmacf   vtr0, vrow5, vmc5[0]
    vmacf   vtr0, vrow6, vmc6[0]
    addu    pptr, pptr, stride
    vmacf   vtr0, vrow7, vmc7[0]
    vmulf   vtr1, vrow0, vmc0[1]
    vmacf   vtr1, vrow1, vmc1[1]
    vmacf   vtr1, vrow2, vmc2[1]
    vmacf   vtr1, vrow3, vmc3[1]
    vmacf   vtr1, vrow4, vmc4[1]
    vmacf   vtr1, vrow5, vmc5[1]
    vmacf   vtr1, vrow6, vmc6[1]
    vmacf   vtr1, vrow7, vmc7[1]
    vmulf   vtr2, vrow0, vmc0[2]
    vmacf   vtr2, vrow1, vmc1[2]
    vmacf   vtr2, vrow2, vmc2[2]
    vmacf   vtr2, vrow3, vmc3[2]
    vmacf   vtr2, vrow4, vmc4[2]
    vmacf   vtr2, vrow5, vmc5[2]
    vmacf   vtr2, vrow6, vmc6[2]
    vmacf   vtr2, vrow7, vmc7[2]
    vmulf   vtr3, vrow0, vmc0[3]
    vmacf   vtr3, vrow1, vmc1[3]
    vmacf   vtr3, vrow2, vmc2[3]
    vmacf   vtr3, vrow3, vmc3[3]
    luv     vpr2[0], 0(pptr)
    vmacf   vtr3, vrow4, vmc4[3]
    vmacf   vtr3, vrow5, vmc5[3]
    vmacf   vtr3, vrow6, vmc6[3]
    vmacf   vtr3, vrow7, vmc7[3]
    vmulf   vtr4, vrow0, vmc0[4]
    vmacf   vtr4, vrow1, vmc1[4]
    vmacf   vtr4, vrow2, vmc2[4]
    vmacf   vtr4, vrow3, vmc3[4]
    vmacf   vtr4, vrow4, vmc4[4]
    vmacf   vtr4, vrow5, vmc5[4]
    vmacf   vtr4, vrow6, vmc6[4]
    vmacf   vtr4, vrow7, vmc7[4]
    addu    pptr, pptr, stride
    vmulf   vtr5, vrow0, vmc0[5]
    luv     vpr3[0], 0(pptr)
    vmacf   vtr5, vrow1, vmc1[5]
    vmacf   vtr5, vrow2, vmc2[5]
    vmacf   vtr5, vrow3, vmc3[5]
    addu    pptr, pptr, stride
    vmacf   vtr5, vrow4, vmc4[5]
    vmacf   vtr5, vrow5, vmc5[5]
    luv     vpr4[0], 0(pptr)
    vmacf   vtr5, vrow6, vmc6[5]
    vmacf   vtr5, vrow7, vmc7[5]
    vmulf   vtr6, vrow0, vmc0[6]
    vmacf   vtr6, vrow1, vmc1[6]
    vmacf   vtr6, vrow2, vmc2[6]
    vmacf   vtr6, vrow3, vmc3[6]
    addu    pptr, pptr, stride
    vmacf   vtr6, vrow4, vmc4[6]
    vmacf   vtr6, vrow5, vmc5[6]
    vmacf   vtr6, vrow6, vmc6[6]
    vmacf   vtr6, vrow7, vmc7[6]
    vmulf   vtr7, vrow0, vmc0[7]
    vmacf   vtr7, vrow1, vmc1[7]
    vmacf   vtr7, vrow2, vmc2[7]
    vmacf   vtr7, vrow3, vmc3[7]
    vmacf   vtr7, vrow4, vmc4[7]
    vmacf   vtr7, vrow5, vmc5[7]
    vmacf   vtr7, vrow6, vmc6[7]
    vmacf   vtr7, vrow7, vmc7[7]
    vmulf   vrow0, vmc0, vtr0[0]
    vmacf   vrow0, vmc1, vtr0[1]
    vmacf   vrow0, vmc2, vtr0[2]
    vmacf   vrow0, vmc3, vtr0[3]
    vmacf   vrow0, vmc4, vtr0[4]
    vmacf   vrow0, vmc5, vtr0[5]
    vmacf   vrow0, vmc6, vtr0[6]
    vmacf   vrow0, vmc7, vtr0[7]
    vmulf   vrow1, vmc0, vtr1[0]
    luv     vtr0[0], 0(pptr)
    vmacf   vrow1, vmc1, vtr1[1]
    vmacf   vrow1, vmc2, vtr1[2]
    vmacf   vrow1, vmc3, vtr1[3]
    vmacf   vrow1, vmc4, vtr1[4]
    vmacf   vrow1, vmc5, vtr1[5]
    vmacf   vrow1, vmc6, vtr1[6]
    vmacf   vrow1, vmc7, vtr1[7]
    vmulf   vrow0, vrow0, vk[0]               // round(p / 8)
    vmulf   vrow2, vmc0, vtr2[0]
    vmacf   vrow2, vmc1, vtr2[1]
    vmacf   vrow2, vmc2, vtr2[2]
    vmacf   vrow2, vmc3, vtr2[3]
    vmacf   vrow2, vmc4, vtr2[4]
    vmacf   vrow2, vmc5, vtr2[5]
    vmacf   vrow2, vmc6, vtr2[6]
    addu    pptr, pptr, stride
    vmacf   vrow2, vmc7, vtr2[7]
    vmulf   vrow1, vrow1, vk[0]               // round(p / 8)
    vmulf   vrow3, vmc0, vtr3[0]
    vmacf   vrow3, vmc1, vtr3[1]
    vmacf   vrow3, vmc2, vtr3[2]
    vmacf   vrow3, vmc3, vtr3[3]
    vmacf   vrow3, vmc4, vtr3[4]
    vmacf   vrow3, vmc5, vtr3[5]
    vmacf   vrow3, vmc6, vtr3[6]
    vmacf   vrow3, vmc7, vtr3[7]
    vmudh   vrow0, vrow0, vk[1]               // sat16(d << 7)
    vmulf   vrow4, vmc0, vtr4[0]
    vmacf   vrow4, vmc1, vtr4[1]
    vmacf   vrow4, vmc2, vtr4[2]
    luv     vtr1[0], 0(pptr)
    vmacf   vrow4, vmc3, vtr4[3]
    vmacf   vrow4, vmc4, vtr4[4]
    vmacf   vrow4, vmc5, vtr4[5]
    vmacf   vrow4, vmc6, vtr4[6]
    vmacf   vrow4, vmc7, vtr4[7]
    addu    pptr, pptr, stride
    vmulf   vrow5, vmc0, vtr5[0]
    vmacf   vrow5, vmc1, vtr5[1]
    vmacf   vrow5, vmc2, vtr5[2]
    vmacf   vrow5, vmc3, vtr5[3]
    vmacf   vrow5, vmc4, vtr5[4]
    vmacf   vrow5, vmc5, vtr5[5]
    vmacf   vrow5, vmc6, vtr5[6]
    luv     vtr2[0], 0(pptr)
    vmacf   vrow5, vmc7, vtr5[7]
    vadd    vrow0, vrow0, vpr0
    vmulf   vrow2, vrow2, vk[0]               // round(p / 8)
    vmulf   vrow6, vmc0, vtr6[0]
    vmacf   vrow6, vmc1, vtr6[1]
    vmacf   vrow6, vmc2, vtr6[2]
    vmacf   vrow6, vmc3, vtr6[3]
    vmacf   vrow6, vmc4, vtr6[4]
    vmacf   vrow6, vmc5, vtr6[5]
    vmacf   vrow6, vmc6, vtr6[6]
    vmacf   vrow6, vmc7, vtr6[7]
    vge     vrow0, vrow0, vzero
    vmudh   vrow1, vrow1, vk[1]               // sat16(d << 7)
    vmulf   vrow7, vmc0, vtr7[0]
    vmacf   vrow7, vmc1, vtr7[1]
    vmacf   vrow7, vmc2, vtr7[2]
    vmacf   vrow7, vmc3, vtr7[3]
    vmacf   vrow7, vmc4, vtr7[4]
    vmacf   vrow7, vmc5, vtr7[5]
    vmacf   vrow7, vmc6, vtr7[6]
    vmacf   vrow7, vmc7, vtr7[7]
    vlt     vrow0, vrow0, vk[3]
    vadd    vrow1, vrow1, vpr1
    vmulf   vrow3, vrow3, vk[0]               // round(p / 8)
    vmudh   vrow2, vrow2, vk[1]               // sat16(d << 7)
    vge     vrow1, vrow1, vzero
    vmulf   vrow7, vrow7, vk[0]               // round(p / 8)
    vlt     vrow1, vrow1, vk[3]
    vadd    vrow2, vrow2, vpr2
    vmulf   vrow5, vrow5, vk[0]               // round(p / 8)
    suv     vrow0[0], 0(dst)
    addu    dst, dst, stride
    vmudh   vrow3, vrow3, vk[1]               // sat16(d << 7)
    vmulf   vrow6, vrow6, vk[0]               // round(p / 8)
    vge     vrow2, vrow2, vzero
    suv     vrow1[0], 0(dst)
    vlt     vrow2, vrow2, vk[3]
    vadd    vrow3, vrow3, vpr3
    vmulf   vrow4, vrow4, vk[0]               // round(p / 8)
    vge     vrow3, vrow3, vzero
    addu    dst, dst, stride
    vmudh   vrow4, vrow4, vk[1]               // sat16(d << 7)
    vlt     vrow3, vrow3, vk[3]
    vadd    vrow4, vrow4, vpr4
    suv     vrow2[0], 0(dst)
    addu    dst, dst, stride
    vmudh   vrow5, vrow5, vk[1]               // sat16(d << 7)
    vmudh   vrow6, vrow6, vk[1]               // sat16(d << 7)
    suv     vrow3[0], 0(dst)
    vge     vrow4, vrow4, vzero
    vlt     vrow4, vrow4, vk[3]
    vadd    vrow5, vrow5, vtr0
    addu    dst, dst, stride
    vge     vrow5, vrow5, vzero
    suv     vrow4[0], 0(dst)
    vlt     vrow5, vrow5, vk[3]
    vadd    vrow6, vrow6, vtr1
    addu    dst, dst, stride
    vmudh   vrow7, vrow7, vk[1]               // sat16(d << 7)
    vge     vrow6, vrow6, vzero
    vlt     vrow6, vrow6, vk[3]
    suv     vrow5[0], 0(dst)
    vadd    vrow7, vrow7, vtr2
    addu    dst, dst, stride
    suv     vrow6[0], 0(dst)
    vge     vrow7, vrow7, vzero
    addu    dst, dst, stride
    vlt     vrow7, vrow7, vk[3]
    suv     vrow7[0], 0(dst)
    addu    dst, dst, stride
    .undef pptr
    .undef vpr0
    .undef vpr1
    .undef vpr2
    .undef vpr3
    .undef vpr4
blk_next:
    addiu   blk, blk, 1
    slti    $t0, blk, 6
    bnez    $t0, blk_loop
    nop
mb_next:
    addiu   m, m, 1
    bne     m, n, mb_loop
    nop

    jal     strip_addr
    li      rowtab, YROW                // out: the current frame
    jal     dma_wr
    li      dmem, YBUF
    jal     dma_wr
    li      dmem, UBUF
    jal     dma_wr
    li      dmem, VBUF

    // ---- colour conversion of the strip ----
    // The strip's work registers are free here: clen, mode, cbp, m and the DMA convention
    // registers take the roles below until strip_done.
    .def fbptr  $fp             // RDRAM: framebuffer address of the next output row pair
    .def fbstr  $t1             // FBSTRIDE (setup only)
    .def orow   $t2             // 32n: bytes of one output row (setup only)
    .def fbstep $a1             // 2 * FBSTRIDE
    .def fblen  $a3             // SP_WR_LEN word: 2 rows of 32n, skipping the rest of the line
    .def crows  $k0             // chroma rows left
    .def obuf   $k1             // RGBBUF slot being filled (4 x 0x100, round robin)
    .def yrow   $a0             // DMEM: luma row pair, chroma row of the group loop
    .def urow   $a2
    .def uptr   $t0             // group loop: U, V, luma, output of the row pair's top row
    .def vptr   $t1
    .def yptr   $t6
    .def optr   $t7
    .def y2ptr  $t2             // bottom row: luma, output
    .def o2ptr  $t3
    .def ngrp   $s6             // groups (8 chroma samples) left in the row
    lw      fbptr, FB($zero)
    beqz    fbptr, strip_done
    lw      fbstr, FBSTRIDE($zero)
    lqv     vkc0[0], kc0($zero)
    lqv     vkc1[0], kc1($zero)
    lqv     vsm0[0], smask + 0x00($zero)
    lqv     vsm1[0], smask + 0x10($zero)
    lqv     vsm2[0], smask + 0x20($zero)
    lqv     vsm3[0], smask + 0x30($zero)
    sll     orow, n, 5                  // 32n bytes per output row; DMA 2 rows
    addiu   fblen, orow, -1
    ori     fblen, fblen, 1 << 12
    subu    $t3, fbstr, orow
    sll     $t3, $t3, 20
    or      fblen, fblen, $t3
    sll     fbstep, fbstr, 1
    sll     $t3, mx, 5
    addu    fbptr, fbptr, $t3
    li      crows, 8
    li      obuf, RGBBUF
    li      yrow, YBUF
    li      urow, UBUF
c_row:
    move    uptr, urow
    addiu   vptr, urow, VBUF - UBUF
    move    yptr, yrow
    move    optr, obuf
    move    ngrp, n
    luv     ve7[0], 0(uptr)             // the first group's chroma; the loop loads and
    luv     vd7[0], 0(vptr)             // offsets the next group's in its last part
    vsub    vd7, vd7, vkc0[4]           // d7
    vsub    ve7, ve7, vkc0[4]           // e7
c_grp:                                  // 8 chroma samples = 16 x 2 pixels
    // Instruction order comes from tools/rsp_sched.mjs (region cgrp, RSPL scheduler): it
    // fills the 4-cycle vector latency and pairs scalar with vector ops. Logical steps per
    // group: expand U / V (vmudh + 3 vmadh, lane pairs), chroma terms (vmulf / vmacf pairs
    // adjacent: they share the accumulator), half 0 and half 1 channels by saturating vadd
    // of luma + term (VCO is clear: no carry-in), clamp to 0 .. 255 << 7 (vge / vlt), pack
    // R >> 10 << 10 | G >> 10 << 5 | B >> 10, << 1, | alpha, store; the next group's U / V
    // are loaded and offset inside the body. Re-run the scheduler after any edit here and
    // check bit-exactness (demo 29 RGB self-test).
    vmudh   vev0, vsm0, vd7[0]
    vmadh   vev0, vsm1, vd7[1]
    vmadh   vev0, vsm2, vd7[2]
    sll     o2ptr, n, 5
    vmadh   vev0, vsm3, vd7[3]
    vmudh   vev1, vsm0, vd7[4]
    vmadh   vev1, vsm1, vd7[5]
    vmadh   vev1, vsm2, vd7[6]
    vmadh   vev1, vsm3, vd7[7]
    vmudh   veu0, vsm0, ve7[0]
    vmadh   veu0, vsm1, ve7[1]
    addu    y2ptr, yptr, ystr
    vmadh   veu0, vsm2, ve7[2]
    vmadh   veu0, vsm3, ve7[3]
    vmudh   veu1, vsm0, ve7[4]
    luv     vyb[0], 0(y2ptr)
    vmadh   veu1, vsm1, ve7[5]
    vmadh   veu1, vsm2, ve7[6]
    vmadh   veu1, vsm3, ve7[7]
    vmulf   vrc0, vev0, vkc0[0]
    vmulf   vrc1, vev1, vkc0[0]
    vmulf   vbc0, veu0, vkc0[3]
    vmulf   vbc1, veu1, vkc0[3]
    luv     vya[0], 0(yptr)             // half 0 luma (ve7 / vd7 are dead)
    addiu   ngrp, ngrp, -1
    vmulf   vgc0, veu0, vkc0[1]
    vmacf   vgc0, vev0, vkc0[2]         // gc
    vadd    vrc0, vrc0, vev0            // rc
    vadd    vrc1, vrc1, vev1
    vadd    vbc0, vbc0, veu0            // bc
    vmulf   vgc1, veu1, vkc0[1]
    vmacf   vgc1, vev1, vkc0[2]
    vadd    vbc1, vbc1, veu1
    vadd    vra, vya, vrc0
    vadd    vga, vya, vgc0
    vadd    vba, vya, vbc0
    vadd    vrb, vyb, vrc0
    vadd    vgb, vyb, vgc0
    vadd    vbb, vyb, vbc0
    vge     vra, vra, vzero             // clamp to 0 .. 255 << 7
    luv     vya[0], 8(yptr)             // half 1 luma
    luv     vyb[0], 8(y2ptr)
    vge     vga, vga, vzero
    vge     vba, vba, vzero
    vge     vrb, vrb, vzero
    vge     vgb, vgb, vzero
    addiu   yptr, yptr, 16
    vge     vbb, vbb, vzero
    vadd    vrc0, vya, vrc1
    vadd    vgc0, vya, vgc1
    vadd    vbc0, vya, vbc1
    vadd    vrc1, vyb, vrc1
    vadd    vgc1, vyb, vgc1
    vadd    vbc1, vyb, vbc1
    vlt     vra, vra, vkc0[5]
    vlt     vga, vga, vkc0[5]
    vlt     vba, vba, vkc0[5]
    vlt     vrb, vrb, vkc0[5]
    vlt     vgb, vgb, vkc0[5]
    luv     ve7[0], 8(uptr)             // next group's chroma (past the row's end on the
    vmudm   vga, vga, vkc1[0]
    vmudm   vba, vba, vkc1[1]
    luv     vd7[0], 8(vptr)             // last group: a harmless DMEM read)
    vlt     vbb, vbb, vkc0[5]
    vge     vrc0, vrc0, vzero
    vand    vga, vga, vkc1[3]
    vand    vra, vra, vkc1[2]
    addiu   vptr, vptr, 8
    vmudm   vbb, vbb, vkc1[1]
    vge     vgc0, vgc0, vzero
    vge     vbc0, vbc0, vzero
    vge     vrc1, vrc1, vzero
    vge     vgc1, vgc1, vzero
    vge     vbc1, vbc1, vzero
    vlt     vrc0, vrc0, vkc0[5]
    vlt     vgc0, vgc0, vkc0[5]
    vmudm   vgb, vgb, vkc1[0]
    vand    vrb, vrb, vkc1[2]
    vlt     vbc0, vbc0, vkc0[5]
    vand    vrc0, vrc0, vkc1[2]
    vlt     vrc1, vrc1, vkc0[5]
    vlt     vgc1, vgc1, vkc0[5]
    vlt     vbc1, vbc1, vkc0[5]
    vand    vgb, vgb, vkc1[3]
    addu    o2ptr, optr, o2ptr
    vor     vrb, vrb, vbb
    vor     vra, vra, vba
    vmudm   vbc0, vbc0, vkc1[1]
    vmudm   vbc1, vbc1, vkc1[1]
    vmudm   vgc0, vgc0, vkc1[0]
    vand    vrc1, vrc1, vkc1[2]
    vmudm   vgc1, vgc1, vkc1[0]
    vor     vrc0, vrc0, vbc0
    vand    vgc0, vgc0, vkc1[3]
    vor     vra, vra, vga
    vor     vrb, vrb, vgb
    vor     vrc1, vrc1, vbc1
    vand    vgc1, vgc1, vkc1[3]
    vor     vrc0, vrc0, vgc0
    vmudn   vra, vra, vkc1[5]           // << 1 (unsigned: up to 0xFFFE)
    vsub    vd7, vd7, vkc0[4]           // next group's d7, e7
    vor     vrc1, vrc1, vgc1
    addiu   uptr, uptr, 8
    vmudn   vrc0, vrc0, vkc1[5]
    vmudn   vrb, vrb, vkc1[5]
    vor     vra, vra, vkc1[4]           // alpha
    vmudn   vrc1, vrc1, vkc1[5]
    vor     vrc0, vrc0, vkc1[4]
    vor     vrb, vrb, vkc1[4]
    vsub    ve7, ve7, vkc0[4]
    sqv     vra[0], 0(optr)
    addiu   optr, optr, 32
    vor     vrc1, vrc1, vkc1[4]
    sqv     vrc0[0], -16(optr)
    sqv     vrb[0], 0(o2ptr)
    bnez    ngrp, c_grp
    sqv     vrc1[0], 16(o2ptr)
c_dma:                                  // the buffer refilled next was queued 4 DMAs ago:
    mfc0    dmastat, SP_DMA_FULL        // done once the queue has room
    bnez    dmastat, c_dma
    nop
    mtc0    obuf, SP_MEM_ADDR
    mtc0    fbptr, SP_DRAM_ADDR
    mtc0    fblen, SP_WR_LEN
    addu    fbptr, fbptr, fbstep
    addiu   obuf, obuf, 0x100
    li      $t2, RGBBUF + 0x400
    bne     obuf, $t2, c_next
    sll     $t2, ystr, 1                // luma advances two rows
    li      obuf, RGBBUF
c_next:
    addu    yrow, yrow, $t2
    addu    urow, urow, cstr
    addiu   crows, crows, -1
    bnez    crows, c_row
    nop
    .undef fbptr
    .undef fbstr
    .undef orow
    .undef fbstep
    .undef fblen
    .undef crows
    .undef obuf
    .undef yrow
    .undef urow
    .undef uptr
    .undef vptr
    .undef yptr
    .undef optr
    .undef y2ptr
    .undef o2ptr
    .undef ngrp
strip_done:
    addu    mx, mx, n
    bne     mx, nmb, strip_loop
    nop
    jal     dma_wait
    nop
    break

// RDRAM addresses of the strip in the planes whose row addresses are at rowtab (YROW or
// RYROW): dram0 Y, dram1 U, dram2 V, and dlen = ylen. Then dma_rd / dma_wr take them in
// that order (each call shifts: Y with ylen, then U and V with clen).
// Clobbers $t0.
strip_addr:
    lw      dram0, 0(rowtab)
    sll     $t0, mx, 4
    addu    dram0, dram0, $t0
    lw      dram1, 4(rowtab)
    sll     $t0, mx, 3
    addu    dram1, dram1, $t0
    lw      dram2, 8(rowtab)
    addu    dram2, dram2, $t0
    move    dlen, ylen
    jr      $ra
    nop

// DMEM dmem <-> RDRAM dram0 with length word dlen, then shift
// (dram0 <- dram1 <- dram2, dlen <- clen). Waits only for room in the DMA queue.
dma_rd:
    mfc0    dmastat, SP_DMA_FULL
    bnez    dmastat, dma_rd
    nop
    mtc0    dmem, SP_MEM_ADDR
    mtc0    dram0, SP_DRAM_ADDR
    b       dma_shift
    mtc0    dlen, SP_RD_LEN
dma_wr:
    mfc0    dmastat, SP_DMA_FULL
    bnez    dmastat, dma_wr
    nop
    mtc0    dmem, SP_MEM_ADDR
    mtc0    dram0, SP_DRAM_ADDR
    mtc0    dlen, SP_WR_LEN
dma_shift:
    move    dram0, dram1
    move    dram1, dram2
    jr      $ra
    move    dlen, clen

// Waits until every queued DMA is done.
dma_wait:
    mfc0    dmastat, SP_DMA_BUSY
    bnez    dmastat, dma_wait
    nop
    jr      $ra
    nop

// Guarantees WNEED bytes of work list at cur (reloads the window from cur's RDRAM address,
// rounded down to 8 bytes, and waits for it). Clobbers $t0-$t3.
    .def wrd    $t1             // RDRAM address of cur
    .def walign $t2             // its misalignment, the offset of cur in the new window
ensure:
    addiu   $t0, cur, WNEED
    sltu    $t0, wend, $t0
    beqz    $t0, ensure_ok
    addiu   wrd, cur, -WBUF
    addu    wrd, wrd, wbase
    andi    walign, wrd, 7
    subu    wbase, wrd, walign
    addiu   cur, walign, WBUF
    li      wend, WBUF + WCHUNK
ensure_dma:
    mfc0    dmastat, SP_DMA_FULL
    bnez    dmastat, ensure_dma
    li      $t3, WBUF
    mtc0    $t3, SP_MEM_ADDR
    mtc0    wbase, SP_DRAM_ADDR
    li      $t3, WCHUNK - 1
    mtc0    $t3, SP_RD_LEN
ensure_wait:
    mfc0    dmastat, SP_DMA_BUSY
    bnez    dmastat, ensure_wait
    nop
ensure_ok:
    jr      $ra
    nop
    .undef wrd
    .undef walign

// Motion macroblock m: reads the two source offsets at cur, DMAs the aligned windows and
// copies (or interpolates, at half-pel) the 16x16 luma and 8x8 U / V source blocks over the
// strip's pixels. Clobbers $t0-$t4, $a0, $a1, $at, $v0, $v1 and $v1-$v13.
    .def mret   $at             // return address (motion calls mc_dma)
    .def yfr    $v1             // fractions x << 1 | y of the luma and chroma vectors
    .def cfr    $v0
    .def msrc   $t0             // mc_dma: RDRAM source, DMEM destination, length word
    .def mdst   $t4
    .def mlen   $t3
    .def coff   $t1             // chroma source offset (from RUBASE / RVBASE)
    .def mwidth $t2             // luma, then chroma width in bytes
    .def ywin   $a0             // offset of the source block in its aligned window: luma,
    .def cwin   $a1             // chroma (the same for U and V)
    .def mrow   $v1
    .def mrow2  $v2             // copy loops: a second row in flight (luma odd row, chroma V)
motion:
    move    mret, $ra
    lw      msrc, 0(cur)                // luma offset (cur is only 2-aligned: DMEM allows it)
    lw      coff, 4(cur)                // chroma offset
    addiu   cur, cur, 8
    srl     yfr, msrc, 30
    srl     cfr, coff, 30
    sll     msrc, msrc, 2
    srl     msrc, msrc, 2
    sll     coff, coff, 2
    srl     coff, coff, 2
    lw      mwidth, WIDTH($zero)
    lw      mlen, RYBASE($zero)
    addu    msrc, msrc, mlen
    andi    ywin, msrc, 7
    subu    msrc, msrc, ywin
    addiu   mlen, mwidth, -24           // 16 rows of 24 (17 at half-pel y), skipping the
    sll     mlen, mlen, 20              // rest of the line
    ori     mlen, mlen, (15 << 12) + 23
    andi    mdst, yfr, 1
    sll     mdst, mdst, 12
    addu    mlen, mlen, mdst
    li      mdst, MCY
    jal     mc_dma
    nop
    lw      mlen, RUBASE($zero)
    addu    msrc, coff, mlen
    andi    cwin, msrc, 7
    subu    msrc, msrc, cwin
    srl     mwidth, mwidth, 1
    addiu   mlen, mwidth, -16           // 8 rows of 16 (9)
    sll     mlen, mlen, 20
    ori     mlen, mlen, (7 << 12) + 15
    andi    mdst, cfr, 1
    sll     mdst, mdst, 12
    addu    mlen, mlen, mdst
    jal     mc_dma
    li      mdst, MCU
    lw      mdst, RVBASE($zero)
    addu    msrc, coff, mdst
    subu    msrc, msrc, cwin
    jal     mc_dma
    li      mdst, MCV
    .undef mwidth
    .def mout   $t2             // copy loops: strip destination, window source, rows left
    .def min    $t0
    .def mcnt   $t4
    .def min2   $t1             // luma copy: the odd row's source (lqv offsets are 16-byte units)
    .def mout2  $t3             // luma copy: the odd row's destination
mc_wait:
    mfc0    dmastat, SP_DMA_BUSY
    bnez    dmastat, mc_wait
    sll     mout, m, 4
    addiu   mout, mout, YBUF            // luma rows -> YBUF + 16m, stride ystr
    addiu   min, ywin, MCY
    bnez    yfr, mc_yi
    li      mcnt, 8
mc_y:                                   // two rows per pass, independent registers
    addiu   min2, min, 24
    lqv     mrow[0], 0(min)             // 16 bytes from any address: lqv + lrv
    lrv     mrow[0], 16(min)
    lqv     mrow2[0], 0(min2)
    lrv     mrow2[0], 16(min2)
    addiu   mcnt, mcnt, -1
    addu    mout2, mout, ystr
    sqv     mrow[0], 0(mout)
    sqv     mrow2[0], 0(mout2)
    addiu   min, min, 48
    bnez    mcnt, mc_y
    addu    mout, mout2, ystr
mc_cs:
    sll     mout, m, 3
    addiu   mout, mout, UBUF            // chroma rows -> UBUF / VBUF + 8m, stride cstr
    addiu   min, cwin, MCU
    bnez    cfr, mc_ci
    li      mcnt, 8
mc_c:                                  // U and V rows in independent registers
    lqv     mrow[0], 0(min)
    lqv     mrow2[0], MCV - MCU(min)
    lrv     mrow[0], 16(min)
    lrv     mrow2[0], MCV - MCU + 16(min)
    addiu   mcnt, mcnt, -1
    addiu   min, min, 16
    sdv     mrow[0], 0(mout)
    sdv     mrow2[0], VBUF - UBUF(mout)
    bnez    mcnt, mc_c
    addu    mout, mout, cstr
    jr      mret
    nop

    // Half-pel: rows r and r + 1, each as a (x) and b (x + 1), 8 lanes << 7 per half;
    // out = vmulf a * wa + vmacf b * wb, c * wc, d * wd, 0x4000 * 128 (round). Two rows per
    // pass so the next row's loads land in the registers the previous one is done with.
    // A single fraction takes the two-term loops: x (a, b of each row) or y (a of rows r and
    // r + 1, no copy one byte later).
    .def mscr   $t3             // MCS
    .def min1   $t1             // min + 1
    .def vt0    $v1             // a row from any address, and one byte later
    .def vt1    $v2
    .def vpa0   $v3             // row r: a halves, b halves
    .def vpa1   $v4
    .def vpb0   $v5
    .def vpb1   $v6
    .def vpc0   $v7             // row r + 1
    .def vpc1   $v8
    .def vpd0   $v9
    .def vpd1   $v10
    .def vo0    $v11
    .def vo1    $v12
    .def vw     $v13            // the case's weights
    .macro MC_ROW a0, a1, b0, b1               // row at min, aligned via MCS
    lqv     vt0[0], 0(min)
    lrv     vt0[0], 16(min)
    lqv     vt1[0], 0(min1)
    lrv     vt1[0], 16(min1)
    sqv     vt0[0], 0(mscr)
    sqv     vt1[0], 16(mscr)
    luv     \a0[0], 0(mscr)
    luv     \a1[0], 8(mscr)
    luv     \b0[0], 16(mscr)
    luv     \b1[0], 24(mscr)
    .endm
    .macro MC_MIX out, a, b, c, d
    vmulf   \out, \a, vw[0]
    vmacf   \out, \b, vw[1]
    vmacf   \out, \c, vw[2]
    vmacf   \out, \d, vw[3]
    vmacf   \out, vfill, vk[1]
    .endm
    .macro MC_ROWA a0, a1                      // row at min only
    lqv     vt0[0], 0(min)
    lrv     vt0[0], 16(min)
    sqv     vt0[0], 0(mscr)
    luv     \a0[0], 0(mscr)
    luv     \a1[0], 8(mscr)
    .endm
    .macro MC_MIX2 out, a, b                   // two terms, 0x4000 each
    vmulf   \out, \a, vw[0]
    vmacf   \out, \b, vw[0]
    vmacf   \out, vfill, vk[1]
    .endm
mc_yi:
    sll     mscr, yfr, 4
    lqv     vw[0], mcw - 16(mscr)
    addiu   mscr, yfr, -2
    bltz    mscr, mc_yv                 // 1: y only
    addiu   min1, min, 1
    beqz    mscr, mc_yh                 // 2: x only
    li      mscr, MCS
    MC_ROW  vpa0, vpa1, vpb0, vpb1      // 3: both
mc_yil:
    addiu   min, min, 24
    addiu   min1, min1, 24
    MC_ROW  vpc0, vpc1, vpd0, vpd1
    MC_MIX  vo0, vpa0, vpb0, vpc0, vpd0
    MC_MIX  vo1, vpa1, vpb1, vpc1, vpd1
    addiu   min, min, 24
    addiu   min1, min1, 24
    suv     vo0[0], 0(mout)
    suv     vo1[0], 8(mout)
    addu    mout, mout, ystr
    MC_ROW  vpa0, vpa1, vpb0, vpb1
    MC_MIX  vo0, vpc0, vpd0, vpa0, vpb0
    MC_MIX  vo1, vpc1, vpd1, vpa1, vpb1
    addiu   mcnt, mcnt, -1
    suv     vo0[0], 0(mout)
    suv     vo1[0], 8(mout)
    bnez    mcnt, mc_yil
    addu    mout, mout, ystr
    b       mc_cs
    nop
mc_yh:                                  // x only: rows independent, two per pass
    MC_ROW  vpa0, vpa1, vpb0, vpb1
    addiu   min, min, 24
    addiu   min1, min1, 24
    MC_MIX2 vo0, vpa0, vpb0
    MC_MIX2 vo1, vpa1, vpb1
    MC_ROW  vpc0, vpc1, vpd0, vpd1
    addiu   min, min, 24
    addiu   min1, min1, 24
    suv     vo0[0], 0(mout)
    suv     vo1[0], 8(mout)
    addu    mout, mout, ystr
    MC_MIX2 vo0, vpc0, vpd0
    MC_MIX2 vo1, vpc1, vpd1
    addiu   mcnt, mcnt, -1
    suv     vo0[0], 0(mout)
    suv     vo1[0], 8(mout)
    bnez    mcnt, mc_yh
    addu    mout, mout, ystr
    b       mc_cs
    nop
mc_yv:                                  // y only: rows r and r + 1 at x
    li      mscr, MCS
    MC_ROWA vpa0, vpa1
mc_yvl:
    addiu   min, min, 24
    MC_ROWA vpc0, vpc1
    MC_MIX2 vo0, vpa0, vpc0
    MC_MIX2 vo1, vpa1, vpc1
    addiu   min, min, 24
    suv     vo0[0], 0(mout)
    suv     vo1[0], 8(mout)
    addu    mout, mout, ystr
    MC_ROWA vpa0, vpa1
    MC_MIX2 vo0, vpc0, vpa0
    MC_MIX2 vo1, vpc1, vpa1
    addiu   mcnt, mcnt, -1
    suv     vo0[0], 0(mout)
    suv     vo1[0], 8(mout)
    bnez    mcnt, mc_yvl
    addu    mout, mout, ystr
    b       mc_cs
    nop

    // Chroma: U and V rows of 8, a / b of U then of V through MCS.
    .def vua    $v3             // row r: U a, U b, V a, V b
    .def vub    $v4
    .def vva    $v5
    .def vvb    $v6
    .def vuc    $v7             // row r + 1
    .def vud    $v8
    .def vvc    $v9
    .def vvd    $v10
    .macro MC_CROW ua, ub, va, vb
    lqv     vt0[0], 0(min)
    lrv     vt0[0], 16(min)
    lqv     vt1[0], 0(min1)
    lrv     vt1[0], 16(min1)
    sqv     vt0[0], 0(mscr)
    sqv     vt1[0], 16(mscr)
    lqv     vt0[0], MCV - MCU(min)
    lrv     vt0[0], MCV - MCU + 16(min)
    lqv     vt1[0], MCV - MCU(min1)
    lrv     vt1[0], MCV - MCU + 16(min1)
    sqv     vt0[0], 32(mscr)
    sqv     vt1[0], 48(mscr)
    luv     \ua[0], 0(mscr)
    luv     \ub[0], 16(mscr)
    luv     \va[0], 32(mscr)
    luv     \vb[0], 48(mscr)
    .endm
    .macro MC_CROWA ua, va                     // U and V rows at min only
    lqv     vt0[0], 0(min)
    lrv     vt0[0], 16(min)
    lqv     vt1[0], MCV - MCU(min)
    lrv     vt1[0], MCV - MCU + 16(min)
    sqv     vt0[0], 0(mscr)
    sqv     vt1[0], 16(mscr)
    luv     \ua[0], 0(mscr)
    luv     \va[0], 16(mscr)
    .endm
mc_ci:
    sll     mscr, cfr, 4
    lqv     vw[0], mcw - 16(mscr)
    addiu   mscr, cfr, -2
    bltz    mscr, mc_cv                 // 1: y only
    addiu   min1, min, 1
    beqz    mscr, mc_ch                 // 2: x only (8 passes of one row)
    li      mscr, MCS
    li      mcnt, 4                     // 3: both
    MC_CROW vua, vub, vva, vvb
mc_cil:
    addiu   min, min, 16
    addiu   min1, min1, 16
    MC_CROW vuc, vud, vvc, vvd
    MC_MIX  vo0, vua, vub, vuc, vud
    MC_MIX  vo1, vva, vvb, vvc, vvd
    addiu   min, min, 16
    addiu   min1, min1, 16
    suv     vo0[0], 0(mout)
    suv     vo1[0], VBUF - UBUF(mout)
    addu    mout, mout, cstr
    MC_CROW vua, vub, vva, vvb
    MC_MIX  vo0, vuc, vud, vua, vub
    MC_MIX  vo1, vvc, vvd, vva, vvb
    addiu   mcnt, mcnt, -1
    suv     vo0[0], 0(mout)
    suv     vo1[0], VBUF - UBUF(mout)
    bnez    mcnt, mc_cil
    addu    mout, mout, cstr
    jr      mret
    nop
mc_ch:                                  // x only: one row of U and V per pass
    MC_CROW vua, vub, vva, vvb
    addiu   min, min, 16
    addiu   min1, min1, 16
    MC_MIX2 vo0, vua, vub
    MC_MIX2 vo1, vva, vvb
    addiu   mcnt, mcnt, -1
    suv     vo0[0], 0(mout)
    suv     vo1[0], VBUF - UBUF(mout)
    bnez    mcnt, mc_ch
    addu    mout, mout, cstr
    jr      mret
    nop
mc_cv:                                  // y only: rows r and r + 1 at x
    li      mscr, MCS
    li      mcnt, 4
    MC_CROWA vua, vva
mc_cvl:
    addiu   min, min, 16
    MC_CROWA vuc, vvc
    MC_MIX2 vo0, vua, vuc
    MC_MIX2 vo1, vva, vvc
    addiu   min, min, 16
    suv     vo0[0], 0(mout)
    suv     vo1[0], VBUF - UBUF(mout)
    addu    mout, mout, cstr
    MC_CROWA vua, vva
    MC_MIX2 vo0, vuc, vua
    MC_MIX2 vo1, vvc, vva
    addiu   mcnt, mcnt, -1
    suv     vo0[0], 0(mout)
    suv     vo1[0], VBUF - UBUF(mout)
    bnez    mcnt, mc_cvl
    addu    mout, mout, cstr
    jr      mret
    nop
    .undef mscr
    .undef min1
    .undef vt0
    .undef vt1
    .undef vpa0
    .undef vpa1
    .undef vpb0
    .undef vpb1
    .undef vpc0
    .undef vpc1
    .undef vpd0
    .undef vpd1
    .undef vo0
    .undef vo1
    .undef vw
    .undef vua
    .undef vub
    .undef vva
    .undef vvb
    .undef vuc
    .undef vud
    .undef vvc
    .undef vvd
    .undef yfr
    .undef cfr
    .undef mout
    .undef min
    .undef mcnt
    .undef min2
    .undef mout2

// DMEM mdst <- RDRAM msrc, length word mlen. Waits only for room in the DMA queue.
mc_dma:
    mfc0    dmastat, SP_DMA_FULL
    bnez    dmastat, mc_dma
    nop
    mtc0    mdst, SP_MEM_ADDR
    mtc0    msrc, SP_DRAM_ADDR
    jr      $ra
    mtc0    mlen, SP_RD_LEN
    .undef mret
    .undef msrc
    .undef mdst
    .undef mlen
    .undef coff
    .undef ywin
    .undef cwin
    .undef mrow

// 8 rows of 128 at dst (keeps dst / stride). Clobbers $t4, $t5.
    .def frow   $t5
    .def fcnt   $t4
fill128:
    move    frow, dst
    li      fcnt, 8
fill_row:
    suv     vfill[0], 0(frow)
    addiu   fcnt, fcnt, -1
    bnez    fcnt, fill_row
    addu    frow, frow, stride
    jr      $ra
    nop
    .undef frow
    .undef fcnt
