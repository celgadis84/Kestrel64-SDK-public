// ---- cold commands overlay -------------------------------------------------------------------
    .overlay cold, OVL_SLOT
// Cold commands (a few per frame) live here, entered at OVL_SLOT through ovl_stub: a
// GEOMMODE / FOG / matrix stack op / SYNC_FULL costs a cold overlay load and the next VTX
// reloads VTX.
cold_main:
    srl     $t1, w0, 24                 // opcode
    li      $t2, 0x15
    beq     $t1, $t2, cmd_geommode
    li      $t2, 0x1D
    beq     $t1, $t2, cmd_fog
    li      $t2, 0x1E
    beq     $t1, $t2, rdp_syncf
    nop
                                        // else VIEWPORT with a sub-op: falls into cmd_mstack

// Matrix stack: VIEWPORT with w0 bits 23..16 = sub-op (K64_KGFX_MS_*). The stack is an RDRAM
// block of 1024 bytes, 1024-aligned: vp, then levels m[0..14] (k64_kgfx_mstack_t); MSPTR is
// the RDRAM address of the top level. Each op leaves the top in RDRAM and MTX = vp x top, as
// a MTX command would (mtxdirty), so VTX and PARTICLES see the combined matrix.
//   1 INIT  w1 = block: the top is m[0] (as the CPU wrote it)
//   2 LOAD  w1 = matrix M: top = M         (w0 bit 0: push first)
//   3 MUL   w1 = matrix M: top = top x M   (w0 bit 0: push first)
//   4 POP   w0 bits 7..0 = levels
//   6 LIGHTV w1 = k64_kgfx_lights_t whose dir holds view-space directions (0: off): loaded to
//            LIGHTS, then after every op LIGHTS.dir = the directions in the top's model space
//            (ms_lights). A plain LIGHT does not turn it off.
//   7 SETVP w1 = matrix M, w0 bits 9..1 set: vp = M (a LOAD stored to the block base instead
//            of the top), the levels stay
//   8 BONES  w1 = k64_kgfx_bones_t: skinned model matrices + light directions (kgfx/bones.S);
//            not a stack op (MSPTR, MTX, LIGHTS untouched)
//   9 MORPH  w1 = k64_kgfx_morph_t: vertex animation by key frames (kgfx/morph.S, loaded by bones.S)
    .def msub   $t4             // sub-op
    .def mstop  $t5             // RDRAM address of the top
    .def msarg  $t6             // w0 bits 7..0
    .def mtmp   $t3
cmd_mstack:
    srl     msub, w0, 16
    andi    msub, msub, 0xFF
    andi    msarg, w0, 0xFF
    li      mtmp, 1
    beq     msub, mtmp, ms_vp           // INIT: the top is m[0]
    addiu   mstop, w1, 64
    lw      mstop, MSPTR($zero)
    li      mtmp, 6
    beq     msub, mtmp, ms_lv
    sltiu   mtmp, msub, 8
    beqz    mtmp, ms_bones              // 8 BONES, 9 MORPH (bones.S loads the morph overlay)
    li      mtmp, 4
    bne     msub, mtmp, ms_lm
    sll     mtmp, msarg, 6
    j       ms_vp
    subu    mstop, mstop, mtmp          // POP: n levels
ms_lm:                                  // LOAD / MUL
    li      dmem, MTX                   // MUL: A = the current top
    move    dram, mstop
    jal     dma_read
    li      dlen, 63
    li      dmem, INBUF                 // B = M
    move    dram, w1
    jal     dma_read
    li      dlen, 63
    andi    mtmp, msarg, 1              // push
    sll     mtmp, mtmp, 6
    addu    mstop, mstop, mtmp
    andi    mtmp, w0, 0x3FE             // ms_store's RDRAM destination ($t9 = dlen, free until
    and     mtmp, mstop, mtmp           // ms_vp): the top, SETVP (0x3FE) the block base
    subu    $t9, mstop, mtmp
    xori    mtmp, msub, 3
    bnez    mtmp, ms_store              // LOAD: the new top is B (SETVP: the new vp)
    li      $t8, INBUF
    jal     ms_mul                      // MUL: MTX = A x B, the new top
    li      $t8, MTX
ms_store:                               // the new top to RDRAM (not waited for: the vp read
    mfc0    mtmp, SP_DMA_FULL           // below queues behind it)
    bnez    mtmp, ms_store
    nop
    mtc0    $t8, SP_MEM_ADDR
    mtc0    $t9, SP_DRAM_ADDR
    li      mtmp, 63
    mtc0    mtmp, SP_WR_LEN
ms_vp:                                  // MTX = vp x top
    li      dmem, INBUF                 // B = top
    move    dram, mstop
    jal     dma_read
    li      dlen, 63
    srl     dram, mstop, 10             // A = vp (block base)
    sll     dram, dram, 10
    li      dmem, MTX
    jal     dma_read
    li      dlen, 63
    jal     ms_mul
    sw      mstop, MSPTR($zero)
    lw      dram, LVPTR($zero)
    beqz    dram, cmd_next
    li      mtxdirty, 1

// LIGHTS.dir = normalize(top^T x view dirs) x {32/31, 64/63, 32/31} (Q14), as
// k64_kgfx_lights_dir with the top as the model matrix (its 3x3 assumed affine: m[k][3] = 0).
// The view dirs (Q14, lanes = lights) are scaled down by the top's magnitude 2^-(bits(E)+1),
// E = OR of |integer parts| of the 3x3, so the products stay in 16 bits; the scale cancels in
// the normalization. Runs on INBUF (the top, from ms_vp) and the matrix registers.
    .def lia    $v16            // top integer: m[0][*], m[1][*] | m[2][*], m[3][*]
    .def lib    $v17
    .def lfa    $v18            // top fraction
    .def lfb    $v19
    .def lw0    $v20            // view dirs x, y, z (lanes = lights)
    .def lw1    $v21
    .def lw2    $v22
    .def lm1    $v4             // magnitudes, then 1/len high
    .def lm2    $v5             // then 1/len low
    .def lm3    $v6             // scale, then undo / 2
    .def ld0    $v8             // model dirs
    .def ld1    $v9
    .def ld2    $v10
    .def lqh    $v11            // |d|^2 high, low
    .def lql    $v12
ms_lights:
    li      dmem, INBUF + 0x40          // view dirs: the block's dir field
    jal     dma_read
    li      dlen, 47
    li      $t1, INBUF
    lqv     lia[0], 0x00($t1)
    lqv     lib[0], 0x10($t1)
    lqv     lfa[0], 0x20($t1)
    lqv     lfb[0], 0x30($t1)
    lqv     lw0[0], 0x40($t1)
    lqv     lw1[0], 0x50($t1)
    lqv     lw2[0], 0x60($t1)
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
ms_lbit:
    srl     $t0, $t0, 1
    bnez    $t0, ms_lbit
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
    li      $t1, LIGHTS
    sdv     ld0[0], 0x00($t1)           // both halves
    sdv     ld0[0], 0x08($t1)
    sdv     ld1[0], 0x10($t1)
    sdv     ld1[0], 0x18($t1)
    sdv     ld2[0], 0x20($t1)
    j       cmd_next
    sdv     ld2[0], 0x28($t1)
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

// 8 BONES w1 = k64_kgfx_bones_t: the bones overlay (kgfx/bones.S) takes the slot. It has no
//          OVL_TABLE entry: it follows this overlay in the overlay image, so its entry is
//          ours moved past our length (the length code stays: the slot size at most).
ms_bones:
    lw      $t2, OVL_TABLE + OVL_COLD($zero)
    li      $t1, 1                      // no OVL_*: the next overlay command loads its own
    sw      $t1, OVL_RESIDENT($zero)
    addiu   $t2, $t2, OVL_COLD_END - cold_main
    li      $t1, 0x1000 + OVL_SLOT
    j       ovl_dma
    li      $ra, OVL_SLOT

ms_lv:                                  // LIGHTV: the block, then the dirs for the top
    sw      w1, LVPTR($zero)
    beqz    w1, cmd_next
    li      dmem, LIGHTS
    move    dram, w1
    li      $ra, ms_vp
    j       dma_read
    li      dlen, LIGHTS_SIZE - 1
    .undef msub
    .undef mstop
    .undef msarg
    .undef mtmp

// MTX = MTX x INBUF (s15.16, 32 x 32 bits, the lowest product bits dropped): A's columns go
// to the matrix registers (load_matrix), B's are read two at a time (lanes 0..3, 4..7) and
// broadcast per row. Clobbers v8-v13, v16-v23, t1, t2, t7.
    .def msbi   $v8             // B columns 2p, 2p+1: integer, fraction
    .def msbf   $v9
    .def msci   $v10            // C columns 2p, 2p+1
    .def mscf   $v11
ms_mul:
    move    $t7, $ra
    jal     load_matrix
    li      $t1, INBUF
    li      $t2, MTX
ms_mp:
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
    sqv     msci[0], 0x00($t2)
    sqv     mscf[0], 0x20($t2)
    addiu   $t2, $t2, 16
    xori    $t3, $t2, MTX + 32
    bnez    $t3, ms_mp
    addiu   $t1, $t1, 16
    jr      $t7
    nop
    .undef msbi
    .undef msbf
    .undef msci
    .undef mscf

// FOG: w0 bits 23..16 = 255 - max (0xFF disables), bits 15..0 = Kf; w1 = start << 16 | Ki.
// VTX replaces the vertex alpha with clamp((w - start) * (Ki + Kf / 65536), 0, 0x7FFF)
// * (2 * max + 2) >> 16 (0..max; >> 7 for max 255), w the integer clip w (eye distance),
// through the mask 0xFF00; disabled, the mask 0xFFFF and K = 0 keep it.
cmd_fog:
    FOG_SET

// RDP with a SYNC_FULL (cmd_rdp): the pending triangles and the commands go out, then the
// ring is handed to the RDP now; until the SYNC_FULL is done no DPC_START / DPC_END may be
// written (RDP hardware bug), so every later publish first waits for the RDP to go idle
// (RING_SYNCF).
rdp_syncf:
    jal     flush_out
    andi    dlen, w0, 0xFF
    move    dmem, outptr
    jal     dma_read
    move    dram, w1
    addu    outptr, outptr, dlen
    addiu   outptr, outptr, 1
.ifdef XBUS
    jal     xb_go                       // everything up to outptr published (the first
    li      $t1, 1                      // flush_out left room for the block)
.else
    jal     flush_out
    nop
    jal     flush_wait                  // flush_publish
    move    $t1, $zero
.endif
    li      $t0, 0x740                  // CMD_BUSY | DMA_BUSY | END_VALID | START_VALID (hwfix)
    j       cmd_next
    sw      $t0, RING_SYNCF($zero)

// GEOMMODE: w0 bits 2..0 = render tile, 5..3 = mip levels - 1; w1 bits 2..0 = K64_TRI_* (Z 1,
// TEX 2, SHADE 4), bits 9..8 = cull (1 back, 2 front), 0x400 lighting, 0x800 texgen,
// 0x2000 flat shading (GEOMMODE bit 0, see tri_nok).
cmd_geommode:
    GEOMMODE_SET
    .balign 8
OVL_COLD_END:
    .text
