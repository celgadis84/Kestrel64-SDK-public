#!/usr/bin/env python3
"""kestrel64-sdk — fighter baker (k64bake.py fight, include/k64/fight.h, docs/FIGHT.md).

  k64bake.py fight fighter.json out.k64ft

fighter.json (speeds in px per tick, boxes [x0, y0, x1, y1] in px from the feet, +x forward, +y up):
  { "name": "kiro",
    "sheet": "kiro.json",                 sprite names = file stems of this sheet manifest's frames
                                          (or "sprites": ["idle0", ...] in frame-id order)
    "health": 1000, "meter_max": 300,
    "walk_f": 1.5, "walk_b": 1.1, "dash_f": 4.0, "dash_b": 3.6, "dash_tf": 12, "dash_tb": 12,
    "prejump": 4, "land": 3, "jump_vy": 6.4, "jump_vx": 1.9, "gravity": 0.36,
    "push_stand": [-11, 0, 11, 80], "push_crouch": [-12, 0, 12, 52],
    "down_ticks": 36, "tech_ticks": 8, "throw_x": 26,
    "anims": { "idle": {"loop": true, "frames": [FRAME, ...]}, ... },     names: ANIMS below
    "shots": [ {"name": "bolt", "sprites": ["bolt0", "bolt1"], "rate": 3, "vx": 3.5, "ox": 40, "oy": 52,
                "hw": 12, "hh": 9, "life": 240, "hits": 1} ],             life in ticks
    "moves": [ {"name": "bolt", "kind": "special", "motion": "qcf", "stance": ["stand", "crouch"],
                "buttons": ["lp", "mp", "hp"], "flags": ["knockdown"], "cancel": ["super"],
                "damage": 20, "chip": 2, "hitstun": 18, "blockstun": 12, "hitstop": 8, "juggle": 1,
                "push_hit": 3.0, "push_block": 3.5, "launch": [1.6, 4.2], "meter_gain": 12, "meter_cost": 0,
                "shot": "bolt", "sfx": 0, "frames": [FRAME, ...]} ] }

  FRAME = {"s": "name", "d": ticks, "vx": 0, "vy": 0, "flags": ["invul", "rehit", "setvy", "nothrow", "knock", "nocancel"],
           "hurt": [BOX, ...], "hit": [BOX, ...], "push": 0 | 1 | 2, "ev": "shot" | "release" | n, "ox": 0, "oy": 0}

Derived by the baker: startup / active / recovery (from the hit boxes; a projectile move's startup is its
"shot" frame), range (furthest hit box; 255 for projectiles; "range" overrides), the box table (deduplicated)
and the move order = priority: supers, specials (longer motion first), throws, normals (as listed).
Damage is in 1/250 of the default health (the kit multiplies by 4): 250 = a full bar of 1000.

.k64ft layout (big-endian): the structs of include/k64/fight.h — 80-byte header, moves (32 bytes each),
frames (20), boxes (8), projectiles (16), state animations (4 x 22).
Move flags: low, high, knockdown, launch, negedge, allbtn, antiair, track (3D: a sidestep does not evade it).
"""
import json, os, struct, sys

ANIMS = ['idle', 'walk_f', 'walk_b', 'crouch', 'jump', 'jump_f', 'jump_b', 'dash_f', 'dash_b', 'block_st', 'block_cr',
         'hit_st', 'hit_cr', 'fall', 'down', 'wake', 'thrown', 'win', 'land', 'intro',
         'side_in', 'side_out']                # 3D sidesteps (into / out of the screen)
MOTIONS = ['none', 'qcf', 'qcb', 'dp', 'rdp', 'hcf', 'hcb', 'charge_bf', 'charge_du', 'dash_f', 'dash_b', 'qcf2', 'qcb2']
MOTION_LEN = [0, 3, 3, 3, 3, 4, 4, 2, 2, 2, 2, 6, 6]
KINDS = {'normal': 0, 'special': 1, 'super': 2, 'throw': 3}
STANCE = {'stand': 1, 'crouch': 2, 'air': 4}
BUTTONS = {'lp': 0x10, 'mp': 0x20, 'hp': 0x40, 'lk': 0x80, 'mk': 0x100, 'hk': 0x200}
MFLAGS = {'low': 1, 'high': 2, 'knockdown': 4, 'launch': 8, 'negedge': 16, 'allbtn': 32, 'antiair': 64, 'track': 128}
FFLAGS = {'invul': 1, 'rehit': 2, 'setvy': 4, 'nothrow': 8, 'knock': 16, 'nocancel': 32}
EVS = {'none': 0, 'shot': 1, 'release': 2}


def fx(v):
    """px per tick -> 1/256 px, s16."""
    n = int(round(float(v) * 256))
    if not -32768 <= n <= 32767:
        raise SystemExit('k64fight: speed %r out of range' % v)
    return n


def mask(names, table, what):
    m = 0
    for n in names or []:
        if n not in table:
            raise SystemExit('k64fight: unknown %s "%s"' % (what, n))
        m |= table[n]
    return m


def u8(v, what):
    v = int(round(v))
    if not 0 <= v <= 255:
        raise SystemExit('k64fight: %s = %d does not fit a byte' % (what, v))
    return v


def bake(src, dst):
    j = json.load(open(src))
    base = os.path.dirname(os.path.abspath(src))
    if 'sprites' in j:
        names = list(j['sprites'])
    else:
        man = json.load(open(os.path.join(base, j['sheet'])))
        fr = man['frames']
        names = list(fr.keys()) if isinstance(fr, dict) else [os.path.splitext(os.path.basename(f))[0] for f in fr]
    sid = {n: i for i, n in enumerate(names)}

    def spr(n):
        if n not in sid:
            raise SystemExit('k64fight: %s: sprite "%s" is not in the sheet' % (src, n))
        return sid[n]

    boxes, boxix, frames = [], {}, []

    def add_boxes(bl):
        """box run -> first index (runs are deduplicated as a whole)."""
        key = tuple(tuple(int(round(v)) for v in b) for b in bl)
        if not key:
            return 0
        if key not in boxix:
            boxix[key] = len(boxes)
            boxes.extend(key)
        return boxix[key]

    def add_frames(fl, where):
        if not fl:
            raise SystemExit('k64fight: %s has no frames' % where)
        f0 = len(frames)
        for f in fl:
            ev = f.get('ev', 0)
            ev = EVS[ev] if isinstance(ev, str) else int(ev)
            hurt, hit = f.get('hurt', []), f.get('hit', [])
            frames.append(struct.pack('>HBBhhHHBBBBhh', spr(f['s']), u8(max(1, f.get('d', 1)), 'frame ticks'),
                                      mask(f.get('flags'), FFLAGS, 'frame flag'), fx(f.get('vx', 0)), fx(f.get('vy', 0)),
                                      add_boxes(hurt), add_boxes(hit), len(hurt), len(hit), int(f.get('push', 0)), ev,
                                      int(f.get('ox', 0)), int(f.get('oy', 0))))
        if len(fl) > 255:
            raise SystemExit('k64fight: %s has more than 255 frames' % where)
        return f0, len(fl)

    anims = []
    ja = j.get('anims', {})
    for n in ja:
        if n not in ANIMS:
            raise SystemExit('k64fight: unknown anim "%s"' % n)
    if 'idle' not in ja:
        raise SystemExit('k64fight: %s needs an "idle" anim' % src)
    for n in ANIMS:
        a = ja.get(n)
        if a is None:
            anims.append(struct.pack('>HBB', 0, 0, 0))     # the kit falls back to idle
            continue
        f0, nf = add_frames(a['frames'], 'anim ' + n)
        anims.append(struct.pack('>HBB', f0, nf, 1 if a.get('loop') else 0))

    shots, shotix = [], {}
    for s in j.get('shots', []):
        shotix[s['name']] = len(shots)
        sp = [spr(n) for n in s['sprites']]
        if any(sp[i] != sp[0] + i for i in range(len(sp))):
            raise SystemExit('k64fight: projectile "%s": its sprites must be consecutive in the sheet' % s['name'])
        shots.append(struct.pack('>HBBhhhBBBBH', sp[0], len(sp), u8(s.get('rate', 3), 'rate'), fx(s['vx']), int(s.get('ox', 0)),
                                 int(s.get('oy', 0)), u8(s.get('hw', 8), 'hw'), u8(s.get('hh', 8), 'hh'),
                                 u8((s.get('life', 240) + 3) // 4, 'life'), u8(s.get('hits', 1), 'hits'), 0))

    jm = list(j.get('moves', []))

    def prio(m):
        k = m.get('kind', 'normal')
        mo = MOTIONS.index(m.get('motion', 'none'))
        return ({'super': 0, 'special': 1, 'throw': 2, 'normal': 3}[k], -MOTION_LEN[mo])
    order = sorted(range(len(jm)), key=lambda i: (prio(jm[i]), i))
    moves, movenames = [], []
    for i in order:
        m = jm[i]
        nm = m.get('name', 'move%d' % i)
        if m.get('motion', 'none') not in MOTIONS:
            raise SystemExit('k64fight: move %s: unknown motion "%s"' % (nm, m['motion']))
        fl = m['frames']
        f0, nf = add_frames(fl, 'move ' + nm)
        shot = 0xFF
        if m.get('shot') is not None:
            if m['shot'] not in shotix:
                raise SystemExit('k64fight: move %s: unknown projectile "%s"' % (nm, m['shot']))
            shot = shotix[m['shot']]
        # frame data from the boxes
        t, first, last, reach = 0, None, None, 0
        for f in fl:
            d = max(1, f.get('d', 1))
            act = bool(f.get('hit')) or (shot != 0xFF and f.get('ev') == 'shot')
            if act:
                if first is None:
                    first = t
                last = t + (d if f.get('hit') else 1)
                for b in f.get('hit', []):
                    reach = max(reach, int(b[2]))
            t += d
        if first is None:
            first, last = t, t
        rng = m.get('range', 255 if shot != 0xFF else reach)
        la = m.get('launch', [0, 0])
        kind = KINDS[m.get('kind', 'normal')]
        moves.append(struct.pack('>HBBBBHBBBBBBBBhhhhBBBBBBBB', f0, nf, kind, MOTIONS.index(m.get('motion', 'none')),
                                 mask(m.get('stance', ['stand']), STANCE, 'stance'), mask(m.get('buttons'), BUTTONS, 'button'),
                                 mask(m.get('flags'), MFLAGS, 'move flag'),
                                 sum(1 << KINDS[c] for c in m.get('cancel', [])),
                                 u8(m.get('damage', 0), 'damage'), u8(m.get('chip', 0), 'chip'),
                                 u8(m.get('hitstun', 14), 'hitstun'), u8(m.get('blockstun', 10), 'blockstun'),
                                 u8(m.get('hitstop', 6), 'hitstop'), u8(m.get('juggle', 1), 'juggle'),
                                 fx(m.get('push_hit', 2.5)), fx(m.get('push_block', 3.0)), fx(la[0]), fx(la[1]),
                                 u8(m.get('meter_gain', 0), 'meter_gain'), u8(m.get('meter_cost', 0), 'meter_cost'),
                                 shot, u8(min(first, 255), 'startup'), u8(min(last - first, 255), 'active'),
                                 u8(min(t - last, 255), 'recovery'), u8(min(max(rng, 0), 255), 'range'), u8(m.get('sfx', 0), 'sfx')))
        movenames.append(nm)

    ps, pc = j.get('push_stand', [-11, 0, 11, 80]), j.get('push_crouch', [-12, 0, 12, 52])
    o_moves = 80
    o_frames = o_moves + 32 * len(moves)
    o_boxes = o_frames + 20 * len(frames)
    o_shots = o_boxes + 8 * len(boxes)
    o_anims = o_shots + 16 * len(shots)
    h = 0
    for c in j.get('name', '').encode():
        h = (h * 31 + c) & 0xFFFFFFFF
    hdr = struct.pack('>IHHHHBBH5I4h4B3hH8hBBhI', 0x4B364654, 1, len(moves), len(frames), len(boxes), len(shots), len(ANIMS),
                      int(j.get('health', 1000)), o_moves, o_frames, o_boxes, o_shots, o_anims,
                      fx(j.get('walk_f', 1.5)), fx(j.get('walk_b', 1.1)), fx(j.get('dash_f', 4.0)), fx(j.get('dash_b', 3.6)),
                      u8(j.get('dash_tf', 12), 'dash_tf'), u8(j.get('dash_tb', 12), 'dash_tb'), u8(j.get('prejump', 4), 'prejump'),
                      u8(j.get('land', 3), 'land'), fx(j.get('jump_vy', 6.4)), fx(j.get('jump_vx', 1.9)), fx(j.get('gravity', 0.36)),
                      int(j.get('meter_max', 300)), *[int(v) for v in ps], *[int(v) for v in pc],
                      u8(j.get('down_ticks', 36), 'down_ticks'), u8(j.get('tech_ticks', 8), 'tech_ticks'), int(j.get('throw_x', 26)), h)
    assert len(hdr) == 80
    blob = hdr + b''.join(moves) + b''.join(frames) + b''.join(struct.pack('>4h', *b) for b in boxes) + b''.join(shots) + b''.join(anims)
    blob += b'\0' * (-len(blob) % 8)
    with open(dst, 'wb') as f:
        f.write(blob)
    print('k64fight: %s: %d moves, %d frames, %d boxes, %d projectiles, %d bytes' %
          (os.path.basename(dst), len(moves), len(frames), len(boxes), len(shots), len(blob)))
    return movenames


if __name__ == '__main__':
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    bake(sys.argv[1], sys.argv[2])
