// ---- clipping --------------------------------------------------------------------------------
// Entered from tri with $t4 = the planes the triangle crosses (clipor), $s7 = return address (tret).
// Sutherland-Hodgman in clip space (s15.16) against those planes, in CLIP_PLANE_TABLE order;
// new vertices go to scratch cache entries 32..43 (over INBUF, dead after VTX) and are
// projected like vtx_loop does. The polygon is then drawn as a fan (v0, vi, vi+1) through
// tri_go: the winding is kept, so culling still works.
// Plane distances are exact 32-bit (clip coordinates must keep |W| + |C| < 32768); a new
// vertex is always interpolated from the inside vertex towards the outside one, so an edge
// shared by two triangles is cut at the same point in both.
// Kept across the fan: clist, ccount, fanidx, cret, tri2 (cmd_tri's second triangle).
    .undef cullm
    .undef olim
    .undef fl1
    .undef fl2
    .undef fl3
    .undef clipor
    .undef py1
    .undef py2
    .undef py3
    .undef ylt
    .undef swp
    .undef gmode
    .undef tend
    .undef nzv
    .undef nzk
    .undef wv2
    .undef wv3
    .undef minw
    .undef blksh
    .undef blktx
    .undef blkz
    .def cret    $fp            // return address of the whole clip (tret on entry)
    .def cplanes $s5            // planes the triangle crosses (clipor)
    .def clist   $k0            // current vertex list (CLIP_LISTS, ping-pong by ^ 0x10)
    .def ccount  $k1            // vertices in it
    .def cpool   $gp            // next scratch cache entry (reference = address / 8)
    .def fanidx  $gp            // fan: index of vi
    .def cplane  $s6            // CLIP_PLANE_TABLE entry: mask, coordinate offset, mode
    .def cmode   $s7            // 1 = W - C, 2 = 4W (guard band)
    .def olist   $t9            // output list, its count
    .def ocount  $t8
    .def prevv   $a2            // previous vertex of the edge, its distance
    .def prevd   $a3
    .def eidx    $a1            // edge index in the current list
    .def curv    $t6            // current vertex, its distance
    .def curd    $t7
    .def dnum    $t2            // clip_isect division: d_in, d_in - d_out, bits left, t
    .def dden    $t3
    .def dcnt    $t4
    .def dquot   $t5
    .overlay clip, OVL_SLOT
// Clipping (entered through tri_clip_ovl).
tri_clip:
    move    cret, tret
    move    cplanes, $t4
    li      clist, CLIP_LISTS
    srl     $t0, w0, 16
    sb      $t0, 0(clist)
    srl     $t0, w0, 8
    sb      $t0, 1(clist)
    sb      w0, 2(clist)
    li      ccount, 3                   // vertices in the current list
    li      cpool, VREF_BASE + VCACHE_COUNT * 5 // next scratch entry (references: address / 8)
    li      cplane, CLIP_PLANE_TABLE
clip_plane:
    lhu     $t0, 0(cplane)
    and     $t0, $t0, cplanes
    beqz    $t0, clip_plane_next
    nop
    lbu     cmode, 3(cplane)            // mode: 1 = W - C, 2 = 4W
    xori    olist, clist, 0x10          // output list
    li      ocount, 0                   // output count
    addu    $t0, clist, ccount
    lbu     prevv, -1($t0)              // previous vertex = the last one
    jal     clip_dist
    move    $t0, prevv
    move    prevd, $t1                  // its distance
    li      eidx, 0
clip_edge:
    addu    $t0, clist, eidx
    lbu     curv, 0($t0)                // current vertex
    jal     clip_dist
    move    $t0, curv
    move    curd, $t1
    slt     $t2, prevd, $zero           // previous outside
    slt     $t3, curd, $zero            // current outside
    beq     $t2, $t3, clip_keep
    nop
    bnez    $t2, clip_enter
    nop
    move    $t0, prevv                  // leaving: inside = previous
    move    $t1, curv
    move    $t2, prevd
    jal     clip_isect
    move    $t3, curd
    j       clip_keep
    nop
clip_enter:
    move    $t0, curv                   // entering: inside = current
    move    $t1, prevv
    move    $t2, curd
    jal     clip_isect
    move    $t3, prevd
clip_keep:
    bltz    curd, clip_edge_next
    addu    $t0, olist, ocount
    sb      curv, 0($t0)
    addiu   ocount, ocount, 1
clip_edge_next:
    move    prevv, curv
    move    prevd, curd
    addiu   eidx, eidx, 1
    bne     eidx, ccount, clip_edge
    nop
    move    clist, olist
    move    ccount, ocount
    sltiu   $t0, ccount, 3
    bnez    $t0, clip_out               // nothing left
    nop
clip_plane_next:
    addiu   cplane, cplane, 4
    li      $t0, CLIP_PLANE_TABLE + 24
    bne     cplane, $t0, clip_plane
    nop

    li      fanidx, 1
clip_fan:
    lbu     $t0, 0(clist)
    addu    $t1, clist, fanidx
    lbu     $t2, 0($t1)
    lbu     $t3, 1($t1)
    sll     p1, $t0, 3
    sll     p2, $t2, 3
    jal     tri_sub
    sll     p3, $t3, 3
    addiu   fanidx, fanidx, 1
    addiu   $t0, ccount, -1
    bne     fanidx, $t0, clip_fan
    nop
clip_out:
    jr      cret
    nop

tri_sub:
    j       tri_go
    move    tret, $ra

// $t0 = vertex reference -> $t1 = plane distance, s15.16: W +- C, or W +- C/4 for the guard
// band (the 4W plane scaled by 1/4: same crossing point, no overflow). Clobbers t0, t2, t3.
clip_dist:
    sll     $t0, $t0, 3
    lbu     $t3, 2(cplane)              // byte offset of the coordinate (x 0, y 2, z 4); read
    addu    $t2, $t0, $t3               // here, not kept in $a0: tri_go's flat shade reads w0
    lh      $t1, 0x00($t2)              // C
    lhu     $t3, 0x08($t2)
    sll     $t1, $t1, 16
    or      $t1, $t1, $t3
    andi    $t3, cmode, 2
    beqz    $t3, clip_dist_sign
    andi    $t3, cmode, 1
    sra     $t1, $t1, 2
clip_dist_sign:
    beqz    $t3, clip_dist_w
    lh      $t2, 0x06($t0)              // W
    subu    $t1, $zero, $t1
clip_dist_w:
    lhu     $t3, 0x0E($t0)
    sll     $t2, $t2, 16
    or      $t2, $t2, $t3
    jr      $ra
    addu    $t1, $t1, $t2

// New vertex where the edge in -> out crosses the plane, appended to the output list.
// $t0 = inside reference, $t1 = outside reference, $t2 = inside distance (>= 0), $t3 =
// outside distance (< 0). Clobbers t0-t5 and v4-v13.
clip_isect:
    sltiu   $t4, cpool, VREF_BASE + (VCACHE_COUNT + CLIP_POOL_COUNT) * 5
    beqz    $t4, clip_out               // pool exhausted (degenerate input): drop
    sll     $t0, $t0, 3
    sll     $t1, $t1, 3
    ldv     vci[0], 0x00($t0)           // inside: clip int/frac, r g b a (<< 7), s t
    ldv     vcf[0], 0x08($t0)
    luv     vattr[0], 0x20($t0)
    llv     vattr[8], 0x24($t0)
    ldv     vni[0], 0x00($t1)           // outside
    ldv     vnf[0], 0x08($t1)
    luv     vin[0], 0x20($t1)
    llv     vin[8], 0x24($t1)
    // t = d_in / (d_in - d_out) in 0.16, restoring division (needs d_in - d_out < 2^31)
    subu    dden, dnum, dden
    bgez    dden, clip_div_ok
    li      dcnt, 16
    srl     dden, dden, 1
    srl     dnum, dnum, 1
clip_div_ok:
    li      dquot, 0
clip_div:
    sll     dnum, dnum, 1
    sltu    $t0, dnum, dden
    xori    $t0, $t0, 1
    sll     dquot, dquot, 1
    or      dquot, dquot, $t0
    beqz    $t0, clip_div_next
    addiu   dcnt, dcnt, -1
    subu    dnum, dnum, dden
clip_div_next:
    bnez    dcnt, clip_div
    nop
    mtc2    dquot, vtmp[0]
    // new = in + (out - in) * t: clip in 32 bits, attributes in 16 (S/T deltas must fit s16)
    vsubc   vnf, vnf, vcf
    vsub    vni, vni, vci
    vsub    vin, vin, vattr
    vmudl   vscr, vnf, vtmp[0]
    vmadm   vscr, vni, vtmp[0]
    vmadn   vscr, vcf, vconst[1]
    vmadh   vci, vci, vconst[1]
    vmadn   vcf, vzero, vzero[0]
    vmudm   vin, vin, vtmp[0]
    vadd    vattr, vattr, vin
    sll     $t0, cpool, 3
    sdv     vci[0], 0x00($t0)
    sdv     vcf[0], 0x08($t0)
    suv     vattr[0], 0x20($t0)
    slv     vattr[8], 0x24($t0)
    sh      $zero, 0x1A($t0)
    addu    $t1, olist, ocount
    sb      cpool, 0($t1)
    addiu   ocount, ocount, 1
    addiu   cpool, cpool, 5
    mfc2    $t1, vci[6]                 // W <= 0 cannot be projected (degenerate): drop
    mfc2    $t2, vcf[6]
    bltz    $t1, clip_out
    or      $t2, $t2, $t1
    beqz    $t2, clip_out
    nop
    // projection, as in vtx_loop (lane 3 = W)
    vrcph   vrci[3], vci[3]
    vrcpl   vrcf[3], vcf[3]
    vrcph   vrci[3], vzero[0]
    vmudn   vrcf, vrcf, vconst[2]
    vmadh   vrci, vrci, vconst[2]
    vmadn   vrcf, vzero, vzero[0]
    vmudl   vtmp, vcf, vrcf
    vmadm   vtmp, vci, vrcf
    vmadn   vnf, vcf, vrci
    vmadh   vni, vci, vrci
    vsubc   vnf, vzero, vnf
    vsub    vni, vzero, vni
    vadd    vni, vni, vconst[2]
    vmudl   vtmp, vrcf, vnf
    vmadm   vtmp, vrci, vnf
    vmadn   vrcf, vrcf, vni
    vmadh   vrci, vrci, vni
    vmudl   vtmp, vcf, vrcf[3h]
    vmadm   vtmp, vci, vrcf[3h]
    vmadn   vnf, vcf, vrci[3h]
    vmadh   vni, vci, vrci[3h]
    vmudh   vtmp, vtrans, vconst[1]
    vmadn   vtmp, vnf, vscale
    vmadh   vscr, vni, vscale
    vge     vtmp, vscr, vzero           // z >= 0, as in the vertex transform
    vmov    vscr[2], vtmp[2]
    vmov    vscr[3], vrci[3]
    sdv     vscr[0], 0x10($t0)
    jr      $ra
    ssv     vrcf[6], 0x18($t0)
    .undef cret
    .undef cplanes
    .undef clist
    .undef ccount
    .undef cpool
    .undef fanidx
    .undef cplane
    .undef cmode
    .undef olist
    .undef ocount
    .undef prevv
    .undef prevd
    .undef eidx
    .undef curv
    .undef curd
    .undef dnum
    .undef dden
    .undef dcnt
    .undef dquot
    .balign 8
OVL_CLIP_END:
    .text
