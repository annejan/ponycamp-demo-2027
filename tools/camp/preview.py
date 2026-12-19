# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: MIT
"""Pictures of the camp from Cycles, to judge the set before it is baked.

    blender -b --factory-startup --python tools/camp/preview.py -- out_dir caravan.glb
"""

import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import bpy
from mathutils import Vector

import scene

out, caravan = sys.argv[sys.argv.index("--") + 1:][:2]
t0 = time.time()
scene.build(caravan, quick=True)
scene.cycles(40, 800, 480)
water = scene.mesh_obj("water", [(-3.5, -7, scene.WATER_Z), (5, -7, scene.WATER_Z), (5, -2.4, scene.WATER_Z), (-3.5, -2.4, scene.WATER_Z)],
                       [(0, 1, 2, 3)], scene.mat("water", (0.01, 0.015, 0.02), rough=0.03), "ground")
s = bpy.context.scene
s.view_settings.view_transform = "Filmic"
s.view_settings.exposure = 1.6
cam = bpy.data.objects.new("cam", bpy.data.cameras.new("cam"))
s.collection.objects.link(cam)
s.camera = cam
cam.data.angle = 1.5708
views = {
    "pond": ((1.4, -7.4, 0.55), (0.0, 0.5, 1.1)),
    "fire": ((-2.4, -3.1, 1.1), (0.5, 1.5, 1.0)),
    "high": ((4.0, -5.5, 4.0), (-0.5, 1.5, 0.3)),
    "west": ((3.4, -1.6, 1.4), (-4.0, 1.2, 1.2)),
}
for n, (p, a) in views.items():
    cam.location = p
    cam.rotation_euler = (Vector(a) - Vector(p)).to_track_quat("-Z", "Y").to_euler()
    s.render.filepath = os.path.join(out, n + ".png")
    bpy.ops.render.render(write_still=True)
    print("PREVIEW", n, round(time.time() - t0, 1), "s")
