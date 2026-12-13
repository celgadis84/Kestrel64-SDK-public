# kestrel64-sdk — ULC music baker: WAV -> .k64u for k64/ulc.h (docs/AUDIO.md, "ULC music").
#
# ULC (github.com/Aikku93/ulc-codec, public domain) is an MDCT codec simple enough to decode on
# the N64: ~8-10x smaller than VADPCM at the same listening quality for music. The encoding is
# done by the reference encoder (ulcencodetool, built from that repo; path in K64_ULCENC or
# --encoder, else on PATH); this script repacks its .ulc stream for the cartridge.
#
#   python tools/k64ulc.py in.wav out.k64u --kbps 128 [--loop SAMPLE] [--blocksize 2048]
#
# Layout big-endian (header 48 bytes, then the stream, padded to 16):
#   0  'K6U1'
#   4  rate        sample rate
#   8  n           u16 block size (samples per channel per block); nch u16 (1, 2 = M/S stereo)
#   12 nblocks
#   16 maxblock    bytes of the largest block
#   20 len         samples of the source (one-shot end)
#   24 skip        decoded samples before the source's first one (codec delay: 2 n)
#   28 loop_block  block the stream jumps back to after its last one; 0xFFFFFFFF = one-shot
#   32 loop_byte   offset of that block in the data
#   36 data_off    from the start of the blob (48)
#   40 data_size   bytes of block data
#   44 reserved
# Blocks are byte aligned and stored one after the other; their sizes are not stored (the decoder
# reports how many bytes each one used). A loop restarts at a block boundary: the loop point is
# rounded down to one (block + skip - aligned), and the decoder carries its lap across the jump,
# so the seam is not exact (an MDCT overlap of material that was not coded next to it).
import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import wave

NO_LOOP = 0xFFFFFFFF
PATTERN = [0x0000, 0x0008, 0x0019, 0x0091, 0x012A, 0x01A2, 0x02A1, 0x0A21,
           0x123B, 0x12B3, 0x13B2, 0x1B32, 0x23B1, 0x2B31, 0x3B21, 0xB321]


class Nyb:
    def __init__(self, data, pos):
        self.d, self.bits = data, pos * 8

    def get(self):
        b = self.d[self.bits >> 3]
        v = b >> 4 if self.bits & 4 else b & 15
        self.bits += 4
        return v


def skip_coefs(r, n):
    """Walks one [sub]block's coefficient syntax (no values): FormatSpecs.md."""
    def quant():
        q = r.get()
        if q == 15:
            return -2
        if q == 14:
            q += r.get()
        return -1 if q == 29 else q
    q = quant()
    if q == -1:
        return
    if q < 0:
        raise ValueError('noise without a quantizer')
    k = 0
    while k < n:
        v = r.get()
        if v == 0:
            k += r.get() + 1
        elif v == 1:
            k += (r.get() << 4 | r.get()) + 33
        elif v == 8:
            z, y, x = r.get(), r.get(), r.get()
            k += ((z << 4 | y) << 1 | (x & 1)) + 16
        elif v == 15:
            q = quant()
            if q == -1:
                return
            if q == -2:
                r.get(); r.get(); r.get()
                return
        else:
            k += 1
    if k != n:
        raise ValueError('coefficient run past the block')


def block_sizes(data, nblocks, n, nch):
    """Byte size of each block (the stream has no index)."""
    pos, out = 0, []
    for _ in range(nblocks):
        r = Nyb(data, pos)
        w = r.get()
        w |= r.get() << 4 if w & 8 else 1 << 4
        for _c in range(nch):
            pat = PATTERN[w >> 4]
            while True:
                skip_coefs(r, n >> (pat & 7))
                pat >>= 4
                if not pat:
                    break
        size = (r.bits + 7) // 8 - pos
        out.append(size)
        pos += size
    return out


def find_encoder(path):
    for p in (path, os.environ.get('K64_ULCENC'), shutil.which('ulcencodetool')):
        if p and os.path.isfile(p):
            return p
    sys.exit('k64ulc: reference encoder not found (ulcencodetool: --encoder or K64_ULCENC)')


def bake(src, dst, kbps, loop=None, blocksize=2048, encoder=None):
    enc = find_encoder(encoder)
    with wave.open(src) as w:
        nsrc, rate = w.getnframes(), w.getframerate()
    with tempfile.TemporaryDirectory() as td:
        u = os.path.join(td, 'o.ulc')
        subprocess.check_call([enc, src, u, str(kbps), '-blocksize:%d' % blocksize], stdout=subprocess.DEVNULL)
        with open(u, 'rb') as f:
            ulc = f.read()
    magic, n, maxb, nblocks, urate, nch, _kb, offs = struct.unpack_from('<4sHHIIHHI', ulc, 0)
    if magic != b'ULC2':
        sys.exit('k64ulc: unexpected encoder output')
    data = ulc[offs:]
    sizes = block_sizes(data, nblocks, n, nch)
    if sum(sizes) > len(data):
        sys.exit('k64ulc: stream shorter than its blocks')
    data = data[:sum(sizes)]
    maxb = max(sizes)
    skip = 2 * n
    lb, lbyte = NO_LOOP, 0
    if loop is not None:
        lb = (loop + skip) // n
        lbyte = sum(sizes[:lb])
        # loop_byte need not be a multiple of 8 (the decoder rounds the fetch down), but it must lie inside the data
        assert 0 <= lb < nblocks and 0 <= lbyte < len(data), 'k64ulc: loop point outside the stream'
    blob = struct.pack('>4sIHHIIIIIIIII', b'K6U1', urate, n, nch, nblocks, maxb, nsrc, skip, lb, lbyte,
                       48, len(data), 0)
    blob += data
    blob += bytes(-len(blob) % 16)
    with open(dst, 'wb') as f:
        f.write(blob)
    secs = nsrc / rate
    print('%s: %d Hz %s, %d blocks of %d, %.0f kbps, max block %d B, %d bytes (VADPCM ~%d)' % (
        os.path.basename(dst), urate, 'stereo' if nch == 2 else 'mono', nblocks, n,
        len(data) * 8 / secs / 1000, maxb, len(blob), int(nsrc * nch * 9 / 16)))


def main():
    ap = argparse.ArgumentParser(description='WAV -> .k64u (ULC) for k64/ulc.h')
    ap.add_argument('src')
    ap.add_argument('dst')
    ap.add_argument('--kbps', type=int, default=128)
    ap.add_argument('--loop', type=int, help='loop start sample (rounded down to a block)')
    ap.add_argument('--blocksize', type=int, default=2048)
    ap.add_argument('--encoder')
    a = ap.parse_args()
    bake(a.src, a.dst, a.kbps, a.loop, a.blocksize, a.encoder)


if __name__ == '__main__':
    main()
