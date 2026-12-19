# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: MIT
"""Packs what bake.py made into data/set.bin for src/campset.c.

    python3 tools/camp/pack.py bake_dir data/story

Writes set.bin, and, once their light is baked, dark.bin (a power cut: only
the moon) and dawn.bin, at half the resolution. Exposure and colour are settled here, so a change of mood needs no new bake.
Layout (little endian, everything 64-byte aligned):
    "PCS1", u32 textures, chunks, cards, bulbs, lanterns
    per texture: u32 w, h, levels, bits, offset[6]
    per chunk:   u32 vertices' offset, triangles' offset, nv, nt, texture,
                 mode, two_sided; f32 density, sphere[4]
    cards (16 f32 each: render_card_t), bulbs (4 f32), lanterns (3 f32),
    41 x 41 f32: the ground's height, each half metre from -10, -10
dark.bin, dawn.bin: "PCA1", u32 textures, cards; the textures as above (w 0:
take set.bin's; offset 0: no such level); per card its 6 f32 of light
"""

import os
import struct
import sys

import numpy as np

src, dst = sys.argv[1:3]
os.makedirs(dst, exist_ok=True)
rng = np.random.default_rng(1)
G = np.load(src + "/geo.npz")
NIGHT, FIRE = 9.0, 3.2  # exposure of the two groups of light
OPAQUE, GROUND, CUTOUT, SKY, WATER = range(5)


def show(c, e, sat=1.12):
    """Linear light to what the panel gets: a soft shoulder, gamma, a bit more colour."""
    c = np.maximum(c.astype(np.float32), 0) * e
    c = 1 - np.exp(-c)
    c = np.power(c, 1 / 2.2)
    g = c.mean(-1, keepdims=True)
    return np.clip(g + (c - g) * sat, 0, 1)


def half(a):
    h, w = a.shape[0] // 2 * 2, a.shape[1] // 2 * 2
    a = a[:h, :w]
    return (a[0::2, 0::2] + a[1::2, 0::2] + a[0::2, 1::2] + a[1::2, 1::2]) / 4


def q565(c):
    """RGB 0..1 to RGB565, dithered by noise."""
    n = rng.random(c.shape, np.float32)
    v = np.floor(c * np.array([31, 63, 31], np.float32) + n).astype(np.uint32)
    v = np.minimum(v, np.array([31, 63, 31], np.uint32))
    return v[..., 0] << 11 | v[..., 1] << 5 | v[..., 2]


def texels(night, fire):
    """Two RGB pictures 0..1 in 32 bits, dithered by noise, each colour with
    room above it: src/stage.c lights three colours with one multiplication."""
    def bits(c, top):
        v = np.floor(c * np.array(top, np.float32) + rng.random(c.shape, np.float32)).astype(np.uint32)
        return np.minimum(v, np.array(top, np.uint32))
    n, f = bits(night, (31, 63, 31)), bits(fire, (31, 31, 31))
    return n[..., 2] | n[..., 0] << 11 | n[..., 1] << 21 | f[..., 2] << 5 | f[..., 0] << 16 | f[..., 1] << 27


textures, blob = [], bytearray()


def put(b):
    while len(blob) % 64:
        blob.append(0)
    at = len(blob)
    blob.extend(b)
    return at


def texture(night, fire=None, alpha=None, levels=4, first=0, e=None):
    """night, fire: linear pictures; alpha for cut-outs; first: leave out the levels before it."""
    h, w = night.shape[:2]
    off = []
    a = alpha
    n, f = night.astype(np.float32), None if fire is None else fire.astype(np.float32)
    if a is not None:
        a = a.astype(np.float32)[..., None]
    for l in range(levels):
        if l < first:
            off.append(None)
            n, f, a = half(n), None if f is None else half(f), None if a is None else half(a)
            continue
        if a is not None:
            d = np.maximum(a, 1e-3)
            cn, cf = n / d, f / d
        else:
            cn, cf = n, f
        if fire is None:
            off.append(put(q565(np.clip(cn, 0, 1)).astype("<u2").tobytes()))
        else:
            t = texels(show(cn, e or NIGHT), show(cf, FIRE))
            if a is not None:
                t = np.where(a[..., 0] > (0.42 if l == 0 else 0.36), np.maximum(t, 1), 0)
            off.append(put(t.astype("<u4").tobytes()))
        if l + 1 < levels:
            n = half(n)
            f = None if f is None else half(f)
            a = None if a is None else half(a)
    textures.append((w, h, levels, 16 if fire is None else 32, off))
    return len(textures) - 1


def fill_holes(c, a):
    """What no triangle covers takes the colours round it, for the smaller levels."""
    if min(a.shape) <= 4:
        return np.where(a[..., None] > 0, c / np.maximum(a[..., None], 1e-6), c.mean((0, 1)))
    m = (a > 0.5).astype(np.float32)
    ca = half(c * m[..., None])
    ma = half(m)
    up = fill_holes(ca / np.maximum(ma, 1e-6)[..., None] * (ma > 0)[..., None], (ma > 0).astype(np.float32))
    up = up.repeat(2, 0).repeat(2, 1)
    return np.where(m[..., None] > 0, c, up)


chunks = []


def chunk(co, uv, tri, tex, mode, two, density):
    """co (n, 3) in Blender's axes and uv (n, 2) in texels, both per corner of tri (m, 3, ..)."""
    flat = np.concatenate([co[:, :, [0, 2, 1]], uv], -1).reshape(-1, 5).astype(np.float32)
    u, ix = np.unique(flat, axis=0, return_inverse=True)
    ix = ix.reshape(-1).astype(np.uint16)
    assert len(u) < 8000
    c = (u[:, :3].min(0) + u[:, :3].max(0)) / 2
    r = np.sqrt(((u[:, :3] - c) ** 2).sum(1)).max()
    chunks.append((put(u.tobytes()), put(ix.tobytes()), len(u), len(ix) // 3, tex, mode, two, density, *c, r))


def grid_chunks(co, uv, tri, two, tex, mode, density, cell):
    """Split by place, so that what is out of sight costs nothing."""
    mid = co.mean(1)
    key = np.floor((mid[:, :2] + 100) / cell).astype(int)
    key = key[:, 0] * 10000 + key[:, 1] * 2 + two
    for k in np.unique(key):
        s = key == k
        chunk(co[s], uv[s], None, tex, mode, int(two[s][0]), density)


# ---- the props
Z = np.load(src + "/set.npz")
size = Z["night"].shape[0]
al = Z["night"][..., 3].astype(np.float32)
ts = texture(fill_holes(Z["night"][..., :3].astype(np.float32), al), fill_holes(Z["fire"][..., :3].astype(np.float32), al), levels=3)
co = Z["co"][Z["tri"]]
uv = Z["uv"].astype(np.float32).copy()
uv[..., 1] = 1 - uv[..., 1]
uv *= size
e1, e2 = co[:, 1] - co[:, 0], co[:, 2] - co[:, 0]
t1, t2 = uv[:, 1] - uv[:, 0], uv[:, 2] - uv[:, 0]
area = np.linalg.norm(np.cross(e1, e2), axis=1).sum()
dens = float(np.sqrt(np.abs(t1[:, 0] * t2[:, 1] - t1[:, 1] * t2[:, 0]).sum() / area))
grid_chunks(co, uv, None, Z["two"].astype(int), ts, OPAQUE, dens, 3.0)
print(f"props: {len(co)} triangles, {area / 2:.0f} m2 at {dens:.0f} texels a metre, {len(chunks)} chunks")

# ---- the ground: a fine square and all of it
R = np.load(src + "/ground.npz")
ti = texture(R["inner_night"][..., :3], R["inner_fire"][..., :3], levels=4)
to = texture(half(R["outer_night"][..., :3].astype(np.float32)), half(R["outer_fire"][..., :3].astype(np.float32)), levels=4)
co = G["co"][G["tri"]]
mid = co.mean(1)
for (x, y, s), tex, px, inner in ((G["inner"], ti, 1024, True), (G["outer"], to, 512, False)):
    ins = (np.abs(mid[:, 0] - G["inner"][0]) < G["inner"][2] / 2) & (np.abs(mid[:, 1] - G["inner"][1]) < G["inner"][2] / 2)
    c = co[ins if inner else ~ins]
    uv = np.stack([(c[..., 0] - x + s / 2) / s * px, (y + s / 2 - c[..., 1]) / s * px], -1)
    grid_chunks(c, np.clip(uv, 0.5, px - 0.5), None, np.zeros(len(c), int), tex, GROUND, px / s, 5.0)

# ---- the trees round the camp: a wall of 10 m radius with holes
lat0, lat1 = np.radians(G["lat"])
eye = G["eye"]
K = np.load(src + "/ring.npz")


top = 128  # rows above every tree's crown
assert K["night"][:top, :, 3].max() < 0.5, "a tree reaches higher"
night, fire = K["night"][top:], K["fire"][top:]
tr = texture(night[..., :3], fire[..., :3] * 2.2, night[..., 3], levels=3)
save = lat1
lat1 = lat1 - (lat1 - lat0) * top / 512
H = 512 - top


def wall(tex, mode, w, h, radius, lats, n, density, centre, hi, lo):
    lon = np.linspace(-np.pi, np.pi, n + 1)
    for a in range(0, n, n // 8):
        c, u = [], []
        for i in range(a, a + n // 8):
            for j in range(len(lats) - 1):
                q, t = [], []
                for ii, jj in ((i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1)):
                    q.append((centre[0] + radius * np.sin(lon[ii]), centre[1] + radius * np.cos(lon[ii]), centre[2] + radius * np.tan(lats[jj])))
                    t.append(((lon[ii] + np.pi) / (2 * np.pi) * w, np.clip((hi - lats[jj]) / (hi - lo) * h, 0.5, h - 0.5)))
                c += [(q[0], q[1], q[2]), (q[0], q[2], q[3])]
                u += [(t[0], t[1], t[2]), (t[0], t[2], t[3])]
        chunk(np.array(c, np.float32), np.array(u, np.float32), None, tex, mode, 1, density)


wall(tr, CUTOUT, 2048, H, 10.0, np.radians([-11, 2, 15, 27, 38, np.degrees(lat1)]), 48, 2048 / (2 * np.pi * 10), eye, lat1, lat0)

# ---- the sky: the far forest, mist, the moon, stars; light shafts
F = np.load(src + "/sky.npz")["night"].astype(np.float32)
h, w = F.shape[:2]
lon = (np.arange(w) + 0.5) / w * 2 * np.pi - np.pi
lat = save - (np.arange(h) + 0.5) / h * (save - lat0)
lon, lat = np.meshgrid(lon, lat)
d = np.stack([np.cos(lat) * np.sin(lon), np.cos(lat) * np.cos(lon), np.sin(lat)], -1).astype(np.float32)
m = G["moon"].astype(np.float32)
cosm = np.clip((d * m).sum(-1), -1, 1)
ang = np.degrees(np.arccos(cosm))


def noise2(sx, sy, seed, octaves=5):
    """Smooth noise that wraps round in longitude."""
    out = np.zeros((h, w), np.float32)
    g = np.random.default_rng(seed)
    for o in range(octaves):
        nx, ny = sx * 2 ** o, sy * 2 ** o
        t = g.random((ny + 2, nx), np.float32)
        x, y = np.arange(w) / w * nx, np.arange(h) / h * ny
        xi, yi = x.astype(int), y.astype(int)
        fx, fy = x - xi, y - yi
        fx, fy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
        a = t[np.ix_(yi, xi % nx)] * (1 - fx) + t[np.ix_(yi, (xi + 1) % nx)] * fx
        b = t[np.ix_(yi + 1, xi % nx)] * (1 - fx) + t[np.ix_(yi + 1, (xi + 1) % nx)] * fx
        out += (a * (1 - fy[:, None]) + b * fy[:, None]) * 0.5 ** (o + 1)
    return out


up = np.clip(np.sin(lat), 0, 1)[..., None]
sky = np.array([0.16, 0.22, 0.44], np.float32) * (1 - up) ** 2.2 + np.array([0.030, 0.042, 0.125], np.float32)
# the Milky Way: a band across the sky, from the left up over the camp
band_n = np.array([0.55, -0.35, 0.60], np.float32)
band_n /= np.linalg.norm(band_n)
off = (d @ band_n + 0.06) / 0.20
cloud = noise2(16, 8, 5)
mw = np.exp(-off ** 2) * np.clip(cloud * 1.9 - 0.45, 0, 1)
sky += mw[..., None] * np.array([0.20, 0.19, 0.29], np.float32)
g = np.random.default_rng(4)
star = np.zeros((h, w), np.float32)
p = g.random((h, w))
den = 0.0035 + 0.010 * np.exp(-off ** 2)
star[p < den] = g.random((p < den).sum()) ** 3 * 0.85 + 0.15
for _ in range(60):  # a few bright ones
    y, x = g.integers(0, h - 140), g.integers(0, w - 1)
    star[y, x] = 1.0
    star[y, x + 1] = star[y + 1, x] = 0.45
sky += star[..., None] * np.array([0.9, 0.95, 1.0], np.float32) * np.clip(lat / 0.35, 0, 1)[..., None]
# thin clouds, lit round the moon; the moon and its glow
thin = np.clip(noise2(10, 12, 9) * 2.2 - 0.95, 0, 1) * np.exp(-(ang / 38) ** 2)
sky += thin[..., None] * np.array([0.26, 0.31, 0.46], np.float32)
sky += (np.exp(-ang / 5.5) * 0.55 + np.exp(-ang / 18) * 0.24)[..., None] * np.array([0.72, 0.84, 1.0], np.float32)
disc = np.clip((2.35 - ang) / 0.15, 0, 1)
sky = sky * (1 - disc[..., None]) + disc[..., None] * (np.array([1.0, 0.98, 0.90], np.float32) * (0.80 + 0.30 * noise2(220, 60, 3, 3)[..., None]))
# the forest before it, in mist: thicker low down, blue, brighter under the moon
a = np.clip(F[..., 3:], 0, 1)
tree = show(F[..., :3] / np.maximum(a, 1e-3), NIGHT * 0.9)
mist = np.exp(-np.abs(np.degrees(lat) - 0.5) / 5.5)
az = np.abs(np.degrees(np.arctan2(m[0], m[1]) - lon))
glow = np.exp(-(az / 35) ** 2)
mc = np.array([0.15, 0.21, 0.36], np.float32) * (0.8 + 0.9 * glow[..., None])
k = np.clip(mist * (0.42 + 0.38 * glow) * (0.6 + 0.8 * noise2(14, 18, 21)), 0, 0.85)[..., None]
tree = tree * (1 - k) + mc * k
img = sky * (1 - a) + tree * a
# shafts of moonlight down through the trees
mx, my = np.arctan2(m[0], m[1]), np.arcsin(m[2])
ph = np.arctan2(lon - mx, my - lat)
r = np.hypot(lon - mx, my - lat)
g = np.random.default_rng(12)
ray = sum(np.cos(ph * f + g.random() * 6.3) for f in (9, 17, 26, 41)) / 4
ray = np.clip(ray * 1.5, 0, 1) * np.exp(-((r - 0.45) / 0.30) ** 2) * (np.abs(ph) < 1.2) * np.clip((lat + 0.08) / 0.2, 0, 1)
img += (ray * 0.17)[..., None] * np.array([0.62, 0.78, 1.0], np.float32)
tk = texture(np.clip(img, 0, 1), levels=1)
lat1 = save
lats = np.radians([-15, -8, 0, 8, 17, 27, 38, 50, 62, 74.5])
wall(tk, SKY, 2048, 512, 30.0, lats, 48, 1.0, (0, 0, 0), save, lat0)

# ---- the water: a little wider than the pond, the ground hides its rim
px, py, rx, ry = G["pond"]
n = 20
z = float(G["water"])
pts = [(px + 1.3 * rx * np.cos(2 * np.pi * i / n), py + 1.3 * ry * np.sin(2 * np.pi * i / n), z) for i in range(n)]
c = np.array([((px, py, z), pts[i], pts[(i + 1) % n]) for i in range(n)], np.float32)
chunk(c, np.zeros((n, 3, 2), np.float32), None, ti, WATER, 1, 1.0)

# ---- grass: pictures lit evenly, and for each tuft the light where it stands
C = np.load(src + "/cards.npz")["cards"].astype(np.float32)
alpha = C[..., 3]
alb = C[..., :3]
bright = 1.0 / NIGHT * 1.3
tc = texture(alb * bright, alb * bright * NIGHT / FIRE, alpha, levels=4)
grass = np.array([0.085, 0.16, 0.030], np.float32)  # the ground's grass on average, in bake.py's light


def at(pic, sq, x, y):
    px = pic.shape[0]
    i = int((sq[1] + sq[2] / 2 - y) / sq[2] * px)
    j = int((x - sq[0] + sq[2] / 2) / sq[2] * px)
    r = max(2, int(0.18 / sq[2] * px))
    if not (r <= i < px - r and r <= j < px - r):
        return None
    return pic[i - r:i + r, j - r:j + r, :3].astype(np.float32).mean((0, 1))


def tuft_light(x, y, P, night, e_night):
    kk = []
    for name, e in ((night, e_night), ("fire", FIRE)):
        Q = R if name == "fire" else P
        l = at(Q["inner_" + name], G["inner"], x, y)
        if l is None:
            l = at(Q["outer_" + name], G["outer"], x, y)
        l = l / grass * 0.62
        ref = show(grass[None] * bright * NIGHT / (NIGHT if name != "fire" else FIRE) * 2.2, NIGHT if name != "fire" else FIRE, 1.0)[0]
        kk += list(show((grass * l)[None] * 1.25, e, 1.0)[0] / ref)
    return np.clip(kk, 0.02, 4)


cards = []
for x, y, zz, s, kind in G["tufts"]:
    if (kind >= 6 and x < 0.4 and -7.0 < y < -3.4) or np.hypot(x + 2.5, y + 4.6) < 0.8 or np.hypot(x - 0.3, y + 3.9) < 0.5 or np.hypot(x + 1.2, y + 2.2) < 1.0:
        continue  # not in the way of the pony and the camera
    kind = int(kind)
    u0, v0 = kind % 4 * 128 + 1, kind // 4 * 128 + 1
    ww = s * (0.75 if kind >= 6 else 1.25)
    cards.append((x, zz, y, ww, s, 0.0, u0, v0, u0 + 126, v0 + 126, *tuft_light(x, y, R, "night", NIGHT)))
# near ones share a piece of work
cards.sort(key=lambda q: (int(np.arctan2(q[0], q[2]) * 3), q[2]))


def tex_head(w_, h_, l, bits, off, base):
    return struct.pack("<4I6I", w_, h_, l, bits, *[0 if o is None else o + base for o in off], *([0] * (6 - len(off))))


head = struct.pack("<4s5I", b"PCS3", len(textures), len(chunks), len(cards), len(G["bulbs"]), len(G["lanterns"]))
body = bytearray()
n_head = len(head) + len(textures) * 40 + len(chunks) * 48 + len(cards) * 64 + len(G["bulbs"]) * 16 + len(G["lanterns"]) * 12 + 41 * 41 * 4
base = (n_head + 63) // 64 * 64
for w_, h_, l, bits, off in textures:
    body += tex_head(w_, h_, l, bits, off, base)
for q in chunks:
    body += struct.pack("<7I5f", q[0] + base, q[1] + base, *q[2:7], *q[7:])
for q in cards:
    body += struct.pack("<16f", *q)
for x, y, zz, kind in G["bulbs"]:
    body += struct.pack("<4f", x, zz, y, kind)
for x, y, zz in G["lanterns"]:
    body += struct.pack("<3f", x, zz, y)
body += G["grid"].astype("<f4").tobytes()
out = head + bytes(body)
assert len(out) == n_head
out += bytes(base - n_head) + bytes(blob)
open(dst + "/set.bin", "wb").write(out)
print(f"set.bin: {len(out) / 1e6:.1f} MB, {len(textures)} textures, {len(chunks)} chunks, "
      f"{sum(q[3] for q in chunks)} triangles, {len(cards)} tufts")


def pack_alt(name, light, e):
    """The same textures in another light, without their finest level."""
    if not os.path.exists(src + "/ground_moon_dawn.npz"):
        return
    global textures, blob
    textures, blob = [], bytearray()
    Z2, R2, K2 = (np.load(f"{src}/{p}_moon_dawn.npz") for p in ("set", "ground", "ring"))
    f = lambda a: fill_holes(a.astype(np.float32), al)
    texture(f(Z2[light][..., :3]), f(Z["fire"][..., :3]), levels=3, first=1, e=e)
    texture(R2["inner_" + light][..., :3], R["inner_fire"][..., :3], levels=4, first=1, e=e)
    texture(half(R2["outer_" + light][..., :3].astype(np.float32)), half(R["outer_fire"][..., :3].astype(np.float32)), levels=4, first=1, e=e)
    n2 = K2[light][top:]
    texture(n2[..., :3], fire[..., :3] * 2.2, n2[..., 3], levels=3, first=1, e=e)
    if light == "dawn":
        texture(dawn_sky(e), levels=2, first=1)
    else:
        textures.append((0, 0, 0, 0, []))
    textures.append((0, 0, 0, 0, []))
    n_head = 12 + len(textures) * 40 + len(cards) * 24
    base = (n_head + 63) // 64 * 64
    out = struct.pack("<4s2I", b"PCA3", len(textures), len(cards))
    for w_, h_, l, bits, off in textures:
        out += tex_head(w_, h_, l, bits, off, base)
    for q in cards:
        out += struct.pack("<6f", *tuft_light(q[0], q[2], R2, light, e))
    out += bytes(base - n_head) + bytes(blob)
    open(f"{dst}/{name}.bin", "wb").write(out)
    print(f"{name}.bin: {len(out) / 1e6:.1f} MB")


def dawn_sky(e):
    """Pink over the trees, the sun coming up behind them, mist in the field."""
    f = np.load(src + "/sky_dawn.npz")["dawn"].astype(np.float32)
    v = np.clip(np.sin(lat) / 0.95, 0, 1)[..., None]
    c = [np.array(q, np.float32) for q in ((1.0, 0.66, 0.42), (0.95, 0.56, 0.56), (0.55, 0.50, 0.74), (0.26, 0.36, 0.66))]
    s = np.where(v < 0.18, c[0] + (c[1] - c[0]) * v / 0.18, np.where(v < 0.5, c[1] + (c[2] - c[1]) * (v - 0.18) / 0.32, c[2] + (c[3] - c[2]) * np.clip((v - 0.5) / 0.5, 0, 1)))
    sun = np.array([0.80, -0.45, 0.30], np.float32)
    sun /= np.linalg.norm(sun)
    a = np.degrees(np.arccos(np.clip((d * sun).sum(-1), -1, 1)))
    s = s + (np.exp(-a / 9) * 0.6 + np.exp(-a / 35) * 0.25)[..., None] * np.array([1.0, 0.72, 0.40], np.float32)
    streak = np.clip(noise2(7, 40, 33) * 2.4 - 1.1, 0, 1) * np.clip(np.sin(lat) * 3, 0, 1)
    s = s + streak[..., None] * np.array([0.30, 0.10, 0.06], np.float32)
    al2 = np.clip(f[..., 3:], 0, 1)
    tree = show(f[..., :3] / np.maximum(al2, 1e-3), e)
    k = np.clip(np.exp(-np.abs(np.degrees(lat) - 1) / 8) * 0.75 + 0.18, 0, 0.9)[..., None]
    tree = tree * (1 - k) + np.array([0.86, 0.64, 0.58], np.float32) * k
    return np.clip(s * (1 - al2) + tree * al2, 0, 1)


pack_alt("dark", "moon", NIGHT * 1.15)
pack_alt("dawn", "dawn", 2.5)
