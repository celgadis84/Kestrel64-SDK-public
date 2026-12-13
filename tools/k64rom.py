#!/usr/bin/env python3
"""kestrel64-sdk ROM builder: flat binary (ELF LMA 0x1000..) -> bootable .z64.

Layout: [0x0000 header][0x0040 IPL3 (libdragon ipl3_compat, CIC-6102)][0x1000 image...]
The header entry point is 0x80000400; IPL3 copies ROM 0x1000..0x101000 there.
With --homebrew (every k64_add_rom ROM) or --save the header follows the Advanced Homebrew
ROM Header (n64brew): "ED" at 0x3C, controller types at 0x34-0x37, the save type in the high
nibble of 0x3F and the region-free bit, which flashcarts and emulators read; libk64's
k64_save_init() reads it too. Ports keep their own game code.
The crash screen's symbol table offset (--elf) goes in reserved header word 0x18.
The CIC-6102 checksum is computed over that 1 MiB so the ROM is also valid for any
loader that verifies it.
"""
import argparse, os, struct, sys

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_IPL3 = os.path.join(HERE, '..', 'third_party', 'ipl3', 'ipl3_compat.z64')
M = 0xFFFFFFFF
SAVE_TYPES = {'none': 0, 'eeprom4k': 1, 'eeprom16k': 2, 'sram256k': 3, 'sram768k': 4, 'flash1m': 5, 'sram1m': 6}


def rol(v, n):
    n &= 31
    return ((v << n) | (v >> (32 - n))) & M if n else v


def cic6102_crc(rom):
    t1 = t2 = t3 = t4 = t5 = t6 = 0xF8CA4DDC
    words = struct.unpack_from('>262144I', rom, 0x1000)
    for d in words:
        k = (t6 + d) & M
        if k < t6:
            t4 = (t4 + 1) & M
        t6 = k
        t3 ^= d
        r = rol(d, d & 0x1F)
        t5 = (t5 + r) & M
        if t2 > d:
            t2 ^= r
        else:
            t2 ^= t6 ^ d
        t1 = (t1 + (t5 ^ d)) & M
    return (t6 ^ t4 ^ t3) & M, (t5 ^ t2 ^ t1) & M


def elf_functions(path, only=None):
    """(addr, size, name) of every function symbol of an ELF32/64 file; only=NAME: just that
    symbol (any type) is returned."""
    d = open(path, 'rb').read()
    if d[:4] != b'\x7fELF':
        sys.exit('k64rom: %s is not an ELF file' % path)
    e = '>' if d[5] == 2 else '<'
    if d[4] == 1:
        shoff, = struct.unpack_from(e + 'I', d, 0x20)
        shentsize, shnum = struct.unpack_from(e + 'HH', d, 0x2E)
        sec = lambda i: struct.unpack_from(e + '10I', d, shoff + i * shentsize)
    else:
        shoff, = struct.unpack_from(e + 'Q', d, 0x28)
        shentsize, shnum = struct.unpack_from(e + 'HH', d, 0x3A)
        sec = lambda i: struct.unpack_from(e + 'IIQQQQIIQQ', d, shoff + i * shentsize)
    out = []
    for i in range(shnum):
        s = sec(i)
        if s[1] != 2:                                        # SHT_SYMTAB
            continue
        strtab = sec(s[6])
        off, size, ent = s[4], s[5], s[9]
        for j in range(off, off + size, ent):
            if d[4] == 1:
                name, value, sz, info, _, shndx = struct.unpack_from(e + 'IIIBBH', d, j)
            else:
                name, info, _, shndx, value, sz = struct.unpack_from(e + 'IBBHQQ', d, j)
            if only is None and (info & 15 != 2 or not value):   # STT_FUNC
                continue
            n = d[strtab[4] + name:d.index(b'\0', strtab[4] + name)]
            if only is not None and n != only.encode():
                continue
            out.append((value & 0xFFFFFFFF, sz & 0xFFFFFFFF, n[:47]))
    return out


def symtab_blob(path):
    """'K64S', count, then (addr, size, name offset) sorted by address, then the names."""
    funcs = sorted(set(elf_functions(path)))
    seen, uniq = set(), []
    for f in funcs:
        if f[0] not in seen:
            seen.add(f[0])
            uniq.append(f)
    head = 8 + 12 * len(uniq)
    names, ents = bytearray(), bytearray()
    for addr, size, name in uniq:
        ents += struct.pack('>III', addr, size, head + len(names))
        names += name + b'\0'
    blob = b'K64S' + struct.pack('>I', len(uniq)) + ents + names
    return blob + bytes(-len(blob) & 15)


TAIL_STUB = b'K64TAIL0'                  # what the ELF links for a ROM_TAIL file (k64.cmake)


def apply_tail(image, elf, spec):
    """--tail NAME=FILE: replace the .romtail stub NAME by FILE in the flat image. The stub is
    the last thing of the image (k64.ld), so FILE may have any size and nothing else moves."""
    name, path = spec.split('=', 1)
    sym = elf_functions(elf, only=name)
    if not sym:
        sys.exit('k64rom: --tail: symbol %s not in %s' % (name, elf))
    off = (sym[0][0] & 0x0FFFFFFF) - 0x1000                  # PI address 0x10000000 + ROM offset
    if image[off:off + len(TAIL_STUB)] != TAIL_STUB or len(image) - off > 16:
        sys.exit('k64rom: --tail: %s is not the stub at the end of the image (relink the ELF)' % name)
    blob = open(path, 'rb').read()
    return image[:off] + blob + bytes(-len(blob) & 15)


def cached_symtab(elf, cache):
    """symtab_blob(elf), kept in cache (keyed by the ELF size + mtime): parsing it is most of the time."""
    st = os.stat(elf)
    key = b'%d:%d\n' % (st.st_size, st.st_mtime_ns)
    if cache and os.path.isfile(cache):
        d = open(cache, 'rb').read()
        if d.startswith(key):
            return d[len(key):]
    blob = symtab_blob(elf)
    if cache:
        with open(cache, 'wb') as f:
            f.write(key + blob)
    return blob


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('binary', help='flat binary from llvm-objcopy -O binary (starts at ROM 0x1000)')
    ap.add_argument('-o', '--output', required=True)
    ap.add_argument('--title', default='KESTREL64 SDK')
    ap.add_argument('--code', default='NK6E', help='4-char game code (category, id, region)')
    ap.add_argument('--save', choices=sorted(SAVE_TYPES), help='save device the game expects')
    ap.add_argument('--homebrew', action='store_true',
                    help='Advanced Homebrew ROM Header (implied by --save); ports of commercial '
                         'games keep their own game code instead')
    ap.add_argument('--controllers', help='homebrew header 0x34-0x37: up to 4 hex bytes '
                    '(00 unknown, 01 rumble, 02 controller pak, 03 transfer pak, 80 mouse, ff none)')
    ap.add_argument('--ipl3', default=DEFAULT_IPL3)
    ap.add_argument('--min-size', type=int, default=2 << 20)
    ap.add_argument('--elf', help='ELF to take function names from, for the crash screen')
    ap.add_argument('--tail', metavar='NAME=FILE', help='splice FILE over the .romtail stub NAME of --elf '
                    '(ROM_TAIL of k64_add_rom): the file changes without a relink')
    ap.add_argument('--symcache', help='keep the crash symbol table here between runs (keyed by the ELF)')
    a = ap.parse_args()

    boot = bytearray(open(a.ipl3, 'rb').read())
    if len(boot) != 0x1000 or boot[:4] != b'\x80\x37\x12\x40':
        sys.exit('k64rom: %s is not a 4 KiB big-endian header+IPL3 block' % a.ipl3)
    image = open(a.binary, 'rb').read()
    if a.tail:
        if not a.elf:
            sys.exit('k64rom: --tail needs --elf')
        image = apply_tail(image, a.elf, a.tail)

    struct.pack_into('>I', boot, 0x08, 0x80000400)          # entry point
    title = a.title.encode('ascii', 'replace')[:20].ljust(20, b' ')
    boot[0x20:0x34] = title
    code = a.code.encode('ascii')[:4].ljust(4, b' ')
    boot[0x3B:0x3F] = code
    boot[0x3F] = 0                                           # version
    if a.homebrew or a.save:
        # Advanced Homebrew ROM Header: "ED" game ID, controllers at 0x34-0x37, flags at 0x38,
        # 0x3F = save type << 4 | bit 1 region free (the SDK reads the TV type at boot).
        boot[0x3C:0x3E] = b'ED'
        pads = [int(c, 16) for c in a.controllers.split(',')] if a.controllers else []
        if len(pads) > 4 or any(not 0 <= c <= 0xFF for c in pads):
            sys.exit('k64rom: --controllers takes up to 4 hex bytes, e.g. 01,00,ff,ff')
        boot[0x34:0x39] = bytes(pads + [0] * (4 - len(pads))) + b'\0'
        boot[0x3F] = SAVE_TYPES[a.save or 'none'] << 4 | 2

    rom = boot + image
    if a.elf:                                                # symbol table, offset at 0x18
        rom += bytes(-len(rom) & 15)
        struct.pack_into('>I', rom, 0x18, len(rom))
        rom += cached_symtab(a.elf, a.symcache)
    size = max(a.min_size, len(rom))
    size = (size + 0xFFFFF) & ~0xFFFFF                       # whole MiB: flashcart friendly
    rom += bytes(size - len(rom))

    crc1, crc2 = cic6102_crc(rom)
    struct.pack_into('>II', rom, 0x10, crc1, crc2)
    with open(a.output, 'wb') as f:
        f.write(rom)
    print('k64rom: %s  image %d KB  rom %d KB  crc %08X %08X' %
          (os.path.basename(a.output), len(image) >> 10, size >> 10, crc1, crc2))


if __name__ == '__main__':
    main()
