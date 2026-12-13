// kgfx piece files (src/rsp/kgfx/PIECES): CULLDL, BRZ, MODVTX, GBI ops 11-13 of the GBI
// overlay (gbi.S). Optional: a game takes them for GBI lists that use the matching GBI
// commands; without them those commands have no kgfx form.
.ifdef CULLDL
// GBI op 11: w0 bits 4..0 = first vertex cache slot, w1 = last. When every slot in the range
// is outside one and the same frustum plane (CLIPFLAGS, CLIP_REJECT bits), the rest of the
// list is dropped: a called list returns (as RET), the top list ends.
gbi_culldl:
    andi    $t3, w0, 0x1F
    sll     $t3, $t3, 1
    sll     $t4, w1, 1
    li      $t5, CLIP_REJECT
culldl_loop:
    lhu     $t6, CLIPFLAGS($t3)
    addiu   $t3, $t3, 2
    and     $t5, $t5, $t6
    beqz    $t5, cmd_next               // no common plane: go on
    sltu    $t6, $t4, $t3
    beqz    $t6, culldl_loop
    nop
    lw      $t1, RETSP($zero)
    bnez    $t1, cmd_ret
    nop
    j       cmd_end
    nop
.endif
.ifdef BRZ
// GBI op 12: w0 bits 4..0 = vertex cache slot, w1 = z threshold (cache z units: 0..0x7FFE).
// The next slot holds a JUMP (or CALL); it runs when the vertex z is <= w1, otherwise it is
// skipped.
gbi_brz:
    andi    $t3, w0, 0x1F
    sll     $t4, $t3, 5
    sll     $t3, $t3, 3
    addu    $t3, $t3, $t4               // slot * 40
    lh      $t3, VCACHE + 0x14($t3)
    slt     $t3, w1, $t3
    beqz    $t3, cmd_next               // z <= threshold: the jump runs
    nop
    bne     cmdcur, cmdend, cmd_next    // skip the next slot: in the buffer
    addiu   cmdcur, cmdcur, 8
    addiu   cmdptr, cmdptr, 8           // or still in RDRAM
    j       cmd_next
    addiu   cmdcur, cmdcur, -8          // (cmdcur stays == cmdend)
.endif
.ifdef MODVTX
// GBI op 13: w0 bits 10..0 = DMEM address of a vertex cache field (VCACHE + slot * stride +
// offset), w0 bit 11 = halfword store (else word); w1 = the value, already in the cache's
// format (docs/KGFX.md "Vertex cache").
gbi_modvtx:
    andi    $t3, w0, 0x7FF
    andi    $t4, w0, 0x800
    bnez    $t4, modvtx_half
    nop
    j       cmd_next
    sw      w1, 0($t3)
modvtx_half:
    j       cmd_next
    sh      w1, 0($t3)
.endif
