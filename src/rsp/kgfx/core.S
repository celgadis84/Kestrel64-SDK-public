// ---- code ------------------------------------------------------------------------------------
    .text
    .global START
START:
    vxor    vzero, vzero, vzero
    jal     load_viewport
    lqv     vconst[0], vconst_data($zero)
    jal     load_matrix
    li      mtxdirty, 0                 // matrix registers match MTX
    lw      cmdptr, CMDPTR($zero)       // STATUS, VTXCOUNT, PARTCOUNT, COLBASE, RETSP: zeroed by the CPU
.ifdef VTX12                            // before each task (kgfx.c run): no IMEM for five stores here
    sw      $zero, SEGTAB($zero)        // segment 0: physical addresses as they are (no COLBASE)
.endif
    li      ntri, 0
    li      outptr, OUTBUF
// Without XBUS the CPU writes OUTLIMIT (= OUTLIMIT_INIT), RING_PUB (= RING_CUR) and, with LAZYTEX,
// TRILIMIT (= OUTLIMIT_INIT) and LAZYW0 (0) before each task (kgfx.c run): no IMEM for them here.
.ifdef XBUS
    li      $t0, XB_RB + XB_STEP        // the first publish after XB_STEP bytes (runtime.S)
    sw      $t0, OUTLIMIT($zero)
.ifdef LAZYTEX
    sw      $t0, TRILIMIT($zero)
    sw      $zero, LAZYW0($zero)
.endif
    sw      outptr, RING_PUB($zero)     // XBUS off (state 0), nothing published (runtime.S)
.endif
.ifdef CMD2
    .assert CMDBUF == 0x800, "CMD2: CMD_FLIP assumes CMDBUF at 0x800"
    li      cmdcur, CMDBUF + CMD_HALF   // empty, depth 0: the first half
    li      cmdend, CMDBUF + CMD_HALF
.else
    li      cmdcur, CMDBUF
    li      cmdend, CMDBUF
.endif

// Command dispatch. Handlers are entered with w0 / w1 loaded and cmdcur past the command,
// and return with j cmd_next.
    .def opok   $t1             // the opcode is in the table
cmd_next:
    lw      w0, 0(cmdcur)               // both reloaded at cmd_have after a refill
    bne     cmdcur, cmdend, cmd_have_w1
    lw      w1, 4(cmdcur)               // (3-cycle load latency: w0 is ready for the srl)
.ifdef CMD2
// CMD2: cmdend is always the end of the buffer of the current call depth (CALL / RET flip it)
    addiu   dmem, cmdend, -CMD_HALF
    move    dram, cmdptr
    jal     dma_read
    li      dlen, CMD_HALF - 1
    addiu   cmdptr, cmdptr, CMD_HALF
    addiu   cmdcur, cmdend, -CMD_HALF
.else
    li      dmem, CMDBUF
    move    dram, cmdptr
    jal     dma_read
    li      dlen, CMDBUF_SIZE - 1
    addiu   cmdptr, cmdptr, CMDBUF_SIZE
    li      cmdcur, CMDBUF
    li      cmdend, CMDBUF + CMDBUF_SIZE
.endif
cmd_have:
    lw      w0, 0(cmdcur)
    lw      w1, 4(cmdcur)
cmd_have_w1:
    srl     opofs, w0, 23
    andi    opofs, opofs, 0x1FE         // opcode * 2
    lhu     handler, cmd_table - 0x20(opofs) // read before the range check (any DMEM address is fine)
    addiu   opofs, opofs, -0x20
    sltiu   opok, opofs, 32
    beqz    opok, cmd_bad
    addiu   cmdcur, cmdcur, 8
    jr      handler
    nop
    .undef opok

// Opcodes 0xC0..0xFF are RDP commands of 8 bytes, passed to the ring as they are (after the
// pending triangles of the half). Not SYNC_FULL (KGFX_RDP's syncf flag), not the 16-byte
// rectangles (a KGFX_RDP block): 0xC0 (RDP NOP) also serves as a no-op command.
// AUTOSYNC (variant K64_KGFX_AUTOSYNC, CULL's IMEM): a SYNC_LOAD / SYNC_PIPE with no
// primitive since the last one of its kind is dropped (it would only stall the RDP again).
// Primitives: ntri (triangles); FILL_RECTANGLE here, KGFX_RDP blocks, PARTICLES (ovl_load)
// and SPRITES (an RDP block after it, k64_kgfx_sprites) reset SYNCN instead. SYNC_TILE always goes out.
cmd_bad:
.ifdef AUTOSYNC
    .include "kgfx/autosync.S"
.else
    addiu   $t1, opofs, -0x160          // 0xC0 * 2 - 0x20
    sltiu   $t1, $t1, 0x80
    beqz    $t1, cmd_bad_stop
    lw      $t4, OUTLIMIT($zero)
.endif
    sltu    $t4, $t4, outptr
    bnez    $t4, flush_out              // past the limit: the half goes out first
    li      $ra, cmd_raw
cmd_raw:
    sw      w0, 0(outptr)
    sw      w1, 4(outptr)
    j       cmd_next
    addiu   outptr, outptr, 8
.ifdef RAWRUN
// RAWRUN's copy (resident; the facing test is in vtx.S): the n >= 1 raw slots at cmdcur (w0 bits 7..0) go to
// the output after the pending triangles (one raw command's room rule: n <= 16), the fetch moves past them
// (CMDBUF refilled when the run crosses its end), then the next command is tried as a TRI first.
rr_copy:
    lw      $t4, OUTLIMIT($zero)
    sltu    $t4, $t4, outptr
    bnez    $t4, flush_out              // past the limit: the half goes out first
    li      $ra, rr_go
rr_go:
    andi    $t3, w0, 0xFF
rr_loop:
    beq     cmdcur, cmdend, rr_fill
    ldv     vtmp[0], 0(cmdcur)
rr_have:
    addiu   $t3, $t3, -1
    addiu   cmdcur, cmdcur, 8
    sdv     vtmp[0], 0(outptr)
    bnez    $t3, rr_loop
    addiu   outptr, outptr, 8
    j       cmd_tri_next
.ifndef SUBREJ                          // SUBREJ needs the IMEM: the delay slot then runs rr_fill's first
    nop                                 // write of dmem ($a2 = p2), dead: every command reloads it
.endif
rr_fill:
.ifdef CMD2
    addiu   dmem, cmdend, -CMD_HALF
    move    dram, cmdptr
    jal     dma_read
    li      dlen, CMD_HALF - 1
    addiu   cmdptr, cmdptr, CMD_HALF
    addiu   cmdcur, cmdend, -CMD_HALF
.else
    li      dmem, CMDBUF
    move    dram, cmdptr
    jal     dma_read
    li      dlen, CMDBUF_SIZE - 1
    addiu   cmdptr, cmdptr, CMDBUF_SIZE
    li      cmdcur, CMDBUF
    li      cmdend, CMDBUF + CMDBUF_SIZE
.endif
    j       rr_have
    ldv     vtmp[0], 0(cmdcur)
.endif
cmd_bad_stop:
    sw      opofs, STATUS($zero)        // opcode * 2 - 0x20: never 0 for a bad opcode
cmd_end:
.ifdef XBUS
    sw      ntri, TRICOUNT($zero)
    jal     xb_go                       // publish, drain the DMEM stream (also waits for a
    li      $t1, -1                     // trailing MTX / LIGHT / TEXGEN DMA)
.else
    jal     flush_out
    sw      ntri, TRICOUNT($zero)
    jal     flush_publish               // also waits for a trailing MTX / LIGHT / TEXGEN DMA
    nop
.endif
    break
    nop

// CULL: w1 = mask of vertex cache slots, w0 bits 23..0 = commands to skip. When every slot in
// the mask is outside one and the same frustum plane, the next commands are skipped (what
// they draw lies inside the hull of those vertices). Stops at the first slot that leaves no
// common plane.
// The flags come from CLIPFLAGS, 8 slots per vector: slots outside the mask are replaced by
// all ones (vmrg under VCC = mask byte), then the 32 lanes are ANDed together.
    .def cflags $t5             // CLIPFLAGS, then the common planes (CLIP_REJECT bits), then
                                // the bytes past the chunk
    .def mask1  $t0             // w1 bytes 1..3: slot masks of the vectors 1..3, byte 0
    .def mask2  $t1
    .def mask3  $t2
    .def mask0  $t3
    .def skipto $t4             // bytes to skip, then the skip target (DMEM)
    .def nextok $t1             // the next command is buffered and its opcode valid
    .def havecmd $t3            // a command is buffered, then the target is past the chunk
    .def vcf0   $v4             // CLIPFLAGS of slots 0-7, 8-15, 16-23, 24-31; the AND tree
    .def vcf1   $v5
    .def vcf2   $v12
    .def vcf3   $v13
.ifdef CULL
    .include "kgfx/cull.S"
.endif
refetch:                               // cmd_next with the buffer dropped (CALL, RET)
    j       cmd_next
    move    cmdcur, cmdend
    .undef cflags
    .undef mask0
    .undef mask1
    .undef mask2
    .undef mask3
    .undef skipto
    .undef nextok
    .undef havecmd
    .undef vcf0
    .undef vcf1
    .undef vcf2
    .undef vcf3

// CALL: w1 = RDRAM address (8-byte aligned) of a command list ending with RET; three levels
// (RETSTK, RETSP the byte depth, 0 at START). w0 bits 23..0 = colour base for COL. The next
// command's RDRAM address is the fetch pointer minus what is still buffered. w0 bit 23 set:
// JUMP, no return address pushed (a GBI branch); no COL may follow it in the target list.
cmd_call:
    .def ret    $t3             // bytes still buffered, then the RDRAM return address
    sll     $t2, w0, 8
    bltz    $t2, call_col
    lw      $t1, RETSP($zero)
    sltiu   $t2, $t1, 12                // a fourth level would overwrite RETSP: ignored, STATUS set
    beqz    $t2, stk_bad
    subu    ret, cmdend, cmdcur
.ifdef CMD2
// The entry keeps the bytes still buffered in bits 31..24 (b <= 120; DMA ignores those bits): RET
// resumes them from the caller's buffer, which the callee (the other depth parity) leaves alone.
// The callee's buffer is the one the caller's caller resumes into: its b goes to 0 (refetch).
    subu    $t2, cmdptr, ret
    sw      $t2, RETSTK($t1)
    sb      ret, RETSTK($t1)            // big endian: bits 31..24
    beqz    $t1, call_d0
    addiu   $t1, $t1, 4
    sb      $zero, RETSTK - 8($t1)
call_d0:
    sw      $t1, RETSP($zero)
    xori    cmdend, cmdend, CMD_FLIP    // the callee fills the other buffer
.else
    subu    ret, cmdptr, ret
    sw      ret, RETSTK($t1)
    addiu   $t1, $t1, 4
    sw      $t1, RETSP($zero)
.endif
    .undef ret
call_col:
.ifndef VTX12
    sw      w0, COLBASE($zero)          // (DMA addresses ignore bits 31..24)
.endif
call_go:
.ifdef VTX12
    jal     seg_w1
    nop
.endif
    j       refetch                     // refetch from the new pointer
    move    cmdptr, w1
.ifdef VTX12
    .include "kgfx/vtx12_cmds.S"
.endif

// A CALL past three levels, a RET with none and a VTX that does not fit the cache are ignored (nothing
// is written) and the command word is left in STATUS (opcode in bits 31..24, k64_kgfx_wait returns
// 0x100 | opcode, as for a bad opcode); the list goes on.
stk_bad:
    j       cmd_next
    sw      w0, STATUS($zero)
cmd_ret:
    lw      $t1, RETSP($zero)
    beqz    $t1, stk_bad
    addiu   $t1, $t1, -4
    lw      cmdptr, RETSTK($t1)
.ifdef CMD2
    sw      $t1, RETSP($zero)
    xori    cmdend, cmdend, CMD_FLIP    // back to the caller's buffer
    srl     $t2, cmdptr, 24             // b: bytes of it still buffered, 0: refetch
    sll     cmdptr, cmdptr, 8
    srl     cmdptr, cmdptr, 8
    addu    cmdptr, cmdptr, $t2         // the caller's fetch pointer
    j       cmd_next
    subu    cmdcur, cmdend, $t2
.else
    j       refetch
    sw      $t1, RETSP($zero)
.endif

// VIEWPORT: w1 = RDRAM address of 32 bytes (scale[8], trans[8]). Resident: tiny3d-style lists
// send one per list. w0 bits 23..16 = 5: a sprite batch (SPRITES overlay); other non-zero:
// a matrix stack operation (cold overlay, MSTACK).
cmd_viewport:
    srl     $t1, w0, 16
    andi    $t1, $t1, 0xFF
.ifdef GBIRES
    srl     $t3, w0, 12                 // GBI sub-op 7 (light colour, 16 bytes): resident
    andi    $t3, $t3, 0xFFF
    xori    $t3, $t3, 0x057
    beqz    $t3, light_part
    li      $t2, 16                     // llen (recomputed below when not taken)
.ifdef GBIGEOM
    xori    $t3, $t3, 0x057 ^ 0x054     // GBI sub-op 4 (GEOM): resident, see vp_geom
    beqz    $t3, vp_geom
    nop
.endif
.endif
.ifdef RAWRES
    srl     $t3, w0, 12                 // GBI sub-op 9 (raw RDP in the next slots): resident
    andi    $t3, $t3, 0xFFF
    xori    $t3, $t3, 0x059
    beqz    $t3, raw_rdp
    nop
.endif
    xori    $t2, $t1, 5                 // sub-op 5: SPRITES overlay, else COLD
    sltiu   $t2, $t2, 1
    sll     $t2, $t2, 13                // (OVL_SPRITE - OVL_COLD) << 10
    bnez    $t1, ovl_stub
    addiu   handler, $t2, ovl_stub + (OVL_COLD << 10)
    li      dmem, VIEWPORT
    move    dram, w1
    jal     dma_read
    li      dlen, 31
    j       load_viewport
    li      $ra, cmd_next
.ifdef GBIGEOM
    .include "kgfx/gbigeom.S"
.endif
.ifdef RAWRES
    .include "kgfx/rawrdp.S"
.endif

// MTX: w1 = RDRAM address of a 64-byte s15.16 matrix; w0 bit 0 (K64_KGFX_MTX_LIGHTS): a light
// block follows it (k64_kgfx_mtxlights_t), loaded as LIGHT would.
// MTX, LIGHT and TEXGEN only start their DMA: the data is first read by the next VTX, whose
// own DMA wait covers them (the DMA queue completes in order). $at != 0 tells VTX to load the
// new matrix into registers.
// The DMA start is inlined (here and in LIGHT / TEXGEN / COL): back to cmd_next from the
// last mtc0.
    .def ldst   $t1             // inline DMA start: DMEM destination, length - 1
    .def llen   $t2
cmd_mtx:
.ifdef VTX12
// VTX12: w0 bits 23..16 != 0 = a matrix stack op (K64_KGFX_MS_*) with w1 segmented: the
// opcode stays MTX, so code that walks its lists for MTX finds the stack loads (cold_main
// takes any opcode but GEOMMODE / FOG / RDP as a stack op).
    srl     $t1, w0, 16
    andi    $t1, $t1, 0xFF
    bnez    $t1, mtx_ms
.endif
mtx_wait:
    mfc0    dmastat, SP_DMA_FULL
    li      ldst, MTX
    bnez    dmastat, mtx_wait
    li      llen, 63
    mtc0    ldst, SP_MEM_ADDR
    mtc0    w1, SP_DRAM_ADDR
    mtc0    llen, SP_RD_LEN
    andi    $t3, w0, 1                  // K64_KGFX_MTX_LIGHTS
    li      mtxdirty, 1
    beqz    $t3, cmd_next
    addiu   w1, w1, 64                  // the light block (LIGHT below)

// LIGHT: w1 = RDRAM address of a k64_kgfx_lights_t (LIGHTS_SIZE bytes, docs/KGFX.md).
cmd_light:
.ifdef GBIRES
// GBIRES: w0 bits 11..8 = n: only n * 16 bytes at LIGHTS + (w0 bits 7..4) * 16 (0: the whole
// block). LCOL (cmd_viewport) enters at light_part with llen = 16.
    andi    llen, w0, 0xF00
    beqz    llen, light_full
    srl     llen, llen, 4
light_part:
    andi    ldst, w0, 0xF0
    addiu   llen, llen, -1
    j       dma_start
    addiu   ldst, ldst, LIGHTS
light_full:
.endif
    li      ldst, LIGHTS
    li      llen, LIGHTS_SIZE - 1
// Starts the DMA w1 -> ldst of llen + 1 bytes without waiting (LIGHT, TEXGEN, COL); the next
// VTX waits for it (in-order queue).
dma_start:
    mfc0    dmastat, SP_DMA_FULL
    bnez    dmastat, dma_start
    nop
    mtc0    ldst, SP_MEM_ADDR
    mtc0    w1, SP_DRAM_ADDR
    j       cmd_next
    mtc0    llen, SP_RD_LEN

.ifndef RAWRUN                          // RAWRUN: opcode 0x17 is the raw run (vtx.S)
// TEXGEN: w1 = RDRAM address of a k64_kgfx_texgen_t (TEXGEN_SIZE bytes, docs/KGFX.md).
cmd_texgen:
    li      ldst, TEXGEN
    j       dma_start
    li      llen, TEXGEN_SIZE - 1
.endif

// COL (a VTX with count 0): loads COLTAB_SIZE bytes from colour base + w1, rounded down to 8
// bytes (DMA), into COLTAB for VTX_COLIDX. Only started: the next VTX waits for it.
.ifndef NOCOLIDX                        // NOCOLIDX: no COL
.ifndef VTX12                           // VTX12: COL12 instead
cmd_col:
    lw      $t3, COLBASE($zero)
    li      ldst, COLTAB
    addu    w1, w1, $t3
    j       dma_start
    li      llen, COLTAB_SIZE - 1
.endif
.endif
    .undef ldst
    .undef llen

// VTX input passes (resident: VTX jumps here after its DMA), $t2 = INBUF, $t3 = count:
// - VTX_COLIDX (w0 bit 0): each input vertex's rgba becomes the COLTAB word at byte offset a.
// - interleaved (w0 bit 1): 32-byte pairs (x y z norm of A, of B; rgba A, B; s t A, B) are
//   rewritten in place as two 16-byte vertices. An odd count still converts a whole last pair
//   (its B half is never used; cmd_vtx DMAs whole pairs).
.ifdef VTX12
    .include "kgfx/vtx12_in.S"
.else
.ifndef XBUS                            // (XBUS: in the VTX overlay, vtx.S)
.ifndef NOCOLIDX                        // NOCOLIDX: none (VTX ignores the flag bits)
    .include "kgfx/colidx.S"
.endif
.endif
.endif

// RDP: w1 = RDRAM address (8-byte aligned) of raw RDP commands, w0 bits 7..0 = bytes - 1
// (up to 256, a multiple of 8), bit 8 = they hold a SYNC_FULL. The commands are DMAed in
// after the pending triangles of the OUTBUF half, which keeps their order in the ring; the
// transfer is not waited for (flush_out waits for every DMA before it sends the half). When
// they do not fit the half goes out first. A SYNC_FULL (a few per frame) runs in the cold
// overlay (rdp_syncf).
// LAZYTEX: bit 9 = a self-contained texture load for the triangles that follow: it is held
// (LAZYW0 / LAZYW1) and goes out only before the next triangle that survives culling; a newer
// held block replaces it. Any other block sends a held one first, unless bit 10 says it leaves
// what a held block sets alone (a TLUT load: other tile, other TMEM). Raw 8-byte RDP commands,
// rectangles and END do not send it (END drops it).
cmd_rdp:
.ifdef AUTOSYNC
    nor     $t3, $zero, $zero
    sw      $t3, SYNCN($zero)           // may hold rectangles: the next syncs are needed
.endif
.ifdef LAZYTEX
    andi    $t1, w0, 0x200
    bnez    $t1, rdp_hold
    andi    $t1, w0, 0x400
    bnez    $t1, rdp_now
    lw      $t3, LAZYW0($zero)
    bnez    $t3, rdp_held               // keeps w0, w1; returns here
    li      $ra, rdp_now                // (not taken: $ra is set again below)
rdp_now:
.endif
    andi    $t1, w0, 0x100
    lw      $t4, OUTLIMIT($zero)
    bnez    $t1, ovl_stub
    addiu   handler, $zero, ovl_stub + (OVL_COLD << 10)
    andi    dlen, w0, 0xFF
    addu    $t3, outptr, dlen           // last byte
    addiu   $t4, $t4, TRI_MAX           // end of the half
    sltu    $t3, $t3, $t4
    beqz    $t3, flush_out              // no room: the half goes out first (keeps dlen, t9)
    li      $ra, rdp_go
rdp_dma:
    mfc0    dmastat, SP_DMA_FULL
    bnez    dmastat, rdp_dma
    nop
rdp_go:                                 // after flush_out only its own write is queued
    mtc0    outptr, SP_MEM_ADDR
    mtc0    w1, SP_DRAM_ADDR
    mtc0    dlen, SP_RD_LEN
    addu    outptr, outptr, dlen
    j       cmd_next
    addiu   outptr, outptr, 1

.ifdef LAZYTEX
rdp_hold:
    sw      w0, LAZYW0($zero)
    sw      w1, LAZYW1($zero)
    j       cmd_next
    sw      $zero, TRILIMIT($zero)      // the next triangle takes tri_flush

// Sends the held block (LAZYW0 != 0) after the pending triangles of the half, the half first
// when it does not fit, and drops the hold (TRILIMIT = OUTLIMIT). Called from cmd_rdp and
// tri_flush: keeps w0 / w1 (a0, a1), a2, a3, s*, the vector registers; clobbers t0-t6, t8, t9.
// Returns with $t5 = OUTLIMIT (tri_check's olim).
rdp_held:
    move    $t8, $ra
    lw      $t9, LAZYW0($zero)
    lw      $t4, OUTLIMIT($zero)
    andi    $t9, $t9, 0xFF              // bytes - 1
    addu    $t3, outptr, $t9            // last byte
    addiu   $t4, $t4, TRI_MAX           // end of the half
    sltu    $t3, $t3, $t4
    bnez    $t3, rdp_held_dma
    sw      $zero, LAZYW0($zero)        // (flush_out then sets TRILIMIT = OUTLIMIT)
    jal     flush_out                   // returns to the bnez: $t0 != 0, one more poll
rdp_held_dma:
    mfc0    $t0, SP_DMA_FULL            // (also flush_out's delay slot: harmless)
    bnez    $t0, rdp_held_dma
    lw      $t6, LAZYW1($zero)
    mtc0    outptr, SP_MEM_ADDR
    mtc0    $t6, SP_DRAM_ADDR
    mtc0    $t9, SP_RD_LEN
    addu    outptr, outptr, $t9
    addiu   outptr, outptr, 1
    lw      $t5, OUTLIMIT($zero)
    jr      $t8
    sw      $t5, TRILIMIT($zero)
.endif
