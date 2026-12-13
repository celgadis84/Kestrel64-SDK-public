// ---- bones overlay -----------------------------------------------------------------------------
// BONES (VIEWPORT sub-op 8, K64_KGFX_MS_BONES; entered from the cold overlay, cold.S ms_bones):
// the per-frame matrices and light directions of a skinned model (k64_model_prepare), done here
// instead of on the CPU. w1 = RDRAM address of a k64_kgfx_bones_t (16-aligned, include/k64/kgfx.h):
//   +0   dst   RDRAM, 16-aligned: nvb k64_kgfx_mtxlights_t; per bone its first len + 1 bytes are
//              written (the matrix, then the light directions), colours / ambient stay
//   +4   src   RDRAM, 8-aligned: nvb k64_mtxfx_t S (vertex space -> object space)
//   +8   nvb   > 0
//   +12  kshift u16: 65536 >> s (s 1..16), the matrix result is (M x S) >> s
//   +14  len   u16, bytes written per bone - 1: 63 (matrix) or 111 (matrix + light directions)
//   +16  m     k64_mtxfx_t M: object space -> clip space (view-projection x world), times 2^s
//              (a small clip matrix keeps 16 more bits than s15.16 holds; the >> s floors)
//   +80  dir   s16[3][8]: object-space light directions, Q14 unit (k64_kgfx_lights_view_dirs)
// Per bone: dst.mtx = M x S (s15.16, the matrix stack's product) and dst.dir = normalize(S^T x
// dir) with the normal decode compensation, as k64_kgfx_lights_dir with S as the model matrix
// (the code of cold.S ms_lights). Clobbers INBUF and the vector scratch v4-v14, v16-v23 (the
// matrix registers: mtxdirty is set); MTX, LIGHTS, VCACHE, MSPTR stay. The last write may still
// be in flight at the end: later DMAs queue behind it.
    .overlay bones, OVL_SLOT
    .equ BHDR, INBUF            // the block (128 bytes)
    .equ BS,   INBUF + 0x80     // S of the current bone (64)
    .equ BOUT, INBUF + 0xC0     // its output: matrix (64), light directions (48)
    .def bdst   $t5
    .def bsrc   $t6
    .def bn     $t7
    .def blen   $t8
    .def lia    $v16            // S integer: m[0][*], m[1][*] | m[2][*], m[3][*]
    .def lib    $v17
    .def lfa    $v18            // S fraction
    .def lfb    $v19
    .def lw0    $v20            // object dirs x, y, z (lanes = lights)
    .def lw1    $v21
    .def lw2    $v22
    .def lm1    $v4             // magnitudes, then 1/len high
    .def lm2    $v5             // then 1/len low
    .def lm3    $v6             // scale, then undo / 2
    .def ld0    $v8             // vertex-space dirs
    .def ld1    $v9
    .def ld2    $v10
    .def lqh    $v11            // |d|^2 high, low
    .def lql    $v12
    .def msbi   $v8             // matrix product: S columns 2p, 2p+1: integer, fraction
    .def msbf   $v9
    .def msci   $v10            // result columns 2p, 2p+1
    .def mscf   $v11
    .def vk     $v14            // kshift in every lane
bones_main:
    xori    $t1, $t4, 8                 // cold.S msub: 9 = MORPH, the next overlay in the image
    bnez    $t1, bones_morph
    li      dmem, BHDR
    move    dram, w1
    jal     dma_read
    li      dlen, 127
    lw      bdst, BHDR + 0($zero)
    lw      bsrc, BHDR + 4($zero)
    lw      bn, BHDR + 8($zero)
    lhu     blen, BHDR + 14($zero)
    li      $t1, BHDR
    lsv     vk[0], 12($t1)
    vor     vk, vzero, vk[0]
bones_loop:
    li      dmem, BS                    // (waits for the previous bone's write too)
    move    dram, bsrc
    jal     dma_read
    li      dlen, 63
    xori    $t1, blen, 63
    beqz    $t1, bones_mtx              // matrices only
    li      $t1, BS
    lqv     lia[0], 0x00($t1)
    lqv     lib[0], 0x10($t1)
    lqv     lfa[0], 0x20($t1)
    lqv     lfb[0], 0x30($t1)
    li      $t2, BHDR + 0x50
    lqv     lw0[0], 0x00($t2)
    lqv     lw1[0], 0x10($t2)
    lqv     lw2[0], 0x20($t2)
    vxor    lm2, vzero, vzero
    ldv     lm2[0], 0x10($t1)           // m[2][*] only (m[3] is the translation)
    vaddc   vtmp, vzero, vzero          // VCO = 0 (vlt reads it on equal lanes)
    vlt     vtmp, lia, vzero            // |integer| (~x for x < 0)
    vnor    lm1, lia, vzero
    vmrg    lm1, lm1, lia
    vlt     vtmp, lm2, vzero
    vnor    lm3, lm2, vzero
    vmrg    lm2, lm3, lm2
    vor     lm1, lm1, lm2
    vor     lm1, lm1, lm1[1q]
    vor     lm1, lm1, lm1[2h]
    mfc2    $t0, lm1[0]
    mfc2    $t2, lm1[8]
    or      $t0, $t0, $t2
    sll     $t0, $t0, 1
    li      $t2, 0x8000
bones_lbit:
    srl     $t0, $t0, 1
    bnez    $t0, bones_lbit
    srl     $t2, $t2, 1                 // 0x8000 >> (bits(E) + 1)
    mtc2    $t2, lm3[0]
    vmulf   lw0, lw0, lm3[0]
    vmulf   lw1, lw1, lm3[0]
    vmulf   lw2, lw2, lm3[0]
    vmudm   vtmp, lw0, lfa[0]           // d[k] = sum_j m[k][j] x w[j]
    vmadm   vtmp, lw1, lfa[1]
    vmadm   vtmp, lw2, lfa[2]
    vmadh   vtmp, lw0, lia[0]
    vmadh   vtmp, lw1, lia[1]
    vmadh   ld0, lw2, lia[2]
    vmudm   vtmp, lw0, lfa[4]
    vmadm   vtmp, lw1, lfa[5]
    vmadm   vtmp, lw2, lfa[6]
    vmadh   vtmp, lw0, lia[4]
    vmadh   vtmp, lw1, lia[5]
    vmadh   ld1, lw2, lia[6]
    vmudm   vtmp, lw0, lfb[0]
    vmadm   vtmp, lw1, lfb[1]
    vmadm   vtmp, lw2, lfb[2]
    vmadh   vtmp, lw0, lib[0]
    vmadh   vtmp, lw1, lib[1]
    vmadh   ld2, lw2, lib[2]
    vmudh   vtmp, ld0, ld0              // |d|^2 in accumulator bits 16..47
    vmadh   vtmp, ld1, ld1
    vmadh   vtmp, ld2, ld2
    vsar    lqh, lqh, lqh[0]
    vsar    lql, lql, lql[1]
    vrsqh   lm1[0], lqh[0]              // r = rsq(|d|^2), lanes 0..3
    vrsql   lm2[0], lql[0]
    vrsqh   lm1[0], lqh[1]
    vrsql   lm2[1], lql[1]
    vrsqh   lm1[1], lqh[2]
    vrsql   lm2[2], lql[2]
    vrsqh   lm1[2], lqh[3]
    vrsql   lm2[3], lql[3]
    vrsqh   lm1[3], vzero[0]
.ifdef GBIVTX
    li      $t0, 0x4081                 // 128/127 / 2 (Q15): s8 normals
    mtc2    $t0, lm3[0]
    mtc2    $t0, lm3[2]
.else
    li      $t0, 0x4210                 // 32/31 / 2, 64/63 / 2 (Q15)
    mtc2    $t0, lm3[0]
    li      $t0, 0x4104
    mtc2    $t0, lm3[2]
.endif
    vmudm   vtmp, ld0, lm2              // d / |d| (Q15)
    vmadh   ld0, ld0, lm1
    vmudm   vtmp, ld1, lm2
    vmadh   ld1, ld1, lm1
    vmudm   vtmp, ld2, lm2
    vmadh   ld2, ld2, lm1
    vmulf   ld0, ld0, lm3[0]            // x undo (Q14)
    vmulf   ld1, ld1, lm3[1]
    vmulf   ld2, ld2, lm3[0]
    li      $t1, BOUT + 0x40
    sdv     ld0[0], 0x00($t1)           // both halves
    sdv     ld0[0], 0x08($t1)
    sdv     ld1[0], 0x10($t1)
    sdv     ld1[0], 0x18($t1)
    sdv     ld2[0], 0x20($t1)
    sdv     ld2[0], 0x28($t1)
bones_mtx:                              // matrix registers = M (columns, both halves)
    li      $t1, BHDR + 0x10
    ldv     vmi0[0], 0x00($t1)
    ldv     vmi0[8], 0x00($t1)
    ldv     vmi1[0], 0x08($t1)
    ldv     vmi1[8], 0x08($t1)
    ldv     vmi2[0], 0x10($t1)
    ldv     vmi2[8], 0x10($t1)
    ldv     vmi3[0], 0x18($t1)
    ldv     vmi3[8], 0x18($t1)
    ldv     vmf0[0], 0x20($t1)
    ldv     vmf0[8], 0x20($t1)
    ldv     vmf1[0], 0x28($t1)
    ldv     vmf1[8], 0x28($t1)
    ldv     vmf2[0], 0x30($t1)
    ldv     vmf2[8], 0x30($t1)
    ldv     vmf3[0], 0x38($t1)
    ldv     vmf3[8], 0x38($t1)
    li      $t1, BS                     // BOUT = M x S (cold.S ms_mp)
    li      $t2, BOUT
bones_mp:
    lqv     msbi[0], 0x00($t1)
    lqv     msbf[0], 0x20($t1)
    vmudl   vtmp, vmf0, msbf[0h]
    vmadm   vtmp, vmi0, msbf[0h]
    vmadn   vtmp, vmf0, msbi[0h]
    vmadh   vtmp, vmi0, msbi[0h]
    vmadl   vtmp, vmf1, msbf[1h]
    vmadm   vtmp, vmi1, msbf[1h]
    vmadn   vtmp, vmf1, msbi[1h]
    vmadh   vtmp, vmi1, msbi[1h]
    vmadl   vtmp, vmf2, msbf[2h]
    vmadm   vtmp, vmi2, msbf[2h]
    vmadn   vtmp, vmf2, msbi[2h]
    vmadh   vtmp, vmi2, msbi[2h]
    vmadl   vtmp, vmf3, msbf[3h]
    vmadm   vtmp, vmi3, msbf[3h]
    vmadn   vtmp, vmf3, msbi[3h]
    vmadh   vtmp, vmi3, msbi[3h]
    vsar    mscf, mscf, mscf[2]         // low: fraction
    vsar    msci, msci, msci[1]         // accumulator mid: integer
    vmudl   vtmp, mscf, vk              // >> s: (int:frac) x kshift / 65536
    vmadn   vtmp, vk, msci
    vsar    mscf, mscf, mscf[2]
    vsar    msci, msci, msci[1]
    sqv     msci[0], 0x00($t2)
    sqv     mscf[0], 0x20($t2)
    addiu   $t2, $t2, 16
    xori    $t3, $t2, BOUT + 32
    bnez    $t3, bones_mp
    addiu   $t1, $t1, 16
bones_wr:                               // BOUT to dst, not waited for (the next S read is)
    mfc0    $t0, SP_DMA_FULL
    bnez    $t0, bones_wr
    li      $t1, BOUT
    mtc0    $t1, SP_MEM_ADDR
    mtc0    bdst, SP_DRAM_ADDR
    mtc0    blen, SP_WR_LEN
    addiu   bn, bn, -1
    addiu   bdst, bdst, 224             // sizeof(k64_kgfx_mtxlights_t)
    bnez    bn, bones_loop
    addiu   bsrc, bsrc, 64
    j       cmd_next
    li      mtxdirty, 1                 // the matrix registers no longer hold MTX
    .undef bdst
    .undef bsrc
    .undef bn
    .undef blen
    .undef lia
    .undef lib
    .undef lfa
    .undef lfb
    .undef lw0
    .undef lw1
    .undef lw2
    .undef lm1
    .undef lm2
    .undef lm3
    .undef ld0
    .undef ld1
    .undef ld2
    .undef lqh
    .undef lql
    .undef msbi
    .undef msbf
    .undef msci
    .undef mscf
// 9 MORPH: the morph overlay (kgfx/morph.S) follows this one in the overlay image; same length
// code (it is checked to be no longer than the cold overlay). OVL_RESIDENT is already 1 (ms_bones).
bones_morph:
    lw      $t2, OVL_TABLE + OVL_COLD($zero)
    li      $t1, 0x1000 + OVL_SLOT
    addiu   $t2, $t2, (OVL_COLD_END - cold_main) + (OVL_BONES_END - bones_main)
    j       ovl_dma
    li      $ra, OVL_SLOT
    .balign 8
OVL_BONES_END:
    .text
