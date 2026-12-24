#!/usr/bin/env python3
"""kestrel64-sdk ROM file system image: a directory tree packed for k64/romfs.h.

    k64fs.py out.k64fs dir [--pack GLOB ...] [--lzma GLOB ...] [--lzmac GLOB ...] [--lz4c-list FILE] [--list-lzma GLOB] [--chunk BYTES] [--dedup]

--chunk: raw bytes per chunk of the chunked (K64C) files, default 256 KB; the reader needs one buffer of this size.
--lz4c-list: the paths listed in FILE (one per line) are always stored as 'K64C', with LZ4 chunks (LZMA ones when they also match a --list-lzma glob).

Files whose path (relative, '/' separators) matches a --pack glob are stored as .k64z
(tools/k64pack.py) unless that does not make them smaller; k64_romfs_load decodes them.
--lzma: same with 'K64L' (one raw LZMA block, tools/k64lzma.py, k64_lzma_decode). --lzmac: 'K64C' chunked LZMA for big
files read by the game (header like K64Z with buf_size = raw bytes per chunk, packed_size = bytes after the header; then
n+1 u32 offsets (n chunks, relative to the table start, 16-aligned) and the chunk blocks), decoded on demand by the port.

Image layout (big-endian, everything 16-byte aligned):
  0   'K64S'
  4   u32 count        files
  8   u32 dir_size     bytes from 0 to the end of the name table (the part the runtime loads)
  12  u32 total_size
  16  count x entry, sorted by (hash, name):
        u32 hash       FNV-1a 32 of the path bytes
        u32 name       offset of the NUL-terminated path
        u32 data       offset of the file data (16-aligned)
        u32 size       stored bytes; bit 31 = packed (.k64z)
      name table, then the file data.
"""
import fnmatch, os, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import k64pack
import k64lzma

CHUNK = 256 * 1024

PACKED = 0x80000000


def fnv1a(b):
    h = 0x811C9DC5
    for c in b:
        h = ((h ^ c) * 0x01000193) & 0xFFFFFFFF
    return h


def align(n, a=16):
    return (n + a - 1) & ~(a - 1)


def pack_streams(blobs):
    """LZ4 block of each blob (None: does not shrink) with $K64FS_LZ4C (IN = {u32 LE len, bytes}..., OUT = {u32 LE packed
    len, stream}...), a compiled compressor: the Python parse takes ~90 s/MiB."""
    import subprocess, tempfile
    with tempfile.TemporaryDirectory() as d:
        fi, fo = os.path.join(d, 'in'), os.path.join(d, 'out')
        with open(fi, 'wb') as f:
            for b in blobs:
                f.write(struct.pack('<I', len(b)) + b)
        subprocess.check_call([os.environ['K64FS_LZ4C'], fi, fo])
        with open(fo, 'rb') as f:
            data = f.read()
    out, p = [], 0
    for b in blobs:
        z = struct.unpack_from('<I', data, p)[0]
        p += 4
        out.append(data[p:p + z] if z else None)
        p += z
    return out


def k64z(raw, stream):
    padded = (len(stream) + 7) & ~7     # buf: LZ4 in-place margin + the decoder's overcopy
    buf = (max(len(raw) + (padded >> 8) + 40, padded) + 15) & ~15
    return b'K64Z' + struct.pack('>III', len(raw), len(stream), buf) + stream + bytes(padded - len(stream))


def lz4_chunked(data):
    """K64C layout with LZ4 chunks: each chunk is a K64Z file (16-aligned), or the raw bytes when it does not shrink."""
    chunks = [data[i:i + CHUNK] for i in range(0, len(data), CHUNK)]
    zs = pack_streams(chunks)
    tab = align(4 * (len(chunks) + 1))
    offs, body = [], bytearray()
    for c, z in zip(chunks, zs):
        offs.append(tab + len(body))
        b = k64z(c, z) if z is not None and len(z) + 24 < len(c) else c
        body += b + bytes(-len(b) % 16)
    offs.append(tab + len(body))
    t = b''.join(struct.pack('>I', o) for o in offs)
    t += bytes(tab - len(t))
    return b'K64C' + struct.pack('>III', len(data), tab + len(body), CHUNK) + t + bytes(body)


def cached_pack(data):
    """k64pack.pack, with a cache dir ($K64FS_CACHE, keyed by the data's SHA-1): the optimal parse is slow in Python."""
    if os.environ.get('K64FS_LZ4C'):
        z = pack_streams([data])[0]
        return data if z is None else k64z(data, z)
    d = os.environ.get('K64FS_CACHE')
    if not d:
        return k64pack.pack(data)
    import hashlib
    os.makedirs(d, exist_ok=True)
    f = os.path.join(d, hashlib.sha1(data).hexdigest() + '.k64z')
    if os.path.exists(f):
        with open(f, 'rb') as g:
            return g.read()
    z = k64pack.pack(data)
    with open(f, 'wb') as g:
        g.write(z)
    return z


def cached(kind, data, fn):
    d = os.environ.get('K64FS_CACHE')
    if not d:
        return fn(data)
    import hashlib
    os.makedirs(d, exist_ok=True)
    f = os.path.join(d, hashlib.sha1(data).hexdigest() + '.' + kind)
    if os.path.exists(f):
        with open(f, 'rb') as g:
            return g.read()
    z = fn(data)
    with open(f, 'wb') as g:
        g.write(z)
    return z


def lzma_whole(data):
    z = k64lzma.pack(data)
    return b'K64L' + struct.pack('>III', len(data), len(z), (len(data) + 15) & ~15) + z + bytes(-len(z) % 8)


def lzma_chunked(data):
    n = (len(data) + CHUNK - 1) // CHUNK
    blocks = [k64lzma.pack(data[i * CHUNK:(i + 1) * CHUNK], CHUNK) for i in range(n)]
    tab = 4 * (n + 1)
    tab = align(tab)
    offs, body = [], b''
    for b in blocks:
        offs.append(tab + len(body))
        body += b + bytes(-len(b) % 16)
    offs.append(tab + len(body))
    t = b''.join(struct.pack('>I', o) for o in offs)
    t += bytes(tab - len(t))
    return b'K64C' + struct.pack('>III', len(data), tab + len(body), CHUNK) + t + body


def build(root, pack_globs, dedup=False, lzma_globs=(), lzmac_globs=(), lz4c_globs=(), lz4c_list=(), lzlist_lzma=()):
    files = []
    for d, dirs, names in os.walk(root):
        dirs.sort()
        for n in sorted(names):
            full = os.path.join(d, n)
            rel = os.path.relpath(full, root).replace(os.sep, '/')
            data = open(full, 'rb').read()
            packed = False
            if rel in lz4c_list:
                pack = lzma_chunked if any(fnmatch.fnmatch(rel, g) for g in lzlist_lzma) else lz4_chunked
                data, packed = cached('%s-%s' % (pack.__name__, CHUNK), data, pack), True   # even when it grows: the reader expects K64C
            elif any(fnmatch.fnmatch(rel, g) for g in lz4c_globs):
                z = lz4_chunked(data)
                if len(z) < len(data):
                    data, packed = z, True
            elif any(fnmatch.fnmatch(rel, g) for g in lzmac_globs):
                z = cached('k64c' if CHUNK == 256 * 1024 else 'k64c-%d' % CHUNK, data, lzma_chunked)
                if len(z) < len(data):
                    data, packed = z, True
            elif any(fnmatch.fnmatch(rel, g) for g in lzma_globs):
                z = cached('k64l', data, lzma_whole)
                if len(z) < len(data):
                    data, packed = z, True
            elif any(fnmatch.fnmatch(rel, g) for g in pack_globs):
                z = cached_pack(data)
                if len(z) < len(data):
                    data, packed = z, True
            files.append((fnv1a(rel.encode()), rel, data, packed))
    files.sort(key=lambda f: (f[0], f[1]))
    for a, b in zip(files, files[1:]):
        if a[1] == b[1]:
            sys.exit('k64fs: duplicate path %s' % a[1])
    names = b''
    name_off = []
    base = 16 + 16 * len(files)
    for f in files:
        name_off.append(base + len(names))
        names += f[1].encode() + b'\0'
    dir_size = align(base + len(names))
    pos = dir_size
    entries, blobs = b'', b''
    seen = {}       # dedup: identical stored bytes (and packed flag) are written once, the entries share the offset
    for f, no in zip(files, name_off):
        size = len(f[2])
        key = (f[3], f[2])
        if dedup and size and key in seen:
            entries += struct.pack('>IIII', f[0], no, seen[key], size | (PACKED if f[3] else 0))
            continue
        entries += struct.pack('>IIII', f[0], no, pos, size | (PACKED if f[3] else 0))
        seen[key] = pos
        blob = f[2] + bytes(align(size) - size)
        blobs += blob
        pos += len(blob)
    head = b'K64S' + struct.pack('>III', len(files), dir_size, pos)
    img = head + entries + names
    img += bytes(dir_size - len(img)) + blobs
    assert len(img) == pos
    return img, files


def main():
    args = sys.argv[1:]
    globs, lg, cg, zg, za, zl = [], [], [], [], [], []
    for opt, lst in (('--pack', globs), ('--lzma', lg), ('--lzmac', cg), ('--lz4c', zg), ('--lz4c-list', za), ('--list-lzma', zl)):
        while opt in args:
            i = args.index(opt)
            lst.append(args[i + 1])
            del args[i:i + 2]
    if '--chunk' in args:
        global CHUNK
        i = args.index('--chunk')
        CHUNK = int(args[i + 1])
        del args[i:i + 2]
    dedup = '--dedup' in args
    if dedup:
        args.remove('--dedup')
    if len(args) != 2:
        sys.exit(__doc__)
    listed = set()
    for p in za:
        listed.update(open(p).read().split('\n'))
    img, files = build(args[1], globs, dedup, lg, cg, zg, listed - {''}, zl)
    open(args[0], 'wb').write(img)
    print('k64fs: %d files, %d bytes (%d packed)' % (len(files), len(img), sum(f[3] for f in files)))


if __name__ == '__main__':
    main()
