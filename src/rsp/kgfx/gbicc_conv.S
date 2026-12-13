// kgfx piece file (src/rsp/kgfx/PIECES): GBICC: 2-cycle fog -> 1-cycle conversion test.
// Included from gbi.S.
    // Fog in two cycles (first blender cycle FOG * x + IN * y, second IN * IN_A + ...) without
    // a framebuffer read (AA override RA / off, no FORCE_BL, no decal) runs in one cycle: the
    // first blender cycle is the only one, the combiner's first cycle moves into the second
    // (the one a 1-cycle pipe runs) when the combine's second cycle is PASS2 (GBI_CC valid).
    // With FORCE_BL added (no IM_RD: no memory read) the blend runs on every pixel.
    lw      $t4, GBI_OMH($zero)
    lw      $t3, GBI_OML($zero)
    lw      $t7, GBI_CCF($zero)
    srl     $t8, $t4, 30
    sltu    $t8, $zero, $t8             // AA override
    srl     $t5, $t4, 20
    andi    $t5, $t5, 3
    xori    $t5, $t5, 1
    sltiu   $t5, $t5, 1                 // 2-cycle
    and     $t8, $t8, $t5
    srl     $t5, $t3, 28
    xori    $t5, $t5, 0xC
    sltiu   $t5, $t5, 1                 // FOG first, IN first in the second cycle
    and     $t8, $t8, $t5
    andi    $t5, $t3, 0x4000
    sltiu   $t5, $t5, 1                 // no FORCE_BL
    and     $t8, $t8, $t5
    andi    $t5, $t3, 0x0C00
    xori    $t5, $t5, 0x0C00
    sltu    $t5, $zero, $t5             // no decal
    and     $t8, $t8, $t5
    andi    $t5, $t7, 0x11
    xori    $t5, $t5, 1
    sltiu   $t5, $t5, 1                 // valid, convertible
    and     $t8, $t8, $t5               // t8: conversion
    srl     $t5, $t7, 1
    andi    $t5, $t5, 1
    xor     $t5, $t5, $t8               // changed
    andi    $t6, $t7, 1
    andi    $t0, $t7, 8                 // second cycle = first
    sll     $t2, $t8, 1
    andi    $t1, $t7, 0x19
    or      $t2, $t2, $t1
    sw      $t2, GBI_CCF($zero)
    andi    $t7, $t7, 4                 // combine op
    sltiu   $t1, $t7, 1
    or      $t1, $t1, $t5               // other modes out: not a combine op, or changed
    sltu    $t7, $zero, $t7
    or      $t2, $t7, $t5
    and     $t2, $t2, $t6               // combine out: valid and (combine op or changed)
    beqz    $t1, gbi_cc_put
