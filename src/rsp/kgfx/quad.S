// ---- quad trapezoid overlay (QUADTRAP) ---------------------------------------------------------
// TRI w1 bits 31 + 30 (k64model --quads, affine quads: attributes linear over the quad): the quad
// (p q r s) goes out as two primitives that share no scanline, so the RDP walks its height once
// (QUADDIAG's two triangles walk height + the diagonal's dy; a tall card ~2x its height).
// With c0 the top vertex, c1 c2 c3 the rest in winding order and m = the higher of c1 / c3 (o the
// other): C1 = (c0, c1, c3) cut at m (YL := YM) covers [y0, ym); C2 = (m, c2, o) the rest, its
// diagonal m-o replaced by C1's long edge c0-o (XE = XH1 + ISH1 * n, n = whole scanlines from
// C1's top to m): as C2's M edge when c2 is the bottom, as its H edge when o is (then the
// attribute blocks are C1's with the base moved n scanlines down that edge: the 1/w scale of
// each triangle is its own, so C2's planes cannot be mixed with C1's edge).
// tri does both: C2 first, then C1 right after it (C1's numbers patch C2, and a C1 that draws no
// scanline is dropped by rewinding outptr). Anything odd (a vertex to clip, a triangle culled or
// dropped) falls back to QUADDIAG's split. Loaded in the slot by quad_go (OVL_TABLE entry 6, the
// point light one: QUADTRAP has no point lights); the next VTX loads VTX back.
.ifdef QUADTRAP
    .overlay quad, OVL_SLOT
    .def qw0    $k0             // the command's w0 (tri2 keeps w1)
    .def qc2    $k1             // C2's header (outptr before the quad)
    .def qc1    $gp             // C1's refs, then its header
    .def qcase  $s6             // 1: C2's H edge (o at the bottom), 0: its M edge
    .def vqn    $v4             // n (lane 0)
    .def vqbi   $v5             // base / X, integer and fraction
    .def vqbf   $v6
    .def vqdi   $v7             // DE / slope
    .def vqdf   $v8
    .def vqri   $v9             // base + DE * n
    .def vqrf   $v10
    .def vqxi   $v11            // DX
    .def vqxf   $v12
    .def vqyi   $v13            // DY
    .def vqyf   $v14
    .def vqj    $v15
quad_main:
    // C2 and C1 in the same OUTBUF half: tri flushes once outptr passes TRILIM
    lw      $t0, TRILIM($zero)
    addiu   $t1, outptr, TRI_MAX
    sltu    $t0, $t0, $t1
    beqz    $t0, q_room
    move    qw0, w0
    jal     flush_out                   // keeps a0..a3
    nop
q_room:
    srl     $t0, w0, 13
    andi    $t0, $t0, 0x7F8             // p q r s (VCACHE addresses)
    srl     $t1, w0, 5
    andi    $t1, $t1, 0x7F8
    sll     $t2, w0, 3
    andi    $t2, $t2, 0x7F8
    sll     $t3, w1, 3
    andi    $t3, $t3, 0x7F8
    lhu     $t4, 0x1A($t0)
    lhu     $t5, 0x1A($t1)
    lhu     $t6, 0x1A($t2)
    lhu     $t7, 0x1A($t3)
    or      $t4, $t4, $t5
    or      $t4, $t4, $t6
    or      $t4, $t4, $t7
    andi    $t4, $t4, CLIP_PLANES_MASK
    bnez    $t4, q_diag                 // a vertex to clip: the clipper may load over this
    lh      $t4, 0x12($t0)
    lh      $t5, 0x12($t1)
    lh      $t6, 0x12($t2)
    lh      $t7, 0x12($t3)
    // the top: first smallest y in p q r s order, $t8 = 8 * its index
    move    $t9, $t4
    slt     $t0, $t5, $t9
    beqz    $t0, q_m1
    li      $t8, 0
    move    $t9, $t5
    li      $t8, 8
q_m1:
    slt     $t0, $t6, $t9
    beqz    $t0, q_m2
    nop
    move    $t9, $t6
    li      $t8, 16
q_m2:
    slt     $t0, $t7, $t9
    beqz    $t0, q_m3
    nop
    li      $t8, 24
q_m3:
    // R = p q r s rotated left by 8 * index: c0 c1 c2 c3 (index 0: both shifts by 0, R | R)
    sll     $t0, w0, 8
    andi    $t1, w1, 0xFF
    or      $t0, $t0, $t1
    sllv    $t1, $t0, $t8
    subu    $t2, $zero, $t8
    srlv    $t2, $t0, $t2
    or      $t0, $t1, $t2
    srl     $t1, $t0, 13
    andi    $t1, $t1, 0x7F8             // c1
    srl     $t2, $t0, 5
    andi    $t2, $t2, 0x7F8             // c2
    sll     $t3, $t0, 3
    andi    $t3, $t3, 0x7F8             // c3
    lh      $t1, 0x12($t1)
    lh      $t2, 0x12($t2)
    lh      $t3, 0x12($t3)
    srl     qc1, $t0, 16
    sll     qc1, qc1, 8
    andi    $t4, $t0, 0xFF
    or      qc1, qc1, $t4               // C1 = (c0, c1, c3): tri's stable sort keeps c0 on top
    sll     $t6, $t0, 8
    srl     $t6, $t6, 8                 // C2 = (c1, c2, c3)
    // C2 is entered with m first (on top through ties) and the case follows tri's stable sort:
    // y3 >= y1, y2: m = c1, o = c3 at the bottom (H); else y2 >= y1: o in the middle (M);
    // else m = c3, o = c1 at the bottom, C2 = (c3, c1, c2) (H)
    slt     $t7, $t3, $t2
    slt     $t8, $t3, $t1
    or      $t7, $t7, $t8
    beqz    $t7, q_case
    li      qcase, 1
    slt     $t7, $t2, $t1
    beqz    $t7, q_case
    li      qcase, 0
    li      qcase, 1
    srl     $t7, $t0, 8
    andi    $t7, $t7, 0xFFFF
    andi    $t8, $t0, 0xFF
    sll     $t8, $t8, 16
    or      $t6, $t7, $t8               // C2 = (c3, c1, c2)
q_case:
    move    qc2, outptr
    move    w0, $t6
    j       tri
    ori     tret, $zero, q_c2
q_c2:
    beq     outptr, qc2, q_diag         // C2 culled / dropped: nothing written
    move    w0, qc1
    move    qc1, outptr
    j       tri
    ori     tret, $zero, q_c1
q_undo:                                 // C2 went out, C1 did not: take C2 back
    move    outptr, qc2
    addiu   ntri, ntri, -1
q_diag:                                 // QUADDIAG's split of the original command
    move    w0, qw0
    move    w1, tri2
    j       cmd_tri_qd
    ori     tret, $zero, cmd_tri_2
q_c1:
    beq     outptr, qc1, q_undo
    lh      $t8, 4(qc1)                 // C1's YM (m) and YH (c0), s11.2
    lh      $t9, 6(qc1)
    sh      $t8, 2(qc1)                 // YL := YM: C1 stops at m
    sra     $t2, $t8, 2
    sra     $t3, $t9, 2
    subu    $t2, $t2, $t3               // n
    mtc2    $t2, vqn[0]
    lsv     vqbi[0], 16(qc1)            // XH1 + ISH1 * n
    lsv     vqbf[0], 18(qc1)
    lsv     vqdi[0], 20(qc1)
    lsv     vqdf[0], 22(qc1)
    lw      $t4, 20(qc1)
    vmudn   vqj, vqbf, vconst[1]
    vmadh   vqj, vqbi, vconst[1]
    vmadn   vqj, vqdf, vqn[0]
    vmadh   vqri, vqdi, vqn[0]
    vmadn   vqrf, vzero, vzero[0]
    beqz    qcase, q_xe
    addiu   $t5, qc2, 24                // M: XM, ISM
    addiu   $t5, qc2, 16                // H: XH, ISH
q_xe:
    ssv     vqri[0], 0($t5)
    ssv     vqrf[0], 2($t5)
    beqz    qcase, q_drop
    sw      $t4, 4($t5)
    // H: C2's attribute blocks = C1's, base n scanlines down the edge. A block C2 has disabled
    // sits past C2's end, i.e. inside C1: it goes to C1's own scratch slot instead (past C1).
    lbu     $t0, TRIOFS($zero)
    lbu     $t1, TRIOFS+1($zero)
    lbu     $t2, TRIOFS+2($zero)
    addu    $t4, qc1, $t0               // C1's shade, texture, z blocks
    addu    $t5, qc1, $t1
    addu    $t6, qc1, $t2
    ldv     vqbi[0], 0x00($t4)
    ldv     vqbi[8], 0x00($t5)
    ldv     vqbf[0], 0x10($t4)
    ldv     vqbf[8], 0x10($t5)
    ldv     vqdi[0], 0x20($t4)
    ldv     vqdi[8], 0x20($t5)
    ldv     vqdf[0], 0x30($t4)
    ldv     vqdf[8], 0x30($t5)
    lsv     vqbi[14], 0($t6)            // z in lane 7 (texture's lane 7 is a pad)
    lsv     vqbf[14], 2($t6)
    lsv     vqdi[14], 8($t6)
    lsv     vqdf[14], 10($t6)
    ldv     vqxi[0], 0x08($t4)
    ldv     vqxi[8], 0x08($t5)
    ldv     vqxf[0], 0x18($t4)
    ldv     vqxf[8], 0x18($t5)
    ldv     vqyi[0], 0x28($t4)
    ldv     vqyi[8], 0x28($t5)
    ldv     vqyf[0], 0x38($t4)
    ldv     vqyf[8], 0x38($t5)
    vmudn   vqj, vqbf, vconst[1]
    vmadh   vqj, vqbi, vconst[1]
    vmadn   vqj, vqdf, vqn[0]
    vmadh   vqri, vqdi, vqn[0]
    vmadn   vqrf, vzero, vzero[0]
    lbu     $t3, 0(qc2)                // C2's command: shade 4, texture 2, z 1
    andi    $t4, $t3, 4
    bnez    $t4, q_ds
    addu    $t0, $t0, qc2
    subu    $t0, $t0, qc2
    addu    $t0, $t0, qc1
q_ds:
    andi    $t4, $t3, 2
    bnez    $t4, q_dt
    addu    $t1, $t1, qc2
    subu    $t1, $t1, qc2
    addu    $t1, $t1, qc1
q_dt:
    andi    $t4, $t3, 1
    bnez    $t4, q_dz
    addu    $t2, $t2, qc2
    subu    $t2, $t2, qc2
    addu    $t2, $t2, qc1
q_dz:
    lw      $t3, 4($t6)                 // DzDx, DzDy
    lw      $t4, 12($t6)
    sdv     vqri[0], 0x00($t0)
    sdv     vqri[8], 0x00($t1)
    sdv     vqxi[0], 0x08($t0)
    sdv     vqxi[8], 0x08($t1)
    sdv     vqrf[0], 0x10($t0)
    sdv     vqrf[8], 0x10($t1)
    sdv     vqxf[0], 0x18($t0)
    sdv     vqxf[8], 0x18($t1)
    sdv     vqdi[0], 0x20($t0)
    sdv     vqdi[8], 0x20($t1)
    sdv     vqyi[0], 0x28($t0)
    sdv     vqyi[8], 0x28($t1)
    sdv     vqdf[0], 0x30($t0)
    sdv     vqdf[8], 0x30($t1)
    sdv     vqyf[0], 0x38($t0)
    sdv     vqyf[8], 0x38($t1)
    ssv     vqri[14], 0($t2)
    ssv     vqrf[14], 2($t2)
    sw      $t3, 4($t2)
    ssv     vqdi[14], 8($t2)
    ssv     vqdf[14], 10($t2)
    sw      $t4, 12($t2)
q_drop:
    // C1 keeps a whole scanline (a pixel sample, antialias off) if ((YH - 1) | 3) < YL
    addiu   $t9, $t9, -1
    ori     $t9, $t9, 3
    slt     $t9, $t9, $t8
    bnez    $t9, cmd_tri_next
    nop
    move    outptr, qc1                 // C1 draws nothing: dropped
    j       cmd_tri_next
    addiu   ntri, ntri, -1
    .undef qw0
    .undef qc2
    .undef qc1
    .undef qcase
    .undef vqn
    .undef vqbi
    .undef vqbf
    .undef vqdi
    .undef vqdf
    .undef vqri
    .undef vqrf
    .undef vqxi
    .undef vqxf
    .undef vqyi
    .undef vqyf
    .undef vqj
    .balign 8
OVL_QUAD_END:
    .text
    .assert quad_main == OVL_SLOT && OVL_QUAD_END - OVL_SLOT <= OVL_VTX_END - OVL_SLOT, "quad overlay"
.endif
