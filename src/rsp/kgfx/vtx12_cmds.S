// kgfx piece file (src/rsp/kgfx/PIECES): VTX12: segmented addresses (seg_w1), COL12, segmented MTX.
// Included from core.S.
// Segmented address in w1 (bits 27..24 = segment, 23..0 = offset) -> SEGTAB[segment] + offset.
// Clobbers t0.
seg_w1:
    srl     $t0, w1, 22
    andi    $t0, $t0, 0x3C
    lw      $t0, SEGTAB($t0)
    sll     w1, w1, 8
    srl     w1, w1, 8
    jr      $ra
    addu    w1, w1, $t0

// COL12 (VTX12 variant, opcode 0x10): w1 = segmented address of the colour array that VTX12
// vertices index by byte offset; w0 is not read (the game's own count word). COLTAB_SIZE bytes
// from the address rounded down to 8; COLOFS keeps the rest. Only started: VTX waits for it.
cmd_col12:
    jal     seg_w1
    li      $t2, COLTAB_SIZE - 1
    andi    $t3, w1, 7
    sh      $t3, COLOFS($zero)
    j       dma_start
    li      $t1, COLTAB

// MTX stack op (VTX12, see cmd_mtx): resolve w1, then the cold overlay (seg_w1 returns there)
mtx_ms:
    li      $ra, ovl_stub
    j       seg_w1
    addiu   handler, $zero, ovl_stub + (OVL_COLD << 10)
