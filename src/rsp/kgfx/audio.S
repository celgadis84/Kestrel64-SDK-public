// ---- audio mixer ------------------------------------------------------------------------------
// AUDIO: w1 = RDRAM address of a k64_mixer record list (include/k64/mixer.h, docs/AUDIO.md).
// Runs the records into OUTB (one block of up to 128 stereo frames, s16 L R interleaved),
// writes each block to RDRAM at its BLOCK record, ends at the END record. Clobbers DMEM
// 0x100..0x7FF (the vertex cache and the input buffer: VTX again before any TRI) and the
// vector registers above $v1; the matrix and the viewport are reloaded on exit.
// A segment is one voice over frames start..start+count-1 of the block: frame f reads the
// samples at pos = frac + (f - start) * step (16.16, relative to the record's source address)
// and adds clamp(lerp * vol) to OUTB with saturation, as k64_mixer_run_cpu does. A RAMP record
// (src = 3, +4 dL << 16 | dR) gives the next voice record a per-frame volume step: frame f
// uses vol + (f - start) * d. The first group's lanes come from offsets k - (start & 3) (the
// lanes before the start may saturate: masked), the later groups from a second vector with
// offsets k - (start & 3) + 4, advanced by 4 * d per group (every lane a frame of the record
// except past its end, so no saturated lane is carried forward).
// Lanes hold 4 frames as L R L R ...: llv puts samples i, i+1 in a lane pair, [0q]/[1q]
// duplicate them into both channels of the frame.
    .equ OUTB,      0x100           // mix block: 128 frames x 4 B
    .equ SRCBUF,    0x300           // source samples of one segment (up to 0x760)
    .equ AUDTMP,    0x760           // 16 B frac lanes, 16 B lane indices (init), then sample addresses
    .equ SEGBUF,    0x780           // record list chunk
    .equ SEGBUF_SIZE, 128
    .equ FXP,       0x100           // effects bus parameter block (k64_reverb_t.rsp), 560 B
    .equ FXP_SIZE,  560
    .def avA    $v16               // gathered samples: lanes 2k, 2k+1 = s[i], s[i+1] of frame k
    .def avF    $v17                // position fractions (u16), duplicated per frame
    .def avNF   $v18                // ~avF
    .def avI    $v19                // interpolated, then scaled
    .def avO    $v20                // OUTB group
    .def avVol  $v21                // L R L R ... (Q15)
    .def avMask $v22                // lanes inside the segment
    .def avHi   $v23                // lanes up to the last frame (last group)
    .def avInc  $v24                // lane 0: 4 * step (low 16 bits)
    .def avOne  $v25                // 1 in every lane
    .def avOnes $v26                // 0xFFFF in every lane
    .def avLane $v27                // 0 0 1 1 2 2 3 3
    .def avK    $v28
    .def avJ    $v29
    .def avP    $v13                // lanes 0 2 4 6: DMEM sample index of the frame's first sample
    .def avB    $v14                // 2 * avP: byte addresses
    .def avIncI $v15                // lane 0: (4 * step) >> 16
    .def avD    $v10                // per-frame volume step L R L R ... (RAMP), else 0
    .def avD4   $v11                // 4 * avD
    .def avVn   $v12                // volume of the next group
    .def avVolM $v8                 // avVol & avMask (gather loop)
    .def avFa   $v9                 // fractions of the group whose addresses are computed (gather loop)
    .def arec   $s4             // next record chunk in RDRAM
    .def aptr   $s5             // record read pointer in SEGBUF
    .def atmp   $t7             // AUDTMP
    .def astep  $gp             // 16.16 step (BLOCK: the block's RDRAM address)
    .def afrac  $t1             // 16.16 start fraction
    .def ablen  $t1             // BLOCK: frames, then bytes
    .def astart $t2             // first frame of the segment in the block
    .def alast  $t3             // frames - 1
    .def ahdr   $t0             // dma8 << 24 | source, or 0 BLOCK, 1 END, 3 RAMP
    .def asrc   $k0             // DMEM address of sample 0
    .def apos   $k1             // position of the next lane (16.16, relative to asrc)
    .def aphase $t4             // start & 3
    .def alastf $t6             // last frame of the segment, then its group
    .def agrp   $t8             // groups left - 1
    .def aout   $fp             // OUTB group
    .def aprev  $t5             // gather loop: where the previous group's sum goes (AUDTMP before the first)
    .overlay audio, OVL_SLOT
audio_main:
    move    arec, w1                    // next record chunk in RDRAM
    li      aptr, SEGBUF + SEGBUF_SIZE  // read pointer = end: fetch first
    vor     avOne, vzero, vconst[1]
    vor     avOnes, vzero, vconst[7]
    vxor    avD, avD, avD
    li      $t0, 0x00010001
    sw      $zero, AUDTMP + 16($zero)
    sw      $t0, AUDTMP + 20($zero)
    sll     $t1, $t0, 1
    sw      $t1, AUDTMP + 24($zero)
    addu    $t1, $t1, $t0
    sw      $t1, AUDTMP + 28($zero)
    li      $t0, AUDTMP
    lqv     avLane[0], 16($t0)
    jal     aud_clear
    li      atmp, AUDTMP

aud_next:
    li      $t0, SEGBUF + SEGBUF_SIZE
    bne     aptr, $t0, aud_have
    li      dmem, SEGBUF
    move    dram, arec
    jal     dma_read
    li      dlen, SEGBUF_SIZE - 1
    addiu   arec, arec, SEGBUF_SIZE
    li      aptr, SEGBUF
aud_have:
    lw      ahdr, 0(aptr)               // dma8 << 24 | source, or 0 = BLOCK, 1 = END
    lw      astep, 4(aptr)              // step (BLOCK: RDRAM address of the block)
    lhu     afrac, 8(aptr)              // frac (BLOCK: frames)
    lbu     astart, 10(aptr)            // start
    lbu     alast, 11(aptr)             // count - 1
    sltiu   $t4, ahdr, 4                // 0 BLOCK, 1 END, 3 RAMP
    bnez    $t4, aud_ctl
    addiu   aptr, aptr, 16
    llv     avVol[0], -4(aptr)
    llv     avVol[4], -4(aptr)
    llv     avVol[8], -4(aptr)
    llv     avVol[12], -4(aptr)
    // source: DMA from the 8-byte aligned address below it
    srl     dlen, ahdr, 24
    sll     dlen, dlen, 3
    addiu   dlen, dlen, 7
    lui     $t4, 0x00FF
    ori     $t4, $t4, 0xFFF8
    and     dram, ahdr, $t4
    andi    asrc, ahdr, 7
    jal     dma_read                    // clobbers t0
    li      dmem, SRCBUF
    addiu   asrc, asrc, SRCBUF          // sample 0 of the segment
    // position of the first lane of the start group: frac - (start & 3) * step
    andi    aphase, astart, 3
    move    apos, afrac
    beqz    aphase, aud_pos_ok
    move    $t5, aphase
aud_pos:
    addiu   $t5, $t5, -1
    bnez    $t5, aud_pos
    subu    apos, apos, astep
aud_pos_ok:
    // lane fractions (both lanes of a frame) and, in lanes 0 2 4 6, the DMEM sample index of
    // each frame's first sample: asrc / 2 + (pos >> 16)
    srl     dlen, asrc, 1
    sh      apos, 0(atmp)
    sh      apos, 2(atmp)
    sra     $t0, apos, 16
    addu    $t0, $t0, dlen
    sh      $t0, 16(atmp)
    addu    $t5, apos, astep
    sh      $t5, 4(atmp)
    sh      $t5, 6(atmp)
    sra     $t0, $t5, 16
    addu    $t0, $t0, dlen
    sh      $t0, 20(atmp)
    addu    $t5, $t5, astep
    sh      $t5, 8(atmp)
    sh      $t5, 10(atmp)
    sra     $t0, $t5, 16
    addu    $t0, $t0, dlen
    sh      $t0, 24(atmp)
    addu    $t5, $t5, astep
    sh      $t5, 12(atmp)
    sh      $t5, 14(atmp)
    sra     $t0, $t5, 16
    addu    $t0, $t0, dlen
    sh      $t0, 28(atmp)
    lqv     avF[0], 0(atmp)
    lqv     avP[0], 16(atmp)
    sll     $t5, astep, 2
    mtc2    $t5, avInc[0]
    srl     $t5, $t5, 16
    mtc2    $t5, avIncI[0]
    // lane masks: first group lanes >= start & 3, last group lanes <= (start + count - 1) & 3
    ctc2    $zero, vco
    mtc2    aphase, avK[0]
    vge     avJ, avLane, avK[0]
    vmrg    avMask, avOnes, vzero
    addu    alastf, astart, alast       // last frame
    andi    $t5, alastf, 3
    addiu   $t5, $t5, 1
    mtc2    $t5, avK[0]
    vlt     avJ, avLane, avK[0]
    vmrg    avHi, avOnes, vzero
    // volume per lane: vol + (k - (start & 3)) * d, next group + 4 * d
    vsubc   avJ, vzero, vzero           // clear VCO for vsub/vadd
    mtc2    aphase, avK[0]
    li      $t5, 4
    mtc2    $t5, avK[2]
    vsub    avJ, avLane, avK[0]
    vmudh   avI, avD, avJ
    vadd    avJ, avJ, avK[1]
    vmudh   avVn, avD, avJ
    vmudh   avD4, avD, avK[1]
    vadd    avVn, avVn, avVol
    vadd    avVol, avVol, avI
    vadd    avB, avP, avP               // byte addresses of the first group (VCO clear)
    sqv     avB[0], 16(atmp)
    vxor    avD, avD, avD               // the step applies to this record only
    srl     alastf, alastf, 2
    srl     $t5, astart, 2
    subu    agrp, alastf, $t5           // groups - 1
    sll     $t5, $t5, 4
    addiu   aout, $t5, OUTB
aud_group:
    // Software-pipelined gather (cycle model: tools/rsp_cycles.py): while group g is interpolated
    // and scaled, group g+1's samples are loaded (addresses stored one group before) and group
    // g+2's addresses are computed (avFa / avP run one group ahead of avF); group g's sum is
    // stored at the top of group g+1. Here: group 0's samples, group 1's addresses.
    lhu     $t0, 16(atmp)
    lhu     $t1, 20(atmp)
    lhu     $t2, 24(atmp)
    lhu     $t3, 28(atmp)
    vxor    avNF, avF, avOnes
    vaddc   avFa, avF, avInc[0]
    vadd    avP, avP, avIncI[0]         // (adds the carry of avFa, clears VCO)
    llv     avA[0], 0($t0)
    llv     avA[4], 0($t1)
    llv     avA[8], 0($t2)
    llv     avA[12], 0($t3)
    vadd    avB, avP, avP
    move    aprev, atmp                 // the first top-of-loop store goes to AUDTMP (scratch)
    sqv     avB[0], 16(atmp)
    bnez    agrp, aud_gather
    nop
    vand    avMask, avMask, avHi
aud_gather:
    // s0 * ~f + s1 * f + s0 = s0 * 65536 + (s1 - s0) * f
    vmudn   avJ, avNF, avA[0q]
    lhu     $t0, 16(atmp)               // group g+1's sample-pair addresses
    vmadn   avJ, avF, avA[1q]
    lhu     $t1, 20(atmp)
    vmadn   avJ, avOne, avA[0q]
    lhu     $t2, 24(atmp)
    vand    avVolM, avVol, avMask       // lanes outside the segment: volume 0
    lhu     $t3, 28(atmp)
    vmadm   avI, vzero, vzero[0]
    sqv     avO[0], 0(aprev)            // group g-1's sum
    vaddc   avF, avF, avInc[0]          // group g+1's fractions
    lqv     avO[0], 0(aout)
    vaddc   avFa, avFa, avInc[0]        // group g+2: fractions, carry into the sample index
    llv     avA[0], 0($t0)              // group g+1's samples (past the last group: harmless reads)
    vadd    avP, avP, avIncI[0]         // (vadd adds VCO, clears it)
    llv     avA[4], 0($t1)
    vmulf   avI, avI, avVolM
    llv     avA[8], 0($t2)
    vxor    avNF, avF, avOnes
    llv     avA[12], 0($t3)
    vor     avVol, avVn, vzero
    move    aprev, aout
    vadd    avB, avP, avP
    addiu   aout, aout, 16
    vadd    avVn, avVn, avD4
    addiu   agrp, agrp, -1
    vadd    avO, avO, avI
    // groups left: more than one -> full mask; the last one -> lanes up to the last frame
    vor     avMask, avOnes, vzero
    bgtz    agrp, aud_gather
    sqv     avB[0], 16(atmp)            // group g+2's addresses
    beqz    agrp, aud_gather
    vand    avMask, avOnes, avHi        // (also runs on exit: harmless)
    j       aud_next
    sqv     avO[0], 0(aprev)            // the last group's sum

aud_ctl:
    addiu   $t5, ahdr, -3
    beqz    $t5, aud_ramp
    sll     ablen, ablen, 2             // BLOCK: frames * 4 bytes
    addiu   $t5, ahdr, -2
    beqz    $t5, aud_fx
    nop
    bnez    ahdr, aud_end
    nop
aud_wr_full:
    mfc0    $t0, SP_DMA_FULL
    bnez    $t0, aud_wr_full
    li      $t0, OUTB
    mtc0    $t0, SP_MEM_ADDR
    mtc0    astep, SP_DRAM_ADDR
    addiu   ablen, ablen, -1
    mtc0    ablen, SP_WR_LEN
    jal     dma_wait                    // OUTB is cleared next
    nop
    jal     aud_clear
    nop
    j       aud_next
    nop

// FX (src = 2, +4 = RDRAM address of a k64_reverb_t's RSP block): the effects bus overlay
// (below) replaces this one in the slot and ends the list.
aud_fx:
    move    dram, astep
    li      dmem, FXP
    jal     dma_read
    li      dlen, FXP_SIZE - 1
    lw      $t2, FXP($zero)             // the fx overlay: length code << 24 | RDRAM address
    li      $t1, 1                      // no OVL_*: the next overlay command loads its own
    sw      $t1, OVL_RESIDENT($zero)
    li      $t1, 0x1000 + OVL_SLOT
    j       ovl_dma
    li      $ra, OVL_SLOT

aud_ramp:
    llv     avD[0], -12(aptr)
    llv     avD[4], -12(aptr)
    llv     avD[8], -12(aptr)
    j       aud_next
    llv     avD[12], -12(aptr)

aud_end:
    jal     load_viewport
    li      mtxdirty, 1                 // matrix registers no longer match MTX
    j       cmd_next
    nop


aud_clear:
    li      $t0, OUTB
    li      $t1, OUTB + 0x200
aud_clear_loop:
    sqv     vzero[0], 0x00($t0)
    sqv     vzero[0], 0x10($t0)
    sqv     vzero[0], 0x20($t0)
    addiu   $t0, $t0, 0x40
    bne     $t0, $t1, aud_clear_loop
    sqv     vzero[0], -0x10($t0)
    jr      $ra
    nop
    .undef arec
    .undef aptr
    .undef atmp
    .undef astep
    .undef afrac
    .undef ablen
    .undef astart
    .undef alast
    .undef ahdr
    .undef asrc
    .undef apos
    .undef aphase
    .undef alastf
    .undef agrp
    .undef aout
    .undef aprev
    .balign 8
OVL_AUDIO_END:
    .text
