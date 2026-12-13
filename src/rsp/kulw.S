// kestrel64-sdk — kulw: the windowed overlap-add, M/S and PCM of one stereo ULC block on the RSP,
// bit for bit lapwin + ms_lapwin (src/audio/ulc_dec.c) for blocks of one whole transform per
// channel (n = ULCD_MAXN) with an overlap ov of n, 0 or 64 .. n / 2: the first W_FC chunks of
// 32 i (flat = (n - ov) / 2 of them) are the flat part, out_c[i] = a, out_c[n - 1 - i] = b, so
//   l = clamp((a_m + a_s + 256) >> 9), r = clamp((a_m - a_s + 256) >> 9) (b the same), as
//   128 (x + 256) in the accumulator; the rest is windowed with W_WIN's (c, s) of j = i - flat
//   (d->win_t when ov = n, else a table the CPU fills).
//
// Not loaded on its own: kulc's last transform of a job loads it over its own IMEM (P_OVL) and
// jumps to 0 with this DMEM image (W_*) at 0. Per i < H = n / 2, channel c (0 mid, 1 side):
//   a = lap_c[H - 1 - i], b = t_c[H + i], (c, s) = win_t[2 i, 2 i + 1]
//   out_c[i] = mulq(a, c) - mulq(b, s), out_c[n - 1 - i] = mulq(a, s) + mulq(b, c)
//   l = pcm(out_0 + out_1), r = pcm(out_0 - out_1); then lap_c[i] = t_c[i] for i < H.
// mulq(a, b) = 2 hi32(a b) + 1, so with h = hi32 of each product:
//   l[i] = clamp((h1m - h2m + h1s - h2s + 128) >> 8), r[i] = clamp((h1m - h2m - h1s + h2s + 128) >> 8)
//   l[n-1-i] = clamp((h3m + h4m + h3s + h4s + 130) >> 8), r[n-1-i] = clamp((h3m + h4m - h3s - h4s + 128) >> 8)
// hi32(x y), x, y 32-bit as (hi, lo) planes: vmudl lo lo, vmadm hi lo, vmadn lo hi, vmadh hi hi
// leaves floor(x y / 2^16) in the accumulator (the dropped low half of lo lo only carries into
// bits < 32 of the product), its bits 47..16 are hi32. The sums: accumulator again, x 256 per
// term, vmadh's clamp of bits 47..16 is pcm's.
// Lanes are loaded straight from the DMA'd words (lsv: hi / lo halfwords), 8 i per group, 32
// per chunk; the second half's lanes run backwards and are stored lane by lane (ssv).

    .equ RA0, 0x100                 // lap_0 chunk (32 words)
    .equ RB0, 0x180                 // t_0 chunk
    .equ RA1, 0x200
    .equ RB1, 0x280
    .equ RW,  0x300                 // win_t chunk (32 pairs)
    .equ OL1, 0x400                 // l, r of the first half (32 samples each), then the second
    .equ OR1, 0x440
    .equ OL2, 0x480
    .equ OR2, 0x4C0
    .equ LBUF, 0x500                // lap copy (2 KB)

    .data
    .org 0x000
    .global W_CODE
W_CODE:  .word 0                    // RDRAM: this code (kulc's loader)
W_CLEN:  .word 0                    // its bytes - 1
W_T0:    .word 0                    // RDRAM: transforms (n words), in place of the coefficients
W_T1:    .word 0
W_LAP0:  .word 0                    // RDRAM: laps (H words), rewritten
W_LAP1:  .word 0
W_WIN:   .word 0                    // RDRAM: win_t (H cos, sin pairs, Q31)
W_L:     .word 0                    // RDRAM: s16 output (n samples per channel)
W_R:     .word 0
W_H:     .word 0                    // n / 2
W_FC:    .word 0                    // flat chunks: (n - ov) / 64
    .org 0x040
    .global W_END
W_END:

    .def dmastat $k1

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

// (oh, ol) = hi32((xh, xl) (yh, yl))
.macro PROD xh, xl, yh, yl, oh, ol
    vmudl   $v30, \xl, \yl
    vmadm   $v30, \xh, \yl
    vmadn   $v30, \xl, \yh
    vmadh   $v30, \xh, \yh
    vsar    \oh, \oh, \oh[0]
    vsar    \ol, \ol, \ol[1]
.endm

// accumulator += k (h, l), k = $v31[sg]: [0] 256, [1] -256, [2] 128, [4] -128
.macro ACC h, l, sg, out
    vmadn   $v30, \l, $v31[\sg]
    vmadh   \out, \h, $v31[\sg]
.endm

    .text
    .global START
START:
    vxor    $v27, $v27, $v27
    li      $t0, 256
    mtc2    $t0, $v31[0]
    li      $t0, -256
    mtc2    $t0, $v31[2]
    li      $t0, 128
    mtc2    $t0, $v31[4]
    li      $t0, 130
    mtc2    $t0, $v31[6]
    li      $t0, -128
    mtc2    $t0, $v31[8]
    vor     $v29, $v27, $v31[2]         // 128 in every lane
    vor     $v28, $v27, $v31[3]         // 130
    lw      $s8, W_H($zero)
    sll     $t0, $s8, 2                 // 4 H
    lw      $s1, W_LAP0($zero)
    addu    $s1, $s1, $t0
    addiu   $s1, $s1, -128              // lap_0 + 4 (H - 32 - i0)
    lw      $s3, W_LAP1($zero)
    addu    $s3, $s3, $t0
    addiu   $s3, $s3, -128
    lw      $s2, W_T0($zero)
    addu    $s2, $s2, $t0               // t_0 + 4 (H + i0)
    lw      $s4, W_T1($zero)
    addu    $s4, $s4, $t0
    lw      $s5, W_WIN($zero)           // win + 8 i0
    sll     $t0, $s8, 2                 // 2 n = 4 H bytes of s16
    lw      $s6, W_L($zero)             // l + 2 i0
    addu    $s7, $s6, $t0
    addiu   $s7, $s7, -64               // l + 2 (n - 32 - i0)
    lw      $t8, W_R($zero)
    addu    $t9, $t8, $t0
    addiu   $t9, $t9, -64
    srl     $s0, $s8, 5                 // chunks
    lw      $gp, W_FC($zero)
chunk:
    sltu    $t3, $zero, $gp             // a flat chunk: no window
    subu    $gp, $gp, $t3
    li      $t1, RA0
    li      $t2, 127
    DMARD   $t1, $s1, $t2
    li      $t1, RB0
    DMARD   $t1, $s2, $t2
    li      $t1, RA1
    DMARD   $t1, $s3, $t2
    li      $t1, RB1
    DMARD   $t1, $s4, $t2
    bnez    $t3, nowin
    li      $t1, RW
    li      $t2, 255
    DMARD   $t1, $s5, $t2
nowin:
    DMAWAIT
    li      $a0, RA0 + 4 * 24           // group 0: lap words 31 .. 24 (backwards)
    li      $a1, RB0
    li      $a2, RA1 + 4 * 24
    li      $a3, RB1
    li      $t4, RW
    li      $t5, OL1
    li      $t7, OL2 + 2 * 24
    li      $t6, 4                      // groups
group:
    lsv     $v0[0], 28($a0)
    lsv     $v1[0], 30($a0)
    lsv     $v2[0], 0($a1)
    lsv     $v3[0], 2($a1)
    lsv     $v4[0], 28($a2)
    lsv     $v5[0], 30($a2)
    lsv     $v6[0], 0($a3)
    lsv     $v7[0], 2($a3)
    lsv     $v8[0], 0($t4)
    lsv     $v9[0], 2($t4)
    lsv     $v10[0], 4($t4)
    lsv     $v11[0], 6($t4)
    lsv     $v0[2], 24($a0)
    lsv     $v1[2], 26($a0)
    lsv     $v2[2], 4($a1)
    lsv     $v3[2], 6($a1)
    lsv     $v4[2], 24($a2)
    lsv     $v5[2], 26($a2)
    lsv     $v6[2], 4($a3)
    lsv     $v7[2], 6($a3)
    lsv     $v8[2], 8($t4)
    lsv     $v9[2], 10($t4)
    lsv     $v10[2], 12($t4)
    lsv     $v11[2], 14($t4)
    lsv     $v0[4], 20($a0)
    lsv     $v1[4], 22($a0)
    lsv     $v2[4], 8($a1)
    lsv     $v3[4], 10($a1)
    lsv     $v4[4], 20($a2)
    lsv     $v5[4], 22($a2)
    lsv     $v6[4], 8($a3)
    lsv     $v7[4], 10($a3)
    lsv     $v8[4], 16($t4)
    lsv     $v9[4], 18($t4)
    lsv     $v10[4], 20($t4)
    lsv     $v11[4], 22($t4)
    lsv     $v0[6], 16($a0)
    lsv     $v1[6], 18($a0)
    lsv     $v2[6], 12($a1)
    lsv     $v3[6], 14($a1)
    lsv     $v4[6], 16($a2)
    lsv     $v5[6], 18($a2)
    lsv     $v6[6], 12($a3)
    lsv     $v7[6], 14($a3)
    lsv     $v8[6], 24($t4)
    lsv     $v9[6], 26($t4)
    lsv     $v10[6], 28($t4)
    lsv     $v11[6], 30($t4)
    lsv     $v0[8], 12($a0)
    lsv     $v1[8], 14($a0)
    lsv     $v2[8], 16($a1)
    lsv     $v3[8], 18($a1)
    lsv     $v4[8], 12($a2)
    lsv     $v5[8], 14($a2)
    lsv     $v6[8], 16($a3)
    lsv     $v7[8], 18($a3)
    lsv     $v8[8], 32($t4)
    lsv     $v9[8], 34($t4)
    lsv     $v10[8], 36($t4)
    lsv     $v11[8], 38($t4)
    lsv     $v0[10], 8($a0)
    lsv     $v1[10], 10($a0)
    lsv     $v2[10], 20($a1)
    lsv     $v3[10], 22($a1)
    lsv     $v4[10], 8($a2)
    lsv     $v5[10], 10($a2)
    lsv     $v6[10], 20($a3)
    lsv     $v7[10], 22($a3)
    lsv     $v8[10], 40($t4)
    lsv     $v9[10], 42($t4)
    lsv     $v10[10], 44($t4)
    lsv     $v11[10], 46($t4)
    lsv     $v0[12], 4($a0)
    lsv     $v1[12], 6($a0)
    lsv     $v2[12], 24($a1)
    lsv     $v3[12], 26($a1)
    lsv     $v4[12], 4($a2)
    lsv     $v5[12], 6($a2)
    lsv     $v6[12], 24($a3)
    lsv     $v7[12], 26($a3)
    lsv     $v8[12], 48($t4)
    lsv     $v9[12], 50($t4)
    lsv     $v10[12], 52($t4)
    lsv     $v11[12], 54($t4)
    lsv     $v0[14], 0($a0)
    lsv     $v1[14], 2($a0)
    lsv     $v2[14], 28($a1)
    lsv     $v3[14], 30($a1)
    lsv     $v4[14], 0($a2)
    lsv     $v5[14], 2($a2)
    lsv     $v6[14], 28($a3)
    lsv     $v7[14], 30($a3)
    lsv     $v8[14], 56($t4)
    lsv     $v9[14], 58($t4)
    lsv     $v10[14], 60($t4)
    lsv     $v11[14], 62($t4)
    bnez    $t3, flat
    nop
    // first half: h1 = a c, h2 = b s per channel
    PROD    $v0, $v1, $v8, $v9, $v12, $v13
    PROD    $v2, $v3, $v10, $v11, $v14, $v15
    PROD    $v4, $v5, $v8, $v9, $v16, $v17
    PROD    $v6, $v7, $v10, $v11, $v18, $v19
    vmudn   $v30, $v29, $v31[0]
    ACC     $v12, $v13, 0, $v30
    ACC     $v14, $v15, 1, $v30
    ACC     $v16, $v17, 0, $v30
    ACC     $v18, $v19, 1, $v20
    vmudn   $v30, $v29, $v31[0]
    ACC     $v12, $v13, 0, $v30
    ACC     $v14, $v15, 1, $v30
    ACC     $v16, $v17, 1, $v30
    ACC     $v18, $v19, 0, $v21
    // second half: h3 = a s, h4 = b c
    PROD    $v0, $v1, $v10, $v11, $v12, $v13
    PROD    $v2, $v3, $v8, $v9, $v14, $v15
    PROD    $v4, $v5, $v10, $v11, $v16, $v17
    PROD    $v6, $v7, $v8, $v9, $v18, $v19
    vmudn   $v30, $v28, $v31[0]
    ACC     $v12, $v13, 0, $v30
    ACC     $v14, $v15, 0, $v30
    ACC     $v16, $v17, 0, $v30
    ACC     $v18, $v19, 0, $v22
    vmudn   $v30, $v29, $v31[0]
    ACC     $v12, $v13, 0, $v30
    ACC     $v14, $v15, 0, $v30
    ACC     $v16, $v17, 1, $v30
    ACC     $v18, $v19, 1, $v23
store:
    sqv     $v20[0], 0($t5)
    sqv     $v21[0], 0x40($t5)
    ssv     $v22[0], 14($t7)
    ssv     $v23[0], 78($t7)
    ssv     $v22[2], 12($t7)
    ssv     $v23[2], 76($t7)
    ssv     $v22[4], 10($t7)
    ssv     $v23[4], 74($t7)
    ssv     $v22[6], 8($t7)
    ssv     $v23[6], 72($t7)
    ssv     $v22[8], 6($t7)
    ssv     $v23[8], 70($t7)
    ssv     $v22[10], 4($t7)
    ssv     $v23[10], 68($t7)
    ssv     $v22[12], 2($t7)
    ssv     $v23[12], 66($t7)
    ssv     $v22[14], 0($t7)
    ssv     $v23[14], 64($t7)
    addiu   $a0, $a0, -32
    addiu   $a1, $a1, 32
    addiu   $a2, $a2, -32
    addiu   $a3, $a3, 32
    addiu   $t4, $t4, 64
    addiu   $t5, $t5, 16
    addiu   $t6, $t6, -1
    bnez    $t6, group
    addiu   $t7, $t7, -16
    li      $t2, 63
    li      $t1, OL1
    DMAWR   $t1, $s6, $t2
    li      $t1, OR1
    DMAWR   $t1, $t8, $t2
    li      $t1, OL2
    DMAWR   $t1, $s7, $t2
    li      $t1, OR2
    DMAWR   $t1, $t9, $t2
    addiu   $s1, $s1, -128
    addiu   $s3, $s3, -128
    addiu   $s2, $s2, 128
    addiu   $s4, $s4, 128
    bnez    $t3, flatc
    nop
    addiu   $s5, $s5, 256
flatc:
    addiu   $s6, $s6, 64
    addiu   $t8, $t8, 64
    addiu   $s7, $s7, -64
    addiu   $t9, $t9, -64
    addiu   $s0, $s0, -1
    bnez    $s0, chunk
    nop
    DMAWAIT
    // the laps: lap_c[i] = t_c[i], i < H, 2 KB at a time
    lw      $a0, W_T0($zero)
    lw      $a1, W_LAP0($zero)
    jal     lapcopy
    nop
    lw      $a0, W_T1($zero)
    lw      $a1, W_LAP1($zero)
    jal     lapcopy
    nop
    break

// flat group: l, r of a (first half) and of b (second half), accumulator 128 x + 32768
flat:
    vmudn   $v30, $v29, $v31[0]
    ACC     $v0, $v1, 2, $v30
    ACC     $v4, $v5, 2, $v20
    vmudn   $v30, $v29, $v31[0]
    ACC     $v0, $v1, 2, $v30
    ACC     $v4, $v5, 4, $v21
    vmudn   $v30, $v29, $v31[0]
    ACC     $v2, $v3, 2, $v30
    ACC     $v6, $v7, 2, $v22
    vmudn   $v30, $v29, $v31[0]
    ACC     $v2, $v3, 2, $v30
    ACC     $v6, $v7, 4, $v23
    j       store
    nop

lapcopy:
    sll     $t3, $s8, 2                 // 4 H bytes
    li      $t1, LBUF
    li      $t2, 2047
lc_next:
    DMARD   $t1, $a0, $t2
    DMAWAIT
    DMAWR   $t1, $a1, $t2
    DMAWAIT
    addiu   $a0, $a0, 2048
    addiu   $a1, $a1, 2048
    addiu   $t3, $t3, -2048
    bgtz    $t3, lc_next
    nop
    jr      $ra
    nop
