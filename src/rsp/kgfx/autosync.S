// kgfx piece file (src/rsp/kgfx/PIECES): AUTOSYNC: drop redundant raw SYNC_LOAD / SYNC_PIPE.
// Included from core.S.
    addiu   $t1, opofs, -0x160          // (op - 0xC0) * 2
    sltiu   $t2, $t1, 0x80
    beqz    $t2, cmd_bad_stop
    addiu   $t2, $t1, -0x4C             // SYNC_LOAD (0xE6): 0, SYNC_PIPE (0xE7): 2
    sltiu   $t3, $t2, 4
    beqz    $t3, raw_nosync
    andi    $t5, ntri, 0xFFFF
    lhu     $t3, SYNCN($t2)
    beq     $t3, $t5, cmd_next          // nothing drawn since the last one of its kind: dropped
    sh      $t5, SYNCN($t2)
raw_nosync:                             // (a sync that goes out: $t1 ^ 0x6C != 0)
    xori    $t3, $t1, 0x6C              // FILL_RECTANGLE (0xF6): 0
    bnez    $t3, raw_room
    lw      $t4, OUTLIMIT($zero)
    nor     $t3, $zero, $zero
    sw      $t3, SYNCN($zero)           // a rectangle: the next syncs are needed
raw_room:
