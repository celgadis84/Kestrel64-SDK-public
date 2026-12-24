// TRI: w0 bits 23..0 = vertex cache slots a, b, c; w1 = a second triangle in the same form,
// present when its bits 31..24 are non-zero.
    .def tret   $s7             // tri / tri_go return address (tri_clip saves it in $fp)
    .def tri2   $s4             // cmd_tri's second triangle (kept across the clipper)
// cmd_tri itself sits right before tri (falls into it).
// The room test reads TRILIM: OUTLIMIT, or LAZYTEX's TRILIMIT (0 while an RDP block is held,
// so the next triangle goes to tri_flush, which sends the block once the triangle is not culled).
.ifdef LAZYTEX
    .equ TRILIM, TRILIMIT
.else
    .equ TRILIM, OUTLIMIT
.endif
cmd_tri_2:
    srl     $t0, tri2, 24
    beqz    $t0, cmd_tri_next
    move    w0, tri2                    // reloaded at cmd_tri_next
    j       tri                         // tail call: returns straight to cmd_tri_next
    ori     tret, $zero, cmd_tri_next
// After a TRI: meshes are long runs of TRI commands, so the next one is checked for TRI and
// entered directly, without the table dispatch (4 cycles less per command). Anything else, or
// the end of CMDBUF, goes through the normal dispatch.
cmd_tri_next:
    lw      w0, 0(cmdcur)
    beq     cmdcur, cmdend, cmd_next    // refill (cmd_next reloads w0, w1)
    lw      w1, 4(cmdcur)
    srl     $t0, w0, 24
    xori    $t0, $t0, 0x13              // TRI
    bnez    $t0, cmd_have_w1 + 4
    srl     opofs, w0, 23               // cmd_have_w1's first instruction
    j       cmd_tri
    addiu   cmdcur, cmdcur, 8

.ifdef TRI4
    .include "kgfx/tri4.S"
.endif

// ---- triangle setup --------------------------------------------------------------------------
// Same math and output as k64_rdp_tri (src/gfx/tri.c), in fixed point. The method follows
// libdragon's rsp_rdpq_tri.inc (Giovanni Bajo, Unlicense):
//   - sort by y; edges H (1->3), M (1->2), L (2->3) in s13.2
//   - NZ = MX*HY - HX*MY (32-bit, .4); slopes and 1/NZ by vrcp + one Newton-Raphson step
//   - attribute plane: DX = (MA*HY - HA*MY)/NZ, DY = (HA*MX - MA*HX)/NZ, DE = DY + DX*ISH,
//     base = A1 + DE*FY with FY = floor(y1) - y1
//   - perspective: 1/w scaled by the smallest W (largest 1/w ~ 1.0 in 0.15), S/T times it
//     as 16.16 (the fraction matters where vn is small)
// Limits: S/T deltas inside a triangle must fit s16; 1/NZ saturates on sub-pixel slivers.
    .def vhml   $v4             // HX HY MX MY LX LY
    .def vmm    $v5             // MX MY (lanes 0, 1)
    .def vnr    $v5             // NRCONST once vmm is dead, up to the Newton-Raphson step
    .def vneg   $v6             // -vhml
    .def vnzi   $v7
    .def vnzf   $v8
    .def vsx    $v8             // slope numerators: vhml, 0 for horizontal edges (after NZ)
    .def vri    $v9             // reciprocals: lanes 0/2/4 = 1/HY 1/MY 1/LY, lane 7 = 1/NZ
    .def vrf    $v10
    .def vxi    $v11            // reciprocal inputs
    .def vxf    $v12
    .def vti    $v13
    .def vtf    $v14
    .def vjunk  $v15
    .def vsli   $v24            // slopes: lane 0 ISH, 2 ISM, 4 ISL (s15.16)
    .def vslf   $v25
    .def vedi   $v26            // edges: lane 0 XH, 2 XM
    .def vedf   $v27
    .def vfy    $v28            // lanes 0/1 = FY int/frac, 2/3 = X1 int/frac
    .def va1    $v29            // per-vertex attributes: r g b a s t w z
    .def va2    $v30
    .def va3    $v31

    .def p1     $a1             // sorted vertices (VCACHE addresses)
    .def p2     $a2
    .def p3     $a3
    .def lft    $s5             // major edge on the left
    .def cullm  $t7             // CULLMODE: bit 31 culls back faces, bit 0 front faces
    .def olim   $t5             // OUTLIMIT: last outptr with room for TRI_MAX bytes
    .def fl1    $t0             // clip flags of p1, p2, p3 (before the sort)
    .def fl2    $t1
    .def fl3    $t2
    .def clipor $t4             // fl1 | fl2 | fl3, reject / clip bits
    .def py1    $t0             // screen y of p1, p2, p3 (s13.2), swapped with them
    .def py2    $t1
    .def py3    $t2
    .def ylt    $t3             // sort: swap needed
    .def swp    $t4             // sort: swap temporary
    .def gmode  $t9             // GEOMMODE (op << 24 | level << 19 | tile << 16), then K64_TRI_*
    .def tend   $t8             // outptr + 32: the end of a flat (edge-only) triangle
    .def nzv    $t2             // NZ, then NZ' = NZ >> nzk
    .def nzk    $t6             // NZ normalization shift k (0 for |NZ| < 2^16)
    .def wv2    $t2             // W of p2, p3 (s15.16 as int << 16 | frac)
    .def wv3    $t3
    .def minw   $t0             // W of p1, then the smallest W
    .def blksh  $t0             // shade, texture, z coefficient blocks in OUTBUF (TRIOFS)
    .def blktx  $t1
    .def blkz   $t2

// Triangle p1, p2, p3 (VCACHE addresses of projected vertices) -> RDP command; returns to tret.
// tri itself (w0 = slots) is entered with tret set by the caller.
// Entry for the clipper: the face-culling product, then the common path.
tri_go:
    llv     vhml[0], 0x10(p2)
    llv     vtf[0], 0x10(p1)
    llv     vmm[0], 0x10(p3)
    vsub    vneg, vtf, vhml
    vsub    vhml, vhml, vtf
    vsub    vmm, vmm, vtf
    vmudh   vjunk, vhml, vmm[1]
    vmadh   vnzi, vmm, vneg[1]
    j       tri_check
    lw      $t5, TRILIM($zero)

cmd_tri:                                // falls into tri: no jump on the hot path
    ori     tret, $zero, cmd_tri_2      // tri returns to tret
.ifdef QUADDIAG
    // w1 bit 31: w0 = (p, q, r) and w1 = (p, r, s) make a planar convex quad. A triangle walks
    // every scanline it spans; split along a diagonal the pair spans quad height + the
    // diagonal's dy, so take the diagonal with the smaller |dy|: q-s gives (p, q, s), (q, r, s).
    bgez    w1, tri
    move    tri2, w1
.ifdef QUADTRAP
    sll     $t0, w1, 1                  // bit 30: affine quad, two scanline-disjoint pieces
    bltz    $t0, quad_go                // (kgfx/quad.S); the srl below fills the delay slot
.endif
cmd_tri_qd:
    srl     $t0, w0, 13
    andi    $t0, $t0, 0x7F8
    srl     $t1, w0, 5
    andi    $t1, $t1, 0x7F8
    sll     $t2, w0, 3
    andi    $t2, $t2, 0x7F8
    sll     $t3, w1, 3
    andi    $t3, $t3, 0x7F8
    lh      $t0, 0x12($t0)
    lh      $t1, 0x12($t1)
    lh      $t2, 0x12($t2)
    lh      $t3, 0x12($t3)
    subu    $t0, $t0, $t2               // yp - yr
    subu    $t1, $t1, $t3               // yq - ys
    sra     $t2, $t0, 31
    xor     $t0, $t0, $t2
    subu    $t0, $t0, $t2
    sra     $t3, $t1, 31
    xor     $t1, $t1, $t3
    subu    $t1, $t1, $t3
    slt     $t0, $t1, $t0
    beqz    $t0, tri
    andi    $t1, w1, 0xFF               // s
    andi    $t0, w0, 0xFFFF             // q, r
    sll     $t0, $t0, 8
    or      $t0, $t0, $t1
    lui     tri2, 0x0100
    or      tri2, tri2, $t0             // (q, r, s)
    srl     w0, w0, 8
    sll     w0, w0, 8
    or      w0, w0, $t1                 // (p, q, s)
.else
    move    tri2, w1
.endif
tri:
    // vertex references are DMEM addresses / 8 (VREF_BASE + slot * 5): address = ref * 8
    srl     $t1, w0, 5
    andi    p2, $t1, 0x7F8
    srl     $t0, w0, 13
    andi    p1, $t0, 0x7F8

    // Face culling, computed before the sort and the reciprocals and interleaved with the
    // scalar trivial-reject / clip test below: back <=> the submitted winding is clockwise
    // on the y-down screen, cross(p2 - p1, p3 - p1) > 0. Only the high half is tested:
    // front <=> negative; zero area counts as back (and is dropped below anyway).
    // All three vertices outside one frustum plane: invisible. Any vertex past the near or
    // far plane or the guard band: clip. Otherwise the RDP scissor handles the screen edges.
    // Both need a flag in the OR of the three, so the fast path tests only that; triangles
    // with a vertex off screen take tri_rejclip for the AND (and come back if visible).
    llv     vhml[0], 0x10(p2)           // p1, p2 first: their loads overlap the p3 decode
    llv     vtf[0], 0x10(p1)
    sll     $t2, w0, 3
    andi    p3, $t2, 0x7F8
    llv     vmm[0], 0x10(p3)
    lhu     fl1, 0x1A(p1)
    vsub    vneg, vtf, vhml             // p1 - p2
    lhu     fl2, 0x1A(p2)
    vsub    vhml, vhml, vtf             // e1 = p2 - p1 (lanes 0 x, 1 y)
    lhu     fl3, 0x1A(p3)
    lw      cullm, CULLMODE($zero)
    vsub    vmm, vmm, vtf               // e2 = p3 - p1
    lw      olim, TRILIM($zero)
    or      clipor, fl1, fl2
    or      clipor, clipor, fl3
    andi    clipor, clipor, CLIP_REJECT | CLIP_PLANES_MASK
    vmudh   vjunk, vhml, vmm[1]         // e1x*e2y + e2x*(p1y - p2y); the clamped high half
    vmadh   vnzi, vmm, vneg[1]          // has the sign of the sum
    bnez    clipor, tri_rejclip         // off screen: rejected, clipped or back to tri_vis
    sltu    olim, olim, outptr          // no room for TRI_MAX bytes in this OUTBUF half
tri_vis:
    // mfc2 counts as a store: none of the y loads may sit two cycles before it (py1 waits
    // out the vnzi latency)
    lh      py1, 0x12(p1)
    mfc2    $t6, vnzi[0]
    lh      py2, 0x12(p2)
    lh      py3, 0x12(p3)
    bnez    olim, tri_flush
    // cull: a culled triangle ends here. sra gives shift 0 (back) or 31 (front), which
    // brings CULLMODE bit 31 or bit 0 to the sign.
    sra     $t6, $t6, 31
    sllv    $t4, cullm, $t6
    bltz    $t4, tri_done
    // Sort by screen y (same comparisons as k64_rdp_tri).
    slt     ylt, py2, py1
tri_sort:
    beqz    ylt, tri_s1
    move    swp, p1                    // swp is dead at tri_s1
    move    p1, p2
    move    p2, swp
    move    swp, py1
    move    py1, py2
    move    py2, swp
tri_s1:
    slt     ylt, py3, py2
    beqz    ylt, tri_s2
    move    swp, p2                    // swp is dead at tri_s2
    move    p2, p3
    move    p3, swp
    move    swp, py2
    move    py2, py3
    move    py3, swp
tri_s2:
    slt     ylt, py2, py1
    beqz    ylt, tri_s3
    move    swp, p1                    // swp is dead at tri_s3
    move    p1, p2
    move    p2, swp
    move    swp, py1
    move    py1, py2
    move    py2, swp
tri_s3:
.ifdef SUBREJ
    // With antialias off the RDP writes a pixel only if its sample (whole x, sub-scanline 0 =
    // whole y) is covered: a triangle whose [YH, YL) holds no whole y draws nothing but still
    // costs setup + the scanlines it walks. The first whole y >= YH (s11.2) is
    // ((YH - 1) | 3) + 1; kept if ((YH - 1) | 3) < YL: conservative by one quarter (a
    // triangle whose YL is that whole y is kept), never drops one that draws.
    addiu   $t4, py1, -1
    ori     $t4, $t4, 3
    slt     $t4, $t4, py3
    beqz    $t4, tri_done
.endif
    llv     vmm[0], 0x10(p2)            // (SUBREJ: in the delay slot, harmless when dropped)
    llv     vtf[4], 0x10(p1)
    llv     vhml[0], 0x10(p3)
    vxor    vxf, vzero, vzero
    llv     vtf[0], 0x10(p1)
    vxor    vxi, vzero, vzero
    llv     vhml[8], 0x10(p3)
    llv     vtf[8], 0x10(p2)
    // From here to tri_nok the code is scheduled for SU/VU dual issue by tools/rsp_sched.mjs
    // (RSPL's dependency scan and cycle model): the instruction order is the scheduler's, the
    // comments explain the computation. Every vector computational op writes the accumulator,
    // so no other vector op may sit inside a multiply-accumulate chain (vmud* .. vmad* .. vsar).
    llv     vhml[4], 0x10(p2)           // edge vectors
    andi    $t3, $t0, 3                 // FY = floor(y1) - y1 = -frac(y1) and X1, both s15.16
    sll     $t3, $t3, 14
    subu    $t4, $zero, $t3
    mtc2    $t4, vfy[2]
    vsub    vneg, vtf, vhml             // -(edge vectors)
    vsub    vhml, vhml, vtf
    lh      $t4, 0x10(p1)
    vsub    vmm, vmm, vtf
    luv     va1[0], 0x20(p1)            // r g b a (as u8 << 7)
    sltu    $t5, $zero, $t3
    sra     $t6, $t4, 2
    // header y fields (s11.2): YL = y3, YM = y2, YH = y1, stored unmasked (the two bits
    // above each field are reserved; rdpq's RSP triangle stores them the same way)
    sh      py3, 2(outptr)
    vmov    vxf[2], vhml[3]
    vmudh   vjunk, vmm, vhml[1]         // NZ = MX*HY - HX*MY
    mtc2    $t6, vfy[4]
    subu    $t5, $zero, $t5
    vmadh   vjunk, vhml, vneg[3]
    // The attribute loads of tri_w2 (r g b a, 1/w) ride in vector-only slots from here on:
    // va1-va3 are free until then, vinvi / vinvf once NZ and the slope numerators are used.
    vsar    vnzi, vjunk, vjunk[0]
    lh      $t3, 0x10(p2)               // XL = X2
    vsar    vnzf, vjunk, vjunk[1]
    mtc2    $t5, vfy[0]
    andi    $t4, $t4, 3
    vmov    vxf[0], vhml[1]             // reciprocal inputs
    vmov    vxf[4], vhml[5]
    sra     $t6, $t3, 2
    ssv     vnzi[0], 12(outptr)         // NZ as 32 bits, through the (later) ISL slot
    // Reciprocals of HY, MY, LY (16-bit) and NZ (32-bit), kept at half scale (2^31/x): the
    // full 2^32/x does not fit 32 bits for x = 1, 2 (edges a quarter / half pixel tall).
    vrcp    vrf[0], vhml[1]
    ssv     vnzf[0], 14(outptr)
    vrcph   vri[0], vhml[1]
    vmov    vxf[7], vnzf[0]
    lw      nzv, 12(outptr)             // NZ
    vrcp    vrf[2], vhml[3]
    sh      py2, 4(outptr)
    lw      gmode, GEOMMODE($zero)      // op << 24 | level << 19 | tile << 16
    vrcph   vri[2], vhml[3]
    sll     $t4, $t4, 14
    vor     vedi, vzero, vfy[2]         // X1 in every lane: XH, XM start from it
    lqv     vnr[0], NRCONST($zero)      // vmm is dead
    vmov    vxi[7], vnzi[0]             // NZ in lane 7: -c x below covers it too
    beqz    nzv, tri_done               // degenerate
    luv     va2[0], 0x20(p2)
.ifdef SLIVREJ
    // Sliver: area / scanlines < 0.5 px (area = |NZ| / 32, lines = dy / 4, s13.2) <=>
    // |NZ| < 4 dy <=> (unsigned) (NZ + 4 dy - 1) < 8 dy - 1. With antialias off it lights a
    // scattered pixel here and there; the RDP still pays setup + every scanline it walks.
    // py3 / py2 share $t2 / $t1 with nzv / the stores: y3 is read back from the header (YL),
    // py1 ($t0) is live; $t1 and $t5 are free until the NZ normalisation below.
    lh      $t1, 2(outptr)
    subu    $t1, $t1, py1
    sll     $t5, $t1, 2
    addu    $t5, $t5, nzv
    addiu   $t5, $t5, -1
    sll     $t1, $t1, 3
    addiu   $t1, $t1, -1
    sltu    $t1, $t5, $t1
    bnez    $t1, tri_done
    vrcp    vrf[4], vhml[5]             // (in the delay slot: harmless when dropped)
.else
    vrcp    vrf[4], vhml[5]
.endif
    mtc2    $t4, vfy[6]
    slt     lft, $zero, nzv             // NZ > 0
    veq     vjunk, vzero, vhml[1q]      // horizontal edge (HY, MY, LY = 0 in lanes 0, 2, 4): slope 0
    andi    $t3, $t3, 3
    vmrg    vsx, vzero, vhml
    sh      $t6, 8(outptr)
    vrcph   vri[4], vhml[5]
    sh      py1, 6(outptr)
    vor     vedf, vzero, vfy[3]         // (vfy lane 6 from the mtc2 above)
    // NZ normalized to NZ' = NZ >> k with |NZ'| < 2^16: 2^31/NZ' then keeps 15-16 significant
    // bits whatever the size (guard-band triangles reach NZ ~ 2^24, where 2^31/NZ has 7).
    // The attribute numerators are shifted by k too (x 0x10000>>k, k stays in nzk): their
    // truncation costs ~1/|NZ'| of a step per pixel, below the s15.16 lsb.
    sra     $t1, nzv, 31
    // -c x for the Newton-Raphson step: c = 2, and 16 in lane 7, which folds the x8 of 1/NZ
    // into it (lane 7 in tri_nz_k)
    vmudn   vjunk, vxf, vnr[1q]
    xor     $t1, nzv, $t1               // ~NZ when negative: same bit length as |NZ| - 1
    vmadh   vti, vxi, vnr[1q]
    srl     $t5, $t1, 16
    vmadn   vtf, vzero, vzero[0]
    sll     $t3, $t3, 14
    sh      $t3, 10(outptr)
    bnez    $t5, tri_nz_k               // |NZ| >= 2^16 (rare: over ~2048 pixels)
    li      nzk, 0                      // k
tri_nz:                                 // NZ' in lane 7 of vxi / vxf, -2 NZ' of vti / vtf
    .def vw     $v5             // smallest W: lane 0 int, 1 frac
    .def vinvi  $v7
    .def vinvf  $v8
    .def vn     $v13            // 1/w * minW in 0.15, lanes 0..2 = vertices 1..3
    .def vt1    $v14
    .def vt2    $v26
    .def vt3    $v27
    .def vf1    $v11            // s/w, t/w fractions (lanes 4, 5; 0 elsewhere): vertex 1
    .def vf2    $v12            // vertex 2
    .def vf3    $v14            // vertex 3 (vt1 after its merge)
    .def vdxi   $v7
    .def vdxf   $v8
    .def vdyi   $v5
    .def vdyf   $v14
    .def vdei   $v26
    .def vdef   $v27
    .def vfini  $v13
    .def vfinf  $v30
    lhu     $t5, 0x0E(p3)
    lh      wv2, 0x06(p2)               // W of the three vertices (s15.16), for the attributes
    vrcph   vri[7], vxi[7]              // (k = 0 falls through, tri_nz_k jumps here)
    lsv     $v7[2], 0x16(p2)            // vinvi (vnzi is used)
    sll     $t1, lft, 7
    lsv     $v7[0], 0x16(p1)            // vinvi: 1/w of the vertices (s15.16), for the attributes
    vrcpl   vrf[7], vxf[7]
    srl     $t0, gmode, 16              // command header
    lh      wv3, 0x06(p3)
    vmudl   va2, va2, vconst[5]
    vrcph   vri[7], vzero[0]
    sll     wv2, wv2, 16
    vmudl   va1, va1, vconst[5]         // >> 7
    or      $t0, $t0, $t1
    sh      $t0, 0(outptr)
    sll     wv3, wv3, 16

    // Newton-Raphson: r1 = r0 * (2 - 2 * x * r0)
    vmudl   vjunk, vtf, vrf
    andi    $t7, gmode, 1               // flat shading (cullm is dead here; tri_nok reads it)
    vmadm   vjunk, vti, vrf
    lh      minw, 0x06(p1)
    vmadn   vtf, vtf, vri
    lhu     $t1, 0x0E(p1)
    lsv     va1[14], 0x14(p1)           // z
    vmadh   vti, vti, vri
    lhu     $t4, 0x0E(p2)
    vmudn   vjunk, vrf, vnr[0q]         // c * r0 * (2 + t) = c * 2 * r0 + r0 * (c * t)
    vmadh   vjunk, vri, vnr[0q]
    sll     minw, minw, 16
    or      wv3, wv3, $t5
    vmadl   vjunk, vrf, vtf
    vmadm   vjunk, vri, vtf
    or      wv2, wv2, $t4
    or      minw, minw, $t1
    vmadn   vrf, vrf, vti
    // the smallest W for the attributes, branch-free (W > 0, so W2 - W1 cannot overflow):
    // minw = min(W1, W2), then min(minw, W3)
    subu    $t5, wv2, minw
    vmadh   vri, vri, vti
    lsv     $v7[4], 0x16(p3)
    sra     $t4, $t5, 31
    // s, t land in lanes 4, 5: the s/w, t/w fractions must come out 0 in the other lanes
    vxor    vt1, vzero, vzero
    luv     va3[0], 0x20(p3)

    // slopes = (HX, MX, LX) / (HY, MY, LY) in s15.16 (0 for a horizontal edge); the product
    // is accumulated twice to undo the half-scale reciprocal
    vmudn   vjunk, vrf, vsx
    and     $t5, $t5, $t4
    vmadh   vjunk, vri, vsx
    addu    minw, minw, $t5
    vmadn   vjunk, vrf, vsx
    vmadh   vjunk, vri, vsx
    subu    $t5, wv3, minw
    vsar    vslf, vjunk, vjunk[1]
    lsv     $v8[2], 0x18(p2)
    sra     $t4, $t5, 31
    vsar    vsli, vjunk, vjunk[0]

    // ---- attributes ----
tri_w2:
    and     $t5, $t5, $t4
    lsv     vinvf[4], 0x18(p3)
    // XH, XM = X1 + slope * FY, X1 accumulated first
    vmudn   vjunk, vedf, vconst[1]
    addu    minw, minw, $t5
    vmadh   vjunk, vedi, vconst[1]
    vmadl   vjunk, vslf, vfy[1]
    // (minW - lsb) / 4: every 1/w * that is < 0.25, i.e. directly 0.15 below 0.5 (no clamp,
    // no shift). The RDP W then peaks near 0x3FFF, not 0x7FFF: the per-pixel W the RDP
    // extrapolates past a vertex (edge pixels, the next-line sample of the LOD) must not wrap
    // s16, or the divide gives garbage there (tiny3d keeps the same headroom)
    addiu   minw, minw, -1
    lsv     $v8[0], 0x18(p1)            // vinvf (vsx is used)
    vmadm   vjunk, vsli, vfy[1]
    lsv     va2[14], 0x14(p2)
    vmadn   vedf, vslf, vfy[0]
    srl     minw, minw, 2
    srl     $t1, minw, 16
    vmadh   vedi, vsli, vfy[0]
    mtc2    $t1, vw[0]
    vmudl   va3, va3, vconst[5]
    mtc2    minw, vw[2]
    // 1/NZ came out x8 from the Newton-Raphson step (x2 for the half scale, x4 puts DX/DY
    // below in s15.16). The slopes are stored further down (tri_emit stores them itself).
    addiu   tend, outptr, 32
    srl     gmode, gmode, 24
    ssv     vedf[0], 18(outptr)
    llv     vt1[8], 0x24(p1)            // s t -> lanes 4, 5
    ssv     vedi[0], 16(outptr)         // XH
    andi    gmode, gmode, 7             // K64_TRI_* flags
    vmudl   vjunk, vinvf, vw[1]
    vmadm   vjunk, vinvi, vw[1]
    ssv     vedi[4], 24(outptr)         // XM
    ssv     vedf[4], 26(outptr)
    vmadn   vn, vinvf, vw[0]            // the integer x integer term is 0 (W >= 1 or minW < 2)
    vxor    vt2, vzero, vzero           // (vt2 / vt3 are vedi / vedf: after the XH / XM stores)
    beqz    gmode, tri_emit
    li      $t4, 0xCF                   // VCC: lanes 4, 5 (s, t) from the merge
    vxor    vt3, vzero, vzero
    llv     vt2[8], 0x24(p2)
    ctc2    $t4, vcc
    // s/w, t/w = s * vn as 16.16 (integer s10.5 + 16 fraction bits): far from the smallest W
    // vn is small (W ratio 400: vn ~ 41) and a rounded integer product would be off by up
    // to half a unit, tens of percent of the coordinate. The RDP divides S/W by W per pixel,
    // so with both made from the same vn its own rounding cancels out.
    // vn is 0.15 up to 0x7FFF (no room to double it): accumulate s * vn twice.
    vmudm   vf1, vt1, vn[0]
    llv     vt3[8], 0x24(p3)
    vmadm   vt1, vt1, vn[0]
    lsv     va3[14], 0x14(p3)
    vsar    vf1, vf1, vf1[2]
    lbu     $t3, TRISIZE($zero)
    vmudm   vf2, vt2, vn[1]
    vmadm   vt2, vt2, vn[1]
    lbu     blktx, TRIOFS+1($zero)
    vsar    vf2, vf2, vf2[2]
    vmrg    va1, va1, vt1               // (vmrg writes the accumulator: after the vsar)
    lbu     blkz, TRIOFS+2($zero)
    lbu     blksh, TRIOFS($zero)        // block addresses: shade, texture, z
    vmudm   vf3, vt3, vn[2]
    vmadm   vt3, vt3, vn[2]
    vsar    vf3, vf3, vf3[2]
    vmov    va1[6], vn[0]               // W
    vmrg    va2, va2, vt2
    vmrg    va3, va3, vt3
    vmov    va2[6], vn[1]
    ssv     vsli[8], 12(outptr)         // ISL, ISH, ISM (from tri_nz)
    vmov    va3[6], vn[2]
    ssv     vslf[0], 22(outptr)

    // DX = MA*HY - HA*MY = A1*(MY - HY) + A2*HY - A3*MY with MY - HY = -LY, and
    // DY = HA*MX - MA*HX = A1*(HX - MX) + A3*MX - A2*HX with HX - MX = LX: no A2 - A1,
    // A3 - A1 differences (nor their latency, nor their saturation).
    vmudn   vjunk, vf1, vneg[5]         // the s/w, t/w fractions (accumulator bit 0) first:
    vmadn   vjunk, vf2, vhml[1]         // va3 is written last
    vmadn   vjunk, vf3, vneg[3]
    ssv     vslf[4], 30(outptr)
    vmadh   vjunk, va1, vneg[5]
    ssv     vsli[4], 28(outptr)
    vmadh   vjunk, va2, vhml[1]
    addu    blksh, blksh, outptr
    ssv     vsli[0], 20(outptr)
    vmadh   vjunk, va3, vneg[3]
    addu    blktx, blktx, outptr
    vsar    vdxf, vjunk, vjunk[1]
    vsar    vdxi, vjunk, vjunk[0]
    vmudh   vjunk, va1, vhml[4]
    ssv     vslf[8], 14(outptr)
    addu    blkz, blkz, outptr
    vmadh   vjunk, va3, vhml[2]
    vmadh   vjunk, va2, vneg[0]
    addu    outptr, outptr, $t3
    vmadn   vjunk, vf1, vhml[4]
    vmadn   vjunk, vf3, vhml[2]
    vmadn   vjunk, vf2, vneg[0]
    vsar    vdyi, vjunk, vjunk[0]
    vsar    vdyf, vjunk, vjunk[1]
    beqz    nzk, tri_nok
    vmudl   vjunk, vdxf, vfy[4]         // DX, DY >> k (see the NZ normalization); tri_nok
                                        // starts a new accumulator chain
    vmadm   vjunk, vdxi, vfy[4]
    vmadh   vdxi, vzero, vzero[0]
    vmadn   vdxf, vzero, vzero[0]
    vmudl   vjunk, vdyf, vfy[4]
    vmadm   vjunk, vdyi, vfy[4]
    vmadh   vdyi, vzero, vzero[0]
    vmadn   vdyf, vzero, vzero[0]
    .undef vw
    .undef vinvi
    .undef vinvf
    .undef vn
    .undef vt1
    .undef vt2
    .undef vt3
tri_nok:
    // Every block is stored unconditionally (a disabled one to scratch, see TRIOFS), the
    // stores paired with the chains. Z (lane 7) goes out as int/frac pairs: once the texture
    // block (lanes 4..7) is stored, the integer is moved into lane 6 of the fraction register
    // (VU is idle there) and one slv writes both, instead of two ssv.
    vmudl   vjunk, vdxf, vrf[7]         // / NZ'
    vmadm   vjunk, vdxi, vrf[7]
    vmadn   vdxf, vdxf, vri[7]
    vmadh   vdxi, vdxi, vri[7]
    vmudl   vjunk, vdyf, vrf[7]
    vmadm   vjunk, vdyi, vrf[7]
    vmadn   vdyf, vdyf, vri[7]
    sdv     vdxf[0], 0x18(blksh)
    vmadh   vdyi, vdyi, vri[7]
    sdv     vdxi[0], 0x08(blksh)
    vmadl   vjunk, vdxf, vslf[0]        // DE = DY + DX * ISH (accumulator still holds DY)
    sdv     vdxf[8], 0x18(blktx)
    vmadm   vjunk, vdxi, vslf[0]
    sdv     vdxi[8], 0x08(blktx)
    vmadn   vdef, vdxf, vsli[0]
    sdv     vdyf[0], 0x38(blksh)
    vmadh   vdei, vdxi, vsli[0]
    sdv     vdyi[0], 0x28(blksh)
    vmudh   vjunk, va1, vconst[1]       // base = A1 + DE * FY
    sdv     vdyf[8], 0x38(blktx)
    vmadn   vjunk, vf1, vconst[1]
    sdv     vdyi[8], 0x28(blktx)
    vmadl   vjunk, vdef, vfy[1]
    sdv     vdef[0], 0x30(blksh)
    vmadm   vjunk, vdei, vfy[1]
    sdv     vdei[0], 0x20(blksh)
    vmadn   vfinf, vdef, vfy[0]
    sdv     vdef[8], 0x30(blktx)
    vmadh   vfini, vdei, vfy[0]
    sdv     vdei[8], 0x20(blktx)
    vmov    vdxf[6], vdxi[7]            // (vmov writes the accumulator: after the chains)
    addiu   ntri, ntri, 1
    vmov    vdyf[6], vdyi[7]
    vmov    vdef[6], vdei[7]
    sdv     vfinf[0], 0x10(blksh)
    sdv     vfini[0], 0x00(blksh)
    sdv     vfinf[8], 0x10(blktx)
    sdv     vfini[8], 0x00(blktx)
    vmov    vfinf[6], vfini[7]
    beqz    $t7, tri_zst
    slv     vdxf[12], 0x04(blkz)
    // Flat shading: the shade block is rewritten as the colour of the command's first vertex
    // (slot a of w0, before the sort; the clipper keeps w0, so a clipped fan gets it too)
    // with zero gradients.
    srl     $t3, w0, 13
    andi    $t3, $t3, 0x7F8
    luv     va1[0], 0x20($t3)
    sdv     vzero[0], 0x08(blksh)
    sdv     vzero[0], 0x10(blksh)
    vmudl   va1, va1, vconst[5]         // >> 7
    sdv     vzero[0], 0x18(blksh)
    sdv     vzero[0], 0x20(blksh)
    sdv     vzero[0], 0x28(blksh)
    sdv     vzero[0], 0x30(blksh)
    sdv     vzero[0], 0x38(blksh)
    sdv     va1[0], 0x00(blksh)
tri_zst:
    slv     vdyf[12], 0x0C(blkz)
    slv     vdef[12], 0x08(blkz)
    jr      tret
    slv     vfinf[12], 0x00(blkz)
    .undef vdxi
    .undef vdxf
    .undef vdyi
    .undef vdyf
    .undef vdei
    .undef vdef
    .undef vfini
    .undef vfinf
    .undef vf1
    .undef vf2
    .undef vf3
tri_emit:                               // edge-only: the slopes tri_w2 would store
    ssv     vsli[8], 12(outptr)         // ISL
    ssv     vslf[8], 14(outptr)
    ssv     vsli[0], 20(outptr)         // ISH
    ssv     vslf[0], 22(outptr)
    ssv     vsli[4], 28(outptr)         // ISM
    ssv     vslf[4], 30(outptr)
    move    outptr, tend
    jr      tret
    addiu   ntri, ntri, 1
tri_done:
    jr      tret
    nop

// Out of line: tri_go (clip fan) and the OUTBUF flush enter the buffer test and the cull here.
tri_check:                              // olim = TRILIM
    sltu    $t0, olim, outptr
    beqz    $t0, tri_room_nz
    mfc2    $t3, vnzi[0]
tri_flush:                              // from tri_vis: the cull is redone after the flush
.ifdef LAZYTEX
    lw      $t3, LAZYW0($zero)
    beqz    $t3, tri_flush_out
    mfc2    $t3, vnzi[0]
    lw      cullm, CULLMODE($zero)      // a culled triangle leaves the block held
    sra     $t3, $t3, 31
    sllv    $t4, cullm, $t3
    bgez    $t4, rdp_held               // keeps a1..a3, s*, the vector registers; returns to
    li      $ra, tri_check              // tri_check with olim = OUTLIMIT (room after the block)
    jr      tret                        // culled
    nop
tri_flush_out:
.endif
    jal     flush_out                   // keeps a1..a3 and the vector registers
    nop
tri_room:
    // With culling off the test costs the same and passes. The sort's y loads fill the
    // mfc2 latency.
    mfc2    $t3, vnzi[0]
tri_room_nz:
    lw      cullm, CULLMODE($zero)
    lh      py1, 0x12(p1)
    lh      py2, 0x12(p2)
    sra     $t3, $t3, 31
    lh      py3, 0x12(p3)
    sllv    $t4, cullm, $t3
    bltz    $t4, tri_done
    slt     ylt, py2, py1
    j       tri_sort
.ifndef SUBREJ                          // SUBREJ needs the IMEM: the delay slot then runs
    nop                                 // tri_nz_k's srl of $t5, dead until tri_s3 sets it
.endif

tri_nz_k:                               // k = bit length of |NZ| >> 16 (<= 15); nzk = 0 on entry
    srl     $t5, $t5, 1                 // (rare and short: a loop costs no IMEM)
    bnez    $t5, tri_nz_k
    addiu   nzk, nzk, 1
    li      $t5, 0x10000
    srlv    $t5, $t5, nzk
    mtc2    $t5, vfy[8]                 // lane 4: numerator scale (only read when k != 0)
    srav    nzv, nzv, nzk
    sra     $t1, nzv, 16
    mtc2    $t1, vxi[14]                // NZ' over the NZ in lane 7 of the reciprocal inputs
    mtc2    nzv, vxf[14]
    sll     $t7, nzv, 4
    subu    $t7, $zero, $t7
    sra     $t5, $t7, 16
    mtc2    $t7, vtf[14]                // -16 NZ' (see NRCONST)
    j       tri_nz
    mtc2    $t5, vti[14]
