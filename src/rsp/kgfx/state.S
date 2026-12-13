    // RDP output ring, mirrored from the CPU stream (src/gfx/rdp.c) by k64_kgfx_run and
    // handed back by k64_kgfx_wait. Physical addresses.
    .global RING
RING:       .word 0, 0, 0, 0    // block base addresses
RING_IDX:   .word 0             // current block
    .global RING_CUR
RING_CUR:   .word 0             // write cursor (everything before it is queued to the RDP)
RING_END:   .word 0             // end of the current block
RING_STARTED: .word 0           // DPC_START issued for the current block

    .global GEOMMODE
GEOMMODE:   .word 0x08000000    // triangle command template: op << 24 | level << 19 | tile << 16
CULLMODE:   .word 0             // bit 31 = cull back, bit 0 = cull front (see tri)
TRIOFS:     .byte 112, 112, 160 // shade, texture, z block offsets in the command (a disabled
TRISIZE:    .byte 32            // block goes to scratch past the enabled ones, < TRI_MAX) and
                                // the bytes per emitted triangle for the current mode
LIGHTMODE:  .word vtx_loop << 16 // VTX passes: first << 16 | return (cmd_geommode)

    .org 0x0D0
NRCONST:                        // tri's Newton-Raphson: [0q] = 2 (edges), 16 (1/NZ x8, lane 7);
    .half 2, -2, 2, -2, 2, -2, 16, -16 // [1q] = -2, -16 for the -c x factor

OVL_RESIDENT: .word 0           // OVL_* in the slot (the IMEM image holds OVL_VTX)
                                // byte 0: point light tail resident (plight.S)
    .equ OVL_VTX, 0
    .equ OVL_CLIP, 4
    .equ OVL_AUDIO, 8
    .equ OVL_ADPCM, 12
    .equ OVL_PART, 16
    .equ OVL_COLD, 20
    .equ OVL_PLIGHT, 24
    .equ OVL_SPRITE, 28
CLIP_PLANE_TABLE:               // flag bit, byte offset of the coordinate, mode (1 = -C, 2 = 4W)
    .half 0x0004                // near: W + Z
    .byte 4, 0
    .half 0x0400                // far: W - Z
    .byte 4, 1
    .half 0x0010                // guard -x: 4W + X
    .byte 0, 2
    .half 0x1000                // guard +x: 4W - X
    .byte 0, 3
    .half 0x0020                // guard -y: 4W + Y
    .byte 2, 2
    .half 0x2000                // guard +y: 4W - Y
    .byte 2, 3
DATA_END:
    // End of the DMEM image: everything below is initialized and DMAed by k64_rsp_load.
    // The work areas above it are scratch (never read before written), so they are not part
    // of the image and cost no RDRAM reads when the microcode is (re)loaded.

    .global VCACHE
    .equ VCACHE,     0x100      // vertex cache, VCACHE_COUNT x VCACHE_STRIDE (0x100..0x5FF)
    .equ MSPTR,      0xFC       // matrix stack: RDRAM address of the top (set by MS_INIT)
    .assert DATA_END <= MSPTR, "DMEM image overlaps MSPTR"
    // Vertex references (TRI, clip lists) are DMEM address / 8: VREF_BASE + slot * 5.
    .equ VREF_BASE,  VCACHE / 8
    .assert VCACHE % 8 == 0 && VREF_BASE == 0x20, "VREF_BASE must match K64_KGFX_VREF"
    .global INBUF
    .equ INBUF,      0x600      // input vertices (0x600..0x7FF)
    .equ CMDBUF,     0x800      // command list chunk (0x800..0x8FF)
    .equ RING_BLOCK_BYTES, 2048 * 8
    .equ OUTBUF,     0x900      // RDP command staging: two halves of OUTBUF_HALF bytes, one
.ifdef AUTOSYNC
    .equ SMALLOUT, 1
.endif
.ifdef LAZYTEX
    .equ SMALLOUT, 1
.endif
.ifdef SMALLOUT
    .equ OUTBUF_HALF, 0x298     // filled while the other is DMAed to the ring (0x900..0xE2F)
    .global SYNCN
    .equ SYNCN,      0xE30      // AUTOSYNC: u16 ntri at the last SYNC_LOAD, u16 at the last
                                // SYNC_PIPE passed (0xFFFF: none yet / a primitive outside ntri;
                                // the CPU writes 0xFFFFFFFF before each task)
    .global LAZYW0
    .equ LAZYW0,     0xE34      // LAZYTEX: w0 of the held RDP block (0: none), zeroed by the CPU (kgfx.c run)
    .equ LAZYW1,     0xE38      // its RDRAM address
    .global TRILIMIT
    .equ TRILIMIT,   0xE3C      // OUTLIMIT, or 0 while a block is held (tri then takes tri_flush)
.else
    .equ OUTBUF_HALF, 0x2A0     // filled while the other is DMAed to the ring (0x900..0xE3F)
.endif
    .equ RETSTK,     0xE40      // CALL return addresses (three levels), RETSP indexes it
    .global RETSP
    .equ RETSP,      0xE4C      // byte depth of RETSTK in use (0 at START)
    .equ GBI_OMH,    0xE50      // GBI overlay state: RDP other modes, high word (EF... op byte
    .equ GBI_OML,    0xE54      // not kept) and low word, as the GBI keeps them
    .global GBI_GEOM
    .equ GBI_GEOM,   0xE58      // GEOMMODE as w0 bits 5..0 << 16 | w1 bits 15..0 (GBI op 4)
    .equ GBI_FOGTAB, 0xE5C      // RDRAM base of the fog table (GBI op 6), GBI op 5 indexes it
    .equ GBI_CC,     0xE60      // GBI op 8: first cycle of the last convertible combine (packed)
    .equ GBI_CCF,    0xE6C      // GBI op 8 flags: bit 0 GBI_CC holds the combine in force, bit 1
                                // fog 2-cycle -> 1-cycle conversion in force, bit 2 combine op
    .equ FOGMUL,     0xE70      // u16 fog factor scale 2 * max + 2 (set by FOG; with fog off
                                // K = 0, so its value does not matter until the first FOG)
    .global COLBASE
    .equ COLBASE,    0xE74      // colour base: w0 of the last CALL (bits 23..0), 0 at START
    .equ COLTAB,     0x4F8      // colour table loaded by COL, over cache slots 25..31
    .equ COLTAB_SIZE, 264       // 64 colours + up to 8 bytes of DMA misalignment
    .assert COLTAB + COLTAB_SIZE == INBUF && COLTAB % 8 == 0, "COLTAB must end at INBUF"
.ifdef VTX12
    // VTX12 variant: 16 vertex cache slots; slots 16..24 hold the segment table and COLOFS.
    .equ SEGTAB,     0x380      // 16 segment bases (RDRAM), set by GBI op 3; SEGTAB[0] = 0 at START
    .equ COLOFS,     0x3C0      // u16: low 3 bits of the colour array address (COL12)
    .assert SEGTAB == VCACHE + 16 * VCACHE_STRIDE && COLOFS + 2 <= COLTAB, "VTX12 tables"
.endif
    .equ TRI_MAX,    176        // largest triangle command (shade + tex + z)
    .global OUTLIMIT_INIT
    .equ OUTLIMIT_INIT, OUTBUF + OUTBUF_HALF - TRI_MAX   // OUTLIMIT at START (not XBUS), written by the CPU
.ifdef XBUS
// XBUS ring (runtime.S): the RDP reads OUTBUF in DMEM as a circular buffer [XB_RB, XB_RE).
// XB_STEP: bytes between two publishes (DPC_END) at least; XB_ROOM: free bytes a flush leaves.
    .equ XB_RB,      OUTBUF
.ifndef XB_RING
    .equ XB_RING,    2 * OUTBUF_HALF
.endif
    .equ XB_RE,      XB_RB + XB_RING
.ifndef XB_STEP
    .equ XB_STEP,    TRI_MAX
.endif
    .equ XB_ROOM,    XB_STEP + TRI_MAX
    .assert XB_ROOM >= 352, "XB_STEP: the point light block takes 351 bytes after a flush"
    // a pair queued at a wrap is latched (state 3 -> 1) before the next wrap
    .assert XB_RING >= XB_ROOM + 2 * XB_STEP, "XB_STEP too big for the ring"
.endif
    .equ CLIP_POOL_COUNT, 12    // scratch cache entries 32..43 for clipped vertices (over INBUF)
    .equ CLIP_LISTS, 0x7E0      // two clip polygon lists (cache indices), 16 B each
    .equ CLIP_REJECT, 0x707     // -x -y -z +x +y +z (K64_KGFX_CLIP_*)
    .equ CLIP_PLANES_MASK, 0x3434   // near, far, guard band
    .global LIGHTS
    .equ LIGHTS,     0xE80      // k64_kgfx_lights_t (set by LIGHT, not part of the image)
    .equ LIGHTS_SIZE, 0xA0
    .equ LIGHTTMP,   0xF20      // 8 bytes: lit colors of a vertex pair
    .global FOGDATA
    .equ FOGDATA,    0xF28      // s16 start, Ki, u16 Kf, mask (set by FOG; the CPU writes the
                                // disabled state 0, 0, 0, 0xFFFF before each task)
    .global TEXGEN
    .equ TEXGEN,     0xF30      // k64_kgfx_texgen_t (set by TEXGEN, not part of the image)
    .equ TEXGEN_SIZE, 0x70
    .equ CLIPFLAGS,  0xFA0      // u16 clip flags per cache slot, 32 x 2 B (written by VTX)
    .global RING_PUB
    .equ RING_PUB,   0xE78      // ring position up to which DPC_END has been written
    .global OUTLIMIT
    .equ OUTLIMIT,   0xE7C      // OUTBUF half being filled: start + OUTBUF_HALF - TRI_MAX (the
                                // last outptr a triangle may start at)
    .global LVPTR
    .equ LVPTR,      0xE68      // RDRAM address of the LIGHTV block, 0: off (the CPU zeroes it
                                // before each task)
    .global OVL_TABLE
    .equ OVL_TABLE,  0xFE0      // per overlay (8): (length - 1) >> 3 << 24 | RDRAM address; all
                                // load at OVL_SLOT. Written by the CPU when it loads the ucode
                                // (not part of the image, nothing else writes it)
    .global RING_SYNCF
    .equ RING_SYNCF, 0xE64      // DPC_STATUS bits to wait out before the next DPC_START / END: 0x40
                                // (CMD_BUSY) while a SYNC_FULL may still run (k64_rdp_ring_t)
    .global PARTCOUNT
    .equ PARTCOUNT,  0xE72      // u16 rectangles emitted by PARTICLES / SPRITES (stats, zeroed by START)
