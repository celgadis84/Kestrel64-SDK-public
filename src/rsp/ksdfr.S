// kestrel64-sdk — ksdfr: SDF raymarcher microcode (RSP). docs/SDF3D.md, C side src/gfx/sdf3d.c.
//
// Renders rows [Y0, Y1) of a W-pixel-wide RGBA5551 image of the ksdf primitive table by
// sphere tracing, 8 rays (one per lane) at a time, bit-exact with k64_sdf3_ray_cpu. Grid space
// (Q6) as in ksdf. Per pixel:
//   dir = normalize(F + x DX + y DY)              (Q13 basis from the CPU, unit result Q15)
//   t = 0; STEPS times: p = clamp(O + dir t, +-12000), t = clamp(t + scene(p), 0, TMAX)
//   d1 = scene(p), d2 = scene(p + LE)             LE = light x 16 (a quarter cell)
//   I = AMB + max((d2 - d1) x 2048, 0) x KA       (directional derivative towards the light)
//   f = t K >> 16                                 (fog, 1.0 at TMAX)
//   v = I C, v -= f (v - S)  per channel          (surface colour C, sky S, Q15)
//   pixel = r5 g5 b5 1
// scene(p): the primitives in order, as ksdf phase A but with no AABB culling and no clamp
// (empty = 0x4000). Each finished row is DMAed to OUT + y W 2 from a double buffer.

// ---- DMEM ------------------------------------------------------------------------------------
    .equ ROWBUF, 0x200          // two rows of up to 160 pixels
    .equ ROWSZ,  0x140
    .equ PRIMS,  0x600          // primitive table (32 x 64 bytes)

    .data
    .org 0x000                  // parameters, written by the CPU
    .global PRIMTAB
PRIMTAB: .word 0
    .global NPRIM
NPRIM:  .word 0
    .global OUT
OUT:    .word 0
    .org 0x010
    .global RPAR
RPAR:                           // 4 vectors, see the layout below
    .half 0, 0, 0, 0, 0, 0, 0, 0
    .half 0, 0, 0, 0, 0, 0, 0, 0
    .half 0, 0, 0, 0, 0, 0, 0, 0
    .half 0, 0, 0, 0, 0, 0, 0, 0
    .org 0x050
klane:
    .half 0, 1, 2, 3, 4, 5, 6, 7
kc:                             // empty, +-clamp, x 2048, >> 4 (vmudm), >> 9 (vmudm)
    .half 0x4000, 12000, -12000, 2048, 4096, 128, 0, 0
kc2:                            // RGBA5551 masks, alpha
    .half 0xF800, 0x07C0, 0x003E, 1, 0, 0, 0, 0

    .equ STEPS, RPAR + 14
    .equ PW,    RPAR + 54
    .equ PY0,   RPAR + 56
    .equ PY1,   RPAR + 58

// ---- registers -------------------------------------------------------------------------------
    .def vzero  $v0
    .def vlane  $v1
    .def vk     $v2
    .def vk2    $v3
    .def vpx    $v4             // ray point (Q6)
    .def vpy    $v5
    .def vpz    $v6
    .def vacc   $v7             // scene distance
    .def vp0    $v8             // primitive record h[0..23]
    .def vp1    $v9
    .def vp2    $v10
    .def vdx    $v11
    .def vdy    $v12
    .def vdz    $v13
    .def vqh    $v14
    .def vqm    $v15
    .def vri    $v16
    .def vrf    $v17
    .def vtmp   $v18
    .def vb     $v19
    .def ve     $v20
    .def vt     $v21
    .def vt2    $v22
    .def vd1    $v23            // first distance, then intensity
    .def vr0    $v24            // Ox Oy Oz TMAX Kh Kl AMB STEPS
    .def vr1    $v25            // Fx Fy Fz DXx DXy DXz DYx DYy
    .def vr2    $v26            // DYz LEx LEy LEz Cr Cg Cb KA
    .def vr3    $v27            // Sr Sg Sb W Y0 Y1 - -
    .def vdirx  $v28            // unit ray direction (Q15)
    .def vdiry  $v29
    .def vdirz  $v30
    .def vtt    $v31            // ray length, then fog

    .def ry     $s0
    .def ry1    $s1
    .def rw2    $s2             // row bytes
    .def gx     $s3             // first pixel of the group
    .def outp   $s4
    .def buf    $s5
    .def cnt    $s6
    .def steps  $s7
    .def pp     $k0
    .def pend   $k1
    .def dmastat $t9
    .def one    $t4             // constants for the type / op dispatch
    .def two    $t5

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

// p = clamp(O + dir t, +-12000)
.macro RAYPOS
    vmulf   vpx, vdirx, vtt
    vadd    vpx, vpx, vr0[0]
    vmulf   vpy, vdiry, vtt
    vadd    vpy, vpy, vr0[1]
    vmulf   vpz, vdirz, vtt
    vadd    vpz, vpz, vr0[2]
    vlt     vpx, vpx, vk[1]
    vlt     vpy, vpy, vk[1]
    vlt     vpz, vpz, vk[1]
    vge     vpx, vpx, vk[2]
    vge     vpy, vpy, vk[2]
    vge     vpz, vpz, vk[2]
.endm

// One colour channel of the group into vb: C, S = elements of the surface / sky colour.
.macro CHAN c, s
    vmulf   vb, vd1, \c
    vsub    vtmp, vb, \s
    vmulf   vtmp, vtt, vtmp
    vsub    vb, vb, vtmp
.endm

    .text
    .global START
START:
    vxor    vzero, vzero, vzero
    ctc2    $zero, vco
    lqv     vlane[0], klane($zero)
    lqv     vk[0], kc($zero)
    lqv     vk2[0], kc2($zero)
    lqv     vr0[0], RPAR($zero)
    lqv     vr1[0], RPAR + 16($zero)
    lqv     vr2[0], RPAR + 32($zero)
    lqv     vr3[0], RPAR + 48($zero)
    lhu     steps, STEPS($zero)
    lhu     rw2, PW($zero)
    sll     rw2, rw2, 1
    lhu     ry, PY0($zero)
    lhu     ry1, PY1($zero)
    lw      outp, OUT($zero)
    li      buf, ROWBUF
    li      one, 1
    li      two, 2
    li      $t0, 0
r_off:
    beq     $t0, ry, r_offd
    nop
    addu    outp, outp, rw2
    b       r_off
    addiu   $t0, $t0, 1
r_offd:
    lw      $t1, NPRIM($zero)           // primitive table -> DMEM
    sll     $t1, $t1, 6
    addiu   pend, $t1, PRIMS
    beqz    $t1, r_row
    addiu   $t1, $t1, -1
    li      $t2, PRIMS
    lw      $t3, PRIMTAB($zero)
    DMARD   $t2, $t3, $t1
    DMAWAIT

r_row:
    beq     ry, ry1, r_end
    li      gx, 0
r_g:
    mtc2    gx, vtmp[0]                 // ray direction
    vadd    vpx, vlane, vtmp[0]
    mtc2    ry, vtmp[0]
    vor     vpy, vzero, vtmp[0]
    vmudh   vtmp, vpx, vr1[3]
    vmadh   vtmp, vpy, vr1[6]
    vadd    vdx, vtmp, vr1[0]
    vmudh   vtmp, vpx, vr1[4]
    vmadh   vtmp, vpy, vr1[7]
    vadd    vdy, vtmp, vr1[1]
    vmudh   vtmp, vpx, vr1[5]
    vmadh   vtmp, vpy, vr2[0]
    vadd    vdz, vtmp, vr1[2]
    vmudh   vtmp, vdx, vdx
    vmadh   vtmp, vdy, vdy
    vmadh   vtmp, vdz, vdz
    vsar    vqh, vqh, vqh[0]
    vsar    vqm, vqm, vqm[1]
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
    vmadh   vdirx, vdx, vri
    vmudm   vtmp, vdy, vrf
    vmadh   vdiry, vdy, vri
    vmudm   vtmp, vdz, vrf
    vmadh   vdirz, vdz, vri
    vxor    vtt, vtt, vtt
    move    cnt, steps
r_step:
    vmulf   vpx, vdirx, vtt
    vmulf   vpy, vdiry, vtt
    addiu   cnt, cnt, -1
    vmulf   vpz, vdirz, vtt
    vadd    vpx, vpx, vr0[0]
    vadd    vpy, vpy, vr0[1]
    vadd    vpz, vpz, vr0[2]
    vlt     vpx, vpx, vk[1]
    vlt     vpy, vpy, vk[1]
    vlt     vpz, vpz, vk[1]
    vge     vpx, vpx, vk[2]
    vge     vpy, vpy, vk[2]
    vge     vpz, vpz, vk[2]
    jal     scene
    vor     vd1, vzero, vtt             // t before the step
    vadd    vtt, vtt, vacc
    vge     vtt, vtt, vzero
    vlt     vtt, vtt, vr0[3]
    veq     vtmp, vtt, vd1              // no lane moved: every later step is the same (exact stop)
    cfc2    $t0, $vcc                   // compares clear VCC's upper byte: no mask
    xori    $t0, $t0, 0xFF
    beqz    $t0, r_shade
    nop
    bnez    cnt, r_step
    nop
r_shade:
    RAYPOS                              // shading
    jal     scene
    nop
    vor     vd1, vzero, vacc
    vadd    vpx, vpx, vr2[1]
    vadd    vpy, vpy, vr2[2]
    jal     scene
    vadd    vpz, vpz, vr2[3]
    vsub    vtmp, vacc, vd1
    vmudh   vtmp, vtmp, vk[3]
    vge     vtmp, vtmp, vzero
    vmulf   vtmp, vtmp, vr2[7]
    vadd    vd1, vtmp, vr0[6]
    vmudm   vtmp, vtt, vr0[5]           // fog = t K >> 16
    vmadh   vtt, vtt, vr0[4]
    CHAN    vr2[4], vr3[0]              // red: bits 11..15
    vaddc   vpx, vb, vb
    vaddc   vtmp, vzero, vzero          // (clears VCO again)
    vand    vpx, vpx, vk2[0]
    CHAN    vr2[5], vr3[1]              // green: bits 6..10
    vmudm   vtmp, vb, vk[4]
    vand    vtmp, vtmp, vk2[1]
    vor     vpx, vpx, vtmp
    CHAN    vr2[6], vr3[2]              // blue: bits 1..5
    vmudm   vtmp, vb, vk[5]
    vand    vtmp, vtmp, vk2[2]
    vor     vpx, vpx, vtmp
    vor     vpx, vpx, vk2[3]
    sll     $t0, gx, 1
    addu    $t0, $t0, buf
    sqv     vpx[0], 0($t0)
    addiu   gx, gx, 8
    sll     $t0, gx, 1
    bne     $t0, rw2, r_g
    nop
    DMAWAIT                             // previous row done: its buffer is free next row
    addiu   $t1, rw2, -1
    DMAWR   buf, outp, $t1
    addu    outp, outp, rw2
    xori    buf, buf, ROWBUF ^ (ROWBUF + ROWSZ)
    b       r_row
    addiu   ry, ry, 1
r_end:
    DMAWAIT
    break

// vacc = scene(vpx, vpy, vpz). Clobbers vp0..vt2, $t0 $t1 $t2, pp.
// Per primitive: $t0 = type, $t2 = op; pp already points at the next record.
scene:
    vor     vacc, vzero, vk[0]
    li      pp, PRIMS
sc_p:
    beq     pp, pend, sc_done
    lh      $t1, 30(pp)                 // cull radius K (< 0: never); past the end: unused
    lqv     vp0[0], 0(pp)
    lqv     vp1[0], 16(pp)
    lh      $t2, 50(pp)                 // op (union or subtraction when culled)
    lqv     vp2[0], 32(pp)
    lh      $t0, 48(pp)                 // type
sc_pd:
    vsub    vdx, vpx, vp0[0]
    vsub    vdy, vpy, vp0[1]
    vsub    vdz, vpz, vp0[2]
    bltz    $t1, sc_nc0
    addiu   pp, pp, 64
    bnez    $t2, sc_cs
    vsub    vri, vzero, vdx             // -D (vri / vrf / vqm are free until LEN3)
    vadd    vt, vacc, vp1[7]            // union: T = acc + K
sc_cu:
    // Cull test as T^2 - |D|^2 > 0: -|D|^2 (ready early) is summed while T is clamped, T^2 last
    // (one link shorter than adding T (-T)). A saturated -D only makes the test pass more often:
    // the cull stays exact.
    vsub    vrf, vzero, vdy
    vsub    vqm, vzero, vdz
    vmudh   vtmp, vdx, vri
    vge     vt, vt, vzero               // T < 0: any distance passes
    vmadh   vtmp, vdy, vrf
    vmadh   vtmp, vdz, vqm
    vmadh   vtmp, vt, vt
    vlt     vtmp, vzero, vtmp           // some point strictly within T
    cfc2    $t1, $vcc                   // VLT clears VCC's upper byte: no mask
    beqz    $t1, sc_p                   // all points >= T away: no effect on acc
    vmulf   vtmp, vdx, vp1[0]           // plane / capsule: D . n (sphere and box overwrite it)
sc_nc:
    // The delay slots carry D . n on; sphere and box start with a fresh multiply.
    beqz    $t0, sc_sphere
    vmacf   vtmp, vdy, vp1[1]
    beq     $t0, one, sc_box
    vmacf   vb, vdz, vp1[2]
    beq     $t0, two, sc_caps
    vge     vt, vb, vzero               // capsule: clamp D . n (vt is scratch for the plane)
    b       sc_cm1                      // plane: b = D . n
    vadd    vri, vacc, vp0[4]
sc_sphere:
    vmudh   vtmp, vdx, vdx
    vmadh   vtmp, vdy, vdy
    vmadh   vtmp, vdz, vdz
    vsar    vqh, vqh, vqh[0]
    vsar    vqm, vqm, vqm[1]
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
    b       sc_comb
    vsub    vb, vb, vp0[3]
sc_box:
    vmulf   vtmp, vdx, vp2[0]
    vmacf   vtmp, vdy, vp2[1]
    vmacf   vqh, vdz, vp2[2]
    vmulf   vtmp, vdx, vp2[3]
    vmacf   vtmp, vdy, vp2[4]
    vmacf   vqm, vdz, vp2[5]
    vmulf   vtmp, vdx, vp2[6]
    vmacf   vtmp, vdy, vp2[7]
    vmacf   vt2, vdz, vp1[6]
    vabs    vqh, vqh, vqh
    vabs    vqm, vqm, vqm
    vabs    vt2, vt2, vt2
    vsub    vdx, vqh, vp1[3]
    vsub    vdy, vqm, vp1[4]
    vsub    vdz, vt2, vp1[5]
    vge     vtmp, vdx, vdy
    vge     vtmp, vtmp, vdz
    vlt     ve, vtmp, vzero
    vge     vdx, vdx, vzero
    vge     vdy, vdy, vzero
    vge     vdz, vdz, vzero
    vmudh   vtmp, vdx, vdx
    vmadh   vtmp, vdy, vdy
    vmadh   vtmp, vdz, vdz
    vsar    vqh, vqh, vqh[0]
    vsar    vqm, vqm, vqm[1]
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
    vadd    vb, vb, ve
    b       sc_comb
    vsub    vb, vb, vp0[3]
sc_caps:
    vlt     vt, vt, vp0[7]
    vmulf   vtmp, vt, vp1[0]
    vsub    vdx, vdx, vtmp
    vmulf   vtmp, vt, vp1[1]
    vsub    vdy, vdy, vtmp
    vmulf   vtmp, vt, vp1[2]
    vsub    vdz, vdz, vtmp
    vmudh   vtmp, vdx, vdx
    vmadh   vtmp, vdy, vdy
    vmadh   vtmp, vdz, vdz
    vsar    vqh, vqh, vqh[0]
    vsar    vqm, vqm, vqm[1]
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
sc_comb:
    // a +- k first (vri / vrf are free again): they fill the wait for b. Then, as in ksdf,
    //   e = min(max((a - k) - b, b - (a + k)), 0)
    // (one link shorter than min(|a - b| - k, 0); the CPU reference uses the same form), and
    // min / max of (a, b) in the chain's first gap.
    vadd    vri, vacc, vp0[4]
sc_cm1:
    bne     $t2, one, sc_c1
    vsub    vrf, vacc, vp0[4]
    vsub    vb, vzero, vb               // subtraction: -b
sc_c1:
    vsub    vtmp, vrf, vb
    vsub    ve, vb, vri
    vlt     vqh, vacc, vb               // min(a, b)
    vge     vqm, vacc, vb               // max(a, b)
    lqv     vp1[0], 16(pp)              // next record's loads fill the chain's gaps
    vge     ve, vtmp, ve
    lqv     vp2[0], 32(pp)
    lh      $t1, 30(pp)
    vlt     ve, ve, vzero
    lh      $t0, 48(pp)
    vmudh   ve, ve, vp0[5]
    vmulf   ve, ve, ve
    bnez    $t2, sc_cmax
    vmulf   vt, ve, vp0[6]
    b       sc_pq
    vsub    vacc, vqh, vt
sc_cmax:
    vadd    vacc, vqm, vt
sc_pq:
    // After a combine: vp1, vp2, $t1, $t0 of the record at pp are already loaded.
    beq     pp, pend, sc_done
    lqv     vp0[0], 0(pp)
    b       sc_pd
    lh      $t2, 50(pp)
sc_done:
    jr      $ra
    nop
sc_nc0:
    b       sc_nc                       // never culled: start D . n as the cull's delay slot does
    vmulf   vtmp, vdx, vp1[0]
sc_cs:
    vsub    vt, vzero, vacc             // cull, subtraction: T = K - acc
    b       sc_cu
    vadd    vt, vt, vp1[7]
