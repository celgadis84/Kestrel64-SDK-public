# Demo 87 PURGE: the music. Everything here is original and generated (dark synth / industrial):
# the instruments (looped tones + drums, one ROM-resident table, music.bin) and five songs written
# as Standard MIDI files (baked to .k64q by the MUSIC keyword). Deterministic; no recording and
# no existing tune is used. Usage: make_music.py <out dir>; writes music.bin, music_ids.h, mus_*.mid.
#
# music.bin (big endian): 'K87M', u32 count, count x { u32 off, u32 len, u32 loop_start
# (0xFFFFFFFF: one-shot), u32 rate }, samples at `off` (16-byte aligned, len + 1 samples: the
# last one is the mixer's guard sample).
import os
import struct
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', '..', 'tools'))
import k64music  # noqa: E402

SR = 22050
TONE_RATE = 14080             # a period of P samples plays 14080 / P Hz at the root key
rng = np.random.default_rng(87)
samples = []                  # (name, int16 array, loop_start or None, rate)


def add(name, x, loop=None, rate=SR):
    x = np.asarray(x, dtype=np.float64)
    samples.append((name, np.clip(np.round(x), -32767, 32767).astype(np.int16), loop, rate))


def norm(x, peak):
    return x * (peak / (np.max(np.abs(x)) or 1.0))


def lowpass(x, a):
    y = np.zeros_like(x)
    s = 0.0
    for i in range(len(x)):
        s += (x[i] - s) * a
        y[i] = s
    return y


def hipass(x, a):
    return x - lowpass(x, a)


def additive(period, loops, parts):
    """parts: (cycles per period, weight); every partial has a whole number of cycles per loop."""
    n = period * loops
    t = np.arange(n) / n
    v = np.zeros(n)
    for c, w in parts:
        v += w * np.sin(2 * np.pi * c * loops * t)
    return v


def make_instruments():
    # 0 bass: saw pushed into a soft clip (growl), root A2
    v = additive(128, 16, [(k, 1.0 / k ** 0.8) for k in range(1, 20)])
    add('TONE_BASS', norm(np.tanh(2.4 * v / np.max(np.abs(v))), 24000), 0, TONE_RATE)
    # 1 stab: 25% pulse, hollow and nasal, root A4
    d = 0.25
    v = additive(32, 16, [(k, np.sin(np.pi * k * d) / k) for k in range(1, 15)])
    add('TONE_STAB', norm(v, 22000), 0, TONE_RATE)
    # 2 lead: clipped saw, root A4
    v = additive(32, 16, [(k, 1.0 / k) for k in range(1, 15)])
    add('TONE_LEAD', norm(np.tanh(1.9 * v / np.max(np.abs(v))), 20000), 0, TONE_RATE)
    # 3 pad: dark, two detuned stacks (65 vs 64 cycles: ~27 cents beating), root A3
    n = 64 * 64
    t = np.arange(n) / n
    v = np.zeros(n)
    for k, w in enumerate((1, .6, .42, .3, .2, .12, .08, .05), 1):
        v += w * (np.sin(2 * np.pi * k * 64 * t) + np.sin(2 * np.pi * k * 65 * t + 1.3))
    add('TONE_PAD', norm(v, 18000), 0, TONE_RATE)
    # drums
    n = 5200
    t = np.arange(n)
    f = 44 + 170 * 2.0 ** (-t / 260.0)
    k = np.tanh(2.2 * np.sin(np.cumsum(2 * np.pi * f / SR))) * np.exp2(-t / 1300.0)
    k[:40] += rng.uniform(-1, 1, 40) * 0.5
    add('DRUM_KICK', norm(k, 29000))
    n = 6400
    t = np.arange(n)
    nz = hipass(rng.uniform(-1, 1, n), 0.25)
    s = 0.7 * nz * np.exp2(-t / 1100.0) + 0.5 * np.sin(2 * np.pi * 175 * t / SR) * np.exp2(-t / 420.0)
    add('DRUM_SNARE', norm(np.tanh(1.8 * s), 27000))
    n = 1800
    t = np.arange(n)
    add('DRUM_HAT', norm(np.diff(rng.uniform(-1, 1, n), prepend=0) * np.exp2(-t / 260.0), 12000))
    n = 9000
    t = np.arange(n) / SR
    v = sum(w * np.sin(2 * np.pi * 330 * r * t + p) for r, w, p in
            ((1.0, 1, 0), (1.47, .8, 1), (2.09, .7, 2), (2.56, .6, 3), (3.83, .5, 4), (5.21, .4, 5)))
    v = v * np.exp(-t / 0.11) + 0.4 * hipass(rng.uniform(-1, 1, n), 0.3) * np.exp(-t / 0.05)
    add('DRUM_CLANG', norm(v, 17000))
    n = 5200
    t = np.arange(n)
    f = 55 + 90 * 2.0 ** (-t / 700.0)
    add('DRUM_TOM', norm(np.tanh(1.5 * np.sin(np.cumsum(2 * np.pi * f / SR))) * np.exp2(-t / 1500.0), 24000))


# ---- songs -------------------------------------------------------------------------------------
PPQ = 96
S = PPQ // 4
BAR = 16 * S
DRUM = 9
BASS, STAB, LEAD, PAD = 0, 1, 2, 3
PENTA = [0, 3, 5, 7, 10]        # minor pentatonic
BASS_IV = {'0': 0, 'o': 12, '5': 7, 'b': 1, 't': 6, '3': 3, '7': 10, '8': 8}


class Song:
    def __init__(self, bpm, loop_bars):
        self.tempo = round(60000000 / bpm)
        self.loop_bars = loop_bars
        self.tracks = {}

    def tr(self, ch):
        return self.tracks.setdefault(ch, [])

    def setup(self, ch, program, vol, pan=64):
        tr = self.tr(ch)
        if ch != DRUM:
            tr.append((0, bytes([0xC0 | ch, program])))
        tr += [(0, bytes([0xB0 | ch, 7, vol])), (0, bytes([0xB0 | ch, 10, pan]))]

    def note(self, ch, tick, k, vel, dur):
        b = max(tick + 4, tick + dur - 4)
        self.tr(ch).append((tick, bytes([0x90 | ch, int(k), int(vel)])))
        self.tr(ch).append((b, bytes([0x80 | ch, int(k), 0])))

    def write(self, path):
        meta = [(0, b'\xFF\x51\x03' + self.tempo.to_bytes(3, 'big')),
                (0, b'\xFF\x06\x09loopStart'),
                (self.loop_bars * BAR, b'\xFF\x06\x07loopEnd')]
        k64music.write_smf(path, PPQ, [meta] + [self.tracks[c] for c in sorted(self.tracks)])


# drum keys: 36 kick, 38 snare, 42 hat, 49 clang, 45 tom
DRUMSTYLE = {
    'four': {36: 'X...X...X...X...', 38: '....X.......X...', 42: '..x...x...x...x.'},
    'drive': {36: 'X..xX..xX..xX.x.', 38: '....X.......X...', 42: 'x.x.x.x.x.x.x.x.'},
    'gallop': {36: 'X.xxX.xxX.xxX.xx', 38: '....X.......X..x', 42: 'x.x.x.x.x.x.x.x.'},
    'half': {36: 'X.......X.x.....', 38: '........X.......', 42: 'x...x...x...x...', 49: 'X...............'},
    'double': {36: 'XxXxXxXxXxXxXxXx', 38: '....X.......X...', 42: 'x.x.x.x.x.x.x.x.'},
    'calm': {36: 'X.......x.......', 42: '....x.......x...'},
}
FILL = {36: 'X.X.X.X.XXXXXXXX', 38: '....X.X.X.XXXXXX', 45: '................'}


def drum_bar(s, bar, style, fill, vel=1.0):
    pats = FILL if fill else DRUMSTYLE[style]
    for k, p in pats.items():
        for i, c in enumerate(p):
            if c != '.':
                s.note(DRUM, bar * BAR + i * S, k, (118 if c == 'X' else 80) * vel, S)
    if fill:
        s.note(DRUM, bar * BAR + 12 * S, 45, 110, 2 * S)
        s.note(DRUM, bar * BAR + 14 * S, 49, 96, 2 * S)


RHYTHMS = [[4, 4, 4, 4], [6, 2, 4, 4], [3, 3, 2, 4, 4], [2, 2, 4, 2, 2, 4], [8, 4, 4], [6, 2, 2, 2, 4], [4, 4, 8],
           [2, 2, 2, 2, 4, 4]]


def compose(cfg, path):
    r = np.random.default_rng(cfg['seed'])
    bars = cfg['bars']
    s = Song(cfg['bpm'], bars)
    t0 = cfg['tonic']
    s.setup(BASS, 0, 112, 60)
    s.setup(STAB, 1, cfg.get('stab_vol', 80), 86)
    s.setup(LEAD, 2, cfg.get('lead_vol', 92), 44)
    s.setup(PAD, 3, cfg.get('pad_vol', 80), 64)
    s.setup(DRUM, 0, cfg.get('drum_vol', 112))
    prog = cfg['prog']
    # lead phrase: 4 bars on the pentatonic scale, played twice (second time ends on the tonic)
    phrase = []
    idx = 7
    for b in range(4):
        rb = RHYTHMS[int(r.integers(len(RHYTHMS)))]
        out = []
        tick = 0
        for dur in rb:
            idx = int(np.clip(idx + int(r.choice([-2, -1, -1, 0, 1, 1, 2])), 3, 11))
            out.append((tick, idx, dur))
            tick += dur
        phrase.append(out)
    for b in range(bars):
        base = b * BAR
        root = t0 + prog[b % len(prog)]
        sect_b = b >= bars // 2
        last = (b % 8) == 7
        # bass: the riff, 16 steps
        riff = cfg['riff']
        for i, c in enumerate(riff):
            if c == '.':
                continue
            s.note(BASS, base + i * S, root + BASS_IV[c], 112 if i % 4 == 0 else 92, S if cfg.get('tight') else 2 * S - 6)
        # pad: root + fifth, a long swell every two bars
        if b % 2 == 0 or cfg.get('pad_bar'):
            dur = BAR if cfg.get('pad_bar') else 2 * BAR
            s.note(PAD, base, root + 24, 66, dur - 8)
            s.note(PAD, base, root + 31, 58, dur - 8)
        # stab sequencer: 16ths from the interval list, in section A and the second half's even bars
        stab = cfg.get('stab')
        if stab and (not sect_b or b % 2 == 1 or cfg.get('stab_all')) and not last:
            for i, iv in enumerate(stab):
                if iv is None:
                    continue
                s.note(STAB, base + i * S, root + 24 + iv, 84 if i % 4 == 0 else 62, S)
        # lead in the second half
        if sect_b or cfg.get('lead_all'):
            ph = phrase[b % 4]
            for tick, ix, dur in ph:
                k = t0 + 24 + 12 * (ix // 5) + PENTA[ix % 5] + (prog[b % len(prog)] if cfg.get('lead_follow') else 0)
                if last and tick == ph[-1][0]:
                    k = t0 + 24
                s.note(LEAD, base + tick * S, k, 100 if tick % 4 == 0 else 84, int(dur * S * cfg.get('legato', 0.9)))
        vel = 0.85 if (b < 2 and not cfg.get('no_intro')) else 1.0
        drum_bar(s, b, cfg['drums'], last, vel)
    s.write(path)


SONGS = {
    # MAP01-03: steady E-minor drive
    'mus_a': dict(seed=11, tonic=40, bpm=126, bars=16, prog=[0, 0, 3, 0, 0, 0, 10, 8],
                  riff='0.00.0o.0.00.0o5', stab=[0, None, 7, None, 12, None, 7, None, 15, None, 12, None, 7, None, 3, None],
                  drums='four', stab_vol=76, lead_vol=90),
    # MAP04-06: faster, galloping phrygian
    'mus_b': dict(seed=22, tonic=38, bpm=142, bars=16, prog=[0, 0, 1, 0, 0, 0, 8, 7],
                  riff='0.00.00.0.00.0b0', stab=[12, None, 12, 7, None, 12, None, 7, 12, None, 12, 15, None, 12, 7, None],
                  drums='gallop', tight=True, stab_vol=72, lead_vol=88, lead_follow=True, legato=0.8),
    # MAP07-09: slow, heavy half-time with tritones and clangs
    'mus_c': dict(seed=33, tonic=41, bpm=96, bars=16, prog=[0, 0, 6, 0, 0, 3, 6, 5],
                  riff='0.....0.0.t...0.', stab=[0, None, None, 7, None, None, 12, None, 0, None, None, 6, None, 3, None, None],
                  drums='half', pad_bar=True, pad_vol=88, lead_vol=86, stab_vol=70, legato=1.0, stab_all=True),
    # MAP10-12: fast and aggressive, doubled kicks
    'mus_d': dict(seed=44, tonic=44, bpm=156, bars=16, prog=[0, 0, 1, 0, 6, 6, 3, 1],
                  riff='00.00.0t00.00.b0', stab=[12, 12, None, 12, 15, None, 12, None, 18, 12, None, 12, 15, None, 7, None],
                  drums='double', tight=True, stab_vol=70, lead_vol=92, stab_all=True, lead_all=True, legato=0.75),
    # intermission: slow, sparse, cold
    'mus_inter': dict(seed=55, tonic=40, bpm=80, bars=8, prog=[0, 8, 5, 7], riff='0.......5.......', no_intro=True,
                      stab=None, drums='calm', pad_bar=True, pad_vol=92, lead_vol=84, lead_all=True, legato=1.0,
                      lead_follow=True, drum_vol=90),
}


# ---- output ------------------------------------------------------------------------------------
def write_bin(out_dir):
    n = len(samples)
    pos = (8 + 16 * n + 15) & ~15
    table = b''
    data = b''
    for name, x, loop, rate in samples:
        g = x[loop] if loop is not None else 0
        body = np.concatenate([x, np.array([g], dtype=np.int16)]).astype('>i2').tobytes()
        body += bytes((-len(body)) & 15)
        table += struct.pack('>IIII', pos + len(data), len(x), 0xFFFFFFFF if loop is None else loop, rate)
        data += body
    blob = b'K87M' + struct.pack('>I', n) + table
    blob += bytes((-len(blob)) & 15) + data
    with open(os.path.join(out_dir, 'music.bin'), 'wb') as f:
        f.write(blob)
    with open(os.path.join(out_dir, 'music_ids.h'), 'w', newline='\n') as f:
        f.write('// generated by make_music.py\n#pragma once\nenum {\n')
        for i, (name, _, _, _) in enumerate(samples):
            f.write('  M_%s = %d,\n' % (name, i))
        f.write('  M_COUNT = %d\n};\n' % n)
    return len(blob)


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    make_instruments()
    size = write_bin(out)
    for name, cfg in SONGS.items():
        compose(cfg, os.path.join(out, name + '.mid'))
    print('make_music: music.bin %d bytes, %d samples, %d songs' % (size, len(samples), len(SONGS)))


main()
