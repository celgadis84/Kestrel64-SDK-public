// Overlay ovlid ($t0, OVL_*: byte offset in OVL_TABLE) into its IMEM slot, unless resident.
// Synchronous. Clobbers t0-t2.
    .def ovlid   $t0             // OVL_* (byte offset in OVL_TABLE)
    .def ovlent  $t2             // its OVL_TABLE entry
ovl_load:
.ifdef AUTOSYNC
    xori    $t1, ovlid, OVL_PART        // PARTICLES draw rectangles outside ntri: the next
    bnez    $t1, ovl_as_done            // SYNC_LOAD / SYNC_PIPE are needed (SPRITES share
    nor     $t1, $zero, $zero           // entry 7 with the GBI overlay: k64_kgfx_sprites
    sw      $t1, SYNCN($zero)           // follows it with an RDP block instead)
ovl_as_done:
.endif
    lhu     $t1, OVL_RESIDENT + 2($zero) // low half: byte 0 is the point light tail flag
    beq     $t1, ovlid, dma_done
    lw      ovlent, OVL_TABLE + 0(ovlid) // length code << 24 | RDRAM address
    li      $t1, cmd_vtx
    beqz    ovlid, ovl_tab              // OVL_VTX
    sw      ovlid, OVL_RESIDENT($zero)
    li      $t1, ovl_stub
ovl_tab:
    sh      $t1, cmd_table + 4($zero)
.ifdef RAWRUN
    sh      $t1, cmd_table + 14($zero)  // RAWRUN (0x17) lives in VTX: same entry
.endif
    li      $t1, 0x1000 + OVL_SLOT
// Entry with $t1 = 0x1000 | IMEM destination and ovlent = an OVL_TABLE-style entry, without
// the residency bookkeeping: the point light overlay (linked at PL_BASE) and its partial VTX
// reload come in here.
ovl_dma:
    mfc0    $t0, SP_DMA_FULL
    bnez    $t0, ovl_dma
    sll     $t0, ovlent, 8              // (after the test: harmless while polling)
    mtc0    $t1, SP_MEM_ADDR
    srl     $t0, $t0, 8
    mtc0    $t0, SP_DRAM_ADDR
    srl     $t1, ovlent, 24
    sll     $t1, $t1, 3                 // length - 1 (the DMA rounds up to 8 bytes)
    j       dma_wait                    // clobbers t0 (dmastat)
    mtc0    $t1, SP_RD_LEN

    .undef ovlid
    .undef ovlent

    .def fl1     $t0             // clip flags of p1, p2, p3 (from tri)
    .def fl2     $t1             //
    .def fl3     $t2             //
    .def clipor  $t4             // their OR, then the planes to clip against
    .def flall   $t3             // their AND
tri_rejclip:                            // fl1-fl3, clipor (masked) from tri
    and     flall, fl1, fl2
    and     flall, flall, fl3
    andi    flall, flall, CLIP_REJECT   // planes all vertices are outside of
    bnez    flall, tri_done             // rejected
    lw      fl1, CULLMODE($zero)        // bit 10: far plane not clipped (cmd_geommode)
    andi    clipor, clipor, CLIP_PLANES_MASK
    and     fl1, fl1, clipor
    xor     clipor, clipor, fl1
    beqz    clipor, tri_vis             // only past the screen edges: the scissor's job
    li      $t0, OVL_CLIP               // (tri_vis loads py1 = $t0 first)
    .undef fl1
    .undef fl2
    .undef fl3
    .undef clipor
    .undef flall
tri_clip_ovl:                           // keeps $t4 (planes), w0, p1-p3, tret
.ifdef REJ
    j       tri_done                    // REJ: reject-only, a triangle that needs clipping
    nop                                 // is dropped (no clip overlay load)
.else
    // $t3 = the residency word before the load: 0 when the clip overlay goes in over plain
    // VTX code (no point light tail), so tri_clip arms the partial VTX reload (clip.S).
    lw      $t3, OVL_RESIDENT($zero)
    j       ovl_load
    li      $ra, tri_clip
.endif

// VTX's first pass with point lights (LIGHTMODE, see cmd_geommode): the point light overlay
// replaces VTX's tail in the slot, lights INBUF and loads that tail back, returning to $ra (the
// next pass). VTX stays OVL_RESIDENT: no command is dispatched while the overlay is in.
.ifdef QUADTRAP
// The quad overlay takes the point light entry of OVL_TABLE (no point lights with QUADTRAP):
// loaded in the slot (unless resident), entered at OVL_SLOT.
quad_go:
    li      $ra, OVL_SLOT
    j       ovl_load
    li      $t0, OVL_PLIGHT
.else
plight_go:
    lw      $t2, OVL_TABLE + OVL_PLIGHT($zero)
    move    $k1, $ra
    li      $ra, PL_BASE
    j       ovl_dma
    li      $t1, 0x1000 + PL_BASE
.endif

.ifdef XBUS
// XBUS (docs/XBUS.md): the RDP reads the commands straight from OUTBUF in DMEM (DPC_STATUS
// XBUS), no output DMA, no RDRAM ring. OUTBUF is a circular buffer [XB_RB, XB_RE) the RSP
// fills and the RDP drains: each flush moves DPC_END up to outptr (an END write with
// START_VALID clear extends the transfer in progress); after a wrap the next flush writes
// DPC_START = XB_RB and DPC_END (a transfer queued behind the one in progress) and the one
// after it waits for that pair to be latched before extending it. Before writing over ring
// bytes the RSP waits for DPC_CURRENT to be past them.
// RING_PUB = the last DPC_END written | state: 0 XBUS off (START); 1 streaming (END extends);
// 2 wrapped (last END = XB_RB): the next publish writes START + END; 3 START + END written,
// END again once the pair is latched (START_VALID / END_VALID clear).
// The first publish of a task switches the RDP to DMEM, after the RDRAM stream in flight (the
// CPU's) is fully fetched; END (xb_go with $t1 = -1) drains the DMEM stream and switches it
// back, so the CPU can go on with the RDRAM ring.
// flush_out: publishes everything, then OUTLIMIT = outptr + XB_STEP with at least XB_ROOM
// free bytes after outptr (XB_STEP + TRI_MAX: the writers' bound), waiting for the RDP or
// wrapping as needed. xb_go with $t1 = 1: publishes everything and returns. Clobbers t0-t6.
flush_out:
    move    $t1, $zero
xb_go:
    lw      $t4, RING_PUB($zero)
xb_dmaw:                                // the raw RDP blocks (cmd_rdp) DMAed into the ring
    mfc0    $t5, SP_DMA_BUSY
    bnez    $t5, xb_dmaw
    andi    $t3, $t4, 7                 // state
    xor     $t2, $t4, $t3               // last END
    beq     $t2, outptr, xb_pubdone     // nothing new
    andi    $t6, $t3, 1
    beqz    $t6, xb_new                 // 0, 2: START + END
    andi    $t6, $t3, 2
    beqz    $t6, xb_sync                // 1: END extends
    mfc0    $t5, DPC_STATUS             // 3: END once the pair is latched
    andi    $t5, $t5, 0x600
    beqz    $t5, xb_sync
    li      $t3, 1
    b       xb_go                       // (writing on without publishing while the pair waits
    nop                                 // measured no better on kestrel64, docs/XBUS.md)
xb_new:
    beqz    $t6, xb_idle                // 0: first publish (t6 = 0)
    li      $t3, 3
xb_sync:                                // a SYNC_FULL still running must finish before any
    lw      $t4, RING_SYNCF($zero)      // DPC_START / DPC_END (RDP hardware bug: it hangs)
xb_syncw:
    mfc0    $t5, DPC_STATUS
    and     $t5, $t5, $t4
    bnez    $t5, xb_syncw
    andi    $t6, $t3, 2
    beqz    $t6, xb_endw
    sw      $zero, RING_SYNCF($zero)
    mtc0    $t2, DPC_START              // the last END: XB_RB (START, wrap)
xb_endw:
    mtc0    outptr, DPC_END
    or      $t4, outptr, $t3
    sw      $t4, RING_PUB($zero)
xb_pubdone:
    beqz    $t1, xb_room
    addiu   $t6, $t1, -1
    beqz    $t6, dma_done               // $t1 = 1: published
    move    $t6, $t1
    beqz    $t3, dma_wait               // END (t6 = -1): drain if this task read DMEM
xb_idle:                                // first publish (t6 = 0) / END (t6 = -1): the RDP
    mfc0    $t5, DPC_STATUS             // stream fetched (DMA_BUSY, END_VALID, START_VALID
    andi    $t5, $t5, 0x700             // clear and CURRENT == END), then DPC_STATUS: set XBUS
    bnez    $t5, xb_idle                // (2) / clear it (1)
    mfc0    $t5, DPC_CURRENT
    mfc0    $t4, DPC_END
    bne     $t5, $t4, xb_idle
    addiu   $t5, $t6, 2
    mtc0    $t5, DPC_STATUS
    beqz    $t6, xb_sync
    sw      $zero, RING_STARTED($zero)  // the next CPU producer's first flush issues DPC_START
    j       dma_wait
// Room after outptr: up to DPC_CURRENT - 8 while the RDP is still in the previous lap (CURRENT
// ahead of outptr; also an RDRAM CURRENT before the first DMEM transfer starts), else up to
// XB_RE.
xb_room:
    mfc0    $t5, DPC_CURRENT            // (also the delay slot above: harmless)
    sltu    $t3, outptr, $t5
    bnez    $t3, xb_rend
    addiu   $t2, $t5, -8
    li      $t2, XB_RE
xb_rend:
    subu    $t6, $t2, outptr
    sltiu   $t6, $t6, XB_ROOM
    beqz    $t6, xb_lim
    addiu   $t0, outptr, XB_STEP        // new OUTLIMIT
    bnez    $t3, xb_room                // the RDP is in the previous lap: wait for it
// Wrap (everything is published, state 1 or 3): once the RDP is past XB_RB + XB_ROOM + 8 the
// RSP goes on at XB_RB; the next publish writes START = XB_RB.
xb_wrap:
    mfc0    $t5, DPC_CURRENT            // (also the delay slot above: harmless)
    sltiu   $t5, $t5, XB_RB + XB_ROOM + 8
    bnez    $t5, xb_wrap
    li      outptr, XB_RB
    li      $t4, XB_RB | 2
    b       xb_room
    sw      $t4, RING_PUB($zero)
xb_lim:
.else
// Sends the filled OUTBUF half to the RDP ring without waiting for the DMA: the transfer
// overlaps the setup of the next triangles in the other half, and DPC_END for it is written
// by the next flush_out (or flush_publish at END), once the DMA is known to be complete.
// Moves to the next ring block when the data does not fit, as k64_rdp_overflow does.
// flush_publish is inlined (fbytes = 0 tells the two entries apart): it runs every 3-4
// triangles, and a call plus the second DMA-full wait cost ~8 cycles each time.
// Clobbers t0-t6.
    .def fhalf   $t0             // DMEM start of the OUTBUF half being sent
    .def fbytes  $t1             // its bytes (0: flush_publish)
    .def rcur    $t2             // RING_CUR: where they go in RDRAM
    .def rend    $t3             // RING_END of the current block
    .def rpub    $t6             // RING_PUB: the ring up to here is the RDP's
flush_out:
    lw      fhalf, OUTLIMIT($zero)
    addiu   fhalf, fhalf, TRI_MAX - OUTBUF_HALF // start of the half
    subu    fbytes, outptr, fhalf
    beqz    fbytes, dma_done            // nothing to send
// Waits for the DMAs in flight, then hands the ring up to RING_CUR to the RDP (DPC_START on a
// fresh block, DPC_END).
flush_wait:
    mfc0    $t5, SP_DMA_BUSY            // (also the delay slot above: harmless)
    bnez    $t5, flush_wait
    lw      rpub, RING_PUB($zero)
    lw      rcur, RING_CUR($zero)
    beq     rcur, rpub, flush_pub_done
    lw      $t4, RING_SYNCF($zero)
// A SYNC_FULL still running must finish before any DPC_START / DPC_END (RDP hardware bug:
// it hangs); a new block also needs the previous START latched (0x400). With a half to send
// the publish is deferred instead (RING_PUB stays behind): the RDP is still busy with what it
// has, so the RSP goes on filling the ring; END (flush_publish), SYNC_FULL and a block switch
// wait for it.
    lw      $t5, RING_STARTED($zero)
    sltiu   $t5, $t5, 1
    sll     $t5, $t5, 10
    b       flush_pub_start
    or      $t4, $t4, $t5
flush_pub_busy:
    bnez    fbytes, flush_pub_done      // defer
flush_pub_start:
    mfc0    $t5, DPC_STATUS             // (also the delay slot above: harmless)
    and     $t5, $t5, $t4
    bnez    $t5, flush_pub_busy
    lw      $t5, RING_STARTED($zero)
    bnez    $t5, flush_pub_end
    sw      $zero, RING_SYNCF($zero)
    li      $t5, 1
    mtc0    rpub, DPC_START
    sw      $t5, RING_STARTED($zero)
flush_pub_end:
    sw      rcur, RING_PUB($zero)
    mtc0    rcur, DPC_END
flush_pub_done:
    beqz    fbytes, dma_done            // flush_publish ends here
    lw      rend, RING_END($zero)
    addu    $t4, rcur, fbytes
    sltu    $t4, rend, $t4
    beqz    $t4, flush_dma
    mtc0    fhalf, SP_MEM_ADDR          // (flush_dma's; no DMA in flight: harmless here)
flush_next_block:                       // a deferred tail goes out first (retried until the
    lw      $t5, RING_PUB($zero)        // RDP is free), and the RDP must have latched the
    bne     $t5, rcur, flush_wait       // current block's START
    mfc0    $t5, DPC_STATUS
    andi    $t5, $t5, 0x400
    bnez    $t5, flush_next_block
    lw      $t5, RING_IDX($zero)
    addiu   $t5, $t5, 1
    andi    $t5, $t5, 3
    sw      $t5, RING_IDX($zero)
    sll     $t5, $t5, 2
    lw      rcur, RING($t5)
    sw      $zero, RING_STARTED($zero)
    sw      rcur, RING_PUB($zero)
    li      rend, RING_BLOCK_BYTES
    addu    rend, rcur, rend
    sw      rend, RING_END($zero)
flush_dma:                              // the DMA queue is empty (flush_wait): no full wait
    mtc0    rcur, SP_DRAM_ADDR          // SP_MEM_ADDR: set in the branch's delay slot
    addiu   $t5, fbytes, -1
    mtc0    $t5, SP_WR_LEN
    addu    rcur, rcur, fbytes
    sw      rcur, RING_CUR($zero)
    xori    outptr, fhalf, OUTBUF ^ (OUTBUF + OUTBUF_HALF) // other half
    addiu   $t0, outptr, OUTBUF_HALF - TRI_MAX  // new OUTLIMIT
.endif
.ifdef LAZYTEX
    lw      $t5, LAZYW0($zero)
    sw      $t0, OUTLIMIT($zero)
    sltiu   $t5, $t5, 1                 // 1: no block held
    subu    $t5, $zero, $t5
    and     $t0, $t0, $t5               // TRILIMIT: 0 while one is held
    jr      $ra
    sw      $t0, TRILIMIT($zero)
.else
    jr      $ra
    sw      $t0, OUTLIMIT($zero)
.endif

.ifndef XBUS
// Waits for the DMAs in flight, then hands the ring up to RING_CUR to the RDP: flush_out
// without a half to send. Clobbers t1, t2, t4, t5, t6.
flush_publish:
    j       flush_wait
    move    fbytes, $zero
    .undef fhalf
    .undef fbytes
    .undef rcur
    .undef rend
    .undef rpub
.endif

// Matrix columns from DMEM into vmi*/vmf*, duplicated in both halves.
load_matrix:
    ldv     vmi0[0], MTX + 0x00($zero)
    ldv     vmi0[8], MTX + 0x00($zero)
    ldv     vmi1[0], MTX + 0x08($zero)
    ldv     vmi1[8], MTX + 0x08($zero)
    ldv     vmi2[0], MTX + 0x10($zero)
    ldv     vmi2[8], MTX + 0x10($zero)
    ldv     vmi3[0], MTX + 0x18($zero)
    ldv     vmi3[8], MTX + 0x18($zero)
    ldv     vmf0[0], MTX + 0x20($zero)
    ldv     vmf0[8], MTX + 0x20($zero)
    ldv     vmf1[0], MTX + 0x28($zero)
    ldv     vmf1[8], MTX + 0x28($zero)
    ldv     vmf2[0], MTX + 0x30($zero)
    ldv     vmf2[8], MTX + 0x30($zero)
    ldv     vmf3[0], MTX + 0x38($zero)
    jr      $ra
    ldv     vmf3[8], MTX + 0x38($zero)

load_viewport:
    lqv     vscale[0], VIEWPORT + 0x00($zero)
    jr      $ra
    lqv     vtrans[0], VIEWPORT + 0x10($zero)

// Synchronous DMA RDRAM -> DMEM: dmem, dram, dlen = length - 1.
dma_read:
    mfc0    dmastat, SP_DMA_FULL
    bnez    dmastat, dma_read
    nop
    mtc0    dmem, SP_MEM_ADDR
    mtc0    dram, SP_DRAM_ADDR
    mtc0    dlen, SP_RD_LEN
dma_wait:
    mfc0    dmastat, SP_DMA_BUSY
    bnez    dmastat, dma_wait
    nop
dma_done:                               // also flush_out / ovl_load early returns
    jr      $ra
    nop
