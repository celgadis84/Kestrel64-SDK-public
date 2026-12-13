# lowpoly_car_450.py: an own low-poly racing coupe in the N64 style, 350-450 triangles.
# Blender 3.x / 4.x / 5.x, Scripting tab -> Run Script.
# Axes: X forward (nose +X), Y left, Z up; metres; wheels standing on z = 0.
import math

import bpy
import bmesh

# ---- zones: material slot + flat colour ------------------------------------------------------
ZONES = [
    ('Carroceria', (0.85, 0.08, 0.07)),
    ('Cristal',    (0.06, 0.09, 0.16)),
    ('Detalle',    (0.07, 0.07, 0.08)),   # arch wells, floor, grille, tail panel, wing struts
    ('Neumatico',  (0.10, 0.10, 0.10)),
    ('Llanta',     (0.75, 0.76, 0.80)),
    ('Faro',       (0.98, 0.95, 0.78)),
    ('Piloto',     (1.00, 0.12, 0.05)),
]
BODY, GLASS, TRIM, TYRE, RIM, LIGHTF, LIGHTR = range(len(ZONES))

# ---- chassis: 12 cross sections along X ------------------------------------------------------
# Half section (left side, +Y), 5 points: p1 sill corner (y1, zb), p2 lower side (w, zs),
# p3 shoulder (w, zsh), p4 greenhouse / bonnet base (yg, zg), p5 roof / deck edge (yr, zr).
# zs = None marks a station inside a wheel arch: p1 and p2 rise to the arch line there, so the
# floor between both sides becomes the roof of a real well pushed into the body.
AXLE_R, AXLE_F, WHEEL_R, ARCH_R = -1.25, 1.30, 0.32, 0.42
ST = [
    # x      zb    y1    zs    w     zsh   yg    zg    yr    zr
    (-2.10, 0.28, 0.68, 0.36, 0.82, 0.80, 0.78, 0.84, 0.50, 0.86),   # tail
    (-1.70, 0.20, 0.76, 0.32, 0.90, 0.84, 0.84, 0.90, 0.55, 0.93),   # rear arch, back edge
    (-1.40, 0.20, 0.62, None, 0.92, 0.86, 0.84, 0.90, 0.56, 0.94),   # rear well
    (-1.10, 0.20, 0.62, None, 0.92, 0.86, 0.82, 0.90, 0.57, 0.95),   # rear well
    (-0.80, 0.20, 0.78, 0.32, 0.90, 0.86, 0.80, 0.90, 0.58, 0.97),   # arch front edge, rear screen base
    (-0.35, 0.19, 0.80, 0.33, 0.90, 0.86, 0.79, 0.90, 0.60, 1.20),   # roof, rear
    (0.25,  0.19, 0.80, 0.33, 0.90, 0.85, 0.79, 0.89, 0.60, 1.20),   # roof, front
    (0.85,  0.19, 0.80, 0.32, 0.91, 0.81, 0.80, 0.86, 0.48, 0.88),   # windscreen base, arch back edge
    (1.15,  0.20, 0.64, None, 0.93, 0.79, 0.82, 0.83, 0.46, 0.84),   # front well
    (1.45,  0.20, 0.64, None, 0.92, 0.77, 0.81, 0.79, 0.46, 0.79),   # front well
    (1.75,  0.20, 0.76, 0.31, 0.89, 0.70, 0.77, 0.72, 0.44, 0.71),   # arch front edge, lamp line
    (2.15,  0.24, 0.62, 0.28, 0.72, 0.50, 0.64, 0.52, 0.38, 0.53),   # nose
]
NR = 10   # ring vertices: p1..p5 left, p5..p1 right


def arch_z(x):
    for ax in (AXLE_R, AXLE_F):
        dx = abs(x - ax)
        if dx < ARCH_R:
            return WHEEL_R + math.sqrt(ARCH_R ** 2 - dx ** 2)
    return None


def ring(s):
    x, zb, y1, zs, w, zsh, yg, zg, yr, zr = s
    if zs is None:
        a = arch_z(x)
        p1, p2 = (y1, a), (w, a)
    else:
        p1, p2 = (y1, zb), (w, zs)
    half = [p1, p2, (w, zsh), (yg, zg), (yr, zr)]
    return [(x, y, z) for (y, z) in half] + [(x, -y, z) for (y, z) in reversed(half)]


def zone(k, x0, x1):
    """Zone of loft face k between stations x0 -> x1."""
    if k == NR - 1:
        return TRIM                                     # floor / well roof
    e = min(k, NR - 2 - k)                              # 0 sill, 1 side, 2 shoulder, 3 glass side, 4 top
    inside = lambda a, b: a - 1e-4 <= x0 and x1 <= b + 1e-4
    if e == 0 and (arch_z(x0) and arch_z(x1)):
        return TRIM                                     # well side
    if e == 3:
        if inside(-0.80, 0.85):
            return GLASS                                # side windows
        if inside(1.75, 2.15):
            return LIGHTF                               # headlamps on the wing tops
    if e == 4 and (inside(-0.80, -0.35) or inside(0.25, 0.85)):
        return GLASS                                    # rear screen, windscreen
    return BODY


def box(bm, lo, hi, z, skip=None):
    """Solid box; skip = a face left out where it is buried in the body ('-x', '-z', ...)."""
    v = {}
    for i, x in enumerate((lo[0], hi[0])):
        for j, y in enumerate((lo[1], hi[1])):
            for k, zz in enumerate((lo[2], hi[2])):
                v[i, j, k] = bm.verts.new((x, y, zz))
    faces = {
        '-x': (v[0, 0, 0], v[0, 0, 1], v[0, 1, 1], v[0, 1, 0]),
        '+x': (v[1, 0, 0], v[1, 1, 0], v[1, 1, 1], v[1, 0, 1]),
        '-y': (v[0, 0, 0], v[1, 0, 0], v[1, 0, 1], v[0, 0, 1]),
        '+y': (v[0, 1, 0], v[0, 1, 1], v[1, 1, 1], v[1, 1, 0]),
        '-z': (v[0, 0, 0], v[0, 1, 0], v[1, 1, 0], v[1, 0, 0]),
        '+z': (v[0, 0, 1], v[1, 0, 1], v[1, 1, 1], v[0, 1, 1]),
    }
    out = []
    for name, q in faces.items():
        if name != skip:
            f = bm.faces.new(q)
            f.material_index = z
            out.append(f)
    return out


def wheel(bm, cx, cy, r, width, sides=8):
    """Closed cylinder along Y: tyre band + both caps, the outer cap in rim colour."""
    a, b = [], []
    for i in range(sides):
        t = 2 * math.pi * (i + 0.5) / sides
        x, z = cx + r * math.cos(t), r + r * math.sin(t)
        a.append(bm.verts.new((x, cy - width / 2, z)))
        b.append(bm.verts.new((x, cy + width / 2, z)))
    out = []
    for i in range(sides):
        f = bm.faces.new((a[i], a[(i + 1) % sides], b[(i + 1) % sides], b[i]))
        f.material_index = TYRE
        out.append(f)
    ca, cb = bm.faces.new(a), bm.faces.new(list(reversed(b)))
    ca.material_index = RIM if cy < 0 else TYRE
    cb.material_index = RIM if cy > 0 else TYRE
    return out + [ca, cb]


def build():
    bm = bmesh.new()

    # chassis + cabin: one closed loft (wells included)
    rings = [[bm.verts.new(p) for p in ring(s)] for s in ST]
    for i in range(len(ST) - 1):
        r0, r1 = rings[i], rings[i + 1]
        for k in range(NR):
            f = bm.faces.new((r0[k], r0[(k + 1) % NR], r1[(k + 1) % NR], r1[k]))
            f.material_index = zone(k, ST[i][0], ST[i + 1][0])
    tail = bm.faces.new(rings[0])
    nose = bm.faces.new(rings[-1])
    bmesh.ops.recalc_face_normals(bm, faces=list(bm.faces))

    # grille: nose face inset and pushed 8 cm into the body (body-colour frame around the mouth)
    bmesh.ops.inset_individual(bm, faces=[nose], thickness=0.05, depth=-0.08)
    nose.material_index = TRIM
    # tail: recessed black panel, two tail light blocks standing out of it
    bmesh.ops.inset_individual(bm, faces=[tail], thickness=0.04, depth=-0.05)
    tail.material_index = TRIM
    for s in (-1, 1):
        box(bm, (-2.19, s * 0.52 - 0.20, 0.60), (-2.10, s * 0.52 + 0.20, 0.76), LIGHTR, skip='+x')

    # rear wing: thick blade on two struts anchored in the deck
    box(bm, (-2.05, -0.82, 1.10), (-1.72, 0.82, 1.16), BODY)
    for s in (-1, 1):
        box(bm, (-1.92, s * 0.55 - 0.03, 0.88), (-1.84, s * 0.55 + 0.03, 1.10), TRIM, skip='-z')

    # wheels: 8 sides, both caps
    for ax in (AXLE_R, AXLE_F):
        for s in (-1, 1):
            wheel(bm, ax, s * 0.79, WHEEL_R, 0.24)

    bmesh.ops.recalc_face_normals(bm, faces=list(bm.faces))
    return bm


def main():
    # clean scene
    if bpy.context.object and bpy.context.object.mode != 'OBJECT':
        bpy.ops.object.mode_set(mode='OBJECT')
    bpy.ops.object.select_all(action='SELECT')
    bpy.ops.object.delete()
    for me in [m for m in bpy.data.meshes if m.users == 0]:
        bpy.data.meshes.remove(me)

    me = bpy.data.meshes.new('CocheN64')
    bm = build()
    bm.to_mesh(me)
    bm.free()

    # materials: flat colours, no PBR look
    for name, rgb in ZONES:
        m = bpy.data.materials.get('n64_' + name) or bpy.data.materials.new('n64_' + name)
        m.diffuse_color = (*rgb, 1.0)
        m.use_nodes = True
        bsdf = m.node_tree.nodes.get('Principled BSDF')
        if bsdf:
            bsdf.inputs['Base Color'].default_value = (*rgb, 1.0)
            bsdf.inputs['Roughness'].default_value = 1.0
            bsdf.inputs['Metallic'].default_value = 0.0
        me.materials.append(m)

    # flat shading + vertex colours per zone (for engines that read colours, not materials)
    col = me.color_attributes.new('Col', 'BYTE_COLOR', 'CORNER')
    for p in me.polygons:
        p.use_smooth = False
        for li in p.loop_indices:
            col.data[li].color = (*ZONES[p.material_index][1], 1.0)

    ob = bpy.data.objects.new('CocheN64', me)
    bpy.context.scene.collection.objects.link(ob)
    bpy.context.view_layer.objects.active = ob
    ob.select_set(True)
    bpy.ops.object.transform_apply(location=False, rotation=True, scale=True)

    per = {}
    for p in me.polygons:
        per[ZONES[p.material_index][0]] = per.get(ZONES[p.material_index][0], 0) + len(p.vertices) - 2
    print('CocheN64: %d triangles %s' % (sum(per.values()), per))


main()
