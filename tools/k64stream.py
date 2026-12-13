# kestrel64-sdk — stream baker (k64bake.py stream): WAV -> .k64s for k64/stream.h.
#
# A stream is played straight from the cartridge through a PI-DMA-filled ring (docs/AUDIO.md).
# Mono stream, layout big-endian (header 64 bytes, codebook, seek table, data, each 16-aligned):
#   0  'K6S1'
#   4  format      0 = PCM s16 mono, 1 = VADPCM (9-byte frames of 16 samples, as .k64a),
#                  2 = VADPCM + lossless Huffman pass (k64vhuf.py; header word 36 = its section)
#   8  rate        source sample rate
#   12 len         samples to play (one-shot: the real length; loop: the loop end = plen)
#   16 loop_start  sample, a multiple of 16; 0xFFFFFFFF = one-shot
#   20 npred       VADPCM predictors (0 for PCM)
#   24 data_off    from the start of the blob
#   28 plen        samples stored (len rounded up to 16)
#   32 codebook_off
#   36 comp_off    format 2: the compression section (k64vhuf.make_section), else 0
#   40 loop_state  8 x s16: the decoder state at loop_start (VADPCM)
#   56 seek_every  samples between decoder state snapshots (multiple of 16; 0 = none, PCM)
#   60 seek_off    from the start of the blob: snapshot table (0 = none)
# The seek table holds one 16-byte entry (8 x s16) per k = 1 .. : the decoder state before sample
# k * seek_every (the state after the last 8 samples before it). Sample 0 starts from zero state.
# Blobs baked before the table existed have zeros at 56 and 60.
# Samples are stored in order; the runtime reads them in chunks of whole 16-sample groups
# (PCM 32 bytes, VADPCM 9 bytes each), 2-byte aligned for the PI. A loop is a jump from the
# end back to loop_start; a loop that is not a multiple of 16 samples long is repeated until it
# is (at most 16 copies), like .k64a.
#
# Stereo stream ('--stereo', a 2-channel WAV): a container, two complete mono blobs (each
# with its own codebook, loop state and seek table; same length, rate and loop):
#   0  'K6S2'
#   4  left_off    from the start of the container (16-aligned)
#   8  right_off
#   12 .. 63 zero
import struct
import sys
import wave

import k64adpcm

NO_LOOP = 0xFFFFFFFF
SEEK_DEFAULT = 8192        # samples between snapshots (4 runtime chunks)


def read_wav_channels(path):
    """-> ([channel sample lists], rate) without mixing the channels down."""
    with wave.open(path, 'rb') as w:
        ch, width, rate, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        raw = w.readframes(n)
    if width == 2:
        vals = struct.unpack('<%dh' % (len(raw) // 2), raw)
    elif width == 1:
        vals = [(b - 128) << 8 for b in raw]
    else:
        sys.exit('k64bake stream: %s: only 8/16-bit PCM WAV' % path)
    return [list(vals[c::ch]) for c in range(ch)], rate


def layout(x, loop):
    """Pads the samples as the runtime wants them: -> (x, loop, length, plen)."""
    if loop is not None:
        if not 0 <= loop < len(x):
            sys.exit('k64bake stream: loop start %d outside 0..%d' % (loop, len(x) - 1))
        pad = (-loop) % 16
        x = [0] * pad + x
        loop += pad
        body = x[loop:]
        reps = 1
        while (len(body) * reps) % 16:
            reps += 1
        x = x[:loop] + body * reps
        return x, loop, len(x), len(x)
    length = len(x)
    plen = (length + 15) // 16 * 16
    return x + [0] * (plen - length), None, length, plen


def encode(x, rate, fmt, loop, npred, seek_every, compress=True):
    """One mono blob from laid-out samples x (see layout)."""
    x, loop, length, plen = layout(x, loop)
    nframes = plen // 16
    cb = b''
    loop_state = [0] * 8
    seek = b''
    if fmt == 'pcm':
        data = struct.pack('>%dh' % plen, *x)
        npred = 0
        seek_every = 0
    else:
        if not 1 <= npred <= 8:
            sys.exit('k64bake stream: --npred 1..8')
        if seek_every % 16:
            sys.exit('k64bake stream: --seek-every must be a multiple of 16 samples')
        book = k64adpcm.design_book(x, nframes, npred)
        ctls, nibs, states = k64adpcm.encode_all(x, nframes, book)
        if loop is not None:
            loop_state = states[loop // 2:loop // 2 + 8]
        for f in range(seek_every // 16, nframes, seek_every // 16) if seek_every else ():
            seek += struct.pack('>8h', *states[f * 8:f * 8 + 8])
        frames = k64adpcm.pack_frames(ctls, nibs)
        cb = b''.join(struct.pack('>16h', *(p0 + p1)) for p0, p1 in book)
        data = bytes(frames)
    if not seek:
        seek_every = 0
    seek_off = (64 + len(cb) + 15) // 16 * 16 if seek else 0
    data_off = (64 + len(cb) + 15) // 16 * 16 + len(seek)
    comp_off = 0
    out_fmt = 0 if fmt == 'pcm' else 1
    sec = b''
    if fmt != 'pcm' and compress:
        # lossless Huffman pass (k64vhuf.py): kept only if it pays (>= 3 % smaller)
        import k64vhuf
        res = k64vhuf.make_section(data, (data_off + 15) // 16 * 16)
        csec, cdata, cdata_off = res if res else (b'', data, 0)
        if res and len(csec) + len(cdata) < len(data) * 0.97:
            comp_off = (data_off + 15) // 16 * 16
            sec = bytes(comp_off - data_off) + csec
            data = cdata
            out_fmt = 2
            data_off = cdata_off
    hdr = struct.pack('>4s9I8h2I', b'K6S1', out_fmt, rate, length,
                      NO_LOOP if loop is None else loop, npred, data_off, plen, 64, comp_off, *loop_state,
                      seek_every, seek_off)
    assert len(hdr) == 64, len(hdr)
    body = hdr + cb + bytes((64 + len(cb) + 15) // 16 * 16 - 64 - len(cb)) + seek + sec
    return body + data + bytes((-len(data)) & 15), plen


def bake(src, dst, fmt='pcm', loop=None, npred=4, stereo=False, seek_every=None, compress=True):
    if fmt not in ('pcm', 'adpcm'):
        sys.exit('k64bake stream: --format pcm|adpcm')
    if seek_every is None:
        seek_every = SEEK_DEFAULT
    if stereo:
        chans, rate = read_wav_channels(src)
        if len(chans) != 2:
            sys.exit('k64bake stream: --stereo needs a 2-channel WAV (%s has %d)' % (src, len(chans)))
    else:
        x, rate = k64adpcm.read_wav(src)
        chans = [x]
    if not chans[0]:
        sys.exit('k64bake stream: %s: empty' % src)
    blobs = []
    for x in chans:
        blob, plen = encode(x, rate, fmt, loop, npred, seek_every, compress)
        blobs.append(blob)
    if not stereo:
        with open(dst, 'wb') as f:
            f.write(blobs[0])
        return plen
    off_r = 64 + len(blobs[0])
    hdr = struct.pack('>4s2I52x', b'K6S2', 64, off_r)
    with open(dst, 'wb') as f:
        f.write(hdr + blobs[0] + blobs[1])
    return plen
