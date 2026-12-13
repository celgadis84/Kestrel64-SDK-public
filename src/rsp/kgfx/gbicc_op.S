// kgfx piece file (src/rsp/kgfx/PIECES): GBICC: GBI op 8 (combine).
// Included from gbi.S.
    lw      $t7, GBI_CCF($zero)
    j       gbi_room
    andi    $t7, $t7, 0x1B              // not a combine op
gbi_cc:                                 // op 8 combine: w1 = packed first cycle, w0 bits 1..0 the
    sw      w1, GBI_CC($zero)           // second (see the header)
    lw      $t7, GBI_CCF($zero)
    andi    $t3, w0, 3
    xori    $t4, $t3, 2
    sltu    $t4, $zero, $t4             // valid (not 2)
    sltu    $t5, $zero, $t3
    sll     $t5, $t5, 4                 // not convertible (not 0)
    or      $t4, $t4, $t5
    xori    $t5, $t3, 1
    sltiu   $t5, $t5, 1
    sll     $t5, $t5, 3                 // second cycle = first (1)
    or      $t4, $t4, $t5
    ori     $t4, $t4, 4                 // combine op
    andi    $t7, $t7, 2
    or      $t7, $t7, $t4
gbi_room:
    sw      $t7, GBI_CCF($zero)
    lw      $t4, OUTLIMIT($zero)        // room for 16 bytes in the half
    addiu   $t3, outptr, 15
