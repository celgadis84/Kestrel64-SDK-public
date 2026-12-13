// kgfx piece file (src/rsp/kgfx/PIECES): VTX12: 12-byte vertex input pass.
// Included from core.S.
// VTX12 input pass: $t2 = first 12-byte vertex (x y z, flags, colour byte offset, s t), DMAed
// to VTX12_IN, $t3 = count. Each becomes, first to last, a 16-byte GBI vertex at INBUF (x y z,
// flags + colour offset, s t, then the COLTAB word at the offset + COLOFS: r g b a, or a lit
// vertex's s8 normal); output i ends at INBUF + 16 i + 16 <= VTX12_IN + 12 (i + 1), never past
// an unread input. Keeps t0, t1, t3 (VTX passes), a1, a2, gp.
    .equ VTX12_IN, INBUF + 64
vtx12:
    lhu     $t7, COLOFS($zero)
    sll     $t9, $t3, 4
    addiu   $t9, $t9, INBUF             // output end
    li      $t6, INBUF
vtx12_loop:
    lw      $t4, 4($t2)                 // z, flags, colour offset (DMEM loads may be unaligned)
    lw      $t8, 0($t2)                 // x, y
    lw      $a0, 8($t2)                 // s, t
    andi    $t5, $t4, 0xFF
    addu    $t5, $t5, $t7
    lw      $t5, COLTAB($t5)
    sw      $t8, 0($t6)
    sw      $t4, 4($t6)
    sw      $a0, 8($t6)
    sw      $t5, 12($t6)
    addiu   $t6, $t6, 16
    bne     $t6, $t9, vtx12_loop
    addiu   $t2, $t2, 12
    j       vtx_ci_done
    nop
