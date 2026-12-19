# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: MIT
"""Lights the camp with Cycles, one part a run, into .npz files for pack.py:

    blender -b --factory-startup --python tools/camp/bake.py -- PART out_dir caravan.glb [samples]

PART: ground  the field from above, inner square and all of it
      set     the props' lightmaps (one atlas), and their mesh
      ring    the trees round the camp, 360 degrees, with holes
      sky     the far forest, 360 degrees
      cards   grass tufts and reeds
      geo     the ground's mesh for the demo, where the tufts stand, the bulbs
Every picture is linear RGB (or RGBA), once for each group of lights.
"""

import math
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import bpy
import bmesh
import numpy as np
from mathutils import Vector

import scene

args = sys.argv[sys.argv.index("--") + 1:]
part, out, caravan = args[:3]
samples = int(args[3]) if len(args) > 3 else 0
# other light than the set's usual two goes to its own files: "moon,dawn"
groups = tuple(args[4].split(",")) if len(args) > 4 else ("night", "fire")
suffix = "_" + "_".join(groups) if len(args) > 4 else ""
t0 = time.time()
S = None
EYE = (0.0, 0.0, 1.3)  # where the two panoramas are seen from
LAT = (-15.0, 75.0)
INNER = (0.0, -2.5, 10.0)  # centre x, y, size of the fine ground picture
OUTER = (0.0, 0.0, 28.0)


def render(tmp):
    S.render.image_settings.file_format = "OPEN_EXR"
    S.render.image_settings.color_depth = "16"
    S.render.image_settings.color_mode = "RGBA"
    S.render.filepath = tmp
    bpy.ops.render.render(write_still=True)
    img = bpy.data.images.load(tmp + ".exr" if not tmp.endswith(".exr") else tmp)
    img.colorspace_settings.name = "Linear Rec.709"
    w, h = img.size
    a = np.empty(w * h * 4, np.float32)
    img.pixels.foreach_get(a)
    bpy.data.images.remove(img)
    os.remove(tmp)
    return a.reshape(h, w, 4)[::-1].astype(np.float16)  # row 0 at the top


def both(tag):
    r = {}
    for g in groups:
        scene.light_group(g)
        r[g] = render(os.path.join(out, f"tmp_{tag}_{g}.exr"))
        print("BAKE", tag, g, round(time.time() - t0, 1), "s", flush=True)
    return r


def hide(*names):
    for n in names:
        for o in scene.coll(n).objects:
            o.hide_render = True


def camera():
    c = bpy.data.objects.new("cam", bpy.data.cameras.new("cam"))
    S.collection.objects.link(c)
    S.camera = c
    return c


def part_ground():
    for n in ("set", "mid", "far"):
        for o in scene.coll(n).objects:
            o.visible_camera = False
    hide("mid", "far")  # their shade would only blacken the edge
    c = camera()
    c.data.type = "ORTHO"
    res = {}
    for name, (x, y, size), px in (("inner", INNER, 1024), ("outer", OUTER, 1024)):
        c.location = (x, y, 30)
        c.data.ortho_scale = size
        S.render.resolution_x = S.render.resolution_y = px
        for k, v in both(name).items():
            res[f"{name}_{k}"] = v
    np.savez(os.path.join(out, "ground%s.npz" % suffix), **res)


def part_pano(tag):
    S.render.film_transparent = True
    hide("set", "ground" if tag == "ring" else "mid", "far" if tag == "ring" else "mid")
    c = camera()
    c.location = EYE
    c.rotation_euler = (math.pi / 2, 0, 0)
    c.data.type = "PANO"
    d = c.data if hasattr(c.data, "latitude_min") else c.data.cycles
    d.panorama_type = "EQUIRECTANGULAR"
    d.latitude_min, d.latitude_max = math.radians(LAT[0]), math.radians(LAT[1])
    d.longitude_min, d.longitude_max = -math.pi, math.pi
    c.data.clip_end = 200
    S.render.resolution_x, S.render.resolution_y = 2048, 512
    np.savez(os.path.join(out, tag + suffix + ".npz"), **both(tag))


def part_set(size=1024):
    for m in scene.coll("ground").objects[0].modifiers:
        m.show_render = False  # no grass: only the ground's bounce
    hide("mid", "far")
    objs = [o for o in scene.coll("set").objects if o.type == "MESH"]
    bpy.ops.object.select_all(action="DESELECT")
    for o in objs:
        for uv in o.data.uv_layers:
            uv.name = "tex"
        if not o.data.uv_layers:
            o.data.uv_layers.new(name="tex")
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    bpy.ops.object.join()
    o = bpy.context.view_layer.objects.active
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
    md = o.modifiers.new("t", "TRIANGULATE")
    bpy.ops.object.modifier_apply(modifier="t")
    lm = o.data.uv_layers.new(name="lm")
    o.data.uv_layers.active = lm
    o.data.uv_layers["tex"].active_render = True
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")
    bpy.ops.uv.smart_project(angle_limit=math.radians(55), island_margin=0.0025, area_weight=0.6, scale_to_bounds=False)
    bpy.ops.object.mode_set(mode="OBJECT")
    img = bpy.data.images.new("lm", size, size, alpha=True, float_buffer=True)
    img.colorspace_settings.name = "Linear Rec.709"
    for slot in o.material_slots:
        nt = slot.material.node_tree
        for n in nt.nodes:  # the caravan's picture keeps its own UVs
            if n.type == "TEX_IMAGE" and not n.inputs["Vector"].is_linked:
                u = nt.nodes.new("ShaderNodeUVMap")
                u.uv_map = "tex"
                nt.links.new(u.outputs[0], n.inputs["Vector"])
        n = nt.nodes.new("ShaderNodeTexImage")
        n.image = img
        nt.nodes.active = n
    S.render.bake.margin = 4
    S.render.bake.use_clear = True
    res = {}
    for g in groups:
        scene.light_group(g)
        bpy.ops.object.bake(type="COMBINED", uv_layer="lm")
        a = np.empty(size * size * 4, np.float32)
        img.pixels.foreach_get(a)
        res[g] = a.reshape(size, size, 4)[::-1].astype(np.float16)
        print("BAKE set", g, round(time.time() - t0, 1), "s", flush=True)
    me = o.data
    n = len(me.polygons)
    co = np.empty(len(me.vertices) * 3, np.float32)
    me.vertices.foreach_get("co", co)
    li = np.empty(len(me.loops), np.int32)
    me.loops.foreach_get("vertex_index", li)
    uv = np.empty(len(me.loops) * 2, np.float32)
    me.uv_layers["lm"].data.foreach_get("uv", uv)
    assert len(li) == n * 3
    two = np.zeros(n, np.uint8)  # cloth is seen from both sides
    cloth = {"canvas", "orange", "stripe", "blue", "canopy", "flag"}
    names = [s.material.name for s in o.material_slots]
    for i, p in enumerate(me.polygons):
        two[i] = names[p.material_index] in cloth
    print("SET", n, "triangles,", len(me.vertices), "vertices")
    np.savez(os.path.join(out, "set%s.npz" % suffix), co=co.reshape(-1, 3), tri=li.reshape(-1, 3), uv=uv.reshape(-1, 3, 2), two=two, **res)


def part_cards():
    """Tufts and reeds from the side, lit evenly: the demo lights them."""
    for c in list(bpy.data.collections):
        for o in c.objects:
            o.hide_render = True
    S.world.node_tree.nodes["Background"].inputs[0].default_value = (1, 1, 1, 1)
    S.world.node_tree.nodes["Background"].inputs[1].default_value = 0.75
    S.render.film_transparent = True
    scene.lamp("key", "SUN", 2.0, (1, 1, 1), (0, -3, 5), "cards").rotation_euler = (math.radians(25), 0, 0)
    r = scene.random.Random(5)
    blade = scene.mat("tuft", (0.16, 0.30, 0.05), rough=0.8, translucent=0.3)
    dry = scene.mat("dry", (0.36, 0.33, 0.12), rough=0.8, translucent=0.3)
    head = scene.mat("cat", (0.16, 0.08, 0.03))
    flower = scene.mat("flower", (0.95, 0.92, 0.80), rough=0.8)
    for k in range(8):  # eight pictures of 1 x 1 in a row of 4 x 2
        ox, oz = k % 4, 1 - k // 4
        reed = k >= 6
        n = 26 if reed else 70
        v, f, mats = [], [], []
        for i in range(n):
            x = r.gauss(0, 0.13 if reed else 0.17)
            lean = r.gauss(0, 0.10 if reed else 0.28) + x * 0.9
            hgt = r.uniform(0.55, 0.96) if reed else r.uniform(0.35, 0.85) * (1 - abs(x) * 0.9)
            wdt = 0.013 if reed else 0.018
            y = r.uniform(-0.1, 0.1)
            b = len(v)
            for j in range(5):
                t = j / 4
                cx = x + lean * t * t * hgt
                hw = wdt * (1 - t) + 0.002
                v += [(cx - hw, y, hgt * t), (cx + hw, y, hgt * t)]
                if j:
                    f.append((b + 2 * j - 2, b + 2 * j - 1, b + 2 * j + 1, b + 2 * j))
                    mats.append(1 if r.random() < 0.18 else 0)
            if (reed and i % 4 == 0) or (k in (2, 5) and i % 12 == 0):  # cattails, daisies
                cx, cz, s = x + lean * hgt, hgt, (0.022 if reed else 0.03)
                q = len(v)
                zz = 0.15 if reed else 0.045
                v += [(cx - s, y - 0.12, cz - zz), (cx + s, y - 0.12, cz - zz), (cx + s, y - 0.12, cz), (cx - s, y - 0.12, cz)]
                f.append((q, q + 1, q + 2, q + 3))
                mats.append(2 if reed else 3)
        o = scene.mesh_obj(f"card{k}", v, f, blade, "cards")
        for m in (dry, head, flower):
            o.data.materials.append(m)
        for p, m in zip(o.data.polygons, mats):
            p.material_index = m
        o.location = (ox + 0.5, 0, oz)
    c = camera()
    c.data.type = "ORTHO"
    c.data.ortho_scale = 4
    c.location = (2, -5, 1)
    c.rotation_euler = (math.pi / 2, 0, 0)
    S.render.resolution_x, S.render.resolution_y = 512, 256
    np.savez(os.path.join(out, "cards.npz"), cards=render(os.path.join(out, "tmp_cards.exr")))


def part_geo():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    H, half = scene.height, 13.0
    n = 78
    v = [(-half + 2 * half * i / n, -half + 2 * half * j / n) for j in range(n + 1) for i in range(n + 1)]
    f = [(a, a + 1, a + n + 2, a + n + 1) for j in range(n) for i in range(n) for a in [j * (n + 1) + i]]
    o = scene.mesh_obj("g", [(x, y, H(x, y)) for x, y in v], f, None, "geo")
    bpy.context.view_layer.objects.active = o
    md = o.modifiers.new("d", "DECIMATE")
    md.ratio = 0.075
    bpy.ops.object.modifier_apply(modifier="d")
    bm = bmesh.new()
    bm.from_mesh(o.data)
    x, y, size = INNER
    for co, no in (((x - size / 2, 0, 0), (1, 0, 0)), ((x + size / 2, 0, 0), (1, 0, 0)),
                   ((0, y - size / 2, 0), (0, 1, 0)), ((0, y + size / 2, 0), (0, 1, 0)), ((0, 0, 0), (1, 0, 0)), ((0, 0, 0), (0, 1, 0))):
        bmesh.ops.bisect_plane(bm, geom=bm.verts[:] + bm.edges[:] + bm.faces[:], plane_co=co, plane_no=no)
    bmesh.ops.triangulate(bm, faces=bm.faces)
    bm.verts.ensure_lookup_table()
    co = np.array([q.co[:] for q in bm.verts], np.float32)
    tri = np.array([[q.index for q in p.verts] for p in bm.faces], np.int32)
    # tufts: most round the pond and on the open grass, none on what stands there
    r = scene.random.Random(99)
    keep_off = [(-2.9, 4.7, 2.0), (-4.6, 1.7, 1.5), (1.4, 5.6, 1.6), (4.15, 4.7, 1.3), (5.3, 2.0, 1.6), (-6.4, -1.2, 2.0),
                (3.45, 0.85, 0.8), (-1.0, -4.15, 1.0), (-2.5, -1.2, 0.9), (2.5, -1.2, 0.9), (0, 2.75, 0.9)]
    tufts = []
    while len(tufts) < 620:
        a, d = r.uniform(0, 6.2832), 9.0 * math.sqrt(r.random())
        x, y = d * math.sin(a), d * math.cos(a) - 1.0
        pd = scene.pond_d(x, y)
        if math.hypot(x, y) < 2.5 or pd < 1.02 or any(math.hypot(x - q[0], y - q[1]) < q[2] for q in keep_off):
            continue
        shore = pd < 1.35
        if not shore and r.random() < 0.45 + 0.05 * y:
            continue
        reed = shore and pd < 1.16 and r.random() < 0.30 and not (-2.2 < x < 0.3 and y > -4.6)
        s = r.uniform(0.75, 1.15) if reed else r.uniform(0.22, 0.46) * (1.15 if shore else 1.0)
        tufts.append((x, y, H(x, y) - 0.03, s, r.choice((6, 7)) if reed else r.randrange(6)))
    b = [(*p, c) for p, c in scene.bulbs()]
    lan = [(x, y, H(x, y) + 1.09) for x, y, z in scene.LANTERNS]
    grid = np.array([[H(-10 + i * 0.5, -10 + j * 0.5) for i in range(41)] for j in range(41)], np.float32)
    print("GEO", len(tri), "triangles")
    np.savez(os.path.join(out, "geo.npz"), co=co, tri=tri, tufts=np.array(tufts, np.float32), bulbs=np.array(b, np.float32),
             lanterns=np.array(lan, np.float32), inner=np.array(INNER), outer=np.array(OUTER), eye=np.array(EYE),
             grid=grid, lat=np.array(LAT), pond=np.array(scene.POND), water=scene.WATER_Z, moon=np.array(scene.MOON_DIR))


os.makedirs(out, exist_ok=True)
if part == "geo":
    part_geo()
    sys.exit(0)
scene.build(caravan if part in ("set", "ground") else None)
S = bpy.context.scene
scene.cycles(samples or {"ground": 64, "ring": 96, "sky": 96, "set": 192, "cards": 64}[part], 64, 64)
if part == "ground":
    part_ground()
elif part in ("ring", "sky"):
    part_pano(part)
elif part == "set":
    part_set()
elif part == "cards":
    part_cards()
print("BAKE", part, "done", round(time.time() - t0, 1), "s")
