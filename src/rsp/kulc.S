// kestrel64-sdk — kulc: the DCT-IV of one ULC [sub]block on the RSP (src/audio/ulc_rsp.h for the
// data layout, src/audio/ulc_rsp.c ulcr_model() for the same arithmetic in C, bit for bit).
//
// m = n / 2 complex points as a six-step FFT, m = M1 x M2 (M1 = 16 or 32, M2 = 8 .. 32), every
// value 32 bits in two planes (hi, lo; lanes = 8 columns of the m1 x m2 matrix):
//   step A, per group g of 8 columns n2: rows n1 of IN (strided DMA) x pre-twiddle, M1-point
//     FFT down the rows (decimation in frequency: slot j holds k1 = bitrev(j)), x inter
//     twiddle, then each block of 8 rows k1 is transposed (stv / ltv) and written to MID as
//     8 rows n2 with lanes k1.
//   step B, per block kb of 8 rows k1: MID rows n2 (one contiguous DMA), M2-point FFT down the
//     rows, post-twiddle, written back to OUT in slot order.
// Products: (2 (a c + b s)) >> 16 with a, b 32-bit (hi, lo) and c, s Q15: four multiply-
// accumulates run twice, then the accumulator's high and middle words are the result. Sums:
// vaddc / vadd and vsubc / vsub (32-bit; the CPU scaled the input so nothing overflows).
//
// With P_X set, kulc also packs x into IN first and unpacks OUT into y after (pstage / fstage).
// DMEM: parameters 0x000 (written by the CPU before each run), transpose scratch 0x100, data
// rows 0x200 (32 x 64 bytes), twiddle rows 0xA00 (32 x 32 bytes), output rows 0xE00 (8 x 64).

    .equ TSCR, 0x100
    .equ DBUF, 0x200
    .equ TBUF, 0xA00
    .equ OBUF, 0xE00

    .data
    .org 0x000
    .global P_IN
P_IN:    .word 0                // RDRAM: in, mid, out rows
P_MID:   .word 0
P_OUT:   .word 0
P_PRE:   .word 0                // RDRAM: twiddle tables of this size
P_INTER: .word 0
P_POST:  .word 0
P_M1:    .word 0                // rows of step A's FFT (16, 32)
P_M2:    .word 0                // rows of step B's FFT (8, 16, 32)
    .org 0x020
STC:     .space 32              // W_32^j, j < 16: cos, sin, -sin (Q15)
STS:     .space 32
STNS:    .space 32
    .org 0x080
BRT:     .space 64              // DMEM address of the data row holding k1 (= DBUF + 64 bitrev(k1))
    .org 0x0C0
    .global P_X
P_X:     .word 0                // RDRAM: the coefficients (n words); 0 = IN is already packed
P_Y:     .word 0                // RDRAM: the transform (n words, natural order)
P_N:     .word 0
P_SL:    .word 0                // packing: ((v << SL) + RND) >> SR; unpacking swaps SL / SR
P_SR:    .word 0
P_RND:   .word 0
P_NEXT:  .word 0                // RDRAM: 32 bytes for P_X .. P_NEXT of a next transform (same
                                // size), run after this one; 0 = halt (or the overlay)
P_OVL:   .word 0                // RDRAM: 64-byte DMEM image of an overlay run after the last
                                // transform (kulw: its words 0, 1 = code address, bytes - 1)
    .org 0x0E0
    .global BRJ
BRJ:     .space 32              // bitrev(j) over M2 (bytes)
    .org 0x100
    .global P_END
P_END:

    .def dmastat $k1
    .def dbuf    $k0

.macro DMARD mem, dram, len
dmard\@:
    mfc0    dmastat, SP_DMA_FULL
    bnez    dmastat, dmard\@
    nop
    mtc0    \mem, SP_MEM_ADDR
    mtc0    \dram, SP_DRAM_ADDR
    mtc0    \len, SP_RD_LEN
.endm
.macro DMAWR mem, dram, len
dmawr\@:
    mfc0    dmastat, SP_DMA_FULL
    bnez    dmastat, dmawr\@
    nop
    mtc0    \mem, SP_MEM_ADDR
    mtc0    \dram, SP_DRAM_ADDR
    mtc0    \len, SP_WR_LEN
.endm
.macro DMAWAIT
dmawait\@:
    mfc0    dmastat, SP_DMA_BUSY
    bnez    dmastat, dmawait\@
    nop
.endm

// (oh, ol) = (2 (a x + b y)) >> 16; a = (ah, al), b = (bh, bl); $v24 takes the junk results.
.macro MAC2 ah, al, x, bh, bl, y, oh, ol
    vmudn   $v24, \al, \x
    vmadh   $v24, \ah, \x
    vmadn   $v24, \bl, \y
    vmadh   $v24, \bh, \y
    vmadn   $v24, \al, \x
    vmadh   $v24, \ah, \x
    vmadn   $v24, \bl, \y
    vmadh   $v24, \bh, \y
    vsar    \oh, \oh, \oh[0]
    vsar    \ol, \ol, \ol[1]
.endm

// Scaled 32-bit values t0, t1: r = 0: << s2; r = 1: (+ s4) >> s3 (the other shift is 0).
.macro SCALE2 r
.if \r
    addu    $t0, $t0, $s4
    addu    $t1, $t1, $s4
    srav    $t0, $t0, $s3
    srav    $t1, $t1, $s3
.else
    sllv    $t0, $t0, $s2
    sllv    $t1, $t1, $s2
.endif
.endm

// pstage lane l: x words at a0 + 8 l (re) and a1 - 8 l (im) -> hi / lo planes of the row at a2
.macro PLANE l, r
    lw      $t0, 8 * \l($a0)
    lw      $t1, -8 * \l($a1)
    SCALE2  \r
    sh      $t0, 16 + 2 * \l($a2)
    sh      $t1, 48 + 2 * \l($a2)
    srl     $t0, $t0, 16
    srl     $t1, $t1, 16
    sh      $t0, 2 * \l($a2)
    sh      $t1, 32 + 2 * \l($a2)
.endm

// fset lane l: hi / lo planes of the row at a0 -> re word at a1 + 8 l, im word at a2 - 8 l
.macro UNPLANE l, r
    lh      $t0, 2 * \l($a0)
    lhu     $t2, 16 + 2 * \l($a0)
    lh      $t1, 32 + 2 * \l($a0)
    lhu     $t3, 48 + 2 * \l($a0)
    sll     $t0, $t0, 16
    sll     $t1, $t1, 16
    or      $t0, $t0, $t2
    or      $t1, $t1, $t3
    SCALE2  \r
    sw      $t0, 8 * \l($a1)
    sw      $t1, -8 * \l($a2)
.endm

// Data row in $v4 .. $v7 (re hi, re lo, im hi, im lo) x (c - i s) -> $v20 .. $v23; ns = -s
.macro CMUL c, s, ns
    MAC2    $v4, $v5, \c, $v6, $v7, \s, $v20, $v21
    MAC2    $v6, $v7, \c, $v4, $v5, \ns, $v22, $v23
.endm

    .text
    .global START
START:
    vxor    $v0, $v0, $v0
    ctc2    $zero, vco
    li      dbuf, DBUF
    lw      $t0, P_X($zero)
    beqz    $t0, step_a
    nop
    jal     pstage                      // x -> IN rows (what ulcr_prep does on the CPU)
    nop
// ---- step A ----------------------------------------------------------------------------------
step_a:
    lw      $s0, P_M1($zero)            // s0 M1, s1 M2
    lw      $s1, P_M2($zero)
    srl     $s2, $s1, 3                 // s2 groups (M2 / 8)
    sll     $s3, $s0, 5                 // s3 table bytes per group (M1 x 32)
    sll     $s4, $s0, 6                 // s4 data bytes per group (M1 x 64)
    sll     $t0, $s2, 6                 // IN: M1 rows of 64 bytes, RDRAM stride M2 / 8 rows
    addiu   $t0, $t0, -64
    sll     $t0, $t0, 20
    addiu   $t1, $s0, -1
    sll     $t1, $t1, 12
    or      $t0, $t0, $t1
    ori     $s5, $t0, 63                // s5 IN DMA length word
    li      $s6, 0                      // s6 group
    li      $s7, 0                      // s7 this group's table offset (g x M1 x 32)
a_group:
    lw      $t0, P_IN($zero)
    sll     $t1, $s6, 6
    addu    $t0, $t0, $t1
    DMARD   dbuf, $t0, $s5
    lw      $t0, P_PRE($zero)
    li      $t2, TBUF
    addu    $t0, $t0, $s7
    addiu   $t1, $s3, -1
    DMARD   $t2, $t0, $t1
    DMAWAIT
    jal     twpass                      // pre-twiddle
    move    $a0, $s0
    lw      $t0, P_INTER($zero)
    addu    $t0, $t0, $s7
    li      $t2, TBUF
    addiu   $t1, $s3, -1
    DMARD   $t2, $t0, $t1               // inter twiddles land under the FFT
    jal     dif
    move    $a0, $s0
    DMAWAIT
    jal     twpass                      // inter twiddle
    move    $a0, $s0
    // transpose: blocks of 8 rows k1 -> OBUF rows n2 = 8 g + i, lanes k1 % 8
    li      $s8, 0                      // s8 block kb
a_tblk:
    sll     $t0, $s8, 4                 // BRT + 16 kb: addresses of rows k1 = 8 kb + i
    lhu     $t1, BRT + 0($t0)
    lhu     $t2, BRT + 2($t0)
    lhu     $t3, BRT + 4($t0)
    lhu     $t4, BRT + 6($t0)
    lhu     $t5, BRT + 8($t0)
    lhu     $t6, BRT + 10($t0)
    lhu     $t7, BRT + 12($t0)
    lhu     $t8, BRT + 14($t0)
    li      $t9, OBUF
    li      $a1, 0                      // plane offset
a_tplane:
    addu    $a2, $t1, $a1
    lqv     $v8[0], 0($a2)
    addu    $a2, $t2, $a1
    lqv     $v9[0], 0($a2)
    addu    $a2, $t3, $a1
    lqv     $v10[0], 0($a2)
    addu    $a2, $t4, $a1
    lqv     $v11[0], 0($a2)
    addu    $a2, $t5, $a1
    lqv     $v12[0], 0($a2)
    addu    $a2, $t6, $a1
    lqv     $v13[0], 0($a2)
    addu    $a2, $t7, $a1
    lqv     $v14[0], 0($a2)
    addu    $a2, $t8, $a1
    lqv     $v15[0], 0($a2)
    stv     $v8[0],  TSCR + 0x00($zero)
    stv     $v8[2],  TSCR + 0x10($zero)
    stv     $v8[4],  TSCR + 0x20($zero)
    stv     $v8[6],  TSCR + 0x30($zero)
    stv     $v8[8],  TSCR + 0x40($zero)
    stv     $v8[10], TSCR + 0x50($zero)
    stv     $v8[12], TSCR + 0x60($zero)
    stv     $v8[14], TSCR + 0x70($zero)
    ltv     $v16[0],  TSCR + 0x00($zero)  // v16 + j, lane i = row i, lane j
    ltv     $v16[14], TSCR + 0x10($zero)
    ltv     $v16[12], TSCR + 0x20($zero)
    ltv     $v16[10], TSCR + 0x30($zero)
    ltv     $v16[8],  TSCR + 0x40($zero)
    ltv     $v16[6],  TSCR + 0x50($zero)
    ltv     $v16[4],  TSCR + 0x60($zero)
    ltv     $v16[2],  TSCR + 0x70($zero)
    addu    $a2, $t9, $a1
    sqv     $v16[0], 0x000($a2)
    sqv     $v17[0], 0x040($a2)
    sqv     $v18[0], 0x080($a2)
    sqv     $v19[0], 0x0C0($a2)
    sqv     $v20[0], 0x100($a2)
    sqv     $v21[0], 0x140($a2)
    sqv     $v22[0], 0x180($a2)
    sqv     $v23[0], 0x1C0($a2)
    addiu   $a1, $a1, 16
    slti    $at, $a1, 64
    bnez    $at, a_tplane
    nop
    // MID + (kb x M2 + 8 g) x 64
    lw      $t0, P_MID($zero)
    sll     $t1, $s6, 9
    addu    $t0, $t0, $t1
    move    $t2, $s8
a_moff:
    beqz    $t2, a_moff_end
    nop
    sll     $t1, $s1, 6
    addu    $t0, $t0, $t1
    b       a_moff
    addiu   $t2, $t2, -1
a_moff_end:
    li      $t2, 511
    DMAWR   $t9, $t0, $t2
    DMAWAIT
    addiu   $s8, $s8, 1
    srl     $t0, $s0, 3
    bne     $s8, $t0, a_tblk
    nop
    addiu   $s6, $s6, 1
    bne     $s6, $s2, a_group
    addu    $s7, $s7, $s3
// ---- step B ----------------------------------------------------------------------------------
    li      $s6, 0                      // s6 block kb
    sll     $s3, $s1, 5                 // s3 table bytes per block (M2 x 32)
    sll     $s4, $s1, 6                 // s4 data bytes per block (M2 x 64)
    move    $s7, $zero                  // s7 table offset, s8 data offset
    move    $s8, $zero
b_blk:
    lw      $t0, P_MID($zero)
    addu    $t0, $t0, $s8
    addiu   $t1, $s4, -1
    DMARD   dbuf, $t0, $t1
    lw      $t0, P_POST($zero)
    addu    $t0, $t0, $s7
    li      $t2, TBUF
    addiu   $t1, $s3, -1
    DMARD   $t2, $t0, $t1
    DMAWAIT
    jal     dif
    move    $a0, $s1
    jal     postpass
    move    $a0, $s1
    lw      $t0, P_OUT($zero)
    addu    $t0, $t0, $s8
    addiu   $t1, $s4, -1
    DMAWR   dbuf, $t0, $t1
    DMAWAIT
    addu    $s7, $s7, $s3
    addu    $s8, $s8, $s4
    addiu   $s6, $s6, 1
    srl     $t0, $s0, 3
    bne     $s6, $t0, b_blk
    nop
    lw      $t0, P_X($zero)
    beqz    $t0, done
    nop
    jal     fstage                      // OUT rows -> y (what ulcr_fetch does on the CPU)
    nop
done:
    lw      $t0, P_NEXT($zero)
    beqz    $t0, ovl_chk
    li      $t1, P_X
    li      $t2, 31
    DMARD   $t1, $t0, $t2
    DMAWAIT
    j       START
    nop
ovl_chk:
    lw      $a0, P_OVL($zero)
    bnez    $a0, ovl
    nop
halt:
    break

// ---- packing / unpacking (scalar; bit for bit ulcr_prep / ulcr_fetch) ---------------------------

// IN row g, lane l: re = x[16 g + 2 l], im = x[n - 1 - 16 g - 2 l], scaled. Batches of 16 rows:
// front 1 KB of x at 0x200, back 1 KB at 0x600, rows out at 0xA00.
pstage:
    lw      $s2, P_SL($zero)
    lw      $s3, P_SR($zero)
    lw      $s4, P_RND($zero)
    lw      $s5, P_X($zero)             // s5 front of this batch
    lw      $t0, P_N($zero)
    sll     $t0, $t0, 2
    addu    $s6, $s5, $t0               // s6 end of the back of this batch
    lw      $s7, P_IN($zero)            // s7 IN rows of this batch
    srl     $s8, $t0, 10                // s8 batches (n / 256)
ps_batch:
    li      $t1, 0x200
    li      $t2, 1023
    DMARD   $t1, $s5, $t2
    addiu   $s6, $s6, -1024
    li      $t1, 0x600
    DMARD   $t1, $s6, $t2
    DMAWAIT
    li      $a0, 0x200
    li      $a1, 0x600 + 1020
    li      $a2, 0xA00
    li      $a3, 16
    bnez    $s3, ps_rowr                // SL and SR are never both set
    nop
ps_rowl:                                // v << SL (RND = 0)
    PLANE   0, 0
    PLANE   1, 0
    PLANE   2, 0
    PLANE   3, 0
    PLANE   4, 0
    PLANE   5, 0
    PLANE   6, 0
    PLANE   7, 0
    addiu   $a0, $a0, 64
    addiu   $a1, $a1, -64
    addiu   $a3, $a3, -1
    bnez    $a3, ps_rowl
    addiu   $a2, $a2, 64
    b       ps_out
    nop
ps_rowr:                                // (v + RND) >> SR
    PLANE   0, 1
    PLANE   1, 1
    PLANE   2, 1
    PLANE   3, 1
    PLANE   4, 1
    PLANE   5, 1
    PLANE   6, 1
    PLANE   7, 1
    addiu   $a0, $a0, 64
    addiu   $a1, $a1, -64
    addiu   $a3, $a3, -1
    bnez    $a3, ps_rowr
    addiu   $a2, $a2, 64
ps_out:
    li      $t1, 0xA00
    li      $t2, 1023
    DMAWR   $t1, $s7, $t2
    DMAWAIT
    addiu   $s5, $s5, 1024
    addiu   $s8, $s8, -1
    bnez    $s8, ps_batch
    addiu   $s7, $s7, 1024
    jr      $ra
    nop

// OUT row kb M2 + j, lane l: k = 8 kb + l + M1 jr (jr = bitrev(j)), re -> y[2 k], im ->
// y[n - 1 - 2 k]. Rows j and j' (jr' = M2 - 1 - jr) fill two chunks of 2 M1 words: A = y[2 M1 jr ..]
// at 0x400 and B = y[n - 2 M1 (jr + 1) ..] at 0x500. Rows of j at 0x200, of j' at 0x300.
fstage:
    move    $v0, $ra
    lw      $s3, P_SL($zero)            // s3 shift right, s2 shift left, s4 rounding
    lw      $s2, P_SR($zero)
    li      $s4, 0
    beqz    $s3, fs_rnd
    addiu   $t0, $s3, -1
    li      $s4, 1
    sllv    $s4, $s4, $t0
fs_rnd:
    sll     $s5, $s0, 3                 // s5 chunk bytes (8 M1)
    srl     $s6, $s0, 3                 // s6 rows per j (M1 / 8)
    sll     $t0, $s1, 6                 // rows of j: stride M2 rows
    addiu   $t0, $t0, -64
    sll     $t0, $t0, 20
    addiu   $t1, $s6, -1
    sll     $t1, $t1, 12
    or      $t0, $t0, $t1
    ori     $s7, $t0, 63                // s7 DMA length word
    lw      $v1, P_Y($zero)             // v1 chunk A, gp chunk B (RDRAM)
    lw      $t0, P_N($zero)
    sll     $t0, $t0, 2
    addu    $gp, $v1, $t0
    subu    $gp, $gp, $s5
    li      $s8, 0                      // s8 jr
fs_pair:
    lbu     $t0, BRJ($s8)               // j
    subu    $t1, $s1, $s8
    lbu     $t1, BRJ - 1($t1)           // j'
    lw      $t2, P_OUT($zero)
    sll     $t0, $t0, 6
    addu    $t0, $t2, $t0
    li      $t3, 0x200
    DMARD   $t3, $t0, $s7
    sll     $t1, $t1, 6
    addu    $t1, $t2, $t1
    li      $t3, 0x300
    DMARD   $t3, $t1, $s7
    DMAWAIT
    li      $a0, 0x200
    li      $a1, 0x400
    addiu   $a2, $s5, 0x500 - 4
    jal     fset
    move    $a3, $s6
    li      $a0, 0x300
    li      $a1, 0x500
    addiu   $a2, $s5, 0x400 - 4
    jal     fset
    move    $a3, $s6
    addiu   $t5, $s5, -1
    li      $t3, 0x400
    DMAWR   $t3, $v1, $t5
    li      $t3, 0x500
    DMAWR   $t3, $gp, $t5
    DMAWAIT
    addu    $v1, $v1, $s5
    subu    $gp, $gp, $s5
    addiu   $s8, $s8, 1
    srl     $t0, $s1, 1
    bne     $s8, $t0, fs_pair
    nop
    jr      $v0
    nop

// a3 rows at a0: re -> a1 (+ 8 per value), im -> a2 (- 8 per value), unscaled.
fset:
    bnez    $s3, fs_rowr
    nop
fs_rowl:
    UNPLANE 0, 0
    UNPLANE 1, 0
    UNPLANE 2, 0
    UNPLANE 3, 0
    UNPLANE 4, 0
    UNPLANE 5, 0
    UNPLANE 6, 0
    UNPLANE 7, 0
    addiu   $a1, $a1, 64
    addiu   $a2, $a2, -64
    addiu   $a3, $a3, -1
    bnez    $a3, fs_rowl
    addiu   $a0, $a0, 64
    jr      $ra
    nop
fs_rowr:
    UNPLANE 0, 1
    UNPLANE 1, 1
    UNPLANE 2, 1
    UNPLANE 3, 1
    UNPLANE 4, 1
    UNPLANE 5, 1
    UNPLANE 6, 1
    UNPLANE 7, 1
    addiu   $a1, $a1, 64
    addiu   $a2, $a2, -64
    addiu   $a3, $a3, -1
    bnez    $a3, fs_rowr
    addiu   $a0, $a0, 64
    jr      $ra
    nop

// ---- passes over the data rows ------------------------------------------------------------------

// a0 rows of DBUF x the twiddle rows of TBUF (c - i s), in place.
twpass:
    li      $t0, DBUF
    li      $t1, TBUF
tw_row:
    lqv     $v4[0], 0x00($t0)
    lqv     $v5[0], 0x10($t0)
    lqv     $v6[0], 0x20($t0)
    lqv     $v7[0], 0x30($t0)
    lqv     $v1[0], 0x00($t1)
    lqv     $v2[0], 0x10($t1)
    vsub    $v3, $v0, $v2
    CMUL    $v1, $v2, $v3
    sqv     $v20[0], 0x00($t0)
    sqv     $v21[0], 0x10($t0)
    sqv     $v22[0], 0x20($t0)
    sqv     $v23[0], 0x30($t0)
    addiu   $a0, $a0, -1
    addiu   $t0, $t0, 64
    bnez    $a0, tw_row
    addiu   $t1, $t1, 32
    jr      $ra
    nop

// Post-twiddle of a0 rows: re = (re c + im s), im = (re s - im c), in place.
postpass:
    li      $t0, DBUF
    li      $t1, TBUF
pp_row:
    lqv     $v4[0], 0x00($t0)
    lqv     $v5[0], 0x10($t0)
    lqv     $v6[0], 0x20($t0)
    lqv     $v7[0], 0x30($t0)
    lqv     $v1[0], 0x00($t1)
    lqv     $v2[0], 0x10($t1)
    vsub    $v3, $v0, $v1
    MAC2    $v4, $v5, $v1, $v6, $v7, $v2, $v20, $v21
    MAC2    $v4, $v5, $v2, $v6, $v7, $v3, $v22, $v23
    sqv     $v20[0], 0x00($t0)
    sqv     $v21[0], 0x10($t0)
    sqv     $v22[0], 0x20($t0)
    sqv     $v23[0], 0x30($t0)
    addiu   $a0, $a0, -1
    addiu   $t0, $t0, 64
    bnez    $a0, pp_row
    addiu   $t1, $t1, 32
    jr      $ra
    nop

// Radix-2 FFT, decimation in frequency, over a0 rows of DBUF (natural in, bit reversed out).
// Stage of L rows: butterfly rows p = b + j, q = p + L / 2: p + q -> p, (p - q) W_L^j -> q;
// W_L^j = STC / STS [j x 32 / L], j = 0 has no multiply.
dif:
    sll     $t5, $a0, 6                 // t5 end of the rows
    addu    $t5, $t5, dbuf
    li      $t6, 128                    // t6 twiddle step (bytes): 64 / L = 128 >> log2(a0 x 2)
    move    $t0, $a0
dif_ts:
    srl     $t6, $t6, 1
    srl     $t0, $t0, 1
    bnez    $t0, dif_ts
    nop
    move    $t7, $a0                    // t7 L (rows)
dif_stage:
    sll     $t8, $t7, 5                 // t8 half (bytes): L / 2 x 64
    sll     $t9, $t7, 6                 // t9 L (bytes)
    move    $t2, $zero                  // t2 twiddle offset (j x step)
    move    $t3, dbuf                   // t3 row p of b = 0
dif_j:
    lsv     $v1[0], STC($t2)
    lsv     $v2[0], STS($t2)
    lsv     $v3[0], STNS($t2)
    move    $t1, $t3
dif_b:
    addu    $t4, $t1, $t8
    lqv     $v4[0], 0x00($t1)
    lqv     $v5[0], 0x10($t1)
    lqv     $v6[0], 0x20($t1)
    lqv     $v7[0], 0x30($t1)
    lqv     $v8[0], 0x00($t4)
    lqv     $v9[0], 0x10($t4)
    lqv     $v10[0], 0x20($t4)
    lqv     $v11[0], 0x30($t4)
    vaddc   $v13, $v5, $v9
    vadd    $v12, $v4, $v8
    vaddc   $v15, $v7, $v11
    vadd    $v14, $v6, $v10
    vsubc   $v17, $v5, $v9
    vsub    $v16, $v4, $v8
    vsubc   $v19, $v7, $v11
    vsub    $v18, $v6, $v10
    sqv     $v12[0], 0x00($t1)
    sqv     $v13[0], 0x10($t1)
    sqv     $v14[0], 0x20($t1)
    bnez    $t2, dif_mul
    sqv     $v15[0], 0x30($t1)
    sqv     $v16[0], 0x00($t4)
    sqv     $v17[0], 0x10($t4)
    sqv     $v18[0], 0x20($t4)
    b       dif_next
    sqv     $v19[0], 0x30($t4)
dif_mul:
    MAC2    $v16, $v17, $v1[0], $v18, $v19, $v2[0], $v20, $v21
    MAC2    $v18, $v19, $v1[0], $v16, $v17, $v3[0], $v22, $v23
    sqv     $v20[0], 0x00($t4)
    sqv     $v21[0], 0x10($t4)
    sqv     $v22[0], 0x20($t4)
    sqv     $v23[0], 0x30($t4)
dif_next:
    addu    $t1, $t1, $t9
    sltu    $at, $t1, $t5
    bnez    $at, dif_b
    nop
    addiu   $t3, $t3, 64                // next j
    addu    $t2, $t2, $t6
    subu    $at, $t3, dbuf
    sltu    $at, $at, $t8
    bnez    $at, dif_j
    nop
    srl     $t7, $t7, 1                 // next stage
    sltiu   $at, $t7, 2
    beqz    $at, dif_stage
    sll     $t6, $t6, 1
    jr      $ra
    nop

// ---- overlay loader: last in IMEM, the overlay's code (below OVL) goes over the rest -------------
    .global OVL
OVL:
ovl:
    li      $t1, 0
    li      $t2, 63
    DMARD   $t1, $a0, $t2               // its DMEM image at 0
    DMAWAIT
    lw      $t0, 0($zero)
    lw      $t2, 4($zero)
    li      $t1, 0x1000
    DMARD   $t1, $t0, $t2               // its code at IMEM 0
    DMAWAIT
    jr      $zero
    nop
