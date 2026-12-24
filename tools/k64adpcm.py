# kestrel64-sdk — VADPCM encoder (k64bake.py adpcm): WAV -> .k64a for the kgfx ADPCM overlay.
#
# Format (docs/AUDIO.md): 16-sample frames of 9 bytes, control byte scale << 4 | predictor,
# then 16 4-bit residuals (even sample in the high nibble); order-2 predictors stored as their
# responses in Q11 (p0: response to s[-2], p1: response to s[-1], 8 lanes each). The decoder is
# simulated exactly here (same integer arithmetic as the RSP and k64_mixer_run_cpu), so the
# encoder chooses each residual against what the console will actually decode.
#
# .k64a, big-endian: 'K6A1', rate, len, loop_start (0xFFFFFFFF = one-shot), nframes, npred,
# codebook offset, frames offset, loop_state[8] (s16); codebook (npred x 16 s16) at 48,
# frames after it (8-aligned).
import array
import os
import struct
import sys
import wave

NO_LOOP = 0xFFFFFFFF
MAX_SCALE = 12                      # (-8 << 12) still fits a s16 (RSP multiplies by 1 << scale)


def clamp16(x):
    return 32767 if x > 32767 else -32768 if x < -32768 else x


def read_wav(path):
    with wave.open(path, 'rb') as w:
        ch, width, rate, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        raw = w.readframes(n)
    if width == 2:
        vals = struct.unpack('<%dh' % (len(raw) // 2), raw)
    elif width == 1:
        vals = [(b - 128) << 8 for b in raw]
    else:
        sys.exit('k64bake adpcm: %s: only 8/16-bit PCM WAV' % path)
    if ch > 1:
        vals = [sum(vals[i:i + ch]) // ch for i in range(0, len(vals), ch)]
    return list(vals), rate


def book_entry(a1, a2):
    """Q11 responses (p0, p1) of y[n] = a1 y[n-1] + a2 y[n-2] to s[-2] = 1 and to s[-1] = 1."""
    def resp(ym2, ym1):
        out = []
        for _ in range(8):
            y = a1 * ym1 + a2 * ym2
            out.append(y)
            ym2, ym1 = ym1, y
        return out
    q = lambda v: [clamp16(int(round(x * 2048))) for x in v]
    return q(resp(1.0, 0.0)), q(resp(0.0, 1.0))


def lpc2(frames_xy):
    """Least-squares (a1, a2) over a list of (x[n-2], x[n-1], x[n]) triples, kept stable."""
    r11 = r12 = r22 = c1 = c2 = 0.0
    for m2, m1, x in frames_xy:
        r11 += m1 * m1; r12 += m1 * m2; r22 += m2 * m2
        c1 += m1 * x; c2 += m2 * x
    det = r11 * r22 - r12 * r12
    if det <= 1e-9 * (r11 * r22 + 1e-9):
        a1, a2 = (c1 / r11 if r11 > 0 else 0.0), 0.0
    else:
        a1 = (c1 * r22 - c2 * r12) / det
        a2 = (r11 * c2 - r12 * c1) / det
    a2 = max(-0.97, min(0.97, a2))                       # stable: |a2| < 1, |a1| < 1 - a2
    lim = (1 - a2) * 0.995
    a1 = max(-lim, min(lim, a1))
    return a1, a2


def triples(x, f):
    base = f * 16
    return [(x[base + j - 2] if base + j >= 2 else 0, x[base + j - 1] if base + j >= 1 else 0,
             x[base + j]) for j in range(16)]


BIG_BOOK = 16384                    # frames: above this, design_book runs on numpy


def _lpc2_sums(r11, r12, r22, c1, c2):
    det = r11 * r22 - r12 * r12
    if det <= 1e-9 * (r11 * r22 + 1e-9):
        a1, a2 = (c1 / r11 if r11 > 0 else 0.0), 0.0
    else:
        a1 = (c1 * r22 - c2 * r12) / det
        a2 = (r11 * c2 - r12 * c1) / det
    a2 = max(-0.97, min(0.97, a2))
    lim = (1 - a2) * 0.995
    return max(-lim, min(lim, a1)), a2


def design_book_np(x, nframes, npred, iters=12):
    """design_book on numpy (same algorithm; float sums in another order, so the book can
    differ in the last bits): for long inputs, where the Python one takes minutes."""
    import numpy as np
    s = np.concatenate([np.zeros(2), np.asarray(x[:nframes * 16], dtype=np.float64)])
    x0 = s[2:].reshape(nframes, 16)
    m1 = s[1:-1].reshape(nframes, 16)
    m2 = s[:-2].reshape(nframes, 16)
    sums = np.stack([(m1 * m1).sum(1), (m1 * m2).sum(1), (m2 * m2).sum(1),
                     (m1 * x0).sum(1), (m2 * x0).sum(1)], 1)
    energy = (x0 * x0).sum(1)
    order = np.argsort(-energy, kind='stable')
    preds = []
    for f in order:
        if len(preds) == npred:
            break
        p = _lpc2_sums(*sums[f])
        if all(abs(p[0] - q[0]) + abs(p[1] - q[1]) > 0.05 for q in preds):
            preds.append(p)
    while len(preds) < npred:
        preds.append((0.0, 0.0))
    for _ in range(iters):
        err = np.stack([((x0 - a1 * m1 - a2 * m2) ** 2).sum(1) for a1, a2 in preds], 1)
        k = err.argmin(1)
        preds = [_lpc2_sums(*sums[k == i].sum(0)) if (k == i).any() else p
                 for i, p in enumerate(preds)]
    return [book_entry(a1, a2) for a1, a2 in preds]


def design_book(x, nframes, npred, iters=12):
    """npred predictors by k-means over frames (assignment by open-loop prediction error,
    centroid = least-squares predictor of the cluster)."""
    k = _load_kernel()
    if k:
        import ctypes
        X = _ints(x, nframes * 16)
        out = (ctypes.c_double * (npred * 2))()
        if _design(X, nframes, npred, iters, int(nframes > BIG_BOOK), out):
            raise MemoryError('k64adpcm_design')
        return [book_entry(out[2 * i], out[2 * i + 1]) for i in range(npred)]
    if nframes > BIG_BOOK:
        try:
            return design_book_np(x, nframes, npred, iters)
        except ImportError:
            pass
    trip =[triples(x, f) for f in range(nframes)]
    energy = [sum(t[2] * t[2] for t in tr) for tr in trip]
    order = sorted(range(nframes), key=lambda f: -energy[f])
    per = [lpc2(trip[f]) for f in range(nframes)]
    preds = []
    for f in order:                                      # seed: distinct loud frames
        if len(preds) == npred:
            break
        if all(abs(per[f][0] - p[0]) + abs(per[f][1] - p[1]) > 0.05 for p in preds):
            preds.append(per[f])
    while len(preds) < npred:
        preds.append((0.0, 0.0))

    def err(p, tr):
        return sum((x0 - p[0] * m1 - p[1] * m2) ** 2 for m2, m1, x0 in tr)
    for _ in range(iters):
        groups = [[] for _ in preds]
        for f in range(nframes):
            k = min(range(len(preds)), key=lambda i: err(preds[i], trip[f]))
            groups[k] += trip[f]
        preds = [lpc2(g) if g else p for g, p in zip(groups, preds)]
    return [book_entry(a1, a2) for a1, a2 in preds]


def decode_half(p0, p1, s6, s7, r):
    out = []
    for j in range(8):
        acc = p0[j] * s6 + p1[j] * s7 + r[j] * 2048
        for k in range(j):
            acc += r[k] * p1[j - k - 1]
        out.append(clamp16(acc >> 11))
    return out


def encode_frame(x16, state, book):
    """Best (error, control byte, nibbles, decoded 16) over predictors and nearby scales."""
    best = None
    for pi, (p0, p1) in enumerate(book):
        # open-loop residual size picks the scale range
        s6, s7 = state[6], state[7]
        peak = 0
        for h in range(2):
            pred = decode_half(p0, p1, s6, s7, [0] * 8)
            for j in range(8):
                peak = max(peak, abs(x16[h * 8 + j] - pred[j]))
            s6, s7 = x16[h * 8 + 6], x16[h * 8 + 7]
        sc0 = 0
        while sc0 < MAX_SCALE and (7 << sc0) < peak:
            sc0 += 1
        for sc in range(max(0, sc0 - 1), min(MAX_SCALE, sc0 + 1) + 1):
            s6, s7 = state[6], state[7]
            nib, dec, e = [], [], 0
            for h in range(2):
                r = []
                for j in range(8):
                    acc = p0[j] * s6 + p1[j] * s7
                    for k in range(j):
                        acc += r[k] * p1[j - k - 1]
                    want = x16[h * 8 + j]
                    # residual n with clamp16((acc + (n << sc) * 2048) >> 11) closest to want
                    n = int(round((want * 2048 - acc) / (2048.0 * (1 << sc))))
                    cand = []
                    for c in (n - 1, n, n + 1):
                        c = max(-8, min(7, c))
                        y = clamp16((acc + clamp16(c << sc) * 2048) >> 11)
                        cand.append(((y - want) ** 2, c, y))
                    d, c, y = min(cand)
                    e += d
                    nib.append(c)
                    r.append(clamp16(c << sc))
                    dec.append(y)
                s6, s7 = dec[h * 8 + 6], dec[h * 8 + 7]
            if best is None or e < best[0]:
                best = (e, sc << 4 | pi, nib, dec)
    return best


_kernel = None
_decoder = None


def vadpcm_decoder():
    """k64vadpcm_decode from the same C kernel (libdragon VADPCM stream -> PCM), or None."""
    _load_kernel()
    return _decoder


def _load_kernel():
    """The C frame encoder (k64adpcm_enc.c), built once with the host compiler into
    K64_CACHE (default ~/.cache/k64sdk); None when there is no compiler (K64_ADPCM_PY=1: off)."""
    global _kernel
    if _kernel is not None:
        return _kernel or None
    _kernel = False
    if os.environ.get('K64_ADPCM_PY'):
        return None
    import ctypes, hashlib, shutil, subprocess
    import sys, time

    def fail(why):
        # never fall back to the ~100x slower pure-Python encoder silently
        msg = '[k64adpcm] native kernel unavailable (%s): using the pure-Python encoder, ~100x slower' % why
        if os.environ.get('K64_ADPCM_NATIVE'):
            raise RuntimeError(msg.replace('using the pure-Python encoder, ~100x slower', 'K64_ADPCM_NATIVE set'))
        sys.stderr.write(msg + '\n')
        return None

    src = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'k64adpcm_enc.c')
    if not os.path.exists(src):
        return fail('k64adpcm_enc.c missing')
    with open(src, 'rb') as f:
        tag = hashlib.sha1(f.read()).hexdigest()[:12]
    cache = os.environ.get('K64_CACHE') or os.path.join(os.path.expanduser('~'), '.cache', 'k64sdk')
    lib = os.path.join(cache, 'k64adpcm_enc_%s%s' % (tag, '.dll' if os.name == 'nt' else '.so'))
    # a library built earlier is used even when no compiler is on PATH now
    cc = os.environ.get('CC') or shutil.which('cc') or shutil.which('gcc') or shutil.which('clang')
    if not cc and os.path.exists('C:/msys64/clang64/bin/clang.exe'):
        cc = 'C:/msys64/clang64/bin/clang.exe'
    if not cc and not os.path.exists(lib):
        return fail('no C compiler on PATH and no cached library in %s' % cache)
    try:
        if not os.path.exists(lib):
            os.makedirs(cache, exist_ok=True)
            # lock file: only one process builds; the others wait and then find the library
            lock = lib + '.lock'
            fd, t0 = None, time.time()
            while fd is None:
                try:
                    fd = os.open(lock, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
                except (FileExistsError, PermissionError):      # Windows: a lock being deleted answers PermissionError
                    try:
                        if time.time() - os.path.getmtime(lock) > 60:      # stale lock of a killed process
                            os.remove(lock)
                            continue
                    except OSError:
                        pass
                    if os.path.exists(lib) or time.time() - t0 > 90:
                        break
                    time.sleep(0.2)
            try:
                if not os.path.exists(lib):
                    tmp = lib + '.%d.tmp' % os.getpid()
                    subprocess.check_call([cc, '-O2', '-shared', '-fPIC', '-ffp-contract=off', '-o', tmp, src],
                                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                    for att in range(10):          # Windows: the target may be loaded by another process
                        try:
                            os.replace(tmp, lib)
                            break
                        except OSError:
                            if os.path.exists(lib) or att == 9:
                                break              # somebody else already installed it
                            time.sleep(0.2)
                    if os.path.exists(tmp):
                        try:
                            os.remove(tmp)
                        except OSError:
                            pass
            finally:
                if fd is not None:
                    os.close(fd)
                    try:
                        os.remove(lock)
                    except OSError:
                        pass
        dll = ctypes.CDLL(lib)
        k = dll.k64adpcm_encode
        k.restype = None
        global _decoder
        _decoder = dll.k64vadpcm_decode
        _decoder.restype = ctypes.c_int64
        _decoder.argtypes = [ctypes.c_char_p, ctypes.c_int64, ctypes.c_int, ctypes.c_int, ctypes.c_int,
                             ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_int, ctypes.c_int,
                             ctypes.c_void_p]
        global _vhuf
        _vhuf = dll.k64vhuf_block
        _vhuf.restype = ctypes.c_int
        global _design
        _design = dll.k64adpcm_design
        _design.restype = ctypes.c_int
        _kernel = k
        global _beam
        _beam = dll.k64adpcm_encode_beam
        _beam.restype = None
    except (OSError, subprocess.CalledProcessError) as e:
        return fail('%s: %s' % (type(e).__name__, e))
    return _kernel


def encode_frame_beam(x16, state, book, width):
    """encode_frame with a beam search over the nibbles (k64adpcm_encode_beam in the C kernel,
    same result): per predictor and scale sc0-2 .. sc0+1 the `width` lowest-error partial
    sequences are kept sample by sample."""
    best = None
    for pi, (p0, p1) in enumerate(book):
        s6, s7 = state[6], state[7]
        peak = 0
        for h in range(2):
            pred = decode_half(p0, p1, s6, s7, [0] * 8)
            for j in range(8):
                peak = max(peak, abs(x16[h * 8 + j] - pred[j]))
            s6, s7 = x16[h * 8 + 6], x16[h * 8 + 7]
        sc0 = 0
        while sc0 < MAX_SCALE and (7 << sc0) < peak:
            sc0 += 1
        for sc in range(max(0, sc0 - 2), min(MAX_SCALE, sc0 + 1) + 1):
            beam = [(0, [], [])]                        # (error, nibbles, decoded)
            for i in range(16):
                h, j = divmod(i, 8)
                want = x16[i]
                nxt = []
                for e, nib, dec in beam:
                    a6, a7 = (dec[6], dec[7]) if h else (state[6], state[7])
                    acc = p0[j] * a6 + p1[j] * a7
                    for k in range(j):
                        acc += clamp16(nib[h * 8 + k] << sc) * p1[j - k - 1]
                    n = int(round((want * 2048 - acc) / (2048.0 * (1 << sc))))
                    last = None
                    for t in (-1, 0, 1):
                        c = max(-8, min(7, n + t))
                        if c == last:
                            continue
                        last = c
                        y = clamp16((acc + clamp16(c << sc) * 2048) >> 11)
                        nxt.append((e + (y - want) ** 2, nib + [c], dec + [y]))
                nxt.sort(key=lambda b: b[0])
                beam = nxt[:width]
            e, nib, dec = beam[0]
            if best is None or e < best[0]:
                best = (e, sc << 4 | pi, nib, dec)
    return best


_beam = None


def _ints(x, n):
    """x[:n] as a C int32 array (through array: much faster than the ctypes constructor)."""
    import ctypes
    a = array.array('i', x[:n])
    assert a.itemsize == 4 and len(a) == n
    return (ctypes.c_int32 * n).from_buffer(a)


def _buffers(x, nframes, book):
    import ctypes
    return (_ints(x, nframes * 16), _ints([v for p0, p1 in book for v in p0 + p1], len(book) * 16),
            (ctypes.c_uint8 * nframes)(), (ctypes.c_int8 * (nframes * 16))(), (ctypes.c_int32 * (nframes * 8))())


def encode_all(x, nframes, book, beam=0):
    """Encodes nframes frames of x -> (ctl bytes, nibbles: flat list of 16 per frame,
    states: flat list of 8 per frame, the decoder state before each frame). beam > 0: beam
    search of that width (encode_frame_beam), better and much slower; 0: the greedy pick."""
    k = _load_kernel()
    if beam and k:
        import ctypes
        X, B, C, N, S = _buffers(x, nframes, book)
        _beam(X, nframes, B, len(book), beam, C, N, S)
        return bytes(C), memoryview(N).cast('B').cast('b').tolist(), memoryview(S).cast('B').cast('i').tolist()
    if beam:
        ctl, nibs, states = bytearray(), [], []
        state = [0] * 8
        for f in range(nframes):
            states += state
            e, c, nib, dec = encode_frame_beam(x[f * 16:f * 16 + 16], state, book, beam)
            ctl.append(c)
            nibs += nib
            state = dec[8:]
        return bytes(ctl), nibs, states
    if k:
        import ctypes
        X, B, C, N, S = _buffers(x, nframes, book)
        k(X, nframes, B, len(book), C, N, S)
        return bytes(C), memoryview(N).cast('B').cast('b').tolist(), memoryview(S).cast('B').cast('i').tolist()
    ctl, nibs, states = bytearray(), [], []
    state = [0] * 8
    for f in range(nframes):
        states += state
        e, c, nib, dec = encode_frame(x[f * 16:f * 16 + 16], state, book)
        ctl.append(c)
        nibs += nib
        state = dec[8:]
    return bytes(ctl), nibs, states


def pack_frames(ctls, nibs):
    """9-byte frames: control byte, then 16 nibbles (even sample high)."""
    nf = len(ctls)
    b = array.array('b', nibs[:nf * 16]).tobytes()
    hi = b[0::2].translate(bytes((v << 4) & 0xF0 for v in range(256)))
    lo = b[1::2].translate(bytes(v & 15 for v in range(256)))
    pairs = (int.from_bytes(hi, 'big') | int.from_bytes(lo, 'big')).to_bytes(nf * 8, 'big')
    frames = bytearray(nf * 9)
    frames[0::9] = ctls
    for j in range(8):
        frames[1 + j::9] = pairs[j::8]
    return frames


def bake(src, dst, loop=None, npred=4):
    x, rate = read_wav(src)
    if not x:
        sys.exit('k64bake adpcm: %s: empty' % src)
    if not 1 <= npred <= 8:
        sys.exit('k64bake adpcm: --npred 1..8')
    if loop is not None:
        if not 0 <= loop < len(x):
            sys.exit('k64bake adpcm: loop start %d outside 0..%d' % (loop, len(x) - 1))
        # loop start on a frame: silence before the attack; loop length a multiple of 16:
        # repeat the loop (exact, at most 16 copies)
        pad = (-loop) % 16
        x = [0] * pad + x
        loop += pad
        body = x[loop:]
        reps = 1
        while (len(body) * reps) % 16:
            reps += 1
        x = x[:loop] + body * reps
        nframes = len(x) // 16
        length = len(x)
    else:
        length = len(x)
        nframes = length // 16 + 1                       # the guard sample (len) is decoded
        x = x + [0] * (nframes * 16 - length)
    book = design_book(x, nframes, npred)

    ctls, nibs, states = encode_all(x, nframes, book)
    loop_state = [0] * 8 if loop is None else states[loop // 2:loop // 2 + 8]
    frames = pack_frames(ctls, nibs)

    cb = b''.join(struct.pack('>16h', *(p0 + p1)) for p0, p1 in book)
    hdr = struct.pack('>4s7I8h', b'K6A1', rate, length, NO_LOOP if loop is None else loop,
                      nframes, npred, 48, 48 + len(cb), *loop_state)
    assert len(hdr) == 48
    with open(dst, 'wb') as f:
        f.write(hdr + cb + bytes(frames) + bytes((-len(frames)) & 7))
    return nframes
