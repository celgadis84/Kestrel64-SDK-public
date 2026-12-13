// ---- registers -------------------------------------------------------------------------------
    .def vzero  $v0
    .def vconst $v1
    .def vscale $v2
    .def vtrans $v3
    .def vin    $v4             // model xyz (A | B)
    .def vattr  $v5             // s, t, rgba (A | B), copied through
    .def vci    $v6             // clip, integer
    .def vcf    $v7             // clip, fraction
    .def vrci   $v8             // 1/w integer (elements 3 and 7)
    .def vrcf   $v9             // 1/w fraction
    .def vni    $v10            // NDC integer
    .def vnf    $v11            // NDC fraction
    .def vscr   $v12            // screen x, y, z, 1/w int
    .def vtmp   $v13
    .def vwnf   $v14            // -w (vtx_iter's Newton-Raphson step)
    .def vwni   $v15
    .def v4wi   $v24            // 4W (guard band compare)
    .def v4wf   $v25
    .def vzc    $v26            // screen z clamped to >= 0
    .def vfog   $v27            // FOGDATA twice: start, Ki, Kf, mask
    .def vfd    $v28            // fog factor (lanes 3, 7)
.ifdef NOFOG
    .def vfb    $v30            // NOFOG: no fog, the stored word is vfa itself
.else
    .def vfb    $v29            // b << 8 | alpha after fog (lanes 3, 7), stored a pair later
.endif
    .def vfa    $v30            // b, a & mask
    .def vfmul  $v31            // FOGMUL (element 0)
    .def vmi0   $v16            // matrix columns, integer
    .def vmi1   $v17
    .def vmi2   $v18
    .def vmi3   $v19
    .def vmf0   $v20            // matrix columns, fraction
    .def vmf1   $v21
    .def vmf2   $v22
    .def vmf3   $v23

    .def cmdptr $s0             // RDRAM address of the next command chunk
    .def cmdcur $s1             // DMEM read pointer in CMDBUF
    .def cmdend $s2             // DMEM end of the valid chunk
    .def w0     $a0             // current command, high word
    .def w1     $a1             // current command, low word
    .def dmem   $a2             // dma_read: DMEM address
    .def dram   $a3             // dma_read: RDRAM address
    .def dlen   $t9             // dma_read: length - 1
    .def outptr $s3             // OUTBUF write pointer (RDP commands not yet sent)
    .def ntri   $v0             // triangles emitted (stored to TRICOUNT at END)
    .def mtxdirty $at           // != 0: MTX was reloaded, VTX must load the matrix registers
    .def dmastat $t0            // SP_DMA_FULL / SP_DMA_BUSY polls
    .def opofs  $t0             // dispatch: opcode * 2 - 0x20, then the handler address
    .def handler $t2
    // Unless a routine's header says otherwise, $t0-$t8 are scratch and $v13 is the only
    // vector scratch outside VTX.
