# kestrel64-sdk — CPU entry point.
#
# Contract with IPL3 (libdragon ipl3_compat, same as the retail IPL3): the first 1 MiB of
# ROM after offset 0x1000 has been copied to the header entry point (0x80000400), caches
# are initialised, RDRAM is up, and boot info sits at 0x80000300.
#
# We: set up the stack and COP0/COP1 state, pull in anything that did not fit in the 1 MiB
# boot copy, clear BSS, install the exception vectors and jump to main().

    .set noreorder
    .set noat
    .set mips3

    .section .text.boot, "ax", @progbits
    .global _start
    .weak   k64_logo_play
    .type   _start, @function
_start:
    lui     $sp, %hi(__stack_top)
    addiu   $sp, $sp, %lo(__stack_top)

    # Status: CU1 (bit 29) + FR (bit 26, n32 wants 32 x 64-bit FPRs). IE=0, EXL=0, ERL=0,
    # BEV=0 (vectors in RDRAM), 32-bit kernel addressing (KX=0).
    lui     $t0, 0x2400
    mtc0    $t0, $12
    nop
    # FCSR: FS (flush denormals to zero -> no unimplemented-operation traps), RN, no enables.
    lui     $t0, 0x0100
    ctc1    $t0, $31

#ifdef K64_REBOOT
    /* ---- second pass through the IPL3 with the video off ----
       A flashcart menu starts a ROM with the VI still running (older N64FlashcartMenu only blanks it): its H sync keeps
       the RDRAM refresh going while the IPL3 resets the chips and calibrates their current, and now and then the calibration
       comes out bad: the RDRAM stops answering and the VI repeats its last burst (vertical stripes, 64 bytes apart). So the first
       pass stops everything, puts the RDRAM interface back in its power-on state and runs the IPL3 of the cartridge again.
       The pass is marked in the word the IPL3 stores at 0x80000314 (s7, PIF version): bit 7. The code that runs while the
       RDRAM is off lives in IMEM. */
    lui     $t0, 0xA000
    lw      $t1, 0x314($t0)
    andi    $t2, $t1, 0x80
    beqz    $t2, 7f
    nop
    andi    $t1, $t1, 0x7F                  # second pass: clear the mark and boot
    b       8f
    sw      $t1, 0x314($t0)
7:
    lw      $s3, 0x304($t0)                 # what the IPL3 takes from the IPL2: rom, tv, reset type, version
    lw      $s4, 0x300($t0)
    move    $s5, $zero                      # cold boot
    ori     $s7, $t1, 0x80
    li      $s6, 0x3F                       # CIC 6102 seed
    lui     $t0, 0xA404
    li      $t2, 0xAE                       # SP: halt, clear broke / interrupt / single step
    sw      $t2, 0x10($t0)
    lui     $t3, 0xA440                     # VI: control first, then every register (H sync above all)
    li      $t1, 0
1:  addu    $t2, $t3, $t1
    sw      $zero, 0($t2)
    addiu   $t1, $t1, 4
    li      $t2, 0x38
    bne     $t1, $t2, 1b
    nop
    li      $t2, 0x3FF                      # no vertical interrupt
    sw      $t2, 0x0C($t3)
    lui     $t3, 0xA450                     # AI off
    sw      $zero, 0x00($t3)
    sw      $zero, 0x04($t3)
    lui     $t3, 0xA460                     # PI idle
1:  lw      $t2, 0x10($t3)
    andi    $t2, $t2, 3
    bnez    $t2, 1b
    nop
    /* IPL3 of the cartridge -> DMEM 0x40.. ; stub -> IMEM */
    lui     $t0, 0xB000
    lui     $t1, 0xA400
    li      $t2, 0x40
1:  addu    $t3, $t0, $t2
    lw      $at, 0($t3)
    addu    $t3, $t1, $t2
    sw      $at, 0($t3)
    addiu   $t2, $t2, 4
    li      $at, 0x1000
    bne     $t2, $at, 1b
    nop
    lui     $t0, %hi(k64_reboot_stub)
    addiu   $t0, $t0, %lo(k64_reboot_stub)
    lui     $t1, 0xA400
    ori     $t1, $t1, 0x1000
    li      $t2, (k64_reboot_stub_end - k64_reboot_stub)
1:  lw      $at, 0($t0)
    sw      $at, 0($t1)
    addiu   $t2, $t2, -4
    addiu   $t0, $t0, 4
    bnez    $t2, 1b
    addiu   $t1, $t1, 4
    lui     $t1, 0xA400
    ori     $t1, $t1, 0x1000
    jr      $t1
    nop
k64_reboot_stub:                            # runs in IMEM, uncached: no RDRAM access from here on
    lui     $t0, 0xA470
    sw      $zero, 0x10($t0)                # RI_REFRESH
    sw      $zero, 0x0C($t0)                # RI_SELECT = 0: the IPL3 does the full init + calibration
    li      $t2, 0x8000                     # ~1 ms for the chips to settle
1:  bnez    $t2, 1b
    addiu   $t2, $t2, -1
    lui     $t1, 0xA400
    ori     $sp, $t1, 0x1FF0
    ori     $t3, $t1, 0x0040
    ori     $ra, $t1, 0x1550
    jr      $t3
    nop
k64_reboot_stub_end:
8:
#endif
#ifdef K64_BOOTDIAG                      /* first instructions: before the waits on the RSP the menu left */
    jal     k64_bootdiag
    li      $a0, 0xF801
#endif
    # ---- before touching RDRAM: halt an RSP the previous program (flashcart menu, soft reset) left running, so it
    # cannot DMA over the image being loaded, and blank the VI (it may still scan the old program's framebuffer, which
    # the load overwrites: garbage stripes on screen until our display init). k64_runtime_init quiesces the rest.
    lui     $t0, 0xA404
    li      $t2, 0xAE                       # SP_STATUS: SET_HALT | CLR_BROKE | CLR_INTR | CLR_SSTEP | CLR_INTR_BREAK
    sw      $t2, 0x10($t0)
1:  lw      $t2, 0x18($t0)                  # SP_DMA_BUSY: a DMA the old program queued must not land in the new image
    andi    $t2, $t2, 1
    bnez    $t2, 1b
    nop
    lui     $t0, 0xA440
    sw      $zero, 0x24($t0)                # VI_H_VIDEO = 0: no fetch, no picture. Not VI_CTRL = 0: the VI can hang when it
                                            # is switched off in the middle of a frame (vi.c k64_display_init)
#ifdef K64_BOOTDIAG                      /* whole screen in one colour per boot stage (k64_bootdiag, hardware hangs) */
    jal     k64_bootdiag
    li      $a0, 0xFBC1
#endif
    # ---- load the part of the image beyond the 1 MiB boot copy (if any) -------------
    lui     $t0, %hi(__boot_copy_end)       # RAM address where the IPL3 copy stopped
    addiu   $t0, $t0, %lo(__boot_copy_end)
    lui     $t1, %hi(__load_end)            # RAM end of everything that must be resident
    addiu   $t1, $t1, %lo(__load_end)
    sltu    $t2, $t0, $t1
    beqz    $t2, 2f
    nop
    # PI DMA: cart (__boot_copy_end - 0x80000400 + 0x10001000) -> RDRAM phys
    lui     $t3, 0xA460                     # PI base
1:  lw      $t2, 0x10($t3)                  # wait PI idle
    andi    $t2, $t2, 3
    bnez    $t2, 1b
    nop
    lui     $t2, 0x1FFF
    ori     $t2, $t2, 0xFFFF
    and     $t2, $t0, $t2                   # phys dst
    sw      $t2, 0x00($t3)                  # PI_DRAM_ADDR
    lui     $t2, %hi(0x10001000 - 0x80000400)
    addiu   $t2, $t2, %lo(0x10001000 - 0x80000400)
    addu    $t2, $t2, $t0
    sw      $t2, 0x04($t3)                  # PI_CART_ADDR
    subu    $t2, $t1, $t0
    addiu   $t2, $t2, -1
    sw      $t2, 0x0C($t3)                  # PI_WR_LEN (cart -> RDRAM)
1:  lw      $t2, 0x10($t3)
    andi    $t2, $t2, 3
    bnez    $t2, 1b
    nop
    # Lines of that range may be cached from the IPL3 copy loop: drop them.
    move    $t2, $t0
1:  cache   0x11, 0($t2)                    # D hit invalidate
    cache   0x10, 0($t2)                    # I hit invalidate
    addiu   $t2, $t2, 16
    sltu    $at, $t2, $t1
    bnez    $at, 1b
    nop
2:
#ifdef K64_BOOTDIAG                      /* whole screen in one colour per boot stage (k64_bootdiag, hardware hangs) */
    jal     k64_bootdiag
    li      $a0, 0xFFC1
#endif
    # ---- clear BSS (8-byte aligned by the linker script) -----------------------------
    lui     $t0, %hi(__bss_start)
    addiu   $t0, $t0, %lo(__bss_start)
    lui     $t1, %hi(__bss_end)
    addiu   $t1, $t1, %lo(__bss_end)
    beq     $t0, $t1, 2f
    nop
1:  sd      $zero, 0($t0)
    addiu   $t0, $t0, 8
    sltu    $at, $t0, $t1
    bnez    $at, 1b
    nop
2:
    jal     k64_runtime_init
    nop
#ifdef K64_BOOTDIAG                      /* whole screen in one colour per boot stage (k64_bootdiag, hardware hangs) */
    jal     k64_bootdiag
    li      $a0, 0x07C1
#endif
    lui     $t0, %hi(k64_logo_play)          # boot logo, when linked (k64_add_rom)
    addiu   $t0, $t0, %lo(k64_logo_play)
    beqz    $t0, 4f
    nop
    jalr    $t0
    nop
4:
    jal     main
    nop
    jal     k64_exit
    move    $a0, $v0
3:  b       3b
    nop
    .size _start, . - _start

# ---- exception vector stub (copied to 0x80000000/080/100/180 by k64_runtime_init) ----
    .section .text.vec, "ax", @progbits
    .global k64_vector_stub
    .global k64_vector_stub_end
# Each vector slot is 0x80 bytes and branches cannot reach the handler, so the stub loads its
# full address into k0 (the register the ABI leaves to exception code) and jumps.
k64_vector_stub:
    lui     $k0, %hi(k64_exception_entry)
    addiu   $k0, $k0, %lo(k64_exception_entry)
    jr      $k0
    nop
k64_vector_stub_end:

# ---- general exception entry ------------------------------------------------------------
# Interrupts go to the thread switch when the thread module runs (k64/thread.h), else to
# k64_vi_isr (the only interrupt enabled without threads). Syscalls only happen with the
# thread module. Anything else is a fault: the context is frozen into k64_exc_frame and
# k64_crash() never returns.
    .section .text.exc, "ax", @progbits
    .global k64_exception_entry
k64_exception_entry:
    mfc0    $k0, $13            # Cause
    andi    $k0, $k0, 0x7C      # ExcCode << 2
    beqz    $k0, k64_irq_entry  # 0: interrupt
    addiu   $k0, $k0, -(8 << 2)
    beqz    $k0, k64_thread_sys # 8: syscall
    nop
    addiu   $k1, $k0, -((15 - 8) << 2)
    beqz    $k1, k64_fpe_entry  # 15: floating point (NaN operand -> emulated, see below)
    nop
    # 2/3: TLB miss on load / fetch / store -> the pager (k64/vm.h) when it is linked in;
    # 1: TLB modification (store to a page mapped read-only) -> the pager's dirty tracking
    addiu   $k0, $k0, (8 - 1) << 2
    beqz    $k0, 1f
    addiu   $k0, $k0, -(1 << 2)
    sltiu   $k0, $k0, 8
    beqz    $k0, k64_exc_fault
    lui     $k1, %hi(k64_vm_refill)
    addiu   $k1, $k1, %lo(k64_vm_refill)
    beqz    $k1, k64_exc_fault
    nop
    jr      $k1
    nop
1:  lui     $k1, %hi(k64_vm_mod)
    addiu   $k1, $k1, %lo(k64_vm_mod)
    beqz    $k1, k64_exc_fault
    nop
    jr      $k1
    nop
    .weak   k64_vm_refill
    .weak   k64_vm_mod

# ---- FPU "unimplemented operation" ---------------------------------------------------------
# With FS set (no denormal traps) and no enables, the VR4300 still traps when an operand is a
# NaN (or the result of a conversion does not fit): the E cause bit, which cannot be masked.
# Code written for FPUs that never trap (x87 / SSE in ported PC code, which carries NaNs
# through) would crash. The instruction is emulated as those FPUs answer: a quiet NaN in the
# destination format (MIPS legacy encoding), the integer "indefinite" 0x80000000.. for
# conversions to W / L, false for compares. Then the causes are cleared and the instruction
# skipped; in a delay slot, the branch before it is evaluated (GPRs read through a table) and
# EPC set to its target or past the slot. Anything else is a fault.
# K64_DAZ sh: FPR number (insn >> sh) & 31 of the S / D instruction in $9: if it holds a
# subnormal, write back its sign alone (signed zero) and set $8. Uses $10, $11, $k0, $k1.
    .macro K64_DAZ sh
    srl     $10, $9, \sh
    andi    $10, $10, 31
    sll     $10, $10, 3
    lui     $k0, %hi(.Lfpr_rd)
    addiu   $k0, $k0, %lo(.Lfpr_rd)
    addu    $k0, $k0, $10
    lui     $k1, %hi(.Ldr\@)
    jr      $k0
    addiu   $k1, $k1, %lo(.Ldr\@)
.Ldr\@:
    srl     $k0, $9, 21
    andi    $k0, $k0, 1
    bnez    $k0, .Ldd\@         # fmt D
    nop
    sll     $k0, $11, 1         # S: |x| (low word)
    srl     $k0, $k0, 1
    beqz    $k0, .Ldn\@
    lui     $k1, 0x0080
    sltu    $k0, $k0, $k1
    beqz    $k0, .Ldn\@         # normal, inf or NaN
    nop
    lui     $k0, 0x8000         # keep the sign (bit 31) and the upper word
    b       .Ldw\@
    and     $11, $11, $k0
.Ldd\@:
    dsll    $k0, $11, 1         # D: |x| << 1
    beqz    $k0, .Ldn\@
    dsrl32  $k1, $k0, 21        # exponent
    bnez    $k1, .Ldn\@
    ori     $k0, $zero, 1
    dsll32  $k0, $k0, 31
    and     $11, $11, $k0
.Ldw\@:
    ori     $8, $8, 1
    lui     $k0, %hi(.Lfpr_wr)
    addiu   $k0, $k0, %lo(.Lfpr_wr)
    addu    $k0, $k0, $10
    lui     $k1, %hi(.Ldn\@)
    jr      $k0
    addiu   $k1, $k1, %lo(.Ldn\@)
.Ldn\@:
    .endm
k64_fpe_entry:
    lui     $k1, %hi(k64_fpe_save)
    addiu   $k1, $k1, %lo(k64_fpe_save)
    sd      $8, 0($k1)
    sd      $9, 8($k1)
    sd      $10, 16($k1)
    sd      $11, 24($k1)
    cfc1    $9, $31
    srl     $10, $9, 17         # E: unimplemented operation
    andi    $10, $10, 1
    beqz    $10, 9f
    mfc0    $k0, $13            # Cause
    mfc0    $8, $14
    bltz    $k0, 1f             # BD: the instruction sits in the delay slot of the one at EPC
    nop
    b       12f
    nop
1:  addiu   $8, $8, 4
12: lw      $9, 0($8)           # the instruction
    srl     $10, $9, 26
    addiu   $10, $10, -0x11     # COP1
    bnez    $10, 9f
    andi    $10, $9, 63         # funct
    # Subnormal operands (S / D): the VR4300 traps on them even with FS set. x87 / SSE code
    # expects them to be used as values; flushing them to signed zero (DAZ) and running the
    # instruction again gives the result FS gives for a subnormal result, instead of a NaN that
    # would spread through the program (camera positions, matrices...).
    srl     $11, $9, 21
    andi    $11, $11, 31
    addiu   $11, $11, -16
    sltiu   $11, $11, 2
    beqz    $11, 59f            # not S / D
    move    $8, $zero           # set if an operand was flushed
    K64_DAZ 11                  # fs
    andi    $11, $9, 63
    sltiu   $k0, $11, 4
    bnez    $k0, 52f            # add sub mul div: ft too
    sltiu   $k0, $11, 0x30
    bnez    $k0, 53f
    nop
52: K64_DAZ 16                  # ft (also c.cond)
53: beqz    $8, 59f
    nop
    cfc1    $11, $31            # clear the causes, run it again (EPC unchanged)
    lui     $10, 0xfffc
    ori     $10, $10, 0x0fff
    and     $11, $11, $10
    ctc1    $11, $31
    lui     $k1, %hi(k64_fpe_daz)
    addiu   $k1, $k1, %lo(k64_fpe_daz)
    lw      $k0, 0($k1)
    addiu   $k0, $k0, 1
    sw      $k0, 0($k1)
    lui     $k1, %hi(k64_fpe_save)
    addiu   $k1, $k1, %lo(k64_fpe_save)
    ld      $8, 0($k1)
    ld      $9, 8($k1)
    ld      $10, 16($k1)
    ld      $11, 24($k1)
    nop
    eret
59: andi    $10, $9, 63         # funct
    sltiu   $11, $10, 0x30
    bnez    $11, 1f
    nop
    cfc1    $11, $31            # c.cond: unordered -> condition false
    lui     $10, 0x0080
    nor     $10, $10, $zero
    b       8f
    and     $11, $11, $10
1:  srl     $11, $9, 21
    andi    $11, $11, 31        # fmt: 16 S, 17 D, 20 W, 21 L
    addiu   $k0, $10, -0x20
    beqz    $k0, 2f             # cvt.s
    addiu   $k0, $10, -0x21
    beqz    $k0, 3f             # cvt.d
    addiu   $k0, $10, -0x24
    beqz    $k0, 4f             # cvt.w
    addiu   $k0, $10, -0x25
    beqz    $k0, 5f             # cvt.l
    sltiu   $k0, $10, 8
    bnez    $k0, 6f             # add sub mul div sqrt abs mov neg: format of the operands
    sltiu   $k0, $10, 0x0c
    bnez    $k0, 5f             # round / trunc / ceil / floor .l
    nop
    b       4f                  # ... .w
    nop
6:  addiu   $k0, $11, -17
    bnez    $k0, 2f
    nop
3:  lui     $10, 0x7ff7         # double quiet NaN 0x7ff7ffffffffffff
    ori     $10, $10, 0xffff
    dsll32  $10, $10, 0
    addiu   $k0, $zero, -1
    dsrl32  $k0, $k0, 0
    b       7f
    or      $10, $10, $k0
2:  lui     $10, 0x7fbf         # single quiet NaN 0x7fbfffff
    b       7f
    ori     $10, $10, 0xffff
5:  lui     $10, 0x8000         # long indefinite
    b       7f
    dsll32  $10, $10, 0
4:  lui     $10, 0x8000         # word indefinite
7:  srl     $11, $9, 6
    andi    $11, $11, 31        # fd
    sll     $11, $11, 3
    lui     $k0, %hi(10f)
    addiu   $k0, $k0, %lo(10f)
    addu    $k0, $k0, $11
    jr      $k0
    nop
10:
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    b       11f
    dmtc1   $10, $f\n
    .endr
11: cfc1    $11, $31
8:  lui     $10, 0xfffc         # clear the cause bits (17..12)
    ori     $10, $10, 0x0fff
    and     $11, $11, $10
    ctc1    $11, $31
    mfc0    $k0, $13
    bltz    $k0, 20f
    mfc0    $8, $14
    b       30f
    addiu   $8, $8, 4           # next instruction
    # Delay slot: the branch at EPC is resolved here ($8 = its address, $10 = taken).
20: lw      $9, 0($8)           # the branch
    srl     $10, $9, 26
    beqz    $10, 21f            # SPECIAL: jr / jalr
    addiu   $k0, $10, -1
    beqz    $k0, 22f            # REGIMM: bltz bgez (+likely, +al)
    addiu   $k0, $10, -2
    beqz    $k0, 23f            # j
    addiu   $k0, $10, -3
    beqz    $k0, 24f            # jal
    addiu   $k0, $10, -0x11
    beqz    $k0, 25f            # bc1f / bc1t (+likely)
    andi    $k0, $10, 0x2C
    xori    $k0, $k0, 4
    bnez    $k0, 9f             # not beq bne blez bgtz (+likely)
    srl     $11, $9, 21
    andi    $11, $11, 31        # rs
    lui     $k1, %hi(26f)
    b       40f
    addiu   $k1, $k1, %lo(26f)
26: sd      $10, 32($k0)        # rs value ($k0 = k64_fpe_save after the read)
    srl     $11, $9, 16
    andi    $11, $11, 31        # rt
    lui     $k1, %hi(27f)
    b       40f
    addiu   $k1, $k1, %lo(27f)
27: ld      $11, 32($k0)        # $11 = rs, $10 = rt
    srl     $k0, $9, 26
    andi    $k0, $k0, 3         # 0 beq, 1 bne, 2 blez, 3 bgtz
    beqz    $k0, 1f
    addiu   $k0, $k0, -1
    beqz    $k0, 2f
    addiu   $k0, $k0, -1
    beqz    $k0, 3f
    nop
    b       28f
    slt     $10, $zero, $11     # bgtz
1:  xor     $10, $11, $10
    b       28f
    sltiu   $10, $10, 1         # beq
2:  xor     $10, $11, $10
    b       28f
    sltu    $10, $zero, $10     # bne
3:  b       28f
    slti    $10, $11, 1         # blez
22: srl     $11, $9, 21
    andi    $11, $11, 31
    lui     $k1, %hi(29f)
    b       40f
    addiu   $k1, $k1, %lo(29f)
29: slt     $11, $10, $zero     # rs < 0
    srl     $k0, $9, 16
    andi    $k0, $k0, 1         # 1: bgez
    xor     $10, $11, $k0
    srl     $k0, $9, 20
    andi    $k0, $k0, 1         # al: link whether taken or not
    beqz    $k0, 28f
    nop
    b       28f
    addiu   $31, $8, 8
24: addiu   $31, $8, 8          # jal
23: sll     $10, $9, 6          # j: the 26-bit index << 2, in the delay slot's 256 MB region
    srl     $10, $10, 4
    addiu   $11, $8, 4
    lui     $k0, 0xF000
    and     $11, $11, $k0
    b       30f
    or      $8, $11, $10
25: cfc1    $11, $31
    srl     $11, $11, 23
    andi    $11, $11, 1         # C
    srl     $k0, $9, 16
    andi    $k0, $k0, 1         # 1: bc1t
    xor     $10, $11, $k0
    b       28f
    xori    $10, $10, 1
21: andi    $k0, $9, 0x3E
    xori    $k0, $k0, 8
    bnez    $k0, 9f             # not jr / jalr
    srl     $11, $9, 21
    andi    $11, $11, 31
    lui     $k1, %hi(31f)
    b       40f
    addiu   $k1, $k1, %lo(31f)
31: andi    $k0, $9, 1
    beqz    $k0, 32f            # jr
    srl     $k0, $9, 11
    andi    $k0, $k0, 31
    xori    $k0, $k0, 31
    bnez    $k0, 9f             # jalr to a register other than ra: not handled
    nop
    addiu   $31, $8, 8
32: b       30f
    move    $8, $10
28: beqz    $10, 30f            # taken: EPC + 4 + offset, else past the delay slot
    addiu   $8, $8, 8
    sll     $11, $9, 16
    sra     $11, $11, 14
    addu    $8, $8, $11
    addiu   $8, $8, -4
30: mtc0    $8, $14
    lui     $k1, %hi(k64_fpe_save)
    addiu   $k1, $k1, %lo(k64_fpe_save)
    lw      $k0, 40($k1)        # k64_fpe_count
    addiu   $k0, $k0, 1
    sw      $k0, 40($k1)
    sw      $8, 44($k1)         # where it resumes
    ld      $8, 0($k1)
    ld      $9, 8($k1)
    ld      $10, 16($k1)
    ld      $11, 24($k1)
    nop
    eret
    # $10 = GPR number $11 of the interrupted code, back to $k1 with $k0 = k64_fpe_save
    # ($8..$11 come from the save area, $k0 / $k1 read as 0).
40: sll     $k0, $11, 3
    lui     $10, %hi(41f)
    addiu   $10, $10, %lo(41f)
    addu    $10, $10, $k0
    lui     $k0, %hi(k64_fpe_save)
    jr      $10
    addiu   $k0, $k0, %lo(k64_fpe_save)
41:
    .irp n, 0,1,2,3,4,5,6,7
    jr      $k1
    or      $10, $\n, $zero
    .endr
    .irp n, 0,8,16,24
    jr      $k1
    ld      $10, \n($k0)
    .endr
    .irp n, 12,13,14,15,16,17,18,19,20,21,22,23,24,25
    jr      $k1
    or      $10, $\n, $zero
    .endr
    .irp n, 26,27
    jr      $k1
    or      $10, $zero, $zero
    .endr
    .irp n, 28,29,30,31
    jr      $k1
    or      $10, $\n, $zero
    .endr
    # $11 = FPR (offset $10 / 8) read or written, back to $k1 (K64_DAZ).
.Lfpr_rd:
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    jr      $k1
    dmfc1   $11, $f\n
    .endr
.Lfpr_wr:
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    jr      $k1
    dmtc1   $11, $f\n
    .endr
9:  lui     $k1, %hi(k64_fpe_save)
    addiu   $k1, $k1, %lo(k64_fpe_save)
    ld      $8, 0($k1)
    ld      $9, 8($k1)
    ld      $10, 16($k1)
    j       k64_exc_fault
    ld      $11, 24($k1)
    .pushsection .bss
    .balign 8
k64_fpe_save:
    .space  40                  # $8..$11, then a branch operand
    .global k64_fpe_count
k64_fpe_count:                  # instructions emulated so far, then the last resume address
    .space  8
    .global k64_fpe_daz
k64_fpe_daz:                    # traps on a subnormal operand, flushed to zero and run again
    .space  8
    .popsection

    .global k64_exc_fault
k64_exc_fault:
    # k64_exc_frame_t layout: gpr[n] at n * 8 (zero, k0, k1 skipped), then hi, lo, EPC, Status,
    # Cause, BadVAddr, FCSR. t0 is reused as scratch only after its own value is stored.
    lui     $k0, %hi(k64_exc_frame)
    addiu   $k0, $k0, %lo(k64_exc_frame)
    sd      $1,   8($k0)
    sd      $2,  16($k0)
    sd      $3,  24($k0)
    sd      $4,  32($k0)
    sd      $5,  40($k0)
    sd      $6,  48($k0)
    sd      $7,  56($k0)
    sd      $8,  64($k0)
    sd      $9,  72($k0)
    sd      $10, 80($k0)
    sd      $11, 88($k0)
    sd      $12, 96($k0)
    sd      $13,104($k0)
    sd      $14,112($k0)
    sd      $15,120($k0)
    sd      $16,128($k0)
    sd      $17,136($k0)
    sd      $18,144($k0)
    sd      $19,152($k0)
    sd      $20,160($k0)
    sd      $21,168($k0)
    sd      $22,176($k0)
    sd      $23,184($k0)
    sd      $24,192($k0)
    sd      $25,200($k0)
    sd      $28,224($k0)
    sd      $29,232($k0)
    sd      $30,240($k0)
    sd      $31,248($k0)
    mfhi    $t0
    sd      $t0,256($k0)
    mflo    $t0
    sd      $t0,264($k0)
    mfc0    $t0, $14            # EPC
    sw      $t0,272($k0)
    mfc0    $t0, $12            # Status
    sw      $t0,276($k0)
    mfc0    $t0, $13            # Cause
    sw      $t0,280($k0)
    mfc0    $t0, $8             # BadVAddr
    sw      $t0,284($k0)
    cfc1    $t0, $31            # FCSR
    sw      $t0,288($k0)
    # leave exception level so C code runs normally; stay with interrupts off
    lui     $t0, 0x2400
    mtc0    $t0, $12
    nop
    # Own stack: the faulting sp may be the cause of the fault.
    lui     $sp, %hi(k64_crash_stack + 4096)
    addiu   $sp, $sp, %lo(k64_crash_stack + 4096)
    jal     k64_crash
    move    $a0, $k0
1:  b       1b
    nop

# ---- interrupts without the thread module ----------------------------------------------
# Two sources, k0/k1 only so no context save:
# - pre-NMI (reset button, k64_reset_watch): record Count in k64_reset_count (reset.c) and
#   mask IP4, which stays asserted until the NMI.
# - VI vblank, enabled by k64_display_init for interlaced modes: load the per-field
#   VI_ORIGIN / VI_V_BURST from k64_vi_field (vi.c).
    .weak   k64_vi_field
    .weak   k64_reset_count
k64_irq_entry:
    lui     $k0, %hi(k64_thread_cur)
    addiu   $k0, $k0, %lo(k64_thread_cur)
    beqz    $k0, k64_bare_irq   # thread module not linked
    nop
    lw      $k0, 0($k0)
    bnez    $k0, k64_thread_exc # threads running
    nop
k64_bare_irq:
    mfc0    $k0, $13            # Cause
    mfc0    $k1, $12            # Status
    and     $k0, $k0, $k1
    andi    $k0, $k0, 0x1000    # IP4 pending and enabled
    beqz    $k0, k64_vi_isr
    nop
    mfc0    $k0, $9             # Count
    ori     $k0, $k0, 1         # nonzero = pressed
    lui     $k1, %hi(k64_reset_count)
    sw      $k0, %lo(k64_reset_count)($k1)
    mfc0    $k0, $12
    addiu   $k1, $zero, -0x1001 # ~0x1000
    and     $k0, $k0, $k1
    mtc0    $k0, $12
    nop
    eret
k64_vi_isr:
    lui     $k1, 0xA440         # VI
    lw      $k0, 0x10($k1)      # V_CURRENT: bit 0 = field
    sw      $zero, 0x10($k1)    # ack
    andi    $k0, $k0, 1
    sll     $k0, $k0, 3         # field * 8
    lui     $k1, %hi(k64_vi_field + 16)
    sw      $k0, %lo(k64_vi_field + 16)($k1)   # two registers only: keep the one field read for the second lookup
    lui     $k1, %hi(k64_vi_field)
    addu    $k1, $k1, $k0
    lw      $k0, %lo(k64_vi_field)($k1)
    lui     $k1, 0xA440
    sw      $k0, 0x04($k1)      # VI_ORIGIN
    lui     $k1, %hi(k64_vi_field + 16)
    lw      $k0, %lo(k64_vi_field + 16)($k1)
    lui     $k1, %hi(k64_vi_field + 4)
    addu    $k1, $k1, $k0
    lw      $k0, %lo(k64_vi_field + 4)($k1)
    lui     $k1, 0xA440
    sw      $k0, 0x2C($k1)      # VI_V_BURST
    eret

# ---- thread switch (k64/thread.h) ----------------------------------------------------------
# Saves the running thread's context into k64_thread_cur (k64_thread_ctx_t at offset 0),
# runs k64_thread_dispatch(cause) on the kernel stack with EXL still set (interrupts off),
# then restores the thread it returns and erets into it. Status is restored with the
# kernel's current interrupt mask (k64_thread_im) in place of the saved one.
#
# An interrupt can land anywhere: full context. A syscall is a call to k64_thread_syscall,
# so only what the n32 ABI preserves across calls is saved (s0-s7, gp, sp, fp, ra,
# f20-f31, FCSR) and ctx.partial tells the restore to load just that.
# Weak: ROMs that never call k64_threads_init do not link the thread module (and never
# take an interrupt or syscall).
    .weak   k64_thread_cur
    .weak   k64_thread_im
    .weak   k64_thread_kstack
    .weak   k64_thread_dispatch
    .section .text.exc, "ax", @progbits
k64_thread_exc:
    lui     $k0, %hi(k64_thread_cur)
    lw      $k0, %lo(k64_thread_cur)($k0)
    # k64_thread_ctx_t: gpr[n] at n * 8, hi 256, lo 264, epc 272, sr 276, fcsr 280,
    # partial 284, fpr[n] at 288 + n * 8.
    sd      $1, 8($k0)
    sd      $2, 16($k0)
    sd      $3, 24($k0)
    sd      $4, 32($k0)
    sd      $5, 40($k0)
    sd      $6, 48($k0)
    sd      $7, 56($k0)
    sd      $8, 64($k0)
    sd      $9, 72($k0)
    sd      $10, 80($k0)
    sd      $11, 88($k0)
    sd      $12, 96($k0)
    sd      $13, 104($k0)
    sd      $14, 112($k0)
    sd      $15, 120($k0)
    sd      $16, 128($k0)
    sd      $17, 136($k0)
    sd      $18, 144($k0)
    sd      $19, 152($k0)
    sd      $20, 160($k0)
    sd      $21, 168($k0)
    sd      $22, 176($k0)
    sd      $23, 184($k0)
    sd      $24, 192($k0)
    sd      $25, 200($k0)
    sd      $28, 224($k0)
    sd      $29, 232($k0)
    sd      $30, 240($k0)
    sd      $31, 248($k0)
    mfhi    $t0
    sd      $t0, 256($k0)
    mflo    $t0
    sd      $t0, 264($k0)
    mfc0    $t0, $14            # EPC
    sw      $t0, 272($k0)
    sdc1    $f0, 288($k0)
    sdc1    $f1, 296($k0)
    sdc1    $f2, 304($k0)
    sdc1    $f3, 312($k0)
    sdc1    $f4, 320($k0)
    sdc1    $f5, 328($k0)
    sdc1    $f6, 336($k0)
    sdc1    $f7, 344($k0)
    sdc1    $f8, 352($k0)
    sdc1    $f9, 360($k0)
    sdc1    $f10, 368($k0)
    sdc1    $f11, 376($k0)
    sdc1    $f12, 384($k0)
    sdc1    $f13, 392($k0)
    sdc1    $f14, 400($k0)
    sdc1    $f15, 408($k0)
    sdc1    $f16, 416($k0)
    sdc1    $f17, 424($k0)
    sdc1    $f18, 432($k0)
    sdc1    $f19, 440($k0)
    sdc1    $f20, 448($k0)
    sdc1    $f21, 456($k0)
    sdc1    $f22, 464($k0)
    sdc1    $f23, 472($k0)
    sdc1    $f24, 480($k0)
    sdc1    $f25, 488($k0)
    sdc1    $f26, 496($k0)
    sdc1    $f27, 504($k0)
    sdc1    $f28, 512($k0)
    sdc1    $f29, 520($k0)
    sdc1    $f30, 528($k0)
    sdc1    $f31, 536($k0)
    b       2f
    sw      $zero, 284($k0)     # partial = 0

k64_thread_sys:
    lui     $k0, %hi(k64_thread_cur)
    lw      $k0, %lo(k64_thread_cur)($k0)
    sd      $16, 128($k0)
    sd      $17, 136($k0)
    sd      $18, 144($k0)
    sd      $19, 152($k0)
    sd      $20, 160($k0)
    sd      $21, 168($k0)
    sd      $22, 176($k0)
    sd      $23, 184($k0)
    sd      $28, 224($k0)
    sd      $29, 232($k0)
    sd      $30, 240($k0)
    sd      $31, 248($k0)
    mfc0    $t0, $14            # EPC: resume after the syscall
    addiu   $t0, $t0, 4
    sw      $t0, 272($k0)
    sdc1    $f20, 448($k0)
    sdc1    $f21, 456($k0)
    sdc1    $f22, 464($k0)
    sdc1    $f23, 472($k0)
    sdc1    $f24, 480($k0)
    sdc1    $f25, 488($k0)
    sdc1    $f26, 496($k0)
    sdc1    $f27, 504($k0)
    sdc1    $f28, 512($k0)
    sdc1    $f29, 520($k0)
    sdc1    $f30, 528($k0)
    sdc1    $f31, 536($k0)
    addiu   $t0, $zero, 1
    sw      $t0, 284($k0)       # partial = 1
2:  mfc0    $t0, $12            # Status
    sw      $t0, 276($k0)
    cfc1    $t0, $31            # FCSR
    sw      $t0, 280($k0)
    # Kernel stack (k64_thread_kstack, 256 dwords): dispatch never runs on a thread's stack.
    lui     $sp, %hi(k64_thread_kstack + 2048)
    addiu   $sp, $sp, %lo(k64_thread_kstack + 2048)
    jal     k64_thread_dispatch
    mfc0    $a0, $13            # Cause
    move    $k0, $v0                # the thread to resume

    lw      $t0, 280($k0)
    ctc1    $t0, $31
    lw      $t0, 272($k0)
    mtc0    $t0, $14
    lw      $t0, 276($k0)
    lui     $t1, %hi(k64_thread_im)
    lw      $t1, %lo(k64_thread_im)($t1)
    lui     $t2, 0xFFFF             # saved Status with its IM field (bits 15..8) replaced
    ori     $t2, $t2, 0x00FF
    and     $t0, $t0, $t2
    or      $t0, $t0, $t1
    ori     $t0, $t0, 2         # keep EXL until eret
    mtc0    $t0, $12
    lw      $t0, 284($k0)           # partial (syscall) context: callee-saved registers only
    beqz    $t0, 3f
    nop
    ldc1    $f20, 448($k0)
    ldc1    $f21, 456($k0)
    ldc1    $f22, 464($k0)
    ldc1    $f23, 472($k0)
    ldc1    $f24, 480($k0)
    ldc1    $f25, 488($k0)
    ldc1    $f26, 496($k0)
    ldc1    $f27, 504($k0)
    ldc1    $f28, 512($k0)
    ldc1    $f29, 520($k0)
    ldc1    $f30, 528($k0)
    ldc1    $f31, 536($k0)
    ld      $16, 128($k0)
    ld      $17, 136($k0)
    ld      $18, 144($k0)
    ld      $19, 152($k0)
    ld      $20, 160($k0)
    ld      $21, 168($k0)
    ld      $22, 176($k0)
    ld      $23, 184($k0)
    ld      $28, 224($k0)
    ld      $29, 232($k0)
    ld      $30, 240($k0)
    ld      $31, 248($k0)
    nop
    eret

3:  # full context (interrupt, or a thread's first run); t0 last via $8 below
    ldc1    $f0, 288($k0)
    ldc1    $f1, 296($k0)
    ldc1    $f2, 304($k0)
    ldc1    $f3, 312($k0)
    ldc1    $f4, 320($k0)
    ldc1    $f5, 328($k0)
    ldc1    $f6, 336($k0)
    ldc1    $f7, 344($k0)
    ldc1    $f8, 352($k0)
    ldc1    $f9, 360($k0)
    ldc1    $f10, 368($k0)
    ldc1    $f11, 376($k0)
    ldc1    $f12, 384($k0)
    ldc1    $f13, 392($k0)
    ldc1    $f14, 400($k0)
    ldc1    $f15, 408($k0)
    ldc1    $f16, 416($k0)
    ldc1    $f17, 424($k0)
    ldc1    $f18, 432($k0)
    ldc1    $f19, 440($k0)
    ldc1    $f20, 448($k0)
    ldc1    $f21, 456($k0)
    ldc1    $f22, 464($k0)
    ldc1    $f23, 472($k0)
    ldc1    $f24, 480($k0)
    ldc1    $f25, 488($k0)
    ldc1    $f26, 496($k0)
    ldc1    $f27, 504($k0)
    ldc1    $f28, 512($k0)
    ldc1    $f29, 520($k0)
    ldc1    $f30, 528($k0)
    ldc1    $f31, 536($k0)
    ld      $t0, 256($k0)
    mthi    $t0
    ld      $t0, 264($k0)
    mtlo    $t0
    ld      $1, 8($k0)
    ld      $2, 16($k0)
    ld      $3, 24($k0)
    ld      $4, 32($k0)
    ld      $5, 40($k0)
    ld      $6, 48($k0)
    ld      $7, 56($k0)
    ld      $8, 64($k0)
    ld      $9, 72($k0)
    ld      $10, 80($k0)
    ld      $11, 88($k0)
    ld      $12, 96($k0)
    ld      $13, 104($k0)
    ld      $14, 112($k0)
    ld      $15, 120($k0)
    ld      $16, 128($k0)
    ld      $17, 136($k0)
    ld      $18, 144($k0)
    ld      $19, 152($k0)
    ld      $20, 160($k0)
    ld      $21, 168($k0)
    ld      $22, 176($k0)
    ld      $23, 184($k0)
    ld      $24, 192($k0)
    ld      $25, 200($k0)
    ld      $28, 224($k0)
    ld      $29, 232($k0)
    ld      $30, 240($k0)
    ld      $31, 248($k0)
    nop
    eret

# Enters the kernel to reschedule (never placed in a branch delay slot: EPC + 4 resumes).
    .section .text, "ax", @progbits
    .global k64_thread_syscall
k64_thread_syscall:
    syscall
    jr      $ra
    nop
