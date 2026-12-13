// ---- point lights overlay ----------------------------------------------------------------------
// GEOMMODE K64_KGFX_LIGHTING | K64_KGFX_POINTLIGHTS makes plight_go VTX's first pass: this
// overlay replaces the tail of VTX in the slot, lights INBUF ($t3 vertices, in pairs) with the
// LIGHTS block (directional lights and ambient, as light_verts) plus up to eight point lights
// (two sets of four; a second pass over the pair adds set 1), then
// loads that tail of VTX back and returns to the next pass ($k1).
// It is linked at the END of the slot (PL_BASE = OVL_VTX_END - PL_LEN), over vtx_last /
// light_verts / texgen, so at most those PL_LEN bytes of VTX are reloaded afterwards (not the
// whole 1168 B; usually only the head, see PL_KEEP), and VTX stays OVL_RESIDENT throughout: no
// cmd_table patch. PL_LEN must equal the overlay size (asserted next to OVL_VTX_END).
// The k64_kgfx_plights_t (PLIGHTS_SIZE bytes, RDRAM
// address in the LIGHTS normal-decode lanes 3 (high half) and 7 (low half), unused there) is
// DMAed to OUTBUF scratch at outptr. Lanes 0..3 are the point lights for vertex A, 4..7 for B.
// Per light, with the vertex V in model space (s16 units):
//   D = (P - V) / 2       s16: P - V saturates, then halves (|D|^2 < 2^31)
//   r = rsq(|D|^2)        2^31 / |D| (32 bits, the RSP's table)
//   L = D * r >> 16       unit vector to the light, Q15
//   s = R * r >> 16       min(1, R / |D|), Q15 (saturates; R = radius / 2)
//   w = max(N' . L, 0) * s * s    N' = the decoded normal times 32/31, 64/63, 32/31 (Q15)
//   light += w * colour   (colours Q14, after ambient + directional as in light_verts)
// Keeps $a1, $a2, $t3, $gp, $s4, $s5, $at, $v0 and $v0-$v3, $v16-$v23.
    .equ PLSET_SIZE, 0xA0       // P x, y, z, R, N' fix, colours 0..3, flat mask (8 lanes each)
    .equ PLIGHTS_SIZE, 2 * PLSET_SIZE // two sets; set 0 N' fix lane 3 != 0: set 1 in use
    .equ PLSAVE, PLIGHTS_SIZE   // light after set 0 (pass 2 starts from it)
.ifdef XB_COLVTX
    .equ PL_LEN, 0x260          // overlay size (multiple of 8; no tail code, see below)
.else
    .equ PL_LEN, 0x2A0
.endif
    .equ PL_BASE, OVL_VTX_END - PL_LEN
// Partial residency: the overlay's tail [PL_KEEP, OVL_VTX_END) lies over VTX code that the
// point light pass replaces (light_verts, texgen_verts), so after a pass that returns to
// vtx_loop it stays in the slot and only VTX's head [PL_BASE, PL_KEEP) is reloaded. The flag
// is byte OVL_RESIDENT + 0 (ovl_load compares the low half): any overlay load or full VTX
// reload rewrites the word and clears it, and only cmd_geommode (cold / GBI overlays, so
// after such a load) changes LIGHTMODE. plight_go DMAs the head only (its OVL_TABLE length is
// PL_HEAD); plight_main fetches the tail unless the flag is set. With a second pass (texgen)
// the whole VTX tail goes back as before. XBUS colour index code follows texgen: no tail.
.ifdef XB_COLVTX
    .equ PL_KEEP, OVL_VTX_END
.else
    .equ PL_KEEP, light_verts & ~7
.endif
    .equ PL_HEAD, PL_KEEP - PL_BASE
    .global PL_HEAD
    .overlay plight, PL_BASE
    .def pcur   $t4             // current pair in INBUF
    .def pcurb  $t5             // pcur + 4 (B's colour via luv 16)
    .def pext   $t6             // the k64_kgfx_plights_t in DMEM (16-aligned)
    .def pcnt   $t8             // pairs left
    .def ptmp   $a3             // LIGHTTMP
    .def pcola  $t1
    .def pcolb  $t2
    .def pp     $t7             // set of this pass
    .def ppass  $t9             // 0: set 0 (ambient + directional), 1: set 1
    .def pset1  $a0             // set 1 in use
    .def vpn    $v5             // decoded normal, then N'
    .def vpdx   $v6             // P - V, then L, then colours
    .def vpdy   $v7
    .def vpdz   $v8
    .def vpqh   $v9             // |D|^2 high, then s, then light
    .def vpql   $v10            // |D|^2 low, then directional N . L
    .def vpri   $v11            // rsq integer, then N' . L, then w
    .def vprf   $v12            // rsq fraction, then N' fix, then colour 3
plight_main:
.if PL_KEEP < OVL_VTX_END
    lbu     $t0, OVL_RESIDENT($zero)    // tail still in the slot from the last pass
    bnez    $t0, pl_tail_in
    lw      $t2, OVL_TABLE + OVL_PLIGHT($zero)
    sll     $t2, $t2, 8                 // RDRAM address of the tail (plight_go's DMA is done:
    srl     $t2, $t2, 8                 // the queue is empty; pl_wait covers this one)
    addiu   $t2, $t2, PL_HEAD
    li      $t1, 0x1000 + PL_KEEP
    mtc0    $t1, SP_MEM_ADDR
    mtc0    $t2, SP_DRAM_ADDR
    li      $t1, PL_LEN - PL_HEAD - 1
    mtc0    $t1, SP_RD_LEN
pl_tail_in:
.endif
    lw      $t0, OUTLIMIT($zero)       // block + save + 15 (alignment) bytes before the half end
    addiu   $t0, $t0, TRI_MAX - (PLIGHTS_SIZE + 16 + 15)
    sltu    $t0, $t0, outptr
    beqz    $t0, pl_room
    move    $k0, $t3
    jal     flush_out                   // clobbers t0-t7
    nop
    move    $t3, $k0
pl_room:
    addiu   pext, outptr, 15
    srl     pext, pext, 4
    sll     pext, pext, 4
    lhu     $t0, LIGHTS + 0x86($zero)   // RDRAM address: nshift[3] << 16 | nshift[7]
    lhu     $t1, LIGHTS + 0x8E($zero)
    sll     $t0, $t0, 16
    or      $t0, $t0, $t1
pl_dma:
    mfc0    $t1, SP_DMA_FULL
    bnez    $t1, pl_dma
    li      $t2, PLIGHTS_SIZE - 1
    mtc0    pext, SP_MEM_ADDR
    mtc0    $t0, SP_DRAM_ADDR
    mtc0    $t2, SP_RD_LEN
    li      pcur, LIGHTS                // directional constants while it runs
    lqv     vldx[0], 0x00(pcur)
    lqv     vldy[0], 0x10(pcur)
    lqv     vldz[0], 0x20(pcur)
    lqv     vlc0[0], 0x30(pcur)
    lqv     vlc1[0], 0x40(pcur)
    lqv     vlc2[0], 0x50(pcur)
    lqv     vlc3[0], 0x60(pcur)
    lqv     vlamb[0], 0x70(pcur)
    lqv     vnsh[0], 0x80(pcur)
    lqv     vnmsk[0], 0x90(pcur)
    ctc2    $zero, vco                  // vsub / vadd subtract / add the carries
    li      pcur, INBUF
    li      ptmp, LIGHTTMP
    addiu   pcnt, $t3, 1
    srl     pcnt, pcnt, 1               // pairs (an odd count lights one junk slot of INBUF)
pl_wait:
    mfc0    $t0, SP_DMA_BUSY
    bnez    $t0, pl_wait
    nop
    lhu     pset1, 0x46(pext)
pl_loop:
    move    pp, pext
    move    ppass, $zero
pl_pass:
    ldv     vin[0], 0(pcur)
    ldv     vin[8], 16(pcur)
    lqv     vpdy[0], 0x10(pp)
    lqv     vpdx[0], 0x00(pp)
    lqv     vpdz[0], 0x20(pp)
    vmudn   vtmp, vnsh, vin[3h]         // normals as light_verts
    vsar    vpn, vpn, vpn[2]
    vsub    vpdx, vpdx, vin[0h]         // P - V (saturated)
    vsub    vpdy, vpdy, vin[1h]
    vsub    vpdz, vpdz, vin[2h]
    vmudm   vpdx, vpdx, vconst[6]       // / 2
    vmudm   vpdy, vpdy, vconst[6]
    vmudm   vpdz, vpdz, vconst[6]
    vand    vpn, vpn, vnmsk             // N (Q15)
    vmudh   vtmp, vpdx, vpdx            // |D|^2 in accumulator bits 16..47
    vmadh   vtmp, vpdy, vpdy
    vmadh   vtmp, vpdz, vpdz
    vsar    vpqh, vpqh, vpqh[0]
    vsar    vpql, vpql, vpql[1]
    vrsqh   vpri[0], vpqh[0]            // r = rsq(|D|^2), one lane at a time
    vrsql   vprf[0], vpql[0]
    vrsqh   vpri[0], vpqh[1]
    vrsql   vprf[1], vpql[1]
    vrsqh   vpri[1], vpqh[2]
    vrsql   vprf[2], vpql[2]
    vrsqh   vpri[2], vpqh[3]
    addiu   pcurb, pcur, 4
    vrsql   vprf[3], vpql[3]
    vrsqh   vpri[3], vpqh[4]
    vrsql   vprf[4], vpql[4]
    vrsqh   vpri[4], vpqh[5]
    vrsql   vprf[5], vpql[5]
    vrsqh   vpri[5], vpqh[6]
    vrsql   vprf[6], vpql[6]
    vrsqh   vpri[6], vpqh[7]
    vrsql   vprf[7], vpql[7]
    vrsqh   vpri[7], vzero[0]
    vmudm   vtmp, vpdx, vprf            // L = D * r >> 16
    lqv     vpqh[0], 0x30(pp)         // R
    vmadh   vpdx, vpdx, vpri
    vmudm   vtmp, vpdy, vprf
    vmadh   vpdy, vpdy, vpri
    vmudm   vtmp, vpdz, vprf
    vmadh   vpdz, vpdz, vpri
    vmudm   vtmp, vpqh, vprf            // s = min(1, R / |D|)
    lqv     vprf[0], 0x40(pp)         // N' fix: (undo - 1), Q15
    vmadh   vpqh, vpqh, vpri
    vmulf   vtmp, vldx, vpn[0h]         // directional N . L (Q14), as light_verts
    vmacf   vtmp, vldy, vpn[1h]
    vmacf   vpql, vldz, vpn[2h]
    vmudh   vtmp, vpn, vconst[1]        // N' = N + N * fix
    vmacf   vpn, vpn, vprf
    vmulf   vpqh, vpqh, vpqh            // s^2
    vmulf   vtmp, vpdx, vpn[0h]         // N' . L (Q15)
    vmacf   vtmp, vpdy, vpn[1h]
    lqv     vpdy[0], 0x60(pp)
    vmacf   vpri, vpdz, vpn[2h]
    vge     vpql, vpql, vzero
    lqv     vpdz[0], 0x70(pp)
    lqv     vtmp[0], 0x90(pp)         // flat mask (0x7FFF: ignore the normal)
    vge     vpri, vpri, vzero
    vor     vpri, vpri, vtmp            // flat lights: N' . L = 1
    vmulf   vpri, vpri, vpqh            // w
    lqv     vpdx[0], 0x50(pp)           // point colours (Q14)
    bnez    ppass, pl_more
    lqv     vprf[0], 0x80(pp)
    vmudh   vtmp, vlamb, vconst[1]      // light = ambient + directional + point
    vmacf   vtmp, vlc0, vpql[0h]
    vmacf   vtmp, vlc1, vpql[1h]
    vmacf   vtmp, vlc2, vpql[2h]
    j       pl_points
    vmacf   vtmp, vlc3, vpql[3h]
pl_more:
    lqv     vpql[0], PLSAVE(pext)       // set 1: light after set 0
    vmudh   vtmp, vpql, vconst[1]
pl_points:
    vmacf   vtmp, vpdx, vpri[0h]
    vmacf   vtmp, vpdy, vpri[1h]
    vmacf   vtmp, vpdz, vpri[2h]
    vmacf   vpqh, vprf, vpri[3h]        // light per channel (Q14, saturates at 2.0)
    sltu    $t0, ppass, pset1           // set 0 done and set 1 in use: second pass
    beqz    $t0, pl_color
    addiu   pp, pext, PLSET_SIZE
    sqv     vpqh[0], PLSAVE(pext)
    j       pl_pass
    li      ppass, 1
pl_color:
    luv     vpdx[0], 16(pcurb)          // B r g b a in lanes 4..7
    li      $t0, 0xF0                   // VCC: lanes 4..7
    luv     vpdy[0], 8(pcur)            // A r g b a (u8 << 7)
    ctc2    $t0, vcc
    addiu   pcnt, pcnt, -1
    vmrg    vpdy, vpdx, vpdy
    vmulf   vpqh, vpqh, vpdy            // light * colour, x2
    vmudh   vpqh, vpqh, vnmsk[3]        // x gain, as light_verts
    suv     vpqh[0], 0(ptmp)
    lw      pcola, LIGHTTMP + 0($zero)
    lw      pcolb, LIGHTTMP + 4($zero)
    sw      pcola, 8(pcur)
    sw      pcolb, 24(pcur)
    bnez    pcnt, pl_loop
    addiu   pcur, pcur, 32
    // VTX's tail back over this overlay, then the next pass: VTX's OVL_TABLE entry moved to
    // [PL_BASE, OVL_VTX_END) (RDRAM address + PL_BASE - OVL_SLOT, length code of PL_LEN).
    // ovl_dma runs resident, so the DMA may overwrite this code.
    lw      $t2, OVL_TABLE + OVL_VTX($zero)
.if PL_KEEP < OVL_VTX_END
    xori    $t0, $k1, vtx_loop          // back to vtx_loop: the tail stays, VTX's head comes back
    bnez    $t0, pl_back                // (texgen next: it runs from the slot, the whole tail)
    lui     $t1, ((PL_LEN - 1) >> 3) << 8
    lui     $t1, ((PL_HEAD - 1) >> 3) << 8
    li      $t0, 1
    sb      $t0, OVL_RESIDENT($zero)
pl_back:
.else
    lui     $t1, ((PL_LEN - 1) >> 3) << 8
.endif
    sll     $t2, $t2, 8
    srl     $t2, $t2, 8
    addiu   $t2, $t2, PL_BASE - OVL_SLOT
    addu    $t2, $t2, $t1
    move    $ra, $k1
    j       ovl_dma
    li      $t1, 0x1000 + PL_BASE
    .undef pcur
    .undef pcurb
    .undef pext
    .undef pcnt
    .undef ptmp
    .undef pcola
    .undef pcolb
    .undef pp
    .undef ppass
    .undef pset1
    .undef vpn
    .undef vpdx
    .undef vpdy
    .undef vpdz
    .undef vpqh
    .undef vpql
    .undef vpri
    .undef vprf
    .balign 8
OVL_PLIGHT_END:
    .assert pl_wait + 12 <= PL_KEEP, "point lights: code before pl_wait must be in the head"
    .text
