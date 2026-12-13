# Generates the demo 102 enemy (deterministic, committed): soldier.glb, a skinned glTF soldier
# modelled with demos/common/meshkit.py (own procedural model): lofted body with two-joint
# weights at the waist, neck, shoulders, elbows and knees, head under a helmet with goggles,
# plate carrier with pouches and a hydration pack, gloves, knee pads, cargo pockets, boots, and a
# rifle (receiver, handguard, barrel, muzzle device, curved magazine, optic, stock) in the right
# hand. Painted per vertex (woodland camouflage, soft sky occlusion), one flat material: baked
# with `k64bake.py model --materials` into one flat batch with vertex colours.
# The model faces +z, feet at y = 0, about 1.8 m tall. 11 joints (hips, spine, head, upper /
# lower arms, thighs, shins). Clips (rotations; the root also moves):
#   idle     2.0 s  low ready, breathing, head looks around
#   walk     1.0 s  walking with the rifle low
#   run      0.6 s  running, leaning forward
#   aim      1.0 s  standing, rifle up
#   aimwalk  1.0 s  walking with the rifle up (strafing / advancing)
#   hit      0.4 s  flinch backwards
#   die      1.2 s  falls on his back (not looped by the demo: it holds the last frame)
# Regenerate with `python make_soldier.py` (numpy only). `python make_soldier.py --hero OUT` writes
# the same model as the demo 103 player (navy jacket, grey trousers, red pack, no camouflage).
import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'common'))
from meshkit import Kit, camo, shade  # noqa: E402

# joints: name, parent, world position of the pivot (bind pose). Demo 102/103/104 rely on these
# indices and on the head at y 1.50 and the right forearm pivot at y 1.16 (muzzle at y 0.28).
JOINTS = [
    ('hips', -1, (0.0, 0.95, 0.0)),
    ('spine', 0, (0.0, 1.06, 0.0)),
    ('head', 1, (0.0, 1.50, 0.0)),
    ('arm_l', 1, (0.25, 1.44, 0.0)),
    ('fore_l', 3, (0.25, 1.16, 0.0)),
    ('arm_r', 1, (-0.25, 1.44, 0.0)),
    ('fore_r', 5, (-0.25, 1.16, 0.0)),
    ('thigh_l', 0, (0.11, 0.92, 0.0)),
    ('shin_l', 7, (0.11, 0.50, 0.0)),
    ('thigh_r', 0, (-0.11, 0.92, 0.0)),
    ('shin_r', 9, (-0.11, 0.50, 0.0)),
]

HERO = len(sys.argv) > 2 and sys.argv[1] == '--hero'
OUT = sys.argv[2] if HERO else os.path.join(HERE, 'soldier.glb')

if HERO:
    COL = dict(top=[(40, 62, 120)], legs=[(72, 72, 80)], vest=(30, 40, 70), pouch=(26, 32, 52),
               skin=(196, 150, 112), glove=(40, 34, 30), boot=(54, 36, 24), sole=(28, 22, 18),
               helmet=(32, 40, 64), goggle=(230, 170, 40), pack=(150, 46, 38), pad=(36, 38, 48),
               gun=(36, 38, 42), metal=(58, 60, 66))
else:
    COL = dict(top=[(86, 104, 62), (56, 68, 40), (110, 96, 66), (38, 40, 30)],
               legs=[(78, 92, 58), (54, 64, 40), (100, 88, 62), (36, 38, 30)],
               vest=(92, 96, 64), pouch=(74, 80, 52), skin=(196, 150, 112), glove=(42, 42, 36),
               boot=(36, 32, 28), sole=(20, 18, 16), helmet=(80, 92, 58), goggle=(20, 24, 30),
               pack=(96, 80, 54), pad=(46, 50, 40), gun=(36, 38, 42), metal=(58, 60, 66))


def fabric(cols, scale, seed):
    return shade(camo(cols, scale, seed) if len(cols) > 1 else cols[0], 0.3)


TOP = fabric(COL['top'], 7.0, 1)
LEGS = fabric(COL['legs'], 6.0, 5)


def flat(c, ao=0.25):
    return shade(c, ao)


k = Kit(JOINTS)

# ---- torso (hips + spine), waist blended
k.loft([(0.84, 0, 0.0, 0.165, 0.105, 'hips'), (0.92, 0, 0.0, 0.178, 0.112, 'hips'),
        (1.00, 0, 0.0, 0.172, 0.106, ('hips', 'spine', 0.6)), (1.08, 0, 0.0, 0.160, 0.100, ('spine', 'hips', 0.6)),
        (1.18, 0, 0.004, 0.176, 0.110, 'spine'), (1.30, 0, 0.008, 0.196, 0.116, 'spine'),
        (1.40, 0, 0.004, 0.206, 0.110, 'spine'), (1.46, 0, 0.0, 0.186, 0.094, 'spine'),
        (1.50, 0, 0.0, 0.090, 0.074, 'spine')],
       lambda p, n: (LEGS if p[1] < 0.99 else TOP)(p, n), cap0=True, cap1=False, seg=10)
# belt
k.loft([(0.965, 0, 0.0, 0.182, 0.116, 'hips'), (1.025, 0, 0.0, 0.178, 0.112, 'hips')],
       flat(COL['pad']), cap0=False, cap1=False, seg=10)
# neck
k.loft([(1.46, 0, 0.0, 0.066, 0.060, 'spine'), (1.52, 0, 0.004, 0.060, 0.056, ('head', 'spine', 0.5)),
        (1.58, 0, 0.008, 0.058, 0.055, 'head')], flat(COL['skin'], 0.4), cap0=False, cap1=False, seg=8)
# head (the top is under the helmet), nose, eyes
k.ellipsoid((0, 1.635, 0.012), (0.084, 0.104, 0.097), 'head', flat(COL['skin'], 0.35), seg=10, rings=5, v0=-0.92, v1=0.62)
k.box((-0.012, 1.598, 0.094), (0.012, 1.640, 0.120), 'head', flat(COL['skin']))
for x in (-0.034, 0.034):
    k.box((x - 0.016, 1.640, 0.090), (x + 0.016, 1.656, 0.106), 'head', flat((30, 26, 24), 0))
# helmet: dome, rim, goggles on the front
k.ellipsoid((0, 1.685, 0.0), (0.126, 0.112, 0.138), 'head', flat(COL['helmet'], 0.1), seg=10, rings=3, v0=0.0, v1=1.0)
k.loft([(1.672, 0, 0.004, 0.132, 0.144, 'head'), (1.690, 0, 0.004, 0.130, 0.142, 'head')],
       flat(COL['helmet'], 0.3), cap0=True, cap1=False, seg=10)
k.box((-0.075, 1.705, 0.112), (0.075, 1.738, 0.140), 'head', flat(COL['goggle'], 0.1), bevel=0.012)

# ---- plate carrier, pouches, hydration pack
k.loft([(1.12, 0, 0.004, 0.192, 0.126, 'spine'), (1.30, 0, 0.010, 0.212, 0.134, 'spine'),
        (1.42, 0, 0.006, 0.214, 0.126, 'spine')], flat(COL['vest'], 0.3), cap0=True, cap1=True, seg=10)
for x in (-0.11, 0.0, 0.11):
    k.box((x - 0.045, 1.15, 0.12), (x + 0.045, 1.26, 0.172), 'spine', flat(COL['pouch'], 0.3))
k.box((0.10, 1.30, 0.12), (0.17, 1.40, 0.16), 'spine', flat(COL['pouch'], 0.3))          # radio pouch
k.box((-0.13, 1.14, -0.215), (0.13, 1.40, -0.115), 'spine', flat(COL['pack'], 0.3), bevel=0.03)

# ---- arms: shoulder, upper arm into forearm (elbow blended), cuff, glove
for s in ('l', 'r'):
    x = 0.25 if s == 'l' else -0.25
    arm, fore = 'arm_' + s, 'fore_' + s
    k.ellipsoid((x * 0.96, 1.442, 0.0), (0.082, 0.066, 0.080), arm, TOP,
                seg=8, rings=3, v0=0.0, v1=1.0)
    k.loft([(1.45, x, 0, 0.072, 0.070, arm), (1.36, x, 0, 0.068, 0.066, arm), (1.25, x, 0, 0.061, 0.060, arm),
            (1.19, x, 0, 0.056, 0.057, (arm, fore, 0.7)), (1.15, x, 0, 0.054, 0.055, (fore, arm, 0.65)),
            (1.08, x, 0.004, 0.054, 0.054, fore), (0.98, x, 0.004, 0.046, 0.045, fore),
            (0.935, x, 0.004, 0.042, 0.041, fore)], TOP, cap0=True, cap1=False, seg=8)
    k.loft([(0.94, x, 0.004, 0.047, 0.046, fore), (0.965, x, 0.004, 0.047, 0.046, fore)],
           flat(COL['pad']), cap0=False, cap1=False, seg=8)                               # cuff
    k.box((x - 0.034, 0.812, -0.026), (x + 0.034, 0.935, 0.046), fore, flat(COL['glove'], 0.3), bevel=0.012)
    t = -0.04 if s == 'l' else 0.04
    k.box((x + t - 0.012, 0.86, 0.02), (x + t + 0.012, 0.91, 0.058), fore, flat(COL['glove'], 0.3))  # thumb

# ---- legs: thigh into shin (knee blended), pockets, knee pads, boots
for s in ('l', 'r'):
    x = 0.11 if s == 'l' else -0.11
    sg = 1 if s == 'l' else -1
    th, sh = 'thigh_' + s, 'shin_' + s
    k.loft([(0.98, x, 0, 0.094, 0.094, th), (0.88, x, 0.004, 0.093, 0.095, th), (0.72, x, 0.006, 0.083, 0.085, th),
            (0.58, x, 0.006, 0.072, 0.075, th), (0.53, x, 0.006, 0.068, 0.072, (th, sh, 0.6)),
            (0.48, x, 0.004, 0.066, 0.070, (sh, th, 0.7)), (0.38, x, -0.006, 0.068, 0.076, sh),
            (0.25, x, -0.002, 0.058, 0.062, sh), (0.15, x, 0.0, 0.056, 0.058, sh)],
           LEGS, cap0=False, cap1=False, seg=8)
    k.box((x + sg * 0.072 - 0.022, 0.62, -0.045), (x + sg * 0.072 + 0.022, 0.76, 0.045), th, flat(COL['pouch'], 0.3))  # cargo pocket
    k.box((x - 0.052, 0.455, 0.045), (x + 0.052, 0.565, 0.098), sh, flat(COL['pad'], 0.2), bevel=0.018)
    k.loft([(0.0, x, 0.03, 0.062, 0.112, sh), (0.035, x, 0.03, 0.064, 0.114, sh), (0.10, x, 0.016, 0.062, 0.086, sh),
            (0.185, x, 0.0, 0.061, 0.066, sh)],
           lambda p, n: flat(COL['sole'] if p[1] < 0.03 else COL['boot'], 0.2)(p, n), cap0=True, cap1=False, seg=10)

# ---- rifle in the right hand: along -y in the bind pose (forward once the arm is raised), the
# magazine along -z (down once raised); the muzzle is at y = 0.28 (demo: MUZZLE)
gx, G, M = -0.25, flat(COL['gun'], 0.2), flat(COL['metal'], 0.2)
k.box((gx - 0.024, 0.66, -0.045), (gx + 0.024, 0.86, 0.034), 'fore_r', G, bevel=0.008)        # receiver
k.box((gx - 0.019, 0.86, -0.060), (gx + 0.019, 1.035, 0.022), 'fore_r', G, bevel=0.006)       # stock
k.box((gx - 0.027, 0.48, -0.034), (gx + 0.027, 0.66, 0.030), 'fore_r', G, bevel=0.010)        # handguard
k.cyl((gx, 0.39, 0.0), 'y', 0.011, 0.18, 'fore_r', M, seg=6, caps=False)                       # barrel
k.cyl((gx, 0.30, 0.0), 'y', 0.016, 0.045, 'fore_r', M, seg=6)                                   # muzzle device
k.box((gx - 0.017, 0.725, -0.150), (gx + 0.017, 0.800, -0.045), 'fore_r', G)                  # magazine
k.box((gx - 0.017, 0.705, -0.195), (gx + 0.017, 0.778, -0.148), 'fore_r', G)                  # magazine curve
k.box((gx - 0.014, 0.840, -0.105), (gx + 0.014, 0.880, -0.045), 'fore_r', G)                  # grip
k.box((gx - 0.010, 0.735, 0.034), (gx + 0.010, 0.790, 0.050), 'fore_r', M)                    # optic mount
k.cyl((gx, 0.762, 0.068), 'y', 0.021, 0.11, 'fore_r', M, seg=8)                                # optic

# ---- clips (unchanged rig and motion)
S = lambda t: math.sin(2 * math.pi * t)
C = lambda t: math.cos(2 * math.pi * t)
LOW = {'arm_l': (-35, -20, 0), 'fore_l': (-55, 0, 0), 'arm_r': (-25, 10, 0), 'fore_r': (-60, 0, 0)}
AIM = {'arm_l': (-80, -32, 0), 'fore_l': (-25, 0, 0), 'arm_r': (-88, 6, 0), 'fore_r': (-6, 0, 0),
       'head': (8, 0, 0)}


def legs(t, swing, knee, bounce):
    """Walk / run cycle: thighs swing in opposition, the knee bends while the leg swings forward."""
    a = S(t)
    kl = knee * max(0.0, math.sin(2 * math.pi * t + 0.9))
    kr = knee * max(0.0, -math.sin(2 * math.pi * t + 0.9))
    return {'thigh_l': (-swing * a, 0, 0), 'thigh_r': (swing * a, 0, 0), 'shin_l': (kl, 0, 0), 'shin_r': (kr, 0, 0),
            'hips_t': (0, -bounce * abs(C(t)), 0)}


def idle(t):
    p = dict(LOW)
    p['spine'] = (1.5 * S(t * 2), 0, 0)
    p['head'] = (0, 25 * S(t), 0)
    return p


def walk(t):
    p = dict(LOW)
    p.update(legs(t, 24, 35, 0.03))
    p['spine'] = (3, 4 * S(t), 0)
    p['arm_l'] = (-35 + 6 * S(t), -20, 0)
    return p


def run(t):
    p = {'arm_l': (-50, -25, 0), 'fore_l': (-80, 0, 0), 'arm_r': (-35, 15, 0), 'fore_r': (-75, 0, 0)}
    p.update(legs(t, 42, 75, 0.06))
    p['spine'] = (14, 6 * S(t), 0)
    p['head'] = (-10, 0, 0)
    return p


def aim(t):
    p = dict(AIM)
    p['spine'] = (1 * S(t), 0, 0)
    p['thigh_l'] = (-8, 0, 0); p['shin_l'] = (12, 0, 0)
    p['thigh_r'] = (10, 0, 0); p['shin_r'] = (6, 0, 0)
    return p


def aimwalk(t):
    p = dict(AIM)
    p.update(legs(t, 20, 30, 0.025))
    return p


def hit(t):
    kk = math.sin(math.pi * t)
    p = dict(AIM)
    p['spine'] = (-18 * kk, 8 * kk, 0)
    p['head'] = (-20 * kk, 0, 0)
    p['arm_r'] = (-88 + 40 * kk, 6, 0)
    return p


def die(t):
    kk = min(1.0, t * 1.4)
    e = kk * kk * (3 - 2 * kk)
    return {'hips': (-88 * e, 0, 0), 'hips_t': (0, -0.82 * e, -0.35 * e), 'spine': (-10 * e, 0, 0), 'head': (-25 * e, 30 * e, 0),
            'arm_l': (-80 * (1 - e) - 150 * e, -30, 0), 'fore_l': (-25 * (1 - e), 0, 0),
            'arm_r': (-88 * (1 - e) - 140 * e, 6, 0), 'fore_r': (-6 - 30 * e, 0, 0),
            'thigh_l': (-30 * math.sin(math.pi * kk), 0, 0), 'shin_l': (50 * math.sin(math.pi * kk), 0, 0),
            'thigh_r': (-10 * e, 0, 0), 'shin_r': (20 * e, 0, 0)}


anims = [k.clip('idle', 2.0, idle), k.clip('walk', 1.0, walk), k.clip('run', 0.6, run), k.clip('aim', 1.0, aim),
         k.clip('aimwalk', 1.0, aimwalk), k.clip('hit', 0.4, hit), k.clip('die', 1.2, die)]
k.write(OUT, anims, generator='kestrel64-sdk make_soldier.py')
print('%s: %d triangles, %d vertices, %d joints, %d clips' % (os.path.basename(OUT), k.ntris, len(k.P), len(JOINTS), len(anims)))
