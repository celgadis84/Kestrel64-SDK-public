// kgfx piece file (src/rsp/kgfx/PIECES): TRI4: four triangles per command.
// Included from tri.S.
// TRI4 (variant TRI4, opcode 0x18 in place of CULL, needs GBIRES): four triangles with 4-bit
// vertex cache slots (0..15): w1 = y4 x4 y3 x3 y2 x2 y1 x1, w0 bits 15..0 = z4 z3 z2 z1 (one
// nibble each); triangle i = (xi, yi, zi), skipped when all three are 0. The command stays in
// CMDBUF (cmdcur - 8) while its triangles are drawn and is consumed there: each pass shifts
// the triangle it takes out of both words, so the loop ends as soon as the rest is zero (a
// one- or two-triangle command does not walk its empty entries).
cmd_tri4:
tri4_next:
    lw      $t1, -8(cmdcur)             // z nibbles (opcode in the first pass)
    lw      $t0, -4(cmdcur)             // x, y nibbles
    ori     tret, $zero, tri4_next      // every time: the clipper uses tret's register
    andi    $t1, $t1, 0xFFFF
    or      $t3, $t0, $t1
    beqz    $t3, cmd_next               // no triangle left
    srl     $t2, $t0, 8
    sw      $t2, -4(cmdcur)
    srl     $t3, $t1, 4
    sw      $t3, -8(cmdcur)
    andi    $t1, $t1, 0x0F              // z
    andi    $t2, $t0, 0x0F              // x
    sll     $t2, $t2, 16
    andi    $t0, $t0, 0xF0              // y << 4
    sll     $t0, $t0, 4
    or      $t1, $t1, $t2
    or      $t1, $t1, $t0               // x << 16 | y << 8 | z
    beqz    $t1, tri4_next
    sll     $t0, $t1, 2                 // per byte: VREF = 0x20 + slot * 5 (<= 0x6B, no carry)
    addu    $t1, $t1, $t0
    addiu   $t1, $t1, 0x2020
    lui     w0, 0x20
    j       tri
    addu    w0, w0, $t1
