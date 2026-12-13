# Generates the showcase songs (original, deterministic, committed): sea.mid (100), drive.mid
# (101), city.mid (104). One intro bar, then a looped section (loopStart / loopEnd markers).
# Instruments are the programs of demos/common/showcase_music.c:
#   0 square lead  1 saw bass  2 pad  3 marimba  4 electric piano  5 saw lead  6 saw pluck
#   drums (channel 10): 36 kick  38 snare  39 clap  42 closed hat  46 open hat
# Melodies are written in sixteenth notes: "E5:3 G5:3 r:2" = E5 for 3/16, G5 3/16, rest 2/16.
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', 'tools'))
import k64music  # noqa: E402

PPQ = 96
S = PPQ // 4                  # sixteenth
BAR = 16 * S
NOTE = {'C': 0, 'D': 2, 'E': 4, 'F': 5, 'G': 7, 'A': 9, 'B': 11}
DRUM = 9


def key(name):
    n = NOTE[name[0]]
    i = 1
    if name[i] == '#':
        n += 1; i += 1
    elif name[i] == 'b':
        n -= 1; i += 1
    return 12 * (int(name[i:]) + 1) + n


class Song:
    def __init__(self, bpm, loop_bars, swing=0):
        self.tempo = round(60000000 / bpm)
        self.loop_bars = loop_bars
        self.swing = swing            # ticks added to the off-beat eighths
        self.tracks = {}

    def tr(self, ch):
        return self.tracks.setdefault(ch, [])

    def t(self, tick):
        if self.swing and tick % (2 * PPQ // 2) == PPQ // 2:   # an off-beat eighth
            return tick + self.swing
        return tick

    def setup(self, ch, program, vol, pan=64):
        tr = self.tr(ch)
        if ch != DRUM:
            tr.append((0, bytes([0xC0 | ch, program])))
        tr += [(0, bytes([0xB0 | ch, 7, vol])), (0, bytes([0xB0 | ch, 10, pan]))]

    def note(self, ch, tick, k, vel, dur):
        a = self.t(tick)
        b = max(a + 4, self.t(tick + dur) - 4)
        self.tr(ch).append((a, bytes([0x90 | ch, k, vel])))
        self.tr(ch).append((b, bytes([0x80 | ch, k, 0])))

    def line(self, ch, bar, text, vel=96, legato=1.0):
        """A melody line from bar `bar` (absolute): returns the 16ths used."""
        tick = bar * BAR
        used = 0
        for tok in text.split():
            name, d = tok.split(':')
            d = int(d)
            if name != 'r':
                accent = 10 if tick % PPQ == 0 else 0
                self.note(ch, tick, key(name), min(127, vel + accent), int(d * S * legato))
            tick += d * S
            used += d
        return used

    def melody(self, ch, bar0, bars, vel=96, legato=1.0):
        for i, text in enumerate(bars):
            used = self.line(ch, bar0 + i, text, vel, legato)
            assert used == 16, (i, text, used)

    def write(self, name):
        meta = [(0, b'\xFF\x51\x03' + self.tempo.to_bytes(3, 'big')),
                (BAR, b'\xFF\x06\x09loopStart'),
                ((1 + self.loop_bars) * BAR, b'\xFF\x06\x07loopEnd')]
        tracks = [meta] + [self.tracks[c] for c in sorted(self.tracks)]
        k64music.write_smf(os.path.join(HERE, name), PPQ, tracks)


def chord_keys(names):
    return [key(n) for n in names.split()]


def drums(song, bar, pattern):
    """pattern: {drum key: (16-char string of '.', 'x' (hit), 'X' (accent))}"""
    for k, p in pattern.items():
        assert len(p) == 16
        for i, c in enumerate(p):
            if c != '.':
                song.note(DRUM, bar * BAR + i * S, k, 118 if c == 'X' else 84, S)


# ---- 100 sea: sunny, marimba over a reggae-ish skank, C major, 112 bpm ---------------------
def sea():
    s = Song(112, 16)
    s.setup(0, 3, 110, 52)        # marimba melody
    s.setup(1, 1, 112)            # bass
    s.setup(2, 4, 84, 80)         # e-piano skank
    s.setup(3, 2, 70, 40)         # pad
    s.setup(DRUM, 0, 100)
    prog = ['C', 'G', 'Am', 'F', 'C', 'G', 'F', 'G', 'Am', 'Em', 'F', 'C', 'Dm', 'G', 'C', 'G']
    voic = {'C': 'C4 E4 G4', 'G': 'B3 D4 G4', 'Am': 'C4 E4 A4', 'F': 'C4 F4 A4', 'Em': 'B3 E4 G4',
            'Dm': 'D4 F4 A4'}
    root = {'C': 'C2', 'G': 'G2', 'Am': 'A2', 'F': 'F2', 'Em': 'E2', 'Dm': 'D2'}
    # intro: pad on C, a marimba pickup
    for k in chord_keys(voic['C']):
        s.note(3, 0, k, 70, BAR)
    s.line(0, 0, 'r:8 G4:2 A4:2 B4:2 D5:2', 90)
    s.melody(0, 1, [
        'E5:3 G5:3 C6:2 B5:2 G5:2 E5:4', 'D5:3 G5:3 B5:2 A5:2 G5:2 D5:4',
        'C5:3 E5:3 A5:2 G5:2 E5:2 C5:4', 'A4:2 C5:2 F5:4 E5:2 D5:2 C5:4',
        'E5:3 G5:3 C6:2 D6:2 E6:2 C6:4', 'B5:3 D6:3 B5:2 A5:2 G5:2 D5:4',
        'A5:4 G5:2 F5:2 E5:4 D5:4', 'D5:2 E5:2 F5:2 G5:2 B5:4 r:4',
        'A5:6 G5:2 E5:4 C5:4', 'B4:4 E5:4 G5:4 B5:4',
        'C6:6 A5:2 F5:4 A5:4', 'G5:8 E5:4 C5:4',
        'D5:3 F5:3 A5:2 C6:4 A5:4', 'B5:3 G5:3 D5:2 G5:4 B5:4',
        'C6:4 B5:2 A5:2 G5:4 E5:4', 'D5:4 G5:4 B5:4 D6:4'], 100, 0.9)
    for i, c in enumerate(prog):
        bar = 1 + i
        r = key(root[c])
        # bass: root on 1, fifth on the "and" of 2, root an octave up on 4
        s.note(1, bar * BAR, r, 110, 5 * S)
        s.note(1, bar * BAR + 6 * S, r + 7, 90, 2 * S)
        s.note(1, bar * BAR + 8 * S, r, 100, 3 * S)
        s.note(1, bar * BAR + 12 * S, r + 12, 85, 2 * S)
        s.note(1, bar * BAR + 14 * S, r + 7, 80, 2 * S)
        # skank: e-piano chord on the off-beats
        for b in (2, 6, 10, 14):
            for k in chord_keys(voic[c]):
                s.note(2, bar * BAR + b * S, k + 12, 72, S + S // 2)
        if i % 4 == 0:
            for k in chord_keys(voic[c]):
                s.note(3, bar * BAR, k, 60, 4 * BAR - 8)
        fill = i % 8 == 7
        drums(s, bar, {36: 'X.......x.......' if not fill else 'X.......x...x.x.',
                       38: '........X.......' if not fill else '........X...X.XX',
                       42: 'x.x.x.x.x.x.x.x.',
                       46: '..............x.' if not fill else '................'})
    s.write('sea.mid')


# ---- 101 drive: synth-rock, A minor, 132 bpm, driving eighth bass and arpeggios -----------
def drive():
    s = Song(132, 16)
    s.setup(0, 5, 100, 60)        # saw lead
    s.setup(1, 1, 118)            # bass
    s.setup(2, 6, 76, 84)         # arpeggio pluck
    s.setup(3, 2, 72, 44)         # pad
    s.setup(DRUM, 0, 108)
    prog = ['Am', 'Am', 'F', 'F', 'C', 'C', 'G', 'G', 'Dm', 'Dm', 'F', 'F', 'Am', 'Am', 'E', 'E']
    voic = {'Am': 'A3 C4 E4', 'F': 'A3 C4 F4', 'C': 'G3 C4 E4', 'G': 'G3 B3 D4', 'Dm': 'A3 D4 F4',
            'E': 'G#3 B3 E4'}
    root = {'Am': 'A1', 'F': 'F1', 'C': 'C2', 'G': 'G1', 'Dm': 'D2', 'E': 'E2'}
    # intro: drum build-up and the pad swelling on Am
    for k in chord_keys(voic['Am']):
        s.note(3, 0, k, 64, BAR)
    drums(s, 0, {36: 'X...X...X...X...', 38: '............x.xX', 42: '..x...x...x...x.'})
    lead = ['A5:12 C6:4', 'B5:8 G5:8', 'A5:12 F5:4', 'E5:16',
            'G5:12 E5:4', 'C6:8 D6:8', 'B5:16', 'D6:8 B5:8',
            'A5:8 F5:8', 'D6:12 C6:4', 'C6:8 A5:8', 'F5:16',
            'E6:12 D6:4', 'C6:8 B5:8', 'B5:16', 'G#5:12 r:4']
    s.melody(0, 1, lead, 98, 0.97)
    for i, c in enumerate(prog):
        bar = 1 + i
        r = key(root[c])
        for e in range(8):            # eighth-note bass, octave on the off-beats
            s.note(1, bar * BAR + e * 2 * S, r + (12 if e % 2 else 0), 112 if e % 2 == 0 else 92, 2 * S - 6)
        ks = chord_keys(voic[c])
        arp = [ks[0], ks[1], ks[2], ks[1], ks[0] + 12, ks[2], ks[1], ks[2]]
        for n in range(16):            # sixteenth arpeggio, an octave up
            s.note(2, bar * BAR + n * S, arp[n % 8] + 12, 80 if n % 4 == 0 else 62, S)
        if i % 2 == 0:
            for k in ks:
                s.note(3, bar * BAR, k, 58, 2 * BAR - 8)
        fill = i % 4 == 3
        drums(s, bar, {36: 'X...X...X...X...' if not fill else 'X...X...X...X.X.',
                       38: '....X.......X...' if not fill else '....X.......X.XX',
                       42: 'x.x.x.x.x.x.x.x.' if i < 8 else 'xxxxxxxxxxxxxxxx',
                       46: '..............x.' if not fill else '................'})
    s.write('drive.mid')


# ---- 104 city: laid-back jazz-funk, D dorian, 92 bpm, swung ---------------------------------
def city():
    s = Song(92, 8, swing=14)
    s.setup(0, 0, 92, 70)         # soft square lead
    s.setup(1, 1, 116)            # bass
    s.setup(2, 4, 96, 56)         # e-piano chords
    s.setup(DRUM, 0, 96)
    prog = ['Dm7', 'G7', 'Cmaj7', 'Am7', 'Dm7', 'G7', 'Cmaj7', 'A7']
    voic = {'Dm7': 'F3 A3 C4 E4', 'G7': 'F3 B3 D4', 'Cmaj7': 'E3 G3 B3 D4', 'Am7': 'G3 C4 E4',
            'A7': 'G3 C#4 E4'}
    walk = {'Dm7': 'D2 F2 A2 C3', 'G7': 'G1 B1 D2 F2', 'Cmaj7': 'C2 E2 G2 B2', 'Am7': 'A1 C2 E2 G2',
            'A7': 'A1 C#2 E2 G2'}
    for k in chord_keys(voic['Dm7']):
        s.note(2, 0, k, 70, BAR - 8)
    drums(s, 0, {42: 'x.x.x.x.x.x.x.x.', 38: '..............x.'})
    s.melody(0, 1, [
        'r:4 F5:2 A5:2 C6:4 A5:4', 'B5:6 A5:2 G5:4 F5:4',
        'E5:8 G5:4 B5:4', 'A5:12 r:4',
        'r:4 D6:2 C6:2 A5:4 F5:4', 'G5:4 A5:2 B5:2 D6:8',
        'E6:6 D6:2 B5:4 G5:4', 'A5:8 C#6:4 r:4'], 92, 0.85)
    for i, c in enumerate(prog):
        bar = 1 + i
        w = chord_keys(walk[c])
        for b in range(4):            # walking bass, quarter notes
            s.note(1, bar * BAR + b * 4 * S, w[b], 104 if b == 0 else 88, 4 * S - 10)
        # e-piano comping: on 1 (short) and the "and" of 2 (held)
        for k in chord_keys(voic[c]):
            s.note(2, bar * BAR, k, 76, 2 * S)
            s.note(2, bar * BAR + 6 * S, k, 68, 6 * S)
        drums(s, bar, {36: 'X.....x...x.....',
                       38: '....X.......X...',
                       39: '............x...' if i % 2 else '................',
                       42: 'x.x.x.x.x.x.x.x.',
                       46: '..............x.' if i % 4 == 3 else '................'})
    s.write('city.mid')


def drums_v(song, bar, k, pat, vel):
    """One drum key with its own velocity (soft percussion): pat = 16 chars, '.' = rest."""
    assert len(pat) == 16
    for i, c in enumerate(pat):
        if c != '.':
            song.note(DRUM, bar * BAR + i * S, k, vel + (14 if c == 'X' else 0), S)


# ---- race: powerboat eurodance, G minor, 142 bpm, 40-bar loop ---------------------------------
# intro 1 bar; loop = groove (8) + groove with square hook (8) + breakdown (8) + build (4) + drop (12)
def race():
    s = Song(142, 40)
    s.setup(0, 5, 96, 64)         # saw lead (drop)
    s.setup(1, 1, 118)            # bass
    s.setup(2, 6, 78, 84)         # pluck arpeggio
    s.setup(3, 2, 70, 44)         # pad (intro / breakdown)
    s.setup(4, 0, 88, 58)         # square lead (second groove)
    s.setup(5, 3, 100, 72)        # marimba (breakdown)
    s.setup(DRUM, 0, 104)
    # 8-bar progression A (Gm Eb Bb F | Gm Eb Cm D), 4-bar B (Cm Ab Eb D)
    progA = ['Gm', 'Eb', 'Bb', 'F', 'Gm', 'Eb', 'Cm', 'D']
    progB = ['Cm', 'Ab', 'Eb', 'D']
    voic = {'Gm': 'G3 Bb3 D4', 'Eb': 'G3 Bb3 Eb4', 'Bb': 'F3 Bb3 D4', 'F': 'F3 A3 C4', 'Cm': 'G3 C4 Eb4',
            'D': 'F#3 A3 D4', 'Ab': 'Ab3 C4 Eb4'}
    root = {'Gm': 'G1', 'Eb': 'Eb2', 'Bb': 'Bb1', 'F': 'F1', 'Cm': 'C2', 'D': 'D2', 'Ab': 'Ab1'}
    padv = {'Gm': 'Bb3 D4', 'Eb': 'G3 Bb3', 'Bb': 'D4 F4', 'F': 'A3 C4', 'Cm': 'Eb4 G4', 'D': 'A3 F#4',
            'Ab': 'C4 Eb4'}
    hookA = ['G5:3 Bb5:3 D6:2 C6:2 Bb5:2 G5:4', 'Eb6:3 D6:3 Bb5:2 G5:2 Bb5:6',
             'D6:3 Bb5:3 F5:2 Bb5:2 D6:6', 'C6:2 A5:2 C6:2 D6:2 C6:4 A5:4',
             'G5:3 Bb5:3 D6:2 C6:2 Bb5:2 G5:4', 'Eb6:3 D6:3 Bb5:2 G5:2 Bb5:6',
             'C6:3 Eb6:3 D6:2 C6:2 G5:2 Eb5:4', 'D6:4 C6:2 Bb5:2 A5:4 r:4']
    hookB = ['Eb6:3 D6:3 C6:2 G5:2 C6:6', 'C6:3 Eb6:3 C6:2 Ab5:2 Eb6:6',
             'Bb5:3 D6:3 Bb5:2 G5:2 Bb5:2 D6:4', 'A5:2 C6:2 D6:4 C6:2 A5:2 F#5:4']
    # intro: pad on Gm, kick and hats only
    for k in chord_keys(voic['Gm']):
        s.note(3, 0, k, 66, BAR)
    drums(s, 0, {36: 'X...X...X...X...', 42: '..x...x...x...x.'})

    def bass(bar, c, fifth=False):
        r = key(root[c])
        for st in range(16):          # driving sixteenths; the kick owns the beat
            if st % 4 == 0:
                continue
            n = r + (12 if st % 4 == 2 else 0)
            if fifth and st >= 12:
                n = r + (7 if st % 4 == 1 else 12 if st % 4 == 2 else 5)
            s.note(1, bar * BAR + st * S, n, 108 if st % 4 == 2 else 96, S - 8)

    def arp(bar, c, vel=74):
        ks = chord_keys(voic[c])
        ks.append(ks[0] + 12)
        cyc = [0, 1, 2, 3, 2, 1]
        for n in range(16):
            s.note(2, bar * BAR + n * S, ks[cyc[n % 6]] + 12, vel + (10 if n % 4 == 0 else 0), S // 2 + 3)

    def groove(bar, fill, clap=True, ohat=True):
        drums(s, bar, {36: 'X...X...X...X...',
                       39: '....X.......X...' if clap else '................',
                       42: '.x.x.x.x.x.x.x.x' if not fill else '.x.x.x.x........',
                       46: '..x...x...x...x.' if ohat and not fill else '................',
                       38: '................' if not fill else '........x.x.xxxx'})

    # --- section 1: bars 1..8, no lead ---
    for i, c in enumerate(progA):
        bar = 1 + i
        bass(bar, c, fifth=(i % 4 == 3))
        arp(bar, c, 70)
        groove(bar, i == 7, clap=i >= 4, ohat=i >= 2)
    # --- section 2: bars 9..16, square-lead hook ---
    s.melody(4, 9, hookA, 90, 0.88)
    for i, c in enumerate(progA):
        bar = 9 + i
        bass(bar, c, fifth=(i % 4 == 3))
        arp(bar, c, 66)
        groove(bar, i == 7)
    # --- section 3: breakdown, bars 17..24: no kick/bass, pad + arp + marimba hook ---
    s.melody(5, 17, hookA, 84, 0.8)
    for i, c in enumerate(progA):
        bar = 17 + i
        arp(bar, c, 62 + 2 * i)
        if i % 2 == 0:                # pad changes every two bars (fewer overlapping releases)
            for k in chord_keys(padv[c]):
                s.note(3, bar * BAR, k, 62, 2 * BAR - 8)
        drums(s, bar, {42: 'x...x...x...x...' if i < 4 else 'x.x.x.x.x.x.x.x.'})
        if i >= 6:                    # last two bars lead into the build: snare quarter / eighth notes
            drums(s, bar, {38: 'x...x...x...x...' if i == 6 else 'x.x.x.x.x.x.x.x.'})
    # --- section 4: build, bars 25..28 ---
    for i in range(4):
        bar = 25 + i
        c = ['Cm', 'Cm', 'D', 'D'][i]
        arp(bar, c, 72 + 4 * i)
        if i == 0:
            drums(s, bar, {38: 'x...x...x...x...'})
        elif i == 1:
            drums(s, bar, {38: 'x.x.x.x.x.x.x.x.'})
        elif i == 2:                  # sixteenths with a velocity ramp, kick comes back
            drums(s, bar, {36: 'X...X...X...X...'})
            for st in range(16):
                s.note(DRUM, bar * BAR + st * S, 38, 70 + st * 3, S)
        else:                         # 32nd roll up to the drop
            for st in range(32):
                s.note(DRUM, bar * BAR + st * (S // 2), 38, min(127, 88 + st), S // 2)
            drums(s, bar, {36: 'X...X...X...X...'})
        # riser: saw lead, one note per beat climbing
        for b, n in enumerate(['G5', 'Bb5', 'D6', 'G5'] if i < 2 else ['Bb5', 'C6', 'D6', 'Eb6']):
            s.note(0, bar * BAR + b * 4 * S, key(n), 80 + 4 * i, 4 * S - 6)
    # --- section 5: drop, bars 29..40 ---
    s.melody(0, 29, hookA, 100, 0.92)
    s.melody(0, 37, hookB, 100, 0.92)
    for i, c in enumerate(progA + progB):
        bar = 29 + i
        bass(bar, c, fifth=(i % 4 == 3))
        arp(bar, c, 64)
        groove(bar, i == 11)
    s.write('race.mid')


# ---- calm: relaxed sailing, D lydian, 82 bpm, 24-bar loop (A, B, A') ---------------------------
def calm():
    s = Song(82, 24)
    s.setup(1, 1, 82, 60)         # soft bass
    s.setup(2, 4, 74, 78)         # e-piano arpeggio
    s.setup(3, 2, 74, 50)         # pad
    s.setup(5, 3, 104, 66)        # marimba melody
    s.setup(DRUM, 0, 78)
    progA = ['Dmaj7', 'E', 'F#m7', 'Gmaj7', 'Dmaj7', 'E', 'Bm7', 'A']
    progB = ['Gmaj7', 'F#m7', 'Bm7', 'Em7', 'Gmaj7', 'A', 'Dmaj7', 'Dmaj7']
    voic = {'Dmaj7': 'F#3 A3 C#4 D4', 'E': 'G#3 B3 E4 G#4', 'F#m7': 'A3 C#4 E4 F#4',
            'Gmaj7': 'B3 D4 F#4 G4', 'Bm7': 'A3 B3 D4 F#4', 'A': 'A3 C#4 E4 A4', 'Em7': 'G3 B3 D4 E4'}
    padv = {'Dmaj7': 'A3 C#4 F#4', 'E': 'B3 E4 G#4', 'F#m7': 'C#4 E4 A4', 'Gmaj7': 'B3 D4 G4',
            'Bm7': 'B3 D4 F#4', 'A': 'C#4 E4 A4', 'Em7': 'B3 E4 G4'}
    root = {'Dmaj7': 'D2', 'E': 'E2', 'F#m7': 'F#2', 'Gmaj7': 'G2', 'Bm7': 'B1', 'A': 'A1', 'Em7': 'E2'}
    melA = ['r:2 F#5:2 A5:4 F#5:2 E5:2 D5:4', 'G#5:4 B5:4 G#5:2 F#5:2 E5:4',
            'A5:6 F#5:2 E5:4 C#5:4', 'B5:4 A5:2 G5:2 F#5:8',
            'r:2 A5:2 D6:4 C#6:2 A5:2 F#5:4', 'B5:4 G#5:4 E5:4 G#5:4',
            'F#5:4 D5:2 F#5:2 A5:8', 'E5:4 A5:4 C#6:4 r:4']
    melB = ['D6:6 B5:2 G5:4 B5:4', 'C#6:4 A5:4 F#5:4 A5:4',
            'D6:3 B5:3 D6:2 B5:2 F#5:4 A5:2', 'G5:4 B5:4 E6:4 D6:4',
            'D6:4 B5:2 D6:2 B5:4 G5:4', 'C#6:6 E6:2 C#6:4 A5:4',
            'D6:8 A5:4 F#5:4', 'A5:8 F#5:4 r:4']
    melA2 = ['A5:3 F#5:1 A5:2 D6:4 C#6:2 A5:4', 'B5:4 E6:4 B5:2 G#5:2 E5:4',
             'C#6:6 A5:2 F#5:4 A5:4', 'B5:4 D6:4 B5:4 G5:4',
             'F#5:2 A5:2 D6:4 E6:4 D6:2 A5:2', 'B5:4 G#5:2 B5:2 E6:8',
             'D6:4 B5:4 F#5:4 D5:4', 'E5:4 A5:4 C#6:4 E6:4']
    # fix the one B bar that does not add up (kept explicit for readability)
    melB[2] = 'D6:3 B5:3 D6:2 B5:2 F#5:4 A5:2'
    # intro: pad on Dmaj7 and a breath
    for k in chord_keys(padv['Dmaj7']):
        s.note(3, 0, k, 56, BAR)
    s.line(5, 0, 'r:12 A5:2 F#5:2', 70, 0.9)
    prog = progA + progB + progA
    mel = melA + melB + melA2
    s.melody(5, 1, mel, 80, 0.9)
    for i, c in enumerate(prog):
        bar = 1 + i
        r = key(root[c])
        sec = i // 8
        # bass: root, fifth, a soft octave
        s.note(1, bar * BAR, r, 80, 7 * S)
        s.note(1, bar * BAR + 8 * S, r + 7, 64, 3 * S)
        s.note(1, bar * BAR + 12 * S, r + 12, 58, 4 * S - 4)
        pk = chord_keys(padv[c])
        if i % 2 == 0:                # two-note pad (third and top), a new chord every two bars
            for k in (pk[0], pk[2]):
                s.note(3, bar * BAR, k, 58, 2 * BAR - 8)
        if not (sec == 0 and i < 2):  # e-piano 3-3-3-3-2-2 arpeggio
            ks = chord_keys(voic[c])
            cyc = [0, 1, 2, 3, 2, 1]
            for n, st in enumerate([0, 3, 6, 9, 12, 14]):
                s.note(2, bar * BAR + st * S, ks[cyc[n]], 56 if n else 64, 2 * S)
        # light percussion: shaker on the eighths, soft kick on 1 and 3 from the middle of A on
        if i >= 4:
            drums_v(s, bar, 42, 'x.x.x.x.x.x.x.x.', 36)
        if i >= 8:
            drums_v(s, bar, 36, 'X.......x.......', 50)
        if i % 4 == 3 and i >= 8:
            drums_v(s, bar, 39, '............x...', 34)
    s.write('calm.mid')


sea()
drive()
city()
race()
calm()
print('make_music: wrote sea.mid, drive.mid, city.mid, race.mid, calm.mid')
