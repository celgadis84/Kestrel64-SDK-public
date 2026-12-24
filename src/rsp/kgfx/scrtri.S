// ---- screen-space triangles (piece SCRTRI) ----------------------------------------------------
// SCRTRI: w0 bits 15..0 = n, w1 = RDRAM address (8-aligned) of n x 3 vertices already in screen
// space, laid out as vertex cache entries (k64_kgfx_vcache_t, 40 bytes: W, x / y s13.2, z, 1/W,
// clip flags 0, rgba, s / t). Each triangle goes straight to tri (no transform, no clipping,
// culling and RDP setup as TRI), up to 4 at a time from INBUF, so the vertex cache is kept.
// The caller clips to the guard band. Takes PARTICLES' opcode and overlay entry.
    .equ SCR_TRI_BYTES, 3 * VCACHE_STRIDE            // 120
    .equ SCR_CHUNK,     4                            // triangles per DMA (480 bytes of INBUF)
    // tri2 (kept by tri): vertex refs of the current triangle | triangles left << 24
    .equ SCR_REF0,      (INBUF / 8) << 16 | (INBUF / 8 + 5) << 8 | (INBUF / 8 + 10)
    .equ SCR_STEP,      0xFF0F0F0F                   // refs + 15 slots' worth, count - 1
    .assert INBUF / 8 + 10 + (SCR_CHUNK - 1) * 15 <= 0xFF && SCR_CHUNK * SCR_TRI_BYTES <= 0x200, "SCR_CHUNK"

    .overlay part, OVL_SLOT
part_main:                                  // (the PART entry's label: vtx.S, kgfx_pieces.py)
    andi    $t1, w0, 0xFFFF
    sw      w1, LIGHTTMP + 0($zero)     // next triangles in RDRAM
    sw      $t1, LIGHTTMP + 4($zero)    // triangles left
scr_chunk:
    lw      $t1, LIGHTTMP + 4($zero)
    beqz    $t1, cmd_next
    sltiu   $t2, $t1, SCR_CHUNK + 1
    bnez    $t2, scr_n
    move    $t3, $t1
    li      $t3, SCR_CHUNK
scr_n:
    subu    $t1, $t1, $t3
    sw      $t1, LIGHTTMP + 4($zero)
    sll     $t4, $t3, 7                 // n * 120 = n * 128 - n * 8
    sll     $t5, $t3, 3
    subu    $t4, $t4, $t5
    lw      dram, LIGHTTMP + 0($zero)
    addu    $t5, dram, $t4
    sw      $t5, LIGHTTMP + 0($zero)
    li      dmem, INBUF
    jal     dma_read
    addiu   dlen, $t4, -1
    sll     tri2, $t3, 24
    li      $t0, SCR_REF0
    or      tri2, tri2, $t0
scr_tri:
    move    w0, tri2
    j       tri
    li      tret, scr_ret
scr_ret:
    li      $t0, SCR_STEP
    addu    tri2, tri2, $t0
    srl     $t0, tri2, 24
    bnez    $t0, scr_tri
    nop
    j       scr_chunk
    nop
    .balign 8
OVL_PART_END:
    .text
