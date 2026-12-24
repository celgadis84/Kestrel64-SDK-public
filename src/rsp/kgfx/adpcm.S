// ---- VADPCM decoder ---------------------------------------------------------------------------
// ADPCM: w1 = RDRAM address of a list of decode records ending with END (src = 1), run before
// the AUDIO list that mixes the decoded samples (include/k64/audio.h). Same DMEM and register
// clobbers as AUDIO.
// Decode record (src = 2): 16-sample frames of 9 bytes (control byte: scale << 4 |
// predictor, then 16 4-bit residuals), order-2 predictors, decoded to RDRAM as s16.
//   +4  u32  (frames - 1) << 24 | input (byte address of the first frame), frames <= 256
//            (decoded 16 at a time; the mirror copy is of the first frame, the state stored
//            in the out slot is the one after the last frame)
//   +8  u32  mirror << 31 | out slot << 24 | output (8-aligned): mirror = also write the first
//            frame to the decoder's mirror address; out slot != 0: write the final state there
//   +12 u32  in slot << 24 | decoder block (16-aligned)
// Decoder block: +0 codebook address, +4 codebook bytes - 1, +8 mirror address, +12 the
// block's own address (header and codebook are not reloaded for consecutive records of one
// block); +16 * (1 + k) state slot k (the previous 8 samples). The record reads slot `in` and writes slot `out`.
// Per 8-sample half: out = p0 * s[6] + p1 * s[7] + sum_k r[k] * col_k, as a matrix product:
// col_k = 2048 at lane k and p1 from lane k + 1 on (lanes below k stay as the identity),
// r = sign-extended residual << scale, result = clamp16(acc >> 11) (docs/AUDIO.md).
    .equ ADH,   0x300                   // decoder header
    .equ ADST,  0x310                   // state
    .equ ADCB,  0x320                   // codebook, up to 8 predictors
    .equ ADOUT, 0x420                   // up to 16 frames x 32 B
    .equ ADIN,  0x620                   // up to 16 frames x 9 B + alignment
    .def adP0   $v10                    // predictor: contribution of s[6]
    .def adP1   $v11                    // contribution of s[7]
    .def adK    $v12                    // e0 = 1 << scale, e1 = 16, e2 = 32
    .def adR    $v13                    // residual bytes << 8
    .def adE    $v14                    // even residuals
    .def adO    $v15                    // odd residuals
    .def adS    $v16                    // previous half (state), second half
    .def adT    $v17
    .def adM    $v18
    .def adH    $v19
    .def adX    $v20                    // first half
    .def adC0   $v2                     // VADPCM matrix column 0
    .def adC1   $v3                     // VADPCM matrix column 1
    .def adC2   $v4                     // VADPCM matrix column 2
    .def adC3   $v5                     // VADPCM matrix column 3
    .def adC4   $v6                     // VADPCM matrix column 4
    .def adC5   $v7                     // VADPCM matrix column 5
    .def adC6   $v8                     // VADPCM matrix column 6
    .def adC7   $v9                     // VADPCM matrix column 7
    .def arec   $s4                     // next record chunk in RDRAM
    .def aptr   $s5                     // record read pointer in SEGBUF
    .def adin   $k0                     // (frames - 1) << 24 | input
    .def adoutw $k1                     // mirror << 31 | out slot << 24 | output
    .def adblk  $gp                     // in slot << 24 | decoder block
    .def admsk  $t4                     // 0x00FFFFFF: address bits
    .def adbase $t5                     // decoder block address
    .def adslot $t7                     // RDRAM state slot ADST holds (-1: none)
    .def adfrm  $t6                     // frames left - 1
    .def adres  $t8                     // residuals of the frame (control byte at -1)
    .def adone  $t1                     // 1 (<< scale)
    .def adoptr $fp                     // ADOUT write pointer
    .overlay adpcm, OVL_SLOT
adpcm_main:
    move    arec, w1                    // next record chunk in RDRAM
    li      aptr, SEGBUF + SEGBUF_SIZE
    sw      $zero, ADH + 12($zero)      // no decoder header loaded
    li      adslot, -1                  // RDRAM state slot ADST holds (none)
    // VADPCM matrix: identity x 2048 in adC0-adC7 (the lanes above the diagonal are
    // reloaded per frame, the others stay)
    li      $t0, 0x800
    vxor    adC0, vzero, vzero
    mtc2    $t0, adC0[0]
    vxor    adC1, vzero, vzero
    mtc2    $t0, adC1[2]
    vxor    adC2, vzero, vzero
    mtc2    $t0, adC2[4]
    vxor    adC3, vzero, vzero
    mtc2    $t0, adC3[6]
    vxor    adC4, vzero, vzero
    mtc2    $t0, adC4[8]
    vxor    adC5, vzero, vzero
    mtc2    $t0, adC5[10]
    vxor    adC6, vzero, vzero
    mtc2    $t0, adC6[12]
    vxor    adC7, vzero, vzero
    mtc2    $t0, adC7[14]
    li      $t0, 16
    mtc2    $t0, adK[2]
    li      $t0, 32
    mtc2    $t0, adK[4]
ad_next:
    li      $t0, SEGBUF + SEGBUF_SIZE
    bne     aptr, $t0, ad_have
    li      dmem, SEGBUF
    move    dram, arec
    jal     dma_read
    li      dlen, SEGBUF_SIZE - 1
    addiu   arec, arec, SEGBUF_SIZE
    li      aptr, SEGBUF
ad_have:
    lw      $t0, 0(aptr)                // 2 = decode, 1 = END
    lw      adin, 4(aptr)               // (frames - 1) << 24 | input
    lw      adoutw, 8(aptr)             // mirror, out slot, output
    lw      adblk, 12(aptr)             // in slot, decoder block
    addiu   $t0, $t0, -2
    bnez    $t0, ad_end
    addiu   aptr, aptr, 16
    lui     admsk, 0x00FF
    ori     admsk, admsk, 0xFFFF
    lw      $t0, ADH + 12($zero)
    and     adbase, adblk, admsk
    beq     $t0, adbase, ad_samebook
    move    dram, adbase
    li      dmem, ADH
    jal     dma_read
    li      dlen, 15
    lw      dram, ADH + 0($zero)
    lw      dlen, ADH + 4($zero)
    jal     dma_read
    li      dmem, ADCB
ad_samebook:
    srl     $t1, adblk, 20
    andi    $t1, $t1, 0xFF0             // in slot * 16
    addu    dram, adbase, $t1
    addiu   dram, dram, 16
    beq     dram, adslot, ad_havestate  // written by the previous record: still in ADST
    li      dmem, ADST
    jal     dma_read
    li      dlen, 15
ad_havestate:
ad_chunk:
    srl     adfrm, adin, 24             // frames - 1 left in the record
    sltiu   $t0, adfrm, 16
    bnez    $t0, ad_chunk_n
    and     $t1, adin, admsk
    li      adfrm, 15                   // 16 frames per pass (ADIN / ADOUT)
ad_chunk_n:
    andi    $t2, $t1, 7
    subu    dram, $t1, $t2
    sll     $t3, adfrm, 3
    addu    $t3, $t3, adfrm
    addu    dlen, $t3, $t2              // (frames - 1) * 9 + misalignment + 8 bytes, - 1
    addiu   dlen, dlen, 8
    jal     dma_read
    li      dmem, ADIN
    addiu   adres, $t2, ADIN + 1        // residuals of the frame (control byte at -1)
    li      adoptr, ADOUT
    lqv     adS[0], ADST($zero)
    li      adone, 1
ad_frame:
    lpv     adR[0], 0(adres)
    lbu     $t0, -1(adres)
    srl     $t2, $t0, 4
    vmudn   adO, adR, adK[1]            // low nibbles to the top (<< 4)
    sllv    $t2, adone, $t2
    andi    $t0, $t0, 15
    sll     $t0, $t0, 5
    vmudm   adE, adR, adK[1]            // high nibbles, sign-extended (>> 12)
    vmudm   adO, adO, adK[1]
    mtc2    $t2, adK[0]
    addiu   $t0, $t0, ADCB
    lqv     adC3[8], 16($t0)
    lqv     adC0[2], 16($t0)
    lqv     adC2[6], 16($t0)
    vmudh   adE, adE, adK[0]            // << scale
    lqv     adC1[4], 16($t0)
    vmudh   adO, adO, adK[0]
    lqv     adC5[12], 16($t0)
    lqv     adC6[14], 16($t0)
    lqv     adC4[10], 16($t0)
    vmudh   adT, adC0, adE[0]
    lqv     adP1[0], 16($t0)
    vmadh   adT, adC1, adO[0]
    lqv     adP0[0], 0($t0)
    vmadh   adT, adC2, adE[1]
    vmadh   adT, adC3, adO[1]
    addiu   adres, adres, 9
    vmadh   adT, adC4, adE[2]
    vmadh   adT, adC5, adO[2]
    vmadh   adT, adC6, adE[3]
    vmadh   adT, adC7, adO[3]
    vmadh   adT, adP0, adS[6]
    vmadh   adT, adP1, adS[7]
    vsar    adM, vzero, vzero[1]
    vsar    adH, vzero, vzero[0]
    vmudn   adT, adM, adK[2]            // (acc >> 16) * 32 >> 16 = sum >> 11, clamped
    vmadh   adX, adH, adK[2]
    vmudh   adT, adC0, adE[4]
    vmadh   adT, adC1, adO[4]
    vmadh   adT, adC2, adE[5]
    vmadh   adT, adC3, adO[5]
    sqv     adX[0], 0(adoptr)
    vmadh   adT, adC4, adE[6]
    vmadh   adT, adC5, adO[6]
    vmadh   adT, adC6, adE[7]
    vmadh   adT, adC7, adO[7]
    vmadh   adT, adP0, adX[6]
    vmadh   adT, adP1, adX[7]
    vsar    adM, vzero, vzero[1]
    vsar    adH, vzero, vzero[0]
    vmudn   adT, adM, adK[2]
    vmadh   adS, adH, adK[2]
    sqv     adS[0], 16(adoptr)
    addiu   adoptr, adoptr, 32
    bnez    adfrm, ad_frame
    addiu   adfrm, adfrm, -1
    // samples out
    li      dmem, ADOUT
    and     dram, adoutw, admsk
    srl     adfrm, adin, 24
    sltiu   $t0, adfrm, 16
    bnez    $t0, ad_wn
    sll     dlen, adfrm, 5
    li      dlen, 15 << 5
ad_wn:
    jal     ad_write
    addiu   dlen, dlen, 31
    bgez    adoutw, ad_nomirror
    li      dlen, 31
    jal     ad_write
    lw      dram, ADH + 8($zero)
ad_nomirror:
    sqv     adS[0], ADST($zero)
    srl     $t0, adin, 24
    sltiu   $t0, $t0, 16
    bnez    $t0, ad_done
    lui     $t1, 0x1000
    // more than 16 frames: the next 16 (the state stays in adS / ADST)
    subu    adin, adin, $t1             // 16 frames fewer, 144 input bytes further
    addiu   adin, adin, 144
    addiu   adoutw, adoutw, 512         // 16 frames x 32 B further
    sll     adoutw, adoutw, 1           // the mirror copy is of the record's first frame only
    j       ad_chunk
    srl     adoutw, adoutw, 1
ad_done:
    srl     $t1, adoutw, 20
    andi    $t1, $t1, 0x7F0             // out slot * 16
    beqz    $t1, ad_next
    li      adslot, -1
    and     dram, adblk, admsk
    addu    dram, dram, $t1
    addiu   dram, dram, 16
    move    adslot, dram
    li      dmem, ADST
    jal     ad_write
    li      dlen, 15
    j       ad_next
    nop

ad_end:
    jal     dma_wait                    // decoded samples in RDRAM
    nop
    jal     load_viewport
    li      mtxdirty, 1                 // matrix registers no longer match MTX
    j       cmd_next
    nop

ad_write:                               // DMEM dmem -> RDRAM dram, dlen + 1 bytes (no wait:
    mfc0    dmastat, SP_DMA_FULL        // the next dma_read waits for the queue)
    bnez    dmastat, ad_write
    nop
    mtc0    dmem, SP_MEM_ADDR
    mtc0    dram, SP_DRAM_ADDR
    jr      $ra
    mtc0    dlen, SP_WR_LEN
    .undef arec
    .undef aptr
    .undef adin
    .undef adoutw
    .undef adblk
    .undef admsk
    .undef adbase
    .undef adslot
    .undef adfrm
    .undef adres
    .undef adone
    .undef adoptr
    .undef adC0
    .undef adC1
    .undef adC2
    .undef adC3
    .undef adC4
    .undef adC5
    .undef adC6
    .undef adC7
    .balign 8
OVL_ADPCM_END:
    .text
