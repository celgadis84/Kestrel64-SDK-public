# lowpoly_car.py: own low-poly cars in the late-90s console style (hard facets, solid colours per
# zone, ~600 triangles; demo 101 paints their livery into texture pages, hero_tex.py).
# Runs in Blender 3.x / 4.x / 5.x:
#   - Scripting tab: open and Run Script (builds STYLE in the scene)
#   - headless:  blender -b -P lowpoly_car.py -- <out.glb | out.json> [preview_prefix] [style]
#     .glb: the glTF (vertex colours + materials); .json: the body for demo 101
#     (cars/<style>/lowpoly.json, read by make_cars.py; the style defaults to the folder name).
#     Optional review images <prefix>_front.png, <prefix>_rear.png, <prefix>_back.png (Workbench).
#
# Axes: Blender X forward (nose +X), Y left, Z up; metres; wheels on the ground (z = 0).
# Body = one closed loft of 11-vertex cross sections (STYLES[...]['st']). The wheel arches are cut
# by raising the lower section points over each axle (the well is the bottom surface pushed up),
# so the silhouette shows real openings with depth from any side. Lamps, grille, intakes and the
# tail panel are insets pushed into the volume, not decals.
import math
import os
import sys

import bpy
import bmesh
from mathutils import Vector

STYLE = 'super'

# ---- zones (material slot, colour) ---------------------------------------------------------
ZONES = [
    ('Body',  (0.84, 0.10, 0.09)),   # paint
    ('Glass', (0.07, 0.10, 0.17)),
    ('Trim',  (0.08, 0.08, 0.09)),   # wells, intakes, grille, diffuser, sills
    ('Tyre',  (0.11, 0.11, 0.11)),
    ('Rim',   (0.74, 0.75, 0.78)),   # wheels, exhaust tips
    ('LightF', (0.98, 0.95, 0.80)),
    ('LightR', (1.00, 0.14, 0.06)),
]
BODY, GLASS, TRIM, TYRE, RIM, LIGHTF, LIGHTR = range(len(ZONES))

# ---- styles ----------------------------------------------------------------------------------
# st: body stations. x, zb (bottom), y1 / zs (lower side: sill corner; zs None = inside a wheel
# arch, raised to the arch line), w (half width at the side), zsh (shoulder), yg / zg (greenhouse
# base), yr / zr (roof edge or deck crown edge), zc (centre line top). Per section, left half:
#   p0 (0, zb)  p1 (y1, zb|zs)  p2 (w, zs)  p3 (w, zsh)  p4 (yg, zg)  p5 (yr, zr)  p6 (0, zc)
# glass_side: x ranges of side windows (greenhouse side faces), glass_top: windscreen / rear
# screens (top faces). front: 'wing' = lamp lenses on the front wing tops over lamp_f, 'face' =
# nose panel cut into lamps (|y| > face_y), grille and a lower intake (below face_z).
# tail: panel cut at tail_z, lamp clusters at |y| > tail_y; tail_low 'diffuser' (recessed trim)
# or 'bumper' (body colour). wing: 'gt' (blade, end plates, struts), 'roof' (spoiler over the
# tailgate), 'lip' (deck lip) or None. mirror: x0, x1, y, z0, z1. exhaust: y, z of the twin tips.
STYLES = {
    'super': dict(
        axles=(-1.25, 1.30), wheel_r=0.32, arch_r=0.40, hwt=0.79,
        st=[
            # x      zb    y1    zs    w     zsh   yg    zg    yr    zr    zc
            (-2.15, 0.30, 0.70, 0.38, 0.84, 0.80, 0.80, 0.84, 0.40, 0.86, 0.86),   # tail panel
            (-2.02, 0.22, 0.78, 0.34, 0.90, 0.84, 0.84, 0.90, 0.42, 0.92, 0.93),   # ducktail deck
            (-1.67, 0.20, 0.80, 0.34, 0.92, 0.84, 0.84, 0.90, 0.42, 0.92, 0.93),   # rear arch edge
            (-1.51, 0.20, 0.64, None, 0.93, 0.85, 0.84, 0.90, 0.42, 0.92, 0.93),
            (-1.25, 0.20, 0.64, None, 0.94, 0.86, 0.82, 0.90, 0.60, 0.92, 0.93),   # rear screen base
            (-0.99, 0.20, 0.64, None, 0.93, 0.86, 0.80, 0.90, 0.60, 1.03, 1.05),
            (-0.83, 0.20, 0.80, 0.34, 0.91, 0.86, 0.80, 0.90, 0.60, 1.09, 1.11),   # rear arch edge
            (-0.40, 0.19, 0.80, 0.34, 0.90, 0.86, 0.79, 0.90, 0.60, 1.22, 1.24),   # roof rear
            (0.15,  0.19, 0.80, 0.34, 0.90, 0.85, 0.79, 0.89, 0.60, 1.22, 1.24),   # roof front
            (0.80,  0.19, 0.80, 0.33, 0.90, 0.82, 0.80, 0.87, 0.46, 0.89, 0.90),   # windscreen base
            (0.88,  0.19, 0.80, 0.32, 0.91, 0.81, 0.80, 0.85, 0.46, 0.87, 0.88),   # front arch edge
            (1.04,  0.20, 0.64, None, 0.93, 0.80, 0.82, 0.84, 0.45, 0.84, 0.84),
            (1.30,  0.20, 0.64, None, 0.93, 0.78, 0.82, 0.81, 0.45, 0.80, 0.80),
            (1.56,  0.20, 0.64, None, 0.92, 0.74, 0.80, 0.76, 0.45, 0.74, 0.75),
            (1.72,  0.20, 0.76, 0.32, 0.89, 0.70, 0.77, 0.72, 0.44, 0.70, 0.71),   # front arch edge
            (2.02,  0.20, 0.70, 0.28, 0.82, 0.58, 0.70, 0.60, 0.40, 0.60, 0.61),   # lamp line
            (2.18,  0.24, 0.60, 0.28, 0.70, 0.48, 0.62, 0.50, 0.36, 0.51, 0.52),   # nose
        ],
        glass_side=[(-0.83, 0.80)], glass_top=[(-1.25, -0.40), (0.15, 0.80)],
        front='wing', lamp_f=(1.72, 2.02),
        tail_z=0.60, tail_y=0.34, tail_low='diffuser',
        intakes=True, wing='gt', mirror=(0.58, 0.70, 0.92, 0.83, 0.92), exhaust=(0.50, 0.30)),

    # four-door touring saloon: three boxes, upright glass, B pillar
    'saloon': dict(
        axles=(-1.35, 1.35), wheel_r=0.31, arch_r=0.39, hwt=0.79,
        st=[
            (-2.28, 0.32, 0.70, 0.40, 0.82, 0.84, 0.78, 0.88, 0.56, 0.92, 0.93),   # tail panel
            (-2.16, 0.24, 0.78, 0.36, 0.87, 0.87, 0.83, 0.93, 0.58, 0.98, 0.99),   # boot lid end
            (-1.76, 0.22, 0.80, 0.36, 0.89, 0.88, 0.84, 0.94, 0.58, 1.00, 1.01),   # rear arch edge
            (-1.55, 0.22, 0.66, None, 0.90, 0.88, 0.84, 0.94, 0.58, 1.00, 1.01),   # rear screen base
            (-1.20, 0.22, 0.66, None, 0.90, 0.88, 0.82, 0.94, 0.62, 1.18, 1.20),
            (-0.94, 0.22, 0.80, 0.36, 0.90, 0.88, 0.80, 0.94, 0.64, 1.30, 1.32),   # rear arch edge
            (-0.78, 0.21, 0.80, 0.36, 0.90, 0.88, 0.79, 0.94, 0.65, 1.38, 1.40),   # roof rear
            (-0.22, 0.21, 0.80, 0.36, 0.90, 0.88, 0.79, 0.94, 0.65, 1.39, 1.41),   # B pillar
            (-0.08, 0.21, 0.80, 0.36, 0.90, 0.88, 0.79, 0.94, 0.65, 1.39, 1.41),
            (0.38,  0.21, 0.80, 0.36, 0.90, 0.88, 0.79, 0.94, 0.65, 1.38, 1.40),   # roof front
            (0.94,  0.21, 0.80, 0.35, 0.90, 0.86, 0.81, 0.91, 0.52, 0.95, 0.96),   # windscreen base
            (1.18,  0.22, 0.66, None, 0.90, 0.85, 0.82, 0.90, 0.50, 0.92, 0.93),
            (1.52,  0.22, 0.66, None, 0.90, 0.83, 0.82, 0.88, 0.50, 0.88, 0.89),
            (1.76,  0.22, 0.78, 0.34, 0.89, 0.81, 0.81, 0.86, 0.50, 0.85, 0.86),   # front arch edge
            (2.12,  0.22, 0.75, 0.32, 0.86, 0.76, 0.79, 0.80, 0.50, 0.80, 0.81),
            (2.30,  0.26, 0.70, 0.30, 0.80, 0.70, 0.74, 0.74, 0.48, 0.75, 0.76),   # nose
        ],
        glass_side=[(-0.94, -0.22), (-0.08, 0.94)], glass_top=[(-1.55, -0.78), (0.38, 0.94)],
        front='face', face_z=0.53, face_y=0.30,
        tail_z=0.62, tail_y=0.36, tail_low='bumper',
        intakes=False, wing='lip', lip=(-1.98, -2.28, 0.99, 0.68),
        mirror=(0.70, 0.82, 0.92, 0.86, 0.95), exhaust=(0.50, 0.32)),

    # three-door hot hatch: short tail, steep tailgate, roof spoiler
    'hatch': dict(
        axles=(-1.20, 1.25), wheel_r=0.30, arch_r=0.37, hwt=0.77,
        st=[
            (-1.95, 0.30, 0.68, 0.40, 0.80, 0.84, 0.76, 0.92, 0.52, 0.98, 0.99),   # tail panel
            (-1.82, 0.24, 0.76, 0.36, 0.85, 0.86, 0.80, 0.94, 0.56, 1.08, 1.09),   # tailgate glass base
            (-1.60, 0.22, 0.78, 0.36, 0.86, 0.87, 0.80, 0.95, 0.58, 1.34, 1.36),   # roof end, arch edge
            (-1.40, 0.22, 0.64, None, 0.87, 0.87, 0.80, 0.95, 0.58, 1.36, 1.38),
            (-1.10, 0.22, 0.64, None, 0.87, 0.87, 0.80, 0.95, 0.58, 1.37, 1.39),
            (-0.82, 0.21, 0.78, 0.36, 0.87, 0.87, 0.79, 0.95, 0.60, 1.38, 1.40),   # rear arch edge
            (0.05,  0.21, 0.78, 0.36, 0.87, 0.87, 0.79, 0.95, 0.60, 1.37, 1.39),   # roof front
            (0.75,  0.21, 0.78, 0.35, 0.87, 0.85, 0.80, 0.92, 0.50, 0.97, 0.98),   # windscreen base
            (0.90,  0.21, 0.78, 0.35, 0.87, 0.85, 0.81, 0.91, 0.50, 0.95, 0.96),   # front arch edge
            (1.10,  0.22, 0.64, None, 0.88, 0.84, 0.82, 0.90, 0.48, 0.92, 0.93),
            (1.42,  0.22, 0.64, None, 0.88, 0.82, 0.82, 0.88, 0.48, 0.88, 0.89),
            (1.64,  0.22, 0.76, 0.34, 0.87, 0.80, 0.80, 0.85, 0.48, 0.85, 0.86),   # front arch edge
            (1.86,  0.24, 0.72, 0.32, 0.84, 0.76, 0.77, 0.80, 0.46, 0.80, 0.81),
            (2.00,  0.28, 0.66, 0.30, 0.78, 0.70, 0.72, 0.74, 0.44, 0.75, 0.76),   # nose
        ],
        glass_side=[(-1.40, -1.10), (-0.82, 0.75)], glass_top=[(-1.82, -1.60), (0.05, 0.75)],
        front='face', face_z=0.52, face_y=0.30,
        tail_z=0.58, tail_y=0.42, tail_low='bumper',
        intakes=False, wing='roof', mirror=(0.55, 0.67, 0.89, 0.85, 0.94), exhaust=(0.45, 0.30)),

    # estate: the saloon's nose, a long roof, an upright tailgate, roof rails
    'estate': dict(
        axles=(-1.38, 1.36), wheel_r=0.31, arch_r=0.39, hwt=0.79,
        st=[
            (-2.36, 0.32, 0.70, 0.40, 0.82, 0.84, 0.78, 0.90, 0.56, 0.94, 0.95),   # tail panel
            (-2.30, 0.24, 0.78, 0.36, 0.87, 0.87, 0.82, 0.94, 0.62, 1.34, 1.36),   # tailgate top
            (-2.04, 0.22, 0.80, 0.36, 0.89, 0.88, 0.82, 0.94, 0.64, 1.39, 1.41),
            (-1.79, 0.22, 0.80, 0.36, 0.89, 0.88, 0.82, 0.94, 0.65, 1.40, 1.42),   # rear arch edge
            (-1.55, 0.22, 0.66, None, 0.90, 0.88, 0.80, 0.94, 0.65, 1.40, 1.42),
            (-1.20, 0.22, 0.66, None, 0.90, 0.88, 0.79, 0.94, 0.65, 1.40, 1.42),   # C pillar
            (-0.97, 0.22, 0.80, 0.36, 0.90, 0.88, 0.79, 0.94, 0.65, 1.40, 1.42),   # rear arch edge
            (-0.22, 0.21, 0.80, 0.36, 0.90, 0.88, 0.79, 0.94, 0.65, 1.40, 1.42),   # B pillar
            (-0.08, 0.21, 0.80, 0.36, 0.90, 0.88, 0.79, 0.94, 0.65, 1.40, 1.42),
            (0.38,  0.21, 0.80, 0.36, 0.90, 0.88, 0.79, 0.94, 0.65, 1.38, 1.40),   # roof front
            (0.94,  0.21, 0.80, 0.35, 0.90, 0.86, 0.81, 0.91, 0.52, 0.95, 0.96),   # windscreen base
            (1.18,  0.22, 0.66, None, 0.90, 0.85, 0.82, 0.90, 0.50, 0.92, 0.93),
            (1.52,  0.22, 0.66, None, 0.90, 0.83, 0.82, 0.88, 0.50, 0.88, 0.89),
            (1.77,  0.22, 0.78, 0.34, 0.89, 0.81, 0.81, 0.86, 0.50, 0.85, 0.86),   # front arch edge
            (2.12,  0.22, 0.75, 0.32, 0.86, 0.76, 0.79, 0.80, 0.50, 0.80, 0.81),
            (2.30,  0.26, 0.70, 0.30, 0.80, 0.70, 0.74, 0.74, 0.48, 0.75, 0.76),   # nose
        ],
        glass_side=[(-2.04, -1.20), (-0.97, -0.22), (-0.08, 0.94)], glass_top=[(-2.36, -2.30), (0.38, 0.94)],
        front='face', face_z=0.53, face_y=0.30,
        tail_z=0.62, tail_y=0.40, tail_low='bumper',
        intakes=False, wing=None, rails=True, mirror=(0.70, 0.82, 0.92, 0.86, 0.95), exhaust=(0.50, 0.32)),

    # front-engined GT coupe: long bonnet, fastback, deck lip
    'coupe': dict(
        axles=(-1.30, 1.30), wheel_r=0.31, arch_r=0.39, hwt=0.80,
        st=[
            (-2.22, 0.30, 0.70, 0.38, 0.82, 0.82, 0.78, 0.86, 0.50, 0.90, 0.91),   # tail panel
            (-2.10, 0.23, 0.78, 0.35, 0.87, 0.85, 0.82, 0.91, 0.54, 0.95, 0.96),   # deck end
            (-1.71, 0.21, 0.80, 0.35, 0.90, 0.86, 0.83, 0.92, 0.55, 0.97, 0.98),   # rear arch edge
            (-1.45, 0.21, 0.66, None, 0.91, 0.87, 0.83, 0.92, 0.56, 1.01, 1.02),   # rear screen base
            (-1.15, 0.21, 0.66, None, 0.91, 0.87, 0.81, 0.92, 0.58, 1.12, 1.14),
            (-0.89, 0.21, 0.80, 0.35, 0.90, 0.87, 0.79, 0.92, 0.60, 1.22, 1.24),   # rear arch edge
            (-0.45, 0.20, 0.80, 0.35, 0.90, 0.87, 0.78, 0.92, 0.62, 1.31, 1.33),   # roof rear
            (0.20,  0.20, 0.80, 0.35, 0.90, 0.86, 0.78, 0.91, 0.62, 1.31, 1.33),   # roof front
            (0.80,  0.20, 0.80, 0.34, 0.90, 0.84, 0.80, 0.88, 0.48, 0.90, 0.91),   # windscreen base
            (0.89,  0.20, 0.80, 0.34, 0.90, 0.83, 0.80, 0.87, 0.48, 0.88, 0.89),   # front arch edge
            (1.10,  0.21, 0.66, None, 0.91, 0.81, 0.81, 0.85, 0.47, 0.85, 0.86),
            (1.48,  0.21, 0.66, None, 0.91, 0.78, 0.80, 0.81, 0.47, 0.80, 0.81),
            (1.71,  0.21, 0.78, 0.33, 0.89, 0.74, 0.78, 0.76, 0.46, 0.75, 0.76),   # front arch edge
            (2.05,  0.21, 0.74, 0.30, 0.85, 0.66, 0.74, 0.68, 0.44, 0.66, 0.67),
            (2.24,  0.25, 0.66, 0.29, 0.76, 0.58, 0.68, 0.60, 0.40, 0.59, 0.60),   # nose
        ],
        glass_side=[(-1.15, -0.89), (-0.89, 0.80)], glass_top=[(-1.45, -0.45), (0.20, 0.80)],
        front='face', face_z=0.45, face_y=0.27,
        tail_z=0.60, tail_y=0.30, tail_low='bumper',
        intakes=False, wing='lip', lip=(-1.96, -2.22, 0.96, 0.70),
        mirror=(0.58, 0.70, 0.92, 0.84, 0.93), exhaust=(0.48, 0.30)),
}


STYLES['formula'] = dict(
    # open-wheel single seater: tub + sidepods + airbox as one loft of 9-vertex sections (st:
    # x, wb, zb (floor edge), w, zm (side), wt, zt (sidepod top), wc, zcov (engine cover
    # shoulder), zc (centre top)), wings, floor, suspension arms; no arches
    open_wheel=True, axles=(-1.60, 1.60), wheel_r=0.34, arch_r=0.0, hwt=0.86,
    st=[
        # x     wb    zb    w     zm    wt    zt    wc    zcov  zc
        (-2.15, 0.14, 0.14, 0.18, 0.30, 0.16, 0.40, 0.10, 0.45, 0.46),   # gearbox
        (-1.70, 0.20, 0.12, 0.26, 0.32, 0.22, 0.44, 0.14, 0.55, 0.58),
        (-1.20, 0.40, 0.10, 0.52, 0.30, 0.48, 0.48, 0.16, 0.78, 0.82),   # sidepod tail
        (-0.60, 0.50, 0.10, 0.64, 0.32, 0.60, 0.56, 0.18, 0.98, 1.02),   # airbox
        (-0.25, 0.50, 0.10, 0.64, 0.34, 0.60, 0.58, 0.20, 1.00, 1.06),   # airbox intake
        (0.05,  0.48, 0.10, 0.62, 0.36, 0.56, 0.58, 0.24, 0.70, 0.72),   # cockpit rear
        (0.30,  0.40, 0.10, 0.52, 0.36, 0.44, 0.56, 0.24, 0.66, 0.68),   # sidepod mouth
        (0.60,  0.22, 0.11, 0.26, 0.30, 0.24, 0.52, 0.20, 0.64, 0.66),   # cockpit front
        (1.10,  0.18, 0.14, 0.22, 0.30, 0.20, 0.48, 0.14, 0.56, 0.58),
        (1.80,  0.13, 0.18, 0.15, 0.30, 0.13, 0.40, 0.08, 0.44, 0.45),
        (2.40,  0.09, 0.20, 0.10, 0.28, 0.08, 0.33, 0.05, 0.35, 0.36),
        (2.72,  0.05, 0.21, 0.05, 0.25, 0.04, 0.28, 0.02, 0.29, 0.30),   # nose tip
    ],
    cockpit=(0.05, 0.60), mouth=(0.30, 0.60), exhaust=(0.0, 0.36))


def use_style(name):
    """Sets the module globals the builder reads from STYLES[name]."""
    global STYLE, S, ST, AXLE_R, AXLE_F, WHEEL_R, ARCH_R
    STYLE = name
    S = STYLES[name]
    ST = S['st']
    AXLE_R, AXLE_F = S['axles']
    WHEEL_R, ARCH_R = S['wheel_r'], S['arch_r']


use_style(STYLE)


def arch_z(x):
    """Height of the arch opening over x (None away from the wheels)."""
    for ax in (AXLE_R, AXLE_F):
        dx = abs(x - ax)
        if dx < ARCH_R:
            return WHEEL_R + math.sqrt(ARCH_R * ARCH_R - dx * dx)
    return None


def section(s):
    x, zb, y1, zs, w, zsh, yg, zg, yr, zr, zc = s
    a = arch_z(x) if zs is None else None
    if a is not None:   # inside the arch: the sill corner and the well roof go up to the arch line
        p1, p2 = (y1, a), (w, a)
    else:
        p1, p2 = (y1, zb), (w, zs)
    half = [p1, p2, (w, zsh), (yg, zg), (yr, zr), (0.0, zc)]
    # ring: left p1..p5, p6, right p5..p1 (11 vertices; the flat floor is the edge p1R -> p1L)
    ring = half + [(-y, z) for (y, z) in reversed(half[:5])]
    return [Vector((x, y, z)) for (y, z) in ring]


NR = 11   # vertices per body section


def in_range(x0, x1, r):
    return r[0] - 1e-4 <= x0 and x1 <= r[1] + 1e-4


def body_zone(k, i):
    """Zone of loft face k (edge k of the ring) between stations i, i + 1."""
    x0, x1 = ST[i][0], ST[i + 1][0]
    # mirror: 0 floor, 1 sill / well, 2 side, 3 shoulder, 4 greenhouse side, 5 top
    e = 0 if k == NR - 1 else min(k, NR - 2 - k) + 1
    if e == 0:
        return TRIM
    if e == 1:
        return TRIM if (ST[i][3] is None or ST[i + 1][3] is None) else BODY
    if e == 4:
        if any(in_range(x0, x1, r) for r in S['glass_side']):
            return GLASS
        if S['front'] == 'wing' and in_range(x0, x1, S['lamp_f']):
            return LIGHTF   # lamp lenses on the front wing tops
        return BODY
    if e == 5:
        if any(in_range(x0, x1, r) for r in S['glass_top']):
            return GLASS
        return BODY
    return BODY


# ---- helpers ---------------------------------------------------------------------------------
def box(bm, lo, hi, zone):
    vs = [bm.verts.new((x, y, z)) for x in (lo[0], hi[0]) for y in (lo[1], hi[1]) for z in (lo[2], hi[2])]
    idx = [(0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)]
    fs = [bm.faces.new([vs[i] for i in q]) for q in idx]
    for f in fs:
        f.material_index = zone
    return fs


def prism(bm, prof, y0, y1, zone):
    """Profile (x, z) points extruded along y from y0 to y1, capped: a solid with volume."""
    a = [bm.verts.new((x, y0, z)) for (x, z) in prof]
    b = [bm.verts.new((x, y1, z)) for (x, z) in prof]
    n = len(prof)
    fs = [bm.faces.new((a[i], a[(i + 1) % n], b[(i + 1) % n], b[i])) for i in range(n)]
    fs += [bm.faces.new(a), bm.faces.new(list(reversed(b)))]
    for f in fs:
        f.material_index = zone
    return fs


def cylinder_y(bm, c, r, w, n, zone, caps=(True, True)):
    """Cylinder along y centred on c, n sides; returns (side faces, -y cap, +y cap)."""
    a, b = [], []
    for i in range(n):
        t = 2 * math.pi * (i + 0.5) / n
        x, z = c[0] + r * math.cos(t), c[2] + r * math.sin(t)
        a.append(bm.verts.new((x, c[1] - w / 2, z)))
        b.append(bm.verts.new((x, c[1] + w / 2, z)))
    side = [bm.faces.new((a[i], a[(i + 1) % n], b[(i + 1) % n], b[i])) for i in range(n)]
    ca = bm.faces.new(a) if caps[0] else None
    cb = bm.faces.new(list(reversed(b))) if caps[1] else None
    for f in side + [ca, cb]:
        if f:
            f.material_index = zone
    return side, ca, cb


def fix_normals(bm, faces):
    bmesh.ops.recalc_face_normals(bm, faces=faces)


def cut_panel(bm, face, sx, z_cut, y_cut):
    """Splits the end panel `face` (normal sx along x) at height z_cut and its upper part at
    |y| = y_cut; returns a getter of the panel's body-colour faces above zmin."""
    px = face.calc_center_median().x

    def faces(zmin=-1.0):
        return [f for f in bm.faces if abs(f.calc_center_median().x - px) < 1e-3 and f.normal.x * sx > 0.9
                and f.material_index == BODY and f.calc_center_median().z > zmin]
    bmesh.ops.bisect_plane(bm, geom=[face] + list(face.edges) + list(face.verts),
                           plane_co=(0, 0, z_cut), plane_no=(0, 0, 1))
    for yc in (y_cut, -y_cut):
        up = faces(z_cut)
        geom = up + list({e for f in up for e in f.edges}) + list({v for f in up for v in f.verts})
        bmesh.ops.bisect_plane(bm, geom=geom, plane_co=(0, yc, 0), plane_no=(0, 1, 0))
    return faces


def recess(bm, f, zone, depth, thickness=0.03):
    r = bmesh.ops.inset_individual(bm, faces=[f], thickness=thickness, depth=depth)
    for g in r['faces']:
        g.material_index = TRIM
    f.material_index = zone


# ---- build -----------------------------------------------------------------------------------
def build_formula():
    bm = bmesh.new()
    rings = []
    for s in ST:
        x, wb, zb, w, zm, wt, zt, wc, zcov, zc = s
        half = [(wb, zb), (w, zm), (wt, zt), (wc, zcov)]
        ring = half + [(0.0, zc)] + [(-y, z) for (y, z) in reversed(half)]
        rings.append([bm.verts.new((x, y, z)) for (y, z) in ring])
    n = 9
    c0, c1 = S['cockpit']
    m0, m1 = S['mouth']
    body = []
    for i in range(len(ST) - 1):
        x0, x1 = ST[i][0], ST[i + 1][0]
        for k in range(n):
            r0, r1 = rings[i], rings[i + 1]
            f = bm.faces.new((r0[k], r0[(k + 1) % n], r1[(k + 1) % n], r1[k]))
            e = 0 if k == n - 1 else min(k, n - 2 - k) + 1    # 0 floor, 1 chamfer, 2 side, 3 pod top, 4 cover
            z = BODY
            if e == 0:
                z = TRIM
            elif e == 4 and in_range(x0, x1, (c0, c1)):
                z = TRIM                                      # cockpit opening
            elif e in (2, 3) and in_range(x0, x1, (m0, m1)):
                z = TRIM                                      # sidepod intakes
            f.material_index = z
            body.append(f)
    rear = bm.faces.new(rings[0])
    front = bm.faces.new(rings[-1])
    rear.material_index = TRIM
    front.material_index = BODY
    body += [rear, front]
    fix_normals(bm, body)

    # driver: helmet and its roll hoop behind
    box(bm, (0.12, -0.11, 0.62), (0.36, 0.11, 0.84), LIGHTF)
    # front wing: main plane, flap, end plates
    prism(bm, [(2.86, 0.10), (2.86, 0.13), (2.40, 0.16), (2.30, 0.14), (2.40, 0.10)], -0.98, 0.98, BODY)
    prism(bm, [(2.40, 0.17), (2.36, 0.24), (2.24, 0.26), (2.22, 0.23), (2.32, 0.17)], -0.98, -0.30, BODY)
    prism(bm, [(2.40, 0.17), (2.36, 0.24), (2.24, 0.26), (2.22, 0.23), (2.32, 0.17)], 0.30, 0.98, BODY)
    for s in (-1, 1):
        box(bm, (2.22, s * 0.99 - 0.015, 0.06), (2.88, s * 0.99 + 0.015, 0.30), BODY)
    # rear wing: two elements between tall end plates, a centre pylon
    prism(bm, [(-2.20, 0.84), (-2.24, 0.88), (-2.56, 0.89), (-2.56, 0.86), (-2.26, 0.82)], -0.50, 0.50, BODY)
    prism(bm, [(-2.42, 0.93), (-2.46, 0.99), (-2.62, 1.03), (-2.63, 1.00), (-2.48, 0.92)], -0.50, 0.50, BODY)
    for s in (-1, 1):
        box(bm, (-2.66, s * 0.515 - 0.015, 0.42), (-2.16, s * 0.515 + 0.015, 1.06), BODY)
    box(bm, (-2.42, -0.03, 0.40), (-2.30, 0.03, 0.84), TRIM)
    # floor plank, diffuser, suspension arms (wishbones as thin boxes), mirrors, exhaust, rain light
    box(bm, (-2.05, -0.62, 0.05), (1.00, 0.62, 0.10), TRIM)
    for ax, y0 in ((AXLE_F, 0.12), (AXLE_R, 0.20)):
        for s in (-1, 1):
            ya, yb = (y0, 0.76) if s > 0 else (-0.76, -y0)
            box(bm, (ax - 0.04, ya, WHEEL_R - 0.10), (ax + 0.04, yb, WHEEL_R - 0.07), TRIM)
            box(bm, (ax - 0.04, ya, WHEEL_R + 0.06), (ax + 0.04, yb, WHEEL_R + 0.09), TRIM)
    for s in (-1, 1):
        box(bm, (0.50, s * 0.36 - 0.06, 0.66), (0.58, s * 0.36 + 0.06, 0.72), BODY)
        box(bm, (0.52, s * 0.30 - 0.01, 0.58), (0.56, s * 0.30 + 0.01, 0.67), TRIM)
    ey, ez = S['exhaust']
    box(bm, (-2.30, -0.05, ez - 0.04), (-2.12, 0.05, ez + 0.04), RIM)
    box(bm, (-2.22, -0.06, 0.18), (-2.14, 0.06, 0.26), LIGHTR)

    geom = list(bm.verts) + list(bm.edges) + list(bm.faces)
    bmesh.ops.bisect_plane(bm, geom=geom, plane_co=(0, 0, 0), plane_no=(0, 1, 0))

    global WHEEL_FROM
    WHEEL_FROM = len(bm.faces)
    for ax in (AXLE_R, AXLE_F):
        for s in (-1, 1):
            side_f, ca, cb = cylinder_y(bm, (ax, s * S['hwt'], WHEEL_R), WHEEL_R, 0.30, 10, TYRE)
            outer = cb if s > 0 else ca
            fix_normals(bm, side_f + [ca, cb])
            bmesh.ops.inset_individual(bm, faces=[outer], thickness=0.08, depth=0.0)
            outer.material_index = RIM
    fix_normals(bm, list(bm.faces))
    return bm


def build():
    if S.get('open_wheel'):
        return build_formula()
    bm = bmesh.new()
    rings = [[bm.verts.new(p) for p in section(s)] for s in ST]
    body = []
    for i in range(len(ST) - 1):
        for k in range(NR):
            r0, r1 = rings[i], rings[i + 1]
            f = bm.faces.new((r0[k], r0[(k + 1) % NR], r1[(k + 1) % NR], r1[k]))
            f.material_index = body_zone(k, i)
            body.append(f)
    rear = bm.faces.new(rings[0])
    front = bm.faces.new(rings[-1])
    rear.material_index = front.material_index = BODY
    body += [rear, front]
    fix_normals(bm, body)

    if S['front'] == 'wing':
        # grille: the mouth pushed 0.10 m into the nose, a body-colour fascia frame left around it
        r = bmesh.ops.inset_individual(bm, faces=[front], thickness=0.05, depth=-0.10)
        for f in r['faces']:
            f.material_index = TRIM
        front.material_index = TRIM
    else:
        # nose panel: lamp units at the corners, grille between them, an intake in the bumper
        nose = cut_panel(bm, front, 1, S['face_z'], S['face_y'])
        for f in nose():
            c = f.calc_center_median()
            if c.z < S['face_z']:
                recess(bm, f, TRIM, -0.06, 0.05)        # bumper intake
            elif abs(c.y) > S['face_y']:
                recess(bm, f, LIGHTF, -0.02, 0.02)      # headlamp units
            else:
                recess(bm, f, TRIM, -0.04, 0.025)       # grille

    # tail: the panel cut into a light band (two lamp clusters, garnish between) and the
    # diffuser or bumper below; each piece is recessed into the body on its own
    tail = cut_panel(bm, rear, -1, S['tail_z'], S['tail_y'])
    for f in tail():
        c = f.calc_center_median()
        if c.z < S['tail_z']:
            if S['tail_low'] == 'bumper':
                continue
            zone, depth = TRIM, -0.07           # diffuser
        elif abs(c.y) > S['tail_y']:
            zone, depth = LIGHTR, -0.03         # lamp clusters
        else:
            zone, depth = TRIM, -0.015          # garnish
        recess(bm, f, zone, depth)
        if zone == LIGHTR:   # lens tilted ~20 deg up: it catches the sky light seen from behind
            zc = f.calc_center_median().z
            for v in f.verts:
                if v.co.z > zc:
                    v.co.x += 0.08 * min(1.0, 0.3 / max(0.05, max(u.co.z for u in f.verts) - zc) / 2)

    if S['intakes']:
        # side intakes ahead of the rear wheels: the side face pushed into the body
        side = [f for f in bm.faces if f.material_index == BODY and abs(f.normal.y) > 0.9
                and -0.84 < f.calc_center_median().x < -0.39 and 0.4 < f.calc_center_median().z < 0.7]
        for f in side:
            recess(bm, f, TRIM, -0.05, 0.05)

    tx = ST[0][0]
    wing = S['wing']
    if wing == 'gt':
        # rear wing: airfoil blade, two end plates, two struts (all solid)
        foil = [(-1.62, 1.09), (-1.70, 1.13), (-1.97, 1.14), (-1.97, 1.105), (-1.72, 1.06)]
        prism(bm, foil, -0.80, 0.80, BODY)
        for s in (-1, 1):
            y = s * 0.815
            box(bm, (-2.02, y - 0.015, 0.95), (-1.58, y + 0.015, 1.20), TRIM)
            box(bm, (-1.84, s * 0.50 - 0.03, 0.90), (-1.76, s * 0.50 + 0.03, 1.08), TRIM)
    elif wing == 'roof':
        # spoiler over the tailgate glass, from the roof edge
        x0, z0 = ST[2][0], ST[2][10]
        foil = [(x0 + 0.08, z0 + 0.01), (x0 + 0.02, z0 + 0.05), (x0 - 0.22, z0 + 0.04),
                (x0 - 0.22, z0 + 0.01), (x0 - 0.02, z0 - 0.03)]
        prism(bm, foil, -ST[2][8] - 0.02, ST[2][8] + 0.02, BODY)
    elif wing == 'lip':
        # deck lip: a thin blade on the boot's trailing edge
        xa, xb, z, hw = S['lip']
        foil = [(xa, z - 0.005), (xa - 0.05, z + 0.03), (xb, z + 0.04), (xb, z + 0.01), (xa - 0.04, z - 0.02)]
        prism(bm, foil, -hw, hw, BODY)
    if S.get('rails'):
        # roof rails: two bars on short feet along the roof edges
        xs = [s[0] for s in ST if s[10] > 1.3]
        x0, x1 = min(xs) + 0.05, max(xs) - 0.05
        zr = min(s[9] for s in ST if s[10] > 1.3)
        for s in (-1, 1):
            y = s * 0.55
            box(bm, (x0, y - 0.025, zr + 0.06), (x1, y + 0.025, zr + 0.09), TRIM)
            for xf in (x0 + 0.05, x1 - 0.10):
                box(bm, (xf, y - 0.02, zr - 0.02), (xf + 0.05, y + 0.02, zr + 0.07), TRIM)

    mx0, mx1, my, mz0, mz1 = S['mirror']
    ey, ez = S['exhaust']
    for s in (-1, 1):
        # mirrors: block on the door top, its root sunk into the shoulder
        box(bm, (mx0, s * my - 0.07, mz0), (mx1, s * my + 0.07, mz1), BODY)
        # exhaust tips poking out of the diffuser / bumper
        box(bm, (tx - 0.09, s * ey - 0.05, ez - 0.04), (tx + 0.05, s * ey + 0.05, ez + 0.04), RIM)

    # split every face crossing the centre plane: the livery is painted on the right half and
    # mirrored (hero_tex.py), so no triangle may span both halves
    geom = list(bm.verts) + list(bm.edges) + list(bm.faces)
    bmesh.ops.bisect_plane(bm, geom=geom, plane_co=(0, 0, 0), plane_no=(0, 1, 0))

    # wheels: 8-sided tyre, sidewall ring (inset) and the rim disc on the outer face; the inner
    # face sits inside the well and is left open. Built last: faces from here on are the wheels
    # (the game draws its own spinning wheels and leaves them out of the body export)
    global WHEEL_FROM
    WHEEL_FROM = len(bm.faces)
    for ax in (AXLE_R, AXLE_F):
        for s in (-1, 1):
            side_f, ca, cb = cylinder_y(bm, (ax, s * S['hwt'], WHEEL_R), WHEEL_R, 0.24, 8, TYRE,
                                        caps=(s < 0, s > 0))
            outer = cb if s > 0 else ca
            fix_normals(bm, side_f + [outer])
            bmesh.ops.inset_individual(bm, faces=[outer], thickness=0.07, depth=0.0)
            outer.material_index = RIM

    fix_normals(bm, list(bm.faces))
    return bm


def materials():
    mats = []
    for name, rgb in ZONES:
        m = bpy.data.materials.get('lp_' + name) or bpy.data.materials.new('lp_' + name)
        m.diffuse_color = (*rgb, 1.0)          # Workbench / viewport colour
        m.use_nodes = True
        bsdf = m.node_tree.nodes.get('Principled BSDF')
        if bsdf:
            bsdf.inputs['Base Color'].default_value = (*rgb, 1.0)
            bsdf.inputs['Roughness'].default_value = 0.35 if name in ('Body', 'Glass', 'Rim') else 0.9
            bsdf.inputs['Metallic'].default_value = 0.0
        mats.append(m)
    return mats


def make_object(bm):
    for o in [o for o in bpy.data.objects if o.name.startswith('LowPolyCar')]:
        bpy.data.objects.remove(o, do_unlink=True)
    me = bpy.data.meshes.new('LowPolyCar')
    bm.to_mesh(me)
    bm.free()
    for m in materials():
        me.materials.append(m)
    # flat shading + per-corner vertex colours from the zone colour
    for p in me.polygons:
        p.use_smooth = False
    ca = me.color_attributes.new('Col', 'BYTE_COLOR', 'CORNER')
    for p in me.polygons:
        rgb = ZONES[p.material_index][1]
        for li in p.loop_indices:
            ca.data[li].color = (*rgb, 1.0)
    ob = bpy.data.objects.new('LowPolyCar', me)
    bpy.context.scene.collection.objects.link(ob)
    return ob


def tri_count(me):
    return sum(len(p.vertices) - 2 for p in me.polygons)


def render_previews(prefix):
    sc = bpy.context.scene
    sc.render.engine = 'BLENDER_WORKBENCH'
    sc.display.shading.light = 'STUDIO'
    sc.display.shading.color_type = 'MATERIAL'
    sc.display.shading.show_object_outline = False
    sc.render.resolution_x, sc.render.resolution_y = 640, 400
    sc.render.film_transparent = False
    cam_d = bpy.data.cameras.new('lp_cam')
    cam_d.lens = 40
    cam = bpy.data.objects.new('lp_cam', cam_d)
    sc.collection.objects.link(cam)
    sc.camera = cam
    for tag, pos in (('front', (6.0, -4.5, 2.4)), ('rear', (-6.0, -4.5, 2.4)), ('back', (-7.0, 0.0, 1.6))):
        cam.location = pos
        d = Vector((0, 0, 0.55)) - Vector(pos)
        cam.rotation_euler = d.to_track_quat('-Z', 'Y').to_euler()
        sc.render.filepath = '%s_%s.png' % (prefix, tag)
        bpy.ops.render.render(write_still=True)


GAME_PAINT = (220, 0, 220)   # make_cars.py PAINT key: the game tints it and adds the sky reflection
GAME_GLASS = (34, 42, 52)    # make_cars.py GLASS key: reflective glass


def export_game(ob, path):
    """Body triangles (no wheels) for demo 101's make_cars.py: model axes (x forward, y up,
    z right; Blender x, -z, y), origin on the ground between the axles, colour per triangle."""
    import json
    me = ob.data
    me.calc_loop_triangles()
    cx = (AXLE_R + AXLE_F) / 2
    tris = []
    for lt in me.loop_triangles:
        if lt.polygon_index >= WHEEL_FROM:
            continue
        z = me.polygons[lt.polygon_index].material_index
        rgb = GAME_PAINT if z == BODY else GAME_GLASS if z == GLASS else \
            tuple(round(c * 255) for c in ZONES[z][1])
        pts = []
        for vi in lt.vertices:
            co = me.vertices[vi].co
            pts.append([round(co.x - cx, 4), round(co.z, 4), round(-co.y, 4)])
        tris.append(pts + [list(rgb)])
    meta = dict(style=STYLE, hwb=round((AXLE_F - AXLE_R) / 2, 4), wr=WHEEL_R, hwt=S['hwt'], tris=tris)
    with open(path, 'w') as f:
        json.dump(meta, f, separators=(',', ':'))
    print('LowPolyCar: %s %d body triangles -> %s' % (STYLE, len(tris), path))


def main():
    argv = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else []
    if argv:   # headless: start from an empty scene
        bpy.ops.wm.read_factory_settings(use_empty=True)
        style = argv[2] if len(argv) > 2 else os.path.basename(os.path.dirname(os.path.abspath(argv[0])))
        if style in STYLES:
            use_style(style)
    ob = make_object(build())
    print('LowPolyCar: %s %d triangles, %d faces' % (STYLE, tri_count(ob.data), len(ob.data.polygons)))
    if argv and argv[0].endswith('.json'):
        export_game(ob, argv[0])
        if len(argv) > 1 and argv[1]:
            render_previews(argv[1])
    elif argv:
        bpy.ops.object.select_all(action='DESELECT')
        ob.select_set(True)
        bpy.context.view_layer.objects.active = ob
        bpy.ops.export_scene.gltf(filepath=argv[0], use_selection=True, export_format='GLB')
        if len(argv) > 1 and argv[1]:
            render_previews(argv[1])


main()
