// Derived from libdragon (https://github.com/DragonMinded/libdragon), Unlicense.
// Original: src/compress/lz4_dec_fast.S (Giovanni Bajo). Change for kestrel64-sdk: registers by number
// (o64 names -> n32: there $t0-$t3 and $t4-$t7 are the same registers).
//
// u32 decompress_lz4_full_fast(const void *in, u32 in_size, void *out): raw LZ4 block, mem to mem.
// May write up to 8 bytes past the output. `in` in KSEG0 and a PI DMA running into it: the decoder
// polls the PI and never reads past what has landed ("racing" the DMA). In place: see src/rt/pack.c.

##############################################
#  LZ4 - Fast decompressor in assembly
#
# Authors: Giovanni Bajo <giovannibajo@gmail.com>
##############################################

# NOTE: to optimize for speed, this decompressor can write up to 8 bytes
# after the end of the output buffer. The outut buffer must have been sized
# accordingly to accomodate for this.

#define DMA_RACE_MARGIN     16
#define PI_STATUS           0xFFFFFFFFA4600010  // sign-extended: n32 gas zero-extends 0xA4600010
#define PI_DRAM_ADDR        0xFFFFFFFFA4600000

#define MINMATCH    4

#define inbuf       $a0
#define inbuf_end   $a1
#define outbuf      $a2

#define match_off   $13
#define match_len   $14
#define token       $15
#define dma_ptr     $24
#define outbuf_orig $v1

#define ra3         $12
#define ra2         $a3

    .section .text.decompress_lz4_full_fast
	.p2align 5
    .globl decompress_lz4_full_fast 
    .set at
    .set noreorder

decompress_lz4_full_fast:
    add $a1, $a0                                # calculate end of input buffer
    move ra3, $ra
    move outbuf_orig, outbuf
    lui dma_ptr, 0x8000                         # initialize dma_ptr to force a first check

.Lloop:
    sub $8, inbuf, dma_ptr                     # check if we need to wait for dma
    bgezal $8, .Lwaitdma                       # if inbuf >= dma_ptr, wait for dma
     nop
    lbu token, 0(inbuf)                         # read token byte
    addiu inbuf, 1
    srl match_len, token, 4                     # extract literal length
    beqz match_len, .Lmatches                   # if literal length is 0, jump to matches
     addiu $8, match_len, -0xF                 # check if literal length is 15
    bgezal $8, .Lread_match_len                # if literal length is 15, read more
     nop
    move $v0, inbuf                            # store start of literals into $v0
    add inbuf, match_len                        # advance inbuf to end of literals
    sub $8, inbuf, dma_ptr                     # check if all the literals have been DMA'd
    bgezal $8, .Lwaitdma                       # if not, wait for DMA
     nop
.Lcopy_lit:
    ldl $8, 0($v0)                             # load 8 bytes of literals
    ldr $8, 7($v0)
    addiu $v0, 8
    sdl $8, 0(outbuf)                          # store 8 bytes of literals
    sdr $8, 7(outbuf)
    addiu match_len, -8
    bgez match_len, .Lcopy_lit                  # check if we went past the end of literals
     addiu outbuf, 8
    addu outbuf, match_len                      # adjust outbuf to roll back extra copied bytes

.Lmatches:
    bge inbuf, inbuf_end, .Lend                 # check if we went past the end of the input
     andi match_len, token, 0xF                 # extract match length    
    lbu match_off, 1(inbuf)                     # read 16-bit match offset (little endian)
    lbu $8, 0(inbuf)
    addiu inbuf, 2
    sll match_off, 8
    or match_off, $8
    
    addiu $8, match_len, -0xF                  # check if match length is 15
    bgezal $8, .Lread_match_len                # if match length is 15, read more
     addiu match_len, MINMATCH                  # add implicit MINMATCH to match length

.Lmatch:
    blt match_off, 8, .Lmatch1_loop_check       # if offset < 8, we can't do 8-byte copies
     sub $v0, outbuf, match_off                 # calculate start of match
.Lmatch8_loop:                                  # 8-byte copy loop (safe for offset >= 8,
                                                # even if match_len > offset: each chunk
                                                # only reads bytes already written)
    ldl $8, 0($v0)                             # load 8 bytes
    ldr $8, 7($v0)
    addiu $v0, 8
    sdl $8, 0(outbuf)                          # store 8 bytes
    sdr $8, 7(outbuf)
    addiu match_len, -8
    bgtz match_len, .Lmatch8_loop               # check we went past match_len
     addiu outbuf, 8
    b .Lloop                                    # jump to main loop
     addu outbuf, match_len                     # adjust pointer remove extra bytes

.Lmatch1_memset:                                # prepare memset loop (value in t0)
    dsll $9, $8, 8                            # duplicate the LSB into all bytes
    or $8, $9
    dsll $9, $8, 16
    or $8, $9
    dsll $9, $8, 32
    or $8, $9
.Lmatch1_memset_loop:                           # memset loop
    sdl $8, 0(outbuf)                          # store 8 bytes
    sdr $8, 7(outbuf)                           
    addiu match_len, -8                         # adjust match_len
    bgtz match_len, .Lmatch1_memset_loop        # check we went past match_len
     addiu outbuf, 8
    b .Lloop                                    # jump to main loop
     addu outbuf, match_len                     # adjust pointer remove extra bytes

.Lmatch1_loop_check:                            # 1-byte copy loop
    beq match_off, 1, .Lmatch1_memset           # if match_off is 1, it's a memset
.Lmatch1_loop:                                  # 1-byte copy loop
    lbu $8, 0($v0)                             # load 1 byte
    addiu $v0, 1
    sb $8, 0(outbuf)                           # store 1 byte
    addiu match_len, -1
    bgtz match_len, .Lmatch1_loop               # check we went past match_len
     addiu outbuf, 1
    b .Lloop                                    # jump to main loop
     nop

.Lend:
    jr ra3
     sub $v0, outbuf, outbuf_orig               # return number of bytes written

.Lread_match_len:                               # read extended match length
    move ra2, $ra
.Lread_match_len_loop:
    sub $8, inbuf, dma_ptr                     # check if we need to wait for dma
    bgezal $8, .Lwaitdma                       # if inbuf >= dma_ptr, wait for dma
     nop
    lbu $8, 0(inbuf)                           # read 1 byte
    addiu inbuf, 1
    beq $8, 0xFF, .Lread_match_len_loop        # if byte is 0xFF, continue reading
     add match_len, $8                         # add to match_len
    jr ra2
     nop

.Lwaitdma:
    li $9, 0x80000000 - DMA_RACE_MARGIN
.Lwaitdma_loop:
    lw $8, (PI_STATUS)
    andi $8, 1
    beqz $8, .Lwaitdma_end
     li dma_ptr, -1
    lw dma_ptr, (PI_DRAM_ADDR)
    andi $8, dma_ptr, 0xF
    xor dma_ptr, $8
    addu dma_ptr, $9
    ble dma_ptr, inbuf, .Lwaitdma_loop
     nop
.Lwaitdma_end:
    jr $ra
     nop
