// kestrel64-sdk — kgfx: geometry microcode (RSP).
//
// Reads a command list from RDRAM (8-byte commands, opcode in the top byte), transforms
// vertices into a DMEM vertex cache and (stage B+) emits RDP triangle commands.
// Layout, formats and command encoding: docs/KGFX.md. C side: include/k64/kgfx.h.
//
// Fixed-point conventions
//   matrix   s15.16, column-major m[col][row], stored as 16 x s16 integer halves followed by
//            16 x u16 fraction halves (64 bytes)
//   vertex   s16 model coordinates (scale them through the matrix)
//   clip     s15.16 (int/frac split), screen x/y s13.2, z 0..0x7FFE, 1/w s15.16
//
// Two vertices are processed per pass: vertex A in vector elements 0-3, B in 4-7, the
// matrix columns are duplicated in both halves and inputs are broadcast with [Nh].

// ---- DMEM ------------------------------------------------------------------------------------
    .equ VCACHE_STRIDE, 40
    .equ VCACHE_COUNT,  32
    .equ INBUF_SIZE,    VCACHE_COUNT * 16
    .equ CMDBUF_SIZE,   256
    .equ CMD_HALF,      CMDBUF_SIZE / 2     // CMD2: one buffer per call depth parity
    .equ CMD_FLIP,      (0x800 + CMD_HALF) ^ (0x800 + CMDBUF_SIZE)  // cmdend of one half -> the other

    .data
    .org 0x000
vconst_data:                    // $v1: e0=0 e1=1 e2=2 e3=0x7FFF e4=4 e5=0x200 e6=0x8000 e7=-1
    .half 0, 1, 2, 0x7FFF, 4, 0x200, 0x8000, 0xFFFF

    .org 0x010
    .global VIEWPORT
VIEWPORT:                       // s16 scale[8] then s16 trans[8] (x,y,z,K twice: W normalize
                                // K = scale[3] + trans[3] / 65536)
    .half 640, -480, 0x3FFF, 1, 640, -480, 0x3FFF, 1
    .half 640,  480, 0x3FFF, 0, 640,  480, 0x3FFF, 0

    .org 0x030
    .global CMDPTR
CMDPTR:     .word 0             // RDRAM address of the command list (written by the CPU)
    .global STATUS
STATUS:     .word 0             // 0 = ok, else a bad opcode * 2 - 0x20 (0x100 | opcode), or the w0 of an ignored CALL / RET / VTX
    .global VTXCOUNT
VTXCOUNT:   .word 0             // vertices transformed (stats)
    .global TRICOUNT
TRICOUNT:   .word 0             // triangles emitted to the RDP (stats)

    .org 0x040
    .global MTX
MTX:                            // current matrix (identity by default)
    .half 1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  0, 0, 0, 1
    .half 0, 0, 0, 0,  0, 0, 0, 0,  0, 0, 0, 0,  0, 0, 0, 0

    .org 0x080
