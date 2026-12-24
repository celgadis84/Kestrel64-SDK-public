// ---- sprite batches --------------------------------------------------------------------------
// SPRITES: VIEWPORT with w0 bits 23..16 = 5, w1 = RDRAM address (16-aligned) of a block: an
// 80-byte header, then count x 16-byte sprites (k64_kgfx_sprites_t, include/k64/kgfx.h).
//   header  u16 count, u8 tile, u8 flags (1 = COLOR); s16 clip x0, y0, x1, y1 (x1, y1 exclusive,
//           0..1023); pad to 16; u32 PRIM_COLOR palette[16]
//   sprite  s16 x, y; u16 scale (8.8, 9..16383), step (1024 texels per pixel = 262144 / scale
//           rounded); u16 s (bits 9..0: first sampled texel, the right edge when flipped; bits
//           13..10 colour index; bit 15 flip X), t (bits 9..0, bit 15 flip Y); u16 w7, h7
//           (source size in texels << 7)
// One TEXRECT per sprite (preceded by PRIM_COLOR when the colour index changes, flag COLOR; the
// first sprite always sends it), integer maths only, the rule of k64_2d_sprites (src/gfx/sprite.c):
//   W = (scale * w + 128) >> 8, H likewise (0: dropped); the rectangle x .. x + W, y .. y + H
//   is clipped to the header's rectangle (dx, dy = pixels cut off the left / top);
//   A = (2 dx + 1) * step: s = 32 * s0 + ((A + 32) >> 6), or 32 * s0 - ((A + 31) >> 6) flipped;
//   dsdx = +-step, t / dtdy likewise.
// Flag COPY: x1, y1 one pixel less (inclusive end) and dsdx x 4, through the constants: the
// TEXRECT opcode word sk24 is added (0x24000000 - 0x4004) and dsdx shifted by sdsh (18).
// The vector unit multiplies: vmulf takes scale * (w << 7) to W directly, and a clipped sprite
// gets its 32-bit A from vmudh + two vsar. Clobbers INBUF and the VTX overlay; the vertex cache
// and the matrix stay.
// Flag ROT: the records are 40 bytes (k64_kgfx_sprite_rot_t): four corners s16 x, y (s13.2
// screen), s, t (s10.5), u16 colour index, pad. The CPU did the rotation (k64_kgfx_sprite_rot);
// the overlay copies the corners into four scratch vertices (ROTV, W = 1, z 0, no clip flags)
// and draws triangles 0 1 2 and 0 2 3 through the resident tri_go, with GEOMMODE textured
// (no shade, no z), culling off; GEOMMODE, CULLMODE and TRIOFS are put back at the end. The
// header's clip rectangle is not used (the CPU drops sprites outside it, the scissor cuts).
    .equ SPR_COLOR,   1
    .equ SPR_COPY,    2
    .equ SPR_ROT,     4
    .equ ROTV,        SPR_BUF           // ROT: 4 scratch vertices (fields 0x06..0x27 used)
    .equ ROT_BUF,     ROTV + 4 * VCACHE_STRIDE  // ROT: record chunk
    .equ ROT_CHUNK,   6
    .equ ROT_GSAVE,   INBUF             // ROT: GEOMMODE, CULLMODE, TRIOFS (over the read header)
    .equ SPR_DSH,     INBUF + 12        // dsdx shift (16, COPY 18), over the header's pad
    .equ SPR_CHUNK,   24                // sprites per DMA
    .equ SPR_PAL,     INBUF + 16        // palette in the header
    .equ SPR_BUF,     INBUF + 80        // sprite chunk (16-aligned, ends below CLIP_LISTS)
    .assert SPR_BUF % 16 == 0 && SPR_BUF + 16 * SPR_CHUNK <= CLIP_LISTS, "sprite chunk must fit INBUF"
    .assert ROT_BUF % 8 == 0 && ROT_BUF + 40 * ROT_CHUNK <= CLIP_LISTS, "rotated sprite chunk must fit INBUF"
    .def vspr   $v4                     // the sprite: x, y, scale, step, s, t, w7, h7
    .def vwh    $v5                     // lanes 6, 7: W, H
    .def vva    $v6                     // 2 dx + 1, 2 dy + 1
    .def vvp    $v7                     // their products with step
    .def vvh    $v8                     // product bits 31..16 / 15..0
    .def vvm    $v9
    .def sx0    $s0                     // clip rectangle (cmdptr..cmdend saved in LIGHTTMP)
    .def sy0    $s1
    .def sx1    $s2
    .def sy1    $sp
    .def sleft  $s4                     // sprites left in the block
    .def snum   $s5                     // sprites left in this chunk
    .def ssrc   $s6                     // next sprites in RDRAM
    .def sptr   $s7                     // sprite in SPR_BUF
    .def slast  $gp                     // last PRIM_COLOR index sent (-1: none yet; 0 with no COLOR flag)
    .def scmask $fp                     // colour index mask: 15 with COLOR, else 0 (index always 0)
    .def solim  $k0                     // OUTLIMIT
    .def stile  $k1                     // tile << 24
    .def sk24   $v1                     // 0x24000000 (TEXRECT), minus 0x4004 with COPY
    .def sdsh   $a3                     // dsdx shift: 16, 18 with COPY (dram: reloaded per chunk)
    .def sx     $t0                     // sprite: x, then the clipped left / top / right / bottom
    .def sy     $t1
    .def sxr    $t4
    .def syb    $t5
    .def sstep  $a0
    .def ssq    $a1
    .def stq    $a2
    .def sax    $t6                     // A x, then s0 / the RDP words
    .def say    $t7
    .overlay sprites, OVL_SLOT
sprites_main:
    sw      cmdptr, LIGHTTMP + 0($zero) // s0-s2 hold the clip rectangle until the block ends
    sw      cmdcur, LIGHTTMP + 4($zero)
    li      dmem, INBUF
    move    dram, w1
    jal     dma_read                    // header and palette
    li      dlen, 79
    lhu     sleft, INBUF + 0($zero)
    lbu     stile, INBUF + 2($zero)
    lbu     $t1, INBUF + 3($zero)
    lui     sk24, 0x2400
    andi    $t3, $t1, SPR_COPY          // 2 with COPY
    sll     $t4, $t3, 13
    sll     $t5, $t3, 1
    or      $t4, $t4, $t5               // 0x4004 with COPY
    subu    sk24, sk24, $t4
    addiu   $t3, $t3, 16
    sb      $t3, SPR_DSH($zero)
    lh      sx0, INBUF + 4($zero)
    lh      sy0, INBUF + 6($zero)
    lh      sx1, INBUF + 8($zero)
    lh      sy1, INBUF + 10($zero)
    sll     stile, stile, 24
    andi    $t1, $t1, SPR_COLOR
    sll     scmask, $t1, 4
    subu    scmask, scmask, $t1         // 15 * COLOR
    subu    slast, $zero, $t1           // COLOR: -1 (the first sprite sends its colour)
    addiu   ssrc, w1, 80
    lw      solim, OUTLIMIT($zero)
    lhu     $t2, PARTCOUNT($zero)       // counts as rectangles: TMEM is in use after the list
    addu    $t2, $t2, sleft
    sh      $t2, PARTCOUNT($zero)
    lbu     $t2, INBUF + 3($zero)
    andi    $t2, $t2, SPR_ROT
    bnez    $t2, rot_setup
    li      $t0, 2                      // rot_init's 1/w (the rectangle path reloads $t0)
spr_chunk:
    beqz    sleft, spr_end
    li      snum, SPR_CHUNK
    sltiu   $t0, sleft, SPR_CHUNK
    beqz    $t0, spr_dma
    nop
    move    snum, sleft
spr_dma:
    subu    sleft, sleft, snum
    li      dmem, SPR_BUF
    move    dram, ssrc
    sll     dlen, snum, 4
    addu    ssrc, ssrc, dlen
    jal     dma_read
    addiu   dlen, dlen, -1
    lbu     sdsh, SPR_DSH($zero)
    li      sptr, SPR_BUF
spr_loop:
    sltu    $t0, solim, outptr          // no room for TRI_MAX bytes in this OUTBUF half
    beqz    $t0, spr_ld
    nop
    jal     flush_out                   // clobbers t0-t7
    nop
    lw      solim, OUTLIMIT($zero)
spr_ld:
    lqv     vspr[0], 0(sptr)
    lh      sx, 0(sptr)
    lh      sy, 2(sptr)
    vmulf   vwh, vspr, vspr[2]          // lanes 6, 7: (scale * (w << 7) * 2 + 0x8000) >> 16 = W, H
    lhu     sstep, 6(sptr)
    lh      ssq, 8(sptr)
    lh      stq, 10(sptr)
    mfc2    $t2, vwh[12]
    mfc2    $t3, vwh[14]
    addiu   sptr, sptr, 16
    beqz    $t2, spr_next               // empty
    addu    sxr, sx, $t2
    beqz    $t3, spr_next
    addu    syb, sy, $t3
    slt     $t2, sx, sx0                // clipped on any side?
    slt     $t3, sy, sy0
    or      $t2, $t2, $t3
    slt     $t3, sx1, sxr
    or      $t2, $t2, $t3
    slt     $t3, sy1, syb
    or      $t2, $t2, $t3
    bnez    $t2, spr_clip
    move    sax, sstep                  // not clipped: A = step on both axes
    move    say, sstep
spr_emit:                               // xl, yt, xr, yb in sx, sy, sxr, syb; A in sax, say
    sra     $t2, ssq, 31                // flip X mask (0 / -1)
    sra     $t3, stq, 31                // flip Y mask
    andi    $t8, ssq, 0x3FF
    andi    $t9, stq, 0x3FF
    sll     $t8, $t8, 5                 // 32 * first texel
    sll     $t9, $t9, 5
    addiu   sax, sax, 32
    addu    sax, sax, $t2               // flipped: + 31
    addiu   say, say, 32
    addu    say, say, $t3
    sra     sax, sax, 6
    sra     say, say, 6
    xor     sax, sax, $t2               // flipped: negate
    xor     say, say, $t3
    subu    sax, sax, $t2
    subu    say, say, $t3
    addu    sax, sax, $t8               // s0, t0 (s10.5)
    addu    say, say, $t9
    sll     sax, sax, 16
    andi    say, say, 0xFFFF
    or      sax, sax, say               // TEXRECT word 1, high: s << 16 | t
    xor     $t8, sstep, $t2
    xor     $t9, sstep, $t3
    subu    $t8, $t8, $t2               // dsdx, dtdy: +-step
    subu    $t9, $t9, $t3
    sllv    $t8, $t8, sdsh
    andi    $t9, $t9, 0xFFFF
    or      $t8, $t8, $t9               // word 1, low
    sll     $t2, sxr, 14                // word 0, high: op | x1 * 4 << 12 | y1 * 4
    sll     $t3, syb, 2
    or      $t2, $t2, $t3
    addu    $t2, $t2, sk24
    sll     $t3, sx, 14                 // low: tile | x0 * 4 << 12 | y0 * 4
    sll     $t9, sy, 2
    or      $t3, $t3, $t9
    or      $t3, $t3, stile
    srl     $t9, ssq, 10
    and     $t9, $t9, scmask            // colour index
    beq     $t9, slast, spr_rect
    nop
    sll     $t0, $t9, 2                 // PRIM_COLOR first
    lw      $t1, SPR_PAL($t0)
    lui     $t0, 0x3A00
    sw      $t0, 0(outptr)
    sw      $t1, 4(outptr)
    addiu   outptr, outptr, 8
    move    slast, $t9
spr_rect:
    sw      $t2, 0(outptr)
    sw      $t3, 4(outptr)
    sw      sax, 8(outptr)
    sw      $t8, 12(outptr)
    addiu   outptr, outptr, 16
spr_next:
    addiu   snum, snum, -1
    bnez    snum, spr_loop
    nop
    j       spr_chunk
    nop

// Cut to the clip rectangle: x, y move to the rectangle's edge (dx, dy pixels in), the far
// edges are limited; A = (2 dx + 1) * step through the vector unit when anything was cut off
// the left / top.
spr_clip:
    subu    $t2, sx0, sx
    bgez    $t2, spr_cx
    nop
    move    $t2, $zero                  // dx = max(x0 - x, 0)
spr_cx:
    subu    $t3, sy0, sy
    bgez    $t3, spr_cy
    nop
    move    $t3, $zero
spr_cy:
    addu    sx, sx, $t2
    addu    sy, sy, $t3
    slt     $t8, sx1, sxr
    beqz    $t8, spr_cr
    nop
    move    sxr, sx1
spr_cr:
    slt     $t8, sy1, syb
    beqz    $t8, spr_cb
    nop
    move    syb, sy1
spr_cb:
    slt     $t8, sx, sxr                // anything left?
    beqz    $t8, spr_next
    slt     $t8, sy, syb
    beqz    $t8, spr_next
    or      $t8, $t2, $t3
    beqz    $t8, spr_nocut              // only cut on the right / bottom: A = step
    move    sax, sstep
    sll     $t2, $t2, 1
    addiu   $t2, $t2, 1                 // 2 dx + 1
    sll     $t3, $t3, 1
    addiu   $t3, $t3, 1
    mtc2    $t2, vva[0]
    mtc2    $t3, vva[2]
    vmudh   vvp, vva, vspr[3]           // (2 dx + 1) * step, (2 dy + 1) * step: 32 bits in the accumulator
    vsar    vvh, vvp, vvp[0]            // bits 31..16
    vsar    vvm, vvp, vvp[1]            // bits 15..0
    mfc2    sax, vvh[0]
    mfc2    say, vvh[2]
    mfc2    $t8, vvm[0]
    mfc2    $t9, vvm[2]
    sll     sax, sax, 16
    sll     say, say, 16
    andi    $t8, $t8, 0xFFFF
    andi    $t9, $t9, 0xFFFF
    or      sax, sax, $t8
    j       spr_emit
    or      say, say, $t9
spr_nocut:
    j       spr_emit
    move    say, sstep

// ROT (see the top): triangle mode for the batch, then two tri_go per sprite. tri_go uses s5
// (snum) and s7 (sptr) and may flush OUTBUF (solim is reloaded).
rot_setup:
    lw      $t2, GEOMMODE($zero)
    lw      $t3, CULLMODE($zero)
    lw      $t4, TRIOFS($zero)
    sw      $t2, ROT_GSAVE + 0($zero)
    sw      $t3, ROT_GSAVE + 4($zero)
    sw      $t4, ROT_GSAVE + 8($zero)
    srl     $t2, stile, 8               // tile << 16
    lui     $t3, 0x0A00                 // textured triangle, no shade, no z
    or      $t2, $t2, $t3
    sw      $t2, GEOMMODE($zero)
    sw      $zero, CULLMODE($zero)
    li      $t2, 0x7020A060             // TRIOFS shade 112 (scratch), texture 32, z 160; TRISIZE 96
    sw      $t2, TRIOFS($zero)
    li      $t2, ROTV + 3 * VCACHE_STRIDE
    li      $t3, 1
rot_init:
    sh      $t3, 0x06($t2)              // clip W = 1.0
    sw      $zero, 0x0C($t2)            // W fraction
    // z 0, 1/w = 2.0 ($t0, set in the dispatch's delay slot): tri_go scales 1/w by min W / 4
    // for perspective headroom, which would leave the RDP W at 0.5 and, with perspective off
    // (2D), s and t halved; 2.0 brings the constant W back to ~1.0, so s and t come out
    // unscaled in either mode
    sw      $t0, 0x14($t2)
    sw      $zero, 0x18($t2)            // 1/w fraction, clip flags
    addiu   $t4, $t2, -ROTV
    bnez    $t4, rot_init
    addiu   $t2, $t2, -VCACHE_STRIDE
rot_chunk:
    beqz    sleft, rot_end
    li      snum, ROT_CHUNK
    sltiu   $t0, sleft, ROT_CHUNK
    beqz    $t0, rot_dma
    nop
    move    snum, sleft
rot_dma:
    subu    sleft, sleft, snum
    li      dmem, ROT_BUF
    move    dram, ssrc
    sll     dlen, snum, 5
    sll     $t0, snum, 3
    addu    dlen, dlen, $t0             // 40 bytes per sprite
    addu    ssrc, ssrc, dlen
    jal     dma_read
    addiu   dlen, dlen, -1
    li      sptr, ROT_BUF
rot_loop:
    sltu    $t0, solim, outptr          // room for a PRIM_COLOR (tri_go tests its own)
    beqz    $t0, rot_ld
    nop
    jal     flush_out
    nop
    lw      solim, OUTLIMIT($zero)
rot_ld:
    lw      $t0, 0(sptr)                // corner: x, y -> 0x10, s, t -> 0x24
    lw      $t1, 4(sptr)
    lw      $t2, 8(sptr)
    lw      $t3, 12(sptr)
    sw      $t0, ROTV + 0x10($zero)
    sw      $t1, ROTV + 0x24($zero)
    sw      $t2, ROTV + VCACHE_STRIDE + 0x10($zero)
    sw      $t3, ROTV + VCACHE_STRIDE + 0x24($zero)
    lw      $t0, 16(sptr)
    lw      $t1, 20(sptr)
    lw      $t2, 24(sptr)
    lw      $t3, 28(sptr)
    sw      $t0, ROTV + 2 * VCACHE_STRIDE + 0x10($zero)
    sw      $t1, ROTV + 2 * VCACHE_STRIDE + 0x24($zero)
    sw      $t2, ROTV + 3 * VCACHE_STRIDE + 0x10($zero)
    sw      $t3, ROTV + 3 * VCACHE_STRIDE + 0x24($zero)
    lhu     $t9, 32(sptr)
    addiu   sptr, sptr, 40
    and     $t9, $t9, scmask            // colour index
    sw      snum, ROTV + 0($zero)       // over vertex 0's unused clip x, y
    beq     $t9, slast, rot_tri
    sw      sptr, ROTV + 8($zero)
    sll     $t0, $t9, 2                 // PRIM_COLOR first
    lw      $t1, SPR_PAL($t0)
    lui     $t0, 0x3A00
    sw      $t0, 0(outptr)
    sw      $t1, 4(outptr)
    addiu   outptr, outptr, 8
    move    slast, $t9
rot_tri:
    li      p1, ROTV
    li      p2, ROTV + VCACHE_STRIDE
    li      p3, ROTV + 2 * VCACHE_STRIDE
    j       tri_go
    ori     tret, $zero, rot_tri2
rot_tri2:
    li      p1, ROTV
    li      p2, ROTV + 2 * VCACHE_STRIDE
    li      p3, ROTV + 3 * VCACHE_STRIDE
    j       tri_go
    ori     tret, $zero, rot_next
rot_next:
    lw      snum, ROTV + 0($zero)
    lw      sptr, ROTV + 8($zero)
    addiu   snum, snum, -1
    bnez    snum, rot_loop
    lw      solim, OUTLIMIT($zero)
    j       rot_chunk
    nop
rot_end:
    lw      $t2, ROT_GSAVE + 0($zero)
    lw      $t3, ROT_GSAVE + 4($zero)
    lw      $t4, ROT_GSAVE + 8($zero)
    sw      $t2, GEOMMODE($zero)
    sw      $t3, CULLMODE($zero)
    sw      $t4, TRIOFS($zero)
spr_end:
    lw      cmdptr, LIGHTTMP + 0($zero)
    lw      cmdcur, LIGHTTMP + 4($zero)
.ifdef CMD2
    addiu   cmdend, cmdcur, -1          // the end of the half holding the command (cmdcur past it)
    ori     cmdend, cmdend, CMD_HALF - 1
    addiu   cmdend, cmdend, 1
.else
    li      cmdend, CMDBUF + CMDBUF_SIZE
.endif
    j       cmd_next
    nop
    .undef vspr
    .undef vwh
    .undef vva
    .undef vvp
    .undef vvh
    .undef vvm
    .undef sx0
    .undef sy0
    .undef sx1
    .undef sy1
    .undef sleft
    .undef snum
    .undef ssrc
    .undef sptr
    .undef slast
    .undef scmask
    .undef solim
    .undef stile
    .undef sk24
    .undef sdsh
    .undef sx
    .undef sy
    .undef sxr
    .undef syb
    .undef sstep
    .undef ssq
    .undef stq
    .undef sax
    .undef say
    .balign 8
OVL_SPRITES_END:
    .text
