// kgfx piece file (src/rsp/kgfx/PIECES): CULL: bounding-volume cull command.
// Included from core.S.
cmd_cull:
    beqz    w1, cmd_next                // empty mask: nothing to test
    li      cflags, CLIPFLAGS
    lqv     vcf0[0], 0x00(cflags)
    srl     mask1, w1, 8
    lqv     vcf1[0], 0x10(cflags)
    srl     mask2, w1, 16
    lqv     vcf2[0], 0x20(cflags)
    srl     mask3, w1, 24
    lqv     vcf3[0], 0x30(cflags)
    andi    mask0, w1, 0xFF
    ctc2    mask0, vcc
    andi    mask1, mask1, 0xFF
    vmrg    vcf0, vcf0, vconst[7]
    ctc2    mask1, vcc
    andi    mask2, mask2, 0xFF
    vmrg    vcf1, vcf1, vconst[7]
    ctc2    mask2, vcc
    vmrg    vcf2, vcf2, vconst[7]
    ctc2    mask3, vcc
    vmrg    vcf3, vcf3, vconst[7]
    vand    vcf0, vcf0, vcf1
    sll     skipto, w0, 8
    vand    vcf2, vcf2, vcf3
    srl     skipto, skipto, 5           // bytes to skip
    // The AND tree is one long dependency chain: its stalls fetch and decode the next
    // command (speculatively: past the buffered chunk the words are garbage and unused)
    lw      w0, 0(cmdcur)
    lw      w1, 4(cmdcur)
    vand    vcf0, vcf0, vcf2
    srl     opofs, w0, 23
    andi    opofs, opofs, 0x1FE         // opcode * 2
    lhu     handler, cmd_table - 0x20(opofs)
    vand    vcf0, vcf0, vcf0[1q]
    addiu   opofs, opofs, -0x20
    sltiu   nextok, opofs, 32
    xor     havecmd, cmdcur, cmdend
    vand    vcf0, vcf0, vcf0[2h]
    sltu    havecmd, $zero, havecmd     // a command is buffered
    and     nextok, nextok, havecmd     // ... and its opcode is valid
    addu    skipto, cmdcur, skipto      // skip target
    vand    vcf0, vcf0, vcf0[4]
    mfc2    cflags, vcf0[0]
    andi    cflags, cflags, CLIP_REJECT
    beqz    nextok, cull_redo           // refill or bad opcode
    sltu    havecmd, cmdend, skipto
    bnez    cflags, cull_skip
    addiu   cmdcur, cmdcur, 8           // (cull_skip restarts from skipto)
    jr      handler                     // no common plane: dispatch the next command
    nop
cull_redo:
    beqz    cflags, cmd_next            // the normal path reloads
    nop
cull_skip:
    beqz    havecmd, cmd_next           // target inside the buffered chunk
    move    cmdcur, skipto
    subu    cflags, skipto, cmdend
    addu    cmdptr, cmdptr, cflags      // past it: fetch from the target
