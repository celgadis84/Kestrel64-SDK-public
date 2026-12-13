// kgfx piece file (src/rsp/kgfx/PIECES): GBIRAW (in the GBI overlay) / RAWRES (resident in
// cmd_viewport). GBI op 9: w0 bits 7..0 = bytes - 1 of raw RDP commands held in the list
// slots right after this one (a texture rectangle: 2 slots), w1 = bytes of further slots to
// skip unsent (padding, a multiple of 8). The commands are DMAed from the list into the
// output like an RDP block (cmd_rdp: same ordering and room rules) and the fetch skips them
// and the padding. Their RDRAM address is the fetch pointer minus what is still buffered (as
// CALL's return address), so the CPU writes no RDP block and no address.
raw_rdp:
    andi    w0, w0, 0xFF                // bytes - 1 (bit 8 clear: no SYNC_FULL)
    addiu   $t1, w0, 1
    addu    $t2, $t1, w1                // bytes the fetch skips
    subu    $t3, cmdend, cmdcur         // bytes still buffered
    subu    w1, cmdptr, $t3             // RDRAM address of the next slot
    sltu    $t3, $t3, $t2
    beqz    $t3, cmd_rdp
    addu    cmdcur, cmdcur, $t2         // all buffered: the fetch goes on past them
    addu    cmdptr, w1, $t2             // not all: refetch from past them
    j       cmd_rdp
    move    cmdcur, cmdend
