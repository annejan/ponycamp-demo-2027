# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: MIT
"""Makes those who move in the story: deFEEST people, ponies, the goat, the
peacock and the power cable, from tubes and balls, each part stiff on one bone.

    python3 tools/camp/crew.py data/story/crew.bin

Axes as in the demo: x, y up, z forwards; metres. src/crew.c moves the bones.
Layout (little endian): "PCC1", u32 meshes, texture w, h, texture's offset;
per mesh: name[12], u32 bones, nv, nt, offsets of bones, vertices, triangles.
bone: i32 parent, f32 x, y, z from the parent. vertex: f32 x, y, z from its
bone, i8 normal[3], u8 bone, u16 u, v in texels.
"""

import struct
import sys

import numpy as np

W, H = 512, 256
TEX = np.zeros((H, W, 3), np.float32)
rng = np.random.default_rng(3)
cells, cursor = {}, [0, 0, 0]


def cell(name, w, h, fn):
    """A rectangle of the texture, painted by fn(u, v) -> rgb."""
    if cursor[0] + w > W:
        cursor[0], cursor[1] = 0, cursor[1] + cursor[2]
        cursor[2] = 0
    x, y = cursor[0], cursor[1]
    cursor[0] += w
    cursor[2] = max(cursor[2], h)
    assert y + h <= H, "the texture is full"
    u, v = np.meshgrid((np.arange(w) + 0.5) / w, (np.arange(h) + 0.5) / h)
    c = np.empty((h, w, 3), np.float32)
    c[:] = fn(u, v)
    TEX[y:y + h, x:x + w] = np.clip(c, 0, 1)
    cells[name] = (x, y, w, h)


def rgb(h):
    return np.array([int(h[i:i + 2], 16) / 255 for i in (0, 2, 4)], np.float32)


def plain(h, noise=0.05):
    return lambda u, v: rgb(h) * (1 + noise * (rng.random(u.shape)[..., None] - 0.5) * 2)


def mix(a, b, m):
    return a * (1 - m[..., None]) + b * m[..., None]


def plaid(a, b, c):
    def f(u, v):
        x, y = (u * 8) % 1, (v * 4) % 1
        r = mix(np.broadcast_to(rgb(a), (*u.shape, 3)), rgb(b), ((x < 0.5) * 0.5 + (y < 0.5) * 0.5))
        return mix(r, rgb(c), ((np.abs(x - 0.25) < 0.07) | (np.abs(y - 0.25) < 0.07)) * 0.8)
    return f


def stripes(a, b, n=5):
    return lambda u, v: mix(np.broadcast_to(rgb(a), (*u.shape, 3)), rgb(b), ((v * n) % 1 < 0.5).astype(np.float32))


def hoodie(base, mark):
    """A hoodie: a pocket in front (u 0.5), a D with antlers-like feathers on the back (u 0)."""
    def f(u, v):
        c = plain(base, 0.04)(u, v)
        front = (np.abs(u - 0.5) < 0.16) & (np.abs(v - 0.70) < 0.10)
        c = mix(c, rgb(base) * 0.75, front.astype(np.float32))
        zip_ = np.abs(u - 0.5) < 0.012
        c = mix(c, rgb(base) * 1.6 + 0.1, zip_.astype(np.float32))
        b = np.minimum(u, 1 - u) / 0.15
        s = np.where(u < 0.5, 1, -1)
        y = (v - 0.42) / 0.2
        d = (np.hypot(b, y) < 1) & (np.hypot(b, y) > 0.62)
        return mix(c, rgb(mark), (d | ((b < 0.22) & (np.abs(y) < 1))).astype(np.float32))
    return f


def face(skin, brow, mouth="open", beard=None):
    def f(u, v):
        c = np.empty((*u.shape, 3), np.float32)
        c[:] = rgb(skin)
        x, y = (u - 0.5) * 2 * np.pi, (v - 0.52) * np.pi  # angles on the head
        for s in (-1, 1):
            c = mix(c, rgb("e0604a"), np.clip(1 - np.hypot((x - s * 0.62) / 0.34, (y - 0.30) / 0.24), 0, 1) * 0.55)
            e = np.hypot((x - s * 0.36) / 0.17, y / 0.21)
            c = mix(c, rgb("ffffff"), (e < 1).astype(np.float32))
            p = np.hypot((x - s * 0.34) / 0.11, (y - 0.01) / 0.15)
            c = mix(c, rgb("14100e"), (p < 1).astype(np.float32))
            b = (np.abs(x - s * 0.37) < 0.2) & (np.abs(y + 0.32 + 0.1 * np.abs(x - s * 0.37)) < 0.055)
            c = mix(c, rgb(brow), b.astype(np.float32))
        if beard:
            m = (y > 0.22 + 0.5 * np.maximum(0, 0.5 - np.abs(x))) & (np.abs(x) < 1.35)
            c = mix(c, rgb(beard), m.astype(np.float32))
        m = (np.abs(x) < 0.30) & (y > 0.40) & (y < 0.40 + 0.26 * np.sqrt(np.clip(1 - (x / 0.30) ** 2, 0, 1)))
        c = mix(c, rgb("7a1f22"), m.astype(np.float32))
        t = (np.abs(x) < 0.22) & (y > 0.40) & (y < 0.46)
        return mix(c, rgb("ffffff"), t.astype(np.float32))
    return f


SKIN = {"s0": "f0b890", "s1": "d99a6c", "s2": "8a5a3c"}
for k, c in SKIN.items():
    cell(k, 16, 16, plain(c, 0.02))
cell("f0", 64, 32, face("f0b890", "6a3d1c"))
cell("f1", 64, 32, face("d99a6c", "2a1a12", beard="3a2416"))
cell("f2", 64, 32, face("8a5a3c", "1a100c"))
cell("f3", 64, 32, face("f0b890", "b86a28", beard="c8742c"))
cell("hood_black", 64, 64, hoodie("2c2c36", "ffb020"))
cell("hood_pink", 64, 64, hoodie("d83c78", "ffffff"))
cell("hood_teal", 64, 64, hoodie("159a92", "fff2a0"))
cell("plaid_red", 64, 64, plaid("b8242a", "5a1014", "f0c040"))
cell("plaid_blue", 64, 64, plaid("2c5ab8", "142a5a", "e8e8f0"))
cell("stripe", 64, 64, stripes("f2ead8", "2a3a8a", 6))
cell("hivis", 64, 64, lambda u, v: mix(plain("e8f028", 0.03)(u, v), rgb("d8dce0"), ((np.abs(v - 0.45) < 0.06) | (np.abs(v - 0.75) < 0.06)).astype(np.float32)))
cell("hawaii", 64, 64, lambda u, v: mix(plain("f07828", 0.03)(u, v), rgb("fff0c8"), (np.sin(u * 44) * np.sin(v * 30 + np.sin(u * 20)) > 0.45).astype(np.float32)))
for n_, c_ in dict(denim="3a5078", dark="26242c", khaki="8a7648", red="c8302c", yellow="f0c020", green="3c8a3c", brown="5a3820", blond="e8c060",
                   black="17151a", white="f4efe6", pink="f070a8", orange="f08020", grey="90909c", metal="c8ccd4", mate="b0682c", blue="2a60d0",
                   cream="f2e2c4", tan="c89860", chestnut="8a4a24", hoof="3a3028", muzzle="d8b8a0", horn="b8a888", teal="18a098", eye="0c0a10",
                   beak="c0a060", cyan="28c0e0", purple="8040c0", gold="e0b040", nostril="6a4a40", slblack="2c2c36", slpink="d83c78", slteal="159a92").items():
    cell(n_, 16, 16, plain(c_, 0.05))
cell("patch", 64, 64, lambda u, v: mix(plain("f4efe6", 0.03)(u, v), rgb("3a2a26"), (np.sin(u * 9 + 1) + np.sin(v * 8 + u * 5) > 0.35).astype(np.float32)))
cell("goat", 64, 64, lambda u, v: mix(plain("efe8da", 0.06)(u, v), rgb("6a4a34"), ((v > 0.55) & (v < 0.8)).astype(np.float32)))


def fan(u, v):
    x, y = (u - 0.5) * 2, 1 - v
    r, a = np.hypot(x, y), np.arctan2(x, y)
    c = np.empty((*u.shape, 3), np.float32)
    c[:] = rgb("0e7a50")
    ray = np.abs(np.sin(a * 14))
    c = c * (0.65 + 0.5 * ray[..., None])
    for ring, n in ((0.88, 12), (0.68, 9), (0.48, 6)):
        k = a / (np.pi / 2) * n
        j = np.round(k * 0.999)
        dx, dy = (k - j) * (np.pi / 2) / n * ring, r - ring
        q = np.hypot(dx, dy * 0.8) / 0.075
        for lim, h in ((1.0, "e0a030"), (0.72, "30d0d8"), (0.42, "16186a")):
            c = mix(c, rgb(h), (q < lim).astype(np.float32))
    return c


cell("fan", 128, 64, fan)
print("texture used to row", cursor[1] + cursor[2])

# ---------------------------------------------------------------- bodies


class Body:
    def __init__(self, name, q=1.0):
        self.name, self.q = name, q
        self.bones, self.at = [], []
        self.names = {}
        self.v, self.n, self.b, self.uv, self.t = [], [], [], [], []

    def bone(self, name, parent, p):
        self.names[name] = len(self.bones)
        pi = self.names[parent] if parent else -1
        p = np.array(p, np.float32)
        self.bones.append((pi, p - (self.at[pi] if parent else 0)))
        self.at.append(p)

    def tube(self, bone, path, cellname, segs=8, cap=2, flip=False, side=(1, 0, 0)):
        """path: (x, y, z, rx[, ry]) per ring; round at both ends when cap. side:
        where the ring's rx points. u 0.5 is at the front (+z) of an upright tube."""
        round_ = segs
        segs = max(4, int(round(segs * self.q)))
        cap = max(1, int(round(cap * self.q))) if cap else 0
        if self.q < 0.4:
            thick = max(max(q[3] for q in path), max(q[4] if len(q) > 4 else 0 for q in path)) > 0.08
            segs, cap = 3 if self.q < (0.25 if not thick else 0.22) else 4 if cap or self.q < 0.25 else 5, 0
        P = np.array([q[:3] for q in path], np.float32)
        RX = np.array([q[3] for q in path], np.float32)
        RY = np.array([q[4] if len(q) > 4 else q[3] for q in path], np.float32)
        if self.q < 0.7 and len(P) > 3:  # the coarse copy: fewer rings
            widest = 1 + int(np.argmax((RX * RY)[1:-1]))
            keep = {0, widest, len(P) - 1}  # with its widest
            if self.q > 0.25 and RX.max() > 0.08:  # a hat that ends in a point is round, not a cone
                if RX[-1] < RX.max() * 0.4: keep.add((widest + len(P)) // 2)
                if RX[0] < RX.max() * 0.4: keep.add(widest // 2)
            keep = sorted(keep)
            P, RX, RY = P[keep], RX[keep], RY[keep]
        # fewer corners, as much area: no thinner, and nothing shows through
        wide = np.sqrt((2 * np.pi / segs) / np.sin(2 * np.pi / segs) / ((2 * np.pi / round_) / np.sin(2 * np.pi / round_)))
        RX, RY = RX * wide, RY * wide
        T = np.gradient(P, axis=0) if len(P) > 2 else np.repeat((P[-1] - P[0])[None], len(P), 0)
        T /= np.maximum(np.linalg.norm(T, axis=1, keepdims=True), 1e-6)
        rings = []
        for i in range(len(P)):
            s = np.array(side, np.float32)
            s = s - T[i] * (s @ T[i])
            s /= np.linalg.norm(s)
            f = np.cross(s, T[i])
            rings.append((P[i], s, f, T[i], RX[i], RY[i]))
        full = []
        if cap:
            p, s, f, t, rx, ry = rings[0]
            r = min(rx, ry)
            for k in range(cap):
                a = (k + 0.02) / cap * np.pi / 2
                full.append((p - t * r * np.cos(a), s, f, rx * np.sin(a), ry * np.sin(a)))
        full += [(p, s, f, rx, ry) for p, s, f, t, rx, ry in rings]
        if cap:
            p, s, f, t, rx, ry = rings[-1]
            r = min(rx, ry)
            for k in range(cap - 1, -1, -1):
                a = (k + 0.02) / cap * np.pi / 2
                full.append((p + t * r * np.cos(a), s, f, rx * np.sin(a), ry * np.sin(a)))
        x0, y0, cw, ch = cells[cellname]
        L = np.cumsum([0] + [np.linalg.norm(full[i + 1][0] - full[i][0]) + 1e-4 for i in range(len(full) - 1)])
        L /= L[-1]
        base = sum(len(q) for q in self.v)
        vs, uv = [], []
        for i, (p, s, f, rx, ry) in enumerate(full):
            for j in range(segs + 1):
                a = 2 * np.pi * j / segs + np.pi  # from the back round
                vs.append(p + s * rx * np.sin(a) + f * ry * np.cos(a))
                # two texels in from the cell's edge: the small levels and the dither read past it
                uv.append((x0 + 2 + (cw - 4) * j / segs, y0 + 2 + (ch - 4) * (1 - L[i])))
        vs = np.array(vs, np.float32)
        tri = []
        m = segs + 1
        for i in range(len(full) - 1):
            for j in range(segs):
                a, b, c, d_ = i * m + j, i * m + j + 1, (i + 1) * m + j + 1, (i + 1) * m + j
                tri += [(a, b, c), (a, c, d_)]
        for ring, rev in ((0, True), (len(full) - 1, False)):  # close the little holes
            for j in range(1, segs - 1):
                q = (ring * m, ring * m + j, ring * m + j + 1)
                tri.append(q[::-1] if rev else q)
        self.add(bone, vs, np.array(uv, np.float32), np.array(tri), base)

    def add(self, bone, vs, uv, tri, base=None):
        base = sum(len(q) for q in self.v) if base is None else base
        e1, e2 = vs[tri[:, 1]] - vs[tri[:, 0]], vs[tri[:, 2]] - vs[tri[:, 0]]
        fn = np.cross(e1, e2)
        # one normal for one place
        key = np.unique(np.round(vs, 4), axis=0, return_inverse=True)[1].reshape(-1)
        acc = np.zeros((key.max() + 1, 3), np.float64)
        for k in range(3):
            np.add.at(acc, key[tri[:, k]], fn)
        n = acc[key]
        n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-9)
        # outwards
        c = vs.mean(0)
        if (n * (vs - c)).sum() < 0:
            n, tri = -n, tri[:, ::-1]
        bi = self.names[bone]
        self.v.append(vs - self.at[bi])
        self.n.append(n)
        self.b.append(np.full(len(vs), bi))
        self.uv.append(uv)
        self.t.append(tri + base)

    def ball(self, bone, p, r, cellname, segs=8, rings=5, axis=(0, 1, 0), side=(1, 0, 0)):
        """An ellipsoid: r = (rx, along the axis, rz)."""
        if self.q < 0.25 and max(r) < 0.045:
            return  # too small for a shadow
        rings = max(3 if self.q < 0.25 else 4, int(round((rings + 1) * self.q)))
        ax = np.array(axis, np.float32) / np.linalg.norm(axis)
        path = []
        for i in range(rings):
            a = np.pi * (0.01 + 0.98 * i / (rings - 1))
            q = np.array(p) - ax * r[1] * np.cos(a)
            path.append((*q, r[0] * np.sin(a), r[2] * np.sin(a)))
        s = self.q
        self.q = max(s, 0.75) if s > 0.4 else 0.5 if s > 0.25 and min(r) > 0.08 else s  # heads stay round
        self.tube(bone, path, cellname, segs, 0, side=side)
        self.q = s

    def done(self):
        return (np.concatenate(self.v), np.concatenate(self.n), np.concatenate(self.b), np.concatenate(self.uv), np.concatenate(self.t))


def person(name, q, skin, facecell, top, legs, boots, hair=None, hat=None, slim=1.0, belly=0.0, hold=None, sleeves=None):
    """1.75 m, a big head, wide boots: clear from far away."""
    b = Body(name, q)
    sleeves = sleeves or top
    b.bone("root", None, (0, 0.82, 0))
    b.bone("torso", "root", (0, 0.90, 0))
    b.bone("head", "torso", (0, 1.36, 0))
    for s, n in ((-1, "L"), (1, "R")):
        b.bone("arm" + n, "torso", (s * 0.215 * slim, 1.27, 0))
        b.bone("fore" + n, "arm" + n, (s * 0.235 * slim, 1.02, 0))
        b.bone("leg" + n, "root", (s * 0.10, 0.82, 0))
        b.bone("shin" + n, "leg" + n, (s * 0.11, 0.45, 0))
    w = slim
    b.tube("root", [(0, 0.74, 0, .155 * w, .118 + belly * .6), (0, 0.90, 0, .160 * w, .122 + belly * .8)], legs, 10, 1)
    b.tube("torso", [(0, 0.84, 0, .176 * w, .136 + belly), (0, 0.93, .01, .175 * w + belly * .6, .135 + belly), (0, 1.08, .01, .185 * w + belly * .3, .14 + belly * .6),
                     (0, 1.22, 0, .205 * w, .135), (0, 1.31, 0, .15 * w, .105), (0, 1.36, 0, .075, .075)], top, 10, 0)
    b.tube("torso", [(-.10, 1.335, -.075, .055), (0, 1.315, -.115, .065), (.10, 1.335, -.075, .055)], top, 6, 1, side=(0, 1, 0))  # the hood
    for s, n in ((-1, "L"), (1, "R")):
        x = s * 0.215 * w
        b.tube("arm" + n, [(x, 1.265, 0, .068), (x + s * .012, 1.14, 0, .062), (x + s * .02, 1.02, 0, .054)], sleeves, 7, 2)
        b.tube("fore" + n, [(x + s * .02, 1.02, 0, .054), (x + s * .02, .86, .02, .048)], sleeves, 7, 1)
        b.ball("fore" + n, (x + s * .02, .785, .03), (.05, .062, .05), skin, 7, 4)
        b.tube("leg" + n, [(s * .095, .80, 0, .098, .105), (s * .105, .62, 0, .085, .09), (s * .11, .45, 0, .07, .075)], legs, 8, 1)
        b.tube("shin" + n, [(s * .11, .45, 0, .07, .073), (s * .112, .22, 0, .064, .068)], legs, 8, 1)
        b.tube("shin" + n, [(s * .113, .06, -.015, .078, .085), (s * .113, .16, -.01, .074, .078), (s * .113, .27, 0, .077, .08)], boots, 8, 1)
        b.ball("shin" + n, (s * .118, .055, .075), (.073, .105, .055), boots, 8, 4, axis=(0, 0, 1))
    b.ball("head", (0, 1.535, .01), (.148, .175, .155), facecell, 12, 7)
    b.ball("head", (0, 1.515, .165), (.026, .030, .028), skin, 5, 3)  # the nose
    for s in (-1, 1):
        b.ball("head", (s * .150, 1.525, 0), (.022, .04, .03), skin, 5, 3)
    if hair:
        kind, c = hair
        if kind == "short":
            b.ball("head", (0, 1.595, -.025), (.160, .135, .165), c, 10, 5)
        elif kind == "long":
            b.ball("head", (0, 1.59, -.025), (.163, .14, .168), c, 10, 5)
            b.tube("head", [(0, 1.58, -.09, .15, .09), (0, 1.40, -.11, .155, .075), (0, 1.22, -.13, .12, .05)], c, 9, 1)
        elif kind == "mohawk":
            b.tube("head", [(0, 1.64, .12, .030, .05), (0, 1.725, .06, .034, .085), (0, 1.745, -.03, .034, .10), (0, 1.69, -.12, .034, .09), (0, 1.56, -.165, .028, .05)], c, 6, 1)
        elif kind == "bun":
            b.ball("head", (0, 1.59, -.025), (.162, .14, .165), c, 10, 5)
            b.ball("head", (0, 1.76, -.06), (.065, .06, .065), c, 7, 4)
        elif kind == "beard":
            b.ball("head", (0, 1.595, -.028), (.160, .135, .165), c, 10, 5)
            b.tube("head", [(0, 1.45, .085, .115, .07), (0, 1.37, .11, .09, .055), (0, 1.29, .11, .045, .035)], c, 8, 1)
    if hat:
        kind, c, c2 = hat
        if kind == "beanie":
            b.tube("head", [(0, 1.600, -.01, .166, .174), (0, 1.655, -.012, .162, .168), (0, 1.72, -.015, .12, .125), (0, 1.755, -.02, .05, .05)], c, 10, 1)
            b.tube("head", [(0, 1.590, -.01, .174, .182), (0, 1.635, -.01, .174, .182)], c2, 10, 0)
            b.ball("head", (0, 1.80, -.02), (.048, .045, .048), c2, 6, 3)
        elif kind == "cowboy":
            b.tube("head", [(0, 1.635, 0, .30, .27), (0, 1.650, 0, .30, .27)], c, 12, 0)
            b.tube("head", [(0, 1.64, 0, .165, .175), (0, 1.74, 0, .145, .155), (0, 1.80, 0, .11, .13)], c, 10, 1)
            b.tube("head", [(0, 1.648, 0, .172, .182), (0, 1.685, 0, .168, .178)], c2, 10, 0)
        elif kind == "cap":
            b.tube("head", [(0, 1.600, -.01, .165, .172), (0, 1.68, -.012, .145, .15), (0, 1.725, -.015, .08, .08)], c, 10, 1)
            b.ball("head", (0, 1.605, .20), (.12, .10, .018), c2, 8, 3, axis=(0, 0, 1))
        elif kind == "phones":
            b.tube("head", [(-.165, 1.55, 0, .022), (-.13, 1.70, 0, .022), (0, 1.755, 0, .022), (.13, 1.70, 0, .022), (.165, 1.55, 0, .022)], c, 5, 0, side=(0, 0, 1))
            for s in (-1, 1):
                b.ball("head", (s * .175, 1.53, 0), (.06, .035, .06), c2, 7, 3, axis=(1, 0, 0), side=(0, 1, 0))
    if hold:
        x = 0.235 * w
        if hold == "mate":  # a bottle
            b.tube("foreR", [(x, .74, .075, .036), (x, .86, .075, .036), (x, .92, .075, .016), (x, .99, .075, .014)], "mate", 6, 0)
        elif hold == "glow":
            b.tube("foreR", [(x, .72, .06, .014), (x, 1.02, .06, .014)], "cyan", 5, 1)
            b.tube("foreL", [(-x, .72, .06, .014), (-x, 1.02, .06, .014)], "pink", 5, 1)
    return b


def horse(name, q, coat, mane, legs, muzzle, scale=1.0, blaze=None, goat=False):
    """A Shetland pony, 0.85 m at the withers: round, a mane over its eyes."""
    b = Body(name, q)
    S = scale
    k = lambda *p: tuple(v * S for v in p)
    th = 0.8 if goat else 1.0
    b.bone("root", None, k(0, .60, 0))
    b.bone("neck", "root", k(0, .74, .34))
    hp = (0, 1.08, .56) if not goat else (0, 1.00, .50)
    b.bone("head", "neck", k(*hp))
    b.bone("tail", "root", k(0, .74, -.46))
    b.bone("tail2", "tail", k(0, .56, -.58))
    for n, x, z in (("fL", -.135, .30), ("fR", .135, .30), ("bL", -.14, -.33), ("bR", .14, -.33)):
        b.bone(n, "root", k(x * th, .52, z))
        b.bone(n + "2", n, k(x * th, .27, z + (0 if n[0] == "f" else -.02)))
    b.bone("earL", "head", k(hp[0] - .07, hp[1] + .12, hp[2] - .04))
    b.bone("earR", "head", k(hp[0] + .07, hp[1] + .12, hp[2] - .04))
    b.tube("root", [k(0, .64, -.46, .11 * th, .12), k(0, .64, -.38, .20 * th, .20), k(0, .62, -.24, .25 * th, .245), k(0, .60, -.02, .262 * th, .255),
                    k(0, .61, .18, .25 * th, .25), k(0, .64, .34, .205 * th, .22), k(0, .67, .43, .12 * th, .14)], coat, 12, 1)
    nk = .75 if goat else 1.0
    b.tube("neck", [k(0, .66, .28, .155 * nk, .20 * nk), k(0, .84, .40, .125 * nk, .175 * nk), k(0, 1.0, .50, .10 * nk, .145 * nk), k(hp[0], hp[1] + .02, hp[2], .092 * nk, .115 * nk)], coat, 10, 1)
    hx, hy, hz = hp
    g = .82 if goat else 1.0
    b.tube("head", [k(0, hy + .05, hz - .03, .115 * g, .125 * g), k(0, hy + .01, hz + .10, .118 * g, .125 * g), k(0, hy - .05, hz + .22, .092 * g, .098 * g),
                    k(0, hy - .09, hz + .32, .080 * g, .080 * g)], coat, 10, 2)
    b.ball("head", k(0, hy - .105, hz + .36), k(.088 * g, .085, .082 * g), muzzle, 9, 5, axis=(0, -.35, 1))
    for s in (-1, 1):
        b.ball("head", k(s * .046 * g, hy - .075, hz + .425), k(.011, .015, .012), "nostril", 5, 3)  # nostrils
        b.ball("head", k(s * .112 * g, hy + .060, hz + .135), k(.030, .052, .048), "eye", 8, 5)
        b.ball("head", k(s * .136 * g, hy + .085, hz + .160), k(.010, .015, .013), "white", 5, 3)
    if blaze:
        b.tube("head", [k(0, hy + .135, hz + .06, .035, .03), k(0, hy + .085, hz + .18, .030, .028), k(0, hy + .015, hz + .29, .035, .025)], blaze, 6, 1)
    for s, n in ((-1, "earL"), (1, "earR")):
        x, y, z = hx + s * .07, hy + .12, hz - .04
        if goat:
            b.tube(n, [k(x, y - .03, z, .02, .03), k(x + s * .09, y - .05, z, .032, .02), k(x + s * .16, y - .09, z, .012, .01)], coat, 6, 1, side=(0, 0, 1))
        else:
            b.tube(n, [k(x, y - .02, z, .040, .026), k(x + s * .008, y + .06, z, .034, .02), k(x + s * .012, y + .135, z + .01, .010, .008)], coat, 6, 1)
    if goat:
        for s in (-1, 1):
            b.tube("head", [k(s * .035, hy + .15, hz + .0, .026), k(s * .055, hy + .25, hz - .05, .022), k(s * .085, hy + .31, hz - .14, .014), k(s * .11, hy + .31, hz - .21, .006)], "horn", 6, 1)
        b.tube("head", [k(0, hy - .16, hz + .30, .032, .026), k(0, hy - .25, hz + .29, .022, .018), k(0, hy - .32, hz + .30, .006)], "white", 6, 1)
        b.tube("tail", [k(0, .76, -.46, .035), k(0, .84, -.53, .03), k(0, .90, -.56, .010)], "white", 6, 1)
    else:
        # the mane falls to one side; the forelock hangs between the ears
        for i, (y, z, r) in enumerate(((1.22, .47, .062), (1.14, .41, .070), (1.04, .34, .075), (.94, .28, .075), (.85, .22, .068))):
            b.tube("neck", [k(.005, y, z, r, .05), k(.085, y - .045, z + .015, r, .045), k(.135, y - .15, z + .025, r * .9, .034), k(.15, y - .25 - .02 * (i % 2), z + .03, r * .45, .018)],
                   mane, 6, 1, side=(0, .45, 1))
        b.tube("head", [k(0, hy + .19, hz - .05, .055, .05), k(0, hy + .185, hz + .05, .062, .035), k(.015, hy + .13, hz + .15, .050, .028), k(.025, hy + .05, hz + .225, .020, .012)], mane, 7, 1)
        b.tube("tail", [k(0, .75, -.45, .045), k(0, .72, -.55, .065), k(0, .56, -.59, .072)], mane, 7, 1)
        b.tube("tail2", [k(0, .57, -.59, .072), k(0, .38, -.60, .075), k(0, .20, -.585, .045), k(0, .12, -.575, .015)], mane, 7, 1)
    lt = .72 if goat else 1.0
    for n, x, z in (("fL", -.135, .30), ("fR", .135, .30), ("bL", -.14, -.33), ("bR", .14, -.33)):
        x *= th
        back = n[0] == "b"
        z2 = z + (0 if not back else -.02)
        b.tube(n, [k(x, .56, z, (.105 if back else .088) * lt, (.135 if back else .10) * lt), k(x, .41, z, .07 * lt, .082 * lt), k(x, .27, z2, .052 * lt, .056 * lt)], coat, 8, 1)
        b.tube(n + "2", [k(x, .27, z2, .052 * lt, .056 * lt), k(x, .14, z2, .046 * lt, .048 * lt), k(x, .085, z2 + .005, .064 * lt, .066 * lt)], legs, 8, 1)
        b.tube(n + "2", [k(x, .005, z2 + .015, .072 * lt, .078 * lt), k(x, .07, z2 + .01, .060 * lt, .064 * lt)], "hoof", 8, 0)
    return b


def peacock(name, q):
    b = Body(name, q)
    b.bone("root", None, (0, .36, 0))
    b.bone("neck", "root", (0, .44, .14))
    b.bone("head", "neck", (0, .78, .22))
    b.bone("fan", "root", (0, .42, -.12))
    b.bone("train", "root", (0, .42, -.16))
    b.ball("root", (0, .38, 0), (.115, .21, .13), "blue", 9, 6, axis=(0, .25, 1))
    b.tube("neck", [(0, .42, .13, .078), (0, .56, .20, .052), (0, .68, .20, .040), (0, .78, .21, .038)], "blue", 8, 1)
    b.ball("head", (0, .81, .225), (.046, .048, .058), "blue", 8, 5)
    b.tube("head", [(0, .805, .27, .016), (0, .795, .33, .004)], "beak", 5, 0)
    for s in (-1, 1):
        b.ball("head", (s * .042, .82, .245), (.008, .012, .012), "white", 5, 3)
        b.ball("head", (s * .048, .82, .248), (.005, .007, .007), "eye", 4, 3)
        b.tube("root", [(s * .05, .30, .0, .018), (s * .05, .02, .0, .012)], "beak", 5, 0)
        b.ball("root", (s * .05, .012, .035), (.03, .06, .012), "beak", 5, 3, axis=(0, 0, 1))
    for a in (-.5, 0, .5):
        b.tube("head", [(0, .85, .215, .004), (a * .06, .92, .20 - .02 * abs(a), .004)], "teal", 4, 0)
        b.ball("head", (a * .06, .93, .20 - .02 * abs(a)), (.012, .014, .012), "cyan", 5, 3)
    b.tube("train", [(0, .42, -.14, .07, .06), (0, .33, -.45, .11, .05), (0, .20, -.85, .13, .035), (0, .10, -1.15, .06, .02)], "fan", 8, 1)
    # the fan: half a disc, both sides
    n = 18 if q > .7 else 9
    x0, y0, cw, ch = cells["fan"]
    vs, uv, tri = [(0, .40, -.12)], [(x0 + cw / 2, y0 + ch - .6)], []
    for i in range(n + 1):
        a = np.pi * (i / n - .5) * 1.04
        for r, rr in ((.98 if i % 2 else .92, 1.0),):
            vs.append((np.sin(a) * r, .40 + np.cos(a) * r, -.12 - .10 * np.cos(a) * r))
            uv.append((x0 + .6 + (np.sin(a) * .5 * .985 + .5) * (cw - 1.2), y0 + .6 + (1 - max(0, np.cos(a)) * .985) * (ch - 1.2)))
    for i in range(n):
        tri.append((0, i + 1, i + 2))
    v = np.array(vs, np.float32)
    t = np.array(tri)
    for side in (1, -1):
        base = sum(len(z) for z in b.v)
        b.v.append(v - b.at[b.names["fan"]] + np.array([0, 0, side * .006], np.float32))
        b.n.append(np.repeat(np.array([[0, .1, side]]) / np.hypot(1, .1), len(v), 0))
        b.b.append(np.full(len(v), b.names["fan"]))
        b.uv.append(np.array(uv, np.float32))
        b.t.append((t if side > 0 else t[:, ::-1]) + base)
    return b


def power(name, q):
    """The power box by the bar, and the cable that runs from it."""
    b = Body(name, q)
    b.bone("root", None, (0, 0, 0))
    b.tube("root", [(0, .02, 0, .24, .19), (0, .36, 0, .24, .19)], "orange", 4, 0)
    b.tube("root", [(0, .36, 0, .26, .21), (0, .42, 0, .22, .17)], "dark", 4, 0)
    b.tube("root", [(0, .44, -.1, .02), (0, .50, 0, .02), (0, .44, .1, .02)], "metal", 5, 0)
    for i, c in enumerate(("red", "blue", "red")):
        b.ball("root", (-.1 + i * .1, .26, .145), (.032, .03, .032), c, 7, 3, axis=(0, 0, 1))
    return b


def cable(name, q, pts):
    b = Body(name, q)
    b.bone("root", None, (0, 0, 0))
    b.tube("root", [(*p, .017) for p in pts], "orange", 5, 0, side=(0, 1, 0))
    return b


CREW = [
    ("ann", dict(skin="s0", facecell="f0", top="hood_black", sleeves="slblack", legs="denim", boots="yellow", hair=("long", "chestnut"), hat=("beanie", "red", "white"), slim=.94)),
    ("bob", dict(skin="s1", facecell="f1", top="plaid_red", legs="denim", boots="brown", hair=("beard", "brown"), hat=("cowboy", "tan", "brown"), belly=.045, hold="mate")),
    ("cas", dict(skin="s2", facecell="f2", top="hood_teal", sleeves="slteal", legs="dark", boots="white", hair=("short", "black"), hat=("phones", "black", "red"))),
    ("dee", dict(skin="s0", facecell="f0", top="hood_pink", sleeves="slpink", legs="dark", boots="green", hair=("bun", "pink"), slim=.92, hold="glow")),
    ("eli", dict(skin="s0", facecell="f3", top="hivis", legs="khaki", boots="brown", hair=("beard", "orange"), slim=1.06, belly=.03)),
    ("fox", dict(skin="s1", facecell="f0", top="stripe", legs="red", boots="black", hair=("mohawk", "green"), slim=.96)),
    ("gus", dict(skin="s0", facecell="f3", top="hawaii", legs="khaki", boots="yellow", hair=("beard", "grey"), hat=("cap", "blue", "white"), belly=.07, hold="mate", sleeves="s0")),
    ("hal", dict(skin="s2", facecell="f2", top="plaid_blue", legs="denim", boots="black", hair=("long", "black"), slim=.95)),
]
makers = [(n, lambda q, n=n, k=k: person(n, q, **k)) for n, k in CREW]
makers += [
    ("pony", lambda q: horse("pony", q, "cream", "white", "white", "muzzle", .92)),
    ("brown", lambda q: horse("brown", q, "chestnut", "black", "dark", "black", 1.12, blaze="white")),
    ("patch", lambda q: horse("patch", q, "patch", "black", "white", "muzzle", 1.06)),
    ("goat", lambda q: horse("goat", q, "goat", "white", "brown", "white", .80, goat=True)),
    ("peacock", lambda q: peacock("peacock", q)),
    ("power", lambda q: power("power", q)),
    ("cable", lambda q: cable("cable", q, [(0, .20, .16), (.02, .03, .35), (.15, .02, .6), (.05, .02, .9), (-.15, .02, 1.2), (-.1, .05, 1.5), (0, .30, 1.72), (0, .50, 1.80)])),
    ("cable2", lambda q: cable("cable2", q, [(0, .20, .16), (.02, .03, .35), (.15, .02, .6), (.05, .02, .9), (-.15, .02, 1.2), (-.1, .03, 1.5)])),
]

blob = bytearray()


def put(b):
    while len(blob) % 16:
        blob.append(0)
    at = len(blob)
    blob.extend(b)
    return at


t = np.floor(TEX * np.array([31, 63, 31]) + .5).astype(np.uint16)
tex_at = put((t[..., 0] << 11 | t[..., 1] << 5 | t[..., 2]).astype("<u2").tobytes())
heads = []
for name, fn in makers:
    for suffix, q in (("", 1.0), ("#", 0.5), ("##", 0.3), ("###", 0.24), ("sh", 0.2)):  # the last one only throws the shadow
        b = fn(q)
        v, n, bi, uv, tr = b.done()
        if suffix == "sh":  # a shadow needs places only: one vertex for each
            _, at, back = np.unique(np.column_stack([bi, np.round(v, 3)]), axis=0, return_index=True, return_inverse=True)
            v, n, bi, uv, tr = v[at], n[at], bi[at], uv[at], back.reshape(-1)[tr]
            tr = tr[(tr[:, 0] != tr[:, 1]) & (tr[:, 1] != tr[:, 2]) & (tr[:, 0] != tr[:, 2])]
        bones = b"".join(struct.pack("<i3f", p, *o) for p, o in b.bones)
        rec = np.zeros(len(v), np.dtype([("p", "<f4", 3), ("n", "i1", 3), ("b", "u1"), ("uv", "<u2", 2)]))
        rec["p"], rec["n"], rec["b"], rec["uv"] = v, np.round(n * 127), bi, np.clip(np.floor(uv), 0, 511)
        heads.append((name + suffix, len(b.bones), len(v), len(tr), put(bones), put(rec.tobytes()), put(tr[:, ::-1].astype("<u2").tobytes())))
        if suffix != "#" or name in ("ann", "pony"):
            print(f"{name + suffix}: {len(v)} vertices, {len(tr)} triangles, {len(b.bones)} bones")
base = (20 + len(heads) * 36 + 63) // 64 * 64
out = struct.pack("<4s4I", b"PCC3", len(heads), W, H, tex_at + base)
for h in heads:
    out += struct.pack("<12s6I", h[0].encode(), *h[1:4], *[q + base for q in h[4:]])
out += bytes(base - len(out)) + bytes(blob)
open(sys.argv[1], "wb").write(out)
print(f"{sys.argv[1]}: {len(out) / 1e6:.2f} MB")
try:
    from PIL import Image
    Image.fromarray((TEX * 255).astype(np.uint8)).resize((1536, 768), 0).save(sys.argv[2]) if len(sys.argv) > 2 else None
except ImportError:
    pass
