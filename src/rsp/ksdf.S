// kestrel64-sdk — ksdf: SDF 3D meshing microcode (RSP). docs/SDF3D.md, C side src/gfx/sdf3d.c.
//
// One run does the whole grid, bit-exact with k64_sdf3_run_cpu:
//
// Phase A, field. For every grid row (y, z) and group of 8 points, every primitive of the
// table (DMEM) is evaluated in grid space (Q6, 64 per cell) and combined into the field:
//   sphere   |D| - r                         D = p - centre
//   box      |max(q, 0)| + min(max(q), 0) - r,   q = |R D| - half      (rounded, rotated)
//   capsule  |D - u t| - r,  t = clamp(D . u, 0, L)
//   plane    D . n
// Lengths need no square root: r = rsq(|D|^2) (VRSQ, ~2^31 / |D|), the unit vector
// L = D r >> 16 (Q15) and |D| = D . L. Smooth ops (polynomial smin, k = 2^kk):
//   e = min(|a - b| - k, 0), es = e * -2^(15-kk) (= h, Q15), t = es^2 * 2^(kk-2) (= h^2 k / 4)
//   union  min(a, b) - t      subtraction  max(a, -b) + t      intersection  max(a, b) + t
// then the field is clamped to +-M. A primitive whose AABB (widened by M + k + 2 cells) misses
// the row or the group is skipped: union / subtraction keep the field, intersection empties
// it. Border points are forced to >= 1. Rows (40 values, 80 bytes) go to FIELD.
//
// Phase B, surface nets. Per row of cells (y, z) the 4 field rows around it are DMAed in; per
// group of 8 cells the vertex is the cell centre moved against the trilinear gradient g by
// the mean corner value f: n = g / |g| (Q15), s = f * 256 / |g| (Q6), pos = centre -
// clamp(n s, +-32), normal = n packed 5.6.5, s / t = the two coordinates of the dominant
// axis' plane x UVT (triplanar). The cell's vertices go to the CUR row ring (DMEM) and to
// SCRATCH (RDRAM), from where the next layer reads them back as PREV. Then every grid edge
// from the cell's corner (0,0,0) along +x / +y / +z that changes sign emits a quad of the 4
// cells around it, wound so the front face looks outside: 4 vertices to the staging buffer,
// and per 8 quads a VTX of 32 + 8 TRI2 (constant table) appended to LIST and the vertices to
// VBUF. Up to MAXQ quads (OVERFLOW = 1 past that); the list ends with RET.

// ---- DMEM ------------------------------------------------------------------------------------
    .equ CMDS,   0x100          // VTX + 8 TRI2 of the open chunk (72 bytes), then RET
    .equ VSTAGE, 0x200          // 8 quads x 4 vertices
    .equ AROW,   0x200          // phase A: the field row being built (over VSTAGE)
    .equ F0,     0x480          // phase B: field rows (y, z) (y+1, z) (y, z+1) (y+1, z+1)
    .equ F1,     0x4D0
    .equ F2,     0x520
    .equ F3,     0x570
    .equ PRIMS,  0x600          // phase A: primitive table (32 x 64 bytes)
    .equ VROWS,  0x600          // phase B: CUR0 CUR1 PREV0 PREV1, 32 vertices each
    .equ ROWL,   0xE00          // phase A: row list, 32 x 8 bytes (after PRIMS)
    .equ ROWB,   80             // bytes per field row
    .equ M,      192            // field clamp

    .data
    .org 0x000                  // parameters (physical addresses), written by the CPU
    .global PRIMTAB
PRIMTAB: .word 0
    .global NPRIM
NPRIM:  .word 0
    .global FIELD
FIELD:  .word 0
    .global SCRATCH
SCRATCH: .word 0
    .global VBUF
VBUF:   .word 0
    .global LIST
LIST:   .word 0
    .global MAXQ
MAXQ:   .word 0
    .global DIMS
DIMS:   .word 0                 // nx | ny << 8 | nz << 16 (cells)
    .global COLOR
COLOR:  .word 0
    .global UVT
UVT:    .word 0
    .global QUADS
QUADS:  .word 0                 // results
    .global OVERFLOW
OVERFLOW: .word 0

    .org 0x040
klane:                          // lane x 64
    .half 0, 64, 128, 192, 256, 320, 384, 448
kc:                             // M, -M, 1, 32, -32, >>7 (vmudm), >>3 (vmudm), >>5 (vmudm)
    .half M, -M, 1, 32, -32, 512, 8192, 2048
kc2:                            // normal pack masks, UVT (lane 3, at run time)
    .half 0xF800, 0x07E0, 0x001F, 0, 0, 0, 0, 0

.macro TRI2E a
    .word (0x13 << 24) | ((0x20 + 5 * (\a)) << 16) | ((0x20 + 5 * (\a + 1)) << 8) | (0x20 + 5 * (\a + 2))
    .word (1 << 24) | ((0x20 + 5 * (\a)) << 16) | ((0x20 + 5 * (\a + 2)) << 8) | (0x20 + 5 * (\a + 3))
.endm
    .org CMDS
    .word 0, 0                  // VTX, written per chunk
    TRI2E 0
    TRI2E 4
    TRI2E 8
    TRI2E 12
    TRI2E 16
    TRI2E 20
    TRI2E 24
    TRI2E 28
RETC:
    .word 0x1A000000, 0

// ---- registers -------------------------------------------------------------------------------
    .def vzero  $v0
    .def vlane  $v1
    .def vk     $v2             // kc
    .def vk2    $v3             // kc2
    // phase A
    .def vpx    $v4             // point coordinates (Q6)
    .def vpy    $v5
    .def vpz    $v6
    .def vacc   $v7             // field of the group
    .def vp0    $v8             // primitive record h[0..23]
    .def vp1    $v9
    .def vp2    $v10
    .def vdx    $v11
    .def vdy    $v12
    .def vdz    $v13
    .def vqh    $v14            // |.|^2 high / mid, then unit vector lanes
    .def vqm    $v15
    .def vri    $v16            // rsq result, high / low half
    .def vrf    $v17
    .def vtmp   $v18
    .def vb     $v19            // primitive distance
    .def ve     $v20
    .def vt     $v21
    .def vt2    $v22
    .def vn0    $v23            // next primitive record h[0..7] (a_c1 prefetch)
    .def vak    $v24            // field + k / field - k (smooth combine)
    .def vam    $v25
    .def vox    $v26            // box: outside |max(q, 0)|
    .def voy    $v27
    .def voz    $v28
    // phase B
    .def f000   $v4             // cell corners
    .def f100   $v5
    .def f010   $v6
    .def f110   $v7
    .def f001   $v8
    .def f101   $v9
    .def f011   $v10
    .def f111   $v11
    .def vgx    $v19            // gradient
    .def vgy    $v20
    .def vgz    $v21
    .def vsum   $v22
    .def vt1    $v23
    .def vfm    $v24            // mean corner value
    .def vnx    $v25            // unit normal (Q15)
    .def vny    $v26
    .def vnz    $v27
    .def vsc    $v28            // offset length (Q6)
    .def vcx    $v29            // cell centres
    .def vcy    $v30
    .def vcz    $v31
    .def vqx    $v4             // vertex position (reuses the corners)
    .def vqy    $v5
    .def vqz    $v6
    .def vnorm  $v7
    .def vax    $v8
    .def vay    $v9
    .def vaz    $v10
    .def vs1    $v11
    .def vsu    $v12
    .def vtv    $v13
    .def vcp0   $v12            // quad copies (b_x / quad: every vertex vector is stored)
    .def vcp1   $v13
    .def vcp2   $v14
    .def vcp3   $v15
    .def vx1    $v12            // gradient / corner sum partials (b_g, before the RSQ)
    .def vy1    $v13
    .def vz1    $v14
    .def vx2    $v15
    .def vy2    $v16
    .def vz2    $v17
    .def vx3    $v18
    .def vy3    $v23
    .def vz3    $v24
    .def vm1    $v25
    .def vm2    $v26
    .def vm3    $v27

    .def ry     $s0
    .def rz     $s1
    .def rnx    $s2
    .def rny    $s3
    .def rnz    $s4
    // phase A
    .def gx     $s5             // group: byte offset in the row
    .def gend   $s6
    .def pp     $s7             // primitive
    .def pend   $t8
    .def brd    $k0             // border row
    .def x0     $k1             // first point of the group
    .def lp     $t4             // row list entry
    .def lend   $t5
    .def frow   $a2             // RDRAM field row
    // phase B
    .def nq     $s5             // quads in the open chunk
    .def quads  $s6
    .def maxq   $s7
    .def vbp    $t8             // next VBUF / LIST address
    .def lstp   $k0
    .def ovf    $k1
    .def rowc   $gp             // vertex rows: CUR[y & 1], CUR[(y - 1) & 1], PREV[..]
    .def rowcm  $fp
    .def rowp   $sp
    .def rowpm  $a3
    .def x16    $a0             // cell x * 16
    .def inf    $a1             // corner (0,0,0) inside
    .def dmastat $t9

// DMA DMEM \mem <-> RDRAM \dram, \len = bytes - 1 (registers); waits for room in the queue.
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
    lqv     vlane[0], klane($zero)
    lqv     vk[0], kc($zero)
    lqv     vk2[0], kc2($zero)
    lw      $t0, UVT($zero)
    mtc2    $t0, vk2[6]
    lw      $t0, DIMS($zero)
    andi    rnx, $t0, 0xFF
    srl     rny, $t0, 8
    andi    rny, rny, 0xFF
    srl     rnz, $t0, 16
    andi    rnz, rnz, 0xFF
    // primitive table -> DMEM
    lw      $t1, NPRIM($zero)
    sll     $t1, $t1, 6
    addiu   pend, $t1, PRIMS
    beqz    $t1, a_start
    addiu   $t1, $t1, -1
    li      $t2, PRIMS
    lw      $t3, PRIMTAB($zero)
    DMARD   $t2, $t3, $t1
    DMAWAIT

// ---- phase A: field --------------------------------------------------------------------------
a_start:
    lw      frow, FIELD($zero)
    addiu   gend, rnx, 8                // groups of 8 points: (nx + 1 + 7) / 8, x 16 bytes
    srl     gend, gend, 3
    sll     gend, gend, 4
    li      rz, 0
a_z:
    li      ry, 0
a_y:
    sll     $t0, ry, 6
    mtc2    $t0, vpy[0]
    vor     vpy, vzero, vpy[0]
    sll     $t0, rz, 6
    mtc2    $t0, vpz[0]
    vor     vpz, vzero, vpz[0]
    sltiu   brd, ry, 1                  // border row: y == 0 / ny or z == 0 / nz
    xor     $t1, ry, rny
    sltiu   $t1, $t1, 1
    or      brd, brd, $t1
    sltiu   $t1, rz, 1
    or      brd, brd, $t1
    xor     $t1, rz, rnz
    sltiu   $t1, $t1, 1
    or      brd, brd, $t1
    // Row list: the y / z half of the AABB test only depends on the row, so it runs once here
    // instead of once per group. Entry (8 bytes): pp, x0 limit lo = ax0 - 7, hi = ax1; the
    // group is culled if x0 < lo or x0 > hi; then op. A row-culled intersection stays in the list with
    // lo = 0x7FFF so every group culls it (empties the field); other row-culled prims are dropped.
    li      lp, ROWL
    li      pp, PRIMS
a_l:
    beq     pp, pend, a_ldone
    lh      $t0, 56(pp)
    lh      $t1, 58(pp)
    lh      $t2, 60(pp)
    lh      $t3, 62(pp)
    slt     $t0, ry, $t0
    slt     $t1, $t1, ry
    slt     $t2, rz, $t2
    slt     $t3, $t3, rz
    or      $t0, $t0, $t1
    or      $t2, $t2, $t3
    or      $t0, $t0, $t2               // row culled
    lh      $t1, 52(pp)
    lh      $t2, 54(pp)
    lh      $t3, 50(pp)                 // op
    addiu   $t1, $t1, -7
    beqz    $t0, a_lput
    addiu   $t0, $t3, -2
    bnez    $t0, a_lnext
    li      $t1, 0x7FFF                 // (delay slot, harmless when skipped)
    li      $t2, -0x8000
a_lput:
    sh      pp, 0(lp)
    sh      $t1, 2(lp)
    sh      $t2, 4(lp)
    sh      $t3, 6(lp)
    addiu   lp, lp, 8
a_lnext:
    b       a_l
    addiu   pp, pp, 64
a_ldone:
    move    lend, lp
    li      gx, 0
a_g:
    sll     $t0, gx, 5                  // x0 * 64
    mtc2    $t0, vtmp[0]
    vadd    vpx, vlane, vtmp[0]
    vor     vacc, vzero, vk[0]          // empty: M
    srl     x0, gx, 1
    li      lp, ROWL
a_p:
    beq     lp, lend, a_pdone
    lh      $t0, 2(lp)                  // x half of the AABB test (row list)
    lh      $t1, 4(lp)
    lhu     pp, 0(lp)
    lh      $t3, 6(lp)                  // op (kept in $t3 through the evaluation)
    slt     $t0, x0, $t0
    slt     $t1, $t1, x0
    or      $t0, $t0, $t1
    bnez    $t0, a_cull
    addiu   lp, lp, 8
    lqv     vp0[0], 0(pp)
    lqv     vp1[0], 16(pp)
    lqv     vp2[0], 32(pp)
    lh      $t2, 48(pp)                 // type
    vsub    vdx, vpx, vp0[0]
    vsub    vdy, vpy, vp0[1]
    vsub    vdz, vpz, vp0[2]
a_ev:                                   // $t2 = type, vp0..vp2 and D = p - centre ready
    beqz    $t2, a_sphere
    li      $t1, 1
    beq     $t2, $t1, a_box
    li      $t1, 2
    beq     $t2, $t1, a_caps
    nop
    // Plane: vak / vam = a + k / a - k (a = vacc) for a_c1 here; the other
    // types set them in the gap before their first VRSQ.
    vmulf   vtmp, vdx, vp1[0]           // plane: D . n
    vmacf   vtmp, vdy, vp1[1]
    vadd    vak, vacc, vp0[4]
    vsub    vam, vacc, vp0[4]
    b       a_comb
    vmacf   vb, vdz, vp1[2]
a_sphere:
    vmudh   vtmp, vdx, vdx
    vmadh   vtmp, vdy, vdy
    vmadh   vtmp, vdz, vdz
    vsar    vqh, vqh, vqh[0]
    vsar    vqm, vqm, vqm[1]
    vadd    vak, vacc, vp0[4]           // (VRSQ ignores the accumulator)
    vsub    vam, vacc, vp0[4]
    vrsqh   vri[0], vqh[0]
    vrsql   vrf[0], vqm[0]
    vrsqh   vri[0], vqh[1]
    vrsql   vrf[1], vqm[1]
    vrsqh   vri[1], vqh[2]
    vrsql   vrf[2], vqm[2]
    vrsqh   vri[2], vqh[3]
    vrsql   vrf[3], vqm[3]
    vrsqh   vri[3], vqh[4]
    vrsql   vrf[4], vqm[4]
    vrsqh   vri[4], vqh[5]
    vrsql   vrf[5], vqm[5]
    vrsqh   vri[5], vqh[6]
    vrsql   vrf[6], vqm[6]
    vrsqh   vri[6], vqh[7]
    vrsql   vrf[7], vqm[7]
    vrsqh   vri[7], vzero[0]
    vmudm   vtmp, vdx, vrf
    vmadh   vqh, vdx, vri
    vmudm   vtmp, vdy, vrf
    vmadh   vqm, vdy, vri
    vmudm   vtmp, vdz, vrf
    vmadh   vt2, vdz, vri
    vmulf   vtmp, vdx, vqh
    vmacf   vtmp, vdy, vqm
    vmacf   vb, vdz, vt2
    b       a_comb
    vsub    vb, vb, vp0[3]
a_box:
    vmulf   vtmp, vdx, vp2[0]           // local = R D
    vmacf   vtmp, vdy, vp2[1]
    vmacf   vqh, vdz, vp2[2]
    vmulf   vtmp, vdx, vp2[3]
    vmacf   vtmp, vdy, vp2[4]
    vmacf   vqm, vdz, vp2[5]
    vmulf   vtmp, vdx, vp2[6]
    vmacf   vtmp, vdy, vp2[7]
    vmacf   vt2, vdz, vp1[6]
    vabs    vqh, vqh, vqh               // q = |local| - half
    vabs    vqm, vqm, vqm
    vabs    vt2, vt2, vt2
    vsub    vdx, vqh, vp1[3]
    vsub    vdy, vqm, vp1[4]
    vsub    vdz, vt2, vp1[5]
    vge     vox, vdx, vzero             // outside: |max(q, 0)| (own registers, so the inside
    vge     vt, vdx, vdy                // chain can interleave): inside: min(max(q), 0)
    vge     voy, vdy, vzero
    vge     voz, vdz, vzero
    vmudh   vtmp, vox, vox
    vmadh   vtmp, voy, voy
    vmadh   vtmp, voz, voz
    vsar    vqh, vqh, vqh[0]
    vsar    vqm, vqm, vqm[1]
    vge     vt, vt, vdz
    vadd    vak, vacc, vp0[4]           // (VRSQ ignores the accumulator)
    vrsqh   vri[0], vqh[0]
    vrsql   vrf[0], vqm[0]
    vrsqh   vri[0], vqh[1]
    vrsql   vrf[1], vqm[1]
    vrsqh   vri[1], vqh[2]
    vrsql   vrf[2], vqm[2]
    vrsqh   vri[2], vqh[3]
    vrsql   vrf[3], vqm[3]
    vrsqh   vri[3], vqh[4]
    vrsql   vrf[4], vqm[4]
    vrsqh   vri[4], vqh[5]
    vrsql   vrf[5], vqm[5]
    vrsqh   vri[5], vqh[6]
    vrsql   vrf[6], vqm[6]
    vrsqh   vri[6], vqh[7]
    vrsql   vrf[7], vqm[7]
    vrsqh   vri[7], vzero[0]
    vsub    vam, vacc, vp0[4]
    vlt     ve, vt, vzero
    vmudm   vtmp, vox, vrf
    vmadh   vqh, vox, vri
    vmudm   vtmp, voy, vrf
    vmadh   vqm, voy, vri
    vmudm   vtmp, voz, vrf
    vmadh   vt2, voz, vri
    vmulf   vtmp, vox, vqh
    vmacf   vtmp, voy, vqm
    vmacf   vb, voz, vt2
    vadd    vb, vb, ve
    b       a_comb
    vsub    vb, vb, vp0[3]
a_caps:
    vmulf   vtmp, vdx, vp1[0]           // t = clamp(D . u, 0, L)
    vmacf   vtmp, vdy, vp1[1]
    vmacf   vt, vdz, vp1[2]
    vge     vt, vt, vzero
    vlt     vt, vt, vp0[7]
    vmulf   vqh, vt, vp1[0]             // D - u t (three temporaries: no multiply-to-sub stall)
    vmulf   vqm, vt, vp1[1]
    vmulf   vt2, vt, vp1[2]
    vsub    vdx, vdx, vqh
    vsub    vdy, vdy, vqm
    vsub    vdz, vdz, vt2
    vmudh   vtmp, vdx, vdx
    vmadh   vtmp, vdy, vdy
    vmadh   vtmp, vdz, vdz
    vsar    vqh, vqh, vqh[0]
    vsar    vqm, vqm, vqm[1]
    vadd    vak, vacc, vp0[4]           // (VRSQ ignores the accumulator)
    vsub    vam, vacc, vp0[4]
    vrsqh   vri[0], vqh[0]
    vrsql   vrf[0], vqm[0]
    vrsqh   vri[0], vqh[1]
    vrsql   vrf[1], vqm[1]
    vrsqh   vri[1], vqh[2]
    vrsql   vrf[2], vqm[2]
    vrsqh   vri[2], vqh[3]
    vrsql   vrf[3], vqm[3]
    vrsqh   vri[3], vqh[4]
    vrsql   vrf[4], vqm[4]
    vrsqh   vri[4], vqh[5]
    vrsql   vrf[5], vqm[5]
    vrsqh   vri[5], vqh[6]
    vrsql   vrf[6], vqm[6]
    vrsqh   vri[6], vqh[7]
    vrsql   vrf[7], vqm[7]
    vrsqh   vri[7], vzero[0]
    vmudm   vtmp, vdx, vrf
    vmadh   vqh, vdx, vri
    vmudm   vtmp, vdy, vrf
    vmadh   vqm, vdy, vri
    vmudm   vtmp, vdz, vrf
    vmadh   vt2, vdz, vri
    vmulf   vtmp, vdx, vqh
    vmacf   vtmp, vdy, vqm
    vmacf   vb, vdz, vt2
    vsub    vb, vb, vp0[3]
a_comb:
    addiu   $t1, $t3, -1                // $t3 = op
    bnez    $t1, a_c1
    nop
    vsub    vb, vzero, vb               // subtraction: -b
a_c1:
    // Serial chain (4-cycle vector latency), one link shorter than |a - b| - k:
    //   e = min(max((a - k) - b, b - (a + k)), 0)
    // equals min(|a - b| - k, 0) bit for bit (both sides only saturate when |a - b| >= k, where
    // the sign is kept and e = 0 either way). min / max of (a, b) fill its first gap. Clamp to
    // +-M: a union gives min(a, b) - t <= a <= M and a max op gives max(a, b) + t >= a >= -M
    // (t >= 0), so each needs one side only.
    // The other gaps prefetch the next row list entry (x test, record, D = p - centre into
    // vn0 / vp1 / vp2 / vdx..vdz, none of which the chain reads). Past the end of the list the
    // loads read harmless DMEM garbage that the tails below ignore.
    vsub    vtmp, vam, vb
    lh      $t0, 2(lp)
    vsub    ve, vb, vak
    lh      $t1, 4(lp)
    vlt     vqh, vacc, vb               // min(a, b)
    lhu     $t6, 0(lp)                  // next pp
    vge     vqm, vacc, vb               // max(a, b)
    lh      $t7, 6(lp)                  // next op
    slt     $t0, x0, $t0
    vge     ve, vtmp, ve                // |a - b| - k
    slt     $t1, $t1, x0
    or      $t0, $t0, $t1               // next culled
    lqv     vn0[0], 0($t6)
    vlt     ve, ve, vzero
    lqv     vp1[0], 16($t6)
    lqv     vp2[0], 32($t6)
    lh      $t2, 48($t6)                // next type
    xor     $v1, lp, lend               // 0: list done
    vmudh   ve, ve, vp0[5]              // h (Q15)
    addiu   lp, lp, 8
    vsub    vdx, vpx, vn0[0]
    move    pp, $t6
    vsub    vdy, vpy, vn0[1]
    vsub    vdz, vpz, vn0[2]
    vmulf   ve, ve, ve
    bnez    $t3, a_cmax
    vmulf   vt, ve, vp0[6]              // h^2 k / 4
    vsub    vacc, vqh, vt
    beqz    $v1, a_pdone
    vge     vacc, vacc, vk[1]
    bnez    $t0, a_cull
    move    $t3, $t7
    j       a_ev
    vor     vp0, vzero, vn0
a_cmax:
    vadd    vacc, vqm, vt
    beqz    $v1, a_pdone
    vlt     vacc, vacc, vk[0]
    bnez    $t0, a_cull
    move    $t3, $t7
    j       a_ev
    vor     vp0, vzero, vn0
a_cull:
    addiu   $t0, $t3, -2
    bnez    $t0, a_p
    nop
    j       a_p
    vor     vacc, vzero, vk[0]          // intersection with nothing: empty
a_pdone:
    beqz    brd, a_store
    nop
    vge     vacc, vacc, vk[2]
a_store:
    sqv     vacc[0], AROW(gx)
    addiu   gx, gx, 16
    bne     gx, gend, a_g
    nop
    lh      $t0, AROW($zero)            // x borders: x == 0 and x == nx
    slti    $t1, $t0, 1
    beqz    $t1, a_bx1
    li      $t0, 1
    sh      $t0, AROW($zero)
a_bx1:
    sll     $t2, rnx, 1
    lh      $t0, AROW($t2)
    slti    $t1, $t0, 1
    beqz    $t1, a_out
    li      $t0, 1
    sh      $t0, AROW($t2)
a_out:
    li      $t0, AROW
    li      $t1, ROWB - 1
    DMAWR   $t0, frow, $t1
    DMAWAIT
    addiu   frow, frow, ROWB
    addiu   ry, ry, 1
    slt     $t0, rny, ry
    beqz    $t0, a_y
    nop
    addiu   rz, rz, 1
    slt     $t0, rnz, rz
    beqz    $t0, a_z
    nop

// ---- phase B: surface nets -------------------------------------------------------------------
    lw      $t0, COLOR($zero)           // vertex colour in both CUR rows
    li      $t1, VROWS + 8
    li      $t2, VROWS + 0x400 + 8
b_col:
    sw      $t0, 0($t1)
    addiu   $t1, $t1, 16
    bne     $t1, $t2, b_col
    nop
    li      quads, 0
    li      nq, 0
    li      ovf, 0
    lw      vbp, VBUF($zero)
    lw      lstp, LIST($zero)
    lw      maxq, MAXQ($zero)
    lw      frow, FIELD($zero)
    li      rz, 0
b_z:
    li      ry, 0
b_y:
    andi    $t0, ry, 1                  // ring rows
    sll     $t0, $t0, 9
    xori    $t1, $t0, 0x200
    addiu   rowc, $t0, VROWS
    addiu   rowcm, $t1, VROWS
    addiu   rowp, $t0, VROWS + 0x400
    addiu   rowpm, $t1, VROWS + 0x400
    li      $t0, F0                     // field rows (y, z) (y+1, z) and the same at z + 1
    li      $t1, 2 * ROWB - 1
    DMARD   $t0, frow, $t1
    addiu   $t2, rny, 1                 // (ny + 1) * 80
    sll     $t3, $t2, 6
    sll     $t2, $t2, 4
    addu    $t2, $t2, $t3
    addu    $t3, frow, $t2
    li      $t0, F2
    DMARD   $t0, $t3, $t1
    beqz    rz, b_noprev                // previous layer's row y
    addiu   $t0, rz, -1
    andi    $t0, $t0, 1
    sll     $t0, $t0, 5
    addu    $t0, $t0, ry
    sll     $t0, $t0, 9
    lw      $t3, SCRATCH($zero)
    addu    $t3, $t3, $t0
    li      $t1, 511
    DMARD   rowp, $t3, $t1
b_noprev:
    DMAWAIT
    sll     $t0, ry, 6
    addiu   $t0, $t0, 32
    mtc2    $t0, vcy[0]
    vor     vcy, vzero, vcy[0]
    sll     $t0, rz, 6
    addiu   $t0, $t0, 32
    mtc2    $t0, vcz[0]
    vor     vcz, vzero, vcz[0]
    addiu   $t4, rnx, 7                 // groups of 8 cells, x 16 bytes
    srl     $t4, $t4, 3
    sll     $t4, $t4, 4
    li      $t5, 0
b_g:
    // Scheduled for the 4-cycle vector latency: the gradient and corner sums are trees of
    // independent subs / adds (|f| <= M, so no partial sum can saturate and the order does not
    // change the result), the 5.6.5 normal and |n| fill the gaps of the s chain, and the s / t
    // lanes are stored after the positions so their multiplies have time to finish.
    sll     $t0, $t5, 5                 // centres x
    addiu   $t0, $t0, 32
    mtc2    $t0, vtmp[0]
    addiu   $t1, $t5, F0
    addiu   $t0, $t5, F0 + 2
    lqv     f100[0], 0($t0)
    lqv     f110[0], ROWB($t0)
    lqv     f000[0], 0($t1)
    lrv     f100[0], 16($t0)
    lqv     f010[0], ROWB($t1)
    vadd    vcx, vlane, vtmp[0]
    lqv     f001[0], 2 * ROWB($t1)
    lrv     f110[0], ROWB + 16($t0)
    lqv     f101[0], 2 * ROWB($t0)
    vsub    vgx, f100, f000             // gradient (x 4)
    lrv     f101[0], 2 * ROWB + 16($t0)
    vsub    vgy, f010, f000
    lqv     f011[0], 3 * ROWB($t1)
    vsub    vgz, f001, f000
    vsub    vx1, f110, f010
    lqv     f111[0], 3 * ROWB($t0)
    vsub    vy1, f110, f100
    vsub    vz1, f101, f100
    vsub    vx2, f101, f001
    vadd    vgx, vgx, vx1
    vadd    vgy, vgy, vy1
    lrv     f111[0], 3 * ROWB + 16($t0)
    sll     $t0, $t5, 3                 // vertices of the group
    vadd    vgz, vgz, vz1
    vsub    vy2, f011, f001
    vsub    vz2, f011, f010
    vsub    vx3, f111, f011
    vsub    vy3, f111, f101
    vsub    vz3, f111, f110
    vadd    vm2, f001, f101             // corner sum
    vadd    vm3, f011, f111
    vadd    vgx, vgx, vx2
    vadd    vgy, vgy, vy2
    vadd    vgz, vgz, vz2
    vadd    vsum, f000, f100
    vadd    vm1, f010, f110
    vadd    vm2, vm2, vm3
    vadd    vgx, vgx, vx3
    vadd    vgy, vgy, vy3
    vadd    vgz, vgz, vz3
    vadd    vsum, vsum, vm1
    vmudh   vtmp, vgx, vgx              // RSQ3 vgx vgy vgz, with the sum's last steps inside
    vmadh   vtmp, vgy, vgy
    vmadh   vtmp, vgz, vgz
    vsar    vqh, vqh, vqh[0]
    vsar    vqm, vqm, vqm[1]
    vadd    vsum, vsum, vm2             // (VRSQ ignores the accumulator)
    vrsqh   vri[0], vqh[0]
    vrsql   vrf[0], vqm[0]
    vrsqh   vri[0], vqh[1]
    vrsql   vrf[1], vqm[1]
    vrsqh   vri[1], vqh[2]
    vrsql   vrf[2], vqm[2]
    vrsqh   vri[2], vqh[3]
    vrsql   vrf[3], vqm[3]
    vrsqh   vri[3], vqh[4]
    addu    $t0, $t0, rowc
    vrsql   vrf[4], vqm[4]
    vrsqh   vri[4], vqh[5]
    vrsql   vrf[5], vqm[5]
    vrsqh   vri[5], vqh[6]
    vrsql   vrf[6], vqm[6]
    vrsqh   vri[6], vqh[7]
    vrsql   vrf[7], vqm[7]
    vrsqh   vri[7], vzero[0]
    vmudm   vfm, vsum, vk[6]            // mean corner value
    vmudm   vtmp, vgx, vrf              // n = g / |g|
    vmadh   vnx, vgx, vri
    vmudm   vtmp, vgy, vrf
    vmadh   vny, vgy, vri
    vmudm   vtmp, vgz, vrf
    vmadh   vnz, vgz, vri
    vand    vnorm, vnx, vk2[0]          // normal 5.6.5
    vmudm   vt1, vny, vk[7]
    vmudm   vtmp, vfm, vrf              // s = f * 2^15 / |g| >> 7
    vmadh   vsc, vfm, vri
    vabs    vaz, vnz, vnz
    vand    vt1, vt1, vk2[1]
    vmudm   vtmp, vnz, vk[3]
    vmudm   vsc, vsc, vk[5]
    vabs    vay, vny, vny
    vor     vnorm, vnorm, vt1
    vand    vtmp, vtmp, vk2[2]
    vmulf   vqx, vnx, vsc               // offset, clamped to half a cell
    vmulf   vqy, vny, vsc
    vmulf   vqz, vnz, vsc
    addiu   $t5, $t5, 16
    vor     vnorm, vnorm, vtmp
    vlt     vqx, vqx, vk[3]
    vlt     vqy, vqy, vk[3]
    vlt     vqz, vqz, vk[3]
    vabs    vax, vnx, vnx               // triplanar |n|
    ssv     vnorm[2], 22($t0)
    vge     vqx, vqx, vk[4]
    ssv     vnorm[8], 70($t0)
    vge     vqy, vqy, vk[4]
    ssv     vnorm[6], 54($t0)
    vge     vqz, vqz, vk[4]
    ssv     vnorm[12], 102($t0)
    vge     vx2, vax, vaz               // triplanar s, t (VCC kept until vmrg vs1)
    ssv     vnorm[4], 38($t0)
    ssv     vnorm[10], 86($t0)
    vsub    vqx, vcx, vqx               // position
    vsub    vqz, vcz, vqz
    ssv     vnorm[0], 6($t0)
    ssv     vnorm[14], 118($t0)
    ssv     vqx[0], 0($t0)
    vsub    vqy, vcy, vqy
    ssv     vqx[14], 112($t0)
    ssv     vqz[14], 116($t0)
    vmrg    vs1, vqz, vqx
    vge     vtmp, vay, vx2
    ssv     vqx[2], 16($t0)
    ssv     vqy[8], 66($t0)
    ssv     vqx[8], 64($t0)
    vmrg    vtv, vqz, vqy
    ssv     vqz[0], 4($t0)
    ssv     vqy[6], 50($t0)
    ssv     vqx[10], 80($t0)
    vmrg    vsu, vqx, vs1
    ssv     vqy[4], 34($t0)
    ssv     vqz[12], 100($t0)
    ssv     vqx[4], 32($t0)
    vmudh   vtv, vtv, vk2[3]
    ssv     vqy[14], 114($t0)
    ssv     vqz[10], 84($t0)
    vmudh   vsu, vsu, vk2[3]
    ssv     vqx[6], 48($t0)
    ssv     vqz[4], 36($t0)
    ssv     vqy[10], 82($t0)
    ssv     vtv[8], 78($t0)
    ssv     vsu[12], 108($t0)
    ssv     vqz[2], 20($t0)
    ssv     vsu[0], 12($t0)
    ssv     vqy[12], 98($t0)
    ssv     vtv[14], 126($t0)
    ssv     vtv[2], 30($t0)
    ssv     vsu[4], 44($t0)
    ssv     vqy[2], 18($t0)
    ssv     vsu[2], 28($t0)
    ssv     vqx[12], 96($t0)
    ssv     vqz[8], 68($t0)
    ssv     vtv[4], 46($t0)
    ssv     vsu[14], 124($t0)
    ssv     vsu[8], 76($t0)
    ssv     vtv[10], 94($t0)
    ssv     vtv[12], 110($t0)
    ssv     vsu[6], 60($t0)
    ssv     vqy[0], 2($t0)
    ssv     vtv[6], 62($t0)
    ssv     vqz[6], 52($t0)
    ssv     vtv[0], 14($t0)
    ssv     vsu[10], 92($t0)
    bne     $t5, $t4, b_g
    nop
    // quads of the edges from each cell's corner (0,0,0)
    // All four corner values are loaded up front (no load-use stalls); most cells have no
    // sign change on any of their three edges and take the one early branch.
    li      x16, 0
    li      $t3, 0
b_x:
    lh      $t1, F0($t3)
    lh      $t2, F0 + 2($t3)
    lh      $v0, F1($t3)
    lh      $v1, F2($t3)
    slt     inf, $t1, $zero             // corner (0,0,0) inside
    slt     $t2, $t2, $zero
    slt     $v0, $v0, $zero
    slt     $v1, $v1, $zero
    xor     $t2, $t2, inf               // sign change along +x / +y / +z
    xor     $v0, $v0, inf
    xor     $v1, $v1, inf
    or      $t1, $t2, $v0
    or      $t1, $t1, $v1
    beqz    $t1, b_xn
    addu    $t6, rowc, x16
    beqz    $t2, b_ey
    addu    $t4, rowpm, x16             // +x: (y-1,z-1) (y,z-1) (y,z) (y-1,z)
    addu    $t5, rowp, x16
    jal     quad
    addu    $t7, rowcm, x16
b_ey:
    beqz    $v0, b_ez
    addu    $t4, rowp, x16              // +y: (x-1,z-1) (x-1,z) (x,z) (x,z-1)
    addiu   $t4, $t4, -16
    addiu   $t5, $t6, -16
    jal     quad
    addu    $t7, rowp, x16
b_ez:
    beqz    $v1, b_xn
    addu    $t5, rowcm, x16             // +z: (x-1,y-1) (x,y-1) (x,y) (x-1,y)
    addiu   $t4, $t5, -16
    jal     quad
    addiu   $t7, $t6, -16
b_xn:
    addiu   x16, x16, 16
    sll     $t0, rnx, 4
    bne     x16, $t0, b_x
    srl     $t3, x16, 3
    andi    $t0, rz, 1                  // CUR row -> SCRATCH[z & 1][y]
    sll     $t0, $t0, 5
    addu    $t0, $t0, ry
    sll     $t0, $t0, 9
    lw      $t3, SCRATCH($zero)
    addu    $t3, $t3, $t0
    li      $t1, 511
    DMAWR   rowc, $t3, $t1
    addiu   frow, frow, ROWB
    addiu   ry, ry, 1
    bne     ry, rny, b_y
    nop
    addiu   frow, frow, ROWB            // skip row y = ny
    addiu   rz, rz, 1
    bne     rz, rnz, b_z
    nop
    beqz    nq, b_end
    nop
    jal     flush
    nop
b_end:
    li      $t0, RETC
    li      $t1, 7
    DMAWR   $t0, lstp, $t1
    DMAWAIT
    sw      quads, QUADS($zero)
    sw      ovf, OVERFLOW($zero)
    break

// Quad of the vertices at $t4 $t5 $t6 $t7 (A B C D; inf = 0: A D C B). Clobbers $t2 $t3 $t5 $t7.
quad:
    beq     quads, maxq, quad_full
    sll     $t2, nq, 6
    bnez    inf, quad_ord
    addiu   $t2, $t2, VSTAGE
    move    $t3, $t5
    move    $t5, $t7
    move    $t7, $t3
quad_ord:
    lqv     vcp0[0], 0($t4)             // four registers: no load-to-store stall
    lqv     vcp1[0], 0($t5)
    lqv     vcp2[0], 0($t6)
    lqv     vcp3[0], 0($t7)
    addiu   quads, quads, 1
    sqv     vcp0[0], 0($t2)
    sqv     vcp1[0], 16($t2)
    sqv     vcp2[0], 32($t2)
    sqv     vcp3[0], 48($t2)
    addiu   nq, nq, 1
    li      $t3, 8
    beq     nq, $t3, flush
    nop
    jr      $ra
    nop
quad_full:
    jr      $ra
    li      ovf, 1

// Closes the open chunk: VTX + nq TRI2 to LIST, the vertices to VBUF. Clobbers $t2 $t3.
flush:
    sll     $t2, nq, 10                 // VTX: n = 4 nq, slot 0
    lui     $t3, 0x1200
    or      $t2, $t2, $t3
    sw      $t2, CMDS($zero)
    sw      vbp, CMDS + 4($zero)
    sll     $t2, nq, 6
    addiu   $t2, $t2, -1
    li      $t3, VSTAGE
    DMAWR   $t3, vbp, $t2
    sll     $t2, nq, 3
    addiu   $t2, $t2, 7
    li      $t3, CMDS
    DMAWR   $t3, lstp, $t2
    sll     $t2, nq, 6
    addu    vbp, vbp, $t2
    sll     $t2, nq, 3
    addiu   $t2, $t2, 8
    addu    lstp, lstp, $t2
    li      nq, 0
    DMAWAIT
    jr      $ra
    nop
