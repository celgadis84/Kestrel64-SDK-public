#!/usr/bin/env python3
"""kestrel64-sdk — procedural characters and props (sprgen.py renderer): the hero (idle, run, jump,
hurt), a slime, a flying beetle, a spinning coin, a stone golem. All own art, no third-party data.

Every function returns an H x W x 4 uint8 RGBA frame; the characters face right (the sheets bake
the H mirror)."""
import math
import numpy as np
from sprgen import Canvas, ramp, sdf_capsule, sdf_ellipse, sdf_rbox, sdf_union, hexc, fbm_periodic

OUT = (22, 14, 38)

R_SKIN = ramp('#7a3a3a', '#c97858', '#f0aa80', '#ffe2c0')
R_TUNIC = ramp('#0c2250', '#1c5aa8', '#3c98e0', '#a0e0ff')
R_PANTS = ramp('#26162a', '#563640', '#8a5c48', '#caa07c')
R_BOOT = ramp('#2a0c1e', '#7a1c2e', '#c43a3a', '#ff9c84')
R_SCARF = ramp('#580c2c', '#c6302c', '#ff7c36', '#ffd684')
R_HAIR = ramp('#160e2c', '#36204c', '#6648a0', '#b8a2f0')
R_METAL = ramp('#1c2036', '#4a5878', '#8aa0c0', '#e8f4ff')
R_GOLD = ramp('#5a2a0c', '#c47a14', '#ffc830', '#fff8b0')
R_SLIME = ramp('#0a343c', '#1a8a60', '#54d47c', '#dcffd6')
R_STONE = ramp('#161628', '#464664', '#7c7c9c', '#c8c8e4')
R_MOSS = ramp('#0e2a1a', '#2a7a2c', '#6cc040', '#d0f890')
R_BEETLE = ramp('#2a0a3a', '#7a2a9a', '#c05ad0', '#ffc8ff')
R_WHITE = ramp('#7a88b0', '#c8d0e8', '#f4f6ff', '#ffffff')
R_DARK = ramp('#06060e', '#141428', '#26264a', '#4a4a80')


def fk(p, length, ang):
    """point at `length` from p along the angle measured from straight down (positive = forward, +x)."""
    return (p[0] + length * math.sin(ang), p[1] + length * math.cos(ang))


def eye(cv, c, rx, ry, look=(0.3, 0.0), closed=False, cross=False, pupil=hexc('#1a1030')):
    X, Y = cv.X, cv.Y
    if cross:
        for s in (1, -1):
            m = sdf_capsule(X, Y, (c[0] - rx * .8, c[1] - s * ry * .8), (c[0] + rx * .8, c[1] + s * ry * .8), 0.8) < 0
            cv.paint(m, pupil)
        return
    if closed:
        m = sdf_capsule(X, Y, (c[0] - rx, c[1]), (c[0] + rx, c[1] + 0.3), 0.9) < 0
        cv.paint(m, pupil)
        return
    cv.paint(sdf_ellipse(X, Y, c, rx + 0.9, ry + 0.9) < 0, hexc('#2a1a3e'))
    cv.paint(sdf_ellipse(X, Y, c, rx, ry) < 0, hexc('#fbfbff'))
    pc = (c[0] + look[0] * rx * 0.55, c[1] + look[1] * ry * 0.5)
    cv.paint(sdf_ellipse(X, Y, pc, rx * 0.62, ry * 0.72) < 0, pupil)
    cv.paint(sdf_ellipse(X, Y, (pc[0] - rx * .22, pc[1] - ry * .3), rx * .22, ry * .22) < 0, hexc('#ffffff'))


# ---------------------------------------------------------------------------------------------------
# hero

HERO_W, HERO_H = 64, 78
HERO_GROUND = 74


def hero_pose(kind, i, n):
    """pose dict for frame i of n of `kind`: idle, run, jump, hurt."""
    ph = 2 * math.pi * i / n
    P = dict(bob=0.0, lean=0.0, head=0.0, tilt=0.0, scarf=0.0, face='open', look=(0.4, 0.0),
             legA=(0.05, 0.0), legB=(-0.05, 0.0), armA=(-0.1, 0.5), armB=(0.1, 0.5), crouch=0.0)
    if kind == 'idle':
        s = math.sin(ph)
        P.update(bob=0.9 * s, head=0.5 * math.sin(ph - 0.7), scarf=0.5 * math.sin(ph - 1.0),
                 armA=(-0.12 + 0.07 * s, 0.45), armB=(0.16 - 0.06 * s, 0.55),
                 legA=(0.08, 0.0), legB=(-0.1, 0.0), look=(0.4 + 0.3 * math.sin(ph * 0.5), 0.0))
        if i == n - 1:
            P['face'] = 'blink'
    elif kind == 'run':
        s, c = math.sin(ph), math.cos(ph)
        P.update(bob=-abs(c) * 2.4 + 1.0, lean=0.3, head=0.0, scarf=1.0, look=(0.7, 0.0),
                 legA=(0.95 * s, 0.25 + 1.0 * max(0.0, c)), legB=(-0.95 * s, 0.25 + 1.0 * max(0.0, -c)),
                 armA=(-0.95 * s, 0.7 + 0.5 * max(0.0, s)), armB=(0.95 * s, 0.7 + 0.5 * max(0.0, -s)))
    elif kind == 'jump':
        if i == 0:      # rising: one knee up, arms up
            P.update(bob=-3, lean=0.1, scarf=-0.6, legA=(0.9, 1.5), legB=(-0.35, 0.5),
                     armA=(2.6, 0.2), armB=(2.2, 0.5), look=(0.7, -0.4))
        elif i == 1:    # apex: tucked
            P.update(bob=-3.5, lean=0.0, scarf=0.0, legA=(0.9, 1.7), legB=(0.5, 1.4),
                     armA=(1.6, 0.8), armB=(2.0, 0.6), look=(0.7, 0.0))
        else:           # falling: legs reaching down, arms out
            P.update(bob=-2, lean=-0.05, scarf=0.8, legA=(0.35, 0.1), legB=(-0.3, 0.3),
                     armA=(1.2, 0.2), armB=(-1.3, 0.2), look=(0.5, 0.5))
    elif kind == 'hurt':
        a = (0.0, 0.5)[i % 2]
        P.update(bob=-1.5 + a, lean=-0.35 - 0.1 * a, tilt=-0.3, scarf=-0.8, face='cross',
                 legA=(0.55 + 0.1 * a, 0.5), legB=(-0.5, 0.3), armA=(2.0, 0.3), armB=(-1.6, 0.4), look=(0.0, 0.0))
    return P


def hero_frame(kind, i, n, ss=4, shade=1.0):
    P = hero_pose(kind, i, n)
    cv = Canvas(HERO_W, HERO_H, ss)
    X, Y = cv.X, cv.Y
    cx = 30.0
    leg_len = 9.0
    hip = (cx, HERO_GROUND - 2 * leg_len * 0.97 - 2.0 + P['bob'])
    neck = fk(hip, 15.5, -P['lean'] + math.pi)       # up (angle pi from straight down)
    neck = (hip[0] + 15.5 * math.sin(P['lean']), hip[1] - 15.5 * math.cos(P['lean']))
    sh = (neck[0] - 1.0 * math.sin(P['lean']) , neck[1] + 3.0)      # shoulder
    head = (neck[0] + 2.2 + 3.0 * math.sin(P['lean']) + math.sin(P['tilt']) * 3, neck[1] - 8.6 + P['head'] + P['bob'] * 0.0)
    cv_light = 1.0 * shade

    def leg(angs, back):
        th, kn = angs
        knee = fk(hip, leg_len, th)
        ankle = fk(knee, leg_len, th - kn)
        toe = (ankle[0] + 5.0 * math.cos(th - kn * 0.4 - 0.1), ankle[1] + 2.0 + 5.0 * math.sin(th - kn * 0.4 - 0.1) * 0.4)
        mul = 0.78 if back else 1.0
        cv.part(sdf_capsule(X, Y, hip, knee, 4.6, 3.9), 3.9, R_PANTS, tint=mul, light=cv_light)
        cv.part(sdf_capsule(X, Y, knee, ankle, 3.9, 3.3), 3.3, R_PANTS, tint=mul, light=cv_light)
        cv.part(sdf_union(sdf_capsule(X, Y, ankle, (ankle[0], ankle[1] + 1.0), 4.4), sdf_capsule(X, Y, (ankle[0] - 1.5, ankle[1] + 1.8), toe, 3.6, 3.2)),
                3.4, R_BOOT, tint=mul, light=cv_light)

    def arm(angs, back):
        up, bend = angs
        elbow = fk(sh, 7.2, up)
        hand = fk(elbow, 7.0, up + bend)
        mul = 0.75 if back else 1.0
        cv.part(sdf_capsule(X, Y, sh, elbow, 3.5, 3.0), 3.0, R_TUNIC, tint=mul, light=cv_light)
        cv.part(sdf_capsule(X, Y, elbow, hand, 3.0, 2.6), 2.6, R_SKIN, tint=mul, light=cv_light)
        cv.part(sdf_ellipse(X, Y, hand, 3.1, 3.1), 3.1, R_SKIN, tint=mul, light=cv_light)

    # scarf tail (behind everything), a chain that lags and waves
    knot = (neck[0] - 2.5, neck[1] + 1.0)
    sc = P['scarf']
    pts = [knot]
    for k in range(1, 5):
        pts.append((pts[-1][0] - 5.2 * (0.55 + 0.35 * min(sc, 1.0)) - 0.6 * k, pts[-1][1] + 1.1 * k * 0.5 - sc * 1.6 * math.sin(k * 0.9 + 0.4) - 1.0 * min(sc, 0) * -1))
    for k in range(4):
        r0, r1 = 4.6 - k * 0.7, 4.6 - (k + 1) * 0.7
        cv.part(sdf_capsule(X, Y, pts[k], pts[k + 1], r0, r1), 2.4, R_SCARF, light=cv_light)
    leg(P['legB'], True)
    arm(P['armB'], True)
    # backpack
    bp = (hip[0] - 7.0 * math.cos(P['lean']) - 1, hip[1] - 8.5)
    cv.part(sdf_rbox(X, Y, bp, 4.5, 6.0, 2.5, P['lean']), 3.0, R_BOOT, tint=0.9, light=cv_light)
    cv.part(sdf_rbox(X, Y, (bp[0] - 0.5, bp[1] - 5.5), 4.0, 2.0, 1.5, P['lean']), 1.5, R_PANTS, light=cv_light)
    # torso (tunic) + belt
    tor_c = ((hip[0] + neck[0]) / 2, (hip[1] + neck[1]) / 2 + 0.5)
    cv.part(sdf_rbox(X, Y, tor_c, 7.8, 9.8, 4.5, -P['lean']), 5.0, R_TUNIC, light=cv_light)
    belt = sdf_rbox(X, Y, (hip[0] + 0.5, hip[1] - 1.3), 7.6, 1.7, 0.8, -P['lean'])
    cv.part(belt, 1.2, R_PANTS, shadow=0.0, edge=0.0, light=cv_light)
    cv.part(sdf_rbox(X, Y, (hip[0] + 0.7, hip[1] - 1.3), 1.6, 1.5, 0.5), 1.0, R_GOLD, shadow=0.0, edge=0.0)
    leg(P['legA'], False)
    # head: hair back, face, goggles band, hair tuft
    cv.part(sdf_ellipse(X, Y, (head[0] - 3.0, head[1] - 0.5), 8.8, 9.0), 7.0, R_HAIR, light=cv_light)
    cv.part(sdf_ellipse(X, Y, (head[0] + 1.0, head[1] + 1.5), 9.6, 8.8, P['tilt']), 8.0, R_SKIN, light=cv_light)
    cv.part(sdf_ellipse(X, Y, (head[0] - 1.0, head[1] - 5.5), 10.5, 5.2, P['tilt'] - 0.15), 4.5, R_HAIR, light=cv_light)
    cv.part(sdf_capsule(X, Y, (head[0] - 6, head[1] - 7.5), (head[0] - 13, head[1] - 12 - P['scarf'] * 1.5), 3.0, 0.9), 2.0, R_HAIR, light=cv_light)
    cv.part(sdf_capsule(X, Y, (head[0] - 3, head[1] - 8.5), (head[0] - 8, head[1] - 14 + P['scarf'] * 1.0), 2.6, 0.8), 1.8, R_HAIR, light=cv_light)
    # goggles strap and lens
    cv.part(sdf_capsule(X, Y, (head[0] - 9, head[1] - 2.4), (head[0] + 5, head[1] - 3.0), 1.6), 1.2, R_BOOT, shadow=0.0, light=cv_light)
    ec = (head[0] + 4.8, head[1] + 0.6)
    if P['face'] == 'cross':
        eye(cv, ec, 2.6, 2.6, cross=True)
    elif P['face'] == 'blink':
        eye(cv, ec, 2.6, 2.6, closed=True)
    else:
        eye(cv, ec, 2.9, 3.6, look=P['look'])
    # nose, cheek, mouth
    cv.part(sdf_ellipse(X, Y, (head[0] + 10.0, head[1] + 3.0), 1.8, 1.6), 1.5, R_SKIN, shadow=0.0, edge=0.5, light=cv_light)
    cv.paint(sdf_ellipse(X, Y, (head[0] + 5.5, head[1] + 5.8), 2.0, 1.1) < 0, hexc('#ff8a7a'))
    if P['face'] == 'cross':
        cv.paint(sdf_ellipse(X, Y, (head[0] + 7.5, head[1] + 7.2), 1.8, 1.4) < 0, hexc('#3a1020'))
    else:
        cv.paint(sdf_capsule(X, Y, (head[0] + 6.0, head[1] + 7.2), (head[0] + 9.0, head[1] + 6.7), 0.55) < 0, hexc('#5a2030'))
    # scarf knot over the neck
    cv.part(sdf_ellipse(X, Y, (neck[0] - 0.5, neck[1] + 1.3), 6.0, 3.2, 0.1), 2.8, R_SCARF, light=cv_light)
    arm(P['armA'], False)
    return cv.finish(OUT)


# ---------------------------------------------------------------------------------------------------
# slime

SLIME_W, SLIME_H = 48, 40


def slime_frame(i, n, ss=4):
    ph = 2 * math.pi * i / n
    sq = math.sin(ph)
    w = 17.5 + 2.2 * sq
    h = 13.0 - 2.4 * sq
    cv = Canvas(SLIME_W, SLIME_H, ss)
    X, Y = cv.X, cv.Y
    base = 36.0
    c = (24.0, base - h)
    body = sdf_union(sdf_ellipse(X, Y, c, w, h), sdf_rbox(X, Y, (24, base - h * 0.45), w * 0.97, h * 0.55, 4.0))
    cv.part(body, 9.0, R_SLIME, spec=0.9, rim=0.9, shadow=0.0, edge=0.15, rimcol=(190, 255, 220))
    # inner glow / bubbles
    for (bx, by, br) in ((-8, -2, 2.4), (6, 3, 1.6), (9, -5, 1.2)):
        cv.paint(sdf_ellipse(X, Y, (c[0] + bx, c[1] + by + 0.5 * sq), br, br) < 0, hexc('#9af0b0'))
    # sheen
    cv.paint(sdf_ellipse(X, Y, (c[0] - 7, c[1] - h * 0.55), 4.5, 2.2, -0.5) < 0, hexc('#e6ffe8'))
    eye(cv, (c[0] + 3.5 - 1.5, c[1] - 1.5 - 0.5 * sq), 3.0, 4.0, look=(0.5, 0.1))
    eye(cv, (c[0] + 10.5 - 1.5, c[1] - 1.0 - 0.5 * sq), 2.6, 3.5, look=(0.5, 0.1))
    cv.paint(sdf_capsule(X, Y, (c[0] + 5.0, c[1] + 5.5), (c[0] + 10.0, c[1] + 5.0 + 0.3 * sq), 0.6) < 0, hexc('#0e4a3a'))
    return cv.finish(OUT)


# ---------------------------------------------------------------------------------------------------
# flying beetle

BUG_W, BUG_H = 56, 52


def beetle_frame(i, n, ss=4):
    ph = 2 * math.pi * i / n
    fl = math.sin(ph)
    cv = Canvas(BUG_W, BUG_H, ss)
    X, Y = cv.X, cv.Y
    c = (28.0, 32.0 + 1.2 * math.sin(ph))
    # far wing
    wy = 12.0 - 2.0 * fl
    cv.part(sdf_ellipse(X, Y, (c[0] - 4, c[1] - 9 - 5 * fl), 11, 3.8, -0.9 - 0.3 * fl), 3.0, R_WHITE, tint=0.85, spec=0.1)
    for k in range(3):
        cv.part(sdf_capsule(X, Y, (c[0] - 4 + k * 2, c[1] + 6), (c[0] + 4 + k * 2, c[1] + 11), 1.3), 1.0, R_DARK, shadow=0.0)
    cv.part(sdf_ellipse(X, Y, c, 13.5, 11.0), 10.0, R_BEETLE, spec=0.8, rim=0.7)
    cv.paint(sdf_ellipse(X, Y, (c[0] - 8, c[1] - 6), 3.2, 1.6, -0.6) < 0, hexc('#f4d0ff'))
    # shell stripe
    cv.paint(sdf_capsule(X, Y, (c[0] - 2, c[1] - 9), (c[0] - 2, c[1] + 10), 0.7) < 0, hexc('#3a0e50'))
    # head and antennae
    cv.part(sdf_ellipse(X, Y, (c[0] + 11, c[1] + 2), 7.0, 6.8), 6.0, R_BEETLE, spec=0.7, light=1.1)
    cv.part(sdf_capsule(X, Y, (c[0] + 13, c[1] - 4), (c[0] + 20, c[1] - 12 - fl * 1.2), 1.1, 0.7), 0.8, R_DARK, shadow=0.0)
    cv.part(sdf_ellipse(X, Y, (c[0] + 20.5, c[1] - 12.5 - fl * 1.2), 1.8, 1.8), 1.5, R_GOLD, shadow=0.0)
    eye(cv, (c[0] + 13, c[1] + 0.8), 3.0, 3.6, look=(0.6, 0.2), pupil=hexc('#2a0a30'))
    cv.paint(sdf_capsule(X, Y, (c[0] + 16, c[1] + 6), (c[0] + 11, c[1] + 6.8), 0.5) < 0, hexc('#3a0e50'))
    # near wing
    cv.part(sdf_ellipse(X, Y, (c[0] - 6, c[1] - 8 - 7 * fl), 12.5, 4.6, -0.7 - 0.5 * fl), 3.5, R_WHITE, spec=0.2)
    return cv.finish(OUT)


# ---------------------------------------------------------------------------------------------------
# coin

COIN_W, COIN_H = 24, 24


def coin_frame(i, n, ss=6):
    ph = 2 * math.pi * i / n
    cw = max(0.25, abs(math.cos(ph)))
    cv = Canvas(COIN_W, COIN_H, ss)
    X, Y = cv.X, cv.Y
    c = (12.0, 12.0)
    edge = sdf_ellipse(X, Y, (c[0] + 1.2 * math.sin(ph), c[1]), 9.5 * cw + 0.6, 9.5)
    cv.part(edge, 3.0, R_GOLD, spec=0.5, rim=0.6, edge=0.0, shadow=0.0)
    face = sdf_ellipse(X, Y, c, 9.5 * cw, 9.5)
    cv.part(face, 9.5 * cw if cw > 0.3 else 3, R_GOLD, spec=0.7, rim=0.3, edge=0.0, shadow=0.0)
    ring = (sdf_ellipse(X, Y, c, 6.8 * cw, 6.8) < 0) & (sdf_ellipse(X, Y, c, 5.6 * cw, 5.6) > 0)
    if cw > 0.4:
        cv.shade_mask(ring, 0.72)
        cv.paint(sdf_rbox(X, Y, c, 1.4 * cw, 3.8, 0.6) < 0, hexc('#b8700e'))
        cv.paint(sdf_rbox(X, Y, (c[0] - 0.6 * cw, c[1] - 0.8), 0.9 * cw, 3.0, 0.4) < 0, hexc('#fff0a0'))
    return cv.finish(OUT, orad=0.9)


# ---------------------------------------------------------------------------------------------------
# stone golem (big sprite)

GOLEM_W, GOLEM_H = 112, 124


def golem_frame(i, n, ss=3):
    ph = 2 * math.pi * i / n
    s, c = math.sin(ph), math.cos(ph)
    cv = Canvas(GOLEM_W, GOLEM_H, ss)
    X, Y = cv.X, cv.Y
    ground = 120.0
    bob = -abs(c) * 3.0
    hip = (50.0, ground - 38 + bob)
    chest = (hip[0] + 7, hip[1] - 20)
    moss = fbm_periodic(64, 64, 4, 4, 3, seed=5)
    mossimg = lambda x, y: (np.sin(x * 0.27 + np.sin(y * 0.31) * 2.0) * np.cos(y * 0.23 + x * 0.05)) * 0.10

    def stone(d, R, back=False, **k):
        cv.part(d, R, R_STONE, tex=mossimg, tint=0.78 if back else 1.0, edge=0.3, **k)

    def leg(ph2, back):
        th = 0.55 * math.sin(ph2)
        kn = 0.3 + 0.8 * max(0.0, math.cos(ph2))
        knee = fk(hip, 17, th)
        ankle = fk(knee, 17, th - kn)
        stone(sdf_capsule(X, Y, (hip[0], hip[1]), knee, 10.5, 9.0), 9, back)
        stone(sdf_capsule(X, Y, knee, ankle, 9.0, 8.5), 8.5, back)
        stone(sdf_rbox(X, Y, (ankle[0] + 4, ankle[1] + 3), 12.0, 5.2, 2.5), 5, back)

    def arm(ph2, back):
        up = -0.9 * math.sin(ph2) + 0.1
        sh = (chest[0] - 1, chest[1] - 7)
        el = fk(sh, 17, up)
        hand = fk(el, 15, up + 0.7 + 0.4 * max(0.0, math.sin(ph2) * (1 if not back else -1)))
        stone(sdf_capsule(X, Y, sh, el, 8.5, 7.2), 7.2, back)
        stone(sdf_capsule(X, Y, el, hand, 7.5, 7.0), 7.0, back)
        stone(sdf_ellipse(X, Y, (hand[0], hand[1] + 3), 9.5, 9.0), 9, back)

    leg(ph + math.pi, True)
    arm(ph, True)
    stone(sdf_ellipse(X, Y, (hip[0] + 2, hip[1] - 8), 19, 17), 15)
    stone(sdf_ellipse(X, Y, chest, 24, 21), 18)
    # moss on the shoulders
    cv.paint((sdf_ellipse(X, Y, (chest[0] - 6, chest[1] - 20), 17, 5.5, -0.15) < 0) & (np.sin(X * 0.9) + np.cos(Y * 1.3) > -0.6), hexc('#4aa83a'))
    cv.part(sdf_ellipse(X, Y, (chest[0] - 8, chest[1] - 22), 13, 4.0, -0.15), 3.5, R_MOSS, shadow=0.0, edge=0.2)
    # glowing core
    cv.part(sdf_ellipse(X, Y, (chest[0] + 3, chest[1] + 2), 6, 6), 5, R_GOLD, spec=0.9, rim=0.0, shadow=0.0, light=1.15)
    leg(ph, False)
    head = (chest[0] + 12, chest[1] - 31 + bob * 0.5)
    stone(sdf_rbox(X, Y, head, 13.5, 11.5, 6.0), 9)
    cv.part(sdf_rbox(X, Y, (head[0] + 4, head[1] - 1), 10, 3.8, 1.8), 2.0, R_DARK, shadow=0.0, edge=0.0)
    cv.paint(sdf_ellipse(X, Y, (head[0] + 8, head[1] - 1), 3.6, 2.2) < 0, hexc('#fff0a0'))
    cv.paint(sdf_ellipse(X, Y, (head[0] + 8.5, head[1] - 1), 1.8, 1.4) < 0, hexc('#ffffff'))
    cv.paint(sdf_ellipse(X, Y, (head[0] - 4, head[1] - 1), 3.0, 2.0) < 0, hexc('#d89a30'))
    cv.part(sdf_rbox(X, Y, (head[0] + 2, head[1] - 12), 8, 3.2, 1.5, -0.1), 2.4, R_MOSS, shadow=0.0, edge=0.2)
    arm(ph + math.pi, False)
    return cv.finish(OUT, orad=1.0)
