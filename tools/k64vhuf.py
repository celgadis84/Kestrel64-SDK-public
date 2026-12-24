# kestrel64-sdk — lossless pass over VADPCM frames (K64S fmt 2): static Huffman, one pair of
# tables per stream (frame header byte / payload byte), blocks of 128 frames coded independently.
#
# VADPCM frames are 9 bytes: header (scale << 4 | predictor), 8 bytes of 4-bit residuals. The
# header byte and the payload bytes have different statistics (header ~4.4 bits of entropy,
# payload ~5.8), so each gets its own canonical Huffman table, code length limited to 15; the
# runtime decodes a symbol with one lookup in a 2^9 / 2^10 table, the rare longer codes walk the
# canonical code ranges (src/audio/vhuf.c).
# Measured on 4 music tracks (22 kHz VADPCM): 0.69-0.77 of the size; per-block zlib -9 0.79-0.84.
#
# Record of one block (payload frames MSB-first, canonical codes):
#   bitstream (frame: header code, 8 payload codes), padded with zero bits to an even byte count,
#   u16 BE: byte length of the NEXT record (0 for the last).
# Blocks do not depend on each other: decode any block alone (seek, loop).
import collections
import heapq
import struct

BLOCK_FRAMES = 128
HDR_BITS = 9            # primary lookup bits of the header table (longer codes: canonical walk)
PAY_BITS = 10           # same for the payload table
MAX_REC = 1408          # longest record (K64_VHUF_MAX_REC)
MAX_LEN = 15            # longest code (a nibble in the blob)


def code_lengths(counts, maxlen):
    """Huffman code lengths limited to maxlen: {sym: len}; counts is {sym: n > 0}."""
    syms = [s for s, c in counts.items() if c]
    if not syms:
        return {}
    if len(syms) == 1:
        return {syms[0]: 1}
    heap = [(counts[s], i, [s]) for i, s in enumerate(syms)]
    heapq.heapify(heap)
    L = {s: 0 for s in syms}
    n = len(heap)
    while len(heap) > 1:
        a = heapq.heappop(heap)
        b = heapq.heappop(heap)
        for s in a[2] + b[2]:
            L[s] += 1
        n += 1
        heapq.heappush(heap, (a[0] + b[0], n, a[2] + b[2]))
    for s in L:
        L[s] = min(L[s], maxlen)
    # clamping can oversubscribe the code space: lengthen the longest still-short codes
    def kraft():
        return sum(1 << (maxlen - l) for l in L.values())
    while kraft() > 1 << maxlen:
        cand = [s for s in syms if L[s] < maxlen]
        s = max(cand, key=lambda x: (L[x], -counts[x]))
        L[s] += 1
    # and give spare space back to the most frequent symbols
    again = True
    while again:
        again = False
        for s in sorted(syms, key=lambda x: -counts[x]):
            if L[s] > 1 and kraft() + (1 << (maxlen - L[s])) <= 1 << maxlen:
                L[s] -= 1
                again = True
    return L


def canonical(lengths):
    """{sym: (code, len)} canonical (by length, then symbol)."""
    codes = {}
    code = 0
    prev = 0
    for s, l in sorted(lengths.items(), key=lambda x: (x[1], x[0])):
        code <<= l - prev
        prev = l
        codes[s] = (code, l)
        code += 1
    return codes


def pack_lengths(lengths):
    """256 nibbles (0 = unused), 128 bytes."""
    out = bytearray(128)
    for s, l in lengths.items():
        out[s >> 1] |= l << (4 if not s & 1 else 0)
    return bytes(out)


def split_frames(data):
    return [data[i:i + 9] for i in range(0, len(data), 9)]


def build(data):
    """-> (hdr_lengths, pay_lengths) for the frames in data."""
    pay = bytearray(data)           # payload bytes in scan order (the order breaks ties in code_lengths)
    del pay[0::9]
    hc, pc = dict(collections.Counter(bytes(data[0::9]))), dict(collections.Counter(bytes(pay)))
    return code_lengths(hc, MAX_LEN), code_lengths(pc, MAX_LEN)


def encode_block(frames, hcodes, pcodes):
    acc = 0
    n = 0
    for fr in frames:
        c, l = hcodes[fr[0]]
        acc = acc << l | c
        n += l
        for b in fr[1:]:
            c, l = pcodes[b]
            acc = acc << l | c
            n += l
    pad = (-n) % 16
    acc <<= pad
    n += pad
    return acc.to_bytes(n // 8, 'big')


def _encode_blocks_c(data, hc, pc, step):
    """encode_block over the whole run with the C kernel (k64adpcm_enc.c); None without it."""
    import ctypes
    import k64adpcm
    if len(data) % 9 or not k64adpcm._load_kernel():
        return None
    tabs = []
    for codes in (hc, pc):
        code, length = (ctypes.c_uint16 * 256)(), (ctypes.c_uint8 * 256)()
        for s, (c, l) in codes.items():
            code[s], length[s] = c, l
        tabs += [code, length]
    out = ctypes.create_string_buffer(step * 2 + 2)
    recs = []
    for i in range(0, len(data), step):
        blk = bytes(data[i:i + step])
        n = k64adpcm._vhuf(blk, len(blk) // 9, *tabs, out)
        recs.append(ctypes.string_at(out, n))
    return recs


def compress(data):
    """VADPCM frame bytes -> (hdr_lengths, pay_lengths, [records without the next-length tail])."""
    hl, pl = build(data)
    hc, pc = canonical(hl), canonical(pl)
    step = BLOCK_FRAMES * 9
    recs = _encode_blocks_c(data, hc, pc, step)
    if recs is None:
        frames = split_frames(data)
        recs = [encode_block(frames[i:i + BLOCK_FRAMES], hc, pc) for i in range(0, len(frames), BLOCK_FRAMES)]
    return hl, pl, recs


def decode_block(hl, pl, rec, nframes):
    """Reference decoder (host test): -> bytes of nframes frames."""
    def table(lengths, bits):
        t = {}
        for s, (c, l) in canonical(lengths).items():
            t[(l, c)] = s
        return t
    ht, pt = table(hl, HDR_BITS), table(pl, PAY_BITS)
    bitstr = int.from_bytes(rec, 'big')
    pos = len(rec) * 8
    out = bytearray()

    def sym(t):
        nonlocal pos
        c = 0
        for l in range(1, 17):
            pos -= 1
            c = c << 1 | (bitstr >> pos & 1)
            if (l, c) in t:
                return t[(l, c)]
        raise ValueError('bad code')
    for _ in range(nframes):
        out.append(sym(ht))
        for _ in range(8):
            out.append(sym(pt))
    return bytes(out)


def make_section(data, comp_off, ):
    """Compression section + records for a VADPCM data run.
    Layout (offsets from the blob start, `comp_off` is where the section goes, 16-aligned):
      comp_off+0   u32 nblk
      +4           u32 block_frames (128)
      +8           u32 table_off   (u32 per block + 1: record offsets from data_off)
      +12          u8 hdr_bits, u8 pay_bits, u16 0
      +16          128 bytes header code lengths (nibbles), 128 bytes payload code lengths
      then the table, then the records (data_off).
    -> (section_bytes_before_data, data_bytes, data_off), or None if a record is too long."""
    hl, pl, recs = compress(data)
    if max(len(r) + 2 for r in recs) > MAX_REC:
        return None                     # would not fit the runtime's staging buffer: store plain
    nblk = len(recs)
    tab_off = comp_off + 16 + 256
    tab_len = (nblk + 1) * 4
    data_off = (tab_off + tab_len + 15) // 16 * 16
    body = bytearray()
    offs = []
    for i, r in enumerate(recs):
        offs.append(len(body))
        nxt = len(recs[i + 1]) + 2 if i + 1 < nblk else 0
        body += r + struct.pack('>H', nxt)
    offs.append(len(body))
    sec = struct.pack('>3I', nblk, BLOCK_FRAMES, tab_off) + bytes([HDR_BITS, PAY_BITS, 0, 0])
    sec += pack_lengths(hl) + pack_lengths(pl)
    sec += struct.pack('>%dI' % len(offs), *offs)
    sec += bytes(data_off - comp_off - len(sec))
    return bytes(sec), bytes(body), data_off
