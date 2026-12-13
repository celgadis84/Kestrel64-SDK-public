#!/usr/bin/env python3
"""k64blend — read meshes out of an uncompressed Blender 2.8-3.4 .blend file (no Blender needed).

    k64blend.py list  scene.blend                 objects: name, type, mesh, materials, polys
    k64blend.py json  scene.blend out.json        every mesh object in world space

The .blend format is self-describing: a header, then file blocks (code, size, old address,
SDNA struct index, count, payload), and a DNA1 block holding the struct catalogue (names,
types, type sizes, struct field lists). Fields are located by name through the catalogue, so
the reader does not hard-code struct layouts. Only the legacy mesh arrays (MVert, MPoly,
MLoop, MLoopUV, MLoopCol) are read: Blender 3.5+ stores positions as generic attributes and is
not supported (save from 3.0-3.4, or export glTF from Blender instead).

JSON output: {"objects": [{"name", "matrix" (4x4 world, row-major, column vectors),
"materials": [names], "verts": [[x,y,z] world], "polys": [{"mat": i, "loops": [
{"v": vertex index, "uv": [u,v] | null, "col": [r,g,b,a] | null}]}]}]}.
"""
import json, re, struct, sys


class Blend:
    def __init__(self, path):
        d = open(path, 'rb').read()
        if d[:7] != b'BLENDER':
            sys.exit(f'{path}: not an uncompressed .blend (gzip/zstd: re-save without compression)')
        self.ptr = 8 if d[7:8] == b'-' else 4
        self.e = '<' if d[8:9] == b'v' else '>'
        self.version = int(d[9:12])
        self.d = d
        self.blocks = []
        self.by_addr = {}
        o = 12
        hdr = struct.Struct(self.e + '4sI' + ('Q' if self.ptr == 8 else 'I') + 'II')
        while o + hdr.size <= len(d):
            code, size, addr, sdna, count = hdr.unpack_from(d, o)
            o += hdr.size
            b = (code.rstrip(b'\0').decode('latin1'), o, size, addr, sdna, count)
            self.blocks.append(b)
            if addr:
                self.by_addr[addr] = b
            if code == b'DNA1':
                self._dna(o)
            if code == b'ENDB':
                break
            o += size

    def _dna(self, o):
        d, e = self.d, self.e

        def al(x):
            return (x + 3) & ~3

        assert d[o:o + 8] == b'SDNANAME'
        o += 8
        n, = struct.unpack_from(e + 'I', d, o); o += 4
        names = []
        for _ in range(n):
            z = d.index(b'\0', o); names.append(d[o:z].decode('latin1')); o = z + 1
        o = al(o); assert d[o:o + 4] == b'TYPE'; o += 4
        n, = struct.unpack_from(e + 'I', d, o); o += 4
        types = []
        for _ in range(n):
            z = d.index(b'\0', o); types.append(d[o:z].decode('latin1')); o = z + 1
        o = al(o); assert d[o:o + 4] == b'TLEN'; o += 4
        tlen = list(struct.unpack_from(e + '%dH' % n, d, o)); o += 2 * n
        o = al(o); assert d[o:o + 4] == b'STRC'; o += 4
        n, = struct.unpack_from(e + 'I', d, o); o += 4
        self.structs = []           # [(type name, {field: (offset, type, name, size)})]
        self.struct_of = {}
        for _ in range(n):
            t, nf = struct.unpack_from(e + 'HH', d, o); o += 4
            fields, off = {}, 0
            for _ in range(nf):
                ft, fn = struct.unpack_from(e + 'HH', d, o); o += 4
                name = names[fn]
                if name.startswith('*') or name.startswith('(*'):
                    sz = self.ptr
                else:
                    sz = tlen[ft]
                arr = 1
                for m in re.findall(r'\[(\d+)\]', name):
                    arr *= int(m)
                base = re.sub(r'\[.*', '', name).lstrip('*').strip('()*')
                fields[base] = (off, types[ft], name, sz * arr)
                off += sz * arr
            self.struct_of[types[t]] = len(self.structs)
            self.structs.append((types[t], fields))
        self.tlen = dict(zip(types, tlen))

    # -- field access -------------------------------------------------------------------
    def field(self, stype, base, name):
        return self.structs[self.struct_of[stype]][1][name]

    def get(self, stype, base, name):
        off, ftype, fname, size = self.field(stype, base, name)
        o = base + off
        e = self.e
        if '*' in fname:
            return struct.unpack_from(e + ('Q' if self.ptr == 8 else 'I'), self.d, o)[0]
        if ftype == 'char' and '[' in fname:
            raw = self.d[o:o + size]
            return raw[:raw.index(b'\0')].decode('utf-8', 'replace') if b'\0' in raw else raw.decode('utf-8', 'replace')
        fmt = {'float': 'f', 'double': 'd', 'int': 'i', 'short': 'h', 'char': 'b', 'uchar': 'B',
               'ushort': 'H', 'uint': 'I', 'int64_t': 'q', 'uint64_t': 'Q'}[ftype]
        cnt = size // struct.calcsize(fmt)
        v = struct.unpack_from(e + fmt * cnt, self.d, o)
        return v if cnt > 1 else v[0]

    def block_at(self, addr):
        return self.by_addr.get(addr)

    def ptr_array(self, addr, n):
        b = self.block_at(addr)
        if not b or not n:
            return []
        return list(struct.unpack_from(self.e + ('Q' if self.ptr == 8 else 'I') * n, self.d, b[1]))

    def name_of(self, addr):
        """ID name (without the 2-letter type prefix) of the datablock at addr."""
        b = self.block_at(addr)
        if not b:
            return None
        off = self.field('ID', 0, 'name')[0]
        raw = self.d[b[1] + off:b[1] + off + 66]
        return raw[2:raw.index(b'\0')].decode('utf-8', 'replace')

    def structs_of(self, code, stype):
        si = self.struct_of[stype]
        for b in self.blocks:
            if b[0] == code and b[4] == si:
                yield b


def mesh_data(bl, maddr):
    b = bl.block_at(maddr)
    m = b[1]
    g = lambda f: bl.get('Mesh', m, f)
    nv, np_, nl = g('totvert'), g('totpoly'), g('totloop')
    sv, sp, slp = bl.tlen['MVert'], bl.tlen['MPoly'], bl.tlen['MLoop']
    vb, pb, lb = bl.block_at(g('mvert')), bl.block_at(g('mpoly')), bl.block_at(g('mloop'))
    verts = [list(bl.get('MVert', vb[1] + i * sv, 'co')) for i in range(nv)]
    # Blender < 3.1 stores the vertex normal as short[3] (unit = 32767)
    hasno = 'no' in bl.structs[bl.struct_of['MVert']][1]
    norms = [[c / 32767.0 for c in bl.get('MVert', vb[1] + i * sv, 'no')] for i in range(nv)] if hasno else None
    uvb = bl.block_at(g('mloopuv'))
    colb = bl.block_at(g('mloopcol'))
    loops = []
    for i in range(nl):
        v = bl.get('MLoop', lb[1] + i * slp, 'v')
        uv = list(bl.get('MLoopUV', uvb[1] + i * bl.tlen['MLoopUV'], 'uv')) if uvb else None
        col = None
        if colb:
            o = colb[1] + i * bl.tlen['MLoopCol']
            col = [bl.get('MLoopCol', o, c) for c in 'rgba']
        loops.append({'v': v, 'uv': uv, 'col': col})
    polys = []
    for i in range(np_):
        o = pb[1] + i * sp
        ls, tl, mat = bl.get('MPoly', o, 'loopstart'), bl.get('MPoly', o, 'totloop'), bl.get('MPoly', o, 'mat_nr')
        polys.append({'mat': mat, 'loops': loops[ls:ls + tl]})
    mats = [bl.name_of(a) for a in bl.ptr_array(g('mat'), g('totcol'))]
    return verts, polys, mats, bl.name_of(maddr), norms


def objects(bl):
    out = []
    for b in bl.structs_of('OB', 'Object'):
        o = b[1]
        name = bl.name_of(b[3])
        typ = bl.get('Object', o, 'type')
        data = bl.get('Object', o, 'data')
        mat = bl.get('Object', o, 'obmat')
        M = [[mat[c * 4 + r] for c in range(4)] for r in range(4)]   # obmat[col][row] -> M[row][col]
        rec = {'name': name, 'type': typ, 'matrix': M, 'data': data}
        if typ == 1 and bl.block_at(data):
            verts, polys, mats, mname, norms = mesh_data(bl, data)
            # object-level material slots override mesh ones where linked to the object
            omats = [bl.name_of(a) for a in bl.ptr_array(bl.get('Object', o, 'mat'), bl.get('Object', o, 'totcol'))]
            mats = [om or mm for om, mm in zip(omats + [None] * len(mats), mats)] if omats else mats
            rec.update(mesh=mname, materials=mats,
                       verts=[[sum(M[r][k] * (v + [1.0])[k] for k in range(4)) for r in range(3)] for v in verts],
                       polys=polys)
            if norms:
                # world normals: inverse transpose of the 3x3 part (cofactor matrix, scale ignored)
                a = [r[:3] for r in M[:3]]
                cof = [[a[(r + 1) % 3][(c + 1) % 3] * a[(r + 2) % 3][(c + 2) % 3] -
                        a[(r + 1) % 3][(c + 2) % 3] * a[(r + 2) % 3][(c + 1) % 3] for c in range(3)] for r in range(3)]
                wn = []
                for n in norms:
                    w = [sum(cof[r][k] * n[k] for k in range(3)) for r in range(3)]
                    ln = sum(x * x for x in w) ** 0.5 or 1.0
                    wn.append([x / ln for x in w])
                rec['vnorms'] = wn
        out.append(rec)
    return out


def main():
    if len(sys.argv) < 3 or sys.argv[1] not in ('list', 'json'):
        sys.exit(__doc__)
    bl = Blend(sys.argv[2])
    obs = objects(bl)
    if sys.argv[1] == 'list':
        print(f'blender {bl.version}, {len(obs)} objects')
        for r in obs:
            print('%-48s type %2d  %-24s polys %5d  mats %s' % (r['name'], r['type'], r.get('mesh', ''),
                                                              len(r.get('polys', [])), r.get('materials', '')))
    else:
        meshes = [{k: r[k] for k in ('name', 'matrix', 'materials', 'verts', 'polys')} for r in obs if 'verts' in r]
        json.dump({'objects': meshes}, open(sys.argv[3], 'w'))
        print(f'{len(meshes)} mesh objects -> {sys.argv[3]}')


if __name__ == '__main__':
    main()
