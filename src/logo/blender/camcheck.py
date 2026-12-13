# kestrel64-sdk — boot logo: checks the camera track against the set (no clipping into rock).
#
#   blender -b -P camcheck.py -- assets/
#
# Prints the frames whose eye (or the segment eye -> at) comes closer than NEAR_OK to the set,
# with the nearest distance. Coordinates: the track is glTF (x, y, z) = Blender (x, -z, y).
import json
import os
import sys

import bpy
from mathutils import Vector
from mathutils.bvhtree import BVHTree

NEAR_OK = 0.35


def main():
    d = sys.argv[sys.argv.index('--') + 1]
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=os.path.join(d, 'set.glb'))
    dg = bpy.context.evaluated_depsgraph_get()
    trees = [BVHTree.FromObject(o, dg) for o in bpy.context.scene.objects if o.type == 'MESH']
    tr = json.load(open(os.path.join(d, 'track.json')))
    bad = []
    for i, f in enumerate(tr['frames']):
        e = Vector((f['e'][0], -f['e'][2], f['e'][1]))
        a = Vector((f['a'][0], -f['a'][2], f['a'][1]))
        dist = min(t.find_nearest(e)[3] for t in trees)
        # line of sight eye -> look-at point (the subject hidden behind rock)
        dv = a - e
        hit = None
        for t in trees:
            h = t.ray_cast(e, dv.normalized(), dv.length - 0.3)
            if h[0] is not None:
                hit = h[3]
        if dist < NEAR_OK or hit is not None:
            bad.append((i, dist, hit))
    for i, dist, hit in bad:
        print('camcheck: frame %d t %.2f near %.2f%s' % (i, i / tr['fps'], dist,
              '' if hit is None else ' blocked at %.2f' % hit))
    print('camcheck: %d/%d frames bad' % (len(bad), len(tr['frames'])))


main()
