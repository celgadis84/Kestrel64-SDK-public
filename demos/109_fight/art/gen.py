#!/usr/bin/env python3
"""Demo 109 art and move data: two fighters (frames, sheet manifests, fighter JSON), sparks / dust
and the stage layers, all procedural (demos/common/sprfight.py). The files next to this script are
committed; rerun this to regenerate them:  python gen.py [kiro|bront|fx|stage ...]"""
import os, sys
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', '..', 'common'))
import sprfight as F
from sprgen import save_png


def main():
    what = sys.argv[1:] or ['kiro', 'bront', 'fx', 'stage']
    for nm in ('kiro', 'bront'):
        if nm in what:
            F.build_fighter(nm, HERE)
    if 'fx' in what:
        F.build_fx(HERE)
    if 'stage' in what:
        d = os.path.join(HERE, 'stage')
        os.makedirs(d, exist_ok=True)
        for k, v in F.stage_layers().items():
            save_png(os.path.join(d, k + '.png'), v)
        print('stage 4 layers')


if __name__ == '__main__':
    main()
