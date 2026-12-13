// ---- effects bus ------------------------------------------------------------------------------
// FX record of an AUDIO list (k64_kgfx_reverb, include/k64/reverb.h): out += effect(aux) for
// the block's frames (multiple of 8), in chunks of up to 64 frames. Same clobbers as AUDIO.
// Every first-order filter s = a * s_prev + (1 - a) * u (low-pass, echo feedback, comb
// damping) runs 8 samples at a time as a matrix product (fx_iir), so a feedback that is serial
// per sample costs 11 vector ops per 8 samples; the delay lines are longer than a chunk, so
// each one is read, rewritten and written back once per chunk. docs/AUDIO.md "Effects bus".
    .equ FX_COEF,  FXP + 16         // room, efb, ewet, wet, 0x4000, 0, RDRAM address of FXP
    .equ FX_STATE, FXP + 32         // lp, ef, comb filters 0-3 (written back)
    .equ FX_LINES, FXP + 48         // {base, length, position} x 10: comb 0-3, all-pass 0-3
                                    // (0-1 left, 2-3 right), echo read, echo write (bytes)
    .equ FX_MLP,   FXP + 128        // filter matrices: 9 x 8 s16 (columns u0..u7, s_prev)
    .equ FX_MECHO, FXP + 272
    .equ FX_MCOMB, FXP + 416
    .equ FXA,      0x330            // aux chunk, comb filter output, then out chunk (64 x 4 B)
    .equ FXX,      0x430            // x = (aux L + aux R) / 2, low-passed (64 x 2 B)
    .equ FXE,      0x4B0            // echo line read
    .equ FXF,      0x530            // filter output (echo feedback, comb damping), echo write
    .equ FXL,      0x5B0            // left: comb sum, then all-passes
    .equ FXR,      0x630            // right (FXL + 0x80)
    .equ FXB,      0x6B0            // delay line chunk
    .equ FXT,      0x730            // 32 B: one out group, interleaved
    .assert FXT + 32 <= SEGBUF && FXP + FXP_SIZE <= FXA, "fx DMEM layout"
    .def fM0    $v2                 // filter matrix columns
    .def fM1    $v3
    .def fM2    $v4
    .def fM3    $v5
    .def fM4    $v6
    .def fM5    $v7
    .def fM6    $v8
    .def fM7    $v9
    .def fM8    $v10
    .def fU     $v11
    .def fP     $v12                // filter output, s_prev in lane 7
    .def fT     $v13
    .def fC     $v14                // FX_COEF
    .def fA     $v15
    .def fB     $v16
    .def fH     $v17                // 0x8000
    .def fO     $v18
    .def fQ     $v19
    .def fS     $v20                // lane 0: comb sign for the right sum
    .def frem   $s4                 // frames left
    .def fn     $s5                 // chunk: mono bytes (frames x 2)
    .def fflg   $s6                 // 1 low-pass, 2 echo, 4 reverb
    .def faux   $s7                 // next aux chunk (RDRAM)
    .def fout   $k0                 // next out chunk (RDRAM)
    .def fd     $k1                 // fx_dma: line descriptor
    .def fm     $gp                 // fx_dma: DMEM buffer
    .def fw     $fp                 // fx_dma: 1 write (else read, waited), 2 advance
    .def fsg    $t8                 // comb sign (+-1), then the all-pass chain buffer
    .def fia    $t6                 // fx_iir: input
    .def fio    $t7                 // fx_iir: output
    .overlay fx, OVL_SLOT
fx_main:
    lqv     fC[0], FX_COEF($zero)
    vor     fH, vzero, vconst[6]
    vsubc   fT, vzero, vzero            // clear VCO for vadd / vsub
    lw      faux, FXP + 4($zero)
    lw      fout, FXP + 8($zero)
    lhu     frem, FXP + 12($zero)
    lhu     fflg, FXP + 14($zero)
fx_chunk:
    sltiu   $t0, frem, 64
    beqz    $t0, fx_n
    li      fn, 128
    sll     fn, frem, 1
fx_n:
    move    dram, faux
    li      dmem, FXA
    sll     dlen, fn, 1
    jal     dma_read
    addiu   dlen, dlen, -1
    sll     $t0, fn, 1
    addu    faux, faux, $t0
    // x = (L + R) >> 1: 4 frames per vector, [0q] / [1q] = L / R in both lanes of a frame
    li      $t1, FXA
    li      $t2, FXX
    addu    $t3, $t2, fn
fx_mono:
    lqv     fA[0], 0($t1)
    vmudn   fT, fH, fA[0q]
    vmadn   fT, fH, fA[1q]
    vmadm   fT, vzero, vzero[0]
    ssv     fT[0], 0($t2)
    ssv     fT[4], 2($t2)
    ssv     fT[8], 4($t2)
    ssv     fT[12], 6($t2)
    addiu   $t2, $t2, 8
    bne     $t2, $t3, fx_mono
    addiu   $t1, $t1, 16
    andi    $t0, fflg, 1
    beqz    $t0, fx_nolp
    li      fia, FXX
    li      $t0, FX_MLP
    li      $t1, FX_STATE + 0
    jal     fx_iir
    move    fio, fia
fx_nolp:
    andi    $t0, fflg, 2
    beqz    $t0, fx_noecho
    li      fd, FX_LINES + 64
    li      fm, FXE
    jal     fx_dma                      // e = the line at the read position
    li      fw, 2
    li      $t0, FX_MECHO
    li      $t1, FX_STATE + 2
    li      fia, FXE
    jal     fx_iir                      // echo feedback filter
    li      fio, FXF
    li      $t1, FXX
    li      $t2, FXF
    addu    $t3, $t2, fn
fx_ew:                                  // line = x + ef * efb
    lqv     fU[0], 0($t1)
    lqv     fA[0], 0($t2)
    vmudh   fT, fU, vconst[1]
    vmacf   fT, fA, fC[1]
    sqv     fT[0], 0($t2)
    addiu   $t2, $t2, 16
    bne     $t2, $t3, fx_ew
    addiu   $t1, $t1, 16
    li      fd, FX_LINES + 72
    li      fm, FXF
    jal     fx_dma
    li      fw, 3
fx_noecho:
    andi    $t0, fflg, 4
    beqz    $t0, fx_out
    li      $t1, FXL
    addu    $t2, $t1, fn
fx_zero:
    sqv     vzero[0], 0($t1)
    addiu   $t1, $t1, 16
    bne     $t1, $t2, fx_zero
    sqv     vzero[0], 0x80 - 16($t1)
    li      fd, FX_LINES
    li      fsg, 1
fx_comb:                                // y = line; cf = damp(y); line = x / 4 + cf * room
    li      fm, FXB
    jal     fx_dma
    li      fw, 0
    li      $t0, FX_MCOMB
    srl     $t1, fd, 2
    addiu   $t1, $t1, FX_STATE + 4 - FX_LINES / 4
    li      fia, FXB
    jal     fx_iir
    li      fio, FXA                    // (FXF: the echo write may still be reading it)
    mtc2    fsg, fS[0]
    li      $t1, FXX
    li      $t2, FXA
    li      $t3, FXB
    li      $t4, FXL
    addu    $t5, $t3, fn
fx_cg:
    lqv     fU[0], 0($t1)
    lqv     fA[0], 0($t2)
    lqv     fB[0], 0($t3)
    lqv     fO[0], 0($t4)
    lqv     fQ[0], 0x80($t4)
    vmudm   fT, fU, fC[4]
    vmacf   fT, fA, fC[0]
    vadd    fO, fO, fB                  // left += y
    vmudh   fA, fQ, vconst[1]
    vmadh   fQ, fB, fS[0]               // right += +-y
    sqv     fT[0], 0($t3)
    sqv     fO[0], 0($t4)
    sqv     fQ[0], 0x80($t4)
    addiu   $t1, $t1, 16
    addiu   $t2, $t2, 16
    addiu   $t3, $t3, 16
    bne     $t3, $t5, fx_cg
    addiu   $t4, $t4, 16
    li      fm, FXB
    jal     fx_dma
    li      fw, 3
    subu    fsg, $zero, fsg
    addiu   fd, fd, 8
    li      $t0, FX_LINES + 32
    bne     fd, $t0, fx_comb
    nop
    li      fsg, FXL                    // the all-pass chain buffer: left, then right
fx_ap:                                  // b = line; line = v + b / 2; v = b - v
    li      fm, FXB
    jal     fx_dma
    li      fw, 0
    li      $t1, FXB
    move    $t2, fsg
    addu    $t3, $t1, fn
fx_apg:
    lqv     fB[0], 0($t1)
    lqv     fU[0], 0($t2)
    vmudh   fT, fU, vconst[1]
    vmadm   fT, fB, fH
    vsub    fU, fB, fU
    sqv     fT[0], 0($t1)
    sqv     fU[0], 0($t2)
    addiu   $t1, $t1, 16
    bne     $t1, $t3, fx_apg
    addiu   $t2, $t2, 16
    li      fm, FXB
    jal     fx_dma
    li      fw, 3
    addiu   fd, fd, 8
    li      $t0, FX_LINES + 48
    bne     fd, $t0, fx_ap_r
    li      $t0, FX_LINES + 64
    li      fsg, FXR
fx_ap_r:
    bne     fd, $t0, fx_ap
    nop
    // out L += e * ewet + left * wet / 2, out R += e * ewet + right * wet / 2 (the stages
    // that are off have a zero coefficient)
fx_out:
    move    dram, fout
    li      dmem, FXA
    sll     dlen, fn, 1
    jal     dma_read
    addiu   dlen, dlen, -1
    li      $t1, FXE
    li      $t2, FXL
    li      $t3, FXA
    addu    $t4, $t1, fn
    li      $t5, FXT
fx_og:
    lqv     fA[0], 0($t1)
    lqv     fB[0], 0($t2)
    lqv     fU[0], 0x80($t2)
    vmudh   fT, vzero, vzero
    vmacf   fT, fA, fC[2]
    vmadm   fO, fB, fC[3]
    vmudh   fT, vzero, vzero
    vmacf   fT, fA, fC[2]
    vmadm   fQ, fU, fC[3]
    ssv     fO[0], 0($t5)
    ssv     fQ[0], 2($t5)
    ssv     fO[2], 4($t5)
    ssv     fQ[2], 6($t5)
    ssv     fO[4], 8($t5)
    ssv     fQ[4], 10($t5)
    ssv     fO[6], 12($t5)
    ssv     fQ[6], 14($t5)
    ssv     fO[8], 16($t5)
    ssv     fQ[8], 18($t5)
    ssv     fO[10], 20($t5)
    ssv     fQ[10], 22($t5)
    ssv     fO[12], 24($t5)
    ssv     fQ[12], 26($t5)
    ssv     fO[14], 28($t5)
    ssv     fQ[14], 30($t5)
    lqv     fA[0], 0($t5)
    lqv     fB[0], 16($t5)
    lqv     fO[0], 0($t3)
    lqv     fQ[0], 16($t3)
    vadd    fO, fO, fA
    vadd    fQ, fQ, fB
    addiu   $t1, $t1, 16
    addiu   $t2, $t2, 16
    sqv     fO[0], 0($t3)
    sqv     fQ[0], 16($t3)
    bne     $t1, $t4, fx_og
    addiu   $t3, $t3, 32
fx_wr_full:
    mfc0    $t0, SP_DMA_FULL
    bnez    $t0, fx_wr_full
    sll     dlen, fn, 1
    li      $t0, FXA
    mtc0    $t0, SP_MEM_ADDR
    mtc0    fout, SP_DRAM_ADDR
    addiu   dlen, dlen, -1
    mtc0    dlen, SP_WR_LEN
    addiu   fout, fout, 1
    addu    fout, fout, dlen
    srl     $t0, fn, 1
    subu    frem, frem, $t0
    bnez    frem, fx_chunk
    nop
    // state and line positions back to RDRAM
    lw      dram, FXP + 28($zero)
    li      dmem, FX_STATE
    li      dlen, 95
    addiu   dram, dram, 32
fx_st_full:
    mfc0    $t0, SP_DMA_FULL
    bnez    $t0, fx_st_full
    nop
    mtc0    dmem, SP_MEM_ADDR
    mtc0    dram, SP_DRAM_ADDR
    jal     dma_wait
    mtc0    dlen, SP_WR_LEN
    jal     load_viewport
    li      mtxdirty, 1
    j       cmd_next
    nop

// Filter over fn bytes, 8 samples per pass: P = u + sum_j M_j * u[j] + M_8 * s_prev (Q15, the
// accumulator rounds down once). $t0 = matrix, $t1 = state (s16, updated), fia / fio = input /
// output (may be equal). Clobbers $t2.
fx_iir:
    lqv     fM0[0], 0x00($t0)
    lqv     fM1[0], 0x10($t0)
    lqv     fM2[0], 0x20($t0)
    lqv     fM3[0], 0x30($t0)
    lqv     fM4[0], 0x40($t0)
    lqv     fM5[0], 0x50($t0)
    lqv     fM6[0], 0x60($t0)
    lqv     fM7[0], 0x70($t0)
    lqv     fM8[0], 0x80($t0)
    lsv     fP[14], 0($t1)
    addu    $t2, fia, fn
fx_iir_loop:
    lqv     fU[0], 0(fia)
    vmudh   fT, fU, vconst[1]
    vmacf   fT, fM0, fU[0]
    vmacf   fT, fM1, fU[1]
    vmacf   fT, fM2, fU[2]
    vmacf   fT, fM3, fU[3]
    vmacf   fT, fM4, fU[4]
    vmacf   fT, fM5, fU[5]
    vmacf   fT, fM6, fU[6]
    vmacf   fT, fM7, fU[7]
    vmacf   fP, fM8, fP[7]
    addiu   fia, fia, 16
    sqv     fP[0], 0(fio)
    bne     fia, $t2, fx_iir_loop
    addiu   fio, fio, 16
    jr      $ra
    ssv     fP[14], 0($t1)

// fn bytes between DMEM fm and the delay line of descriptor fd {RDRAM base, length, position}
// (two DMAs where the line wraps). fw: 1 write (not waited; a later read DMA queues behind
// it), else read (waited); 2 advance the position. Clobbers $t0, $t3-$t7.
fx_dma:
    lhu     $t3, 4(fd)
    lhu     $t4, 6(fd)
    move    dmem, fm
    move    $t5, fn
fx_dma_part:
    lw      dram, 0(fd)
    addu    dram, dram, $t4
    subu    $t6, $t3, $t4               // bytes to the end of the line
    sltu    $t7, $t5, $t6
    beqz    $t7, fx_dma_full
    nop
    move    $t6, $t5
fx_dma_full:
    mfc0    $t0, SP_DMA_FULL
    bnez    $t0, fx_dma_full
    addiu   dlen, $t6, -1
    mtc0    dmem, SP_MEM_ADDR
    mtc0    dram, SP_DRAM_ADDR
    andi    $t7, fw, 1
    bnez    $t7, fx_dma_wr
    addu    $t4, $t4, $t6
    j       fx_dma_next
    mtc0    dlen, SP_RD_LEN
fx_dma_wr:
    mtc0    dlen, SP_WR_LEN
fx_dma_next:
    addu    dmem, dmem, $t6
    bne     $t4, $t3, fx_dma_nowrap
    subu    $t5, $t5, $t6
    li      $t4, 0
fx_dma_nowrap:
    bnez    $t5, fx_dma_part
    andi    $t7, fw, 2
    beqz    $t7, fx_dma_end
    andi    $t7, fw, 1
    sh      $t4, 6(fd)
fx_dma_end:
    beqz    $t7, dma_wait
    nop
    jr      $ra
    nop
    .undef frem
    .undef fn
    .undef fflg
    .undef faux
    .undef fout
    .undef fd
    .undef fm
    .undef fw
    .undef fsg
    .undef fia
    .undef fio
    .balign 8
OVL_FX_END:
    .text
