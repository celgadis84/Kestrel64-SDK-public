#!/usr/bin/env python3
"""Demo 108 art: hero / golem / mobs frames, sheet manifests and the parallax layers, all procedural
(demos/common/sprgen.py, sprchars.py, sprback.py). The PNGs next to this script are committed;
rerun this to regenerate them:  python gen.py"""
import json, os, sys
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', '..', 'common'))
import sprchars as C
import sprback as B
from sprgen import save_png


def sheet(name, frames, **extra):
    d = os.path.join(HERE, name)
    os.makedirs(d, exist_ok=True)
    files = []
    for fname, img in frames:
        save_png(os.path.join(d, fname + '.png'), img)
        files.append(name + '/' + fname + '.png')
    man = dict(frames=files, colors=255, trim=True, pitch='auto', mirror='h')
    man.update(extra)
    json.dump(man, open(os.path.join(HERE, name + '.json'), 'w'), indent=1)
    print(name, len(files), 'frames')


def main():
    hero = []
    hero += [('idle%d' % i, C.hero_frame('idle', i, 6)) for i in range(6)]
    hero += [('run%d' % i, C.hero_frame('run', i, 8)) for i in range(8)]
    hero += [('jump%d' % i, C.hero_frame('jump', i, 3)) for i in range(3)]
    hero += [('hurt%d' % i, C.hero_frame('hurt', i, 2)) for i in range(2)]
    sheet('hero', hero, swaps=[dict(name='red', hue=150, sat=1.1, only_hue=[190, 250]),
                               dict(name='green', hue=-95, sat=1.0, only_hue=[190, 250])])
    sheet('golem', [('walk%d' % i, C.golem_frame(i, 8)) for i in range(8)],
          swaps=[dict(name='lava', hue=165, sat=2.2, val=1.05, only_hue=[200, 290], min_sat=0.05)])
    mobs = [('slime%d' % i, C.slime_frame(i, 6)) for i in range(6)]
    mobs += [('bug%d' % i, C.beetle_frame(i, 4)) for i in range(4)]
    mobs += [('coin%d' % i, C.coin_frame(i, 8)) for i in range(8)]
    sheet('mobs', mobs)
    d = os.path.join(HERE, 'back')
    os.makedirs(d, exist_ok=True)
    for k, v in B.layers().items():
        save_png(os.path.join(d, k + '.png'), v)
        print('layer', k, v.shape)


if __name__ == '__main__':
    main()
