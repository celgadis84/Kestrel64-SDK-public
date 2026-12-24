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
    .def cmode   $s7            // bits 4..0: shift of C (0, or 2 for the 4W guard band);
                                // sign (bit 31): -1 = W - C
    .def coff    $v1            // byte offset of the plane's coordinate (x 0, y 2, z 4)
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
// \ref = vertex reference -> \out = plane distance, s15.16: W +- C, or W +- C/4 for the guard
// band (the 4W plane scaled by 1/4: same crossing point, no overflow). Branchless; clobbers
// t0, t2, t3, t4.
    .macro  clip_d ref, out
    sll     $t0, \ref, 3
    addu    $t2, $t0, coff
    lh      \out, 0x00($t2)             // C
    lhu     $t3, 0x08($t2)
    lh      $t2, 0x06($t0)              // W
    lhu     $t4, 0x0E($t0)
    sll     \out, \out, 16
    or      \out, \out, $t3
    srav    \out, \out, cmode
    sra     $t3, cmode, 31
    xor     \out, \out, $t3
    subu    \out, \out, $t3
    sll     $t2, $t2, 16
    or      $t2, $t2, $t4
    addu    \out, \out, $t2
    .endm
    .overlay clip, OVL_SLOT
// Clipping (entered through tri_clip_ovl).
tri_clip:
    // $t3 = 0 (tri_clip_ovl): this load put the overlay over plain VTX code, whose tail past
    // OVL_CLIP_END is still in the slot. VTX (and RAWRUN) then enter clip_vtx_head, which
    // reloads only the head; any other overlay load resets the entry (ovl_load).
    bnez    $t3, clip_go
    move    cret, tret
    li      $t3, clip_vtx_head
.ifdef RAWRUN
    sh      $t3, cmd_table + 14($zero)
.endif
    sh      $t3, cmd_table + 4($zero)
clip_go:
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
    lbu     $t0, 3(cplane)              // mode: bit 0 = W - C, bit 1 = 4W (C / 4)
    lbu     coff, 2(cplane)             // byte offset of the coordinate (x 0, y 2, z 4)
    andi    $t1, $t0, 2                 // cmode: low 5 bits = shift of C (0 or 2), sign
    andi    $t0, $t0, 1                 // bit = negate C
    subu    $t0, $zero, $t0
    sll     $t0, $t0, 5
    or      cmode, $t0, $t1
    xori    olist, clist, 0x10          // output list
    li      ocount, 0                   // output count
    addu    $t0, clist, ccount
    lbu     prevv, -1($t0)              // previous vertex = the last one
    clip_d  prevv, prevd                // its distance
    li      eidx, 0
clip_edge:
    addu    $t0, clist, eidx
    lbu     curv, 0($t0)                // current vertex
    clip_d  curv, curd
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
    // t = d_in / (d_in - d_out) in 0.16 through the vector reciprocal (as vtx_loop's 1/W):
    // D = d_in - d_out and N = d_in are read as s15.16, t = N * (1/D) with one Newton step.
    // D < 2^31 (halved when the subtraction overflows), D >= 2^16 (both scaled up when
    // smaller) so 1/D fits s15.16. t is a function of (in, out) only, so an edge shared by
    // two triangles is still cut at the same point in both.
    subu    dden, dnum, dden
    bgez    dden, clip_div_pos
    nop
    srl     dden, dden, 1
    srl     dnum, dnum, 1
clip_div_pos:
    srl     $t0, dden, 16
    bnez    $t0, clip_div_big
    nop
    sll     dden, dden, 15
    sll     dnum, dnum, 15
clip_div_big:
    .macro  clip_norm bits, sh, lbl     // D >= 2^bits: D, N >>= sh
    srl     $t0, dden, \bits
    beqz    $t0, \lbl
    nop
    srl     dden, dden, \sh
    srl     dnum, dnum, \sh
\lbl:
    .endm
    clip_norm 25, 8, clip_n8            // D into [2^15, 2^17): 1/D keeps 16 bits in s15.16
    clip_norm 21, 4, clip_n4
    clip_norm 19, 2, clip_n2
    clip_norm 18, 1, clip_n1
    clip_norm 17, 1, clip_n0
    srl     $t0, dden, 16
    mtc2    $t0, vni[0]                 // D int, frac
    mtc2    dden, vnf[0]
    srl     $t0, dnum, 16
    mtc2    $t0, vin[0]                 // N int, frac
    mtc2    dnum, vscr[0]
    vrcph   vrci[0], vni[0]
    vrcpl   vrcf[0], vnf[0]
    vrcph   vrci[0], vzero[0]
    vmudn   vrcf, vrcf, vconst[2]
    vmadh   vrci, vrci, vconst[2]
    vmadn   vrcf, vzero, vzero[0]
    vmudl   vtmp, vnf, vrcf             // Newton: 1/D * (2 - D * 1/D)
    vmadm   vtmp, vni, vrcf
    vmadn   vnf, vnf, vrci
    vmadh   vni, vni, vrci
    vsubc   vnf, vzero, vnf
    vsub    vni, vzero, vni
    vadd    vni, vni, vconst[2]
    vmudl   vtmp, vrcf, vnf
    vmadm   vtmp, vrci, vnf
    vmadn   vrcf, vrcf, vni
    vmadh   vrci, vrci, vni
    vmudl   vtmp, vscr, vrcf            // t = N * 1/D: fraction in vtmp, integer in vscr
    vmadm   vtmp, vin, vrcf
    vmadn   vtmp, vscr, vrci
    vmadh   vscr, vin, vrci
    mfc2    $t0, vscr[0]                // N < D, so t < 1: an estimate that rounds up to
    beqz    $t0, clip_div_ok            // 1.0 is clamped to 0xFFFF
    li      $t0, 0xFFFF
    mtc2    $t0, vtmp[0]
clip_div_ok:
    ldv     vni[0], 0x00($t1)           // outside
    ldv     vnf[0], 0x08($t1)
    luv     vin[0], 0x20($t1)
    llv     vin[8], 0x24($t1)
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
    .undef coff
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

// VTX / RAWRUN while this overlay sits over plain VTX code (armed by tri_clip): VTX's tail past
// OVL_CLIP_END never left the slot, so only [OVL_SLOT, OVL_CLIP_END) comes back: VTX's
// OVL_TABLE entry with the clip overlay's length code. ovl_dma runs resident, so the DMA may
// overwrite this code; it returns to cmd_vtx with the command's registers kept (as ovl_stub).
    .equ CLIP_VTX_DLEN, ((OVL_VTX_END - OVL_SLOT - 1) >> 3) - ((OVL_CLIP_END - OVL_SLOT - 1) >> 3)
clip_vtx_head:
    lw      $t2, OVL_TABLE + OVL_VTX($zero)
    lui     $t1, CLIP_VTX_DLEN << 8
    sw      $zero, OVL_RESIDENT($zero)
    subu    $t2, $t2, $t1
    li      $t1, cmd_vtx
.ifdef RAWRUN
    sh      $t1, cmd_table + 14($zero)
.endif
    sh      $t1, cmd_table + 4($zero)
    li      $ra, OVL_SLOT
    j       ovl_dma
    li      $t1, 0x1000 + OVL_SLOT
    .balign 8
OVL_CLIP_END:
    .text
