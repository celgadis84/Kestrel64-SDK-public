.ifdef SCRTRI
    .include "kgfx/scrtri.S"
.else
// ---- particles --------------------------------------------------------------------------------
// PARTICLES: w1 = RDRAM address (8-aligned) of a block: 32-byte header, then count x 16-byte
// particles (k64_particles_t, include/k64/kgfx.h; docs/PARTICLES.md).
//   header    s16 scale C x, y, x, x integer, then fraction (s15.16 each, the VU's lanes),
//             u16 count, u8 flags, u8 tile, u8 tex shift, pad
//   particle  s16 x, y, z, u16 size; u8 r, g, b, a; s16 s, t
// Per particle the center goes through the matrix as a VTX vertex; the half extent is
// size * C / w (C = model units -> s13.2 pixels at w = 1, from k64_kgfx_particles_scale; x and
// y each have their own) and one screen-aligned rectangle is emitted: TEXRECT over the whole 2^shift texel square at
// (s, t) (flag TEX) or FILL_RECT with the current combiner, after an optional PRIM_DEPTH
// (flag Z, the center's z) and PRIM_COLOR (flag COLOR, only when it changes). Particles
// outside the near / far planes or wholly outside the viewport are dropped, rectangles
// that cross the left / top edge are cut (the texture start moves with them).
// Clobbers INBUF (the vertex cache stays) and the VTX overlay.
    .equ PART_TEX,   1
    .equ PART_Z,     2
    .equ PART_COLOR, 4
    .equ PART_K,     8                  // header word at 24 = K (texture width << 12), not 2^(shift + 12)
    .equ PART_CHUNK, 28                 // particles per DMA (INBUF up to PSCR)
    .equ PSCR,       0x7C0              // two 32-byte pair buffers (0x7C0, 0x7E0: CLIP_LISTS),
                                        // per particle (A +0, B +16): RDP word 0, word 1,
                                        // s, t (moved by the cut), z, dsdx; constants staged here first
    .def vds    $v5                     // dsdx (lanes 3, 7)
    .def vpc    $v24                    // viewport x1, y1, 0x000F, 0x1000, x1, y1, K int, frac
    .def vCi    $v25                    // C per lane: x, y, x, x (twice), integer
    .def vCf    $v26                    // fraction
    .def vrad   $v27                    // half extent x, y, -, x (twice), s13.2
    .def vpi    $v28                    // size * C (vrl / vrh are written after its last use)
    .def vpf    $v29
    .def vrl    $v28                    // 2^31 / radius
    .def vrh    $v29
    .def vhi    $v11                    // x1, y1 (vnf, free once vscr is out)
    .def vlo    $v10                    // x0, y0 (vni)
    .def vcut   $v14                    // vwnf
    .def vH     $v30                    // packed RDP words, high halves
    .def vL     $v15                    // low halves (vwni)
    .def vK     $v31                    // command | tile bits: cmd << 8, 0, tile << 8, 0 (twice)
    .def pleft   $s4                    // particles left in the block
    .def pnum    $k0                    // particles left in this chunk
    .def psrc    $gp                    // next particles in RDRAM
    .def pin     $k1                    // pair being transformed, in INBUF
    .def pcur    $t8                    // its PSCR buffer (vector pass writes)
    .def pprev   $t9                    // the previous pair's buffer (scalar emit reads)
    .def prej    $a1                    // reject bits of the previous pair (VCC: A 0x0F/0x400, B 0xF0/0x4000)
    .def pnrej   $s7                    // reject bits being gathered for this pair
    .def pkeep   $a3                    // 1: the particle being emitted is drawn
    .def prgba   $a0                    // its colour
    .def pst     $a2                    // its s << 16 | t (already moved by the cut)
    .def pw0     $t0                    // its RDP words 0, 1
    .def pw1     $t1
    .def pdsdx   $t4                    // its dsdx, then dsdx << 16 | dsdx (dtdy)
    .def psend   $t7                    // 1: send PRIM_COLOR before it
    .def pcol    $fp                    // last PRIM_COLOR sent
    .def pcolnew $v1                    // 1: no PRIM_COLOR sent yet in this block
    .def pcolen  $s2                    // PRIM_COLOR enabled: 0 or 1
    .def pzb     $s5                    // PRIM_DEPTH bytes: 0 or 8
    .def prect   $s6                    // rectangle bytes: 8 (FILL_RECT) or 16 (TEXRECT)
    .def hdepth  $s0                    // PRIM_DEPTH, PRIM_COLOR command words (cmdptr..cmdend saved in LIGHTTMP)
    .def hcolor  $s1
    .def prects  $sp                    // rectangles emitted (PARTCOUNT)
    .overlay part, OVL_SLOT
part_main:
    li      dmem, INBUF
    move    dram, w1
    jal     dma_read                    // also waits for a MTX DMA in flight
    li      dlen, 31
    beqz    mtxdirty, part_mtx_ok
    sw      cmdptr, LIGHTTMP + 0($zero) // s0-s2 hold loop constants until the block ends
    jal     load_matrix
    li      mtxdirty, 0
part_mtx_ok:
    sw      cmdcur, LIGHTTMP + 4($zero)
    li      $t8, INBUF
    ldv     vCi[0], 0($t8)              // C
    ldv     vCi[8], 0($t8)
    ldv     vCf[0], 8($t8)
    ldv     vCf[8], 8($t8)
    lhu     pleft, 16($t8)              // particles left
    lbu     $t1, 18($t8)                // flags
    lbu     $t2, 19($t8)                // tile
    lbu     $t3, 20($t8)                // texture size = 2^shift texels
    vabs    vtmp, vscale, vscale        // viewport right / bottom edge: trans + |scale| (lanes 0, 1, 4, 5)
    li      $t9, PSCR
    vadd    vtmp, vtmp, vtrans
    lui     $t4, 0x000F
    ori     $t4, $t4, 0x1000
    sqv     vtmp[0], 0($t9)
    sw      $t4, 4($t9)
    addiu   $t3, $t3, 12                // K = 2^(shift + 12): dsdx = (2^31 / radius) * K >> 32
    li      $t4, 1
    sllv    $t4, $t4, $t3
    andi    $t5, $t1, PART_K
    beqz    $t5, part_kshift
    sw      $t4, 12($t9)
    lw      $t4, 24($t8)                // K from the header: texture width << 12
    sw      $t4, 12($t9)
part_kshift:
    andi    $t5, $t1, PART_TEX
    lui     $t6, 0x3600                 // FILL_RECT
    beqz    $t5, part_k
    li      $t7, 0
    lui     $t6, 0x2400                 // TEXRECT
    sll     $t7, $t2, 24                // tile << 24
part_k:
    sw      $t6, 16($t9)
    sw      $t7, 20($t9)
    lqv     vpc[0], 0($t9)
    ldv     vK[0], 16($t9)
    ldv     vK[8], 16($t9)
    sll     prect, $t5, 3
    addiu   prect, prect, 8             // rectangle bytes: 8 (FILL_RECT) or 16 (TEXRECT)
    andi    pzb, $t1, PART_Z
    sll     pzb, pzb, 2                 // PRIM_DEPTH bytes: 0 or 8
    andi    pcolen, $t1, PART_COLOR
    srl     pcolen, pcolen, 2           // PRIM_COLOR enabled: 0 or 1
    lui     hdepth, 0x2E00              // PRIM_DEPTH
    lui     hcolor, 0x3A00              // PRIM_COLOR
    lhu     prects, PARTCOUNT($zero)    // rectangles, kept in prects until the block ends
    addiu   psrc, w1, 32                // next particles in RDRAM
    li      pcolnew, 1                  // PRIM_COLOR not sent yet
part_chunk:
    beqz    pleft, part_end
    sltiu   $t0, pleft, PART_CHUNK + 1
    bnez    $t0, part_n
    move    pnum, pleft
    li      pnum, PART_CHUNK
part_n:
    subu    pleft, pleft, pnum
    li      dmem, INBUF
    move    dram, psrc
    sll     dlen, pnum, 4
    jal     dma_read
    addiu   dlen, dlen, -1
    sll     $t0, pnum, 4
    addu    psrc, psrc, $t0
    li      pin, INBUF
    li      pcur, PSCR                  // this pair's buffer
    li      pprev, PSCR + 32            // the previous pair's
    li      prej, 0x0011                // reject bits of the previous pair: none yet

// Software pipelined: each iteration runs the vector pass of pair N (pin, into pcur) and
// the scalar emit of pair N - 1 (pprev, rgba / st at -24 / -20 / -8 / -4 of pin, reject
// bits in prej), interleaved for dual issue; one extra iteration drains the last pair.
part_pair:
    lw      $t5, OUTLIMIT($zero)
    ldv     vin[0], 0(pin)
    sltu    $t0, $t5, outptr
    beqz    $t0, part_room
    ldv     vin[8], 16(pin)
    jal     flush_out                   // a pair takes at most 64 bytes
    nop
part_room:
    vmudn   vtmp, vmf3, vconst[1]
    lw      prgba, -24(pin)
    lw      pw0, 0(pprev)
    vmadh   vtmp, vmi3, vconst[1]
    vmadn   vtmp, vmf0, vin[0h]
    lw      pw1, 4(pprev)
    vmadh   vtmp, vmi0, vin[0h]
    andi    pkeep, prej, 0x040F
    xor     $t6, prgba, pcol
    vmadn   vtmp, vmf1, vin[1h]
    lw      pst, 8(pprev)
    vmadh   vtmp, vmi1, vin[1h]
    vmadn   vcf, vmf2, vin[2h]
    lh      $t3, 12(pprev)
    or      psend, $t6, pcolnew
    vmadh   vci, vmi2, vin[2h]
    vmudn   vtmp, vCf, vin[3h]
    sltiu   pkeep, pkeep, 1
    sltu    psend, $zero, psend
    vmadh   vpi, vCi, vin[3h]
    vmadn   vpf, vzero, vzero[0]
    and     psend, psend, pkeep
    lh      pdsdx, 14(pprev)
    vmudl   vtmp, vcf, vtrans[3h]
    vmadm   vtmp, vci, vtrans[3h]
    addu    $t5, outptr, pzb
    llv     vin[0], 12(pin)             // s, t of A (vin's x, y, z are used up)
    vmadn   vcf, vcf, vscale[3h]
    sll     $t3, $t3, 16
    vmadh   vci, vci, vscale[3h]
    and     psend, psend, pcolen
    sw      $t3, 4(outptr)
    sw      hdepth, 0(outptr)
    sll     $t3, psend, 3
    vrcph   vrci[3], vci[3]
    vrcpl   vrcf[3], vcf[3]
    addu    prects, prects, pkeep
    vrcph   vrci[3], vzero[0]
    sw      hcolor, 0($t5)
    vrcph   vrci[7], vci[7]
    sw      prgba, 4($t5)
    addu    $t5, $t5, $t3
    vch     vtmp, vci, vci[3h]
    subu    $t3, $zero, pkeep
    vrcpl   vrcf[7], vcf[7]
    and     $t6, $t6, $t3
    vrcph   vrci[7], vzero[0]
    sw      pw1, 4($t5)
    vcl     vtmp, vcf, vcf[3h]
    xor     pcol, pcol, $t6
    vsubc   vwnf, vzero, vcf
    sw      pw0, 0($t5)
    vmudn   vrcf, vrcf, vconst[2]
    sll     $t6, pdsdx, 16
    vmadh   vrci, vrci, vconst[2]
    sltu    pcolnew, psend, pcolnew
    vmadn   vrcf, vzero, vzero[0]
    sw      pst, 8($t5)
    vsub    vwni, vzero, vci
    or      pdsdx, pdsdx, $t6
    sw      pdsdx, 12($t5)
    lw      pw0, 16(pprev)
    vmudl   vtmp, vwnf, vrcf
    addu    $t5, $t5, prect
    vmadm   vtmp, vwni, vrcf
    llv     vin[8], 28(pin)             // s, t of B
    vmadn   vnf, vwnf, vrci
    subu    $t5, $t5, outptr
    vmadh   vni, vwni, vrci
    vmudn   vtmp, vrcf, vconst[2]
    lw      prgba, -8(pin)
    and     $t5, $t5, $t3
    vmadh   vtmp, vrci, vconst[2]
    lh      $t3, 28(pprev)
    vmadl   vtmp, vrcf, vnf
    vmadm   vtmp, vrci, vnf
    xor     $t6, prgba, pcol
    vmadn   vrcf, vrcf, vni
    lw      pw1, 20(pprev)
    addu    outptr, outptr, $t5
    or      psend, $t6, pcolnew
    vmadh   vrci, vrci, vni
    andi    pkeep, prej, 0x40F0
    sltu    psend, $zero, psend
    vmudl   vtmp, vcf, vrcf[3h]
    sll     $t3, $t3, 16
    vmadm   vtmp, vci, vrcf[3h]
    vmadn   vnf, vcf, vrci[3h]
    lh      pdsdx, 30(pprev)
    addu    $t5, outptr, pzb
    vmadh   vni, vci, vrci[3h]
    vmudl   vtmp, vpf, vrcf[3h]
    sltiu   pkeep, pkeep, 1
    vmadm   vtmp, vpi, vrcf[3h]
    and     psend, psend, pkeep
    vmadn   vtmp, vpf, vrci[3h]
    lw      pst, 24(pprev)
    vmadh   vrad, vpi, vrci[3h]
    vmudh   vtmp, vtrans, vconst[1]
    and     psend, psend, pcolen
    cfc2    $at, vcc
    vmadn   vtmp, vnf, vscale
    vmadh   vscr, vni, vscale
    sw      $t3, 4(outptr)
    vmov    vscr[3], vrad[3]
    sll     $t3, psend, 3
    vmov    vscr[7], vrad[7]
    sw      hdepth, 0(outptr)
    sw      hcolor, 0($t5)
    vrcp    vrl[3], vrad[3]
    andi    pnrej, $at, 0x4444
    vrcph   vrh[3], vzero[0]
    vrcp    vrl[7], vrad[7]
    vadd    vhi, vscr, vrad
    xori    pprev, pprev, 0x20
    sw      prgba, 4($t5)
    addu    $t5, $t5, $t3
    vsub    vlo, vscr, vrad
    vge     vtmp, vzero, vhi
    sltu    pcolnew, psend, pcolnew
    cfc2    $at, vcc
    addu    prects, prects, pkeep
    vrcph   vrh[7], vzero[0]
    subu    $t3, $zero, pkeep
    vge     vtmp, vlo, vpc              // x0 / y0 at or past the viewport right / bottom edge
    andi    $at, $at, 0xBB
    or      pnrej, pnrej, $at
    cfc2    $at, vcc
    vge     vcut, vlo, vzero
    sw      pw0, 0($t5)
    vlt     vhi, vhi, vpc
    vge     vscr, vscr, vzero
    vmudl   vtmp, vrl, vpc[7]
    and     $t6, $t6, $t3
    vmadm   vtmp, vrh, vpc[7]
    andi    $at, $at, 0x33              // x, y only (lanes 3 / 7 of vpc are constants)
    or      pnrej, pnrej, $at
    vmadn   vtmp, vrl, vpc[6]
    li      $at, 0x55
    vmadh   vds, vrh, vpc[6]
    vsub    vlo, vcut, vlo              // cut x, y (left / top edge)
    ctc2    $at, vcc
    vmov    vhi[3], vcut[1]
    xor     pcol, pcol, $t6
    addiu   pin, pin, 32
    vmov    vhi[2], vcut[0]
    vmov    vhi[7], vcut[5]
    vmov    vhi[6], vcut[4]
    vmudh   vtmp, vlo, vds[3h]          // acc = cut * dsdx (s10.5 << 7)
    vsar    vcf, vcf, vcf[1]            // its low half
    sltiu   $at, pnum, 2                // odd count: B of the last pair is junk
    sll     $t6, pdsdx, 16
    vsar    vci, vci, vci[0]            // its high half
    addiu   pnum, pnum, -2
    vand    vL, vhi, vpc[2]
    sll     $at, $at, 14
    vmudl   vH, vhi, vpc[3]
    vmudl   vtmp, vcf, vconst[5]        // low >> 7
    vmadn   vtmp, vci, vconst[5]        // + high << 9
    or      prej, pnrej, $at
    slti    $at, pnum, -1
    vmadn   vtmp, vin, vconst[1]        // + s, t
    vsar    vlo, vlo, vlo[2]            // s, t moved (lanes 0, 1, 4, 5), mod 2^16
    vmov    vlo[6], vscr[6]
    vmov    vlo[2], vscr[2]
    vmov    vlo[7], vds[7]
    vmov    vlo[3], vds[3]
    vmudn   vL, vL, vpc[3]
    vadd    vH, vH, vK
    or      pdsdx, pdsdx, $t6
    sdv     vlo[0], 8(pcur)
    sw      pw1, 4($t5)
    vor     vL, vL, vhi[1q]
    sdv     vlo[8], 24(pcur)
    sw      pst, 8($t5)
    sw      pdsdx, 12($t5)
    addu    $t5, $t5, prect
    vmrg    vH, vH, vL[0q]
    subu    $t5, $t5, outptr
    and     $t5, $t5, $t3
    addu    outptr, outptr, $t5
    sdv     vH[0], 0(pcur)
    sdv     vH[8], 16(pcur)
    beqz    $at, part_pair
    xori    pcur, pcur, 0x20
    j       part_chunk
    nop

part_end:
    lw      cmdptr, LIGHTTMP + 0($zero)
    lw      cmdcur, LIGHTTMP + 4($zero)
.ifdef CMD2
    addiu   cmdend, cmdcur, -1          // the end of the half holding the command (cmdcur past it)
    ori     cmdend, cmdend, CMD_HALF - 1
    addiu   cmdend, cmdend, 1
.else
    li      cmdend, CMDBUF + CMDBUF_SIZE
.endif
    sh      prects, PARTCOUNT($zero)
    j       cmd_next
    li      mtxdirty, 0                 // matrix loaded
    .undef pleft
    .undef pnum
    .undef psrc
    .undef pin
    .undef pcur
    .undef pprev
    .undef prej
    .undef pnrej
    .undef pkeep
    .undef prgba
    .undef pst
    .undef pw0
    .undef pw1
    .undef pdsdx
    .undef psend
    .undef pcol
    .undef pcolnew
    .undef pcolen
    .undef pzb
    .undef prect
    .undef hdepth
    .undef hcolor
    .undef prects
    .balign 8
OVL_PART_END:
    .text
.endif
