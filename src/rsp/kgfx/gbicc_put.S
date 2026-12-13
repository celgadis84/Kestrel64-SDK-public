// kgfx piece file (src/rsp/kgfx/PIECES): GBICC: converted combine output.
// Included from gbi.S.
    sll     $t4, $t8, 14                // conversion: FORCE_BL (one cycle blends only on edges
    or      $t3, $t3, $t4               // without it, the inside would come out FOG)
    sw      $t3, 4(outptr)
    addiu   outptr, outptr, 8
gbi_cc_put:                             // GBI_CC: w0 23..18 in bits 23..18, 17..9 in 8..0,
    beqz    $t2, cmd_next               // w1 31..28, 17..9 in place
    lw      $t3, GBI_CC($zero)
    srl     $t4, $t3, 18
    andi    $t4, $t4, 0x3F
    sll     $t4, $t4, 18
    andi    $t5, $t3, 0x1FF
    sll     $t5, $t5, 9
    or      $t4, $t4, $t5
    lui     $t5, 0xFC00
    or      $t4, $t4, $t5               // w0, first cycle
    lui     $t6, 0xF003
    ori     $t6, $t6, 0xFE00
    or      $t0, $t0, $t8
    bnez    $t0, gbi_cc_conv
    and     $t5, $t3, $t6               // w1, first cycle
    ori     $t4, $t4, 0x1FF             // second cycle PASS2
    lui     $t6, 0x0FFC
    j       gbi_cc_out
    ori     $t6, $t6, 0x38
gbi_cc_conv:                            // second cycle = first
    srl     $t6, $t4, 15
    andi    $t6, $t6, 0x1FF
    or      $t4, $t4, $t6               // a, c
    srl     $t6, $t4, 9
    andi    $t6, $t6, 0x3F
    sll     $t6, $t6, 18                // alpha a, c
    srl     $t7, $t5, 4
    lui     $t3, 0x0F00
    and     $t7, $t7, $t3               // b
    or      $t6, $t6, $t7
    srl     $t7, $t5, 9
    andi    $t7, $t7, 0x1FF             // d, alpha b, d
    or      $t6, $t6, $t7
gbi_cc_out:
    or      $t5, $t5, $t6
    sw      $t4, 0(outptr)
    sw      $t5, 4(outptr)
    j       cmd_next
    addiu   outptr, outptr, 8
