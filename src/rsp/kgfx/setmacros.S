// FOG and GEOMMODE bodies (w0 / w1 as the commands), shared by the cold overlay and the GBI
// overlay; both end with j cmd_next.
.macro FOG_SET
    .def fmax   $t0             // 255 - max, then FOGMUL = 2 * max + 2
    .def fmask  $t1             // 0xFF00 (fog on) or 0xFFFF (off)
    sw      w1, FOGDATA($zero)
.ifdef FOGZ
    // FOGZ: w1 = fo << 16 | fm, w0 bits 7..0 = 0xFF on, 0 off. FOGDATA = fo, fm, limit
    // (255 or 0), mask; FOGMUL = fm.
    andi    fmask, w0, 0xFF
    sh      w1, FOGMUL($zero)
    xori    fmask, fmask, 0xFFFF        // 0xFF00 on, 0xFFFF off
    sh      w0, FOGDATA+4($zero)
    j       cmd_next
    sh      fmask, FOGDATA+6($zero)
.else
    srl     fmax, w0, 16
    andi    fmax, fmax, 0xFF            // 255 - max
    addiu   fmask, fmax, 1
    srl     fmask, fmask, 8             // 1: disabled
    subu    fmask, $zero, fmask
    andi    fmask, fmask, 0xFF
    ori     fmask, fmask, 0xFF00        // mask
    sll     fmax, fmax, 1
    li      $t2, 0x200
    subu    fmax, $t2, fmax             // 2 * max + 2
    sh      fmax, FOGMUL($zero)
    sh      w0, FOGDATA+4($zero)
    j       cmd_next
    sh      fmask, FOGDATA+6($zero)
.endif
    .undef fmax
    .undef fmask
.endm
.macro GEOMMODE_SET
    .def gtri   $t0             // K64_TRI_* blocks: 4 shade, 2 texture, 1 z
    .def gpass  $t4             // LIGHTMODE: first VTX pass << 16 | its return
    .def gofs   $t3             // TRISIZE, then the next free block offset (TRIOFS)
    andi    gtri, w1, 7
    ori     $t1, gtri, 0x08
    sll     $t1, $t1, 24
    andi    $t2, w0, 0x3F               // tile 2..0, mip levels 5..3 (RDP bits 21..16)
    sll     $t2, $t2, 16
    or      $t1, $t1, $t2
    srl     $t2, w1, 13                 // flat -> bit 0 (tri drops bits 15..0 of the header)
    andi    $t2, $t2, 1
    or      $t1, $t1, $t2
    sw      $t1, GEOMMODE($zero)
    srl     $t2, w1, 9                  // front (0x200) -> bit 0
    andi    $t2, $t2, 1
    sll     $t3, w1, 23                 // back (0x100) -> bit 31 (bits 30..23 unused)
    or      $t2, $t2, $t3
    srl     $t3, w1, 4                  // no far clip (0x4000) -> bit 10, the far clip flag
    andi    $t3, $t3, 0x400             // (tri_rejclip drops it from the planes to clip)
    or      $t2, $t2, $t3
    sw      $t2, CULLMODE($zero)
    andi    $t2, w1, 0xC00              // VTX passes: lighting 0x400, texgen 0x800
    lui     gpass, vtx_loop             // (lui/ori: the labels are forward references)
    beqz    $t2, gm_pass\@
    li      $t5, 0x400
    lui     gpass, light_verts
    beq     $t2, $t5, gm_pass\@
    ori     gpass, gpass, vtx_loop
    li      $t5, 0x800
    lui     gpass, texgen_verts
    beq     $t2, $t5, gm_pass\@
    ori     gpass, gpass, vtx_loop
.ifdef GBIVTX
    lui     gpass, texgen_verts         // texgen first: lighting overwrites the normals
.else
    lui     gpass, light_verts
.endif
    ori     gpass, gpass, vtx_texgen
gm_pass\@:
.ifndef QUADTRAP                        // QUADTRAP: no point lights (their OVL_TABLE entry)
    andi    $t2, w1, 0x1400             // lighting + point lights: plight_go replaces light_verts
    li      $t5, 0x1400
    bne     $t2, $t5, gm_pass_pl\@
    andi    $t2, gpass, 0xFFFF
    lui     gpass, plight_go
    or      gpass, gpass, $t2
gm_pass_pl\@:
.endif
    sw      gpass, LIGHTMODE($zero)
    andi    $t1, gtri, 4                // TRIOFS: enabled blocks packed from 32, disabled
    li      $t2, 112                    // ones at 112 (shade, texture) / 160 (z)
    beqz    $t1, gm_ofs_s\@
    li      gofs, 32
    move    $t2, gofs
    addiu   gofs, gofs, 64
gm_ofs_s\@:
    sb      $t2, TRIOFS($zero)
    andi    $t1, gtri, 2
    beqz    $t1, gm_ofs_t\@
    li      $t2, 112
    move    $t2, gofs
    addiu   gofs, gofs, 64
gm_ofs_t\@:
    sb      $t2, TRIOFS+1($zero)
    andi    $t1, gtri, 1                // TRISIZE = 32 + 64 shade + 64 tex (gofs here) + 16 z
    sll     $t2, $t1, 4
    addu    $t2, gofs, $t2
    bnez    $t1, gm_ofs_z\@
    sb      $t2, TRISIZE($zero)
    li      gofs, 160
gm_ofs_z\@:
    j       cmd_next
    sb      gofs, TRIOFS+2($zero)
    .undef gtri
    .undef gpass
    .undef gofs
.endm
