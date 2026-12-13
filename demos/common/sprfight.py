#!/usr/bin/env python3
"""kestrel64-sdk — procedural fighting-game art and move data (sprgen.py renderer; own designs, no
third-party art): two original fighters posed from a 2D skeleton (IK legs and arms), their sheet
manifests (H mirror + palette swaps) and their fighter JSON for tools/k64fight.py, with the hurt /
hit boxes taken from the posed joints; hit / block sparks, dust; a four-layer dojo-yard stage.

  build_fighter('kiro', outdir)   -> outdir/kiro/*.png, outdir/kiro.json (sheet), outdir/kiro_ft.json (fighter)
  build_fx(outdir)                -> outdir/fx/*.png, outdir/fx.json
  stage_layers()                  -> {'far': img, 'mid': img, 'near': img, 'floor': img}

Fighter space: x forward from the feet, y up (px). Every frame is a CW x CH canvas with the origin
at (OX, GY); the fighter JSON carries ox / oy so the game needs no constant (k64_fframe_t)."""
import json, math, os
import numpy as np
from sprgen import Canvas, ramp, sdf_capsule, sdf_ellipse, sdf_rbox, sdf_union, hexc, fbm_periodic, save_png, boxblur

CW, CH = 152, 132
OX, GY = 60, 126
OUT = (20, 12, 34)


# ---------------------------------------------------------------------------------------------------
# skeleton

def ik(a, t, l1, l2, bend):
    """two-bone IK: root a, target t -> (mid, end); bend +1 puts the joint on the left of a->t."""
    dx, dy = t[0] - a[0], t[1] - a[1]
    dist = math.hypot(dx, dy) or 1e-6
    d = min(max(dist, abs(l1 - l2) + 0.05), l1 + l2 - 0.05)
    ux, uy = dx / dist, dy / dist
    x = (l1 * l1 - l2 * l2 + d * d) / (2 * d)
    h = math.sqrt(max(l1 * l1 - x * x, 0.0))
    mid = (a[0] + ux * x - bend * h * uy, a[1] + uy * x + bend * h * ux)
    return mid, (a[0] + ux * d, a[1] + uy * d)


def solve(P, S):
    """pose P + style S -> joints in fighter space."""
    s = S['ps']
    lean = P['lean']
    hip = (P['hip'][0] * s, P['hip'][1] * s)
    tu = (math.sin(lean), math.cos(lean))
    fw = (tu[1], -tu[0])
    T = S['torso']
    neck = (hip[0] + tu[0] * T, hip[1] + tu[1] * T)
    tw = P.get('twist', 0.5)
    shy = T - 4.0
    sf = (hip[0] + tu[0] * shy + fw[0] * tw * 4.5, hip[1] + tu[1] * shy + fw[1] * tw * 4.5)
    sb = (hip[0] + tu[0] * shy - fw[0] * (tw * 4.5 + 1.0), hip[1] + tu[1] * shy - fw[1] * (tw * 4.5 + 1.0))
    hl = lean * 0.5 + P.get('head', 0.0)
    hu = (math.sin(hl), math.cos(hl))
    hc = (neck[0] + hu[0] * (S['neck'] + S['headr']) + 1.2, neck[1] + hu[1] * (S['neck'] + S['headr']))
    J = dict(hip=hip, neck=neck, sf=sf, sb=sb, head=hc)
    for k, sh in (('f', sf), ('b', sb)):
        h = P['h' + k]
        el, hand = ik(sh, (sh[0] + h[0] * s, sh[1] + h[1] * s), S['upper'], S['fore'], P.get('e' + k, -1))
        J['e' + k], J['h' + k] = el, hand
        hj = (hip[0] + (2.5 if k == 'f' else -2.5), hip[1])
        f = P['f' + k]
        kn, an = ik(hj, (f[0] * s, f[1] * s + 3.5), S['thigh'], S['shin'], P.get('k' + k, 1))
        J['j' + k], J['k' + k], J['a' + k] = hj, kn, an
    J['hu'] = hu
    rot = P.get('rot')
    if rot is not None:
        c, sn = math.cos(rot), math.sin(rot)

        def r(p):
            x, y = p[0] - hip[0], p[1] - hip[1]
            return (hip[0] + x * c - y * sn, hip[1] + x * sn + y * c)
        for k in list(J):
            if k != 'hu':
                J[k] = r(J[k])
        J['hu'] = (hu[0] * c - hu[1] * sn, hu[0] * sn + hu[1] * c)
        low = min(min(J[k][1] for k in ('af', 'ab', 'kf', 'kb')) - 4.0, J['hip'][1] - S['r_waist'] - 1, J['head'][1] - S['headr'],
                  J['hf'][1] - 4, J['hb'][1] - 4, J['sb'][1] - S['r_chest'], J['sf'][1] - S['r_chest'])
        dy = -low + P.get('lift', 0.0)
        for k in list(J):
            if k != 'hu':
                J[k] = (J[k][0], J[k][1] + dy)
    elif P.get('lift'):
        for k in list(J):
            if k != 'hu':
                J[k] = (J[k][0], J[k][1] + P['lift'])
    J['rot'] = rot or 0.0
    J['lean'] = lean
    return J


def render(P, S, ss=3):
    """one frame: RGBA canvas + joints."""
    J = solve(P, S)
    cv = Canvas(CW, CH, ss)
    X, Y = cv.X, cv.Y

    def C(p):
        return (OX + p[0], GY - p[1])

    def cap(p0, p1, r0, r1=None):
        return sdf_capsule(X, Y, C(p0), C(p1), r0, r1)

    def ell(p, rx, ry):
        return sdf_ellipse(X, Y, C(p), rx, ry)

    def mixp(a, b, t):
        return (a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t)

    BK = 0.70
    hip, neck, hc = J['hip'], J['neck'], J['head']
    tun = ((neck[0] - hip[0]) / S['torso'], (neck[1] - hip[1]) / S['torso'])
    fwd = (tun[1], -tun[0])

    def leg(k):
        back = k == 'b'
        tint = BK if back else 1.0
        hj, kn, an = J['j' + k], J['k' + k], J['a' + k]
        sd = (an[0] - kn[0], an[1] - kn[1])
        sl = math.hypot(*sd) or 1.0
        sd = (sd[0] / sl, sd[1] / sl)
        planted = an[1] < 5.5 and not J['rot']
        if planted:
            fd = (1.0, 0.0)
        else:
            pa, pb = (sd[1], -sd[0]), (-sd[1], sd[0])
            fd = pa if pa[0] + pa[1] * 0.3 > pb[0] + pb[1] * 0.3 else pb
            fd = (fd[0] * 0.8 + sd[0] * 0.45, fd[1] * 0.8 + sd[1] * 0.45)
            n = math.hypot(*fd)
            fd = (fd[0] / n, fd[1] / n)
        cv.part(cap(hj, kn, S['r_thigh'], S['r_knee']), S['r_knee'], S['pants'], tint=tint)
        cv.part(cap(kn, an, S['r_knee'] * 0.95, S['r_ankle']), S['r_ankle'], S['pants'], tint=tint)
        if S.get('kneepad'):
            cv.part(ell(mixp(kn, an, 0.08), S['r_knee'] + 0.6, S['r_knee'] + 0.2), 3.0, S['kneepad'], tint=tint, shadow=0.0)
        if S.get('cuff'):
            cv.part(cap(mixp(kn, an, 0.82), an, S['r_ankle'] + 0.5), 2.0, S['cuff'], tint=tint, shadow=0.0)
        heel = (an[0] - fd[0] * 1.5, an[1] - 1.2)
        toe = (an[0] + fd[0] * S['foot'], an[1] - 1.2 + fd[1] * S['foot'])
        cv.part(sdf_union(cap(an, heel, S['r_foot'] + 0.4), cap(heel, toe, S['r_foot'], S['r_foot'] - 0.6)), S['r_foot'], S['shoe'], tint=tint)

    def arm(k):
        back = k == 'b'
        tint = BK if back else 1.0
        sh, el, hd = J['s' + k], J['e' + k], J['h' + k]
        cv.part(cap(sh, el, S['r_upper'], S['r_elbow']), S['r_elbow'], S['sleeve'], tint=tint)
        cv.part(cap(el, hd, S['r_elbow'] * 0.95, S['r_wrist']), S['r_wrist'], S['forearm'], tint=tint)
        if S.get('wrap'):
            cv.part(cap(mixp(el, hd, 0.45), hd, S['r_wrist'] + 0.5), 2.2, S['wrap'], tint=tint, shadow=0.0)
        if S.get('pauldron') and not back:
            cv.part(ell((sh[0] - 0.5, sh[1] + 1.5), S['r_upper'] + 2.6, S['r_upper'] + 1.6), 4.5, S['pauldron'], spec=0.7)
            cv.part(ell((sh[0] - 0.5, sh[1] + 5.0), 2.0, 2.4), 1.8, S['pauldron'], spec=0.9, shadow=0.0)
        ad = (hd[0] - el[0], hd[1] - el[1])
        n = math.hypot(*ad) or 1.0
        fist = (hd[0] + ad[0] / n * S['r_fist'] * 0.6, hd[1] + ad[1] / n * S['r_fist'] * 0.6)
        cv.part(ell(fist, S['r_fist'], S['r_fist'] * 0.95), S['r_fist'], S['glove'], tint=tint, spec=0.5)
        J['fist' + k] = fist

    def torso():
        waist = mixp(hip, neck, 0.36)
        chest = mixp(hip, neck, 0.80)
        cv.part(cap(hip, waist, S['r_waist'] + 0.6, S['r_waist']), S['r_waist'], S['pants'])
        cv.part(cap(waist, chest, S['r_waist'], S['r_chest']), S['r_chest'] * 0.85, S['top'])
        S['torso_fx'](cv, J, C, cap, ell, mixp, fwd, tun, P)
        # belt
        b0 = (waist[0] - fwd[0] * (S['r_waist'] - 0.5), waist[1] - fwd[1] * (S['r_waist'] - 0.5))
        b1 = (waist[0] + fwd[0] * (S['r_waist'] - 0.5), waist[1] + fwd[1] * (S['r_waist'] - 0.5))
        cv.part(cap(b0, b1, 2.4), 1.8, S['belt'], shadow=0.0, edge=0.1)
        if S.get('buckle'):
            cv.part(ell(mixp(b0, b1, 0.72), 2.6, 2.6), 1.8, S['buckle'], shadow=0.0, spec=0.9)

    def head():
        hu = J['hu']
        hf = (hu[1], -hu[0])

        def L(u, v):
            return (hc[0] + hf[0] * u + hu[0] * v, hc[1] + hf[1] * u + hu[1] * v)
        r = S['headr']
        cv.part(cap(mixp(neck, hc, -0.15), hc, S['r_neck']), S['r_neck'], S['skin'])
        S['hair_back'](cv, L, cap, ell, P)
        cv.part(sdf_union(ell(hc, r * 0.96, r * 1.04), ell(L(1.8, -3.2), r * 0.72, r * 0.62)), r * 0.9, S['skin'])
        cv.part(ell(L(-1.8, -0.6), 1.7, 2.3), 1.5, S['skin'], tint=0.82, shadow=0.0)             # ear
        cv.part(ell(L(r * 0.98, -0.9), 1.5, 1.4), 1.3, S['skin'], shadow=0.0, edge=0.4)            # nose
        S['hair_top'](cv, L, cap, ell, P)
        face = P.get('face', 'n')
        dark = hexc('#1a0e22')
        if face in ('hit', 'ko'):
            cv.paint(cap(L(2.6, 1.6), L(5.6, 0.2), 0.75) < 0, dark)
            cv.paint(cap(L(2.6, 0.2), L(5.6, 1.6), 0.75) < 0, dark)
            cv.paint(ell(L(4.6, -4.0), 1.9, 1.7) < 0, hexc('#4a1220'))
        else:
            if face == 'blink':
                cv.paint(cap(L(2.8, 0.9), L(5.6, 0.9), 0.7) < 0, dark)
            else:
                cv.paint(ell(L(4.2, 0.9), 2.0, 1.5) < 0, hexc('#fbfbff'))
                cv.paint(ell(L(4.9, 0.9), 1.05, 1.3) < 0, S.get('eye', dark))
            cv.paint(cap(L(1.8, 3.4), L(6.4, 2.3 if face != 'yell' else 1.9), 0.85) < 0, S.get('brow', dark))
            if face == 'yell':
                cv.paint(ell(L(4.8, -4.0), 2.0, 2.0) < 0, hexc('#4a1220'))
                cv.paint(cap(L(3.6, -3.0), L(6.0, -3.0), 0.5) < 0, hexc('#ffffff'))
            else:
                cv.paint(cap(L(3.6, -4.0), L(6.2, -3.7), 0.6) < 0, hexc('#5a2030'))
        S['face_fx'](cv, L, cap, ell, P)

    over = P.get('over', ())
    if 'ab' not in over:
        arm('b')
    leg('b')
    if 'lf' not in over:
        leg('f')
    torso()
    head()
    if 'lf' in over:
        leg('f')
    if 'ab' in over:
        arm('b')
    arm('f')
    img = cv.finish(OUT, orad=1.0)
    sm = P.get('smear')
    if sm:
        img = under(smear(sm, S), img)
    return img, J


def under(a, b):
    """image b over image a (1-bit alpha)."""
    out = a.copy()
    m = b[..., 3] > 0
    out[m] = b[m]
    return out


def smear(sm, S, ss=2):
    """motion arc: polyline in fighter space (thin -> thick), drawn without outline under the body."""
    pts, w = sm
    s = S['ps']
    cv = Canvas(CW, CH, ss)
    X, Y = cv.X, cv.Y
    n = len(pts) - 1
    # resample smooth (Catmull-Rom-ish by linear subdivision)
    fine = []
    for i in range(n):
        for t in np.linspace(0, 1, 6, endpoint=False):
            fine.append((pts[i][0] + (pts[i + 1][0] - pts[i][0]) * t, pts[i][1] + (pts[i + 1][1] - pts[i][1]) * t))
    fine.append(pts[-1])
    m = len(fine) - 1
    for i in range(m):
        r0, r1 = 0.4 + w * (i / m) ** 1.3, 0.4 + w * ((i + 1) / m) ** 1.3
        p0 = (OX + fine[i][0] * s, GY - fine[i][1] * s)
        p1 = (OX + fine[i + 1][0] * s, GY - fine[i + 1][1] * s)
        cv.part(sdf_capsule(X, Y, p0, p1, r0, r1), max(r1, 1.0), S['smear'], spec=0.0, rim=0.0, shadow=0.0, edge=0.0, light=1.25)
    return cv.finish(OUT, orad=0)


# ---------------------------------------------------------------------------------------------------
# styles

def _none(*a):
    pass


def kiro_style():
    skin = ramp('#6a2c34', '#bc6c50', '#eca47a', '#ffdcb8')
    top = ramp('#062a3c', '#0c6a82', '#1cb4c0', '#9cf4ec')
    hair = ramp('#0c0a24', '#221c4c', '#4a3c94', '#a898ec')
    sash = ramp('#5a0a1c', '#c0202c', '#ff5a3c', '#ffc08c')
    white = ramp('#6a6c94', '#b8bcd8', '#eceef8', '#ffffff')

    def torso_fx(cv, J, C, cap, ell, mixp, fwd, tun, P):
        hip, neck = J['hip'], J['neck']
        # open vest: skin strip down the front, gold trim
        a = mixp(hip, neck, 0.42)
        b = mixp(hip, neck, 0.95)
        f = 5.2
        a2 = (a[0] + fwd[0] * f, a[1] + fwd[1] * f)
        b2 = (b[0] + fwd[0] * (f - 1.6), b[1] + fwd[1] * (f - 1.6))
        cv.part(cap(a2, b2, 2.6, 3.2), 3.0, skin, shadow=0.0, edge=0.0)
        a3 = (a[0] + fwd[0] * (f - 3.2), a[1] + fwd[1] * (f - 3.2))
        b3 = (b[0] + fwd[0] * (f - 4.8), b[1] + fwd[1] * (f - 4.8))
        cv.paint(cap(a3, b3, 0.9) < 0, hexc('#ffd24a'))
        # sash tails behind the hip
        sw = P.get('sway', 0.0)
        k0 = (mixp(hip, neck, 0.36)[0] - fwd[0] * 6.0, mixp(hip, neck, 0.36)[1] - fwd[1] * 6.0)
        k1 = (k0[0] - 4.0 - sw * 5.0, k0[1] - 9.0 + abs(sw) * 2.0)
        k2 = (k1[0] - 2.0 - sw * 6.0, k1[1] - 8.0 + abs(sw) * 3.0)
        cv.part(cap(k0, k1, 2.6, 2.2), 2.0, sash, shadow=0.0)
        cv.part(cap(k1, k2, 2.2, 1.2), 1.6, sash, shadow=0.0)

    def hair_back(cv, L, cap, ell, P):
        sw = P.get('sway', 0.0)
        for (u, v, du, dv, r) in ((-4.5, 3.5, -8.0, 4.0, 3.4), (-5.5, 0.0, -9.0, -0.5, 3.0), (-4.5, -3.0, -6.5, -4.0, 2.4)):
            cv.part(cap(L(u, v), L(u + du - sw * 3, v + dv + abs(sw) * 1.5), r, 0.7), 2.2, hair)

    def hair_top(cv, L, cap, ell, P):
        sw = P.get('sway', 0.0)
        cv.part(sdf_union(ell(L(-1.6, 3.6), 8.0, 5.2), ell(L(-4.2, 0.5), 4.6, 6.6)), 4.2, hair)
        for (u, v, du, dv, r) in ((3.0, 6.4, 6.5, 4.6, 2.6), (0.0, 7.4, 2.5, 7.0, 2.8), (-3.5, 7.2, -4.0, 6.5, 2.8), (5.2, 4.6, 5.5, 0.6, 1.9)):
            cv.part(cap(L(u, v), L(u + du - sw * 2, v + dv), r, 0.6), 1.9, hair, shadow=0.0)
        # headband
        cv.part(cap(L(-6.6, 2.6), L(6.6, 3.4), 1.5), 1.2, sash, shadow=0.0, edge=0.0)

    return dict(name='kiro', ps=1.0, thigh=21.0, shin=21.0, torso=27.0, upper=13.0, fore=12.0, neck=3.0, headr=7.4, foot=8.5,
                r_thigh=6.6, r_knee=5.4, r_ankle=5.0, r_foot=3.2, r_waist=6.8, r_chest=9.0, r_upper=4.6, r_elbow=3.6, r_wrist=3.3,
                r_fist=4.3, r_neck=3.1,
                skin=skin, top=top, pants=white, shoe=ramp('#0a0a1c', '#1c2040', '#3c4880', '#8c9cdc'), sleeve=skin, forearm=skin,
                wrap=white, glove=sash, belt=sash, cuff=sash, hair=hair, smear=ramp('#3cc8f0', '#9cf0ff', '#ffffff', '#ffffff'),
                torso_fx=torso_fx, hair_back=hair_back, hair_top=hair_top, face_fx=_none, brow=hexc('#161030'),
                swaps=[dict(name='ember', hue=175, sat=1.05, only_hue=[160, 215]), dict(name='moss', hue=-70, sat=0.9, only_hue=[160, 215])])


def bront_style():
    skin = ramp('#3a1420', '#8a4430', '#c87a4c', '#f4bc88')
    purple = ramp('#16082c', '#44186c', '#8038b4', '#d49cf4')
    gold = ramp('#4a2206', '#b06a10', '#f4b828', '#fff4a8')
    iron = ramp('#14162a', '#3e4868', '#7e90b4', '#e4f0ff')
    red = ramp('#4a0614', '#b01420', '#f04428', '#ffb070')
    dark = ramp('#0c0612', '#2a1420', '#583026', '#a06a44')

    def torso_fx(cv, J, C, cap, ell, mixp, fwd, tun, P):
        hip, neck = J['hip'], J['neck']
        # chest and belly definition
        c = mixp(hip, neck, 0.70)
        cv.shade_mask(cap((c[0] + fwd[0] * 1.0, c[1] + fwd[1] * 1.0), (c[0] + fwd[0] * 10.0, c[1] + fwd[1] * 10.0 - 1.0), 0.8) < 0, 0.72)
        m0 = mixp(hip, neck, 0.42)
        cv.shade_mask(cap((m0[0] + fwd[0] * 5.0, m0[1] + fwd[1] * 5.0), (c[0] + fwd[0] * 5.0, c[1] + fwd[1] * 5.0), 0.7) < 0, 0.78)
        # leather strap from the front shoulder to the back hip
        a = (J['sf'][0] - 1.0, J['sf'][1] + 2.0)
        b = (m0[0] - fwd[0] * 8.5, m0[1] - fwd[1] * 8.5)
        cv.part(cap(a, b, 1.9), 1.4, dark, shadow=0.0, edge=0.0)
        cv.part(ell(mixp(a, b, 0.5), 2.2, 2.2), 1.6, gold, shadow=0.0, spec=0.9)

    def hair_back(cv, L, cap, ell, P):
        pass

    def hair_top(cv, L, cap, ell, P):
        # crest
        for i, (u, h) in enumerate(((4.5, 4.5), (2.2, 6.6), (-0.4, 7.6), (-3.0, 7.0), (-5.4, 5.0))):
            v0 = math.sqrt(max(7.6 * 7.6 - u * u, 1.0)) - 1.0
            cv.part(cap(L(u, v0), L(u - 1.6, v0 + h), 2.5, 1.0), 2.0, red, shadow=0.0)

    def face_fx(cv, L, cap, ell, P):
        # beard along the jaw
        cv.part(sdf_union(ell(L(2.4, -6.0), 4.6, 2.8), ell(L(-1.6, -4.2), 2.6, 3.2)), 2.4, dark, shadow=0.0)
        cv.paint(cap(L(-3.4, 3.2), L(1.4, 4.8), 0.6) < 0, hexc('#e8d0b0'))    # scar

    return dict(name='bront', ps=1.07, thigh=22.0, shin=21.5, torso=31.0, upper=14.5, fore=13.5, neck=2.4, headr=7.6, foot=10.0,
                r_thigh=9.0, r_knee=7.0, r_ankle=5.8, r_foot=4.2, r_waist=9.8, r_chest=13.2, r_upper=6.6, r_elbow=5.2, r_wrist=6.0,
                r_fist=5.9, r_neck=4.4,
                skin=skin, top=skin, pants=purple, shoe=dark, sleeve=skin, forearm=iron, wrap=None, glove=iron, belt=gold, buckle=red,
                kneepad=gold, cuff=dark, pauldron=gold, hair=red, smear=ramp('#f08020', '#ffd060', '#fff8d0', '#ffffff'),
                torso_fx=torso_fx, hair_back=hair_back, hair_top=hair_top, face_fx=face_fx, brow=hexc('#1a0a10'),
                swaps=[dict(name='jade', hue=-150, sat=1.0, only_hue=[250, 310]), dict(name='rust', hue=95, sat=1.1, only_hue=[250, 310])])


# ---------------------------------------------------------------------------------------------------
# poses (kiro units; scaled by the style's ps)

def poses(name):
    big = name == 'bront'
    if big:
        ST = dict(hip=(0, 35), lean=0.20, ff=(14, 0), fb=(-15, 0), hf=(11, -3), hb=(7, -8), head=-0.08, twist=0.55, face='n')
    else:
        ST = dict(hip=(0, 37), lean=0.12, ff=(11, 0), fb=(-12, 0), hf=(13, 3), hb=(8, -4), head=0.0, twist=0.5, face='n')

    def P(base=None, **kw):
        d = dict(ST if base is None else base)
        d.update(kw)
        return d

    hy = ST['hip'][1]
    hfx, hfy = ST['hf']
    hbx, hby = ST['hb']
    ffx, fbx = ST['ff'][0], ST['fb'][0]
    D = {}
    # idle: breathing
    for i, (dy, dh, dl) in enumerate(((0.0, 0.0, 0.0), (-0.7, 0.8, 0.012), (-1.5, 1.5, 0.03), (-0.8, 0.6, 0.016))):
        D['idle%d' % i] = P(hip=(0, hy + dy), hf=(hfx, hfy + dh), hb=(hbx + 0.3 * dh, hby + dh * 0.7), lean=ST['lean'] + dl,
                            sway=0.12 * dh, face='blink' if i == 3 and not big else 'n')
    # walk: shuffle, the feet never cross
    for i in range(6):
        ph = 2 * math.pi * i / 6
        s, c = math.sin(ph), math.cos(ph)
        D['walk%d' % i] = P(hip=(1.5 * s, hy - 0.6 + 1.0 * abs(c)), ff=(ffx + 5.5 * s, max(0.0, 3.5 * c)),
                            fb=(fbx + 5.5 * math.sin(ph - 1.9), max(0.0, 3.5 * math.cos(ph - 1.9))),
                            hf=(hfx + 1.0 * c, hfy + 0.8 * s), hb=(hbx - 1.0 * c, hby - 0.8 * s), sway=0.3 * c)
    CR = P(hip=(-1, 19), lean=0.30, ff=(ffx + 1, 0), fb=(fbx + 3, 0), hf=(12, 6), hb=(8, 1), head=-0.1)
    D['crouch'] = CR
    D['crt'] = P(hip=(-0.5, 28), lean=0.22, hf=(12, 5), hb=(8, -1))
    D['jump0'] = P(hip=(0, 40), lean=0.05, ff=(5, 2), fb=(-7, 7), hf=(8, 16), hb=(2, 12), sway=-0.8, lift=4)
    D['jump1'] = P(hip=(0, 34), lean=0.25, ff=(9, 15), fb=(-2, 19), hf=(13, 2), hb=(8, -4), sway=0.0, lift=10)
    D['jump2'] = P(hip=(0, 40), lean=-0.02, ff=(8, 4), fb=(-9, 11), hf=(14, 10), hb=(-10, 8), sway=0.9, lift=4)
    D['dashf'] = P(hip=(5, 32), lean=0.50, ff=(20, 1), fb=(-19, 6), hf=(8, -8), hb=(-10, -6), sway=1.0)
    D['dashb'] = P(hip=(-5, 36), lean=-0.22, ff=(8, 7), fb=(-15, 0), hf=(12, 6), hb=(8, 0), sway=-0.8, head=0.2)
    D['blockst'] = P(hip=(-2, hy - 1), lean=-0.04, hf=(8, 8), hb=(7, 5), head=0.22, twist=0.2, ef=-1, eb=-1)
    D['blockcr'] = P(CR, hip=(-2, 19), lean=0.2, hf=(8, 10), hb=(7, 6), head=0.25, twist=0.2)
    D['hitst0'] = P(hip=(-3, hy - 1), lean=-0.32, head=-0.45, hf=(6, -14), hb=(-8, -10), face='hit', sway=-1.0, ff=(ffx - 2, 0))
    D['hitst1'] = P(hip=(-5, hy - 3), lean=0.50, head=0.35, hf=(7, -10), hb=(2, -12), face='hit', sway=0.8)
    D['hitcr'] = P(CR, hip=(-3, 20), lean=0.02, head=-0.4, hf=(8, -6), hb=(-4, -6), face='hit')
    FL = P(hip=(0, 40), lean=-0.1, ff=(10, 12), fb=(-4, 4), hf=(12, 14), hb=(-6, 14), head=-0.3, face='hit')
    D['fall0'] = P(FL, rot=0.75, lift=6)
    D['fall1'] = P(FL, rot=1.45, lift=3, ff=(8, 18), fb=(-2, 10))
    D['down'] = P(hip=(0, 42), lean=0.0, ff=(4, 2), fb=(-3, 0), hf=(4, -18), hb=(-8, -16), head=0.1, face='ko', rot=math.pi / 2)
    D['wake0'] = P(hip=(-6, 13), lean=0.55, ff=(12, 0), fb=(4, 0), hf=(6, -16), hb=(-10, -14), head=0.1)
    D['win0'] = P(hip=(0, hy + 2), lean=0.0, hf=(10, 2), hb=(4, -12), face='n', twist=0.2)
    D['win1'] = P(hip=(0, hy + 4), lean=-0.06, ff=(7, 0), fb=(-8, 0), hf=(8, 16), hb=(3, -12), face='yell', twist=0.2, sway=-0.5)
    D['win2'] = P(hip=(0, hy + 5), lean=-0.08, ff=(7, 0), fb=(-8, 0), hf=(4, 25), hb=(3, -12), face='yell', twist=0.2, sway=0.4, ef=1)
    # punches
    D['jab'] = P(hip=(2, hy), lean=ST['lean'] + 0.10, hf=(25, 1), twist=0.95, sway=0.4)
    D['pwind'] = P(hip=(-1, hy), lean=ST['lean'] - 0.04, hb=(-5, -1), twist=0.75, hf=(11, 2))
    D['cross'] = P(hip=(5, hy - 1), lean=ST['lean'] + 0.22, hb=(27, 3), hf=(4, -4), twist=-0.9, fb=(fbx + 3, 2), over=('ab',), sway=0.8)
    D['hpant'] = P(hip=(-4, hy - 2), lean=ST['lean'] - 0.16, hb=(-12, 2), hf=(10, 0), twist=0.9, eb=1, sway=-0.6)
    D['hphit'] = P(hip=(8, hy - 2), lean=ST['lean'] + 0.34, hb=(25, 8), hf=(2, -8), twist=-1.0, ff=(ffx + 4, 0), fb=(fbx + 5, 2), over=('ab',),
                   face='yell', sway=1.0, smear=([(-6, 62), (10, 76), (28, 72), (36, 62)], 5.0))
    D['hpfol'] = P(hip=(9, hy - 3), lean=ST['lean'] + 0.48, hb=(15, -10), hf=(-2, -8), twist=-0.8, ff=(ffx + 4, 0), fb=(fbx + 5, 2), over=('ab',), sway=0.5)
    # kicks (front leg)
    D['kch'] = P(hip=(-2, hy + 2), lean=ST['lean'] - 0.2, ff=(10, 21), fb=(fbx + 5, 0), hf=(10, 4), hb=(4, -6), over=('lf',), kf=1)
    D['lk'] = P(hip=(-2, hy + 2), lean=ST['lean'] - 0.28, ff=(31, 9), fb=(fbx + 5, 0), hf=(9, 4), hb=(-2, -8), over=('lf',), sway=-0.4)
    D['mk'] = P(hip=(-1, hy + 4), lean=ST['lean'] - 0.55, ff=(38, 37), fb=(fbx + 6, 0), hf=(6, 6), hb=(-8, -4), over=('lf',), sway=-0.8)
    D['hkant'] = P(hip=(1, hy + 1), lean=ST['lean'] + 0.12, ff=(2, 12), fb=(fbx + 6, 0), hf=(12, 6), hb=(-8, 2), twist=-0.4, over=('lf',), sway=0.6)
    D['hkhit'] = P(hip=(0, hy + 5), lean=ST['lean'] - 0.72, ff=(33, 61), fb=(fbx + 7, 0), hf=(4, 10), hb=(-12, -2), over=('lf',), face='yell', sway=-1.0,
                   smear=([(6, 30), (26, 42), (38, 58), (38, 70)], 5.5))
    D['hkfol'] = P(hip=(1, hy + 3), lean=ST['lean'] - 0.3, ff=(24, 26), fb=(fbx + 7, 0), hf=(10, 2), hb=(-8, -4), over=('lf',), sway=-0.3)
    # crouching
    D['crp'] = P(CR, hf=(25, 1), twist=0.95, lean=0.36)
    D['crhp0'] = P(CR, hip=(1, 20), lean=0.42, hb=(6, -14), hf=(8, 2), twist=-0.3)
    D['crhp1'] = P(hip=(4, hy + 3), lean=-0.10, hb=(9, 25), hf=(2, -8), twist=-0.9, ff=(ffx + 2, 0), fb=(fbx + 5, 2), eb=1, over=('ab',), face='yell',
                   sway=-0.9, smear=([(20, 22), (24, 44), (20, 64), (12, 80)], 5.0))
    D['crlk'] = P(CR, hip=(-3, 19), lean=0.12, ff=(33, 2), hf=(8, 4), hb=(-4, -4), over=('lf',))
    D['sweep0'] = P(CR, hip=(-2, 18), lean=0.18, ff=(8, 4), hf=(8, 2), hb=(-8, -8))
    D['sweep1'] = P(CR, hip=(-4, 17), lean=-0.42, ff=(40, 3), fb=(fbx + 4, 0), hf=(2, 2), hb=(-10, -14), over=('lf',), sway=-0.8,
                    smear=([(8, 14), (22, 4), (36, 2), (46, 4)], 4.5))
    # air
    D['jp'] = P(hip=(0, 34), lean=0.42, ff=(6, 14), fb=(-8, 16), hf=(19, -12), hb=(4, -2), twist=0.9, lift=10, face='yell')
    D['jk'] = P(hip=(0, 36), lean=-0.20, ff=(28, 8), fb=(-2, 20), hf=(8, 6), hb=(-8, 4), lift=8, over=('lf',), face='yell', sway=-0.8)
    # throw
    D['thr0'] = P(hip=(5, hy - 1), lean=ST['lean'] + 0.25, hf=(21, 2), hb=(19, -3), twist=0.0, over=('ab',))
    D['thr1'] = P(hip=(0, hy - 3), lean=ST['lean'] + 0.05, hf=(12, 4), hb=(11, -2), twist=0.0, over=('ab',))
    D['thr2'] = P(hip=(6, hy - 5), lean=ST['lean'] + 0.55, hf=(22, -12), hb=(20, -16), twist=0.0, over=('ab',), face='yell', sway=1.0)
    D['sup0'] = P(hip=(0, hy - 3), lean=-0.10, ff=(ffx + 3, 0), fb=(fbx - 3, 0), hf=(10, -14), hb=(-10, -12), twist=0.0, face='yell', head=-0.2, sway=-0.6)
    if big:
        D['q0'] = P(hip=(-2, hy + 3), lean=-0.12, hb=(2, 25), hf=(10, 4), twist=-0.6, eb=1, over=('ab',), sway=-0.5)
        D['q1'] = P(hip=(5, 24), lean=0.72, hb=(17, -24), hf=(6, -14), twist=-0.8, ff=(ffx + 3, 0), over=('ab',), face='yell', sway=1.0,
                    smear=([(2, 78), (22, 66), (30, 40), (27, 12)], 5.5))
        D['br0'] = P(hip=(-5, hy - 5), lean=0.30, hf=(4, -4), hb=(-6, -10), twist=0.9, ff=(ffx - 2, 0))
        D['br1'] = P(hip=(8, hy - 6), lean=0.66, ff=(ffx + 8, 0), fb=(fbx - 2, 3), hf=(2, -6), hb=(-10, -12), twist=1.0, head=-0.35, face='yell', sway=1.0)
        D['br2'] = P(hip=(-2, hy - 2), lean=-0.10, ff=(ffx + 5, 0), fb=(fbx, 0), hf=(10, -4), hb=(-6, -8), sway=-0.6)
        D['up1'] = P(hip=(3, hy + 4), lean=-0.16, hf=(9, 25), hb=(6, 23), twist=0.2, ff=(8, 10), fb=(-6, 2), ef=1, eb=1, over=('ab',), face='yell', lift=6,
                     sway=-1.0, smear=([(22, 20), (26, 44), (22, 66), (14, 84)], 5.5))
        D['up2'] = P(hip=(0, 38), lean=0.0, hf=(6, 22), hb=(2, 16), ff=(8, 12), fb=(-6, 6), ef=1, eb=1, lift=8, sway=0.5)
    else:
        D['fb0'] = P(hip=(-3, hy - 2), lean=-0.06, hf=(-1, -10), hb=(-6, -12), twist=0.9, sway=-0.5)
        D['fb1'] = P(hip=(5, hy - 2), lean=ST['lean'] + 0.22, hf=(24, -2), hb=(22, -7), twist=0.1, ff=(ffx + 4, 0), over=('ab',), face='yell', sway=1.0)
        D['dp1'] = P(hip=(3, hy + 4), lean=-0.14, hb=(8, 25), hf=(0, -8), twist=-0.9, ff=(10, 16), fb=(-5, 2), eb=1, over=('ab',), face='yell', lift=6,
                     sway=-1.0, smear=([(20, 20), (25, 44), (21, 66), (12, 84)], 5.0))
        D['dp2'] = P(hip=(0, 38), lean=0.04, hb=(4, 22), hf=(6, 0), ff=(8, 14), fb=(-6, 6), eb=1, lift=8, sway=0.5)
        D['ck1'] = P(hip=(-2, 32), lean=-0.62, ff=(38, 26), fb=(4, 28), hf=(4, 8), hb=(-12, 2), over=('lf',), face='yell', lift=6, sway=-1.0,
                     smear=([(-34, 44), (-18, 38), (0, 34), (18, 32)], 4.5))
    return D


# ---------------------------------------------------------------------------------------------------
# boxes

def _bound(pts, px, py):
    xs = [p[0] for p in pts]
    ys = [p[1] for p in pts]
    return [int(round(min(xs) - px)), int(round(max(0, min(ys) - py))), int(round(max(xs) + px)), int(round(max(ys) + py))]


def hurt_boxes(J, P, S, attack=None):
    if J['rot'] or P.get('flat'):
        return [_bound([J[k] for k in ('head', 'hip', 'af', 'ab', 'kf', 'kb', 'sf')], 5, 5)]
    r = S['headr']
    out = [_bound([J['head']], r, r + 1), _bound([J['sf'], J['sb'], J['hip']], S['r_chest'] - 1, 3)]
    legs = [J['hip'], J['kf'], J['kb']] + [J['a' + k] for k in 'fb' if attack != 'f' + k]
    b = _bound(legs, 5, 4)
    out.append(b)
    if attack in ('hf', 'hb'):
        out.append(_bound([J['e' + attack[1]], J['s' + attack[1]]], 4, 4))
    return out


def hit_box(J, S, what):
    if isinstance(what, (list, tuple)):
        return [int(round(v * (S['ps'] if i != 1 else 1.0))) for i, v in enumerate(what)]
    if what == 'body':
        b = _bound([J['sf'], J['hip'], J['head']], 4, 0)
        b[0] += 6
        b[2] += 10
        return b
    if what in ('hf', 'hb'):
        tip, base = J.get('fist' + what[1], J[what]), J['e' + what[1]]
        pad = S['r_fist'] + 2.5
    else:
        tip, base = J['a' + what[1]], J['k' + what[1]]
        pad = S['r_foot'] + 4.0
    mid = ((tip[0] + base[0]) / 2, (tip[1] + base[1]) / 2)
    b = _bound([mid, tip], pad, pad)
    b[2] += 4
    return b


# ---------------------------------------------------------------------------------------------------
# move data

def F(s, d, **kw):
    f = dict(s=s, d=d)
    f.update(kw)
    return f


def fighter_data(name):
    """-> (params, anims {name: (loop, [F])}, moves [dict with frames of F], shots)."""
    big = name == 'bront'
    k = 1 if big else 0           # slower, heavier
    A = {
        'idle': (True, [F('idle0', 9), F('idle1', 8), F('idle2', 10), F('idle3', 8), F('idle2', 8) if big else F('idle1', 8)]),
        'walk_f': (True, [F('walk%d' % i, 5 + k) for i in range(6)]),
        'walk_b': (True, [F('walk%d' % i, 6 + k) for i in (5, 4, 3, 2, 1, 0)]),
        'crouch': (False, [F('crt', 2), F('crouch', 4, push=1)]),
        'jump': (False, [F('jump0', 4, push=2), F('jump1', 4, push=2), F('jump2', 4, push=2)]),
        'dash_f': (False, [F('dashf', 12)]),
        'dash_b': (False, [F('dashb', 12)]),
        'block_st': (False, [F('blockst', 4)]),
        'block_cr': (False, [F('blockcr', 4, push=1)]),
        'hit_st': (False, [F('hitst0', 7), F('hitst1', 8)]),
        'hit_cr': (False, [F('hitcr', 8, push=1)]),
        'fall': (False, [F('fall0', 12, push=2), F('fall1', 10, push=2)]),
        'down': (False, [F('down', 8, push=2)]),
        'wake': (False, [F('wake0', 9, flags=['invul']), F('crt', 7, flags=['invul'])]),
        'thrown': (False, [F('hitst0', 8, push=2)]),
        'win': (False, [F('win0', 10), F('win1', 7), F('win2', 30)]),
        'land': (False, [F('crt', 4)]),
    }
    A['jump_f'] = A['jump_b'] = A['jump']
    lo, me, hv = 0, 1, 1
    N = []

    def move(nm, frames, **kw):
        m = dict(name=nm, frames=frames)
        m.update(kw)
        N.append(m)

    sp = ['special', 'super']
    d = 1.25 if big else 1.0
    move('lp', [F('idle0', 3 + k), F('jab', 3, hit='hf'), F('idle0', 5 + k)], buttons=['lp'], damage=8 * d, hitstun=13, blockstun=10, hitstop=5,
         push_hit=2.2, push_block=2.6, meter_gain=8, cancel=sp, sfx=0)
    move('mp', [F('pwind', 4 + k), F('cross', 4, hit='hb'), F('pwind', 7 + k)], buttons=['mp'], damage=15 * d, hitstun=16, blockstun=12, hitstop=7,
         push_hit=2.8, push_block=3.2, meter_gain=12, cancel=sp, sfx=0)
    move('hp', [F('hpant', 7 + 2 * k), F('hphit', 4, hit='hb', vx=1.0), F('hpfol', 7 + k), F('pwind', 5 + k)], buttons=['hp'], damage=24 * d, hitstun=20,
         blockstun=15, hitstop=11, push_hit=3.8, push_block=4.0, meter_gain=18, cancel=sp, sfx=1)
    move('lk', [F('kch', 4 + k), F('lk', 3, hit='ff'), F('kch', 6 + k)], buttons=['lk'], damage=9 * d, hitstun=13, blockstun=10, hitstop=5,
         push_hit=2.4, push_block=2.8, meter_gain=8, cancel=sp, sfx=0)
    move('mk', [F('kch', 5 + k), F('mk', 4, hit='ff'), F('kch', 9 + k)], buttons=['mk'], damage=16 * d, hitstun=16, blockstun=12, hitstop=7,
         push_hit=3.0, push_block=3.4, meter_gain=12, sfx=0)
    move('hk', [F('hkant', 8 + 2 * k), F('hkhit', 4, hit='ff'), F('hkfol', 8 + k), F('kch', 4 + k)], buttons=['hk'], damage=26 * d, hitstun=20,
         blockstun=15, hitstop=12, push_hit=4.0, push_block=4.2, meter_gain=18, flags=['knockdown'], launch=[2.4, 4.2], sfx=1)
    C1 = dict(push=1)
    move('cr_p', [F('crouch', 3 + k, **C1), F('crp', 3, hit='hf', **C1), F('crouch', 5 + k, **C1)], stance=['crouch'], buttons=['lp', 'mp'], damage=8 * d,
         hitstun=13, blockstun=10, hitstop=5, push_hit=2.2, push_block=2.6, meter_gain=8, cancel=sp, sfx=0)
    move('cr_hp', [F('crhp0', 5 + k, **C1), F('crhp1', 5, hit='hb'), F('crt', 12 + k)], stance=['crouch'], buttons=['hp'], damage=22 * d, hitstun=20,
         blockstun=14, hitstop=10, push_hit=2.0, push_block=3.6, meter_gain=16, flags=['launch'], launch=[0.9, 5.6], cancel=sp, sfx=1)
    move('cr_lk', [F('crouch', 4 + k, **C1), F('crlk', 3, hit='ff', **C1), F('crouch', 6 + k, **C1)], stance=['crouch'], buttons=['lk', 'mk'], damage=9 * d,
         hitstun=13, blockstun=10, hitstop=5, push_hit=2.2, push_block=2.6, meter_gain=8, flags=['low'], cancel=sp, sfx=0)
    move('sweep', [F('sweep0', 6 + k, **C1), F('sweep1', 5, hit='ff', **C1), F('sweep0', 8 + k, **C1), F('crouch', 5, **C1)], stance=['crouch'], buttons=['hk'],
         damage=20 * d, hitstun=20, blockstun=14, hitstop=10, push_hit=3.0, push_block=3.8, meter_gain=16, flags=['low', 'knockdown'],
         launch=[1.4, 3.4], sfx=1)
    move('j_p', [F('jump1', 3, push=2), F('jp', 40, hit='hf', push=2)], stance=['air'], buttons=['lp', 'mp', 'hp'], damage=16 * d, hitstun=17, blockstun=12,
         hitstop=8, push_hit=2.6, push_block=3.0, meter_gain=12, flags=['high'], sfx=0)
    move('j_k', [F('jump1', 4, push=2), F('jk', 40, hit='ff', push=2)], stance=['air'], buttons=['lk', 'mk', 'hk'], damage=18 * d, hitstun=18, blockstun=13,
         hitstop=9, push_hit=2.8, push_block=3.2, meter_gain=12, flags=['high'], sfx=1)
    move('throw', [F('thr0', 4), F('thr0', 2, hit=[4, 24, 30, 74]), F('thr1', 10), F('thr2', 7, ev='release'), F('idle0', 12)], kind='throw',
         buttons=['lp', 'lk'], flags=['allbtn'], damage=30 * d, hitstop=10, launch=[2.4, 4.4], meter_gain=16, range=30, sfx=0)
    if big:
        shots = [dict(name='quake', sprites=['quake0', 'quake1', 'quake2'], rate=4, vx=3.0, ox=34, oy=16, hw=15, hh=15, life=220, hits=1)]
        move('quake', [F('q0', 10), F('q1', 3, ev='shot', push=1), F('q1', 18, push=1), F('crt', 7)], kind='special', motion='qcf',
             stance=['stand', 'crouch'], buttons=['lp', 'mp', 'hp'], damage=20, chip=2, hitstun=18, blockstun=13, hitstop=8, push_hit=3.0, push_block=3.4,
             meter_gain=14, shot='quake', cancel=['super'], sfx=2)
        move('bullrush', [F('br0', 5), F('br1', 16, vx=4.6, hit='body'), F('br2', 13)], kind='special', motion='charge_bf', stance=['stand', 'crouch'],
             buttons=['lp', 'mp', 'hp'], damage=28, chip=3, hitstun=20, blockstun=15, hitstop=12, push_hit=3.5, push_block=4.5, meter_gain=18,
             flags=['knockdown'], launch=[3.0, 4.0], sfx=2)
        move('skybreak', [F('crt', 4, flags=['invul']), F('up1', 3, flags=['invul', 'setvy'], vy=5.9, vx=1.0, hit='hf', push=2),
                          F('up1', 6, vx=1.0, hit='hf', push=2), F('up2', 20, vx=0.6, push=2)], kind='special', motion='dp', stance=['stand', 'crouch'],
             buttons=['lk', 'mk', 'hk'], damage=30, chip=3, hitstun=20, blockstun=14, hitstop=12, push_hit=2.0, push_block=3.0, meter_gain=18,
             flags=['knockdown', 'antiair'], launch=[1.6, 5.8], sfx=2)
        move('titan', [F('sup0', 18, flags=['invul'])] + [F('br1', 6, vx=4.6, hit='body', flags=['rehit']) for _ in range(3)] +
             [F('hpant', 4), F('hphit', 6, hit='hb', flags=['rehit', 'knock'], vx=1.5), F('hpfol', 16)], kind='super', motion='qcf2',
             stance=['stand', 'crouch'], buttons=['lp', 'mp', 'hp'], damage=20, chip=3, hitstun=22, blockstun=14, hitstop=9, push_hit=1.2, push_block=2.6,
             meter_cost=200, launch=[3.2, 5.0], sfx=3)
        par = dict(name='bront', health=1000, meter_max=200, walk_f=1.25, walk_b=0.95, dash_f=3.8, dash_b=3.2, dash_tf=13, dash_tb=12, prejump=5, land=4,
                   jump_vy=6.1, jump_vx=1.7, gravity=0.36, push_stand=[-14, 0, 14, 88], push_crouch=[-15, 0, 15, 58], down_ticks=36, tech_ticks=8,
                   throw_x=30)
    else:
        shots = [dict(name='bolt', sprites=['bolt0', 'bolt1', 'bolt2'], rate=3, vx=3.7, ox=36, oy=52, hw=13, hh=9, life=220, hits=1)]
        move('bolt', [F('fb0', 8), F('fb1', 3, ev='shot'), F('fb1', 16), F('idle0', 6)], kind='special', motion='qcf', stance=['stand', 'crouch'],
             buttons=['lp', 'mp', 'hp'], damage=18, chip=2, hitstun=17, blockstun=12, hitstop=7, push_hit=2.8, push_block=3.2, meter_gain=14, shot='bolt',
             cancel=['super'], sfx=2)
        move('rise', [F('crt', 3, flags=['invul']), F('dp1', 3, flags=['invul', 'setvy'], vy=6.6, vx=1.2, hit='hb', push=2),
                      F('dp1', 5, vx=1.2, hit='hb', push=2), F('dp2', 20, vx=0.7, push=2)], kind='special', motion='dp', stance=['stand', 'crouch'],
             buttons=['lp', 'mp', 'hp'], damage=28, chip=3, hitstun=20, blockstun=14, hitstop=11, push_hit=2.0, push_block=3.0, meter_gain=18,
             flags=['knockdown', 'antiair'], launch=[1.5, 5.8], sfx=2)
        move('comet', [F('kch', 5), F('ck1', 14, vx=4.3, hit='ff', push=2), F('crt', 11)], kind='special', motion='qcb', stance=['stand', 'crouch'],
             buttons=['lk', 'mk', 'hk'], damage=22, chip=2, hitstun=20, blockstun=13, hitstop=10, push_hit=3.2, push_block=4.2, meter_gain=16,
             flags=['knockdown'], launch=[2.8, 3.8], sfx=2)
        fl = [F('sup0', 16, flags=['invul'])]
        for i in range(3):
            fl += [F('jab', 3, vx=3.0, hit='hf', flags=['rehit']), F('cross', 3, vx=3.0, hit='hb', flags=['rehit'])]
        fl += [F('crt', 2), F('dp1', 3, flags=['setvy', 'rehit', 'knock'], vy=7.0, vx=1.0, hit='hb', push=2), F('dp1', 5, vx=1.0, hit='hb', flags=['knock'], push=2),
               F('dp2', 20, vx=0.5, push=2)]
        move('storm', fl, kind='super', motion='qcf2', stance=['stand', 'crouch'], buttons=['lp', 'mp', 'hp'], damage=13, chip=2, hitstun=20, blockstun=12,
             hitstop=6, push_hit=0.8, push_block=2.4, meter_cost=200, launch=[1.4, 6.2], sfx=3)
        par = dict(name='kiro', health=1000, meter_max=200, walk_f=1.55, walk_b=1.15, dash_f=4.2, dash_b=3.6, dash_tf=12, dash_tb=12, prejump=4, land=3,
                   jump_vy=6.5, jump_vx=1.95, gravity=0.36, push_stand=[-11, 0, 11, 82], push_crouch=[-12, 0, 12, 54], down_ticks=34, tech_ticks=8,
                   throw_x=26)
    return par, A, N, shots


# ---------------------------------------------------------------------------------------------------
# projectiles, sparks, dust

def bolt_frame(i, w=64, h=40, ss=3):
    cv = Canvas(w, h, ss)
    X, Y = cv.X, cv.Y
    R = ramp('#0a3c9c', '#28a0f0', '#9cf0ff', '#ffffff')
    c = (40.0, 20.0)
    # trailing wisps, then the core
    for k in range(5):
        t = (k + 1) / 5
        yy = c[1] + math.sin(i * 2.1 + k * 1.7) * 5.0 * t
        cv.part(sdf_capsule(X, Y, (c[0] - 6 - 30 * t, yy), (c[0] - 6 - 30 * t + 10, yy - math.cos(i * 2.1 + k) * 2.5), 3.2 * (1 - t) + 1.0, 0.6), 2.0, R,
                spec=0.0, rim=0.0, shadow=0.0, edge=0.0, light=0.75 + 0.2 * (1 - t))
    cv.part(sdf_ellipse(X, Y, c, 13.0 + (i % 2), 10.5 - (i % 2)), 10.0, R, spec=0.6, rim=0.0, shadow=0.0, edge=0.0, light=1.15)
    cv.paint(sdf_ellipse(X, Y, (c[0] + 2, c[1]), 6.5, 5.0) < 0, hexc('#ffffff'))
    for k in range(3):
        a = i * 1.3 + k * 2.1
        p0 = (c[0] + math.cos(a) * 9, c[1] + math.sin(a) * 7)
        p1 = (c[0] + math.cos(a + 0.5) * 17, c[1] + math.sin(a + 0.5) * 12)
        cv.part(sdf_capsule(X, Y, p0, p1, 1.4, 0.5), 1.2, R, spec=0.0, rim=0.0, shadow=0.0, edge=0.0, light=1.3)
    return cv.finish((10, 40, 140), orad=0.7)


def quake_frame(i, w=64, h=40, ss=3):
    cv = Canvas(w, h, ss)
    X, Y = cv.X, cv.Y
    R = ramp('#2a1408', '#7a4418', '#c88838', '#ffe0a0')
    Fi = ramp('#a02808', '#f07818', '#ffd040', '#ffffc0')
    base = h - 3.0
    for k, (x, hh, r) in enumerate(((14, 14, 5.0), (26, 24, 6.5), (40, 34, 7.5), (52, 22, 5.5))):
        hh2 = hh * (0.8 + 0.2 * math.sin(i * 2.1 + k * 1.3))
        cv.part(sdf_capsule(X, Y, (x, base), (x + 4, base - hh2), r, 1.0), r * 0.8, R, spec=0.2, rim=0.5, shadow=0.3)
    for k in range(4):
        x = 12 + k * 13 + (i * 5) % 7
        cv.part(sdf_ellipse(X, Y, (x, base - 3 - (k * 7 + i * 3) % 9), 3.0, 3.6), 2.6, Fi, spec=0.0, rim=0.0, shadow=0.0, edge=0.0, light=1.2)
    return cv.finish((40, 14, 6), orad=0.8)


def spark_frame(kind, i, n, size, ss=3):
    cv = Canvas(size, size, ss)
    X, Y = cv.X, cv.Y
    c = (size / 2.0, size / 2.0)
    t = i / max(n - 1, 1)
    if kind == 'hit':
        R = ramp('#e03808', '#ff9c18', '#fff060', '#ffffff')
        rays = 9
        rr = size * (0.20 + 0.28 * t)
        for k in range(rays):
            a = k * 2 * math.pi / rays + 0.3
            l0, l1 = rr * (0.25 + 0.5 * t), rr * (1.0 if k % 2 else 0.72)
            w = (size * 0.075) * (1 - 0.75 * t)
            cv.part(sdf_capsule(X, Y, (c[0] + math.cos(a) * l0, c[1] + math.sin(a) * l0), (c[0] + math.cos(a) * l1, c[1] + math.sin(a) * l1), w, 0.4),
                    max(w, 0.8), R, spec=0.0, rim=0.0, shadow=0.0, edge=0.0, light=1.1)
        if t < 0.7:
            cr = size * 0.20 * (1 - t)
            cv.part(sdf_ellipse(X, Y, c, cr, cr), cr, R, spec=0.0, rim=0.0, shadow=0.0, edge=0.0, light=1.4)
        return cv.finish((150, 30, 0), orad=0.6)
    if kind == 'block':
        R = ramp('#1838a8', '#3c90f0', '#a0e8ff', '#ffffff')
        r0 = size * (0.14 + 0.26 * t)
        ring = np.abs(np.hypot(X - c[0], Y - c[1]) - r0) - size * 0.05 * (1 - 0.6 * t)
        cv.part(ring, 1.5, R, spec=0.0, rim=0.0, shadow=0.0, edge=0.0, light=1.2)
        for k in range(4):
            a = k * math.pi / 2 + 0.6
            cv.part(sdf_capsule(X, Y, (c[0] + math.cos(a) * r0, c[1] + math.sin(a) * r0),
                                (c[0] + math.cos(a) * (r0 + size * 0.14), c[1] + math.sin(a) * (r0 + size * 0.14)), 1.6 * (1 - 0.5 * t), 0.4), 1.2, R,
                    spec=0.0, rim=0.0, shadow=0.0, edge=0.0, light=1.3)
        return cv.finish((10, 30, 120), orad=0.6)
    # dust
    R = ramp('#5a4838', '#9c8468', '#d4c4a4', '#f8f0dc')
    for k in range(5):
        a = k * 1.3
        px = c[0] + (k - 2) * size * 0.13 * (0.5 + t)
        py = size * 0.72 - t * size * 0.20 - (k % 2) * 3
        rr = size * 0.16 * (1 - 0.55 * t) * (1 - 0.12 * abs(k - 2))
        cv.part(sdf_ellipse(X, Y, (px, py), rr * 1.2, rr), max(rr * 0.9, 1.0), R, spec=0.0, rim=0.2, shadow=0.2, edge=0.1)
    return cv.finish((60, 44, 34), orad=0.6)


FX_FRAMES = [('hit', 4, 56), ('lhit', 3, 36), ('block', 3, 44), ('dust', 4, 40)]


def build_fx(outdir, log=print):
    """sparks and dust -> outdir/fx/*.png + outdir/fx.json. Frame order: hit0-3, lhit0-2, block0-2, dust0-3, shadow."""
    d = os.path.join(outdir, 'fx')
    os.makedirs(d, exist_ok=True)
    files = []
    for nm, n, size in FX_FRAMES:
        for i in range(n):
            save_png(os.path.join(d, '%s%d.png' % (nm, i)), spark_frame('hit' if nm == 'lhit' else nm, i, n, size))
            files.append('fx/%s%d.png' % (nm, i))
    # ground shadow (drawn translucent)
    cv = Canvas(56, 12, 3)
    cv.paint(sdf_ellipse(cv.X, cv.Y, (28.0, 6.0), 26.0, 5.0) < 0, hexc('#140a24'))
    save_png(os.path.join(d, 'shadow.png'), cv.finish((20, 10, 36), orad=0))
    files.append('fx/shadow.png')
    json.dump(dict(frames=files, colors=255, trim=True, pitch='auto'), open(os.path.join(outdir, 'fx.json'), 'w'), indent=1)
    log('fx %d frames' % len(files))


# ---------------------------------------------------------------------------------------------------
# build

def build_fighter(name, outdir, ss=3, log=print, only=None):
    """renders every pose used by the move data, writes the sheet manifest and the fighter JSON."""
    S = kiro_style() if name == 'kiro' else bront_style()
    D = poses(name)
    par, A, N, shots = fighter_data(name)
    d = os.path.join(outdir, name)
    os.makedirs(d, exist_ok=True)
    order, joints = [], {}

    def use(fl):
        for f in fl:
            if f['s'] not in order:
                order.append(f['s'])
    for a in ('idle', 'walk_f', 'crouch', 'jump', 'dash_f', 'dash_b', 'block_st', 'block_cr', 'hit_st', 'hit_cr', 'fall', 'down', 'wake', 'win'):
        use(A[a][1])
    for a in A.values():
        use(a[1])
    for m in N:
        use(m['frames'])
    for pn in order:
        if only and pn not in only:
            joints[pn] = solve(D[pn], S)
            joints[pn]['fistf'], joints[pn]['fistb'] = joints[pn]['hf'], joints[pn]['hb']
            continue
        img, J = render(D[pn], S, ss)
        joints[pn] = J
        save_png(os.path.join(d, pn + '.png'), img)
    files = [name + '/' + pn + '.png' for pn in order]
    sf = bolt_frame if name == 'kiro' else quake_frame
    for sh in shots:
        for i, sn in enumerate(sh['sprites']):
            if not only:
                save_png(os.path.join(d, sn + '.png'), sf(i))
            files.append(name + '/' + sn + '.png')
    json.dump(dict(frames=files, colors=255, trim=True, pitch='auto', mirror='h', swaps=S['swaps']), open(os.path.join(outdir, name + '.json'), 'w'),
              indent=1)

    ox, oy = CW // 2 - OX, -(CH - GY)

    def frame(f):
        J, P = joints[f['s']], D[f['s']]
        o = dict(s=f['s'], d=f['d'], ox=ox, oy=oy)
        hit = f.get('hit')
        o['hurt'] = hurt_boxes(J, P, S, hit if isinstance(hit, str) else None)
        if hit:
            o['hit'] = [hit_box(J, S, hit)]
        for k in ('vx', 'vy', 'flags', 'ev', 'push'):
            if k in f:
                o[k] = f[k]
        return o

    ft = dict(par)
    ft['sheet'] = name + '.json'
    ft['anims'] = {a: dict(loop=lp, frames=[frame(f) for f in fl]) for a, (lp, fl) in A.items()}
    ft['shots'] = shots
    mv = []
    for m in N:
        o = dict(m)
        o['frames'] = [frame(f) for f in m['frames']]
        mv.append(o)
    ft['moves'] = mv
    json.dump(ft, open(os.path.join(outdir, name + '_ft.json'), 'w'), indent=1)
    log('%s: %d sprites, %d moves' % (name, len(files), len(mv)))
    return order


# ---------------------------------------------------------------------------------------------------
# stage: a dojo yard at dusk. All layers 512 px periodic.

SW = 512
STAGE_SKY = [0x1c1848ff, 0x4a2a78ff, 0xa84a78ff, 0xf08a58ff, 0xffd890ff]     # top -> horizon


def _down(img, al, h, w, ss):
    rp = (img * al[..., None]).reshape(h, ss, w, ss, 3).sum((1, 3))
    ap = al.reshape(h, ss, w, ss).sum((1, 3))
    out = np.zeros((h, w, 4), np.uint8)
    out[..., :3] = np.clip(rp / np.maximum(ap[..., None], 1e-9), 0, 255).astype(np.uint8)
    out[..., 3] = np.where(ap >= ss * ss / 2, 255, 0)
    return out


def stage_far(h=110, seed=5):
    """sun disc, far peaks in haze, a pagoda silhouette."""
    ss = 2
    n, hh = SW * ss, h * ss
    img = np.zeros((hh, n, 3))
    al = np.zeros((hh, n))
    ys, xs = np.mgrid[0:hh, 0:n]
    # sun
    sx, sy, sr = 150 * ss, 46 * ss, 30 * ss
    dsun = np.hypot(xs - sx, ys - sy)
    sun = dsun < sr
    scol = ramp('#ff7a48', '#ffb060', '#ffe8a0', '#fffbe0')(np.clip(1 - dsun / sr * 0.9 + (sy - ys) / (3.0 * sr), 0, 1))
    stripes = (np.sin(ys / ss * 0.55) > 0.72) & (ys > sy + 4 * ss)
    img[sun] = scol[sun]
    al[sun & ~stripes] = 1.0
    for (base, amp, cells, cols, sd, haze) in ((40, 52, 3, ('#6a3c7c', '#8a5088', '#c07890', '#f0a890'), seed, 0.55),
                                               (62, 44, 5, ('#3c2460', '#5a3474', '#8a4c80', '#c87888'), seed + 9, 0.35)):
        nz = fbm_periodic(n, 1, cells, 1, 5, sd)[0]
        nz = (nz - nz.min()) / (nz.max() - nz.min())
        top = base * ss + (1 - np.abs(2 * nz - 1)) ** 1.2 * amp * ss
        mask = ys >= top[None, :]
        depth = np.clip((ys - top[None, :]) / (hh * 0.6), 0, 1)
        slope = (np.roll(top, 3 * ss) - np.roll(top, -3 * ss)) / (6.0 * ss)
        fac = fbm_periodic(n, hh, 10, 4, 3, sd + 3)
        t = np.clip(0.35 + slope[None, :] * 0.9 - depth * 0.35 + (fac - 0.5) * 0.3, 0, 1)
        col = ramp(*cols)(t)
        col = col + (hexc('#f0a070') - col) * (depth[..., None] ** 1.3 * haze)
        img[mask] = col[mask]
        al[mask] = 1.0
    # pagoda (3 roofs) on the right third
    px, pb = 380 * ss, hh
    body = hexc('#2c1a48')
    lit = hexc('#ffc060')
    for k in range(4):
        w = (30 - k * 6) * ss
        y1 = pb - (k * 20) * ss
        y0 = y1 - 14 * ss
        m = (np.abs(xs - px) < w * 0.62) & (ys >= y0) & (ys < y1)
        img[m] = body
        al[m] = 1.0
        win = (np.abs(xs - px) < w * 0.45) & (ys >= y0 + 5 * ss) & (ys < y0 + 10 * ss) & (((xs - px) // (5 * ss)) % 2 == 0)
        img[win] = lit
        ry = y0 - 6 * ss
        roof = (ys >= ry) & (ys < y0) & (np.abs(xs - px) < w * (0.75 + 0.75 * (ys - ry) / (6.0 * ss)))
        img[roof] = hexc('#1c1030')
        al[roof] = 1.0
        edge = (ys >= y0 - ss) & (ys < y0) & (np.abs(xs - px) < w * 1.5)
        img[edge] = hexc('#c05868')
        al[edge] = 1.0
    sp = (np.abs(xs - px) < 1.5 * ss) & (ys >= pb - 96 * ss) & (ys < pb - 80 * ss)
    img[sp] = body
    al[sp] = 1.0
    return _down(img, al, h, SW, ss)


def stage_mid(h=104, seed=3):
    """yard wall with tiled coping, round gate, banners, paper lanterns."""
    ss = 2
    n, hh = SW * ss, h * ss
    ys, xs = np.mgrid[0:hh, 0:n]
    img = np.zeros((hh, n, 3))
    al = np.zeros((hh, n))
    wall_top = 44 * ss
    nz = fbm_periodic(n, hh, 16, 6, 4, seed)
    plaster = ramp('#4a2a54', '#7c4868', '#b87474', '#eeb088')
    t = np.clip(0.52 - (ys - wall_top) / (hh * 1.5) + (nz - 0.5) * 0.25, 0, 1)
    # light from the sun side (left), darker to the right
    t = np.clip(t + 0.12 * np.cos((xs / n) * 2 * math.pi), 0, 1)
    m = ys >= wall_top
    img[m] = plaster(t)[m]
    al[m] = 1.0
    # stone base band + brick courses
    band = ys >= hh - 26 * ss
    stone = ramp('#241834', '#44305a', '#6e5078', '#a88898')
    course = ((ys // (6 * ss)) % 2) * 12 * ss
    brick = (((xs + course) % (24 * ss)) < 1.5 * ss) | ((ys % (6 * ss)) < 1.2 * ss)
    tb = np.clip(0.5 + (nz - 0.5) * 0.5 - brick * 0.35, 0, 1)
    img[band] = stone(tb)[band]
    # coping: roof tiles
    cop = (ys >= wall_top - 12 * ss) & (ys < wall_top + 3 * ss)
    tile = ramp('#141028', '#2c2450', '#4c4484', '#8884c4')
    tt = np.clip(0.3 + 0.5 * np.abs(np.sin(xs / ss * math.pi / 8)) - (ys - (wall_top - 12 * ss)) / (40.0 * ss), 0, 1)
    img[cop] = tile(tt)[cop]
    al[cop] = 1.0
    rim = (ys >= wall_top + 3 * ss) & (ys < wall_top + 5 * ss)
    img[rim] = hexc('#1a1030')
    # pillars every 128 px with a cap
    for cx in range(64, SW, 128):
        pm = (np.abs(xs - cx * ss) < 9 * ss) & (ys >= wall_top - 18 * ss)
        pt = np.clip(0.75 - np.abs(xs - (cx - 3) * ss) / (14.0 * ss) + (nz - 0.5) * 0.2, 0, 1)
        img[pm] = ramp('#3a0c1c', '#7c1c28', '#c43c30', '#ff9060')(pt)[pm]
        al[pm] = 1.0
        capm = (np.abs(xs - cx * ss) < 12 * ss) & (ys >= wall_top - 22 * ss) & (ys < wall_top - 16 * ss)
        img[capm] = hexc('#f4b828')
        al[capm] = 1.0
        capd = (np.abs(xs - cx * ss) < 12 * ss) & (ys >= wall_top - 17 * ss) & (ys < wall_top - 16 * ss)
        img[capd] = hexc('#8a4a10')
    # moon gate at x = 256
    gx, gy, gr = 256 * ss, hh - 30 * ss, 34 * ss
    dg = np.hypot(xs - gx, (ys - gy) * 1.0)
    gate = (dg < gr) & (ys < hh - 26 * ss)
    al[gate] = 0.0
    ringm = (dg >= gr) & (dg < gr + 5 * ss) & (ys >= wall_top - 2 * ss) & (ys < hh - 26 * ss)
    img[ringm] = ramp('#3a0c1c', '#7c1c28', '#c43c30', '#ff9060')(np.clip(0.8 - (dg - gr) / (6.0 * ss) * 0.5 - (xs - gx) / (gr * 3.0), 0, 1))[ringm]
    al[ringm] = 1.0
    # banners between pillars
    for bx, colr in ((128, ('#0a2a50', '#14589c', '#2c98dc', '#a0e0ff')), (384, ('#4a0c18', '#a81c24', '#e8482c', '#ffb080')),
                     (0, ('#0a2a50', '#14589c', '#2c98dc', '#a0e0ff'))):
        for dx in (0, SW):
            x0 = (bx + dx) * ss
            bm = (np.abs(xs - x0) < 10 * ss) & (ys >= wall_top + 8 * ss) & (ys < wall_top + 46 * ss + 4 * ss * np.cos((xs - x0) / (10.0 * ss) * math.pi))
            fold = 0.55 + 0.25 * np.sin((xs - x0) / ss * 0.9) - (ys - wall_top) / (160.0 * ss)
            img[bm] = ramp(*colr)(np.clip(fold, 0, 1))[bm]
            sym = (np.hypot(xs - x0, ys - (wall_top + 24 * ss)) < 5 * ss) & (np.hypot(xs - x0, ys - (wall_top + 24 * ss)) > 3 * ss)
            img[sym & bm] = hexc('#ffe9a0')
    # lanterns hanging from the coping
    for lx in range(32, SW, 64):
        if abs(lx - 256) < 40:
            continue
        ly = wall_top + 12 * ss
        st = (np.abs(xs - lx * ss) < 0.6 * ss) & (ys >= wall_top) & (ys < ly)
        img[st] = hexc('#1a1030')
        dl = np.hypot((xs - lx * ss) / 1.0, (ys - ly - 5 * ss) / 1.25)
        lm = dl < 5 * ss
        img[lm] = ramp('#c03818', '#ff8a28', '#ffd860', '#fffbd0')(np.clip(1.05 - dl / (5.0 * ss), 0, 1))[lm]
        al[lm] = 1.0
        glow = (dl >= 5 * ss) & (dl < 11 * ss) & (al > 0)
        g = (1 - (dl - 5 * ss) / (6.0 * ss))[..., None] * 0.35
        img[glow] = (img + (hexc('#ffb050') - img) * g)[glow]
    return _down(img, al, h, SW, ss)


def stage_near(h=40, seed=9):
    """low foreground: a rope fence with posts (drawn over the far edge of the floor)."""
    ss = 3
    cv = Canvas(SW, h, ss)
    X, Y = cv.X, cv.Y
    wood = ramp('#1c0c14', '#4a2420', '#8a4a2c', '#d48c50')
    rope = ramp('#5a3a1c', '#a87838', '#e0b868', '#fff0b0')
    for x in range(32, SW + 1, 96):
        for dx in (-SW, 0):
            cv.part(sdf_rbox(X, Y, (x + dx, h - 14), 3.6, 14, 1.6), 3.0, wood, shadow=0.0)
            cv.part(sdf_rbox(X, Y, (x + dx, h - 29), 4.8, 2.2, 1.2), 1.8, rope, shadow=0.0)
    for x in range(32, SW, 96):
        for k in range(12):
            t0, t1 = k / 12, (k + 1) / 12
            y0 = h - 22 + 7 * math.sin(t0 * math.pi)
            y1 = h - 22 + 7 * math.sin(t1 * math.pi)
            cv.part(sdf_capsule(X, Y, (x + t0 * 96, y0), (x + t1 * 96, y1), 1.3), 1.2, rope, shadow=0.0, edge=0.0)
    return cv.finish((24, 10, 18), orad=0.6)


def stage_floor(h=72, seed=7):
    """flagstones in rows that grow towards the viewer; every row is periodic at 512."""
    ss = 2
    n, hh = SW * ss, h * ss
    ys, xs = np.mgrid[0:hh, 0:n]
    nz = fbm_periodic(n, hh, 24, 8, 4, seed)
    nz2 = fbm_periodic(n, hh, 6, 3, 3, seed + 4)
    stone = ramp('#2a1a3a', '#5a3c58', '#9a6c70', '#e0a884')
    img = np.zeros((hh, n, 3))
    rows = [(0, 5, 32), (5, 7, 16), (12, 10, 16), (22, 13, 8), (35, 17, 8), (52, 20, 4)]
    t = np.zeros((hh, n))
    for ri, (y0, rh, cnt) in enumerate(rows):
        m = (ys >= y0 * ss) & (ys < (y0 + rh) * ss)
        wd = n / cnt
        off = (ri % 2) * wd / 2
        u = ((xs + off) % wd) / wd
        v = (ys - y0 * ss) / (rh * ss)
        cell = ((xs + off) // wd).astype(int)
        tone = ((cell * 37 + ri * 11) % 7) / 7.0 * 0.16
        gap = (u < 1.6 * ss / wd) | (v < 1.4 / rh)
        hl = (v < 3.0 / rh) & ~gap
        tt = 0.42 + tone + (nz - 0.5) * 0.30 + (nz2 - 0.5) * 0.16 + 0.10 * (y0 + rh * v) / h
        tt = np.where(gap, 0.08, np.where(hl, tt + 0.16, tt))
        t[m] = tt[m]
    # sun glare coming from the far left
    t = t + 0.14 * np.exp(-((xs / n - 0.3) ** 2) / 0.05) * (1 - ys / hh)
    img = stone(np.clip(t, 0, 1))
    al = np.ones((hh, n))
    return _down(img, al, h, SW, ss)


def stage_layers():
    return {'far': stage_far(), 'mid': stage_mid(), 'near': stage_near(), 'floor': stage_floor()}


if __name__ == '__main__':
    import sys
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    for nm in ('kiro', 'bront'):
        build_fighter(nm, out)
    build_fx(out)
    for k, v in stage_layers().items():
        save_png(os.path.join(out, k + '.png'), v)
