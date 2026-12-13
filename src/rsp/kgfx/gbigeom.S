// kgfx piece file (src/rsp/kgfx/PIECES): GBIGEOM: GBI GEOM resident.
// Included from core.S.
// GBIGEOM (K64_KGFX_GBIGEOM, with GBIRES): GBI GEOM updates GBI_GEOM here; unchanged, nothing
// else (no overlay load), else it runs as a GEOMMODE command (cold overlay). GBI_GEOM must
// then follow the GEOMMODE state: no direct GEOMMODE commands mixed with GBI GEOM, and the
// CPU sets GBI_GEOM to ~0 (no GEOM matches it) whenever it loads the microcode.
vp_geom:
    lw      $t5, GBI_GEOM($zero)
    srl     $t4, w1, 16                 // clear
    nor     $t4, $t4, $zero
    and     $t3, $t5, $t4
    andi    $t4, w1, 0xFFFF             // set
    or      $t3, $t3, $t4
    andi    $t4, w0, 0x40
    beqz    $t4, vp_geom_keep
    andi    $t4, w0, 0x3F
    andi    $t3, $t3, 0xFFFF            // new tile / mip levels
    sll     $t4, $t4, 16
    or      $t3, $t3, $t4
vp_geom_keep:
    beq     $t3, $t5, cmd_next          // unchanged
    sw      $t3, GBI_GEOM($zero)
    andi    w1, $t3, 0xFFFF
    srl     w0, $t3, 16
    lui     $t4, 0x1500                 // GEOMMODE
    or      w0, w0, $t4
    j       ovl_stub
    addiu   handler, $zero, ovl_stub + (OVL_COLD << 10)
