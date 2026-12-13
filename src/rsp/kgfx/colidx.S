// VTX input passes (see core.S / vtx.S: resident, or in the VTX overlay with XBUS), $t2 =
// INBUF, $t3 = count. Not with VTX12 (vtx12_in.S).
    .def ciptr  $t2             // input vertex
    .def ciend  $t5
    .def cival  $t6             // a, then the COLTAB word
vtx_colidx:
    sll     ciend, $t3, 4
    andi    cival, w0, 2
    bnez    cival, il_loop
    addu    ciend, ciend, ciptr
.ifdef GBIVTX
    .set    CI_RGBA, 12                 // GBI vertex: s t at 8, r g b a at 12
    .set    CI_ST, 8
.else
    .set    CI_RGBA, 8
    .set    CI_ST, 12
.endif
ci_loop:
    lbu     cival, CI_RGBA + 3(ciptr)
    addiu   ciptr, ciptr, 16
    lw      cival, COLTAB(cival)
    bne     ciptr, ciend, ci_loop
    sw      cival, CI_RGBA - 16(ciptr)
    j       vtx_ci_done
    nop
il_loop:
    lqv     vin[0], 0(ciptr)            // x y z n of A, of B
    lqv     vattr[0], 16(ciptr)         // rgba A, rgba B, s t A, s t B
    addiu   ciptr, ciptr, 32
    sdv     vin[8], 16 - 32(ciptr)      // x y z n of B (A's stays at 0)
    slv     vattr[0], CI_RGBA - 32(ciptr)   // rgba A
    slv     vattr[8], CI_ST - 32(ciptr)     // s t A
    slv     vattr[4], CI_RGBA + 16 - 32(ciptr) // rgba B
    sltu    cival, ciptr, ciend
    bnez    cival, il_loop
    slv     vattr[12], CI_ST + 16 - 32(ciptr) // s t B
    j       vtx_ci_done
    nop
    .undef ciptr
    .undef ciend
    .undef cival
