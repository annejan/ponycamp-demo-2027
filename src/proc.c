// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// Procedural meshes. Faces are listed counter-clockwise as seen from
// outside, with y up and z away from the viewer, as the converted glTF
// meshes are after the loader's Z mirror (scene.c, demo_mesh_prepare).

#include "proc.h"

#ifdef ESP_PLATFORM
// Meshes and textures to PSRAM (see scene.c)
#include "esp_heap_caps.h"
#define PS_CAPS       (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
#define malloc(n)     heap_caps_malloc((n), PS_CAPS)
#define realloc(p, n) heap_caps_realloc((p), (n), PS_CAPS)
#endif

#include "text.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEX 128
#define PI  3.14159265f

// ---------------------------------------------------------------- builder

typedef struct {
    int32_t*  v;
    int32_t*  uv;
    uint16_t* t;
    int       nv, nt, cap_v, cap_t;
} builder_t;

static int grow(builder_t* b, int nv, int nt) {
    if (b->nv + nv > b->cap_v) {
        int cap = (b->cap_v ? b->cap_v * 2 : 256);
        while (cap < b->nv + nv) cap *= 2;
        int32_t* v  = realloc(b->v, cap * 3 * sizeof(int32_t));
        int32_t* uv = realloc(b->uv, cap * 2 * sizeof(int32_t));
        if (v == NULL || uv == NULL) return -1;
        b->v = v, b->uv = uv, b->cap_v = cap;
    }
    if (b->nt + nt > b->cap_t) {
        int cap = (b->cap_t ? b->cap_t * 2 : 256);
        while (cap < b->nt + nt) cap *= 2;
        uint16_t* t = realloc(b->t, cap * 3 * sizeof(uint16_t));
        if (t == NULL) return -1;
        b->t = t, b->cap_t = cap;
    }
    return 0;
}

static int failed;

// A vertex in metres, UV in texture widths (1.0 = across the texture once)
static int vtx(builder_t* b, float x, float y, float z, float u, float v) {
    if (grow(b, 1, 0) != 0) {
        failed = 1;
        return 0;
    }
    b->v[b->nv * 3]      = (int32_t)lroundf(x * 512.0f);
    b->v[b->nv * 3 + 1]  = (int32_t)lroundf(y * 512.0f);
    b->v[b->nv * 3 + 2]  = (int32_t)lroundf(z * 512.0f);
    b->uv[b->nv * 2]     = (int32_t)lroundf(u * 512.0f);
    b->uv[b->nv * 2 + 1] = (int32_t)lroundf(v * 512.0f);
    return b->nv++;
}

static void tri(builder_t* b, int p, int q, int r) {
    if (grow(b, 0, 1) != 0) {
        failed = 1;
        return;
    }
    b->t[b->nt * 3]     = (uint16_t)p;
    b->t[b->nt * 3 + 1] = (uint16_t)q;
    b->t[b->nt * 3 + 2] = (uint16_t)r;
    b->nt++;
}

// a, b, c, d counter-clockwise from outside
static void quad(builder_t* b, int p, int q, int r, int s) {
    tri(b, p, q, r);
    tri(b, p, r, s);
}

typedef struct {
    float x, y, z;
} v3;

static v3 v3_add(v3 a, v3 b) {
    return (v3){a.x + b.x, a.y + b.y, a.z + b.z};
}
static v3 v3_scale(v3 a, float s) {
    return (v3){a.x * s, a.y * s, a.z * s};
}
static v3 v3_cross(v3 a, v3 b) {
    return (v3){a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
static v3 v3_norm(v3 a) {
    const float l = sqrtf(a.x * a.x + a.y * a.y + a.z * a.z);
    return l > 0 ? v3_scale(a, 1.0f / l) : a;
}

// A quad from four corners (counter-clockwise from outside), UV over the
// given rectangle of the texture
static void face(builder_t* b, v3 p0, v3 p1, v3 p2, v3 p3, float u0, float v0, float u1, float v1) {
    const int a = vtx(b, p0.x, p0.y, p0.z, u0, v1);
    const int c = vtx(b, p1.x, p1.y, p1.z, u1, v1);
    const int d = vtx(b, p2.x, p2.y, p2.z, u1, v0);
    const int e = vtx(b, p3.x, p3.y, p3.z, u0, v0);
    quad(b, a, c, d, e);
}

// An axis-aligned box from (x0, y0, z0) to (x1, y1, z1); UV repeats every `tile` metres
static void box(builder_t* b, float x0, float y0, float z0, float x1, float y1, float z1, float tile) {
    const float w = (x1 - x0) / tile, h = (y1 - y0) / tile, d = (z1 - z0) / tile;
    // front (z0, facing -z), back, left, right, top, bottom
    face(b, (v3){x0, y0, z0}, (v3){x1, y0, z0}, (v3){x1, y1, z0}, (v3){x0, y1, z0}, 0, 0, w, h);
    face(b, (v3){x1, y0, z1}, (v3){x0, y0, z1}, (v3){x0, y1, z1}, (v3){x1, y1, z1}, 0, 0, w, h);
    face(b, (v3){x0, y0, z1}, (v3){x0, y0, z0}, (v3){x0, y1, z0}, (v3){x0, y1, z1}, 0, 0, d, h);
    face(b, (v3){x1, y0, z0}, (v3){x1, y0, z1}, (v3){x1, y1, z1}, (v3){x1, y1, z0}, 0, 0, d, h);
    face(b, (v3){x0, y1, z0}, (v3){x1, y1, z0}, (v3){x1, y1, z1}, (v3){x0, y1, z1}, 0, 0, w, d);
    face(b, (v3){x0, y0, z1}, (v3){x1, y0, z1}, (v3){x1, y0, z0}, (v3){x0, y0, z0}, 0, 0, w, d);
}

// A capped prism along `axis` from `base`: `sides` sides of `radius`; UV
// wraps once around, `tile_len` metres per texture height
static void cylinder(builder_t* b, v3 base, v3 axis, float radius, float length, int sides, float tile_len,
                     int cap_top) {
    axis        = v3_norm(axis);
    v3 side_a   = fabsf(axis.y) < 0.9f ? (v3){0, 1, 0} : (v3){1, 0, 0};
    v3 e1       = v3_norm(v3_cross(axis, side_a));
    v3 e2       = v3_cross(e1, axis);
    v3 top      = v3_add(base, v3_scale(axis, length));
    const int first = b->nv;
    for (int i = 0; i <= sides; i++) {
        const float a = 2 * PI * i / sides;
        v3          r = v3_add(v3_scale(e1, cosf(a) * radius), v3_scale(e2, sinf(a) * radius));
        v3          p = v3_add(base, r), q = v3_add(top, r);
        vtx(b, p.x, p.y, p.z, (float)i / sides, length / tile_len);
        vtx(b, q.x, q.y, q.z, (float)i / sides, 0);
    }
    for (int i = 0; i < sides; i++) {
        const int p0 = first + i * 2, p1 = p0 + 2;
        quad(b, p0, p0 + 1, p1 + 1, p1);
    }
    if (cap_top) {
        const int c = vtx(b, top.x, top.y, top.z, 0.5f, 0.02f);
        for (int i = 0; i < sides; i++) tri(b, c, first + i * 2 + 3, first + i * 2 + 1);
    }
}

static int finish(demo_scene_t* scene, builder_t* b, const char* name, uint16_t* texels) {
    if (failed || scene->mesh_count >= DEMO_MAX_MESHES || texels == NULL) return -1;
    demo_mesh_t* m = &scene->meshes[scene->mesh_count];
    memset(m, 0, sizeof(*m));
    strncpy(m->name, name, sizeof(m->name) - 1);
    m->vertex_count   = (uint32_t)b->nv;
    m->triangle_count = (uint32_t)b->nt;
    m->tex_w = m->tex_h = TEX;
    m->vertices         = b->v;
    m->uvs              = b->uv;
    m->triangles        = b->t;
    m->texels           = texels;
    int32_t lo[3] = {INT32_MAX, INT32_MAX, INT32_MAX}, hi[3] = {INT32_MIN, INT32_MIN, INT32_MIN};
    for (int i = 0; i < b->nv * 3; i++) {
        if (b->v[i] < lo[i % 3]) lo[i % 3] = b->v[i];
        if (b->v[i] > hi[i % 3]) hi[i % 3] = b->v[i];
    }
    for (int a = 0; a < 3; a++) m->size[a] = hi[a] - lo[a];
    if (demo_mesh_prepare(m) != 0) return -1;
    scene->mesh_count++;
    memset(b, 0, sizeof(*b));
    return 0;
}

// Points the UVs of vertices [from, b->nv) at palette cell `cell`
static void cell_uv(builder_t* b, int from, int cell) {
    const float u = ((cell % 8) * 16 + 8) / (float)TEX, v = ((cell / 8) * 16 + 8) / (float)TEX;
    for (int i = from; i < b->nv; i++) {
        b->uv[i * 2]     = (int32_t)lroundf(u * 512.0f);
        b->uv[i * 2 + 1] = (int32_t)lroundf(v * 512.0f);
    }
}

// A blob: an ellipsoid of rx, ry, rz around (cx, cy, cz), a split octahedron
static void blob(builder_t* b, float cx, float cy, float cz, float rx, float ry, float rz, int split) {
    static const float base[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    static const int   faces[8][3] = {{2, 4, 0}, {2, 1, 4}, {2, 5, 1}, {2, 0, 5},
                                      {3, 0, 4}, {3, 4, 1}, {3, 1, 5}, {3, 5, 0}};
    for (int f = 0; f < 8; f++) {
        const float* A = base[faces[f][0]];
        const float* B = base[faces[f][1]];
        const float* C = base[faces[f][2]];
        for (int i = 0; i < split; i++) {
            for (int j = 0; j < split - i; j++) {
                v3 p[4];
                const int ij[4][2] = {{i, j}, {i + 1, j}, {i, j + 1}, {i + 1, j + 1}};
                for (int k = 0; k < 4; k++) {
                    const float a = (float)ij[k][0] / split, c = (float)ij[k][1] / split, w = 1 - a - c;
                    p[k] = v3_norm((v3){A[0] * w + B[0] * a + C[0] * c, A[1] * w + B[1] * a + C[1] * c,
                                        A[2] * w + B[2] * a + C[2] * c});
                }
                int q[4];
                for (int k = 0; k < 4; k++)
                    q[k] = vtx(b, cx + p[k].x * rx, cy + p[k].y * ry, cz + p[k].z * rz, 0.5f + p[k].x * 0.5f,
                               0.5f - p[k].y * 0.5f);
                tri(b, q[0], q[2], q[1]);
                if (j < split - i - 1) tri(b, q[1], q[2], q[3]);
            }
        }
    }
}

// ---------------------------------------------------------------- textures

static uint32_t hash(uint32_t x, uint32_t y, uint32_t seed) {
    uint32_t h = x * 374761393u + y * 668265263u + seed * 2246822519u;
    h          = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

// Value noise, 0..1, tiling every `period` texels
static float noise(float x, float y, int period, uint32_t seed) {
    const int   xi = (int)floorf(x), yi = (int)floorf(y);
    const float fx = x - xi, fy = y - yi;
    const float sx = fx * fx * (3 - 2 * fx), sy = fy * fy * (3 - 2 * fy);
#define N(i, j) ((hash((uint32_t)(((xi + (i)) % period + period) % period), \
                       (uint32_t)(((yi + (j)) % period + period) % period), seed) & 0xFFFF) / 65535.0f)
    const float a = N(0, 0), b = N(1, 0), c = N(0, 1), d = N(1, 1);
#undef N
    return (a + (b - a) * sx) + ((c + (d - c) * sx) - (a + (b - a) * sx)) * sy;
}

// Fractal noise that tiles over the texture
static float fbm(int x, int y, int base, uint32_t seed) {
    float v = 0, amp = 0.5f, total = 0;
    for (int o = 0; o < 4; o++) {
        const int period = base << o;
        v += amp * noise(x * period / (float)TEX, y * period / (float)TEX, period, seed + o);
        total += amp;
        amp *= 0.5f;
    }
    return v / total;
}

static uint16_t rgb(float r, float g, float b) {
    r = r < 0 ? 0 : r > 1 ? 1 : r;
    g = g < 0 ? 0 : g > 1 ? 1 : g;
    b = b < 0 ? 0 : b > 1 ? 1 : b;
    return (uint16_t)((uint16_t)(r * 31 + 0.5f) << 11 | (uint16_t)(g * 63 + 0.5f) << 5 | (uint16_t)(b * 31 + 0.5f));
}

static uint16_t* tex_new(void) {
    return malloc(TEX * TEX * sizeof(uint16_t));
}

static uint16_t* tex_sand(void) {
    uint16_t* t = tex_new();
    if (t == NULL) return NULL;
    for (int y = 0; y < TEX; y++) {
        for (int x = 0; x < TEX; x++) {
            const float n      = fbm(x, y, 4, 11);
            const float ripple = 0.5f + 0.5f * sinf((y + 6 * noise(x / 16.0f, y / 16.0f, 8, 3)) * 2 * PI / 16);
            const float grain  = (hash(x, y, 5) & 255) / 255.0f;
            const float k      = 0.55f + 0.45f * n + 0.10f * ripple + 0.12f * (grain - 0.5f);
            t[y * TEX + x]     = rgb(0.78f * k, 0.55f * k, 0.34f * k);
        }
    }
    return t;
}

// The pony field: grass, darker tufts, a few daisies
static uint16_t* tex_grass(void) {
    uint16_t* t = tex_new();
    if (t == NULL) return NULL;
    for (int y = 0; y < TEX; y++) {
        for (int x = 0; x < TEX; x++) {
            const float n     = fbm(x, y, 4, 21);
            const float blade = (hash(x, y / 3, 9) & 255) / 255.0f;
            const float k     = 0.55f + 0.40f * n + 0.18f * (blade - 0.5f);
            uint16_t    c     = rgb(0.30f * k, 0.62f * k, 0.18f * k);
            if ((hash(x / 2, y / 2, 31) & 1023) == 0) c = rgb(0.95f, 0.95f, 0.85f);  // a daisy
            t[y * TEX + x] = c;
        }
    }
    return t;
}

// Solid colours in 16x16 cells (8 x 8 cells), with a little noise; a
// part's UVs all point at the centre of its cell (cell_uv)
static uint16_t* tex_palette(const float (*colours)[3], int count) {
    uint16_t* t = tex_new();
    if (t == NULL) return NULL;
    for (int y = 0; y < TEX; y++) {
        for (int x = 0; x < TEX; x++) {
            const int    c = (y / 16) * 8 + x / 16;
            const float* k = colours[c < count ? c : 0];
            const float  n = 0.92f + 0.08f * ((hash(x, y, 77) & 255) / 255.0f);
            t[y * TEX + x] = rgb(k[0] * n, k[1] * n, k[2] * n);
        }
    }
    return t;
}

static uint16_t* tex_rock(void) {
    uint16_t* t = tex_new();
    if (t == NULL) return NULL;
    for (int y = 0; y < TEX; y++) {
        for (int x = 0; x < TEX; x++) {
            const float n      = fbm(x, y, 4, 21);
            const float strata = 0.5f + 0.5f * sinf((y + 10 * n) * 2 * PI / 21.333f);
            const float k      = 0.6f + 0.25f * strata + 0.2f * n;
            t[y * TEX + x]     = rgb(0.80f * k, 0.36f * k, 0.22f * k);
        }
    }
    return t;
}

// Canvas: a base colour, seams every quarter, a darker door triangle in the
// right half (the gable ends use u 0.5..1)
static uint16_t* tex_canvas(float r, float g, float b, int stripes) {
    uint16_t* t = tex_new();
    if (t == NULL) return NULL;
    for (int y = 0; y < TEX; y++) {
        for (int x = 0; x < TEX; x++) {
            const float n = fbm(x, y, 8, 31);
            float       k = 0.85f + 0.15f * n;
            if (x < TEX / 2 && (y % 32) < 2) k *= 0.8f;  // seams on the roof
            float cr = r, cg = g, cb = b;
            if (stripes && x < TEX / 2 && (y / 8) % 4 == 1) cr = 0.75f, cg = 0.15f, cb = 0.1f;
            if (x >= TEX / 2) {
                // gable: door from the bottom middle, a triangle 60% high
                const float u = (x - TEX * 0.75f) / (TEX * 0.25f), v = 1.0f - y / (float)TEX;  // v: 0 bottom
                if (fabsf(u) < 0.45f * (1.0f - v / 0.6f) && v < 0.6f) k *= 0.25f;
            }
            t[y * TEX + x] = rgb(cr * k, cg * k, cb * k);
        }
    }
    return t;
}

// Tipi: canvas with painted bands of zig-zags and a door at the bottom
static uint16_t* tex_tipi(void) {
    uint16_t* t = tex_new();
    if (t == NULL) return NULL;
    for (int y = 0; y < TEX; y++) {
        for (int x = 0; x < TEX; x++) {
            const float n = fbm(x, y, 8, 41);
            float       r = 0.92f, g = 0.84f, b = 0.68f;
            const int   zig = abs((x % 16) - 8);
            if (y > 70 && y < 82 && y - 70 > zig) r = 0.70f, g = 0.18f, b = 0.10f;
            if (y > 84 && y < 88) r = 0.15f, g = 0.25f, b = 0.45f;
            if (y > 30 && y < 40 && (x / 8) % 2 == 0 && y - 30 < 10 - zig / 2) r = 0.15f, g = 0.25f, b = 0.45f;
            if (y > 100 && x > 52 && x < 76 && (y - 100) * 2 > abs(x - 64)) r *= 0.2f, g *= 0.2f, b *= 0.2f;
            const float k  = 0.85f + 0.15f * n;
            t[y * TEX + x] = rgb(r * k, g * k, b * k);
        }
    }
    return t;
}

static uint16_t* tex_wood(float r, float g, float b, uint32_t seed) {
    uint16_t* t = tex_new();
    if (t == NULL) return NULL;
    for (int y = 0; y < TEX; y++) {
        for (int x = 0; x < TEX; x++) {
            const float grain = noise(x / 3.0f, y / 24.0f, 43, seed);
            const float n     = fbm(x, y, 4, seed + 7);
            const float k     = 0.6f + 0.25f * grain + 0.25f * n;
            t[y * TEX + x]    = rgb(r * k, g * k, b * k);
        }
    }
    return t;
}

static uint16_t* tex_stone(void) {
    uint16_t* t = tex_new();
    if (t == NULL) return NULL;
    for (int y = 0; y < TEX; y++) {
        for (int x = 0; x < TEX; x++) {
            const float k  = 0.45f + 0.4f * fbm(x, y, 8, 51);
            t[y * TEX + x] = rgb(k, k * 0.95f, k * 0.9f);
        }
    }
    return t;
}

// Glowing coals: emissive, orange with yellow hot spots
static uint16_t* tex_coals(void) {
    uint16_t* t = tex_new();
    if (t == NULL) return NULL;
    for (int y = 0; y < TEX; y++) {
        for (int x = 0; x < TEX; x++) {
            const float n  = fbm(x, y, 8, 61);
            const float h  = n * n * 1.6f;
            t[y * TEX + x] = rgb(0.35f + h, 0.05f + h * 0.6f, 0.02f + h * 0.15f);
        }
    }
    return t;
}

static uint16_t* tex_cactus(void) {
    uint16_t* t = tex_new();
    if (t == NULL) return NULL;
    for (int y = 0; y < TEX; y++) {
        for (int x = 0; x < TEX; x++) {
            const float rib = 0.5f + 0.5f * cosf(x * 2 * PI / 16);  // 8 ribs around
            const float n   = fbm(x, y, 4, 71);
            const float k   = 0.55f + 0.35f * rib + 0.15f * n;
            uint16_t    c   = rgb(0.22f * k, 0.50f * k, 0.22f * k);
            if ((hash(x, y, 72) & 127) == 0) c = rgb(0.9f, 0.9f, 0.7f);  // spines
            t[y * TEX + x] = c;
        }
    }
    return t;
}

static uint16_t* tex_straw(void) {
    uint16_t* t = tex_new();
    if (t == NULL) return NULL;
    for (int y = 0; y < TEX; y++) {
        for (int x = 0; x < TEX; x++) {
            const float s  = noise(x / 2.0f, y / 12.0f, 64, 81);
            float       k  = 0.65f + 0.35f * s;
            if (y % 64 < 3) k *= 0.5f;  // twine
            t[y * TEX + x] = rgb(0.90f * k, 0.78f * k, 0.38f * k);
        }
    }
    return t;
}

static uint16_t* tex_twigs(void) {
    uint16_t* t = tex_new();
    if (t == NULL) return NULL;
    for (int y = 0; y < TEX; y++) {
        for (int x = 0; x < TEX; x++) {
            const float a  = noise(x / 6.0f + y / 9.0f, y / 6.0f - x / 11.0f, 64, 91);
            const float b  = noise(x / 7.0f - y / 8.0f, y / 5.0f + x / 13.0f, 64, 92);
            const float l  = fminf(fabsf(a - 0.5f), fabsf(b - 0.5f));
            const float k  = l < 0.05f ? 0.9f : 0.35f;
            t[y * TEX + x] = rgb(0.62f * k, 0.48f * k, 0.30f * k);
        }
    }
    return t;
}

// ---------------------------------------------------------------- meshes

float proc_ground_height(float x, float z) {
    const float d    = sqrtf(x * x + (z - 1.5f) * (z - 1.5f));
    const float flat = d < 10.0f ? 0.0f : d < 16.0f ? (d - 10.0f) / 6.0f : 1.0f;
    return flat * (0.6f + 0.6f * sinf(x * 0.31f) * cosf(z * 0.23f) + 0.4f * sinf(x * 0.13f + z * 0.17f));
}

#define GROUND_N    18
#define GROUND_SIZE 64.0f
#define GROUND_Z    10.0f

static void build_ground(builder_t* b) {
    const float step = GROUND_SIZE / GROUND_N;
    for (int j = 0; j <= GROUND_N; j++) {
        for (int i = 0; i <= GROUND_N; i++) {
            const float x = -GROUND_SIZE / 2 + i * step, z = GROUND_Z - GROUND_SIZE / 2 + j * step;
            vtx(b, x, proc_ground_height(x, z), z, x / 4.0f, z / 4.0f);
        }
    }
    for (int j = 0; j < GROUND_N; j++) {
        for (int i = 0; i < GROUND_N; i++) {
            const int p = j * (GROUND_N + 1) + i;
            // seen from above (+y): (i, j), (i+1, j), (i+1, j+1), (i, j+1);
            // the other way round was culled (checked on the desktop)
            quad(b, p, p + 1, p + GROUND_N + 2, p + GROUND_N + 1);
        }
    }
}

// A mesa: an irregular `sides`-gon, slightly narrower at the top
static void build_mesa(builder_t* b, uint32_t seed, float radius, float height) {
    enum { SIDES = 9 };
    float rx[SIDES], rz[SIDES];
    for (int i = 0; i < SIDES; i++) {
        const float a = 2 * PI * i / SIDES;
        const float r = radius * (0.7f + 0.3f * ((hash(i, 0, seed) & 255) / 255.0f));
        rx[i] = cosf(a) * r, rz[i] = sinf(a) * r;
    }
    float around = 0;
    for (int i = 0; i < SIDES; i++) {
        const int   n  = (i + 1) % SIDES;
        const float len = sqrtf((rx[n] - rx[i]) * (rx[n] - rx[i]) + (rz[n] - rz[i]) * (rz[n] - rz[i]));
        const float u0 = around / 8.0f, u1 = (around + len) / 8.0f;
        around += len;
        // seen from outside, bottom i, bottom n, top n, top i
        face(b, (v3){rx[n], 0, rz[n]}, (v3){rx[i], 0, rz[i]}, (v3){rx[i] * 0.85f, height, rz[i] * 0.85f},
             (v3){rx[n] * 0.85f, height, rz[n] * 0.85f}, u0, 0, u1, height / 8.0f);
    }
    const int c = vtx(b, 0, height, 0, 0.5f, 0.5f);
    for (int i = 0; i < SIDES; i++) {
        const int n = (i + 1) % SIDES;
        const int p = vtx(b, rx[i] * 0.85f, height, rz[i] * 0.85f, 0.5f + rx[i] / 16, 0.5f + rz[i] / 16);
        const int q = vtx(b, rx[n] * 0.85f, height, rz[n] * 0.85f, 0.5f + rx[n] / 16, 0.5f + rz[n] / 16);
        tri(b, c, p, q);
    }
}

// An A-frame tent, the door facing -z
static void build_tent(builder_t* b, float w, float l, float h) {
    const float x = w / 2, z = l / 2;
    // roof: left and right slopes (u 0..0.5 of the texture)
    face(b, (v3){-x, 0, -z}, (v3){0, h, -z}, (v3){0, h, z}, (v3){-x, 0, z}, 0, 0, 0.5f, 1);
    face(b, (v3){0, h, -z}, (v3){x, 0, -z}, (v3){x, 0, z}, (v3){0, h, z}, 0, 0, 0.5f, 1);
    // gable ends (u 0.5..1)
    int a = vtx(b, -x, 0, -z, 0.5f, 1), c = vtx(b, x, 0, -z, 1, 1), d = vtx(b, 0, h, -z, 0.75f, 0);
    tri(b, a, c, d);
    a = vtx(b, x, 0, z, 0.5f, 1), c = vtx(b, -x, 0, z, 1, 1), d = vtx(b, 0, h, z, 0.75f, 0);
    tri(b, a, c, d);
}

// A tipi: a cone of `sides`, poles through the top
static void build_tipi(builder_t* b, float r, float h, int sides) {
    for (int i = 0; i < sides; i++) {
        const float a0 = 2 * PI * i / sides, a1 = 2 * PI * (i + 1) / sides;
        // u along the circumference; the door (u 0.4..0.6) faces -z when i = sides*3/4
        const int p = vtx(b, cosf(a1) * r, 0, sinf(a1) * r, (float)(i + 1) / sides, 1);
        const int q = vtx(b, cosf(a0) * r, 0, sinf(a0) * r, (float)i / sides, 1);
        const int t = vtx(b, cosf((a0 + a1) / 2) * r * 0.08f, h * 0.92f, sinf((a0 + a1) / 2) * r * 0.08f,
                          (i + 0.5f) / sides, 0);
        tri(b, p, q, t);
    }
}

static void build_tipi_poles(builder_t* b, float r, float h) {
    for (int i = 0; i < 6; i++) {
        const float a    = 2 * PI * i / 6 + 0.3f;
        const v3    base = {cosf(a) * r * 0.9f, 0, sinf(a) * r * 0.9f};
        const v3    top  = {-cosf(a) * r * 0.12f, h * 1.15f, -sinf(a) * r * 0.12f};
        const v3    ax   = {top.x - base.x, top.y - base.y, top.z - base.z};
        const float len  = sqrtf(ax.x * ax.x + ax.y * ax.y + ax.z * ax.z);
        cylinder(b, base, ax, 0.04f, len, 4, 1.0f, 0);
    }
}

static void build_log(builder_t* b, float len, float r) {
    cylinder(b, (v3){-len / 2, 0, 0}, (v3){1, 0, 0}, r, len, 6, 0.5f, 1);
}

static void build_stone(builder_t* b, float s) {
    box(b, -s, 0, -s * 0.8f, s, s * 0.9f, s * 0.8f, 0.4f);
}

static void build_coals(builder_t* b, float r) {
    const int c = vtx(b, 0, 0.06f, 0, 0.5f, 0.5f);
    for (int i = 0; i < 8; i++) {
        const float a0 = 2 * PI * i / 8, a1 = 2 * PI * (i + 1) / 8;
        const int   p  = vtx(b, cosf(a0) * r, 0.01f, sinf(a0) * r, 0.5f + cosf(a0) / 2, 0.5f + sinf(a0) / 2);
        const int   q  = vtx(b, cosf(a1) * r, 0.01f, sinf(a1) * r, 0.5f + cosf(a1) / 2, 0.5f + sinf(a1) / 2);
        tri(b, c, q, p);
    }
}

// A saguaro: a trunk and two arms
static void build_cactus(builder_t* b, float h) {
    cylinder(b, (v3){0, 0, 0}, (v3){0, 1, 0}, 0.22f, h, 8, 1.2f, 1);
    cylinder(b, (v3){0.1f, h * 0.45f, 0}, (v3){1, 0.3f, 0}, 0.14f, 0.55f, 6, 1.2f, 0);
    cylinder(b, (v3){0.6f, h * 0.45f + 0.1f, 0}, (v3){0, 1, 0}, 0.14f, h * 0.35f, 6, 1.2f, 1);
    cylinder(b, (v3){-0.1f, h * 0.6f, 0}, (v3){-1, 0.4f, 0}, 0.13f, 0.45f, 6, 1.2f, 0);
    cylinder(b, (v3){-0.5f, h * 0.6f + 0.12f, 0}, (v3){0, 1, 0}, 0.13f, h * 0.25f, 6, 1.2f, 1);
}

// The corral: posts on a circle, two rails between them, a gap for a gate
static void build_corral(builder_t* b, float r, int posts) {
    for (int i = 0; i < posts; i++) {
        const float a = 2 * PI * i / posts;
        const float x = cosf(a) * r, z = sinf(a) * r;
        box(b, x - 0.07f, 0, z - 0.07f, x + 0.07f, 1.15f, z + 0.07f, 0.5f);
        if (i == posts / 4) continue;  // the gate, towards the camp
        const float a1 = 2 * PI * (i + 1) / posts;
        const float x1 = cosf(a1) * r, z1 = sinf(a1) * r;
        const v3    ax = {x1 - x, 0, z1 - z};
        const float len = sqrtf(ax.x * ax.x + ax.z * ax.z);
        cylinder(b, (v3){x, 0.45f, z}, ax, 0.045f, len, 4, 1.0f, 0);
        cylinder(b, (v3){x, 0.95f, z}, ax, 0.045f, len, 4, 1.0f, 0);
    }
}

// A rough ball: an octahedron, split twice, pushed out to the sphere
static void build_ball(builder_t* b, float r) {
    static const float base[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    static const int   faces[8][3] = {{2, 4, 0}, {2, 1, 4}, {2, 5, 1}, {2, 0, 5},
                                      {3, 0, 4}, {3, 4, 1}, {3, 1, 5}, {3, 5, 0}};
    for (int f = 0; f < 8; f++) {
        v3 A = {base[faces[f][0]][0], base[faces[f][0]][1], base[faces[f][0]][2]};
        v3 B = {base[faces[f][1]][0], base[faces[f][1]][1], base[faces[f][1]][2]};
        v3 C = {base[faces[f][2]][0], base[faces[f][2]][1], base[faces[f][2]][2]};
        enum { S = 4 };
        for (int i = 0; i < S; i++) {
            for (int j = 0; j < S - i; j++) {
                // points (i, j) of the split triangle
#define P(ii, jj) v3_norm(v3_add(v3_add(v3_scale(A, 1 - (float)((ii) + (jj)) / S), v3_scale(B, (float)(ii) / S)), \
                                 v3_scale(C, (float)(jj) / S)))
                v3 p0 = P(i, j), p1 = P(i + 1, j), p2 = P(i, j + 1);
                int a = vtx(b, p0.x * r, p0.y * r + r, p0.z * r, p0.x + p0.z, p0.y);
                int c = vtx(b, p1.x * r, p1.y * r + r, p1.z * r, p1.x + p1.z, p1.y);
                int d = vtx(b, p2.x * r, p2.y * r + r, p2.z * r, p2.x + p2.z, p2.y);
                tri(b, a, d, c);
                if (j < S - i - 1) {
                    v3 p3 = P(i + 1, j + 1);
                    int e = vtx(b, p3.x * r, p3.y * r + r, p3.z * r, p3.x + p3.z, p3.y);
                    tri(b, c, d, e);
                }
#undef P
            }
        }
    }
}

// A tree: a trunk and a lumpy crown; a poplar when tall and thin
static void build_tree(builder_t* b, int pal_trunk, int pal_leaf, float h, float w) {
    int from = b->nv;
    cylinder(b, (v3){0, 0, 0}, (v3){0, 1, 0}, w * 0.12f, h * 0.45f, 6, 1, 0);
    cell_uv(b, from, pal_trunk);
    from = b->nv;
    blob(b, 0, h * 0.62f, 0, w * 0.55f, h * 0.38f, w * 0.55f, 2);
    blob(b, w * 0.25f, h * 0.5f, w * 0.1f, w * 0.4f, h * 0.22f, w * 0.4f, 1);
    blob(b, -w * 0.2f, h * 0.48f, -w * 0.15f, w * 0.38f, h * 0.2f, w * 0.38f, 1);
    cell_uv(b, from, pal_leaf);
}

// The camper palette: cells 0..
enum { C_JEANS, C_SKIN, C_HAT, C_BOOT, C_SHIRT0 };
static const float camper_colours[][3] = {
    {0.18f, 0.25f, 0.48f}, {0.93f, 0.72f, 0.58f}, {0.55f, 0.36f, 0.18f}, {0.20f, 0.13f, 0.08f},
    {0.85f, 0.15f, 0.20f}, {0.15f, 0.55f, 0.85f}, {0.95f, 0.75f, 0.10f}, {0.20f, 0.20f, 0.20f},
    {0.55f, 0.20f, 0.70f}, {0.95f, 0.45f, 0.10f},
    // the party tent: canvas, poles, the pink valance
    {0.96f, 0.95f, 0.92f}, {0.30f, 0.30f, 0.32f}, {0.92f, 0.12f, 0.45f},
    // club-mate: the crate, the bottles; the unicorn: white, gold, rainbow mane
    {0.95f, 0.80f, 0.15f}, {0.55f, 0.35f, 0.10f}, {0.98f, 0.97f, 1.00f}, {1.00f, 0.80f, 0.20f},
    {0.95f, 0.45f, 0.75f}, {0.45f, 0.75f, 0.98f}, {0.12f, 0.12f, 0.14f},
};
enum { C_CANVAS = 10, C_POLE, C_PINK, C_MATE, C_BOTTLE, C_UNI, C_HORN, C_MANE, C_MANE2, C_DARK };

// A camper in a cowboy hat, 1.75 m, facing -z, arms down; `shirt` 0..5
static void build_camper(builder_t* b, int shirt) {
    int from = b->nv;
    box(b, -0.17f, 0.08f, -0.08f, -0.03f, 0.85f, 0.08f, 1);  // legs
    box(b, 0.03f, 0.08f, -0.08f, 0.17f, 0.85f, 0.08f, 1);
    cell_uv(b, from, C_JEANS);
    from = b->nv;
    box(b, -0.18f, 0, -0.12f, -0.02f, 0.08f, 0.10f, 1);  // boots
    box(b, 0.02f, 0, -0.12f, 0.18f, 0.08f, 0.10f, 1);
    cell_uv(b, from, C_BOOT);
    from = b->nv;
    box(b, -0.21f, 0.85f, -0.11f, 0.21f, 1.42f, 0.11f, 1);    // shirt
    box(b, -0.31f, 0.86f, -0.06f, -0.21f, 1.40f, 0.06f, 1);  // sleeves and arms
    box(b, 0.21f, 0.86f, -0.06f, 0.31f, 1.40f, 0.06f, 1);
    cell_uv(b, from, C_SHIRT0 + shirt % 6);
    from = b->nv;
    blob(b, 0, 1.55f, 0, 0.11f, 0.13f, 0.12f, 2);  // head
    cell_uv(b, from, C_SKIN);
    from = b->nv;
    cylinder(b, (v3){0, 1.63f, 0}, (v3){0, 1, 0}, 0.25f, 0.02f, 10, 1, 1);  // brim
    cylinder(b, (v3){0, 1.64f, 0}, (v3){0, 1, 0}, 0.12f, 0.15f, 8, 1, 1);  // crown
    cell_uv(b, from, C_HAT);
}

// A party tent: four poles, a white roof with pink edges, 3 x 3 m
static void build_gazebo(builder_t* b) {
    int         from = b->nv;
    const float r = 1.5f, h = 2.1f;
    for (int i = 0; i < 4; i++)
        cylinder(b, (v3){(i & 1 ? r : -r), 0, (i & 2 ? r : -r)}, (v3){0, 1, 0}, 0.035f, h, 5, 1, 0);
    cell_uv(b, from, C_POLE);
    from = b->nv;
    const v3 c[4] = {{-r, h, -r}, {r, h, -r}, {r, h, r}, {-r, h, r}};
    const v3 top  = {0, h + 0.8f, 0};
    for (int i = 0; i < 4; i++) {
        const v3  p = c[i], q = c[(i + 1) % 4];
        const int a = vtx(b, p.x, p.y, p.z, 0, 0), d = vtx(b, q.x, q.y, q.z, 0, 0);
        const int t = vtx(b, top.x, top.y, top.z, 0, 0);
        tri(b, a, t, d);  // seen from outside and from below
        tri(b, a, d, t);
    }
    cell_uv(b, from, C_CANVAS);
    from = b->nv;
    for (int i = 0; i < 4; i++) {  // the valance
        const v3 p = c[i], q = c[(i + 1) % 4];
        face(b, (v3){p.x, h - 0.25f, p.z}, (v3){q.x, h - 0.25f, q.z}, (v3){q.x, h, q.z}, (v3){p.x, h, p.z}, 0, 0,
             1, 1);
        face(b, (v3){q.x, h - 0.25f, q.z}, (v3){p.x, h - 0.25f, p.z}, (v3){p.x, h, p.z}, (v3){q.x, h, q.z}, 0, 0,
             1, 1);
    }
    cell_uv(b, from, C_PINK);
}

// A crate of club-mate: a yellow crate, twenty brown bottle necks on top
static void build_crate(builder_t* b) {
    int from = b->nv;
    box(b, -0.2f, 0, -0.15f, 0.2f, 0.3f, 0.15f, 1);
    cell_uv(b, from, C_MATE);
    from = b->nv;
    for (int i = 0; i < 20; i++) {
        const float x = -0.16f + (i % 5) * 0.08f, z = -0.12f + (i / 5) * 0.08f;
        cylinder(b, (v3){x, 0.3f, z}, (v3){0, 1, 0}, 0.02f, 0.06f, 4, 1, 1);
    }
    cell_uv(b, from, C_BOTTLE);
}

// An inflatable unicorn, 1.6 m long, facing +x: a fat body, a neck and head,
// a gold horn and a pink and blue mane
static void build_unicorn(builder_t* b) {
    int from = b->nv;
    blob(b, 0, 0.35f, 0, 0.62f, 0.32f, 0.34f, 2);                   // body ring
    blob(b, 0.5f, 0.8f, 0, 0.16f, 0.42f, 0.16f, 2);                 // neck
    blob(b, 0.7f, 1.15f, 0, 0.26f, 0.15f, 0.15f, 2);                // head
    blob(b, -0.62f, 0.55f, 0, 0.12f, 0.25f, 0.08f, 1);              // tail
    cell_uv(b, from, C_UNI);
    from = b->nv;
    cylinder(b, (v3){0.72f, 1.25f, 0}, (v3){0.5f, 1, 0}, 0.04f, 0.3f, 5, 1, 1);
    cell_uv(b, from, C_HORN);
    from = b->nv;
    blob(b, 0.43f, 1.0f, 0, 0.08f, 0.22f, 0.12f, 1);
    cell_uv(b, from, C_MANE);
    from = b->nv;
    blob(b, 0.5f, 0.7f, 0, 0.08f, 0.2f, 0.12f, 1);
    cell_uv(b, from, C_MANE2);
    from = b->nv;
    blob(b, 0.86f, 1.18f, 0.12f, 0.03f, 0.03f, 0.03f, 1);  // eyes
    blob(b, 0.86f, 1.18f, -0.12f, 0.03f, 0.03f, 0.03f, 1);
    cell_uv(b, from, C_DARK);
}

// A quadcopter, 0.5 m across: a body and four rotor discs
static void build_drone(builder_t* b) {
    int from = b->nv;
    box(b, -0.08f, -0.03f, -0.08f, 0.08f, 0.03f, 0.08f, 1);
    box(b, -0.25f, -0.01f, -0.015f, 0.25f, 0.01f, 0.015f, 1);
    box(b, -0.015f, -0.01f, -0.25f, 0.015f, 0.01f, 0.25f, 1);
    cell_uv(b, from, C_DARK);
    from = b->nv;
    for (int i = 0; i < 4; i++) {
        const float x = (i & 1 ? 0.25f : -0.25f) * (i < 2), z = (i & 1 ? 0.25f : -0.25f) * (i >= 2);
        cylinder(b, (v3){x, 0.015f, z}, (v3){0, 1, 0}, 0.1f, 0.01f, 8, 1, 1);
    }
    cell_uv(b, from, C_POLE);
}

int proc_build(demo_scene_t* scene) {
    builder_t b = {0};
    failed      = 0;
    uint16_t* wood = tex_wood(0.55f, 0.38f, 0.22f, 101);
    uint16_t* bark = tex_wood(0.35f, 0.24f, 0.15f, 111);
    uint16_t* rock = tex_rock();

    build_ground(&b);
    if (finish(scene, &b, "ground", tex_grass()) != 0) return -1;
    build_mesa(&b, 1, 6.0f, 5.0f);
    if (finish(scene, &b, "mesa1", rock) != 0) return -1;
    build_mesa(&b, 2, 4.5f, 7.0f);
    if (finish(scene, &b, "mesa2", rock) != 0) return -1;
    build_mesa(&b, 3, 8.0f, 3.5f);
    if (finish(scene, &b, "mesa3", rock) != 0) return -1;
    build_tent(&b, 2.0f, 2.4f, 1.5f);
    if (finish(scene, &b, "tent_white", tex_canvas(0.92f, 0.88f, 0.78f, 0)) != 0) return -1;
    build_tent(&b, 2.0f, 2.4f, 1.5f);
    if (finish(scene, &b, "tent_orange", tex_canvas(0.90f, 0.45f, 0.15f, 0)) != 0) return -1;
    build_tent(&b, 2.4f, 2.8f, 1.7f);
    if (finish(scene, &b, "tent_stripes", tex_canvas(0.92f, 0.88f, 0.78f, 1)) != 0) return -1;
    build_tipi(&b, 1.5f, 3.4f, 10);
    if (finish(scene, &b, "tipi", tex_tipi()) != 0) return -1;
    build_tipi_poles(&b, 1.5f, 3.4f);
    if (finish(scene, &b, "tipi_poles", wood) != 0) return -1;
    build_log(&b, 1.0f, 0.08f);
    if (finish(scene, &b, "log", bark) != 0) return -1;
    build_stone(&b, 0.13f);
    if (finish(scene, &b, "stone", tex_stone()) != 0) return -1;
    build_coals(&b, 0.45f);
    if (finish(scene, &b, "coals", tex_coals()) != 0) return -1;
    build_cactus(&b, 3.0f);
    if (finish(scene, &b, "cactus", tex_cactus()) != 0) return -1;
    // The pony field's own: trees, campers, the party tent
    static const float tree_colours[][3] = {{0.32f, 0.22f, 0.14f}, {0.20f, 0.42f, 0.14f}, {0.26f, 0.50f, 0.18f}};
    build_tree(&b, 0, 1, 9.0f, 2.2f);
    if (finish(scene, &b, "poplar", tex_palette(tree_colours, 3)) != 0) return -1;
    build_tree(&b, 0, 2, 6.0f, 4.5f);
    if (finish(scene, &b, "oak", tex_palette(tree_colours, 3)) != 0) return -1;
    for (int i = 0; i < 6; i++) {
        char name[16];
        snprintf(name, sizeof(name), "camper%d", i);
        build_camper(&b, i);
        if (finish(scene, &b, name, tex_palette(camper_colours, 20)) != 0) return -1;
    }
    build_crate(&b);
    if (finish(scene, &b, "mate", tex_palette(camper_colours, 20)) != 0) return -1;
    build_unicorn(&b);
    if (finish(scene, &b, "unicorn", tex_palette(camper_colours, 20)) != 0) return -1;
    build_drone(&b);
    if (finish(scene, &b, "drone", tex_palette(camper_colours, 20)) != 0) return -1;
    build_gazebo(&b);
    if (finish(scene, &b, "gazebo", tex_palette(camper_colours, 20)) != 0) return -1;
    build_corral(&b, PROC_CORRAL_R, 14);
    if (finish(scene, &b, "corral", wood) != 0) return -1;
    box(&b, -0.5f, 0, -0.3f, 0.5f, 0.5f, 0.3f, 1.0f);
    if (finish(scene, &b, "hay", tex_straw()) != 0) return -1;
    build_ball(&b, 0.35f);
    if (finish(scene, &b, "tumbleweed", tex_twigs()) != 0) return -1;
    // The sign: a post and a board; the board's front shows the top 36% of
    // its texture, where the name is burnt in
    uint16_t* board = tex_wood(0.62f, 0.45f, 0.27f, 121);
    if (board == NULL) return -1;
    text_draw_into(board, TEX, TEX, &font_small, "PonyCamp", (TEX - text_width(&font_small, "PonyCamp")) / 2,
                   12, 0x2104, 256);
    box(&b, -0.04f, 0, -0.04f, 0.04f, 1.6f, 0.04f, 0.5f);
    box(&b, -0.7f, 1.05f, -0.03f, 0.7f, 1.55f, 0.03f, 1.4f);
    if (finish(scene, &b, "sign", board) != 0) return -1;
    return 0;
}
