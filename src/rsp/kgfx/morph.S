// ---- morph overlay -----------------------------------------------------------------------------
// MORPH (VIEWPORT sub-op 9, K64_KGFX_MS_MORPH; cold.S sends sub-ops >= 8 to the bones overlay,
// which loads this one, the next in the overlay image, for sub-op 9): vertex animation by key
// frames (vertex-animated meshes), a whole batch per command (one overlay load per frame, not per model). For each entry
// writes bytes 0..7 (x y z, normal / flag word) of the vertices (k64_vtx_t, 16-byte stride) at dst
// as r = A + (B - A) x w lane by lane, then r = m < 0 ? r : B; nothing else of the vertices changes
// (s, t, colour stay). Send it before the VTXs that load them. A frame is ns sources of 8 bytes
// (s16 x y z, u16 normal word). The vertices go in chunks of up to 32; a chunk entry (40 bytes)
// names a window of the frame (lo, cnt <= 100 sources) and map[i] = the window index of the
// chunk's vertex i. a = 0 takes A from dst's current bytes 0..7 (an entry after one for the same
// dst: a tween from an old pose, three frames). w1 = RDRAM address of a k64_kgfx_morph_hdr_t (16-aligned,
// kgfx.h): u32 count, 12 bytes pad, then count entries of 64 bytes:
//   +0   dst   RDRAM, 8-aligned
//   +4   a     RDRAM, 8-aligned: frame A, or 0
//   +8   b     frame B
//   +12  chunks RDRAM, 8-aligned: u16 lo, u16 cnt, u16 vertices (1..32), u16 0, u8 map[32]
//   +16  n     u16 chunk count, > 0
//   +32  w     s16[8]: per lane weight of B (Q15, 0..0x7FFF), lanes 0..3 = vertex 2i, 4..7 = 2i+1
//   +48  m     s16[8]: lane < 0 keeps the blend, >= 0 takes B's word (normal lanes 3 / 7: packed bits,
//              never blended: weight 0 and the mask pick A's or B's whole word)
// Work areas in the vertex cache / input buffer (0x100..0x57F; dead between objects: the next VTX
// reloads them). The rows go out with an 8-byte skip, not waited for (later DMAs queue behind
// them). Clobbers v4-v8 and VCC / VCO; the matrix and fog registers, MTX, LIGHTS and the stack stay.
    .overlay morph, OVL_SLOT
    .equ MCE,  0x100            // chunk entry (40 bytes)
    .equ MWIN, 0x128            // the frame window (<= 100 x 8 bytes)
    .equ MWA,  0x450            // A's records, then the result (32 x 8 bytes)
    .equ MENT, 0x550            // the entry (64 bytes)
    .equ MHDR, 0x590            // the batch header (16 bytes)
    .def mnw    $t3             // vertices in the chunk
    .def mcn    $t4             // chunks left
    .def mdst   $t5
    .def mct    $t6             // RDRAM chunk entry
    .def mfa    $s4             // frames A, B
    .def mfb    $s5
    .def ment   $s6             // RDRAM entry
    .def mne    $s7             // entries left
    .def va     $v4
    .def vb     $v5
    .def vd     $v6
    .def vw     $v7
    .def vm     $v8
morph_main:
    li      dmem, MHDR
    move    dram, w1
    jal     dma_read
    li      dlen, 15
    lw      mne, MHDR + 0($zero)
    beqz    mne, morph_done
    addiu   ment, w1, 16
morph_ent:
    li      dmem, MENT
    move    dram, ment
    jal     dma_read                    // (also waits for the previous entry's last write)
    li      dlen, 63
    lw      mdst, MENT + 0($zero)
    lw      mfa, MENT + 4($zero)
    lw      mfb, MENT + 8($zero)
    lw      mct, MENT + 12($zero)
    lhu     mcn, MENT + 16($zero)
    li      $t1, MENT
    lqv     vw[0], 0x20($t1)
    lqv     vm[0], 0x30($t1)
morph_chunk:
    li      dmem, MCE
    move    dram, mct
    jal     dma_read                    // (also waits for the previous chunk's write)
    li      dlen, 39
    lhu     mnw, MCE + 4($zero)
    beqz    mfa, morph_rows
    nop
    jal     morph_win                   // A's window, gathered into MWA
    move    dram, mfa
    li      $t1, MCE + 8
    li      $t2, MWA
    move    $t0, mnw
morph_ga:
    lbu     $t7, 0($t1)
    sll     $t7, $t7, 3
    ldv     va[0], MWIN($t7)
    sdv     va[0], 0($t2)
    addiu   $t0, $t0, -1
    addiu   $t1, $t1, 1
    bnez    $t0, morph_ga
    addiu   $t2, $t2, 8
    j       morph_b
    nop
morph_rows:                             // A = dst's current bytes 0..7 (rows of 8, skip 8)
    mfc0    $t0, SP_DMA_FULL
    bnez    $t0, morph_rows
    li      $t1, MWA
    mtc0    $t1, SP_MEM_ADDR
    mtc0    mdst, SP_DRAM_ADDR
    addiu   $t1, mnw, -1
    sll     $t1, $t1, 12
    lui     $t0, 0x0080
    or      $t1, $t1, $t0
    ori     $t1, $t1, 7
    jal     dma_wait
    mtc0    $t1, SP_RD_LEN
morph_b:
    jal     morph_win                   // B's window; blend straight from it, two vertices per pass
    move    dram, mfb
    li      $t1, MCE + 8
    li      $t2, MWA
    sll     $t8, mnw, 3
    addu    $t8, $t8, $t2
    vaddc   vtmp, vzero, vzero          // VCO = 0 (vadd / vsub add it; vlt reads it)
    vlt     vtmp, vm, vzero             // VCC: keep the blend
morph_l:
    lbu     $t7, 0($t1)
    lbu     $t0, 1($t1)
    sll     $t7, $t7, 3
    sll     $t0, $t0, 3
    ldv     vb[0], MWIN($t7)
    ldv     vb[8], MWIN($t0)
    lqv     va[0], 0($t2)
    vsub    vd, vb, va
    vmulf   vd, vd, vw
    vadd    va, va, vd
    vmrg    va, va, vb
    sqv     va[0], 0($t2)
    addiu   $t2, $t2, 16
    sltu    $t0, $t2, $t8
    bnez    $t0, morph_l
    addiu   $t1, $t1, 2
morph_wr:                               // rows of 8 bytes, skip 8: bytes 0..7 of each vertex
    mfc0    $t0, SP_DMA_FULL
    bnez    $t0, morph_wr
    li      $t1, MWA
    mtc0    $t1, SP_MEM_ADDR
    mtc0    mdst, SP_DRAM_ADDR
    addiu   $t1, mnw, -1
    sll     $t1, $t1, 12                // count - 1
    lui     $t0, 0x0080                 // skip 8
    or      $t1, $t1, $t0
    ori     $t1, $t1, 7                 // row length - 1
    mtc0    $t1, SP_WR_LEN
    sll     $t1, mnw, 4
    addu    mdst, mdst, $t1
    addiu   mcn, mcn, -1
    bnez    mcn, morph_chunk
    addiu   mct, mct, 40
    addiu   mne, mne, -1
    bnez    mne, morph_ent
    addiu   ment, ment, 64
morph_done:
    j       cmd_next
    nop
// the chunk's window (MCE lo, cnt) of the frame at dram into MWIN (synchronous)
morph_win:
    li      dmem, MWIN
    lhu     $t7, MCE + 0($zero)         // lo
    lhu     dlen, MCE + 2($zero)        // cnt
    sll     $t7, $t7, 3
    addu    dram, dram, $t7
    sll     dlen, dlen, 3
    j       dma_read                    // returns to our caller
    addiu   dlen, dlen, -1
    .undef mnw
    .undef mcn
    .undef mdst
    .undef mct
    .undef mfa
    .undef mfb
    .undef ment
    .undef mne
    .undef va
    .undef vb
    .undef vd
    .undef vw
    .undef vm
    .balign 8
OVL_MORPH_END:
    .text
