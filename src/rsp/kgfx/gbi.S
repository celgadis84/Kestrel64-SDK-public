// ---- GBI overlay ----------------------------------------------------------------------------
// The state a GBI microcode keeps and changes in part (geometry mode, other modes, fog), for
// command lists baked from GBI lists or emitted by GBI-style code (no translation at run time).
// Shares the overlay table entry and the cmd_viewport dispatch of
// SPRITES (VIEWPORT sub-op 5): the CPU loads one or the other into OVL_TABLE entry 7
// (k64_kgfx_gbi_mode). w0 bits 15..12 = GBI op:
//   1 / 2  other modes low / high word: w0 bits 4..0 = len - 1, 9..5 = shift; w1 = the value
//          (already masked). The word changes and both go out as SET_OTHER_MODES. High word
//          bits 31..30 (no RDP bits) override antialiasing at run time: 1 (RA) the low word
//          goes out without IM_RD unless FORCE_BL or ZMODE_DEC (reduced AA: coverage kept for
//          the VI filter, no framebuffer read on edges; decals fail their z test without the
//          read), 2 or 3 (off) also without AA_EN unless CVG_X_ALPHA (cutouts).
//   4      geometry mode: w1 = clear << 16 | set (GEOMMODE w1 bits); w0 bit 6: w0 bits 5..0
//          replace the tile / mip levels. Then as GEOMMODE.
//   5      fog: w1 = byte offset of a FOG command (w0, w1) in the fog table, run as FOG.
//   6      w1 = RDRAM address of the fog table (per frame: the CPU fills it from the projection).
//   7      light colour: w1 = RDRAM address of 16 bytes (a LIGHTS colour or ambient row), w0
//          bits 7..0 = its byte offset in LIGHTS. The DMA is not waited for (VTX waits).
//   3      (VTX12 variant) segment base: w0 bits 3..0 = segment, w1 = its RDRAM base.
//   9      (GBIRAW / RAWRES) raw RDP commands in the next list slots, kgfx/rawrdp.S.
//   10     (GBIVP) viewport: w1 = RDRAM address of a GBI Vp (scale[4], trans[4]) | perspNorm >> 8
//          << 24, w0 bits 7..0 = perspNorm low byte. w0 bit 8: perspNorm alone (w1), Vp kept;
//          bit 9 (VPONLY): Vp alone, perspNorm kept (a static viewport command).
//   11-13  (CULLDL, BRZ, MODVTX) cull a list / branch on vertex z / change a cached vertex,
//          kgfx/gbiops.S.
    .overlay gbi, OVL_SLOT
gbi_main:
.ifdef VTX12
.ifdef TRI4
    srl     $t1, w0, 24
    xori    $t1, $t1, 0x13              // TEX (TRI's opcode)
    beqz    $t1, gbi_tex
.endif
.endif
    srl     $t1, w0, 12
    andi    $t1, $t1, 0xF
    li      $t2, 7
    beq     $t1, $t2, gbi_lcol
    li      $t2, 4
    beq     $t1, $t2, gbi_geom
    li      $t2, 5
    beq     $t1, $t2, gbi_fog
    li      $t2, 6
    beq     $t1, $t2, gbi_fogtab
.ifdef GBICC
    li      $t2, 8
    beq     $t1, $t2, gbi_cc
.endif
.ifdef VTX12
    li      $t2, 3
    beq     $t1, $t2, gbi_seg
.endif
.ifdef GBIRAW
    li      $t2, 9
    beq     $t1, $t2, raw_rdp
.endif
.ifdef GBIVP
    li      $t2, 10
    beq     $t1, $t2, gbi_vp
.endif
.ifdef CULLDL
    li      $t2, 11
    beq     $t1, $t2, gbi_culldl
.endif
.ifdef BRZ
    li      $t2, 12
    beq     $t1, $t2, gbi_brz
.endif
.ifdef MODVTX
    li      $t2, 13
    beq     $t1, $t2, gbi_modvtx
.endif
    andi    $t3, w0, 0x1F             // other modes (1 low, 2 high): len - 1
    li      $t4, 2
    sllv    $t4, $t4, $t3               // 1 << len (0 for 32)
    addiu   $t4, $t4, -1
    srl     $t5, w0, 5
    andi    $t5, $t5, 0x1F
    sllv    $t4, $t4, $t5               // mask
    sll     $t6, $t1, 2
    subu    $t6, $zero, $t6             // -4 low, -8 high
    lw      $t7, GBI_OMH + 8($t6)
    nor     $t4, $t4, $zero
    and     $t7, $t7, $t4
    or      $t7, $t7, w1
    sw      $t7, GBI_OMH + 8($t6)
.ifdef GBICC
    .include "kgfx/gbicc_op.S"
.else
    lw      $t4, OUTLIMIT($zero)        // room for 8 bytes in the half
    addiu   $t3, outptr, 7
.endif
    addiu   $t4, $t4, TRI_MAX
    sltu    $t3, $t3, $t4
    bnez    $t3, gbi_om_put
    nop
    jal     flush_out
    nop
gbi_om_put:
.ifdef GBICC
    .include "kgfx/gbicc_conv.S"
.endif
    lw      $t3, GBI_OMH($zero)
    lui     $t4, 0xEF00
    sll     $t3, $t3, 8
    srl     $t3, $t3, 8
    or      $t3, $t3, $t4
.ifdef GBICC
    sll     $t4, $t8, 20                // conversion: 1-cycle
    nor     $t4, $t4, $zero
    and     $t3, $t3, $t4
.endif
    sw      $t3, 0(outptr)
    lw      $t4, GBI_OMH($zero)
    lw      $t3, GBI_OML($zero)
    srl     $t5, $t4, 30                // high word bits 31..30 (no RDP bits): AA override
    beqz    $t5, gbi_om_low
    andi    $t6, $t3, 0x4000            // FORCE_BL: the blender reads memory, keep IM_RD
    andi    $t7, $t3, 0x0C00            // ZMODE_DEC: the decal test needs memory too
    xori    $t7, $t7, 0x0C00
    sltu    $t7, $zero, $t7
    sltiu   $t6, $t6, 1
    and     $t6, $t6, $t7
    sll     $t6, $t6, 6                 // IM_RD unless FORCE_BL or decal (RA and off)
    srl     $t5, $t5, 1
    andi    $t7, $t3, 0x1000            // CVG_X_ALPHA (cutout textures): the non-AA
    sltiu   $t7, $t7, 1                 // tex edge modes keep AA_EN too
    and     $t5, $t5, $t7
    sll     $t5, $t5, 3                 // AA_EN (off)
    or      $t6, $t6, $t5
    nor     $t6, $t6, $zero
    and     $t3, $t3, $t6
gbi_om_low:
.ifdef GBICC
    .include "kgfx/gbicc_put.S"
.else
    sw      $t3, 4(outptr)
    j       cmd_next
    addiu   outptr, outptr, 8
.endif
gbi_fogtab:
    j       cmd_next
    sw      w1, GBI_FOGTAB($zero)
.ifdef GBIVP
gbi_vp:                                 // GBIVP: viewport from the game's Vp (scale[4], trans[4])
    andi    $t3, w0, 0x100
    bnez    $t3, gbi_persp              // w0 bit 8: perspNorm only (w1)
    sll     dram, w1, 8
    srl     dram, dram, 8               // Vp's RDRAM address (w1 bits 31..24: perspNorm high byte)
    li      dmem, VIEWPORT + 0x10
    jal     dma_read
    li      dlen, 15
    lh      $t1, VIEWPORT + 0x10($zero) // scale x y z
    lh      $t2, VIEWPORT + 0x12($zero)
    lh      $t3, VIEWPORT + 0x14($zero)
    lh      $t4, VIEWPORT + 0x18($zero) // trans x y z
    lh      $t5, VIEWPORT + 0x1A($zero)
    lh      $t6, VIEWPORT + 0x1C($zero)
    srl     w1, w1, 24
    sll     w1, w1, 8
    andi    $t7, w0, 0xFF
    or      w1, w1, $t7                 // perspNorm
    subu    $t2, $zero, $t2             // y down
    sll     $t3, $t3, 5                 // z * 32
    sll     $t6, $t6, 5
    sh      $t1, VIEWPORT + 0x00($zero)
    sh      $t1, VIEWPORT + 0x08($zero)
    sh      $t2, VIEWPORT + 0x02($zero)
    sh      $t2, VIEWPORT + 0x0A($zero)
    sh      $t3, VIEWPORT + 0x04($zero)
    sh      $t3, VIEWPORT + 0x0C($zero)
    sh      $t4, VIEWPORT + 0x10($zero)
    sh      $t4, VIEWPORT + 0x18($zero)
    sh      $t5, VIEWPORT + 0x12($zero)
    sh      $t5, VIEWPORT + 0x1A($zero)
    sh      $t6, VIEWPORT + 0x14($zero)
    sh      $t6, VIEWPORT + 0x1C($zero)
.ifdef VPONLY
    andi    $t3, w0, 0x200
    bnez    $t3, load_viewport          // w0 bit 9: Vp alone, perspNorm kept
    li      $ra, cmd_next
.endif
gbi_persp:                              // W normalize K = perspNorm / 65536 (scale lane 3 = 0)
    sh      $zero, VIEWPORT + 0x06($zero)
    sh      $zero, VIEWPORT + 0x0E($zero)
    sh      w1, VIEWPORT + 0x16($zero)
    sh      w1, VIEWPORT + 0x1E($zero)
    j       load_viewport
    li      $ra, cmd_next
.endif
.ifdef VTX12
gbi_seg:                                // VTX12: segment w0 bits 3..0 = w1 (an RDRAM base)
    andi    $t3, w0, 0xF
    sll     $t3, $t3, 2
    j       cmd_next
    sw      w1, SEGTAB($t3)
.ifdef TRI4
gbi_tex:                                // VTX12 + TRI4: TEX, w0 bits 13..11 level, 10..8 tile,
    srl     $t3, w0, 8                  // 7..0 on: GEOM with tile / mip levels and K_TEX
    andi    $t3, $t3, 0x3F
    andi    $t4, w0, 0xFF
    ori     w0, $t3, 0x40
    bnez    $t4, gbi_geom
    li      w1, 2                       // on: set K_TEX
    j       gbi_geom
    lui     w1, 2                       // off: clear it
.endif
.endif
gbi_lcol:
    andi    $t1, w0, 0xF0
    addiu   $t1, $t1, LIGHTS
    j       dma_start
    li      $t2, 15
gbi_fog:
    lw      dram, GBI_FOGTAB($zero)
    addu    dram, dram, w1
    li      dmem, LIGHTTMP
    jal     dma_read
    li      dlen, 7
    lw      w0, LIGHTTMP + 0($zero)
    lw      w1, LIGHTTMP + 4($zero)
    FOG_SET
gbi_geom:
    lw      $t3, GBI_GEOM($zero)
    srl     $t4, w1, 16                 // clear
    nor     $t4, $t4, $zero
    and     $t3, $t3, $t4
    andi    $t4, w1, 0xFFFF             // set
    or      $t3, $t3, $t4
    andi    $t4, w0, 0x40
    beqz    $t4, gbi_gm_keep
    andi    $t4, w0, 0x3F
    andi    $t3, $t3, 0xFFFF            // new tile / mip levels
    sll     $t4, $t4, 16
    or      $t3, $t3, $t4
gbi_gm_keep:
    sw      $t3, GBI_GEOM($zero)
    andi    w1, $t3, 0xFFFF
    srl     w0, $t3, 16
    GEOMMODE_SET
.ifdef GBIRAW
    .include "kgfx/rawrdp.S"
.endif
    .include "kgfx/gbiops.S"
    .balign 8
OVL_GBI_END:
    .text
    .assert OVL_GBI_END - OVL_SLOT <= OVL_VTX_END - OVL_SLOT && gbi_main == OVL_SLOT, "GBI overlay"
