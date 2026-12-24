// ---- overlay slot ----------------------------------------------------------------------------
// IMEM from OVL_SLOT to OVL_VTX_END is shared: its default occupant is the VTX code (vertex
// transform, lighting, texgen, overlay OVL_VTX, part of the IMEM image); a triangle that needs
// clipping loads the clip overlay over it (OVL_CLIP) and the next VTX loads VTX back. Both
// go through ovl_load, which skips the DMA when the overlay is already resident. The VTX
// entry of cmd_table points at cmd_vtx while VTX is resident and at ovl_stub otherwise
// (ovl_load patches it), so a VTX pays no residency check.
// ovl_stub: every overlay command (cmd_table entry ovl_stub | OVL_* << 10, in handler) loads
// its overlay and enters it at OVL_SLOT.
ovl_stub:
    srl     $t0, handler, 10
    andi    $t0, $t0, 0x1C              // OVL_*
    j       ovl_load
    li      $ra, OVL_SLOT
    .balign 8
    .global OVL_SLOT
OVL_SLOT:

// VTX: w0 = op | dest << 16 | count << 8 | colidx, w1 = RDRAM address of count x 16-byte
// vertices (count 0: COL).
//   in:  s16 x, y, z, pad; u8 r, g, b, a; s16 s, t (colidx: a = COLTAB byte offset of rgba)
//   out: VCACHE[dest..dest+count) (VCACHE_STRIDE bytes each, see docs/KGFX.md)
    .def vcount $t3             // vertices left (counts down by 2 per pair)
    .def vdest  $t4             // dest slot (setup)
    .def vout   $a1             // VCACHE address of the current pair's vertex A
    .def vinp   $a2             // input vertex (INBUF)
    .def vflag  $gp             // CLIPFLAGS entry of the current pair
    .def lmode  $t0             // LIGHTMODE: first pass << 16 | return
    .def vfirst $t1             // first pass: vtx_loop, light_verts or texgen_verts
cmd_vtx:
.ifdef RAWRUN
    srl     $t0, w0, 24                 // RAWRUN shares VTX's entry (ovl_load sets both): op 0x17?
    xori    $t0, $t0, 0x17
    beqz    $t0, rawrun
.ifdef VTX12
    nop
.else
    srl     vcount, w0, 8               // (delay slot: rawrun's first instruction rewrites $t3)
.endif
.endif
.ifdef VTX12
    // VTX12: w0 = op | (count - 1) << 20 | dest << 16 | count * 12 (the game's own word),
    // w1 = segmented address of count 12-byte vertices (see vtx12); dest + count <= 16
    jal     seg_w1
    srl     vcount, w0, 20
    andi    vcount, vcount, 0xF
    addiu   vcount, vcount, 1           // count
    srl     vdest, w0, 16
    andi    vdest, vdest, 0xF           // dest
    andi    $t8, w1, 7                  // input offset (the DMA rounds the address down)
.else
.ifndef RAWRUN
    srl     vcount, w0, 8
.endif
    andi    vcount, vcount, 0xFF        // count
.ifdef NOCOLIDX
    beqz    vcount, cmd_next            // no COL
.else
    beqz    vcount, cmd_col
.endif
    srl     vdest, w0, 16
    andi    vdest, vdest, 0xFF          // dest
    addu    $t1, vdest, vcount
    sltiu   $t1, $t1, 33                // dest + count <= 32 (the cache), else the command is ignored
    beqz    $t1, stk_bad                // and STATUS set (INBUF, CMDBUF, CLIPFLAGS would be overrun)
    mfc0    dmastat, SP_DMA_FULL        // (the first instruction of vtx_dma again)
.endif
    // The vertex DMA is started inline; the setup below runs while it is in flight.
vtx_dma:
    mfc0    dmastat, SP_DMA_FULL
    sll     $t2, vcount, 4
    bnez    dmastat, vtx_dma
    addiu   $t2, $t2, -1                // length - 1
.ifdef VTX12
    li      $t1, VTX12_IN
.else
    li      $t1, INBUF
.endif
    ori     $t2, $t2, 0x1F              // whole 32-byte pairs (interleaved: B parts of an odd last)
    mtc0    $t1, SP_MEM_ADDR
    mtc0    w1, SP_DRAM_ADDR
    mtc0    $t2, SP_RD_LEN
    lw      $t0, VTXCOUNT($zero)
    sll     $t1, vdest, 3
    sll     vflag, vdest, 1
    addu    $t0, $t0, vcount
    sw      $t0, VTXCOUNT($zero)
    sll     $t0, vdest, 5
    addu    vout, $t0, $t1
    lw      lmode, LIGHTMODE($zero)     // passes: first << 16 | return
    addiu   vout, vout, VCACHE          // out = VCACHE + dest * 40
    addiu   vflag, vflag, CLIPFLAGS     // CLIPFLAGS + dest * 2
    li      vinp, INBUF                 // in
    srl     vfirst, lmode, 16
vtx_dma_wait:                           // also covers MTX / LIGHT / TEXGEN / COL (in-order queue)
    mfc0    $t5, SP_DMA_BUSY
.ifdef VTX12
    bnez    $t5, vtx_dma_wait
    addiu   $t2, $t8, VTX12_IN
    j       vtx12
    nop
.else
.ifdef NOCOLIDX
    bnez    $t5, vtx_dma_wait
    nop
.else
    bnez    $t5, vtx_dma_wait
    andi    $t5, w0, 3                  // colidx (1) or interleaved (2)
    bnez    $t5, vtx_colidx
    li      $t2, INBUF
.endif
.endif
vtx_ci_done:
    beqz    mtxdirty, vtx_mtx_ok
    nop
    jal     load_matrix
    li      mtxdirty, 0
vtx_mtx_ok:
    jr      vfirst                      // vtx_loop, or light_verts / texgen_verts first
    andi    $ra, lmode, 0xFFFF
.ifdef GBIVTX
vtx_texgen:                             // texgen, then lighting (lit colours overwrite the normals)
    j       light_verts
    li      $ra, vtx_loop
.else
vtx_texgen:                             // lighting, then texgen
    j       texgen_verts
    li      $ra, vtx_loop
.endif
.ifdef RAWRUN
// RAWRUN (op 0x17, through cmd_vtx's opcode test: the entry follows VTX's residency): w0 bits 7..0 = n raw
// RDP commands in the next n list slots (a lightmap patch's state), copied by rr_copy (core.S). w1 != 0: a
// test triangle (vertex refs in w1 bits 23..0, as TRI) of the patch, planar by construction (baker): when
// back faces are culled, its three vertices need no clipping and twice its screen area is at least
// RR_FACE_MIN (1/16 px^2, s13.2 coordinates: the sign is safe from rounding), the patch faces away and
// the run and the next w0 bits 15..8 slots (its TRIs) are skipped. n = 0: nothing (TEXGEN is a no-op).
    .equ RR_FACE_MIN, 32
rawrun:
    andi    $t3, w0, 0xFF
    beqz    $t3, cmd_next
    srl     $t1, w1, 5
    beqz    w1, rr_copy
    andi    $t1, $t1, 0x7F8             // p2
    srl     $t0, w1, 13
    andi    $t0, $t0, 0x7F8             // p1
    sll     $t2, w1, 3
    andi    $t2, $t2, 0x7F8             // p3
    llv     $v4[0], 0x10($t1)           // screen x, y
    llv     $v14[0], 0x10($t0)
    llv     $v5[0], 0x10($t2)
    lhu     $t4, 0x1A($t0)              // clip flags
    lhu     $t5, 0x1A($t1)
    vsub    $v6, $v14, $v4              // p1 - p2
    lhu     $t6, 0x1A($t2)
    vsub    $v4, $v4, $v14              // e1 = p2 - p1
    or      $t4, $t4, $t5
    vsub    $v5, $v5, $v14              // e2 = p3 - p1
    or      $t4, $t4, $t6
    vmudh   $v15, $v4, $v5[1]           // as tri: cross(e1, e2) (clamped), > 0 = back
    andi    $t4, $t4, CLIP_PLANES_MASK
    vmadh   $v7, $v5, $v6[1]
    lw      $t7, CULLMODE($zero)
    bnez    $t4, rr_copy                // a vertex past near / far / the guard band: no test
    mfc2    $t6, $v7[0]                 // (delay slot: rr_copy does not read $t6)
    bgez    $t7, rr_copy                // back faces not culled
    slti    $t6, $t6, RR_FACE_MIN
    bnez    $t6, rr_copy
    srl     $t2, w0, 8
    andi    $t2, $t2, 0xFF              // the patch's TRI slots
    addu    $t2, $t2, $t3
    sll     $t2, $t2, 3                 // bytes skipped
    subu    $t4, cmdend, cmdcur         // bytes still buffered
    sltu    $t5, $t4, $t2
    beqz    $t5, cmd_next               // all buffered: the fetch goes on past them
    addu    cmdcur, cmdcur, $t2
    subu    $t4, cmdptr, $t4            // RDRAM address of the slot after the header
    addu    cmdptr, $t4, $t2            // not all: refetch from past them
    j       cmd_next
    move    cmdcur, cmdend
.endif
    .undef vdest
    .undef lmode
    .undef vfirst

    .def outa   $t9             // VCACHE address of the previous pair's vertex A, B
    .def outb   $t8
    .def flga   $k0             // CLIPFLAGS entry of the previous pair's A, B
    .def flgb   $k1
    .def hasb   $t5             // 1: the pair has a vertex B, then B's offsets (scratch)
    .def bflg   $a0             // CLIPFLAGS offset of B: 2, or 0 without B
    .def bout   $a3             // VCACHE offset of B: VCACHE_STRIDE, or 0 without B
    .def ccw    $t0             // VCC of the +-W compare, then of +-4W
    .def ccg    $t1             // ... merged: 4W << 16 | W
    .def flaga  $t2             // packed clip flags of A, B (stored a pair later)
    .def flagb  $t7
vtx_loop:
    // Software-pipelined over vertex pairs: each iteration transforms pair k (clip, 1/w, clip
    // flags) and finishes pair k - 1 (NDC, screen, all stores to outa = vertex A, outb = B).
    // Pair -1 is junk stored over slot `dest` (pair 0 overwrites it); vtx_last finishes the
    // last pair. When a pair has no vertex B, outb = outa and every B store comes before the
    // matching A store. The instruction order of vtx_iter is tools/rsp_sched.mjs's.
.ifndef NOFOG                           // NOFOG: no fog state (FOG is ignored), vfb is vfa (regs.S)
    li      flga, FOGMUL
.endif
    move    outa, vout
    move    outb, vout
.ifndef NOFOG
    ldv     vfog[0], FOGDATA - 0x1000($zero) // (DMEM wraps; v27.. are free after light / texgen)
    ldv     vfog[8], FOGDATA - 0x1000($zero)
.ifdef FOGZ
    lsv     vfmul[6], 0(flga)           // fm (lanes 3, 7)
    lsv     vfmul[14], 0(flga)
.else
    lsv     vfmul[0], 0(flga)
.endif
.endif
    move    flga, vflag                 // flags of the previous pair: A, B
    move    flgb, vflag
vtx_iter:
.ifdef GBIVTX
.ifdef FOGZ
    sdv     vattr[8], 0x20(outb)
    vmudl   vtmp, vcf, vrcf[3h]         // previous pair: NDC = clip * 1/w (32x32 -> s15.16)
    vmadm   vtmp, vci, vrcf[3h]
    sdv     vattr[0], 0x20(outa)
    vmadn   vnf, vcf, vrci[3h]
    sdv     vci[8], 0x00(outb)
    vmadh   vni, vci, vrci[3h]
    llv     vattr[4], 8(vinp)
    ldv     vin[0], 0(vinp)
    slti    hasb, vcount, 2             // this pair has no vertex B: its B stores go to A
    ldv     vin[8], 16(vinp)
    // previous pair: fog = clamp(fm * NDC z + fo, 0, limit) (lanes 3, 7), as the GBI does
    vmudm   vtmp, vfmul, vnf[2h]
    sh      flagb, 0(flgb)              // flags of the previous pair
    vmadh   vfd, vfmul, vni[2h]
    vmudh   vtmp, vtrans, vconst[1]     // screen = trans + NDC * scale
    xori    hasb, hasb, 1
    vmadn   vtmp, vnf, vscale
    sh      flaga, 0(flga)
    vmadh   vscr, vni, vscale
    llv     vattr[12], 24(vinp)

    vmudn   vtmp, vmf3, vconst[1]       // clip = M * (x, y, z, 1)
    sdv     vci[0], 0x00(outa)
    sll     bflg, hasb, 1
    vmadh   vtmp, vmi3, vconst[1]
    sdv     vcf[8], 0x08(outb)
    vmadn   vtmp, vmf0, vin[0h]
    vmadh   vtmp, vmi0, vin[0h]
    sdv     vcf[0], 0x08(outa)
    ssv     vrcf[14], 0x18(outb)
    vmadn   vtmp, vmf1, vin[1h]
    vmadh   vtmp, vmi1, vin[1h]
    llv     vattr[0], 12(vinp)          // GBI vertex A: r g b a (lanes 0, 1), s t (2, 3)
    vmadn   vcf, vmf2, vin[2h]
    ssv     vrcf[6], 0x18(outa)
    vmadh   vci, vmi2, vin[2h]
    sll     bout, hasb, 5
    vadd    vfd, vfd, vfog[0]
    sh      flagb, 0x1A(outb)
    addu    flgb, vflag, bflg
    // previous pair: z >= 0 (rounding puts near-plane vertices at -1, -2, and the triangle
    // setup needs z deltas inside s16), 1/w integer in lanes 3, 7 before it is replaced
    vge     vzc, vscr, vzero
    // W normalize: clip *= K (16.16: integer in viewport scale lane 3, fraction in trans lane
    // 3). A uniform scale keeps NDC, the clip compares and the guard band; it brings W near 1
    // so that the reciprocal below (2^31 / W as s15.16) keeps its bits.
    vmudl   vtmp, vcf, vtrans[3h]
    move    flga, vflag
    vmadm   vtmp, vci, vtrans[3h]
    vmadn   vcf, vcf, vscale[3h]
    sh      flaga, 0x1A(outa)
    vmadh   vci, vci, vscale[3h]
    vmov    vscr[7], vrci[7]
    sll     hasb, hasb, 3
    vmov    vscr[3], vrci[3]
    llv     vattr[8], 28(vinp)          // GBI vertex B: r g b a (lanes 4, 5), s t (6, 7)
    // Clip flags (offset 0x1A, K64_KGFX_CLIP_*): 32-bit compares of x, y, z against +-W and
    // of x, y against +-4W (guard band). VCC low byte = C <= -W, high byte = C >= W, one bit
    // per lane (A in lanes 0..3, B in 4..7). Both compares come first, so that the flag
    // decode pairs with the reciprocal.
    vmudn   vtmp, vcf, vconst[4]        // 4W
    addiu   vflag, vflag, 4
    vmadh   v4wi, vci, vconst[4]
    addiu   vcount, vcount, -2
    addu    bout, bout, hasb            // 40 or 0
    vmadn   v4wf, vzero, vzero[0]
    vch     vtmp, vci, vci[3h]
    // 1/w (32-bit reciprocal of the s15.16 w: result = 2^31 / W, i.e. 0.5/w in s15.16)
    vrcph   vrci[3], vci[3]
    vmov    vscr[2], vzc[2]             // z >= 0
    vcl     vtmp, vcf, vcf[3h]
    cfc2    ccw, vcc
    vch     vtmp, vci, v4wi[3h]
    vmov    vscr[6], vzc[6]
    vcl     vtmp, vcf, v4wf[3h]
    addiu   vinp, vinp, 32
    cfc2    ccg, vcc
    // previous pair: clamp (VCC is free after the cfc2), b << 8 | fog alpha (B first)
    vge     vfd, vfd, vzero
    vrcpl   vrcf[3], vcf[3]
    // Flags: VCC low byte = C <= -W (or -4W), high byte = C >= W, A's bits in each byte's low
    // nibble, B's in the high one. A = (ccw & 0x707) | (ccg & 0x303) << 4, B = (ccw >> 4 &
    // 0x707) | (ccg & 0x3030): -x -y -z . -4x -4y . . +x +y +z . +4x +4y (K64_KGFX_CLIP_*).
    vrcph   vrci[3], vzero[0]
    srl     flagb, ccw, 4
    andi    $t4, ccg, 0x0303
    vrcph   vrci[7], vci[7]
    vrcpl   vrcf[7], vcf[7]
    andi    $t5, ccg, 0x3030
    sdv     vscr[8], 0x10(outb)
    vlt     vfd, vfd, vfog[2]
    vsubc   vwnf, vzero, v4wf           // -4w for the Newton-Raphson step (W is normalized near 1)
    sll     $t4, $t4, 4
    andi    flaga, ccw, 0x0707          // A (cfc2 sign-extends: the masks drop it)
    vsub    vwni, vzero, v4wi
    vrcph   vrci[7], vzero[0]
    sdv     vscr[0], 0x10(outa)
    vor     vfb, vfa, vfd               // previous pair's b << 8 | fog alpha
    andi    flagb, flagb, 0x0707        // B
    // one Newton-Raphson step on y = x0 / 2 (table result, ~11 bits), folding the x2:
    // x1 = x0 * (2 - w * x0) = 4 * y + y * (-4w * y)
    vmudl   vtmp, vwnf, vrcf
    or      flagb, flagb, $t5
    vmadm   vtmp, vwni, vrcf
    vmadn   vnf, vwnf, vrci
    or      flaga, flaga, $t4
    vmadh   vni, vwni, vrci
    vmudn   vtmp, vrcf, vconst[4]
    ssv     vfb[14], 0x22(outb)         // previous pair: b << 8 | fog alpha (B first)
    vmadh   vtmp, vrci, vconst[4]
    addu    outb, vout, bout
    vmadl   vtmp, vrcf, vnf
    ssv     vfb[6], 0x22(outa)
    move    outa, vout
    vmadm   vtmp, vrci, vnf
    addiu   vout, vout, 2 * VCACHE_STRIDE
    vmadn   vrcf, vrcf, vni
    vmadh   vrci, vrci, vni
    bgtz    vcount, vtx_iter
    vand    vfa, vfog, vattr[1h]        // b, a & mask (lanes 3, 7)
.else
    ldv     vin[0], 0(vinp)
    vmudl   vtmp, vcf, vrcf[3h]         // previous pair: NDC = clip * 1/w (32x32 -> s15.16)
    sdv     vattr[8], 0x20(outb)
    vmadm   vtmp, vci, vrcf[3h]
    slti    hasb, vcount, 2             // this pair has no vertex B: its B stores go to A
    vmadn   vnf, vcf, vrci[3h]
    sdv     vattr[0], 0x20(outa)
    vmadh   vni, vci, vrci[3h]
    sdv     vci[8], 0x00(outb)
    vmudh   vtmp, vtrans, vconst[1]     // screen = trans + NDC * scale
    vor     vfb, vfa, vfd               // previous pair's b << 8 | fog alpha
    sdv     vci[0], 0x00(outa)
    vmadn   vtmp, vnf, vscale
    ldv     vin[8], 16(vinp)
    vmadh   vscr, vni, vscale
    sdv     vcf[8], 0x08(outb)
    xori    hasb, hasb, 1

    vmudn   vtmp, vmf3, vconst[1]       // clip = M * (x, y, z, 1)
    vmadh   vtmp, vmi3, vconst[1]
    llv     vattr[8], 28(vinp)          // GBI vertex B: r g b a (lanes 4, 5), s t (6, 7)
    vmadn   vtmp, vmf0, vin[0h]
    sll     bflg, hasb, 1
    vmadh   vtmp, vmi0, vin[0h]
    sll     bout, hasb, 5
    sll     hasb, hasb, 3
    vmadn   vtmp, vmf1, vin[1h]
    vmadh   vtmp, vmi1, vin[1h]
    sdv     vcf[0], 0x08(outa)
    ssv     vrcf[14], 0x18(outb)
    vmadn   vcf, vmf2, vin[2h]
    ssv     vrcf[6], 0x18(outa)
    vmadh   vci, vmi2, vin[2h]
    // previous pair: z >= 0 (rounding puts near-plane vertices at -1, -2, and the triangle
    // setup needs z deltas inside s16), 1/w integer in lanes 3, 7 before it is replaced
    vge     vzc, vscr, vzero
    sh      flagb, 0(flgb)              // flags of the previous pair
    sh      flaga, 0(flga)
    vmov    vscr[7], vrci[7]
    sh      flagb, 0x1A(outb)
    vmov    vscr[3], vrci[3]
    addu    bout, bout, hasb            // 40 or 0
    vsub    vfd, vci, vfog[0]           // fog of this pair: w - start (lanes 3, 7)
    // W normalize: clip *= K (16.16: integer in viewport scale lane 3, fraction in trans lane
    // 3). A uniform scale keeps NDC, the clip compares and the guard band; it brings W near 1
    // so that the reciprocal below (2^31 / W as s15.16) keeps its bits. Fog used W unscaled.
    vmudl   vtmp, vcf, vtrans[3h]
    llv     vattr[12], 24(vinp)
    vmadm   vtmp, vci, vtrans[3h]
    vmadn   vcf, vcf, vscale[3h]
    addu    flgb, vflag, bflg
    vmadh   vci, vci, vscale[3h]
    vmudm   vtmp, vfd, vfog[2]          // fog * (Ki + Kf / 65536), clamped to s16
    llv     vattr[4], 8(vinp)
    sh      flaga, 0x1A(outa)
    vmadh   vfd, vfd, vfog[1]
    move    flga, vflag
    vmov    vscr[6], vzc[6]
    // 1/w (32-bit reciprocal of the s15.16 w: result = 2^31 / W, i.e. 0.5/w in s15.16)
    vrcph   vrci[3], vci[3]
    addiu   vflag, vflag, 4
    addiu   vcount, vcount, -2
    vrcpl   vrcf[3], vcf[3]
    vmov    vscr[2], vzc[2]             // z >= 0
    ssv     vfb[14], 0x22(outb)         // previous pair: b << 8 | fog alpha (B first)
    vch     vtmp, vci, vci[3h]
    llv     vattr[0], 12(vinp)          // GBI vertex A: r g b a (lanes 0, 1), s t (2, 3)
    ssv     vfb[6], 0x22(outa)
    // Clip flags (offset 0x1A, K64_KGFX_CLIP_*): 32-bit compares of x, y, z against +-W and
    // of x, y against +-4W (guard band). VCC low byte = C <= -W, high byte = C >= W, one bit
    // per lane (A in lanes 0..3, B in 4..7). Both compares come first, so that the flag
    // decode pairs with the reciprocal.
    vmudn   vtmp, vcf, vconst[4]        // 4W
    vmadh   v4wi, vci, vconst[4]
    vmadn   v4wf, vzero, vzero[0]
    // Flags: VCC low byte = C <= -W (or -4W), high byte = C >= W, A's bits in each byte's low
    // nibble, B's in the high one. A = (ccw & 0x707) | (ccg & 0x303) << 4, B = (ccw >> 4 &
    // 0x707) | (ccg & 0x3030): -x -y -z . -4x -4y . . +x +y +z . +4x +4y (K64_KGFX_CLIP_*).
    vrcph   vrci[3], vzero[0]
    sdv     vscr[8], 0x10(outb)
    vcl     vtmp, vcf, vcf[3h]
    sdv     vscr[0], 0x10(outa)
    cfc2    ccw, vcc
    vrcph   vrci[7], vci[7]
    vch     vtmp, vci, v4wi[3h]
    vcl     vtmp, vcf, v4wf[3h]
    vrcpl   vrcf[7], vcf[7]
    cfc2    ccg, vcc
    srl     flagb, ccw, 4
    vge     vfd, vfd, vzero             // (VCC is free after the cfc2)
    vsubc   vwnf, vzero, v4wf           // -4w for the Newton-Raphson step (W is normalized near 1)
    addiu   vinp, vinp, 32
    vsub    vwni, vzero, v4wi
    vrcph   vrci[7], vzero[0]
    andi    $t4, ccg, 0x0303
    andi    $t5, ccg, 0x3030
    vmudl   vfd, vfd, vfmul[0]          // * (2 * max + 2) >> 16: 0..max
    andi    flagb, flagb, 0x0707        // B
    // one Newton-Raphson step on y = x0 / 2 (table result, ~11 bits), folding the x2:
    // x1 = x0 * (2 - w * x0) = 4 * y + y * (-4w * y)
    vmudl   vtmp, vwnf, vrcf
    addu    outb, vout, bout
    vmadm   vtmp, vwni, vrcf
    vmadn   vnf, vwnf, vrci
    andi    flaga, ccw, 0x0707          // A (cfc2 sign-extends: the masks drop it)
    vmadh   vni, vwni, vrci
    sll     $t4, $t4, 4
    vmudn   vtmp, vrcf, vconst[4]
    vmadh   vtmp, vrci, vconst[4]
    move    outa, vout
    vmadl   vtmp, vrcf, vnf
    or      flaga, flaga, $t4
    or      flagb, flagb, $t5
    vmadm   vtmp, vrci, vnf
    vmadn   vrcf, vrcf, vni
    addiu   vout, vout, 2 * VCACHE_STRIDE
    vmadh   vrci, vrci, vni
    bgtz    vcount, vtx_iter
    vand    vfa, vfog, vattr[1h]        // b, a & mask (lanes 3, 7)
.endif
.else
    sdv     vattr[8], 0x20(outb)
    vmudl   vtmp, vcf, vrcf[3h]         // previous pair: NDC = clip * 1/w (32x32 -> s15.16)
    vmadm   vtmp, vci, vrcf[3h]
    sdv     vattr[0], 0x20(outa)
    ldv     vin[0], 0(vinp)
    vmadn   vnf, vcf, vrci[3h]
    sdv     vci[8], 0x00(outb)
    vmadh   vni, vci, vrci[3h]
    slti    hasb, vcount, 2             // this pair has no vertex B: its B stores go to A
    vmudh   vtmp, vtrans, vconst[1]     // screen = trans + NDC * scale
    ldv     vin[8], 16(vinp)
.ifndef NOFOG
    vor     vfb, vfa, vfd               // previous pair's b << 8 | fog alpha
.endif
    vmadn   vtmp, vnf, vscale
    xori    hasb, hasb, 1
    vmadh   vscr, vni, vscale

    vmudn   vtmp, vmf3, vconst[1]       // clip = M * (x, y, z, 1)
    vmadh   vtmp, vmi3, vconst[1]
    sdv     vci[0], 0x00(outa)
    sdv     vcf[8], 0x08(outb)
    vmadn   vtmp, vmf0, vin[0h]
    vmadh   vtmp, vmi0, vin[0h]
    sdv     vcf[0], 0x08(outa)
    vmadn   vtmp, vmf1, vin[1h]
    sh      flagb, 0(flgb)              // flags of the previous pair
    vmadh   vtmp, vmi1, vin[1h]
    ssv     vrcf[14], 0x18(outb)
    ldv     vattr[8], 24(vinp)
    vmadn   vcf, vmf2, vin[2h]
    sh      flaga, 0(flga)
    vmadh   vci, vmi2, vin[2h]
    sll     bout, hasb, 5
    // previous pair: z >= 0 (rounding puts near-plane vertices at -1, -2, and the triangle
    // setup needs z deltas inside s16), 1/w integer in lanes 3, 7 before it is replaced
    vge     vzc, vscr, vzero
    vmov    vscr[7], vrci[7]
    ldv     vattr[0], 8(vinp)
    vmov    vscr[3], vrci[3]
    ssv     vrcf[6], 0x18(outa)
.ifndef NOFOG
    vsub    vfd, vci, vfog[0]           // fog of this pair: w - start (lanes 3, 7)
.endif
    // W normalize: clip *= K (16.16: integer in viewport scale lane 3, fraction in trans lane
    // 3). A uniform scale keeps NDC, the clip compares and the guard band; it brings W near 1
    // so that the reciprocal below (2^31 / W as s15.16) keeps its bits. Fog used W unscaled.
    vmudl   vtmp, vcf, vtrans[3h]
    vmadm   vtmp, vci, vtrans[3h]
    sll     bflg, hasb, 1
    vmadn   vcf, vcf, vscale[3h]
    sh      flagb, 0x1A(outb)
    vmadh   vci, vci, vscale[3h]
    vmov    vscr[6], vzc[6]
    addiu   vcount, vcount, -2
    sh      flaga, 0x1A(outa)
    vmov    vscr[2], vzc[2]             // z >= 0
.ifndef NOFOG
    vmudm   vtmp, vfd, vfog[2]          // fog * (Ki + Kf / 65536), clamped to s16
.endif
    ssv     vfb[14], 0x22(outb)         // previous pair: b << 8 | fog alpha (B first)
.ifndef NOFOG
    vmadh   vfd, vfd, vfog[1]
.endif
    ssv     vfb[6], 0x22(outa)
    addu    flgb, vflag, bflg
    vch     vtmp, vci, vci[3h]
    vcl     vtmp, vcf, vcf[3h]
    sll     hasb, hasb, 3
    cfc2    ccw, vcc
    // 1/w (32-bit reciprocal of the s15.16 w: result = 2^31 / W, i.e. 0.5/w in s15.16)
    vrcph   vrci[3], vci[3]
    // Clip flags (offset 0x1A, K64_KGFX_CLIP_*): 32-bit compares of x, y, z against +-W and
    // of x, y against +-4W (guard band). VCC low byte = C <= -W, high byte = C >= W, one bit
    // per lane (A in lanes 0..3, B in 4..7). Both compares come first, so that the flag
    // decode pairs with the reciprocal.
    vmudn   vtmp, vcf, vconst[4]        // 4W
    vmadh   v4wi, vci, vconst[4]
    vmadn   v4wf, vzero, vzero[0]
    vrcpl   vrcf[3], vcf[3]
    move    flga, vflag
    sdv     vscr[8], 0x10(outb)
    // Flags: VCC low byte = C <= -W (or -4W), high byte = C >= W, A's bits in each byte's low
    // nibble, B's in the high one. A = (ccw & 0x707) | (ccg & 0x303) << 4, B = (ccw >> 4 &
    // 0x707) | (ccg & 0x3030): -x -y -z . -4x -4y . . +x +y +z . +4x +4y (K64_KGFX_CLIP_*).
    vrcph   vrci[3], vzero[0]
    addiu   vinp, vinp, 32
    vch     vtmp, vci, v4wi[3h]
    addiu   vflag, vflag, 4
    vcl     vtmp, vcf, v4wf[3h]
    vrcph   vrci[7], vci[7]
    cfc2    ccg, vcc
.ifndef NOFOG
    vge     vfd, vfd, vzero             // (VCC is free after the cfc2)
.endif
    srl     flagb, ccw, 4
    vsubc   vwnf, vzero, v4wf           // -4w for the Newton-Raphson step (W is normalized near 1)
    andi    flagb, flagb, 0x0707        // B
    vrcpl   vrcf[7], vcf[7]
    addu    bout, bout, hasb            // 40 or 0
    sdv     vscr[0], 0x10(outa)
    vsub    vwni, vzero, v4wi
    vrcph   vrci[7], vzero[0]
    move    outa, vout
.ifndef NOFOG
    vmudl   vfd, vfd, vfmul[0]          // * (2 * max + 2) >> 16: 0..max
.endif
    andi    $t5, ccg, 0x3030
    andi    $t4, ccg, 0x0303
    // one Newton-Raphson step on y = x0 / 2 (table result, ~11 bits), folding the x2:
    // x1 = x0 * (2 - w * x0) = 4 * y + y * (-4w * y)
    vmudl   vtmp, vwnf, vrcf
    addu    outb, vout, bout
    vmadm   vtmp, vwni, vrcf
    vmadn   vnf, vwnf, vrci
    vmadh   vni, vwni, vrci
    sll     $t4, $t4, 4
    addiu   vout, vout, 2 * VCACHE_STRIDE
    vmudn   vtmp, vrcf, vconst[4]
    andi    flaga, ccw, 0x0707          // A (cfc2 sign-extends: the masks drop it)
    vmadh   vtmp, vrci, vconst[4]
    or      flaga, flaga, $t4
    vmadl   vtmp, vrcf, vnf
    vmadm   vtmp, vrci, vnf
    or      flagb, flagb, $t5
    vmadn   vrcf, vrcf, vni
    vmadh   vrci, vrci, vni
    bgtz    vcount, vtx_iter
.ifdef NOFOG
    vor     vfa, vzero, vattr[1h]       // b, a (no fog: the mask is all ones)
.else
    vand    vfa, vfog, vattr[1h]        // b, a & mask (lanes 3, 7)
.endif
.endif

vtx_last:                               // stage B of vtx_iter for the last pair
    vmudl   vtmp, vcf, vrcf[3h]
    sdv     vattr[8], 0x20(outb)
    vmadm   vtmp, vci, vrcf[3h]
    sdv     vattr[0], 0x20(outa)
    vmadn   vnf, vcf, vrci[3h]
    sdv     vci[8], 0x00(outb)
    vmadh   vni, vci, vrci[3h]
    sdv     vci[0], 0x00(outa)
    vmudh   vtmp, vtrans, vconst[1]
    sdv     vcf[8], 0x08(outb)
    vmadn   vtmp, vnf, vscale
    sdv     vcf[0], 0x08(outa)
    vmadh   vscr, vni, vscale
    ssv     vrcf[14], 0x18(outb)
.ifdef FOGZ
    vmudm   vtmp, vfmul, vnf[2h]
    vmadh   vfd, vfmul, vni[2h]
    vadd    vfd, vfd, vfog[0]
    vge     vfd, vfd, vzero
    vlt     vfd, vfd, vfog[2]
.endif
.ifndef NOFOG
    vor     vfb, vfa, vfd
.endif
    ssv     vrcf[6], 0x18(outa)
    sh      flagb, 0x1A(outb)
    sh      flaga, 0x1A(outa)
    vge     vtmp, vscr, vzero
    sh      flagb, 0(flgb)
    vmov    vscr[3], vrci[3]
    sh      flaga, 0(flga)
    vmov    vscr[7], vrci[7]
    vmov    vscr[2], vtmp[2]
    vmov    vscr[6], vtmp[6]
    sdv     vscr[8], 0x10(outb)
    sdv     vscr[0], 0x10(outa)
    ssv     vfb[14], 0x22(outb)
    j       cmd_next
    ssv     vfb[6], 0x22(outa)
.ifdef NOFOG
    .space 44                   // NOFOG: the 11 instructions less, kept so that light_verts stays where it is
.endif                          // (the point light overlay's head ends there: plight.S PL_KEEP)
    .undef outa
    .undef outb
    .undef flga
    .undef flgb
    .undef hasb
    .undef bflg
    .undef bout
    .undef ccw
    .undef ccg
    .undef flaga
    .undef flagb
    .undef vflag


// Lighting pass over INBUF ($t3 vertices, in pairs; keeps $a1, $a2, $t3): replaces each
// vertex color with color * (ambient + sum of max(N . L, 0) * light color), clamped to 2.0.
// The normal is the packed norm field (5.6.5 as tiny3d: x bits 15..11, y 10..5, z 4..0).
//   N . L     normal Q15 (x, z scaled 31/32, y 63/64: the light directions undo it) times
//             the model-space light directions (Q14, one light per lane): 3 MACs, as a
//             matrix transform, with the 4 lights in lanes 0..3 (vertex A) and 4..7 (B)
//   light     Q14 per channel: ambient (Q14) + the 4 light colors (Q15) weighted by N . L; the
//             alpha lane is 1.0 (ambient lane 3), so alpha passes through exactly
//   color     (light * rgba << 7) >> 15, x2: exact for light 1.0
    .def vldx   $v24            // light directions: x of lights 0..3 (twice), Q14
    .def vldy   $v25
    .def vldz   $v26
    .def vlc0   $v27            // light colors r, g, b, 0 (twice), Q15
    .def vlc1   $v28
    .def vlc2   $v29
    .def vlc3   $v30
    .def vlamb  $v31            // ambient r, g, b, 1.0
    .def vnsh   $v14            // normal decode: 1, 32, 2048 (shift), then mask
    .def vnmsk  $v15
    .def vlit   $v8             // light per channel of the previous pair
    .def vcol   $v9             // vertex colors of the previous pair (A lanes 0..3, B 4..7)
    .def vnn    $v5             // normal decode scratch (vattr is free here)
// Software-pipelined over four pairs: each iteration decodes the next pair's normals,
// finishes the previous pair (color * light) and stores the one before it in the latency gaps
// of the current pair's N . L and light chains. The loop runs pairs + 1 times; the second
// iteration stores junk over pair 0's colors after loading them, the last one computes a junk
// pair past the input and decodes / loads the two after it (reads only).
    .def lcur   $t8             // LIGHTS, then the current pair in INBUF
    .def lcurb  $t4             // current pair + 4 (B's colour at 20..27 via luv 16)
    .def lbase  $t7             // LIGHTS (suv base: LIGHTTMP is past the 0x7F luv/suv reach)
    .def lst    $t9             // pair stored this iteration
    .def lprev  $k0             // previous pair
    .def lcola  $t1             // lit colours read back from LIGHTTMP: A, B
    .def lcolb  $t2
    .def lcnt   $t5             // iterations left (pairs + 1)
    .def lvcc   $t6             // 0xF0: VCC selecting lanes 4..7
light_verts:
    li      lcur, LIGHTS
    lqv     vldx[0], 0x00(lcur)
    lqv     vldy[0], 0x10(lcur)
    lqv     vldz[0], 0x20(lcur)
    lqv     vlc0[0], 0x30(lcur)
    lqv     vlc1[0], 0x40(lcur)
    lqv     vlc2[0], 0x50(lcur)
    lqv     vlc3[0], 0x60(lcur)
    lqv     vlamb[0], 0x70(lcur)
    lqv     vnsh[0], 0x80(lcur)
    lqv     vnmsk[0], 0x90(lcur)
    move    lbase, lcur
    li      lcur, INBUF                 // current pair
.ifdef GBIVTX
// GBIVTX: the normal is the GBI vertex's s8 r g b (lpv: n << 8, Q15 n / 128; the directions
// undo 127/128), A's in lanes 0..2 and B's in 4..6 (VCC 0xF0 merges them). Its colour is
// white (nmask lanes 0..2 = 0x7F80 are or-ed in), the lit colour goes over r g b a (12, 28).
    .set    LCOL, 12
    li      lvcc, 0xF0                  // VCC: lanes 4..7
    addiu   lcurb, lcur, 4
    lpv     vnn[0], 8(lcurb)            // pair 0: A n (bytes 12..15 in lanes 0..3)
    lpv     vin[0], 24(lcur)            // B n (bytes 28..31 in lanes 4..7)
    ctc2    lvcc, vcc
    li      lst, INBUF                  // pair stored this iteration
    move    lprev, lst                  // previous pair
    lw      lcola, LCOL(lst)            // first store: pair 0's own colors (no-op)
    lw      lcolb, LCOL + 16(lst)
    addiu   lcnt, vcount, 3
    srl     lcnt, lcnt, 1               // pairs + 1 (an odd count lights one junk slot of INBUF)
    vmrg    vni, vin, vnn               // pair 0 normal x, y, z (Q15)
.else
    .set    LCOL, 8
    ldv     vin[8], 16(lcur)
    ldv     vin[0], 0(lcur)
    li      lst, INBUF                  // pair stored this iteration
    move    lprev, lst                  // previous pair
    lw      lcola, LCOL(lst)            // first store: pair 0's own colors (no-op)
    lw      lcolb, LCOL + 16(lst)
    addiu   lcnt, vcount, 3
    srl     lcnt, lcnt, 1               // pairs + 1 (an odd count lights one junk slot of INBUF)
    li      lvcc, 0xF0                  // VCC: lanes 4..7
    vmudn   vtmp, vnsh, vin[3h]         // pad << 0, 5, 11 in the accumulator low half
    ldv     vin[8], 48(lcur)            // pair 1
    vsar    vni, vni, vni[2]
    ldv     vin[0], 32(lcur)
    vand    vni, vni, vnmsk             // pair 0 normal x, y, z (Q15)
.endif
// Each iteration stores the colors read back at the end of the one before (two pairs back),
// so the suv -> lw -> sw round trip stays off the vector chain; the last one is stored on exit.
light_loop:
.ifdef GBIVTX
    vmulf   vtmp, vldx, vni[0h]
    sw      lcola, LCOL(lst)
    sw      lcolb, LCOL + 16(lst)
    vmacf   vtmp, vldy, vni[1h]
    vmacf   vnf, vldz, vni[2h]          // N . L per light (Q14)
    addiu   lcurb, lcur, 4
    vmulf   vscr, vlit, vcol            // previous pair: light * color
    luv     vci[0], 8(lcurb)            // A r g b a (u8 << 7, bytes 12..15)
    luv     vcf[0], 24(lcur)            // B r g b a in lanes 4..7 (bytes 28..31)
    lpv     vin[0], 56(lcur)            // B
    move    lst, lprev
    vge     vnf, vnf, vzero
    vmudh   vscr, vscr, vnmsk[3]        // x gain (nmask lane 3: 2 = light 1.0 is x1)
    lpv     vnn[0], 40(lcurb)           // next pair's normals (vni is consumed above): A
    ctc2    lvcc, vcc
    vmrg    vcol, vcf, vci              // vertex colors: A lanes 0..3, B 4..7
    suv     vscr[0], LIGHTTMP - LIGHTS(lbase)
    vmrg    vni, vin, vnn               // next pair's normals
    addiu   lcnt, lcnt, -1
    vor     vcol, vcol, vnmsk           // white (the r g b bytes held the normal)
    vmudh   vtmp, vlamb, vconst[1]
    vmacf   vtmp, vlc0, vnf[0h]
    move    lprev, lcur
    lw      lcolb, LIGHTTMP + 4($zero)
    vmacf   vtmp, vlc1, vnf[1h]
    vmacf   vtmp, vlc2, vnf[2h]
    lw      lcola, LIGHTTMP + 0($zero)
    vmacf   vlit, vlc3, vnf[3h]         // light per channel (Q14, saturates at 2.0)
    bnez    lcnt, light_loop
    addiu   lcur, lcur, 32
.else
    sw      lcola, LCOL(lst)
    vmulf   vtmp, vldx, vni[0h]
    vmacf   vtmp, vldy, vni[1h]
    sw      lcolb, LCOL + 16(lst)
    luv     vci[0], 8(lcur)             // A r g b a (u8 << 7)
    vmacf   vnf, vldz, vni[2h]          // N . L per light (Q14)
    vmulf   vscr, vlit, vcol            // previous pair: light * color
    addiu   lcurb, lcur, 4
    vmudn   vtmp, vnsh, vin[3h]         // next pair's normals (vni is consumed above)
    luv     vcf[0], 16(lcurb)           // B r g b a in lanes 4..7 (bytes 20..27)
    ldv     vin[8], 80(lcur)            // the pair after
    vsar    vnn, vnn, vnn[2]
    move    lst, lprev
    vge     vnf, vnf, vzero
    vmudh   vscr, vscr, vnmsk[3]        // x gain (nmask lane 3: 2 = light 1.0 is x1)
    ldv     vin[0], 64(lcur)
    ctc2    lvcc, vcc
    vmrg    vcol, vcf, vci              // vertex colors: A lanes 0..3, B 4..7
    move    lprev, lcur
    vand    vni, vnn, vnmsk
    vmudh   vtmp, vlamb, vconst[1]
    addiu   lcnt, lcnt, -1
    vmacf   vtmp, vlc0, vnf[0h]
    suv     vscr[0], LIGHTTMP - LIGHTS(lbase)
    lw      lcolb, LIGHTTMP + 4($zero)
    vmacf   vtmp, vlc1, vnf[1h]
    vmacf   vtmp, vlc2, vnf[2h]
    lw      lcola, LIGHTTMP + 0($zero)
    vmacf   vlit, vlc3, vnf[3h]         // light per channel (Q14, saturates at 2.0)
    bnez    lcnt, light_loop
    addiu   lcur, lcur, 32
.endif
    sw      lcola, LCOL(lst)
    jr      $ra
    sw      lcolb, LCOL + 16(lst)
    .undef vlit
    .undef vcol
    .undef vnn
    .undef lcurb
    .undef lbase
    .undef lprev
    .undef lcola
    .undef lcolb
    .undef lvcc

.ifdef RAWRUN
    .equ texgen_verts, vtx_loop         // no texgen: GEOMMODE's TEXGEN bit adds no pass
.else
// Texture coordinate pass over INBUF ($t3 vertices, in pairs; keeps $a1, $a2, $t3): s, t =
// off + scale * (N . axis) / 2, with the two model-space view axes (Q14, lanes 0, 1 for
// vertex A, 4, 5 for B) against the decoded normal as in light_verts.
    .def vnn    $v5             // normal decode scratch (vattr is free here)
// Software-pipelined like light_verts: each iteration stores the previous pair's s, t and
// decodes the next pair's normals in the latency gaps of the current pair. The loop runs
// pairs + 1 times; the first iteration stores junk over pair 0's s, t, the last one computes
// a junk pair past the input (reads only).
// The axes are read from the DMEM address in the block's nshift lane 3 (a lane the normal
// decode masks off): the block's own dir (TEXGEN), or LIGHTS + 4 (texgen view: lights 2 and
// 3 of a LIGHTV block, kept in model space by the matrix stack; an unaligned lqv leaves lanes
// 6, 7 as they were, and lanes 2, 3, 6, 7 have scale and offset 0).
texgen_verts:
    lhu     lcur, TEXGEN + 0x56($zero)
    lqv     vldx[0], 0x00(lcur)
    lqv     vldy[0], 0x10(lcur)
    lqv     vldz[0], 0x20(lcur)
    lqv     vlc0[0], TEXGEN + 0x30 - 0x1000($zero) // scale (DMEM wraps)
    lqv     vlc1[0], TEXGEN + 0x40 - 0x1000($zero) // offset
    lqv     vnsh[0], TEXGEN + 0x50 - 0x1000($zero)
    lqv     vnmsk[0], TEXGEN + 0x60 - 0x1000($zero)
    li      lcur, INBUF                 // current pair
.ifdef GBIVTX
// GBIVTX: normals as light_verts' (lpv of the s8 r g b, merged under VCC 0xF0); s, t go to
// the GBI vertex's 8 / 24. Texgen runs before lighting, which overwrites the normals.
    .def tcurb  $t4             // current pair + 4 (A's normal at 12)
    .def tvcc   $t6
    .set    TGST, 8
    li      tvcc, 0xF0
    addiu   tcurb, lcur, 4
    lpv     vnn[0], 8(tcurb)            // pair 0: A n in lanes 0..3
    lpv     vin[0], 24(lcur)            // B n in lanes 4..7
    ctc2    tvcc, vcc                   // (nothing below changes VCC)
    move    lst, lcur                   // previous pair (stores)
    addiu   lcnt, vcount, 3
    srl     lcnt, lcnt, 1               // pairs + 1
    vmrg    vni, vin, vnn               // pair 0 normal x, y, z (Q15)
.else
    .set    TGST, 12
    ldv     vin[0], 0(lcur)
    ldv     vin[8], 16(lcur)
    move    lst, lcur                   // previous pair (stores)
    addiu   lcnt, vcount, 3
    srl     lcnt, lcnt, 1               // pairs + 1
    vmudn   vtmp, vnsh, vin[3h]
    ldv     vin[0], 32(lcur)            // pair 1
    vsar    vni, vni, vni[2]
    ldv     vin[8], 48(lcur)
    vand    vni, vni, vnmsk             // pair 0 normal x, y, z (Q15)
.endif
texgen_loop:
    vmulf   vtmp, vldx, vni[0h]
    slv     vnf[0], TGST(lst)
    vmacf   vtmp, vldy, vni[1h]
    slv     vnf[8], TGST + 16(lst)
    vmacf   vnf, vldz, vni[2h]          // N . axis (Q14)
    move    lst, lcur
.ifdef GBIVTX
    addiu   tcurb, lcur, 4
    lpv     vnn[0], 40(tcurb)           // next pair's normals: A
    lpv     vin[0], 56(lcur)            // B
    vmudh   vtmp, vlc1, vconst[1]
    addiu   lcnt, lcnt, -1
    vmacf   vnf, vlc0, vnf              // s, t (s10.5)
    vmrg    vni, vin, vnn
    .undef tcurb
    .undef tvcc
.else
    vmudn   vtmp, vnsh, vin[3h]         // next pair's normals
    ldv     vin[0], 64(lcur)            // the pair after
    vsar    vnn, vnn, vnn[2]
    ldv     vin[8], 80(lcur)
    vmudh   vtmp, vlc1, vconst[1]
    addiu   lcnt, lcnt, -1
    vmacf   vnf, vlc0, vnf              // s, t (s10.5)
    vand    vni, vnn, vnmsk
.endif
    bnez    lcnt, texgen_loop
    addiu   lcur, lcur, 32
    jr      $ra
    nop
    .undef vnn
    .undef lcur
    .undef lst
    .undef lcnt
.endif
    .undef vcount
    .undef vout
    .undef vinp

.ifdef XBUS
.ifndef VTX12
    .equ XB_COLVTX, 1           // XBUS: the colour index / interleave passes move here from
    .include "kgfx/colidx.S"    // the resident IMEM (its ring code takes it); no pad
.endif
.endif
.ifndef XB_COLVTX
.ifdef GBIVTX
.ifdef FOGZ
    .space 28                   // FOGZ: +6 instructions
.else
    .space 52                   // pad: the slot is the size of its largest overlay (sprites)
.endif
.else
.ifdef RAWRUN
.ifndef SLIVREJ
    .space 32                   // RAWRUN: texgen out (-148), raw run in (+124)
.endif                          // (SLIVREJ: no pad, the slot is then the size of sprites / cold, 0x478 bytes)
.else
    .space 40                   // pad: the slot is the size of its largest overlay (sprites)
.endif
.endif
.endif
    .balign 8
    .global OVL_VTX_END
OVL_VTX_END:
    .assert OVL_CLIP_END - OVL_SLOT <= OVL_VTX_END - OVL_SLOT, "clip overlay larger than the slot"
    .assert OVL_AUDIO_END - OVL_SLOT <= OVL_VTX_END - OVL_SLOT, "audio overlay larger than the slot"
    .assert OVL_ADPCM_END - OVL_SLOT <= OVL_VTX_END - OVL_SLOT, "adpcm overlay larger than the slot"
    .assert OVL_PART_END - OVL_SLOT <= OVL_VTX_END - OVL_SLOT, "particle overlay larger than the slot"
    .assert OVL_COLD_END - OVL_SLOT <= OVL_VTX_END - OVL_SLOT, "cold overlay larger than the slot"
    .assert OVL_BONES_END - OVL_SLOT <= OVL_COLD_END - OVL_SLOT && bones_main == OVL_SLOT, "bones overlay: entry at OVL_SLOT, loaded with the cold length code"
    .assert INBUF_SIZE >= 0x130, "bones overlay: block, S, output in INBUF"
    .assert OVL_MORPH_END - OVL_SLOT <= OVL_COLD_END - OVL_SLOT && morph_main == OVL_SLOT, "morph overlay: entry at OVL_SLOT, loaded with the cold length code"
    .assert VCACHE == 0x100 && CMDBUF >= 0x800, "morph overlay: work areas in 0x100..0x7FF (vertex cache, input buffer)"
    .assert cmd_vtx == OVL_SLOT && cold_main == OVL_SLOT && audio_main == OVL_SLOT, "overlay entry must be at OVL_SLOT (ovl_stub)"
    .assert adpcm_main == OVL_SLOT && part_main == OVL_SLOT, "overlay entry must be at OVL_SLOT (ovl_stub)"
    .assert OVL_FX_END - OVL_SLOT <= OVL_VTX_END - OVL_SLOT && fx_main == OVL_SLOT, "fx overlay"
    .assert plight_main == PL_BASE && OVL_PLIGHT_END == OVL_VTX_END, "point light overlay must end at OVL_VTX_END (PL_LEN)"
    .assert OVL_SPRITES_END - OVL_SLOT <= OVL_VTX_END - OVL_SLOT, "sprite overlay larger than the slot"
    .assert sprites_main == OVL_SLOT && ((OVL_SPRITE - OVL_COLD) << 10) == (1 << 13), "SPRITES entry / cmd_viewport dispatch"
