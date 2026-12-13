# Generates the demo 40 model (deterministic, committed): materials.glb, four quads in a row
# facing +Z, three materials plus one more flat colour:
#   quad 0  "Quadrants"  textured, 32x32: top-left red, top-right green, bottom-left blue,
#                        bottom-right yellow (baked rgba16)
#   quad 1  "Big"        textured, 256x256 (far over TMEM as CI8: the baker downscales it),
#                        left half orange, right half purple (baked ci8)
#   quad 2  "Green"      flat, base colour factor (0, 1, 0)
#   quad 3  "Red"        flat, base colour factor (1, 0, 0): same batch as "Green" (the colour
#                        lives in the vertex colours)
# So the baked model has three batches: flat, rgba16 texture, ci8 texture.
import io
import json
import os
import struct

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
QW, GAP = 1.8, 0.2                    # quad size / gap: total width 4 * 1.8 + 3 * 0.2 = 7.8


def png(im):
    b = io.BytesIO()
    im.save(b, 'PNG')
    return b.getvalue()


def quadrants_png():
    im = Image.new('RGB', (32, 32))
    px = im.load()
    for y in range(32):
        for x in range(32):
            px[x, y] = ((255, 0, 0) if x < 16 else (0, 255, 0)) if y < 16 else ((0, 0, 255) if x < 16 else (255, 255, 0))
    return png(im)


def big_png():
    im = Image.new('RGB', (256, 256))
    px = im.load()
    for y in range(256):
        for x in range(256):
            px[x, y] = (255, 128, 0) if x < 128 else (128, 0, 255)
    return png(im)


class Writer:
    def __init__(self):
        self.bin = bytearray()
        self.j = {'asset': {'version': '2.0', 'generator': 'kestrel64-sdk make_materials.py'},
                  'scene': 0, 'scenes': [{'nodes': []}], 'nodes': [], 'meshes': [],
                  'materials': [], 'accessors': [], 'bufferViews': [], 'buffers': [],
                  'textures': [], 'images': [], 'samplers': [{}]}

    def view(self, data):
        self.bin += bytes((-len(self.bin)) & 3)
        self.j['bufferViews'].append({'buffer': 0, 'byteOffset': len(self.bin), 'byteLength': len(data)})
        self.bin += data
        return len(self.j['bufferViews']) - 1

    def acc(self, arr, typ, ctype=5126):
        arr = np.asarray(arr)
        a = {'bufferView': self.view(arr.astype('<f4' if ctype == 5126 else '<u2').tobytes()),
             'componentType': ctype, 'count': len(arr), 'type': typ}
        if typ == 'VEC3':
            a['min'] = arr.min(0).tolist(); a['max'] = arr.max(0).tolist()
        self.j['accessors'].append(a)
        return len(self.j['accessors']) - 1

    def material(self, name, color=None, data=None):
        pbr = {'metallicFactor': 0.0}
        if data is not None:
            self.j['images'].append({'bufferView': self.view(data), 'mimeType': 'image/png'})
            self.j['textures'].append({'source': len(self.j['images']) - 1, 'sampler': 0})
            pbr['baseColorTexture'] = {'index': len(self.j['textures']) - 1}
        else:
            pbr['baseColorFactor'] = list(color) + [1.0]
        self.j['materials'].append({'name': name, 'pbrMetallicRoughness': pbr})
        return len(self.j['materials']) - 1

    def quad(self, x0, mat):
        x1, y0, y1 = x0 + QW, -QW / 2, QW / 2
        P = [(x0, y0, 0), (x1, y0, 0), (x1, y1, 0), (x0, y1, 0)]
        T = [(0, 1), (1, 1), (1, 0), (0, 0)]                 # glTF: v grows downwards
        attr = {'POSITION': self.acc(P, 'VEC3'), 'NORMAL': self.acc([(0, 0, 1)] * 4, 'VEC3'),
                'TEXCOORD_0': self.acc(T, 'VEC2')}
        prim = {'attributes': attr, 'indices': self.acc([0, 1, 2, 0, 2, 3], 'SCALAR', 5123), 'material': mat}
        self.j['meshes'].append({'primitives': [prim]})
        self.j['nodes'].append({'mesh': len(self.j['meshes']) - 1})
        self.j['scenes'][0]['nodes'].append(len(self.j['nodes']) - 1)

    def save(self, path):
        self.j['buffers'] = [{'byteLength': len(self.bin)}]
        js = json.dumps(self.j, separators=(',', ':')).encode()
        js += b' ' * ((-len(js)) & 3)
        bn = bytes(self.bin) + bytes((-len(self.bin)) & 3)
        with open(path, 'wb') as f:
            f.write(struct.pack('<4sII', b'glTF', 2, 12 + 8 + len(js) + 8 + len(bn)))
            f.write(struct.pack('<II', len(js), 0x4E4F534A) + js)
            f.write(struct.pack('<II', len(bn), 0x004E4942) + bn)


w = Writer()
m_quad = w.material('Quadrants', data=quadrants_png())
m_big = w.material('Big', data=big_png())
m_grn = w.material('Green', color=(0, 1, 0))
m_red = w.material('Red', color=(1, 0, 0))
x = -(4 * QW + 3 * GAP) / 2
for mat in (m_quad, m_big, m_grn, m_red):
    w.quad(x, mat)
    x += QW + GAP
w.save(os.path.join(HERE, 'materials.glb'))
print('materials.glb written')
