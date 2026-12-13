#!/usr/bin/env python3
# Demo 80 — the racers and their vehicles (all original, procedural; imported by make_assets.py).
#   Eight racers (three humans, four standing animals, a robot), each with one vehicle per category
#   (cars, aircraft, boats): the rider is the same character in all three, the vehicle model changes.
#   Every vehicle is axis-aligned boxes rendered from five yaw angles (back .. front; the game flips
#   for the other side) into a 128 x 32 CI4 sheet (five 24 x 24 views + the shadow): one sheet, one
#   16-colour palette (15 + transparent) per racer and category, rider colours baked in.
#   Portraits: head and shoulders of each rider, 64 x 32 CI8 (two per texture).
import math
import os

import numpy as np
from PIL import Image, ImageDraw
from scipy import ndimage

RACERS = ['ROOK', 'NIKA', 'CROCO', 'BOBO', 'RIVET', 'FOXY', 'PANDA', 'DOC']
KINDS = ['BOY', 'GIRL', 'CROCODILE', 'MONKEY', 'ROBOT', 'FOX', 'PANDA', 'SCIENTIST']
# vehicle category numbers: 0 cars, 1 aircraft, 2 boats
VEH_NAMES = [
    ['KART', 'F1', 'BUGGY', 'MOTORBIKE', 'TRUCK', 'RALLY', 'MUSCLE', 'SPORTS'],
    ['PLANE', 'JETPACK', 'HELICOPTER', 'HANG GLIDER', 'DRONE', 'GYROCOPTER', 'BALLOON', 'JET'],
    ['SPEEDBOAT', 'JET SKI', 'AIRBOAT', 'CANOE', 'HOVERCRAFT', 'SAILBOAT', 'YACHT', 'CATAMARAN'],
]
# per model (same slot in every category): top speed delta, acceleration, steering
STATS = [(-4, 1.6, 2.4), (8, 1.1, 1.8), (-8, 1.8, 2.6), (-2, 1.5, 2.3),
         (4, 1.2, 1.9), (0, 1.4, 2.2), (10, 1.0, 1.7), (4, 1.3, 2.0)]
# team colours (HUD too)
TEAM = [(224, 60, 44), (60, 120, 230), (240, 150, 40), (240, 210, 50), (150, 70, 200), (40, 190, 190),
        (240, 110, 170), (80, 190, 70)]
#         suit              skin               acc (hair, fur, belly, eyes patches ...)
LOOK = [((50, 80, 200), (240, 190, 150), (110, 70, 40)),
        ((255, 215, 70), (150, 100, 70), (46, 40, 52)),
        ((60, 110, 170), (84, 170, 70), (232, 222, 150)),
        ((60, 170, 80), (232, 192, 140), (140, 90, 50)),
        ((240, 200, 40), (190, 198, 210), (230, 50, 50)),
        ((50, 60, 120), (240, 134, 44), (248, 248, 248)),
        ((50, 150, 90), (246, 246, 246), (66, 66, 74)),
        ((240, 240, 246), (240, 202, 172), (226, 226, 232))]
VS = 32                        # frame size; four views per 128 x 32 sheet
VIEW_DEG = [0, 40, 90, 150]    # yaw of each view (0 seen from behind, 180 head on); the game flips for the other side
FACE = (1.0, 0.82, 0.64)       # top, front/back, side shading
DARK = (20, 20, 28)


def mats_of(r):
    def ramp(c):
        return [tuple(int(v * f) for v in c) for f in FACE]
    suit, skin, acc = LOOK[r]
    return {'body': ramp(TEAM[r]), 'suit': ramp(suit), 'skin': ramp(skin), 'acc': ramp(acc),
            'tyre': [(70, 70, 78), (48, 48, 56), (48, 48, 56)], 'dark': [DARK] * 3}


# ---------------------------------------------------------------------- riders
def rider(r, y, z, legs=True, standing=False):
    """The rider r seated (or standing) with the hips at height z and depth y."""
    b = []
    torso = (-3, 3, y - 3, y + 2, z, z + 5, 'suit')
    head = (-3, 3, y - 3, y + 2, z + 5, z + 10, 'skin')
    if r == 3:
        head = (-3, 3, y - 3, y + 2, z + 5, z + 10, 'acc')
    b += [torso, head]
    arm = 'acc' if r == 6 else 'suit'
    b += [(-5.5, -3, y - 0.5, y + 4, z + 1.5, z + 4.5, arm), (3, 5.5, y - 0.5, y + 4, z + 1.5, z + 4.5, arm),
          (-5.5, -3.5, y + 4, y + 6, z + 2, z + 4, 'skin'), (3.5, 5.5, y + 4, y + 6, z + 2, z + 4, 'skin')]
    if legs:
        if standing:
            b += [(-3, -0.5, y - 1, y + 2, z - 6, z, 'suit'), (0.5, 3, y - 1, y + 2, z - 6, z, 'suit'),
                  (-3.5, -0.5, y - 1, y + 3, z - 7, z - 6, 'tyre'), (0.5, 3.5, y - 1, y + 3, z - 7, z - 6, 'tyre')]
        else:
            b += [(-3, -0.5, y + 1, y + 7, z, z + 2.5, 'suit'), (0.5, 3, y + 1, y + 7, z, z + 2.5, 'suit')]
    eyes = [(-2, -1, y + 2, y + 3, z + 7, z + 8.2, 'dark'), (1, 2, y + 2, y + 3, z + 7, z + 8.2, 'dark')]
    if r == 0:       # boy: cap
        b += eyes + [(-3.5, 3.5, y - 3.5, y + 2.5, z + 10, z + 11.5, 'acc'), (-3, 3, y + 2.5, y + 5, z + 10, z + 11, 'acc'),
                     (-3.5, 3.5, y - 4, y - 3, z + 6, z + 10, 'acc')]
    elif r == 1:     # girl: long hair and a ponytail
        b += eyes + [(-3.5, 3.5, y - 3.5, y + 2, z + 10, z + 11.5, 'acc'), (-3.5, 3.5, y - 5, y - 3, z + 2, z + 10.5, 'acc'),
                     (-1, 1, y - 9, y - 5, z + 5, z + 9, 'acc'), (-3.5, -3, y - 1, y + 2, z + 6, z + 10, 'acc'),
                     (3, 3.5, y - 1, y + 2, z + 6, z + 10, 'acc')]
    elif r == 2:     # crocodile: long snout, eye bumps, belly, tail, back ridge
        b += [(-2.2, 2.2, y + 2, y + 9, z + 6.2, z + 8.5, 'skin'), (-2, 2, y + 2, y + 8, z + 5, z + 6.2, 'acc'),
              (-3.2, -1, y, y + 2.5, z + 10, z + 12, 'skin'), (1, 3.2, y, y + 2.5, z + 10, z + 12, 'skin'),
              (-2.4, -1.6, y + 1, y + 2.5, z + 10.5, z + 11.5, 'dark'), (1.6, 2.4, y + 1, y + 2.5, z + 10.5, z + 11.5, 'dark'),
              (-1.6, 1.6, y - 10, y - 3, z, z + 2.5, 'skin'), (-1, 1, y - 15, y - 10, z, z + 1.5, 'skin'),
              (-1, 1, y - 4, y - 3, z + 1, z + 7, 'acc'), (-0.7, 0.7, y - 2, y - 1, z + 10, z + 12.5, 'acc')]
    elif r == 3:     # monkey: face patch, big ears, curled tail
        b += [(-2.5, 2.5, y + 2, y + 3, z + 5.5, z + 9.5, 'skin'), (-1.6, -0.6, y + 3, y + 3.6, z + 7, z + 8.2, 'dark'),
              (0.6, 1.6, y + 3, y + 3.6, z + 7, z + 8.2, 'dark'),
              (-5.5, -3, y - 1.5, y + 1, z + 6.5, z + 9.5, 'acc'), (3, 5.5, y - 1.5, y + 1, z + 6.5, z + 9.5, 'acc'),
              (-4.8, -3.2, y - 1, y + 1.2, z + 7, z + 9, 'skin'), (3.2, 4.8, y - 1, y + 1.2, z + 7, z + 9, 'skin'),
              (-3, 3, y - 3, y + 2, z + 10, z + 11, 'acc'),
              (-0.8, 0.8, y - 8, y - 3, z + 1, z + 3, 'acc'), (-0.8, 0.8, y - 8, y - 6.4, z + 3, z + 10, 'acc'),
              (-0.8, 0.8, y - 8, y - 5.5, z + 10, z + 11.5, 'skin')]
    elif r == 4:     # robot: visor, antenna with a red bulb, ear bolts, chest panel
        b += [(-3.2, 3.2, y + 2, y + 3, z + 6.5, z + 9, 'dark'), (-1.2, -0.2, y + 3, y + 3.4, z + 7.2, z + 8.4, 'acc'),
              (0.2, 1.2, y + 3, y + 3.4, z + 7.2, z + 8.4, 'acc'),
              (-0.5, 0.5, y - 0.5, y + 0.5, z + 10, z + 14, 'tyre'), (-1.3, 1.3, y - 1.3, y + 1.3, z + 14, z + 16, 'acc'),
              (-4.5, -3, y - 1, y + 1, z + 6.5, z + 8.5, 'tyre'), (3, 4.5, y - 1, y + 1, z + 6.5, z + 8.5, 'tyre'),
              (-1.5, 1.5, y + 2, y + 2.6, z + 1.5, z + 4, 'acc')]
    elif r == 5:     # fox: tall ears, white muzzle, bushy tail with a white tip
        b += eyes + [(-3.2, -0.8, y - 1, y + 1, z + 10, z + 14.5, 'skin'), (0.8, 3.2, y - 1, y + 1, z + 10, z + 14.5, 'skin'),
                     (-2.4, -1.4, y + 0.5, y + 1.2, z + 10, z + 13, 'acc'), (1.4, 2.4, y + 0.5, y + 1.2, z + 10, z + 13, 'acc'),
                     (-2, 2, y + 2, y + 5.5, z + 5.5, z + 8, 'acc'), (-0.8, 0.8, y + 5.5, y + 6.5, z + 7, z + 8, 'dark'),
                     (-2.2, 2.2, y - 9, y - 3, z, z + 4.5, 'skin'), (-2.2, 2.2, y - 13, y - 9, z, z + 4.5, 'acc')]
    elif r == 6:     # panda: black ears, eye patches, snout
        b += [(-4.5, -2, y - 1, y + 1.5, z + 10, z + 12.5, 'acc'), (2, 4.5, y - 1, y + 1.5, z + 10, z + 12.5, 'acc'),
              (-2.8, -0.6, y + 2, y + 3, z + 6.6, z + 8.8, 'acc'), (0.6, 2.8, y + 2, y + 3, z + 6.6, z + 8.8, 'acc'),
              (-2, -1.2, y + 3, y + 3.4, z + 7.2, z + 8.2, 'dark'), (1.2, 2, y + 3, y + 3.4, z + 7.2, z + 8.2, 'dark'),
              (-1, 1, y + 2, y + 3.4, z + 5.8, z + 6.8, 'acc')]
    elif r == 7:     # scientist: white hair tufts, goggles, moustache, lab coat
        b += [(-3.8, -2.6, y - 2, y + 1.5, z + 7, z + 10.5, 'acc'), (2.6, 3.8, y - 2, y + 1.5, z + 7, z + 10.5, 'acc'),
              (-3, 3, y - 4, y - 3, z + 6, z + 10, 'acc'), (-2, 2, y - 3, y + 1, z + 10, z + 11.5, 'acc'),
              (-3.2, 3.2, y + 2, y + 3.2, z + 7.4, z + 9.2, 'dark'), (-2, 2, y + 2, y + 3, z + 5.8, z + 6.8, 'acc')]
    return b


RIDER_SCALE = 1.25     # the rider is a little oversized (readable at 32 px)


def seat(boxes, r, y, z, **kw):
    out = []
    for (x0, x1, y0, y1, z0, z1, m) in rider(r, y, z, **kw):
        k = RIDER_SCALE
        out.append((x0 * k, x1 * k, y + (y0 - y) * k, y + (y1 - y) * k, z + (z0 - z) * k, z + (z1 - z) * k, m))
    return boxes + out


# ---------------------------------------------------------------------- vehicles (rider added by each)
def tyre(x0, x1, y0, y1, h, z0=0):
    return (x0, x1, y0, y1, z0, z0 + h, 'tyre')


def car_kart(r):
    b = [(-7, 7, -10, 10, 2, 5, 'body'), (-4, 4, 10, 14, 2, 5, 'body'), (-9, 9, -14, -11, 5, 9, 'body'),
         tyre(-11, -7, -12, -3, 6), tyre(7, 11, -12, -3, 6), tyre(-10, -7, 5, 12, 5), tyre(7, 10, 5, 12, 5),
         (-5, 5, -9, -6, 5, 8, 'body'), (-3, 3, -13, -9, 2, 7, 'tyre')]
    return seat(b, r, -2, 5)


def car_f1(r):
    b = [(-3, 3, -12, 14, 2, 5, 'body'), (-1.5, 1.5, 14, 20, 2, 4, 'body'), (-9, 9, 15, 18, 1, 2.5, 'body'),
         (-10, -8.5, 15, 18, 1, 5, 'body'), (8.5, 10, 15, 18, 1, 5, 'body'),
         (-8, 8, -16, -12, 7, 8.5, 'body'), (-0.8, 0.8, -15, -12, 3, 7, 'body'),
         tyre(-10, -6, -13, -4, 7), tyre(6, 10, -13, -4, 7), tyre(-9, -6, 7, 14, 6), tyre(6, 9, 7, 14, 6),
         (-5, -3, -10, 0, 3, 5.5, 'body'), (3, 5, -10, 0, 3, 5.5, 'body'), (-1.5, 1.5, -2, 0, 5, 9, 'tyre')]
    return seat(b, r, -4, 4, legs=False)


def car_buggy(r):
    b = [(-6, 6, -9, 9, 3, 5, 'body'), (-5, 5, 9, 12, 3, 5, 'body'),
         tyre(-12, -7, -12, -3, 9), tyre(7, 12, -12, -3, 9), tyre(-12, -7, 5, 14, 9), tyre(7, 12, 5, 14, 9),
         (-6, -5, -5, -4, 5, 14, 'dark'), (5, 6, -5, -4, 5, 14, 'dark'), (-6, -5, 3, 4, 5, 12, 'dark'),
         (5, 6, 3, 4, 5, 12, 'dark'), (-6, 6, -5, -4, 13, 14.2, 'dark'), (-6, 6, 3, 4, 11, 12.2, 'dark'),
         (-4, 4, -14, -9, 3, 7, 'tyre')]
    return seat(b, r, -1, 5)


def car_bike(r):
    b = [tyre(-1.6, 1.6, -14, -6, 7), tyre(-1.6, 1.6, 7, 15, 7), (-2.5, 2.5, -8, 5, 4, 8, 'body'),
         (-2, 2, 5, 10, 5, 8, 'body'), (-1.2, 1.2, 6, 9, 7, 13, 'tyre'), (-5.5, 5.5, 8, 9.5, 12, 13.2, 'tyre'),
         (-2, 2, -12, -8, 6, 9, 'body'), (-1.5, 1.5, -15, -12, 2, 4, 'tyre')]
    return seat(b, r, -4, 8)


def car_truck(r):
    b = [(-8, 8, -5, 7, 3, 8, 'body'), (-8, 8, 7, 15, 3, 7.5, 'body'), (-6, 6, 15, 17, 4, 6, 'tyre'),
         (-8, 8, -17, -5, 3, 7, 'body'), (-8, -7, -17, -5, 7, 10, 'body'), (7, 8, -17, -5, 7, 10, 'body'),
         tyre(-12, -8, -15, -5, 10), tyre(8, 12, -15, -5, 10), tyre(-12, -8, 5, 15, 10), tyre(8, 12, 5, 15, 10),
         (-6.5, -5.5, 0, 1, 8, 17, 'tyre'), (5.5, 6.5, 0, 1, 8, 17, 'tyre'), (-6.5, 6.5, 0, 1, 16, 17.2, 'tyre'),
         (-1, 1, 6, 8, 8, 10, 'body')]
    return seat(b, r, -1, 5, legs=False)


def car_rally(r):
    b = [(-7, 7, -12, 12, 2, 6, 'body'), (-6, 6, 6, 14, 2, 5, 'body'), (-2, 2, 7, 11, 5, 7, 'tyre'),
         (-9, 9, -15, -11, 6, 11, 'body'), tyre(-11, -7, -11, -3, 7), tyre(7, 11, -11, -3, 7),
         tyre(-11, -7, 5, 13, 7), tyre(7, 11, 5, 13, 7),
         (-6.5, -5.5, -7, -6, 6, 17, 'body'), (5.5, 6.5, -7, -6, 6, 17, 'body'),
         (-6.5, -5.5, 3, 4, 6, 14, 'body'), (5.5, 6.5, 3, 4, 6, 14, 'body'), (-7, 7, -7, 4, 16.5, 18, 'body'),
         (-5, 5, 3.5, 4.5, 6, 10, 'dark')]
    return seat(b, r, -2, 5)


def car_muscle(r):
    b = [(-9, 9, -15, 14, 2, 7, 'body'), (-7, 7, 14, 17, 2, 5, 'tyre'), (-3, 3, 5, 12, 7, 9, 'tyre'),
         (-2, 2, -15, 14, 7, 7.6, 'suit'), tyre(-12, -9, -13, -3, 8), tyre(9, 12, -13, -3, 8),
         tyre(-11, -9, 6, 13, 7), tyre(9, 11, 6, 13, 7), (-9, 9, -17, -15, 6, 9, 'body'),
         (-6, 6, 2, 3, 7, 11, 'dark')]
    return seat(b, r, -6, 7)


def car_sports(r):
    b = [(-7, 7, -13, 12, 2, 5, 'body'), (-5, 5, 12, 17, 2, 4, 'body'), (-4, 4, -13, -4, 5, 7, 'body'),
         (-8, 8, -16, -12, 9, 10.5, 'body'), (-6, -5, -14, -13, 5, 9, 'tyre'), (5, 6, -14, -13, 5, 9, 'tyre'),
         tyre(-10, -7, -12, -4, 6), tyre(7, 10, -12, -4, 6), tyre(-10, -7, 6, 13, 6), tyre(7, 10, 6, 13, 6),
         (-5.5, 5.5, 2, 3.5, 5, 9, 'dark')]
    return seat(b, r, -6, 5)


def air_plane(r):
    b = [(-2.5, 2.5, -13, 8, 4, 9, 'body'), (-3, 3, 8, 11, 3.5, 9.5, 'tyre'), (-9, 9, 11.2, 12.2, 5.5, 7.5, 'tyre'),
         (-14, 14, -3, 3, 4, 5.5, 'body'), (-0.7, 0.7, -16, -9, 9, 15, 'body'), (-6, 6, -15, -10, 7, 8, 'body'),
         (-5, -4, 3, 4, 0, 4, 'tyre'), (4, 5, 3, 4, 0, 4, 'tyre'), tyre(-6, -3, 2, 5, 2.5), tyre(3, 6, 2, 5, 2.5),
         (-1, 1, 11, 12, 3, 6, 'dark')]
    return seat(b, r, -3, 6.5, legs=False)


def air_jetpack(r):
    b = [(-3.5, 3.5, -8, -3, 6, 14, 'tyre'), (-3, -0.5, -9, -3, 3.5, 6, 'body'), (0.5, 3, -9, -3, 3.5, 6, 'body'),
         (-2.5, -1, -8, -4, 1, 3.5, 'suit'), (1, 2.5, -8, -4, 1, 3.5, 'suit'),
         (-2, 2, -6, -3, 14, 16, 'body')]
    return seat(b, r, 0, 7, standing=True)


def air_heli(r):
    b = [(-4, 4, -6, 6, 2, 4, 'body'), (-4, 4, -9, -3, 4, 11, 'body'), (-1, 1, -18, -9, 6, 8, 'body'),
         (-0.5, 0.5, -19, -15, 8, 13, 'body'), (-3, 3, -19, -18, 12, 13.5, 'tyre'),
         (-0.7, 0.7, -6, -5, 11, 18, 'tyre'), (-14, 14, -6.7, -4.3, 18, 19, 'tyre'), (-1.2, 1.2, -20, 8, 18, 19, 'tyre'),
         (-5.5, -4.5, -7, 8, 0, 1, 'tyre'), (4.5, 5.5, -7, 8, 0, 1, 'tyre'),
         (-5, -4, -3, -2, 1, 3, 'tyre'), (4, 5, -3, -2, 1, 3, 'tyre'), (-5, -4, 4, 5, 1, 3, 'tyre'),
         (4, 5, 4, 5, 1, 3, 'tyre'), (-3, 3, 6, 8, 2, 4, 'body')]
    return seat(b, r, 0, 4)


def air_glider(r):
    b = [(-16, 16, -8, 5, 15, 16, 'body'), (-9, 9, 5, 11, 15, 16, 'body'), (-4, 4, -10, 9, 13.5, 15, 'body'),
         (-0.6, 0.6, -8, 10, 12.5, 13.5, 'tyre'), (-5.5, -4.5, 2, 3, 3, 14, 'tyre'), (4.5, 5.5, 2, 3, 3, 14, 'tyre'),
         (-5.5, 5.5, 2, 3, 3, 4.2, 'tyre'), (-4, 4, -2, 4, 14, 15, 'suit')]
    return seat(b, r, 0, 6, standing=True)


def air_drone(r):
    b = [(-5, 5, -5, 5, 2, 4, 'body'), (-11, 11, -1, 1, 7, 8.2, 'tyre'), (-1, 1, -11, 11, 7, 8.2, 'tyre'),
         (-14, -8, -4, 4, 8.2, 9.2, 'dark'), (8, 14, -4, 4, 8.2, 9.2, 'dark'),
         (-4, 4, -14, -8, 8.2, 9.2, 'dark'), (-4, 4, 8, 14, 8.2, 9.2, 'dark'),
         (-5, -4, -2, 2, 0, 2, 'tyre'), (4, 5, -2, 2, 0, 2, 'tyre'),
         (-5, -4, 3, 4, 4, 8, 'tyre'), (4, 5, 3, 4, 4, 8, 'tyre')]
    return seat(b, r, 0, 4, standing=True)


def air_gyro(r):
    b = [(-1.2, 1.2, -11, 9, 2, 5, 'body'), (-0.7, 0.7, -2, -1, 5, 18, 'tyre'), (-13, 13, -2, 0, 18, 19, 'tyre'),
         (-1.2, 1.2, -4, 0, 17, 18, 'tyre'), (-0.6, 0.6, -14, -10, 3, 11, 'body'), (-5, 5, -14, -13, 5, 9.5, 'tyre'),
         (-1, 1, -13, -10, 5, 8, 'tyre'), (-5, -4, 1, 4, 0, 2.5, 'tyre'), (4, 5, 1, 4, 0, 2.5, 'tyre'),
         (-0.8, 0.8, 8, 10, 0, 3, 'tyre'), (-4, 4, -2, 6, 4, 5, 'body'), (-2.5, 2.5, 6, 10, 3, 5, 'body')]
    return seat(b, r, -4, 5)


def air_balloon(r):
    b = [(-4, 4, -4, 4, 0, 4, 'tyre'), (-3.6, -3.1, -3.6, -3.1, 4, 14, 'dark'), (3.1, 3.6, -3.6, -3.1, 4, 14, 'dark'),
         (-3.6, -3.1, 3.1, 3.6, 4, 14, 'dark'), (3.1, 3.6, 3.1, 3.6, 4, 14, 'dark'),
         (-5, 5, -5, 5, 14, 17, 'body'), (-8, 8, -8, 8, 17, 23, 'body'), (-9.5, 9.5, -9.5, 9.5, 23, 28, 'body'),
         (-7, 7, -7, 7, 28, 32, 'body'), (-4, 4, -4, 4, 32, 35, 'body'),
         (-9.8, 9.8, -9.8, 9.8, 20, 22, 'suit'), (-7.4, 7.4, -7.4, 7.4, 29, 30.5, 'suit')]
    return seat(b, r, 0, 1.5, legs=False)


def air_jet(r):
    b = [(-2.5, 2.5, -14, 8, 3, 8, 'body'), (-1.5, 1.5, 8, 15, 3, 6, 'body'), (-13, 13, -11, -2, 4, 5.2, 'body'),
         (-7, 7, -15, -11, 5, 6.2, 'body'), (-0.6, 0.6, -15, -8, 8, 15, 'body'), (-6, -5, -15, -11, 5, 8, 'body'),
         (5, 6, -15, -11, 5, 8, 'body'), (-2, 2, -18, -14, 3, 7, 'tyre'), (-2.2, 2.2, 2, 3, 3, 5, 'dark')]
    return seat(b, r, -4, 7.5, legs=False)


def boat_speed(r):
    b = [(-6, 6, -13, 9, 0, 4, 'body'), (-4, 4, 9, 14, 1, 4, 'body'), (-2, 2, 14, 18, 1, 3, 'body'),
         (-7, -5, -11, 7, 4, 6, 'tyre'), (5, 7, -11, 7, 4, 6, 'tyre'), (-5, 5, -9, -5, 4, 7, 'body'),
         (-5, 5, 1, 2.5, 4, 9, 'dark'), (-3, 3, -17, -13, 0, 8, 'tyre')]
    return seat(b, r, -2, 4)


def boat_jetski(r):
    b = [(-3.5, 3.5, -12, 10, 0, 4, 'body'), (-2, 2, 10, 15, 1, 4, 'body'), (-3.2, 3.2, -10, 0, 4, 6, 'tyre'),
         (-2.5, 2.5, 2, 6, 4, 7, 'body'), (-4.5, 4.5, 3.5, 5, 7, 8.2, 'tyre'), (-0.6, 0.6, 3.5, 5, 6, 7, 'tyre'),
         (-4.5, -3.5, -11, -5, 0, 2.5, 'tyre'), (3.5, 4.5, -11, -5, 0, 2.5, 'tyre')]
    return seat(b, r, -5, 6)


def boat_airboat(r):
    b = [(-7, 7, -12, 12, 0, 3, 'body'), (-5, 5, 12, 16, 0, 2.5, 'body'), (-6, 6, -5, 1, 3, 5, 'tyre'),
         (-7, -6, -17, -13, 3, 16, 'tyre'), (6, 7, -17, -13, 3, 16, 'tyre'), (-7, 7, -17, -13, 15, 16.2, 'tyre'),
         (-6, 6, -17, -16, 4, 15, 'dark'), (-5.5, 5.5, -14, -13.5, 3.5, 14.5, 'tyre'),
         (-7, -5, -20, -17, 0, 9, 'body'), (5, 7, -20, -17, 0, 9, 'body')]
    return seat(b, r, 0, 4, legs=False)


def boat_canoe(r):
    b = [(-3.8, 3.8, -13, 13, 0, 3.5, 'body'), (-2, 2, 13, 17, 1, 5, 'body'), (-2, 2, -17, -13, 1, 5, 'body'),
         (-2.5, 2.5, -5, -3, 3.5, 5, 'tyre'), (-9, 9, 3.2, 4.2, 6, 7, 'tyre'),
         (-11, -8, 2.5, 5, 3, 9, 'acc'), (8, 11, 2.5, 5, 3, 9, 'acc')]
    return seat(b, r, -1, 2.5)


def boat_hover(r):
    b = [(-9, 9, -12, 12, 0, 3, 'tyre'), (-8, 8, -11, 11, 3, 6, 'body'), (-5, 5, 5, 9, 6, 8, 'body'),
         (-5, 5, 8.5, 9.5, 6, 9, 'dark'), (-4.5, -1.5, -14, -11, 6, 15, 'tyre'), (1.5, 4.5, -14, -11, 6, 15, 'tyre'),
         (-4, -2, -14.5, -14, 7, 14, 'dark'), (2, 4, -14.5, -14, 7, 14, 'dark'),
         (-1, 1, -8, -6, 6, 11, 'body'), (-6, 6, -12, -9, 6, 7, 'body')]
    return seat(b, r, -2, 6)


def boat_sail(r):
    b = [(-5, 5, -13, 10, 0, 4, 'body'), (-3, 3, 10, 15, 1, 4, 'body'), (-0.6, 0.6, -2, -1, 4, 28, 'tyre'),
         (-0.9, 0.9, -12, -2, 7, 8.5, 'tyre'), (-0.5, 0.5, -11, -3, 8.5, 25, 'suit'),
         (-0.5, 0.5, 0, 12, 4, 12, 'suit'), (-0.5, 0.5, -1, 0, 24, 28, 'acc')]
    return seat(b, r, -9, 4)


def boat_yacht(r):
    b = [(-8, 8, -15, 10, 0, 5, 'body'), (-5, 5, 10, 16, 1, 5, 'body'), (-2, 2, 16, 20, 2, 5, 'body'),
         (-6.5, 6.5, -9, 2, 5, 10, 'suit'), (-6.7, 6.7, -3, 2.5, 6.5, 8.5, 'dark'), (-5, 5, -7, 0, 10, 13, 'body'),
         (-0.5, 0.5, -4, -3, 13, 19, 'tyre'), (-3, 3, -4, -3, 17, 17.8, 'tyre'), (-8.3, 8.3, -15, 10, 3.5, 4.5, 'suit')]
    return seat(b, r, -12, 5)


def boat_cat(r):
    b = [(-8, -4.5, -13, 10, 0, 4, 'body'), (4.5, 8, -13, 10, 0, 4, 'body'), (-7, -5, 10, 15, 1, 4, 'body'),
         (5, 7, 10, 15, 1, 4, 'body'), (-8, 8, -8, 5, 4, 6, 'tyre'), (-5, 5, -4, 4, 6, 8, 'body'),
         (-0.6, 0.6, 3, 4, 8, 20, 'tyre'), (-0.5, 0.5, -4, 3, 19, 20.5, 'acc'), (-4, 4, 4, 5, 6, 8, 'dark')]
    return seat(b, r, -4, 6)


MODELS = [
    [car_kart, car_f1, car_buggy, car_bike, car_truck, car_rally, car_muscle, car_sports],
    [air_plane, air_jetpack, air_heli, air_glider, air_drone, air_gyro, air_balloon, air_jet],
    [boat_speed, boat_jetski, boat_airboat, boat_canoe, boat_hover, boat_sail, boat_yacht, boat_cat],
]
MAXSCALE = [[0.95, 0.9, 0.85, 0.9, 0.8, 0.85, 0.85, 0.85],
            [0.85, 0.9, 0.8, 0.7, 0.85, 0.85, 0.6, 0.8],
            [0.9, 0.9, 0.8, 0.85, 0.85, 0.7, 0.7, 0.8]]


# ---------------------------------------------------------------------- rendering
def outline(im):
    a = np.asarray(im).copy()
    op = a[..., 3] > 0
    grow = ndimage.binary_dilation(op, structure=np.array([[0, 1, 0], [1, 1, 1], [0, 1, 0]]))
    a[grow & ~op] = DARK + (255,)
    return Image.fromarray(a, 'RGBA')


def render_boxes(boxes, mats, yaw, elev, size, scale, base=0.80):
    big = size * 4
    im = Image.new('RGBA', (big, big), (0, 0, 0, 0))
    dr = ImageDraw.Draw(im)
    cy, sy = math.cos(yaw), math.sin(yaw)
    ce, se = math.cos(elev), math.sin(elev)

    def view(p):
        x, y, z = p
        xr = x * cy - y * sy
        yr = x * sy + y * cy
        return xr, -z * ce + yr * se, yr * ce + z * se

    faces = []
    for (x0, x1, y0, y1, z0, z1, mat) in boxes:
        quads = {
            'top': [(x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)],
            'xm': [(x0, y0, z0), (x0, y1, z0), (x0, y1, z1), (x0, y0, z1)],
            'xp': [(x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1)],
            'ym': [(x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1)],
            'yp': [(x0, y1, z0), (x1, y1, z0), (x1, y1, z1), (x0, y1, z1)],
        }
        normals = {'top': (0, 0, 1), 'xm': (-1, 0, 0), 'xp': (1, 0, 0), 'ym': (0, -1, 0), 'yp': (0, 1, 0)}
        for k, q in quads.items():
            if view(normals[k])[2] >= 0:
                continue
            shade = 0 if k == 'top' else (1 if k in ('ym', 'yp') else 2)
            pts = [view(p) for p in q]
            d = sum(p[2] for p in pts) / 4
            faces.append((d, [(big / 2 + p[0] * scale * 4, big * base + p[1] * scale * 4) for p in pts],
                          mats[mat][shade]))
    faces.sort(key=lambda f: -f[0])
    for _, pts, col in faces:
        dr.polygon(pts, fill=tuple(col) + (255,))
    return outline(im.resize((size, size), Image.NEAREST))


def bbox_ok(im, m=1):
    a = np.asarray(im)[..., 3] > 0
    ys, xs = np.where(a)
    if not len(xs):
        return True
    return xs.min() >= m and ys.min() >= m and xs.max() <= im.width - 1 - m and ys.max() <= im.height - 1 - m


def fit_scale(boxes, mats, views, size, smax, base=0.80, elev=0.42):
    s = smax
    while s > 0.2:
        if all(bbox_ok(render_boxes(boxes, mats, y, elev, size, s, base)) for y in views):
            return s
        s -= 0.03
    return s


def limit_colours(im, n=15):
    """Quantises the opaque pixels to n colours when there are more (a CI4 sheet has 15 + transparent)."""
    a = np.asarray(im).copy()
    op = a[..., 3] > 0
    cols = {tuple(c) for c in a[op][:, :3]}
    if len(cols) <= n:
        return im, len(cols)
    rgb = Image.fromarray(np.where(op[..., None], a[..., :3], 0).astype(np.uint8), 'RGB')
    q = rgb.quantize(colors=n, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE).convert('RGB')
    qa = np.asarray(q)
    a[op, :3] = qa[op]
    return Image.fromarray(a, 'RGBA'), len({tuple(c) for c in a[op][:, :3]})


def make_vehicle_sheet(out, cat, r):
    boxes = MODELS[cat][r](r)
    mats = mats_of(r)
    yaws = [math.radians(a) for a in VIEW_DEG]
    s = fit_scale(boxes, mats, yaws, VS, MAXSCALE[cat][r] * 1.35)
    at = Image.new('RGBA', (VS * 4, VS), (0, 0, 0, 0))
    for k, yaw in enumerate(yaws):
        v = render_boxes(boxes, mats, yaw, 0.42, VS, s)
        at.paste(v, (k * VS, 0), v)
    at, n = limit_colours(at)
    at.save(os.path.join(out, f'veh{cat}_{r}.png'))
    return s, n


def make_portraits(out):
    """Head and shoulders of each rider, front view: 32 x 32, two per 64 x 32 sheet."""
    for pair in range(4):
        sheet = Image.new('RGBA', (64, 32), (0, 0, 0, 0))
        for k in range(2):
            r = pair * 2 + k
            boxes = [b for b in rider(r, 0, 0, legs=False)]
            mats = mats_of(r)
            smax = 2.6
            s = smax
            while s > 0.5:
                im = render_boxes(boxes, mats, math.pi, 0.12, 32, s, base=0.80)
                if bbox_ok(im):
                    break
                s -= 0.05
            sheet.paste(im, (k * 32, 0), im)
        sheet.save(os.path.join(out, f'port{pair}.png'))


def make_all(out):
    info = []
    for cat in range(3):
        for r in range(8):
            s, n = make_vehicle_sheet(out, cat, r)
            info.append((cat, r, s, n))
    make_portraits(out)
    print('make_vehicles: scale ' + ' '.join(f'{c}{r}:{s:.2f}/{n}c' for c, r, s, n in info))


def header(f):
    """Names and stats for the game (track.h)."""
    f.write('#define NRACERS 8\n')
    f.write('static const u8 view_deg[4] = { ' + ', '.join(str(a) for a in VIEW_DEG) + ' };\n')
    f.write('static const char *const racer_name[8] = { ' + ', '.join(f'"{n}"' for n in RACERS) + ' };\n')
    f.write('static const char *const racer_kind[8] = { ' + ', '.join(f'"{n}"' for n in KINDS) + ' };\n')
    f.write('static const char *const veh_model_name[3][8] = {\n')
    for row in VEH_NAMES:
        f.write('  { ' + ', '.join(f'"{n}"' for n in row) + ' },\n')
    f.write('};\n')
    f.write('static const u32 racer_rgba[8] = { ' + ', '.join(f'0x{r:02X}{g:02X}{b:02X}FF' for r, g, b in TEAM) + ' };\n')
    f.write('static const struct { s8 top; float acc, turn; } racer_stat[8] = { ' +
            ', '.join(f'{{ {t}, {a}f, {u}f }}' for t, a, u in STATS) + ' };\n')
