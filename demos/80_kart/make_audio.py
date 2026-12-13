# Demo 80 kart: every sound is made here (original, procedural, deterministic): the songs
# (standard MIDI files, baked to .k64q by the MUSIC keyword) and audio.bin, a ROM-resident table
# of s16 mono samples: the music instruments (looped tones, drums), the engine loops and the
# one-shot effects. Usage: make_audio.py <out dir>; writes audio.bin, audio_ids.h, mus_*.mid.
#
# audio.bin (big endian): 'K80A', u32 count, count x { u32 off, u32 len, u32 loop_start
# (0xFFFFFFFF: one-shot), u32 rate }, samples at `off` (16-byte aligned, len + 1 samples: the
# last one is the mixer's guard sample).
import math
import os
import struct
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', '..', 'tools'))
import k64music  # noqa: E402

SR = 22050                    # effects and drums
TONE_RATE = 14080             # a period of P samples plays 14080 / P Hz at the root key
LOOP_PERIODS = 16
rng = np.random.default_rng(80)
samples = []                  # (name, int16 array, loop_start or None, rate)


def add(name, x, loop=None, rate=SR, peak=None):
    x = np.asarray(x, dtype=np.float64)
    if peak:
        m = np.max(np.abs(x)) or 1.0
        x = x * (peak / m)
    samples.append((name, np.clip(np.round(x), -32767, 32767).astype(np.int16), loop, rate))


def t_of(n, rate=SR):
    return np.arange(n) / rate


def lowpass(x, a):
    y = np.zeros_like(x)
    s = 0.0
    for i in range(len(x)):
        s += (x[i] - s) * a
        y[i] = s
    return y


def circ_lowpass(x, a):
    """Low-pass that wraps around (two turns, keeps the second): the result loops seamlessly."""
    y = lowpass(np.concatenate([x, x]), a)
    return y[len(x):]


def env_ad(n, a, d, rate=SR):
    t = t_of(n, rate)
    e = np.minimum(1.0, t / max(a, 1e-4)) * np.exp(-t / d)
    fade = np.minimum(1.0, (n - np.arange(n)) / (0.004 * rate))
    return e * fade


def sweep(f0, f1, n, rate=SR, expo=True):
    t = np.arange(n) / n
    f = f0 * (f1 / f0) ** t if expo else f0 + (f1 - f0) * t
    return np.sin(2 * np.pi * np.cumsum(f) / rate)


# ---- music instruments (programs of the songs) --------------------------------------------------
def tone(period, harm, amp):
    t = np.arange(period)
    v = np.zeros(period)
    for k, h in enumerate(harm):
        if (k + 1) * 2 < period:
            v += h * np.sin(2 * np.pi * (k + 1) * t / period)
    v = v * amp / np.max(np.abs(v))
    return np.tile(v, LOOP_PERIODS)


def make_instruments():
    h_square = [1, 0, .33, 0, .2, 0, .14, 0, .09]
    h_saw = [1, .5, .33, .25, .2, .16, .14, .12, .1, .09, .08]
    h_pad = [1, .45, .3, .12, .08, .05]
    h_mallet = [1, 0, 0, .28, 0, .04]
    h_epiano = [1, .32, .1, .04, 0, 0, .03]
    # program 0 square, 1 saw bass, 2 pad, 3 marimba, 4 e-piano, 5 saw lead, 6 saw pluck
    add('TONE_SQUARE', tone(32, h_square, 20000), 0, TONE_RATE)
    add('TONE_BASS', tone(128, h_saw, 24000), 0, TONE_RATE)
    add('TONE_PAD', tone(64, h_pad, 18000), 0, TONE_RATE)
    add('TONE_MALLET', tone(32, h_mallet, 22000), 0, TONE_RATE)
    add('TONE_EPIANO', tone(32, h_epiano, 22000), 0, TONE_RATE)
    add('TONE_SAW', tone(32, h_saw[:7], 20000), 0, TONE_RATE)
    add('TONE_PLUCK', tone(32, h_saw[:7], 20000), 0, TONE_RATE)
    # drums
    n = 4000
    t = np.arange(n)
    f = 48 + 120 * 2.0 ** (-t / 300.0)
    k = np.sin(np.cumsum(2 * np.pi * f / SR)) * np.exp2(-t / 1100.0)
    k[:60] += rng.uniform(-1, 1, 60) * 0.3
    add('DRUM_KICK', k * 28000)
    n = 5000
    t = np.arange(n)
    nz = lowpass(rng.uniform(-1, 1, n), 0.55)
    s = 0.55 * nz * np.exp2(-t / 900.0) + 0.45 * np.sin(2 * np.pi * 185 * t / SR) * np.exp2(-t / 350.0)
    add('DRUM_SNARE', s * 26000)
    n = 6000
    t = np.arange(n)
    nz = rng.uniform(-1, 1, n)
    hp = np.diff(nz, prepend=0)
    add('DRUM_HAT', hp[:1600] * 9000 * np.exp2(-t[:1600] / 220.0))
    add('DRUM_OHAT', hp * 7000 * np.exp2(-t / 1500.0))
    n = 4000
    t = np.arange(n)
    nz = rng.uniform(-1, 1, n)
    hp = nz - lowpass(nz, 0.4)
    b = np.where(t < 900, t % 300, t - 900)
    e = np.exp2(-b / np.where(t < 900, 60.0, 500.0))
    add('DRUM_CLAP', hp * e * 22000)


# ---- engine loops: the loop holds C cycles of the fundamental, so the pitch is step x f0 -------
ENG_N = 2048


def engine(cycles, harm, noise_amt, noise_lp, mod_cycles, mod_depth, seed):
    r = np.random.default_rng(seed)
    t = np.arange(ENG_N) / ENG_N
    v = np.zeros(ENG_N)
    for k, w in harm:
        v += w * np.sin(2 * np.pi * (k * cycles * t + r.uniform()))
    v *= 1.0 + mod_depth * np.cos(2 * np.pi * mod_cycles * t)
    nz = circ_lowpass(r.uniform(-1, 1, ENG_N), noise_lp)
    nz = nz / (np.max(np.abs(nz)) or 1)
    v = v / np.max(np.abs(v)) + noise_amt * nz * (1.0 + 0.5 * np.cos(2 * np.pi * mod_cycles * t))
    return v


def make_engines():
    # car: exhaust harmonics with a firing pulse (half the fundamental), a bit of rasp
    car = engine(8, [(1, 1.0), (2, .8), (3, .7), (4, .55), (5, .4), (6, .3), (7, .22), (8, .15), (10, .1), (12, .06)],
                 0.10, 0.35, 4, 0.35, 11)
    add('ENG_CAR', car, 0, SR, peak=15000)
    # boat: low burble, lots of filtered noise that swells with the propeller
    boat = engine(5, [(1, 1.0), (2, .5), (3, .3), (4, .15)], 0.7, 0.12, 5, 0.5, 12)
    add('ENG_BOAT', boat, 0, SR, peak=15000)
    # aircraft: turbine whine over a hiss
    air = engine(24, [(1, 1.0), (2, .5), (3, .55), (5, .25), (7, .12)], 0.55, 0.5, 24, 0.12, 13)
    nz = np.diff(np.concatenate([air[-1:], air]))
    add('ENG_AIR', air + 0.25 * nz, 0, SR, peak=15000)


# ---- one-shot effects ------------------------------------------------------------------------
def bell(f, n, decay=0.12):
    t = t_of(n)
    return (np.sin(2 * np.pi * f * t) + 0.35 * np.sin(2 * np.pi * 2.01 * f * t)
            + 0.15 * np.sin(2 * np.pi * 3.97 * f * t)) * env_ad(n, 0.002, decay)


def place(buf, x, at):
    i = int(at * SR)
    buf[i:i + len(x)] += x[:len(buf) - i]


def brass(f, n, a=0.01, rel=0.25):
    t = t_of(n)
    v = sum(np.sin(2 * np.pi * k * f * t) / k for k in range(1, 9) if k * f < SR / 2.2)
    e = np.minimum(1.0, t / a) * np.minimum(1.0, (n / SR - t) / rel)
    return v * e


def hz(m):
    return 440.0 * 2 ** ((m - 69) / 12.0)


def make_sfx():
    # boost: rising rush plus a sweep
    n = int(0.9 * SR)
    t = t_of(n)
    nz = rng.uniform(-1, 1, n)
    rush = np.zeros(n)
    s = 0.0
    for i in range(n):
        a = 0.08 + 0.5 * min(1.0, i / (0.5 * SR))
        s += (nz[i] - s) * a
        rush[i] = s
    e = np.minimum(1.0, t / 0.25) * np.exp(-np.maximum(0, t - 0.35) / 0.25)
    add('SFX_BOOST', (rush * 1.4 + 0.5 * sweep(160, 900, n)) * e, peak=22000)
    # pickup: two chimes
    b = np.zeros(int(0.5 * SR))
    place(b, bell(1318.5, int(0.3 * SR)), 0.0)
    place(b, bell(1760.0, int(0.4 * SR), 0.16), 0.08)
    add('SFX_PICKUP', b, peak=20000)
    # hit: thump, noise burst and a wobbling falling tone
    n = int(0.75 * SR)
    t = t_of(n)
    thump = sweep(170, 45, n) * np.exp(-t / 0.18)
    burst = lowpass(rng.uniform(-1, 1, n), 0.3) * np.exp(-t / 0.12)
    fall = sweep(720, 180, n) * (0.6 + 0.4 * np.sin(2 * np.pi * 18 * t)) * np.exp(-t / 0.3)
    add('SFX_HIT', 1.0 * thump + 0.9 * burst + 0.35 * fall, peak=26000)
    # launch: falling whoosh
    n = int(0.5 * SR)
    t = t_of(n)
    nz = rng.uniform(-1, 1, n)
    wh = np.zeros(n)
    s = 0.0
    for i in range(n):
        s += (nz[i] - s) * (0.5 - 0.42 * i / n)
        wh[i] = s
    add('SFX_LAUNCH', (wh + 0.4 * sweep(900, 260, n)) * env_ad(n, 0.01, 0.2), peak=20000)
    # drop: a soft thunk
    n = int(0.25 * SR)
    t = t_of(n)
    add('SFX_DROP', sweep(130, 55, n) * np.exp(-t / 0.07) + 0.3 * lowpass(rng.uniform(-1, 1, n), 0.2) * np.exp(-t / 0.03),
        peak=20000)
    # countdown beep, go, lap
    n = int(0.22 * SR)
    t = t_of(n)
    sq = np.sin(2 * np.pi * 440 * t) + 0.3 * np.sin(2 * np.pi * 1320 * t)
    add('SFX_BEEP', sq * np.minimum(1, t / 0.005) * np.minimum(1, (n / SR - t) / 0.02), peak=18000)
    n = int(0.65 * SR)
    t = t_of(n)
    sq = np.sin(2 * np.pi * 880 * t) + 0.3 * np.sin(2 * np.pi * 2640 * t) + 0.2 * np.sin(2 * np.pi * 1320 * t)
    add('SFX_GO', sq * np.minimum(1, t / 0.005) * np.exp(-np.maximum(0, t - 0.3) / 0.12) * np.minimum(1, (n / SR - t) / 0.03),
        peak=20000)
    b = np.zeros(int(0.6 * SR))
    for i, m in enumerate((84, 88, 91)):
        place(b, bell(hz(m), int(0.35 * SR), 0.15), 0.1 * i)
    add('SFX_LAP', b, peak=20000)
    # menu
    n = int(0.05 * SR)
    t = t_of(n)
    add('SFX_MOVE', np.sin(2 * np.pi * 660 * t) * np.minimum(1, (n / SR - t) / 0.02), peak=14000)
    b = np.zeros(int(0.2 * SR))
    place(b, bell(hz(79), int(0.12 * SR), 0.06), 0.0)
    place(b, bell(hz(86), int(0.14 * SR), 0.07), 0.07)
    add('SFX_OK', b, peak=17000)
    b = np.zeros(int(0.2 * SR))
    place(b, bell(hz(72), int(0.1 * SR), 0.05), 0.0)
    place(b, bell(hz(65), int(0.14 * SR), 0.07), 0.07)
    add('SFX_BACK', b, peak=15000)
    # finish fanfare
    b = np.zeros(int(1.9 * SR))
    for at, m, d in ((0.0, 67, .15), (0.17, 72, .15), (0.34, 76, .15), (0.51, 79, .32)):
        place(b, brass(hz(m), int(d * SR)), at)
    for m in (72, 76, 79, 84):
        place(b, brass(hz(m), int(1.0 * SR), 0.02, 0.5) * 0.6, 0.9)
    add('SFX_FANFARE', b, peak=22000)


# ---- songs -------------------------------------------------------------------------------------
PPQ = 96
S = PPQ // 4
BAR = 16 * S
DRUM = 9
MAJOR = [0, 2, 4, 5, 7, 9, 11]
MINOR = [0, 2, 3, 5, 7, 8, 10]


class Song:
    def __init__(self, bpm, loop_bars, swing=0):
        self.tempo = round(60000000 / bpm)
        self.loop_bars = loop_bars
        self.swing = swing
        self.tracks = {}

    def tr(self, ch):
        return self.tracks.setdefault(ch, [])

    def setup(self, ch, program, vol, pan=64):
        tr = self.tr(ch)
        if ch != DRUM:
            tr.append((0, bytes([0xC0 | ch, program])))
        tr += [(0, bytes([0xB0 | ch, 7, vol])), (0, bytes([0xB0 | ch, 10, pan]))]

    def note(self, ch, tick, k, vel, dur):
        if self.swing and (tick % PPQ) == PPQ // 2:
            tick += self.swing
        b = max(tick + 4, tick + dur - 4)
        self.tr(ch).append((tick, bytes([0x90 | ch, int(k), int(vel)])))
        self.tr(ch).append((b, bytes([0x80 | ch, int(k), 0])))

    def write(self, path):
        meta = [(0, b'\xFF\x51\x03' + self.tempo.to_bytes(3, 'big')),
                (BAR, b'\xFF\x06\x09loopStart'),
                ((1 + self.loop_bars) * BAR, b'\xFF\x06\x07loopEnd')]
        k64music.write_smf(path, PPQ, [meta] + [self.tracks[c] for c in sorted(self.tracks)])


DRUMSTYLE = {
    'rock': {36: ['X...X...X...X...', 'X...X...X...X.X.'], 38: ['....X.......X...', '....X.......X.XX'],
             42: ['x.x.x.x.x.x.x.x.'] * 2, 46: ['..............x.', '................']},
    'drive': {36: ['X..xX..xX..xX..x', 'X..xX..xX..xX.xx'], 38: ['....X.......X...', '....X...X...X.XX'],
              42: ['xxxxxxxxxxxxxxxx'] * 2, 46: ['..x...x...x...x.', '................']},
    'skank': {36: ['X.......x.......', 'X.......x...x.x.'], 38: ['........X.......', '........X...X.XX'],
              42: ['x.x.x.x.x.x.x.x.'] * 2, 46: ['..............x.', '................']},
    'light': {36: ['X.......X.......', 'X.......X.....x.'], 39: ['....x.......x...', '....x.......xxx.'],
              42: ['x.x.x.x.x.x.x.x.'] * 2},
    'four': {36: ['X...X...X...X...'] * 2, 39: ['....x.......x...', '....x...x...x.xx'],
             42: ['..x...x...x...x.'] * 2, 46: ['..x...x...x...x.', '................']},
}


def drum_bar(s, bar, style, fill, vel=1.0):
    for k, pats in DRUMSTYLE[style].items():
        p = pats[1 if fill and len(pats) > 1 else 0]
        for i, c in enumerate(p):
            if c != '.':
                s.note(DRUM, bar * BAR + i * S, k, (118 if c == 'X' else 84) * vel, S)


RHYTHMS = [[4, 4, 4, 4], [6, 2, 4, 4], [4, 2, 2, 4, 4], [2, 2, 4, 2, 2, 4], [8, 4, 4], [3, 3, 2, 4, 4],
           [2, 2, 2, 2, 4, 4], [6, 2, 2, 2, 4], [4, 4, 8], [2, 2, 4, 4, 2, 2]]


def compose(cfg, path):
    r = np.random.default_rng(cfg['seed'])
    sc = MINOR if cfg['minor'] else MAJOR
    tonic = cfg['tonic']
    prog = cfg['prog']
    s = Song(cfg['bpm'], 8, cfg.get('swing', 0))
    lead_ch, bass_ch, arp_ch, pad_ch = 0, 1, 2, 3
    s.setup(lead_ch, cfg['lead'], cfg.get('lead_vol', 100), 58)
    s.setup(bass_ch, 1, 112)
    if cfg.get('arp') is not None:
        s.setup(arp_ch, cfg['arp'], cfg.get('arp_vol', 74), 84)
    s.setup(pad_ch, 2, 70, 44)
    s.setup(DRUM, 0, cfg.get('drum_vol', 104))

    def midi(idx):                      # scale index (may exceed 7) -> midi key
        return tonic + 12 * (idx // 7) + sc[idx % 7]

    def triad(d):
        return [midi(d + 0), midi(d + 2), midi(d + 4)]

    # intro bar: pad swell, drum build
    for k in triad(prog[0]):
        s.note(pad_ch, 0, k, 66, BAR)
    drum_bar(s, 0, cfg['drums'], True, 0.8)
    # melody: 4 bars, repeated, with new first/last bars of each half
    def gen_bar(prev, d, rhythm, final):
        out = []
        idx = prev
        chord = {d % 7, (d + 2) % 7, (d + 4) % 7}
        tick = 0
        for j, dur in enumerate(rhythm):
            if j == 0:
                cands = [i for i in range(7, 17) if i % 7 in chord]
                idx = min(cands, key=lambda i: abs(i - prev) + r.uniform(0, 2))
            else:
                idx = int(np.clip(idx + int(r.choice([-2, -1, -1, 1, 1, 2, 0])), 6, 17))
            if final and j == len(rhythm) - 1:
                idx = min([i for i in range(7, 17) if i % 7 == 0], key=lambda i: abs(i - idx))
            out.append((tick, idx, dur))
            tick += dur
        return out

    phrase = []
    prev = 9
    for b in range(4):
        rb = RHYTHMS[int(r.integers(len(RHYTHMS)))] if b < 3 else RHYTHMS[int(r.integers(len(RHYTHMS)))]
        notes = gen_bar(prev, prog[b], rb, False)
        prev = notes[-1][1]
        phrase.append(notes)
    last = gen_bar(prev, prog[7], RHYTHMS[int(r.integers(len(RHYTHMS)))], True)
    bars = phrase + phrase[:3] + [last]
    # second half transposed by chord, not by notes: keep the pitches, re-snap bar 4's first note
    for b in range(8):
        base = (1 + b) * BAR
        for tick, idx, dur in bars[b]:
            legato = cfg.get('legato', 0.92)
            s.note(lead_ch, base + tick * S, midi(idx), 100 if tick % 4 == 0 else 86, int(dur * S * legato))
    for b in range(8):
        base = (1 + b) * BAR
        d = prog[b]
        root = midi(d) - 12
        ks = triad(d)
        style = cfg['bass']
        if style == 'eighth':
            for e in range(8):
                s.note(bass_ch, base + e * 2 * S, root + (12 if e % 2 else 0), 110 if e % 2 == 0 else 90, 2 * S - 6)
        elif style == 'skank':
            s.note(bass_ch, base, root, 110, 5 * S)
            s.note(bass_ch, base + 6 * S, root + 7, 90, 2 * S)
            s.note(bass_ch, base + 8 * S, root, 100, 3 * S)
            s.note(bass_ch, base + 12 * S, root + 12, 85, 2 * S)
            s.note(bass_ch, base + 14 * S, root + 7, 80, 2 * S)
        else:                            # 'four': root on the beat, fifth between
            for q in range(4):
                s.note(bass_ch, base + q * 4 * S, root if q % 2 == 0 else root + 7, 104, 3 * S)
        if cfg.get('arp') is not None:
            arp = [ks[0], ks[1], ks[2], ks[1], ks[0] + 12, ks[2], ks[1], ks[2]]
            step = cfg.get('arp_step', 1)
            for n in range(0, 16, step):
                s.note(arp_ch, base + n * S, arp[(n // step) % 8] + 12, 78 if n % 4 == 0 else 60, step * S)
        if cfg.get('skank'):
            for q in (2, 6, 10, 14):
                for k in ks:
                    s.note(arp_ch, base + q * S, k + 12, 70, S + S // 2)
        if b % 2 == 0:
            for k in ks:
                s.note(pad_ch, base, k, 58, 2 * BAR - 8)
        drum_bar(s, 1 + b, cfg['drums'], b % 4 == 3)
    s.write(path)


SONGS = {
    # name: cfg (tonic midi, mode, bpm, programs: 0 square 3 marimba 4 e-piano 5 saw 6 pluck)
    'mus_menu': dict(seed=1, tonic=60, minor=False, bpm=104, lead=3, lead_vol=108, arp=4, skank=True, arp_vol=80,
                     prog=[0, 4, 5, 3, 0, 4, 3, 4], drums='light', bass='skank', legato=0.88),
    'mus_race0': dict(seed=2, tonic=57, minor=True, bpm=138, lead=5, lead_vol=96, arp=6, prog=[0, 5, 2, 6, 0, 5, 3, 4],
                      drums='drive', bass='eighth'),
    'mus_race1': dict(seed=3, tonic=62, minor=False, bpm=122, lead=0, lead_vol=86, arp=6, arp_step=2,
                      prog=[0, 3, 4, 0, 0, 3, 4, 4], drums='rock', bass='four'),
    'mus_race2': dict(seed=4, tonic=67, minor=False, bpm=112, lead=4, lead_vol=104, arp=6, arp_step=2, arp_vol=62,
                      prog=[0, 4, 5, 2, 3, 0, 3, 4], drums='four', bass='four', legato=1.0),
    'mus_race3': dict(seed=5, tonic=60, minor=False, bpm=116, lead=3, lead_vol=108, arp=4, skank=True,
                      prog=[0, 4, 5, 3, 0, 4, 3, 0], drums='skank', bass='skank', swing=6, legato=0.85),
    'mus_race4': dict(seed=6, tonic=64, minor=True, bpm=148, lead=0, lead_vol=92, arp=6, prog=[0, 0, 5, 6, 0, 0, 3, 4],
                      drums='drive', bass='eighth', legato=0.8),
}


# ---- output ------------------------------------------------------------------------------------
def write_bin(out_dir):
    n = len(samples)
    pos = 8 + 16 * n
    pos = (pos + 15) & ~15
    table = b''
    data = b''
    for name, x, loop, rate in samples:
        g = x[loop] if loop is not None else 0
        body = np.concatenate([x, np.array([g], dtype=np.int16)]).astype('>i2').tobytes()
        body += bytes((-len(body)) & 15)
        table += struct.pack('>IIII', pos + len(data), len(x), 0xFFFFFFFF if loop is None else loop, rate)
        data += body
    blob = b'K80A' + struct.pack('>I', n) + table
    blob += bytes((-len(blob)) & 15) + data
    with open(os.path.join(out_dir, 'audio.bin'), 'wb') as f:
        f.write(blob)
    with open(os.path.join(out_dir, 'audio_ids.h'), 'w', newline='\n') as f:
        f.write('// generated by make_audio.py\n#pragma once\nenum {\n')
        for i, (name, _, _, _) in enumerate(samples):
            f.write('  A_%s = %d,\n' % (name, i))
        f.write('  A_COUNT = %d\n};\n' % n)
    return len(blob)


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    make_instruments()
    make_engines()
    make_sfx()
    size = write_bin(out)
    for name, cfg in SONGS.items():
        compose(cfg, os.path.join(out, name + '.mid'))
    print('make_audio: audio.bin %d bytes, %d samples, %d songs' % (size, len(samples), len(SONGS)))


main()
