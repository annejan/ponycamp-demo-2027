# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: MIT
"""The pony field at night, built in Blender by code: terrain, pond, tents,
caravan, trees, lights. bake.py lights it with Cycles and writes the badge's
data; `preview.py` renders it as a picture.

Axes: Blender's (x right, y north, z up), in metres, the fire at 0, 0. The
demo has y up and z north: (x, y, z) here is (x, z, y) there.

Two groups of light, each rendered alone, added on the badge:
  night  the moon, the sky, the lanterns, the bulbs, the lamps in the tents
  fire   the camp fire
"""

import math
import random

import bpy
import bmesh
from mathutils import Matrix, Vector, noise

POND = (0.7, -4.6, 3.1, 1.75)  # centre x, y, radii
WATER_Z = -0.13
MOON_DIR = Vector((0.34, 1.0, 0.52)).normalized()  # towards the moon
FIRE_Z = 0.55

# The festoon: bulbs hang between these points (x, y, z)
FESTOON = [
    (-7.4, 3.2, 3.6), (-3.6, 2.6, 3.1), (0.2, 4.6, 3.5), (3.7, 3.0, 3.1), (7.2, 3.6, 3.7),
]
FESTOON2 = [(-3.6, 2.6, 3.1), (-4.7, -1.6, 2.7)]
FESTOON3 = [(3.7, 3.0, 3.1), (5.0, -1.2, 2.7)]
POLES = [(-3.6, 2.6, 3.1), (3.7, 3.0, 3.1), (0.2, 4.6, 3.5), (-4.7, -1.6, 2.7), (5.0, -1.2, 2.7)]
LANTERNS = [(-2.35, -2.5, 0.0), (3.9, -2.75, 0.0), (-1.9, 1.75, 0.0), (2.5, 1.9, 0.0)]
BULB_COLOURS = [(1.0, 0.55, 0.2), (1.0, 0.25, 0.3), (0.35, 1.0, 0.45), (0.3, 0.6, 1.0), (1.0, 0.8, 0.3)]

rng = random.Random(2027)


# ---------------------------------------------------------------- helpers

def coll(name):
    c = bpy.data.collections.get(name)
    if c is None:
        c = bpy.data.collections.new(name)
        bpy.context.scene.collection.children.link(c)
    return c


def link(obj, cname):
    for c in list(obj.users_collection):
        c.objects.unlink(obj)
    coll(cname).objects.link(obj)
    return obj


def mat(name, colour, rough=0.85, noise_amt=0.0, noise_scale=8.0, colour2=None, translucent=0.0, emit=0.0,
        stripes=None, stretch=(1, 1, 1), bump=0.0):
    """A material: a colour, mixed with a second one by noise, or in stripes."""
    m = bpy.data.materials.get(name)
    if m:
        return m
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    nt = m.node_tree
    nt.nodes.clear()
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
    bsdf.inputs["Roughness"].default_value = rough
    bsdf.inputs["Specular IOR Level"].default_value = 0.2
    col = colour + (1.0,)
    bsdf.inputs["Base Color"].default_value = col
    src = None
    if noise_amt > 0 or stripes:
        c2 = (colour2 or tuple(c * (1 - noise_amt) for c in colour)) + (1.0,)
        mix = nt.nodes.new("ShaderNodeMix")
        mix.data_type = "RGBA"
        mix.inputs["A"].default_value = col
        mix.inputs["B"].default_value = c2
        geo = nt.nodes.new("ShaderNodeAttribute")
        geo.attribute_name = "oc"
        mp = nt.nodes.new("ShaderNodeMapping")
        mp.inputs["Scale"].default_value = stretch
        nt.links.new(geo.outputs["Vector"], mp.inputs["Vector"])
        if stripes:
            w = nt.nodes.new("ShaderNodeTexWave")
            w.inputs["Scale"].default_value = stripes
            w.bands_direction = "X"
            nt.links.new(mp.outputs["Vector"], w.inputs["Vector"])
            ramp = nt.nodes.new("ShaderNodeValToRGB")
            ramp.color_ramp.elements[0].position = 0.48
            ramp.color_ramp.elements[1].position = 0.52
            nt.links.new(w.outputs["Fac"], ramp.inputs["Fac"])
            nt.links.new(ramp.outputs["Color"], mix.inputs["Factor"])
        else:
            n = nt.nodes.new("ShaderNodeTexNoise")
            n.inputs["Scale"].default_value = noise_scale
            n.inputs["Detail"].default_value = 6
            nt.links.new(mp.outputs["Vector"], n.inputs["Vector"])
            ramp = nt.nodes.new("ShaderNodeValToRGB")
            ramp.color_ramp.elements[0].position = 0.35
            ramp.color_ramp.elements[1].position = 0.65
            nt.links.new(n.outputs["Fac"], ramp.inputs["Fac"])
            nt.links.new(ramp.outputs["Color"], mix.inputs["Factor"])
            if bump:
                b = nt.nodes.new("ShaderNodeBump")
                b.inputs["Strength"].default_value = bump
                nt.links.new(n.outputs["Fac"], b.inputs["Height"])
                nt.links.new(b.outputs["Normal"], bsdf.inputs["Normal"])
        nt.links.new(mix.outputs["Result"], bsdf.inputs["Base Color"])
        src = mix.outputs["Result"]
    shader = bsdf.outputs[0]
    if translucent:
        tr = nt.nodes.new("ShaderNodeBsdfTranslucent")
        tr.inputs["Color"].default_value = col
        if src:
            nt.links.new(src, tr.inputs["Color"])
        mx = nt.nodes.new("ShaderNodeMixShader")
        mx.inputs[0].default_value = translucent
        nt.links.new(shader, mx.inputs[1])
        nt.links.new(tr.outputs[0], mx.inputs[2])
        shader = mx.outputs[0]
    if emit:
        em = nt.nodes.new("ShaderNodeEmission")
        em.inputs["Color"].default_value = col
        em.inputs["Strength"].default_value = emit
        shader = em.outputs[0]
    nt.links.new(shader, out.inputs["Surface"])
    return m


def mesh_obj(name, verts, faces, material, cname, smooth=False):
    me = bpy.data.meshes.new(name)
    me.from_pydata([tuple(v) for v in verts], [], faces)
    me.update()
    o = bpy.data.objects.new(name, me)
    coll(cname).objects.link(o)
    if material:
        me.materials.append(material)
    for p in me.polygons:
        p.use_smooth = smooth
    return o


def recalc(o):
    bm = bmesh.new()
    bm.from_mesh(o.data)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.to_mesh(o.data)
    bm.free()
    return o


def box(name, size, loc, rot=0.0, material=None, cname="set", tilt=0.0):
    sx, sy, sz = (s / 2 for s in size)
    v = [(x, y, z) for x in (-sx, sx) for y in (-sy, sy) for z in (0, 2 * sz)]
    f = [(0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (1, 5, 7, 3), (0, 2, 6, 4)]
    o = mesh_obj(name, v, f, material, cname)
    o.location = loc
    o.rotation_euler = (tilt, 0, rot)
    return recalc(o)


def rod(name, a, b, r0, r1, material, cname="set", sides=6, caps=True):
    """A cylinder from a to b."""
    a, b = Vector(a), Vector(b)
    d = (b - a).normalized()
    s = d.orthogonal().normalized()
    t = d.cross(s)
    v = []
    for p, r in ((a, r0), (b, r1)):
        for i in range(sides):
            w = 2 * math.pi * i / sides
            v.append(p + (s * math.cos(w) + t * math.sin(w)) * r)
    f = [(i, (i + 1) % sides, sides + (i + 1) % sides, sides + i) for i in range(sides)]
    if caps:
        f += [tuple(range(sides))[::-1], tuple(range(sides, 2 * sides))]
    return recalc(mesh_obj(name, v, f, material, cname, smooth=False))


def lathe(name, profile, sides, loc, material, cname="set", smooth=True, squash=1.0, skip=()):
    """A profile of (radius, z) turned round; `skip` leaves out sides (a door)."""
    v, f = [], []
    for r, z in profile:
        for i in range(sides):
            w = 2 * math.pi * i / sides
            v.append((math.cos(w) * r, math.sin(w) * r * squash, z))
    n = len(profile)
    for j in range(n - 1):
        for i in range(sides):
            if (j, i) in skip:
                continue
            a, b = j * sides + i, j * sides + (i + 1) % sides
            f.append((a, b, b + sides, a + sides))
    o = mesh_obj(name, v, f, material, cname, smooth)
    o.location = loc
    bm = bmesh.new()
    bm.from_mesh(o.data)
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-4)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.to_mesh(o.data)
    bm.free()
    return o


# ---------------------------------------------------------------- ground

def pond_d(x, y):
    """Below 1 inside the pond; the shore wobbles."""
    a = math.atan2((y - POND[1]) / POND[3], (x - POND[0]) / POND[2])
    w = 1.0 + 0.10 * math.sin(3 * a + 0.6) + 0.06 * math.sin(5 * a + 2.0)
    return math.hypot((x - POND[0]) / POND[2], (y - POND[1]) / POND[3]) / w


def smooth(a, b, x):
    t = min(1.0, max(0.0, (x - a) / (b - a)))
    return t * t * (3 - 2 * t)


def height(x, y):
    r = math.hypot(x, y)
    h = 0.10 * noise.noise(Vector((x * 0.22, y * 0.22, 3.0))) * smooth(1.5, 5.0, r)
    h += 0.9 * smooth(8.0, 20.0, r) * (0.6 + 0.6 * noise.noise(Vector((x * 0.08, y * 0.08, 9.0))))
    h -= 0.45 * (1.0 - smooth(0.80, 1.18, pond_d(x, y)))
    return h


def build_ground():
    n, size = 220, 60.0
    v, f = [], []
    for j in range(n + 1):
        for i in range(n + 1):
            # finer in the middle
            u, w = 2 * i / n - 1, 2 * j / n - 1
            x = (0.35 * u + 0.65 * u ** 3) * size / 2
            y = (0.35 * w + 0.65 * w ** 3) * size / 2
            v.append((x, y, height(x, y)))
    for j in range(n):
        for i in range(n):
            a = j * (n + 1) + i
            f.append((a, a + 1, a + n + 2, a + n + 1))
    m = bpy.data.materials.new("ground")
    m.use_nodes = True
    nt = m.node_tree
    bsdf = nt.nodes["Principled BSDF"]
    bsdf.inputs["Roughness"].default_value = 0.95
    bsdf.inputs["Specular IOR Level"].default_value = 0.05
    attr = nt.nodes.new("ShaderNodeVertexColor")
    attr.layer_name = "bare"
    geo = nt.nodes.new("ShaderNodeNewGeometry")
    no = nt.nodes.new("ShaderNodeTexNoise")
    no.inputs["Scale"].default_value = 9
    no.inputs["Detail"].default_value = 8
    nt.links.new(geo.outputs["Position"], no.inputs["Vector"])
    g = nt.nodes.new("ShaderNodeValToRGB")
    g.color_ramp.elements[0].color = (0.018, 0.045, 0.008, 1)
    g.color_ramp.elements[1].color = (0.06, 0.12, 0.02, 1)
    d = nt.nodes.new("ShaderNodeValToRGB")
    d.color_ramp.elements[0].color = (0.06, 0.035, 0.018, 1)
    d.color_ramp.elements[1].color = (0.17, 0.11, 0.06, 1)
    nt.links.new(no.outputs["Fac"], g.inputs["Fac"])
    nt.links.new(no.outputs["Fac"], d.inputs["Fac"])
    mx = nt.nodes.new("ShaderNodeMix")
    mx.data_type = "RGBA"
    nt.links.new(attr.outputs["Color"], mx.inputs["Factor"])
    nt.links.new(g.outputs["Color"], mx.inputs["A"])
    nt.links.new(d.outputs["Color"], mx.inputs["B"])
    nt.links.new(mx.outputs["Result"], bsdf.inputs["Base Color"])
    o = mesh_obj("ground", v, f, m, "ground", smooth=True)
    vg = o.vertex_groups.new(name="grass")
    lg = o.vertex_groups.new(name="length")
    ca = o.data.color_attributes.new("bare", "FLOAT_COLOR", "POINT")
    for i, (x, y, z) in enumerate(v):
        r = math.hypot(x, y)
        wob = 0.35 * noise.noise(Vector((x * 1.1, y * 1.1, 1.0)))
        bare = 1.0 - smooth(1.15, 2.5, r + wob)
        # paths: from the fire to the pond, and to the party tent
        path = min(abs(x + 0.15 * y + 0.1) + max(0, y) * 3 + max(0, -2.6 - y) * 3,
                   abs(x - y) * 0.8 + max(0, -y) * 3 + max(0, y - 4) * 3)
        bare = max(bare, 0.85 * (1.0 - smooth(0.15, 0.7, path + wob)))
        bare = max(bare, 1.0 - smooth(0.95, 1.14, pond_d(x, y) + 0.2 * wob))
        ca.data[i].color = (bare, bare, bare, 1)
        dens = (1.0 - bare) * (1.0 if r < 13 else 0.25)
        vg.add([i], dens, "REPLACE")
        lg.add([i], 0.35 + 0.65 * smooth(2.5, 6.5, r + 2 * wob), "REPLACE")
    return o


def grass_hair(ground, count=170000, length=0.12):
    hm = mat("blade", (0.13, 0.24, 0.045))
    ground.data.materials.append(hm)
    mod = ground.modifiers.new("grass", "PARTICLE_SYSTEM")
    ps = mod.particle_system
    ps.vertex_group_density = "grass"
    ps.vertex_group_length = "length"
    s = ps.settings
    s.type = "HAIR"
    s.count = count
    s.hair_length = length
    s.hair_step = 3
    s.material = 2
    s.emit_from = "FACE"
    s.use_advanced_hair = True
    s.factor_random = 0.05
    s.brownian_factor = 0.03
    s.length_random = 0.6
    s.root_radius = 0.35
    s.tip_radius = 0.05
    s.radius_scale = 0.03
    s.display_step = 2
    s.render_step = 2
    return ps


# ---------------------------------------------------------------- trees

def leaf_cluster(name, leaves, spread, size, material):
    r = random.Random(name)
    v, f = [], []
    for _ in range(leaves):
        c = Vector((r.gauss(0, 1), r.gauss(0, 1), r.gauss(0, 0.8))) * spread
        n = (c.normalized() + Vector((r.uniform(-1, 1), r.uniform(-1, 1), r.uniform(-0.2, 1.2)))).normalized()
        s = n.orthogonal().normalized()
        s = Matrix.Rotation(r.uniform(0, 6.3), 3, n) @ s
        t = n.cross(s)
        l = size * r.uniform(0.7, 1.3)
        b = len(v)
        v += [c - t * l, c + s * l * 0.5, c + t * l, c - s * l * 0.5]
        f.append((b, b + 1, b + 2, b + 3))
    me = bpy.data.meshes.new(name)
    me.from_pydata(v, [], f)
    me.materials.append(material)
    return me


def tree_proto(name, seed, h, spread, leaf_mesh, bark, levels=4):
    """Branches by recursion, leaf clusters (instances) at the tips."""
    r = random.Random(seed)
    cu = bpy.data.curves.new(name, "CURVE")
    cu.dimensions = "3D"
    cu.bevel_depth = 1.0
    cu.bevel_resolution = 1
    cu.materials.append(bark)
    tips = []

    def grow(p, d, length, rad, lv):
        pts = [p.copy()]
        q = p.copy()
        for _ in range(4):
            d = (d + Vector((r.uniform(-1, 1), r.uniform(-1, 1), r.uniform(-0.5, 0.8))) * 0.16).normalized()
            q = q + d * length / 4
            pts.append(q.copy())
        sp = cu.splines.new("POLY")
        sp.points.add(len(pts) - 1)
        for i, pt in enumerate(pts):
            sp.points[i].co = (*pt, 1)
            sp.points[i].radius = rad * (1 - 0.45 * i / 4)
        if lv == 0:
            tips.append(pts[-1])
            tips.append(pts[2])
            return
        if lv <= 1:
            tips.append(pts[-1])
        k = r.randint(3, 4) if lv > 1 else 3
        for i in range(k):
            a = 2 * math.pi * (i + r.uniform(-0.3, 0.3)) / k
            side = (d.orthogonal().normalized())
            side = Matrix.Rotation(a, 3, d) @ side
            nd = (d * r.uniform(0.5, 0.9) + side * spread * r.uniform(0.7, 1.1) + Vector((0, 0, 0.12))).normalized()
            grow(pts[r.choice((3, 4))], nd, length * r.uniform(0.62, 0.8), rad * 0.55, lv - 1)

    grow(Vector((0, 0, 0)), Vector((0, 0, 1)), h * 0.36, h * 0.028, levels)
    trunk = bpy.data.objects.new(name + "_wood", cu)
    c = bpy.data.collections.new(name)
    c.objects.link(trunk)
    for i, p in enumerate(tips):
        o = bpy.data.objects.new(f"{name}_l{i}", leaf_mesh)
        o.location = p
        o.rotation_euler = (r.uniform(0, 6), r.uniform(0, 6), r.uniform(0, 6))
        s = r.uniform(0.8, 1.25)
        o.scale = (s, s, s * 0.85)
        c.objects.link(o)
    return c


def pine_proto(name, seed, h, needle_mesh, bark):
    r = random.Random(seed)
    c = bpy.data.collections.new(name)
    me = rod(name + "_wood", (0, 0, 0), (0, 0, h), h * 0.016, 0.02, bark, "tmp", 6)
    coll("tmp").objects.unlink(me)
    c.objects.link(me)
    k = 0
    z = h * 0.16
    while z < h:
        rad = (1 - z / h) * h * 0.23 + 0.12
        n = max(3, int(rad * 9))
        for i in range(n):
            a = 2 * math.pi * (i + r.random()) / n
            for q in (0.35, 0.7, 1.0):
                if rad * q < 0.12 and q < 1:
                    continue
                o = bpy.data.objects.new(f"{name}_n{k}", needle_mesh)
                k += 1
                o.location = (math.cos(a) * rad * q, math.sin(a) * rad * q, z - 0.32 * rad * q + r.uniform(-0.1, 0.1))
                o.rotation_euler = (r.uniform(-0.3, 0.3), 0.35, a)
                o.scale = (1.0, 0.8, 0.45)
                c.objects.link(o)
        z += h * 0.055
    return c


def place(proto, x, y, rot, s, cname):
    o = bpy.data.objects.new(f"tree_{x:.1f}_{y:.1f}", None)
    o.instance_type = "COLLECTION"
    o.instance_collection = proto
    o.location = (x, y, height(x, y) - 0.05)
    o.rotation_euler = (0, 0, rot)
    o.scale = (s, s, s)
    coll(cname).objects.link(o)
    return o


# Trees that frame the camp, 8 to 12 m out: the badge shows them as a ring
# with holes, in front of the far forest
MID_TREES = [  # kind, x, y, scale
    (0, -8.8, 4.6, 1.05), (1, -9.6, -0.6, 1.0), (2, -7.0, 8.2, 0.95), (1, 8.4, 5.4, 1.1), (0, 10.2, 0.2, 0.95),
    (2, 4.8, 9.8, 0.9), (3, -3.2, 10.6, 1.0), (4, -11.2, 3.0, 1.1), (3, 1.2, 11.4, 0.85), (4, 7.2, 8.6, 0.95),
    (0, -8.0, -6.8, 1.0), (1, 9.0, -6.0, 1.05), (2, 2.0, -11.0, 1.0), (4, -4.5, -10.5, 1.0), (3, 11.4, -2.8, 0.9),
]


def build_trees(quick=False):
    leaf = mat("leaf", (0.075, 0.15, 0.028), rough=0.6, translucent=0.35, noise_amt=0.35, noise_scale=0.6)
    leaf2 = mat("leaf2", (0.12, 0.15, 0.03), rough=0.6, translucent=0.35, noise_amt=0.35, noise_scale=0.6)
    needle = mat("needle", (0.028, 0.07, 0.03), rough=0.7, translucent=0.15)
    bark = mat("bark", (0.10, 0.07, 0.045), noise_amt=0.6, noise_scale=10, stretch=(1, 1, 0.2))
    n = 60 if quick else 110
    lm = leaf_cluster("cluster", n, 0.34, 0.085, leaf)
    lm2 = leaf_cluster("cluster2", n, 0.34, 0.08, leaf2)
    nm = leaf_cluster("needles", n, 0.24, 0.06, needle)
    protos = [
        tree_proto("oak", 5, 7.2, 1.0, lm, bark),
        tree_proto("beech", 11, 8.0, 0.75, lm2, bark),
        tree_proto("birch", 23, 6.6, 0.55, lm2, bark),
        pine_proto("pine", 3, 9.5, nm, bark),
        pine_proto("pine2", 8, 7.5, nm, bark),
    ]
    for k, x, y, s in MID_TREES:
        place(protos[k], x, y, rng.uniform(0, 6.3), s, "mid")
    r = random.Random(77)
    count = 0
    while count < (70 if quick else 190):
        a = r.uniform(0, 2 * math.pi)
        d = r.uniform(14.5, 34)
        x, y = math.cos(a) * d, math.sin(a) * d
        # a gap under the moon, for the far hills
        gap = abs(math.atan2(x, y) - math.atan2(MOON_DIR.x, MOON_DIR.y))
        if gap < 0.30:
            continue
        place(protos[r.choice((0, 1, 2, 3, 3, 4, 4))], x, y, r.uniform(0, 6.3), r.uniform(0.85, 1.45), "far")
        count += 1


# ---------------------------------------------------------------- the camp

def ridge_tent(name, w, l, h, loc, rot, cloth, door=True):
    """A ridge tent whose cloth sags between ridge and hem, its front open."""
    nu, nv = 6, 5
    v, f = [], []
    for j in range(nv):  # along the ridge
        t = j / (nv - 1)
        y = (t - 0.5) * l
        ridge = h * (1 - 0.07 * 4 * t * (1 - t))
        for i in range(2 * nu + 1):
            s = i / nu - 1  # -1 hem, 0 ridge, 1 hem
            a = abs(s)
            x = s * w / 2
            z = ridge * (1 - a) - 0.10 * h * math.sin(math.pi * a)
            v.append((x * (1 + 0.04 * math.sin(math.pi * t)), y, max(0.02, z)))
    k = 2 * nu + 1
    for j in range(nv - 1):
        for i in range(2 * nu):
            a = j * k + i
            f.append((a, a + 1, a + k + 1, a + k))
    # the back wall, and the two flaps of the front, folded outwards
    b = len(v)
    v.append((0, l / 2, 0.02))
    back = (nv - 1) * k
    for i in range(2 * nu):
        f.append((back + i, back + i + 1, b))
    if door:
        c = len(v)
        v += [(-w * 0.30, -l / 2 - 0.28, 0.02), (w * 0.30, -l / 2 - 0.28, 0.02)]
        f += [(0, 2, c), (2, nu, c), (2 * nu, c + 1, 2 * nu - 2), (2 * nu - 2, c + 1, nu)]
    o = mesh_obj(name, v, f, cloth, "set", smooth=True)
    o.location = loc
    o.rotation_euler = (0, 0, rot)
    wood = mat("pole", (0.35, 0.22, 0.12), noise_amt=0.4, stretch=(1, 1, 0.1))
    M = Matrix.Translation(loc) @ Matrix.Rotation(rot, 4, "Z")
    rod(name + "_p0", M @ Vector((0, -l / 2 - 0.02, 0)), M @ Vector((0, -l / 2 - 0.02, h + 0.1)), 0.025, 0.02, wood)
    for sx in (-1, 1):  # guy ropes
        for sy in (-1, 1):
            rod(name + "_g", M @ Vector((sx * w * 0.25, sy * l / 2, h * 0.5)),
                M @ Vector((sx * w * 0.95, sy * l * 0.62, 0)), 0.008, 0.008, wood, sides=3, caps=False)
    return o


def bell_tent(name, r, h, loc, rot, cloth):
    prof = [(r, 0.02), (r * 0.985, 0.55), (r * 0.60, 0.55 + (h - 0.55) * 0.34), (r * 0.28, 0.55 + (h - 0.55) * 0.68),
            (0.05, h), (0.0, h + 0.02)]
    sides = 16
    door = {(0, 11), (0, 12), (1, 11), (1, 12)}
    o = lathe(name, prof, sides, loc, cloth, skip=door)
    o.rotation_euler = (0, 0, rot)
    wood = mat("pole", (0.35, 0.22, 0.12))
    x, y, z = loc
    rod(name + "_p", (x, y, z), (x, y, z + h + 0.25), 0.035, 0.02, wood)
    red = mat("flag", (0.75, 0.03, 0.05), rough=0.7, translucent=0.3)
    mesh_obj(name + "_flag", [(x, y, z + h + 0.25), (x + 0.42, y - 0.1, z + h + 0.15), (x, y, z + h + 0.02)], [(0, 1, 2)], red, "set")
    return o


def dome_tent(name, r, h, loc, rot, cloth):
    prof = [(r * math.cos(a), h * math.sin(a)) for a in [i * math.pi / 2 / 5 for i in range(5)]] + [(0, h)]
    prof[0] = (r, 0.02)
    o = lathe(name, prof, 14, loc, cloth, squash=0.85, skip={(0, 10), (1, 10), (0, 9), (1, 9)})
    o.rotation_euler = (0, 0, rot)
    return o


def build_set(caravan_glb=None):
    canvas = mat("canvas", (0.72, 0.64, 0.48), noise_amt=0.12, noise_scale=3, translucent=0.45)
    orange = mat("orange", (0.85, 0.24, 0.03), noise_amt=0.15, noise_scale=3, translucent=0.45)
    stripe = mat("stripe", (0.80, 0.74, 0.62), colour2=(0.62, 0.035, 0.04), stripes=1.15, translucent=0.45)
    blue = mat("blue", (0.05, 0.30, 0.42), noise_amt=0.15, noise_scale=3, translucent=0.4)
    wood = mat("wood", (0.30, 0.17, 0.085), noise_amt=0.55, noise_scale=7, stretch=(1, 1, 0.15))
    plank = mat("plank", (0.36, 0.22, 0.11), noise_amt=0.5, noise_scale=6, stretch=(0.2, 2, 2))
    log = mat("log", (0.16, 0.095, 0.05), noise_amt=0.6, noise_scale=9, bump=0.5)
    stone = mat("stone", (0.30, 0.28, 0.26), noise_amt=0.5, noise_scale=9, bump=0.4)
    hay = mat("hay", (0.58, 0.40, 0.13), noise_amt=0.55, noise_scale=26, stretch=(0.3, 1, 1), bump=0.6)
    metal = mat("metal", (0.10, 0.10, 0.11), rough=0.5)

    def gz(x, y):
        return height(x, y)

    bell_tent("bell", 1.75, 2.75, (-2.9, 4.7, gz(-2.9, 4.7)), math.radians(8), canvas)
    ridge_tent("ridge_o", 1.9, 2.4, 1.45, (-4.6, 1.7, gz(-4.6, 1.7)), math.radians(48), orange)
    ridge_tent("ridge_s", 2.1, 2.6, 1.6, (1.4, 5.6, gz(1.4, 5.6)), math.radians(-6), stripe)
    dome_tent("dome", 1.15, 1.15, (4.15, 4.7, gz(4.15, 4.7)), math.radians(-60), blue)

    # The party tent by the paddock: a canopy on four poles, a bar of crates
    px, py = 5.3, 2.0
    g = gz(px, py)
    w, d, e, top = 1.35, 1.15, 2.0, 2.75
    v = [(px - w, py - d, g + e), (px + w, py - d, g + e), (px + w, py + d, g + e), (px - w, py + d, g + e), (px, py, g + top)]
    n = len(v)
    v += [(a, b, c - 0.24) for a, b, c in v[:4]]
    red = mat("canopy", (0.70, 0.60, 0.50), colour2=(0.60, 0.03, 0.05), stripes=1.6, translucent=0.4)
    mesh_obj("canopy", v, [(0, 1, 4), (1, 2, 4), (2, 3, 4), (3, 0, 4)] + [(i, n + i, n + (i + 1) % 4, (i + 1) % 4) for i in range(4)], red, "set")
    for sx in (-1, 1):
        for sy in (-1, 1):
            rod("gp", (px + sx * w, py + sy * d, g), (px + sx * w, py + sy * d, g + e), 0.03, 0.03, metal)
    for i in range(3):
        box("crate", (0.55, 0.45, 0.42), (px - 0.75 + i * 0.75, py - 0.55, g), 0.1 * (i - 1), plank)
    box("bar", (2.3, 0.6, 0.06), (px, py - 0.55, g + 0.84), 0, plank)
    for i in range(3):
        box("crate2", (0.5, 0.4, 0.42), (px - 0.75 + i * 0.75, py - 0.55, g + 0.42), -0.08 * (i - 1), plank)
    glass = mat("bottle", (0.25, 0.10, 0.02), rough=0.3)
    for i in range(7):
        x = px - 0.95 + i * 0.3
        rod("b", (x, py - 0.6, g + 0.9), (x, py - 0.6, g + 1.16), 0.045, 0.018, glass, sides=5)

    # Round the fire: stones, the logs that burn, the trunks to sit on
    for i in range(11):
        a = 2 * math.pi * i / 11 + 0.1
        r = 0.66 + rng.uniform(-0.03, 0.03)
        s = rng.uniform(0.13, 0.19)
        bm = bmesh.new()
        bmesh.ops.create_icosphere(bm, subdivisions=1, radius=s)
        for q in bm.verts:
            q.co *= rng.uniform(0.8, 1.15)
            q.co.z *= 0.75
        me = bpy.data.meshes.new("stone")
        bm.to_mesh(me)
        bm.free()
        me.materials.append(stone)
        o = bpy.data.objects.new("stone", me)
        o.location = (math.cos(a) * r, math.sin(a) * r, s * 0.4)
        coll("set").objects.link(o)
        for p in me.polygons:
            p.use_smooth = True
    char = mat("char", (0.05, 0.03, 0.02), noise_amt=0.5, noise_scale=12)
    for i in range(6):
        a = 2 * math.pi * i / 6 + 0.3
        rod("burn", (math.cos(a) * 0.46, math.sin(a) * 0.46, 0.03), (math.cos(a + 2.9) * 0.10, math.sin(a + 2.9) * 0.10, 0.50),
            0.065, 0.05, char, sides=6)
    for a, l in ((math.radians(205), 1.3), (math.radians(335), 1.25), (math.radians(92), 1.5)):
        c = Vector((math.cos(a), math.sin(a), 0)) * 2.75
        t = Vector((-math.sin(a), math.cos(a), 0)) * l / 2
        up = Vector((0, 0, 0.17 + gz(c.x, c.y)))
        rod("seat", c - t + up, c + t + up, 0.19, 0.17, log, sides=8)

    # Hay, the paddock's fence, the sign
    for x, y, z, r in ((3.35, 0.6, 0, 0.5), (3.6, 1.15, 0, 0.2), (3.45, 0.85, 0.42, 0.75)):
        box("hay", (0.95, 0.48, 0.42), (x, y, z + gz(x, y)), r, hay)
    posts = [(5.2, -2.6), (6.3, -1.9), (7.0, -0.7), (7.1, 0.7), (6.2, -3.6), (7.6, -3.0)]
    fence = [(4.9, -2.2), (5.9, -1.55), (6.9, -0.95), (7.9, -0.4), (8.9, 0.0)]
    for i, (x, y) in enumerate(fence):
        rod("post", (x, y, gz(x, y) - 0.1), (x, y, gz(x, y) + 1.15), 0.07, 0.06, wood, sides=6)
        if i:
            x0, y0 = fence[i - 1]
            for zz in (0.45, 0.9):
                rod("rail", (x0, y0, gz(x0, y0) + zz), (x, y, gz(x, y) + zz + rng.uniform(-0.04, 0.04)), 0.045, 0.04, wood, sides=4, caps=False)

    for x, y, z in POLES:
        rod("fpole", (x, y, gz(x, y)), (x, y, z + 0.1), 0.05, 0.035, wood, sides=6)
    for line in (FESTOON, FESTOON2, FESTOON3):  # the wire
        for a, b in zip(line, line[1:]):
            pts = [sag(a, b, i / 6) for i in range(7)]
            for p, q in zip(pts, pts[1:]):
                rod("wire", p, q, 0.011, 0.011, metal, sides=3, caps=False)
    for x, y, z in LANTERNS:
        g = gz(x, y)
        rod("lpost", (x, y, g), (x, y, g + 0.95), 0.035, 0.03, wood, sides=5)
        rod("lbase", (x, y, g + 0.95), (x, y, g + 0.99), 0.10, 0.10, metal, sides=6)
        rod("ltop", (x, y, g + 1.20), (x, y, g + 1.32), 0.11, 0.02, metal, sides=6)

    # The jetty on the pond
    for i in range(7):
        box("jetty", (0.24, 1.0, 0.05), (-2.15 + i * 0.27, -4.15 - 0.02 * i, 0.06), 0.06, plank)
    for x, y in ((-1.5, -4.62), (-0.45, -4.68), (-1.5, -3.70), (-0.45, -3.74)):
        rod("jp", (x, y, -0.5), (x, y, 0.28), 0.045, 0.04, wood, sides=5)

    if caravan_glb:
        before = set(bpy.data.objects)
        bpy.ops.import_scene.gltf(filepath=caravan_glb)
        new = [o for o in bpy.data.objects if o not in before]
        meshes = [o for o in new if o.type == "MESH"]
        bpy.ops.object.select_all(action="DESELECT")
        for o in meshes:
            o.select_set(True)
        bpy.context.view_layer.objects.active = meshes[0]
        if len(meshes) > 1:
            bpy.ops.object.join()
        o = bpy.context.view_layer.objects.active
        bpy.ops.object.parent_clear(type="CLEAR_KEEP_TRANSFORM")
        bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
        for x in new:
            try:
                if x != o and x.type != "MESH":
                    bpy.data.objects.remove(x)
            except ReferenceError:
                pass
        cs = [Vector(c) for c in o.bound_box]
        lo = Vector((min(c.x for c in cs), min(c.y for c in cs), min(c.z for c in cs)))
        hi = Vector((max(c.x for c in cs), max(c.y for c in cs), max(c.z for c in cs)))
        s = 3.9 / max(hi.x - lo.x, hi.y - lo.y)
        o.data.transform(Matrix.Scale(s, 4) @ Matrix.Translation(-Vector(((lo.x + hi.x) / 2, (lo.y + hi.y) / 2, lo.z))))
        tris = sum(len(p.vertices) - 2 for p in o.data.polygons)
        if tris > 1300:
            md = o.modifiers.new("d", "DECIMATE")
            md.ratio = 1300 / tris
            bpy.ops.object.modifier_apply(modifier="d")
        o.location = (-6.5, 0.2 - 1.4, gz(-6.5, -1.2))
        o.rotation_euler = (0, 0, math.radians(80))
        o.name = "caravan"
        link(o, "set")


def sag(a, b, u, drop=0.42):
    p = Vector(a).lerp(Vector(b), u)
    p.z -= drop * 4 * u * (1 - u)
    return p


def bulbs():
    """Every bulb of the festoon: (place, colour index)."""
    out = []
    k = 0
    for line in (FESTOON, FESTOON2, FESTOON3):
        for a, b in zip(line, line[1:]):
            n = max(3, int((Vector(b) - Vector(a)).length / 0.5))
            for i in range(n):
                p = sag(a, b, (i + 0.5) / n)
                p.z -= 0.07
                out.append((p, k % len(BULB_COLOURS)))
                k += 1
    return out


# ---------------------------------------------------------------- light

def lamp(name, kind, energy, colour, loc, group, radius=0.05):
    d = bpy.data.lights.new(name, kind)
    d.energy = energy
    d.color = colour
    if kind == "POINT":
        d.shadow_soft_size = radius
    o = bpy.data.objects.new(name, d)
    o.location = loc
    coll(group).objects.link(o)
    return o


def build_lights():
    sun = lamp("moon", "SUN", 0.42, (0.55, 0.70, 1.0), (0, 0, 10), "L_night")
    sun.data.angle = math.radians(1.2)
    sun.rotation_euler = (-MOON_DIR).to_track_quat("-Z", "Y").to_euler()
    for p, c in bulbs():
        lamp("bulb", "POINT", 1.5, BULB_COLOURS[c], p - Vector((0, 0, 0.06)), "L_night", 0.05)
    for x, y, z in LANTERNS:
        lamp("lantern", "POINT", 9.0, (1.0, 0.62, 0.26), (x, y, height(x, y) + 1.09), "L_night", 0.05)
    for x, y, z, e in ((-2.9, 4.7, 1.0, 34), (-4.5, 1.8, 0.55, 15), (1.4, 5.7, 0.6, 18), (4.15, 4.7, 0.5, 11), (5.3, 2.1, 1.85, 16)):
        lamp("tentlamp", "POINT", e, (1.0, 0.66, 0.32), (x, y, z + height(x, y)), "L_night", 0.12)
    # the next morning: the sun just over the trees behind the pond's right bank
    d = Vector((0.80, -0.45, 0.30)).normalized()
    sun = lamp("sun", "SUN", 1.5, (1.0, 0.60, 0.34), (0, 0, 10), "L_dawn")
    sun.data.angle = math.radians(2.5)
    sun.rotation_euler = (-d).to_track_quat("-Z", "Y").to_euler()
    lamp("fire", "POINT", 210, (1.0, 0.42, 0.10), (0, 0, FIRE_Z), "L_fire", 0.22)

    w = bpy.data.worlds.new("night")
    bpy.context.scene.world = w
    w.use_nodes = True
    w.node_tree.nodes["Background"].inputs[0].default_value = (0.10, 0.17, 0.40, 1)
    w.node_tree.nodes["Background"].inputs[1].default_value = 0.10


def light_group(name):
    """Only this group of lights is on: the night (moon, sky and every lamp),
    the moon (the same without a lamp: a power cut), the fire, or the dawn."""
    for g in ("L_night", "L_fire", "L_dawn"):
        for o in coll(g).objects:
            on = g == "L_" + name or (name == "moon" and o.name.startswith("moon"))
            o.hide_render = not on
    sky = bpy.context.scene.world.node_tree.nodes["Background"].inputs
    sky[0].default_value = (0.62, 0.46, 0.60, 1) if name == "dawn" else (0.10, 0.17, 0.40, 1)
    sky[1].default_value = {"fire": 0.0, "dawn": 0.42}.get(name, 0.10)


def show_lights(*names):
    for g in ("L_night", "L_fire", "L_dawn"):
        for o in coll(g).objects:
            o.hide_render = g not in names


def build(caravan=None, quick=False):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    g = build_ground()
    grass_hair(g, 60000 if quick else 230000)
    build_trees(quick)
    build_set(caravan)
    for me in bpy.data.meshes:  # see mat(): each part's own coordinates
        if me.name != "ground" and "oc" not in me.attributes:
            a = me.attributes.new("oc", "FLOAT_VECTOR", "POINT")
            a.data.foreach_set("vector", [c for q in me.vertices for c in q.co])
    build_lights()
    return g


def cycles(samples, width, height_px, gpu=True):
    s = bpy.context.scene
    s.render.engine = "CYCLES"
    s.cycles.samples = samples
    s.cycles.use_denoising = True
    s.cycles.max_bounces = 5
    s.cycles.sample_clamp_indirect = 4.0
    s.render.resolution_x = width
    s.render.resolution_y = height_px
    s.render.resolution_percentage = 100
    if gpu:
        p = bpy.context.preferences.addons["cycles"].preferences
        try:
            p.compute_device_type = "HIP"
            p.get_devices()
            for d in p.devices:
                d.use = d.type == "HIP"
            s.cycles.device = "GPU"
        except Exception as e:  # no such GPU: the CPU does it
            print("no GPU:", e)
    s.view_settings.view_transform = "Standard"
