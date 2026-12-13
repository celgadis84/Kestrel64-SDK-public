# Generates the demo 34 model (deterministic, committed): clips.glb, a skinned glTF with a
# three-joint chain (root, arm, hand; each one unit up the Y axis from its parent) and two
# animations that only rotate the arm about Z:
#   idle  1.0 s  arm angle 0 -> 40 deg -> 0
#   wave  0.5 s  arm angle 80 deg, hand angle 30 deg (constant)
# Regenerate with `python make_clips.py` (numpy only).
import json
import math
import os
import struct

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))


def quat_z(ang):
    return [0.0, 0.0, math.sin(ang / 2), math.cos(ang / 2)]


def box(y0, y1, hw):
    """Box from (-hw, y0, -hw) to (hw, y1, hw): 24 vertices, flat faces."""
    P, N, I = [], [], []
    faces = [((1, 0, 0), (0, 0, -1), (0, 1, 0)), ((-1, 0, 0), (0, 0, 1), (0, 1, 0)),
             ((0, 1, 0), (1, 0, 0), (0, 0, -1)), ((0, -1, 0), (1, 0, 0), (0, 0, 1)),
             ((0, 0, 1), (1, 0, 0), (0, 1, 0)), ((0, 0, -1), (-1, 0, 0), (0, 1, 0))]
    s = np.array([hw, (y1 - y0) / 2, hw])
    for n, u, v in faces:
        n, u, v = (np.array(x, float) for x in (n, u, v))
        b = len(P)
        for a, c in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
            P.append((n + a * u + c * v) * s + [0, (y0 + y1) / 2, 0])
            N.append(n)
        I += [b, b + 1, b + 2, b, b + 2, b + 3]
    return P, N, I


bin_ = bytearray()
views, accs = [], []


def acc(arr, typ, ctype, dt):
    global bin_
    arr = np.asarray(arr)
    bin_ += bytes((-len(bin_)) & 3)
    views.append({'buffer': 0, 'byteOffset': len(bin_), 'byteLength': arr.astype(dt).nbytes})
    bin_ += arr.astype(dt).tobytes()
    accs.append({'bufferView': len(views) - 1, 'componentType': ctype, 'count': len(arr), 'type': typ})
    return len(accs) - 1


P, N, I, J = [], [], [], []
for k in range(3):                                         # segment k hangs off joint k
    p, n, i = box(k, k + 1, 0.2)
    I += [x + len(P) for x in i]
    P += p; N += n; J += [[k, 0, 0, 0]] * len(p)
prim = {'attributes': {'POSITION': acc(P, 'VEC3', 5126, '<f4'), 'NORMAL': acc(N, 'VEC3', 5126, '<f4'),
                       'JOINTS_0': acc(J, 'VEC4', 5121, 'u1'),
                       'WEIGHTS_0': acc([[1, 0, 0, 0]] * len(P), 'VEC4', 5126, '<f4')},
        'indices': acc(I, 'SCALAR', 5123, '<u2'), 'material': 0}
ibm = acc([np.array([1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -k, 0, 1]) for k in range(3)], 'MAT4', 5126, '<f4')

# node 0 = rig (not a joint), 1..3 = root / arm / hand, 4 = skinned mesh
nodes = [{'name': 'rig', 'children': [1]},
         {'name': 'root', 'children': [2]},
         {'name': 'arm', 'translation': [0, 1, 0], 'children': [3]},
         {'name': 'hand', 'translation': [0, 1, 0]},
         {'name': 'body', 'mesh': 0, 'skin': 0}]


def anim(name, times, arm, hand):
    t = acc(times, 'SCALAR', 5126, '<f4')
    ra = acc([quat_z(math.radians(a)) for a in arm], 'VEC4', 5126, '<f4')
    rh = acc([quat_z(math.radians(a)) for a in hand], 'VEC4', 5126, '<f4')
    return {'name': name,
            'samplers': [{'input': t, 'output': ra, 'interpolation': 'LINEAR'},
                         {'input': t, 'output': rh, 'interpolation': 'LINEAR'}],
            'channels': [{'sampler': 0, 'target': {'node': 2, 'path': 'rotation'}},
                         {'sampler': 1, 'target': {'node': 3, 'path': 'rotation'}}]}


animations = [anim('idle', [0.0, 0.5, 1.0], [0, 40, 0], [0, 0, 0]),
              anim('wave', [0.0, 0.5], [80, 80], [30, 30])]
j = {'asset': {'version': '2.0', 'generator': 'kestrel64-sdk make_clips.py'},
     'scene': 0, 'scenes': [{'nodes': [0, 4]}], 'nodes': nodes,
     'meshes': [{'primitives': [prim]}],
     'materials': [{'pbrMetallicRoughness': {'baseColorFactor': [0.8, 0.5, 0.2, 1.0], 'metallicFactor': 0.0}}],
     'skins': [{'joints': [1, 2, 3], 'inverseBindMatrices': ibm}],
     'animations': animations, 'accessors': accs, 'bufferViews': views}
bin_ += bytes((-len(bin_)) & 3)
j['buffers'] = [{'byteLength': len(bin_)}]
js = json.dumps(j, separators=(',', ':')).encode()
js += b' ' * ((-len(js)) & 3)
out = struct.pack('<4sII', b'glTF', 2, 12 + 8 + len(js) + 8 + len(bin_))
out += struct.pack('<II', len(js), 0x4E4F534A) + js + struct.pack('<II', len(bin_), 0x004E4942) + bytes(bin_)
open(os.path.join(HERE, 'clips.glb'), 'wb').write(out)
