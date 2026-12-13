// kestrel64-sdk — kpost: post-process microcode (RSP). docs/POST.md, C side src/gfx/post.c.
//
// Filters rows [Y0, Y1) of a W x H RGBA5551 image SRC into DST (same stride), in vertical
// strips of up to 160 pixels, 8 pixels per vector. Bit-exact with k64_post_cpu. Channels are
// worked as c << 10 (0..31744). Per pixel, in this order, each step only if its OPS bit is set:
//   BLUR    b = 0.5 C + 0.125 (L + R + U + D)                     (edges replicated)
//           w = max(sat(|z' - F| K) + W0, 0)                     (z' = (Z & ~3) >> 1)
//           c += mulf(b - c, w)
//   BRIGHT  c = sat(mulf(max(c - BT, 0), BG) x 8)                  (bloom bright pass)
//   GLOW    c = sat(c + glow)                                      (GLOW image, same size)
//   GRADE   c' = sat(2 mulf-chain(r m0 + g m1 + b m2)) + off       (3 x 3 matrix Q14, offsets)
//   CURVE   c' = sat(8 mulf(sat(mulr(sat(mulr(c, A3) + A2), c) + A1), c))   (per-channel cubic,
//           Horner; A = coefficient / 8 in Q15; mulr = mulf without its clamp: the add rides
//           the multiply's accumulator)
//   EDGE    e = sat(max(max(|z'R - z'|, |z'D - z'|) - ET, 0) x EK); c -= mulf(c, e)
//   MIX     c += mulf(prev - c, MA)                                (PREV image: motion trails)
// mulf(a, b) = sat16((2ab + 0x8000) >> 16) (vmulf); a chain vmulf + vmacf keeps one accumulator.
// Pack: c = max(sat(c + 512), 0), top five bits of 15, alpha 1.
//
// DMEM: four source rows (y - 1, y, y + 1 and the prefetched y + 2; ring) and three Z rows (y,
// y + 1, y + 2), each with a 16-byte pad on both sides holding the neighbour strip's pixels or
// the replicated image edge, plus the PREV and GLOW rows and two output rows. One output row
// per iteration: wait for the prefetched rows, load PREV / GLOW row y, prefetch row y + 2,
// filter, DMA the row out (from alternating buffers). DST must differ from SRC when BLUR is on (neighbour strips and
// row y - 1 are read after being filtered otherwise).
// ROW mode (neither BLUR nor EDGE): the rows are one byte range, done in 576-byte chunks with
// two buffer sets (source filtered in place, PREV, GLOW); the next chunk's inputs are read
// while this one is filtered (rw_start .. rw_more, after s_end).

    .equ SW,     160            // strip width (pixels)
    .equ SLOT0,  0x0B0          // source rows: 16 pad + 320 + 16 pad
    .equ SLOT1,  0x210
    .equ SLOT2,  0x370
    .equ ZSLOT0, 0x4D0
    .equ ZSLOT1, 0x630
    .equ PREVB,  0x790
    .equ GLOWB,  0x8D0
    .equ OUTB,   0xA20          // + 16 bytes before it: the pipelined pack's first (dummy) store
    .equ SLOT3,  0xB60          // row prefetch: 4th source slot, 3rd Z slot, 2nd output row
    .equ ZSLOT2, 0xCC0
    .equ OUTB2,  0xE30          // (+ its 16-byte dummy before it)

    .data
    .org 0x000                  // parameters, written by the CPU
    .global SRC
SRC:    .word 0
    .global DST
DST:    .word 0
    .global ZB
ZB:     .word 0
    .global PREV
PREV:   .word 0
    .global GLOW
GLOW:   .word 0
    .global OPS
OPS:    .word 0
    .global PW
PW:     .word 0
    .global PH
PH:     .word 0
    .global PY0
PY0:    .word 0
    .global PY1
PY1:    .word 0
JT:     .word 0, 0, 0, 0, 0, 0, 0   // next step after unpack, blur, bright, glow, grade, edge, curve
SN:     .word 0                 // spare (prefetch) source slot
ZN:     .word 0                 // spare Z slot
OUTC:   .word 0                 // output buffer of the row being filtered
    .org 0x050
    .global PAR
PAR:                            // F K W0 ET EK MA BT BG | m00 m01 m02 m10 m11 m12 m20 m21 |
    .half 0, 0, 0, 0, 0, 0, 0, 0 // m22 offr offg offb A3r A3g A3b - | A2r A2g A2b A1r A1g A1b - -
    .half 0, 0, 0, 0, 0, 0, 0, 0
    .half 0, 0, 0, 0, 0, 0, 0, 0
    .half 0, 0, 0, 0, 0, 0, 0, 0
    .org 0x090
kc0:                            // R / G / B masks, top 5 of 15, >> 1, x 64 (blur B), >> 9 (vmudl), -
    .half 0xF800, 0x07C0, 0x003E, 0x7C00, 0x8000, 64, 0x0080, 0x0001
kc1:                            // << 4, << 9 (vmudh; also the pack round), << 1 (vmudn), 0.5, 0.125 (also >> 4), x 8, Z mask, B | alpha
    .half 16, 512, 2, 0x4000, 0x1000, 8, 0xFFFC, 0x03FF

    .equ OP_BLUR,   1
    .equ OP_BRIGHT, 2
    .equ OP_GLOW,   4
    .equ OP_GRADE,  8
    .equ OP_EDGE,   16
    .equ OP_MIX,    32
    .equ OP_CURVE,  64

// ---- registers -------------------------------------------------------------------------------
    .def vzero  $v0
    .def vk0    $v1
    .def vk1    $v2
    .def vp     $v3             // F K W0 ET EK MA BT BG
    .def vm0    $v4             // grade matrix
    .def vm1    $v5
    .def vc     $v6             // packed: centre, left, right, up, down
    .def vl     $v7
    .def vrr    $v8
    .def vu     $v9
    .def vd     $v10
    .def vr     $v11            // channels << 10
    .def vg     $v12
    .def vb     $v13
    .def vn1    $v14
    .def vn2    $v15
    .def vn3    $v16
    .def vn4    $v17
    .def vt     $v18
    .def vzs    $v19
    .def vw     $v20
    .def vx     $v21
    .def vy     $v22
    .def vqr    $v23            // previous group's channels, half packed (pipelined pack)
    .def vqg    $v24
    .def vqb    $v25
    .def vm2    $v26            // curve A2 A1
    .def vpv    $v27            // mix: this group's packed previous frame (loaded in g_px)
    .def vgl    $v28            // glow: this group's packed glow (loaded in g_px)
    .def vem    $v29            // edge: next group's m (pipelined)
    .def vone   $v30            // 1 in every lane

    .def ry     $s0
    .def ry1    $s1
    .def stride $s2             // W x 2
    .def xb     $s3             // strip start (bytes)
    .def sw2    $s4             // strip width (bytes)
    .def lext   $s5             // 8 if a strip lies left of this one
    .def rext   $s6             // 8 if a strip lies right of this one
    .def ops    $s7
    .def roff   $k0             // y x stride
    .def rh     $k1             // H
    .def sU     $v0             // slot ring (DMEM bases)
    .def sY     $v1
    .def sD     $a2
    .def zY     $a3
    .def zD     $t8
    .def gY     $t3             // group pointers
    .def gU     $t4
    .def gD     $t5
    .def gZ     $t6
    .def gZd    $t7
    .def gP     $gp
    .def gG     $fp
    .def gO     $sp
    .def gEnd   $ra
    .def dmastat $t9
    .def J0     $a0             // pixel loop jump targets (JT), reloaded per row
    .def J1     $a1
    .def J2     $t0
    .def J3     $t2
    .def J4     $t9
    .def J5     $at

// \reg = label if OPS has bit, else unchanged
.macro JSEL reg, bit, label
    andi    $t1, ops, \bit
    beqz    $t1, js\@
    nop
    li      \reg, \label
js\@:
.endm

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

    .text
    .global START
START:
    vxor    vzero, vzero, vzero
    ctc2    $zero, vco
    lqv     vk0[0], kc0($zero)
    lqv     vk1[0], kc1($zero)
    lqv     vp[0], PAR($zero)
    lqv     vm0[0], PAR + 16($zero)
    lqv     vm1[0], PAR + 32($zero)
    lqv     vm2[0], PAR + 48($zero)
    vadd    vone, vzero, vk0[7]
    lw      ops, OPS($zero)
    lw      stride, PW($zero)
    sll     stride, stride, 1
    lw      rh, PH($zero)
    li      $t0, g_pack                 // jump table, built backwards
    JSEL    $t0, OP_MIX, g_mix
    sw      $t0, JT + 20($zero)
    JSEL    $t0, OP_EDGE, g_edge
    sw      $t0, JT + 24($zero)
    JSEL    $t0, OP_CURVE, g_curve
    sw      $t0, JT + 16($zero)
    JSEL    $t0, OP_GRADE, g_grade
    sw      $t0, JT + 12($zero)
    JSEL    $t0, OP_GLOW, g_glow
    sw      $t0, JT + 8($zero)
    JSEL    $t0, OP_BRIGHT, g_bright
    sw      $t0, JT + 4($zero)
    JSEL    $t0, OP_BLUR, g_blur
    sw      $t0, JT + 0($zero)
    andi    $t0, ops, OP_BLUR | OP_EDGE
    beqz    $t0, rw_start               // no neighbours: linear chunks
    li      xb, 0

// ---- strips ----------------------------------------------------------------------------------
s_strip:
    beq     xb, stride, s_end
    subu    sw2, stride, xb
    li      $t0, SW * 2
    sltu    $t1, $t0, sw2
    beqz    $t1, s_w
    nop
    move    sw2, $t0
s_w:
    li      lext, 0
    beqz    xb, s_l
    nop
    li      lext, 8
s_l:
    addu    $t0, xb, sw2
    li      rext, 0
    beq     $t0, stride, s_r
    nop
    li      rext, 8
s_r:
    lw      ry, PY0($zero)
    lw      ry1, PY1($zero)
    li      roff, 0                     // roff = Y0 x stride
    li      $t0, 0
s_off:
    beq     $t0, ry, s_offd
    nop
    addu    roff, roff, stride
    b       s_off
    addiu   $t0, $t0, 1
s_offd:
    li      sU, SLOT0
    li      sY, SLOT1
    li      sD, SLOT2
    li      $t0, SLOT3
    sw      $t0, SN($zero)
    li      zY, ZSLOT0
    li      zD, ZSLOT1
    li      $t0, ZSLOT2
    sw      $t0, ZN($zero)
    li      $t0, OUTB
    sw      $t0, OUTC($zero)
    move    $a0, sU                     // row y - 1 (clamped)
    lw      $a1, SRC($zero)
    addu    $a1, $a1, roff
    beqz    ry, s_up0
    nop
    subu    $a1, $a1, stride
s_up0:
    jal     dma_row
    nop
    move    $a0, sY                     // row y
    lw      $a1, SRC($zero)
    jal     dma_row
    addu    $a1, $a1, roff
    addiu   $t0, ry, 1                  // row y + 1 (clamped); gD = its offset
    move    gD, roff
    beq     $t0, rh, s_dn
    nop
    addu    gD, roff, stride
s_dn:
    move    $a0, sD
    lw      $a1, SRC($zero)
    jal     dma_row
    addu    $a1, $a1, gD
    lw      $a1, ZB($zero)              // Z rows y, y + 1
    beqz    $a1, s_noz
    move    $a0, zY
    jal     dma_row
    addu    $a1, $a1, roff
    move    $a0, zD
    lw      $a1, ZB($zero)
    jal     dma_row
    addu    $a1, $a1, gD
s_noz:
    DMAWAIT
    jal     pad_fix
    move    $a0, sU
    jal     pad_fix
    move    $a0, sY
    jal     pad_fix
    move    $a0, zY

// ---- rows ------------------------------------------------------------------------------------
// Rows y + 1 (source and Z) were prefetched while row y - 1 was filtered (or by the strip
// prologue). Since then only the previous row's output DMA was queued, so once the DMA queue
// is no longer full everything before it, the prefetch included, has landed; the output may
// still be running (its buffer alternates: OUTB / OUTB2). Then PREV / GLOW row y are loaded
// (and waited for: they are read at once) and row y + 2 is prefetched into the spare slots
// (SN, ZN), to land while this row is filtered.
r_row:
    beq     ry, ry1, r_end
    nop
r_wq:
    mfc0    dmastat, SP_DMA_FULL
    bnez    dmastat, r_wq
    nop
    jal     pad_fix
    move    $a0, sD
    jal     pad_fix
    move    $a0, zD
    addiu   $t2, sw2, -1
    andi    $t0, ops, OP_MIX
    beqz    $t0, r_nomix
    lw      $t1, PREV($zero)
    addu    $t1, $t1, roff
    addu    $t1, $t1, xb
    li      $t0, PREVB
    DMARD   $t0, $t1, $t2
r_nomix:
    andi    $t0, ops, OP_GLOW
    beqz    $t0, r_noglow
    lw      $t1, GLOW($zero)
    addu    $t1, $t1, roff
    addu    $t1, $t1, xb
    li      $t0, GLOWB
    DMARD   $t0, $t1, $t2
r_noglow:
    andi    $t0, ops, OP_MIX | OP_GLOW
    beqz    $t0, r_nowait
    nop
    DMAWAIT
r_nowait:
    addiu   $t0, ry, 1                  // prefetch row y + 2 (clamped); gD = its offset
    beq     $t0, rh, r_dn
    move    gD, roff
    addu    gD, gD, stride
    addiu   $t0, ry, 2
    beq     $t0, rh, r_dn
    nop
    addu    gD, gD, stride
r_dn:
    lw      $a0, SN($zero)
    lw      $a1, SRC($zero)
    jal     dma_row
    addu    $a1, $a1, gD
    lw      $a1, ZB($zero)
    beqz    $a1, r_noz
    lw      $a0, ZN($zero)
    jal     dma_row
    addu    $a1, $a1, gD
r_noz:

    addiu   gY, sY, 16
    addiu   gU, sU, 16
    addiu   gD, sD, 16
    addiu   gZ, zY, 16
    addiu   gZd, zD, 16
    li      gP, PREVB
    li      gG, GLOWB
    lw      gO, OUTC($zero)
    addu    gEnd, gO, sw2
    lw      J0, JT + 0($zero)           // dma_row / pad_fix / DMA macros clobber them
    lw      J1, JT + 4($zero)
    lw      J2, JT + 8($zero)
    lw      J3, JT + 12($zero)
    lw      J4, JT + 16($zero)
    lw      J5, JT + 20($zero)
    lqv     vc[0], 0(gY)
    andi    $t1, ops, OP_EDGE           // edge: the row's first m (g_edge computes the rest)
    beqz    $t1, r_noedge
    addiu   $t1, gZ, 2
    lqv     vzs[0], 0(gZ)
    lqv     vx[0], 0($t1)
    lrv     vx[0], 16($t1)
    lqv     vy[0], 0(gZd)
    vand    vzs, vzs, vk1[6]
    vand    vx, vx, vk1[6]
    vand    vy, vy, vk1[6]
    vmudl   vzs, vzs, vk0[4]
    vmudl   vx, vx, vk0[4]
    vmudl   vy, vy, vk0[4]
    vsub    vx, vx, vzs
    vsub    vy, vy, vzs
    vabs    vx, vx, vx
    vabs    vy, vy, vy
    vge     vem, vx, vy
r_noedge:

// ---- 8 pixels --------------------------------------------------------------------------------
// Each enabled step ends with a jump to the next enabled one (J0..J5, from the JT table built
// at START), so disabled steps cost nothing; the last one jumps to g_pack, whose branch back
// to g_px starts packing the group in its delay slot.
// g_px packs the previous group and unpacks this one side by side (no op waits on the one
// before it), advances the group pointers (the steps address the current group at -16) and
// prefetches the next group's pixels into vc. Pack: c = max(sat(c + 512), 0) & 0x7C00, then
// R << 1 | G >> 4 | B >> 9 | alpha summed in the accumulator (vmudn x 2, vmadl x 0x1000,
// vmadl x 0x80; the fields do not overlap, so the sum is the OR and the final vmadl reads it
// out unclamped). Alpha comes from B: B | 0x3FF has bit 9 set, which >> 9 lands in bit 0, and
// its low bits shift out. The store goes to the previous group's slot (gO - 32 after the
// advance): a row's first one hits the dummy 16 bytes before OUTB, the epilogue in g_pack
// stores the last group.
g_px:
    vadd    vqg, vg, vk1[1]
    addiu   gY, gY, 16
    vadd    vqb, vb, vk1[1]
    addiu   gU, gU, 16
    vand    vr, vc, vk0[0]              // unpack this group
    addiu   gD, gD, 16
    vge     vqr, vqr, vzero             // clamp at 0
    addiu   gZ, gZ, 16
    vge     vqg, vqg, vzero
    addiu   gZd, gZd, 16
    vge     vqb, vqb, vzero
    addiu   gP, gP, 16
    vand    vg, vc, vk0[1]
    addiu   gG, gG, 16
    vand    vqr, vqr, vk0[3]            // top five bits
    addiu   gO, gO, 16
    vand    vqg, vqg, vk0[3]
    lqv     vpv[0], -16(gP)             // mix / glow inputs (DMA'd with the row)
    vor     vqb, vqb, vk1[7]            // B | 0x3FF: alpha
    lqv     vgl[0], -16(gG)
    vand    vb, vc, vk0[2]
    lqv     vc[0], 0(gY)                // next group's pixels
    vmudn   vt, vqr, vk1[2]             // R << 1
    vmadl   vt, vqg, vk1[4]             //   + G >> 4
    vmadl   vqr, vqb, vk0[6]            //   + B >> 9 + alpha
    vmudl   vr, vr, vk0[4]
    vmudh   vg, vg, vk1[0]
    vmudh   vb, vb, vk1[1]
    jr      J0
    sqv     vqr[0], -32(gO)

g_blur:
    // b - c = 0.5 c + 0.125 (L + R + U + D) - c, summed in the accumulator exactly as the CPU does
    // it (one rounding, at the end). The neighbours are not unpacked: n << 10 x 0x2000 = n << 23
    // equals the masked field times a constant, so G and B add their four fields first (they fit
    // in 16 bits) and enter with one vmadh (G field = c << 6: x 2 << 16; B field = c << 1:
    // x 64 << 16), and R's four fields (c << 11, too wide to add) enter one by one with vmadn
    // (unsigned field x 0x1000). Same accumulator sums, so the same bits. The weight chain and the
    // field masks interleave; the three accumulator chains run back to back (every vector op
    // writes the accumulator, so nothing may sit inside a chain).
    lqv     vzs[0], -16(gZ)
    lqv     vu[0], -16(gU)
    addiu   $t1, gY, -18
    lqv     vl[0], 0($t1)
    vand    vzs, vzs, vk1[6]            // w = max(sat(|z' - F| K) + W0, 0)
    vand    vn3, vu, vk0[0]
    lqv     vd[0], -16(gD)
    vand    vqr, vu, vk0[1]
    lrv     vl[0], 16($t1)
    vand    vu, vu, vk0[2]
    addiu   $t1, gY, -14
    vmudl   vzs, vzs, vk0[4]
    lqv     vrr[0], 0($t1)
    vand    vqg, vd, vk0[1]
    lrv     vrr[0], 16($t1)
    vand    vx, vl, vk0[1]              // G fields
    vand    vqb, vl, vk0[2]             // B fields
    vsub    vw, vzs, vp[0]
    vand    vy, vrr, vk0[1]
    vand    vn1, vl, vk0[0]             // R fields
    vabs    vw, vw, vw
    vand    vn2, vrr, vk0[0]
    vand    vrr, vrr, vk0[2]
    vand    vl, vd, vk0[2]
    vmudh   vw, vw, vp[1]
    vadd    vx, vx, vy                  // G: L + R
    vadd    vqb, vqb, vrr               // B: L + R
    vadd    vqr, vqr, vqg               // G: U + D
    vadd    vw, vw, vp[2]
    vadd    vu, vu, vl                  // B: U + D
    vand    vn4, vd, vk0[0]
    vadd    vx, vx, vqr                 // G sum
    vge     vw, vw, vzero
    vadd    vqb, vqb, vu                // B sum
    vmulf   vt, vr, vk1[3]              // R: 0.5 c
    vmadn   vt, vn1, vk1[4]
    vmadn   vt, vn2, vk1[4]
    vmadn   vt, vn3, vk1[4]
    vmadn   vt, vn4, vk1[4]
    vmadh   vt, vzero, vzero            // read out (signed clamp of acc >> 16, as vmacf)
    vmulf   vn1, vg, vk1[3]             // G
    vmadh   vn1, vx, vk1[2]
    vmulf   vn2, vb, vk1[3]             // B
    vmadh   vn2, vqb, vk0[5]
    vsub    vt, vt, vr                  // c += mulf(b - c, w)
    vsub    vn1, vn1, vg
    vsub    vn2, vn2, vb
    vmulf   vt, vt, vw
    vmulf   vn1, vn1, vw
    vmulf   vn2, vn2, vw
    vadd    vr, vr, vt
    vadd    vg, vg, vn1
    jr      J1
    vadd    vb, vb, vn2
g_bright:
    vsub    vt, vr, vp[6]
    vsub    vn1, vg, vp[6]
    vsub    vn2, vb, vp[6]
    vge     vt, vt, vzero
    vge     vn1, vn1, vzero
    vge     vn2, vn2, vzero
    vmulf   vt, vt, vp[7]
    vmulf   vn1, vn1, vp[7]
    vmulf   vn2, vn2, vp[7]
    vmudh   vr, vt, vk1[5]
    vmudh   vg, vn1, vk1[5]
    jr      J2
    vmudh   vb, vn2, vk1[5]

g_glow:
    vand    vn1, vgl, vk0[0]              // unpack vgl: R, G, B fields to << 7
    vand    vn2, vgl, vk0[1]
    vand    vn3, vgl, vk0[2]
    vmudl   vn1, vn1, vk0[4]
    vmudh   vn2, vn2, vk1[0]
    vmudh   vn3, vn3, vk1[1]
    vadd    vr, vr, vn1
    vadd    vg, vg, vn2
    jr      J3
    vadd    vb, vb, vn3

g_grade:
    vmulf   vt, vr, vm0[0]
    vmacf   vt, vg, vm0[1]
    vmacf   vx, vb, vm0[2]
    vmulf   vt, vr, vm0[3]
    vmacf   vt, vg, vm0[4]
    vmacf   vy, vb, vm0[5]
    vmulf   vt, vr, vm0[6]
    vmacf   vt, vg, vm0[7]
    vmacf   vb, vb, vm1[0]
    vadd    vr, vx, vx
    vadd    vg, vy, vy
    vadd    vb, vb, vb
    vadd    vr, vr, vm1[1]
    vadd    vg, vg, vm1[2]
    jr      J4
    vadd    vb, vb, vm1[3]

g_edge:
    lqv     vzs[0], 0(gZ)               // A: next group's Z, right, down
    vsub    vt, vem, vp[3]              // B: m - ET
    // c -= mulf(c, e), e = sat(max(m - ET, 0) EK), m = max(|z'(x+1) - z'|, |z'(y+1) - z'|) with
    // z' = (z & ~3) >> 1. Software pipelined: m for the current group was computed by the
    // previous group's edge step (or the row prologue) into vem; this step turns it into e and
    // darkens the colour (stage B) while it computes the next group's m (stage A, EDGEM ops,
    // reading at offset 0 = the next group). The two chains are independent, so they fill each
    // other's latency. At the row end stage A reads past the row (inside DMEM; discarded).
    addiu   $t1, gZ, 2
    lqv     vx[0], 0($t1)
    lrv     vx[0], 16($t1)
    lqv     vy[0], 0(gZd)
    vand    vzs, vzs, vk1[6]
    vge     vt, vt, vzero               // B: max(., 0)
    vand    vx, vx, vk1[6]
    vand    vy, vy, vk1[6]
    vmudh   vt, vt, vp[4]               // B: e = sat(. x EK)
    vmudl   vzs, vzs, vk0[4]
    vmudl   vx, vx, vk0[4]
    vmudl   vy, vy, vk0[4]
    vmulf   vn1, vr, vt                 // B: mulf(c, e)
    vmulf   vn2, vg, vt
    vsub    vx, vx, vzs
    vsub    vy, vy, vzs
    vmulf   vn3, vb, vt
    vsub    vr, vr, vn1                 // B: c -= .
    vabs    vx, vx, vx
    vabs    vy, vy, vy
    vsub    vg, vg, vn2
    vsub    vb, vb, vn3
    jr      J5
    vge     vem, vx, vy                 // A: next group's m

g_curve:
    // c = sat(((c A3 + A2) c + A1) c x 8), Horner, each "x + A" added in the multiply's
    // accumulator: vmulf leaves 2xy + 0x8000, vmadh adds A << 16 (1 x A), the readout clamps
    // once (the CPU reference does the same: no clamp between the product and the add).
    lw      $t1, JT + 24($zero)
    vmulf   vt, vr, vm1[4]
    vmadh   vt, vone, vm2[0]
    vmulf   vn1, vg, vm1[5]
    vmadh   vn1, vone, vm2[1]
    vmulf   vn2, vb, vm1[6]
    vmadh   vn2, vone, vm2[2]
    vmulf   vt, vt, vr
    vmadh   vt, vone, vm2[3]
    vmulf   vn1, vn1, vg
    vmadh   vn1, vone, vm2[4]
    vmulf   vn2, vn2, vb
    vmadh   vn2, vone, vm2[5]
    vmulf   vt, vt, vr
    vmulf   vn1, vn1, vg
    vmulf   vn2, vn2, vb
    vmudh   vr, vt, vk1[5]
    vmudh   vg, vn1, vk1[5]
    jr      $t1
    vmudh   vb, vn2, vk1[5]

g_mix:
    vand    vn1, vpv, vk0[0]              // unpack vpv: R, G, B fields to << 7
    vand    vn2, vpv, vk0[1]
    vand    vn3, vpv, vk0[2]
    vmudl   vn1, vn1, vk0[4]
    vmudh   vn2, vn2, vk1[0]
    vmudh   vn3, vn3, vk1[1]
    vsub    vn1, vn1, vr
    vsub    vn2, vn2, vg
    vsub    vn3, vn3, vb
    vmulf   vn1, vn1, vp[5]
    vmulf   vn2, vn2, vp[5]
    vmulf   vn3, vn3, vp[5]
    vadd    vr, vr, vn1
    vadd    vg, vg, vn2
    vadd    vb, vb, vn3

g_pack:
    bne     gO, gEnd, g_px
    vadd    vqr, vr, vk1[1]             // pack: round (+512) ...
    andi    $t1, ops, OP_BLUR | OP_EDGE
    beqz    $t1, rw_q                   // row mode: quarter or chunk end
    nop
    vadd    vqg, vg, vk1[1]             // epilogue: last group's pack
    vadd    vqb, vb, vk1[1]
    vge     vqr, vqr, vzero
    vge     vqg, vqg, vzero
    vge     vqb, vqb, vzero
    vand    vqr, vqr, vk0[3]
    vand    vqg, vqg, vk0[3]
    vor     vqb, vqb, vk1[7]
    vmudn   vt, vqr, vk1[2]
    vmadl   vt, vqg, vk1[4]
    vmadl   vqr, vqb, vk0[6]
    sqv     vqr[0], -16(gO)

    lw      $t1, DST($zero)             // row out
    addu    $t1, $t1, roff
    addu    $t1, $t1, xb
    lw      $t0, OUTC($zero)
    addiu   $t2, sw2, -1
    DMAWR   $t0, $t1, $t2
    lw      $t0, OUTC($zero)            // next row fills the other output buffer
    xori    $t0, $t0, OUTB ^ OUTB2
    sw      $t0, OUTC($zero)
    lw      $t0, SN($zero)              // ring: U <- Y <- D <- N <- U
    sw      sU, SN($zero)
    move    sU, sY
    move    sY, sD
    move    sD, $t0
    lw      $t0, ZN($zero)              // Z: Y <- D <- N <- Y
    sw      zY, ZN($zero)
    move    zY, zD
    move    zD, $t0
    addu    roff, roff, stride
    b       r_row
    addiu   ry, ry, 1

r_end:
    DMAWAIT
    b       s_strip
    addu    xb, xb, sw2
s_end:
    break

// ---- row mode --------------------------------------------------------------------------------
// Without BLUR / EDGE no pixel reads a neighbour, so rows [Y0, Y1) are one linear run of
// pixels: no strips, pads or Z. Chunks of RC bytes, filtered in place (the pipelined pack
// stores group g - 1 after group g + 1 was loaded; the first store hits the 16 bytes of slack
// before the buffer), two buffer sets (source, PREV, GLOW) alternating. While chunk i is
// filtered, chunk i + 1's inputs go out one per quarter (source at the start, PREV after the
// first quarter, GLOW after the second), so each DMA finds the queue drained; chunk i's write
// queues behind them. At the next chunk's start the queue being not full means everything
// but that write has landed. Registers: ry bytes left (this chunk included), roff this
// chunk's byte offset in the images, sw2 its size, rh the next one's (0 = none), zY its
// offset, sU / sD this / next buffer set, ry1 this chunk's DMEM end, sY next input to issue.
    .equ RC,    576             // chunk bytes (288 pixels)
    .equ RQ,    144             // quarter
    .equ RSET,  0x250           // second buffer set: + RSET
    .equ RIN,   0x0C0           // source = output (16 bytes of slack before each set's)
    .equ RPV,   0x560
    .equ RGL,   0xA00           // set 1 ends at 0xE90

// DMA RC-chunk input: DMEM buf + set <- img + off, len bytes
.macro RWRD buf, img, set, off, len
    li      $t0, \buf
    addu    $t0, $t0, \set
    lw      $t1, \img($zero)
    addu    $t1, $t1, \off
    addiu   $t2, \len, -1
    DMARD   $t0, $t1, $t2
.endm

rw_start:
    lw      $t3, PY0($zero)             // roff = Y0 x stride, ry = (Y1 - Y0) x stride
    lw      $t4, PY1($zero)
    li      roff, 0
    li      ry, 0
    li      $t0, 0
rw_mul:
    beq     $t0, $t4, rw_muld
    sltu    $t1, $t0, $t3
    beqz    $t1, rw_mrem
    addiu   $t0, $t0, 1
    b       rw_mul
    addu    roff, roff, stride
rw_mrem:
    b       rw_mul
    addu    ry, ry, stride
rw_muld:
    li      $t0, 2                      // SN = first input after the source: 0 PREV, 1 GLOW, 2 none
    andi    $t1, ops, OP_GLOW
    beqz    $t1, rw_s1
    nop
    li      $t0, 1
rw_s1:
    andi    $t1, ops, OP_MIX
    beqz    $t1, rw_s2
    nop
    li      $t0, 0
rw_s2:
    sw      $t0, SN($zero)
    beqz    ry, s_end
    li      sU, 0
    move    sw2, ry                     // first chunk: min(RC, ry), all its inputs, wait
    sltiu   $t0, sw2, RC + 1
    bnez    $t0, rw_f
    nop
    li      sw2, RC
rw_f:
    RWRD    RIN, SRC, sU, roff, sw2
    andi    $t0, ops, OP_MIX
    beqz    $t0, rw_fm
    nop
    RWRD    RPV, PREV, sU, roff, sw2
rw_fm:
    andi    $t0, ops, OP_GLOW
    beqz    $t0, rw_fg
    nop
    RWRD    RGL, GLOW, sU, roff, sw2
rw_fg:
    DMAWAIT

rw_chunk:
    mfc0    dmastat, SP_DMA_FULL        // inputs landed (only the last write may still run)
    bnez    dmastat, rw_chunk
    subu    rh, ry, sw2                 // next chunk: min(RC, rest)
    sltiu   $t0, rh, RC + 1
    bnez    $t0, rw_n
    xori    sD, sU, RSET
    li      rh, RC
rw_n:
    lw      sY, SN($zero)               // first input to issue after the source
    beqz    rh, rw_nn
    addu    zY, roff, sw2
    RWRD    RIN, SRC, sD, zY, rh
rw_nn:
    addiu   gY, sU, RIN
    move    gO, gY
    addiu   gP, sU, RPV
    addiu   gG, sU, RGL
    addu    ry1, gY, sw2
    lqv     vc[0], 0(gY)
    move    $t0, gO
rw_end:                                 // gEnd = min(t0 + RQ, chunk end) if an input is pending
    beqz    rh, rw_ce
    sltiu   $t1, sY, 2
    beqz    $t1, rw_ce
    addiu   gEnd, $t0, RQ
    sltu    $t1, gEnd, ry1
    bnez    $t1, rw_go
    nop
rw_ce:
    move    gEnd, ry1
rw_go:
    lw      J0, JT + 0($zero)
    lw      J1, JT + 4($zero)
    lw      J2, JT + 8($zero)
    lw      J3, JT + 12($zero)
    lw      J4, JT + 16($zero)
    j       g_px
    lw      J5, JT + 20($zero)

// g_pack fell through (gO == gEnd); vqr already holds its rounded R
rw_q:
    beq     gO, ry1, rw_cend
    nop
    jal     rw_more                     // clobbers gEnd ($ra): rebuilt from gO
    nop
    b       rw_end
    move    $t0, gO

rw_cend:
    vadd    vqg, vg, vk1[1]             // last group's pack (as g_pack's epilogue)
    vadd    vqb, vb, vk1[1]
    vge     vqr, vqr, vzero
    vge     vqg, vqg, vzero
    vge     vqb, vqb, vzero
    vand    vqr, vqr, vk0[3]
    vand    vqg, vqg, vk0[3]
    vor     vqb, vqb, vk1[7]
    vmudn   vt, vqr, vk1[2]
    vmadl   vt, vqg, vk1[4]
    vmadl   vqr, vqb, vk0[6]
    sqv     vqr[0], -16(gO)
    beqz    rh, rw_w
    nop
rw_rest:                                // inputs of the next chunk not issued yet
    sltiu   $t0, sY, 2
    beqz    $t0, rw_w
    nop
    jal     rw_more
    nop
    b       rw_rest
    nop
rw_w:
    addiu   $t0, sU, RIN                // chunk out
    lw      $t1, DST($zero)
    addu    $t1, $t1, roff
    addiu   $t2, sw2, -1
    DMAWR   $t0, $t1, $t2
    subu    ry, ry, sw2
    move    roff, zY
    move    sU, sD
    bnez    ry, rw_chunk
    move    sw2, rh
    DMAWAIT
    break

// Issue the next chunk's pending input sY (0 PREV, 1 GLOW; < 2 only for enabled ones).
rw_more:
    bnez    sY, rw_m1
    nop
    RWRD    RPV, PREV, sD, zY, rh
    andi    $t0, ops, OP_GLOW
    beqz    $t0, rw_mx
    li      sY, 2
    jr      $ra
    li      sY, 1
rw_m1:
    RWRD    RGL, GLOW, sD, zY, rh
    li      sY, 2
rw_mx:
    jr      $ra
    nop

// DMA the strip of one row (with its neighbour pads) into slot a0 from row start a1.
dma_row:
    addiu   $t0, $a0, 16
    subu    $t0, $t0, lext
    addu    $t1, $a1, xb
    subu    $t1, $t1, lext
    addu    $t2, sw2, lext
    addu    $t2, $t2, rext
    addiu   $t2, $t2, -1
    DMARD   $t0, $t1, $t2
    jr      $ra
    nop

// Replicate the image edge into the pads of slot a0 where no neighbour strip exists.
pad_fix:
    bnez    lext, pf_r
    nop
    lhu     $t0, 16($a0)
    sh      $t0, 14($a0)
pf_r:
    bnez    rext, pf_d
    addu    $t1, $a0, sw2
    lhu     $t0, 14($t1)
    sh      $t0, 16($t1)
pf_d:
    jr      $ra
    nop
