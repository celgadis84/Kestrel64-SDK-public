// kestrel64-sdk — krc: raycast column microcode (RSP). C side src/gfx/raycast.c, k64/raycast.h.
//
// Turns column records (16 bytes, written by the CPU after casting its rays) into RDP commands
// in an RDRAM list: a wall or billboard column is one texture column (n CI8 texels stored as a
// row, the texture baked column-major) drawn upright with TEXRECT_FLIP (S follows y). The CPU
// has clipped every column and set the frame's state once (other modes, combiner, TLUT, tile 7
// as the RGBA16 load tile, tile 0 as the CI8 render tile, its size); the RSP adds per column:
//   PRIM_COLOR     when the shade index changes (P_PAL[index]: distance / side shading)
//   TEX_IMAGE, SYNC_LOAD, LOAD_BLOCK   when the column's texels change (neighbouring screen
//                  columns that sample the same texture column load it once)
//   TEXRECT_FLIP   x0 y0 - x1 y1 (exclusive ends), S = s0, DsDx = step (texels per pixel down)
//
// Record: s16 x0, x1, y0, y1 (screen pixels, clipped), u16 s0 (s10.5), u16 step (s5.10),
//         u32 texels (physical, 16-aligned) | shade index (bits 3..0).
// DMEM: parameters 0x000, record chunk 0x100 (64 x 16 bytes), output 0x500..0x1000. The output
// goes to RDRAM when it fills (DMA, waited) and at the end; P_OVER is set (and the rest dropped)
// when it would pass P_DEND.

    .equ IN,       0x100
    .equ CHUNK,    64
    .equ OUT,      0x500
    .equ OUTEND,   0x1000
    .equ ROOM,     48                   // a record's largest output: PRIM, TEX_IMAGE, SYNC, LOAD, RECT

    .data
    .org 0x000
    .global P_SRC
P_SRC:   .word 0                        // RDRAM records
P_COUNT: .word 0                        // records
P_DST:   .word 0                        // RDRAM output (8-aligned)
P_DEND:  .word 0                        // its end (exclusive)
    .global P_OUT
P_OUT:   .word 0                        // result: end of the written output
P_OVER:  .word 0                        // result: 1 = it did not fit
P_LB:    .word 0                        // LOAD_BLOCK low word: tile 7, (n / 2 - 1) << 12
P_PAD:   .word 0
    .global P_PAL
P_PAL:   .space 64                      // PRIM_COLOR per shade index
    .global P_END
P_END:

    .def dmastat $k1
    .def outptr  $s0
    .def ssrc    $s1                    // next records in RDRAM
    .def sleft   $s2                    // records not yet read
    .def cnt     $s3                    // records left in the chunk
    .def rptr    $s4                    // record in IN
    .def slast   $s5                    // last shade index sent (-1: none)
    .def stex    $s6                    // last texels loaded (-1: none)
    .def bdst    $s7                    // RDRAM output: next byte
    .def slb     $t8                    // P_LB

.macro DMARD mem, dram, len
dmard\@:
    mfc0    dmastat, SP_DMA_FULL
    bnez    dmastat, dmard\@
    nop
    mtc0    \mem, SP_MEM_ADDR
    mtc0    \dram, SP_DRAM_ADDR
    mtc0    \len, SP_RD_LEN
.endm
.macro DMAWR mem, dram, len
dmawr\@:
    mfc0    dmastat, SP_DMA_FULL
    bnez    dmastat, dmawr\@
    nop
    mtc0    \mem, SP_MEM_ADDR
    mtc0    \dram, SP_DRAM_ADDR
    mtc0    \len, SP_WR_LEN
.endm
.macro DMAWAIT
dmawait\@:
    mfc0    dmastat, SP_DMA_BUSY
    bnez    dmastat, dmawait\@
    nop
.endm
.macro PUT hi, lo
    sw      \hi, 0(outptr)
    sw      \lo, 4(outptr)
    addiu   outptr, outptr, 8
.endm
// FX2(\r << 2) in place (10.2 field, 12 bits)
.macro FX2 r
    sll     \r, \r, 2
    andi    \r, \r, 0xFFF
.endm

    .text
    .global START
START:
    lw      ssrc, P_SRC($zero)
    lw      sleft, P_COUNT($zero)
    lw      bdst, P_DST($zero)
    lw      slb, P_LB($zero)
    sw      $zero, P_OVER($zero)
    li      slast, -1
    li      stex, -1
    li      outptr, OUT
chunk:
    beqz    sleft, done
    sltiu   $t0, sleft, CHUNK
    bnez    $t0, ch_n
    move    cnt, sleft
    li      cnt, CHUNK
ch_n:
    subu    sleft, sleft, cnt
    sll     $t2, cnt, 4
    addiu   $t1, $t2, -1
    li      $t0, IN
    DMARD   $t0, ssrc, $t1
    DMAWAIT
    addu    ssrc, ssrc, $t2
    li      rptr, IN
rec:
    slti    $t0, outptr, OUTEND - ROOM
    bnez    $t0, rec_go
    nop
    jal     flush
    nop
rec_go:
    lw      $t9, 12(rptr)               // texels | shade
    andi    $t0, $t9, 15
    beq     $t0, slast, r_tex
    sll     $t1, $t0, 2
    move    slast, $t0
    lw      $t1, P_PAL($t1)
    lui     $t2, 0x3A00                 // PRIM_COLOR
    PUT     $t2, $t1
r_tex:
    li      $t0, -16
    and     $t0, $t9, $t0
    beq     $t0, stex, r_rect
    move    stex, $t0
    lui     $t1, 0x3D10                 // TEX_IMAGE RGBA16, width 1
    PUT     $t1, $t0
    lui     $t1, 0x2600                 // SYNC_LOAD
    PUT     $t1, $zero
    lui     $t1, 0x3300                 // LOAD_BLOCK 7, 0, 0, n / 2 - 1, 0
    PUT     $t1, slb
r_rect:
    lh      $t2, 0(rptr)                // x0
    lh      $t4, 2(rptr)                // x1
    lh      $t3, 4(rptr)                // y0
    lh      $t5, 6(rptr)                // y1
    FX2     $t4                         // TEXRECT_FLIP: x1 y1 high, x0 y0 low (tile 0)
    sll     $t4, $t4, 12
    FX2     $t5
    or      $t4, $t4, $t5
    lui     $t0, 0x2500
    or      $t4, $t4, $t0
    FX2     $t2
    sll     $t2, $t2, 12
    FX2     $t3
    or      $t2, $t2, $t3
    PUT     $t4, $t2
    lw      $t0, 8(rptr)                // s0 << 16 | step
    lui     $t1, 0xFFFF
    and     $t1, $t0, $t1               // S = s0, T = 0
    sll     $t0, $t0, 16                // DsDx = step, DtDy = 0
    PUT     $t1, $t0
    addiu   cnt, cnt, -1
    bgtz    cnt, rec
    addiu   rptr, rptr, 16
    j       chunk
    nop
done:
    jal     flush
    nop
    sw      bdst, P_OUT($zero)
    break
    nop

// Writes OUT .. outptr to bdst (P_OVER instead when it does not fit before P_DEND), waited.
// Clobbers t0-t3.
flush:
    li      $t0, OUT
    subu    $t1, outptr, $t0
    beqz    $t1, fl_ret
    move    outptr, $t0
    lw      $t2, P_OVER($zero)
    bnez    $t2, fl_ret
    addu    $t3, bdst, $t1
    lw      $t2, P_DEND($zero)
    sltu    $t2, $t2, $t3
    beqz    $t2, fl_go
    li      $t2, 1
    jr      $ra
    sw      $t2, P_OVER($zero)
fl_go:
    addiu   $t1, $t1, -1
    DMAWR   $t0, bdst, $t1
    DMAWAIT
    move    bdst, $t3
fl_ret:
    jr      $ra
    nop
