# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: MIT
"""Convert glTF models into one scene blob for the PonyCamp demo.

Runs inside Blender (tested with 5.1.2):

    blender -b --factory-startup --python tools/glb2blob.py -- \
        out.bin pauw.glb:1000 geit.glb:1200 ...

Each model is joined into one mesh, decimated to about the given number of
triangles, triangulated, and split on UV seams so that every vertex has one
UV. Its first texture is scaled to TEX x TEX and stored as RGB565.

Blob layout (little endian, every block 4-byte aligned), version 1:

    char  magic[4] = "PC27"
    u32   version, mesh_count
    per mesh:
      char  name[16]
      u32   vertex_count, triangle_count, tex_w, tex_h
      i32   vertices[vertex_count * 3]   x, y, z in S3L units (512 = 1.0)
      i32   uvs[vertex_count * 2]        u, v in S3L units (0..511), v down
      u16   triangles[triangle_count * 3] (padded to 4 bytes)
      u16   texels[tex_w * tex_h]        RGB565, row 0 at the top

Axes: glTF's own (Y up). The demo flips Z for small3dlib.
"""

import os
import struct
import sys

import bpy
import bmesh

TEX = 128
F = 512  # S3L_FRACTIONS_PER_UNIT


def load(path):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=path)
    meshes = [o for o in bpy.data.objects if o.type == "MESH"]
    bpy.ops.object.select_all(action="DESELECT")
    for o in meshes:
        o.select_set(True)
    bpy.context.view_layer.objects.active = meshes[0]
    if len(meshes) > 1:
        bpy.ops.object.join()
    obj = bpy.context.view_layer.objects.active
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
    return obj


def decimate(obj, target):
    tris = sum(len(p.vertices) - 2 for p in obj.data.polygons)
    if tris > target:
        mod = obj.modifiers.new("dec", "DECIMATE")
        mod.decimate_type = "COLLAPSE"
        mod.ratio = target / tris
        mod.use_collapse_triangulate = True
        bpy.ops.object.modifier_apply(modifier=mod.name)
    mod = obj.modifiers.new("tri", "TRIANGULATE")
    bpy.ops.object.modifier_apply(modifier=mod.name)


def texture(obj):
    for mat in obj.data.materials:
        if mat and mat.node_tree:
            for node in mat.node_tree.nodes:
                if node.type == "TEX_IMAGE" and node.image:
                    return node.image
    return None


def rgb565_texels(img):
    if img is None:
        return [0xFFFF] * (TEX * TEX)
    img = img.copy()
    img.scale(TEX, TEX)
    px = list(img.pixels)  # RGBA floats, bottom row first
    out = []
    for row in range(TEX - 1, -1, -1):
        base = row * TEX * 4
        for x in range(TEX):
            r, g, b = px[base + x * 4: base + x * 4 + 3]
            r = min(255, int(r * 255 + 0.5))
            g = min(255, int(g * 255 + 0.5))
            b = min(255, int(b * 255 + 0.5))
            out.append(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3))
    return out


def mesh_block(name, obj):
    me = obj.data
    uv = me.uv_layers.active.data if me.uv_layers.active else None
    verts, uvs, index_of, tris = [], [], {}, []
    for poly in me.polygons:
        assert len(poly.loop_indices) == 3
        tri = []
        for li in poly.loop_indices:
            vi = me.loops[li].vertex_index
            co = me.vertices[vi].co
            # Blender is Z up; back to glTF's Y up: (x, z, -y)
            p = (round(co.x * F), round(co.z * F), round(-co.y * F))
            if uv:
                u, v = uv[li].uv
                t = (round(u * F) % F, round((1.0 - v) * F) % F)
            else:
                t = (0, 0)
            key = (p, t)
            if key not in index_of:
                index_of[key] = len(verts)
                verts.append(p)
                uvs.append(t)
            tri.append(index_of[key])
        tris.append(tri)
    if len(verts) > 65535:
        sys.exit(f"{name}: {len(verts)} vertices, more than 16-bit indices hold")
    texels = rgb565_texels(texture(obj))
    b = bytearray()
    b += struct.pack("<16sIIII", name.encode()[:15], len(verts), len(tris), TEX, TEX)
    for p in verts:
        b += struct.pack("<iii", *p)
    for t in uvs:
        b += struct.pack("<ii", *t)
    for t in tris:
        b += struct.pack("<HHH", *t)
    if len(b) % 4:
        b += bytes(4 - len(b) % 4)
    b += struct.pack(f"<{len(texels)}H", *texels)
    print(f"{name}: {len(verts)} vertices, {len(tris)} triangles")
    return b


def main():
    args = sys.argv[sys.argv.index("--") + 1:]
    out, specs = args[0], args[1:]
    blocks = []
    for spec in specs:
        path, _, target = spec.partition(":")
        obj = load(path)
        decimate(obj, int(target or 1000))
        name = os.path.splitext(os.path.basename(path))[0]
        blocks.append(mesh_block(name, obj))
    with open(out, "wb") as f:
        f.write(b"PC27" + struct.pack("<II", 1, len(blocks)))
        for b in blocks:
            f.write(b)
    print(f"wrote {out}: {os.path.getsize(out)} bytes")


main()
