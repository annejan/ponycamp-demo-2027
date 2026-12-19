// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The renderer, made for the Tanmatsu's ESP32-P4: two cores, a little fast
// internal RAM, a lot of slower PSRAM.
//
//  1. Vertices, once per frame: each object's are turned into camera space,
//     lit (ambient, the sun, the camp fire as a point light; from normals
//     smoothed over the triangles) and fogged, by both cores, each half of
//     the objects.
//  2. Triangles: culled (whole objects by their bounding sphere, back faces),
//     cut at the near plane, set up as planes (1/w, u/w, v/w, light, fog) and
//     sorted into tiles of the screen.
//  3. Tiles: both cores take tiles one by one. A tile is drawn in internal
//     RAM (colour, and float 1/w as depth: no fighting, no far limit), with
//     the sky behind, the triangles, then the glowing particles, and goes out
//     to the picture in PSRAM a row at a time.
//
// Pixels: textures perspective-correct (exact every 8 pixels, straight in
// between), light and fog interpolated per pixel, the depth test on 1/w.
// Conventions (rotations, units of 512 to a metre, the screen mapping) are
// small3dlib's, which this replaces, so the scene is placed as before.

#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifndef ESP_PLATFORM
#include <stdio.h>
#endif

#include "render.h"

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include "esp_heap_caps.h"
#define HOT IRAM_ATTR
#define FAST_BSS
static void* big_alloc(size_t n) {
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
static void* fast_alloc(size_t n) {
    void* p = heap_caps_aligned_alloc(16, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    return p != NULL ? p : heap_caps_malloc(n, MALLOC_CAP_8BIT);
}
#else
#define HOT
static void* big_alloc(size_t n) {
    return malloc(n);
}
static void* fast_alloc(size_t n) {
    return malloc(n);
}
#endif

#define PI_F      3.14159265f
#define UNIT      512.0f  // small3dlib's units in a metre
#define NEAR_Z    0.25f   // metres
#define TILE_W    80
#define TILE_H    48
#define TILES_X   ((DEMO_W + TILE_W - 1) / TILE_W)
#define TILES_Y   ((DEMO_H + TILE_H - 1) / TILE_H)
#define TILES     (TILES_X * TILES_Y)
#define CORES     2
// Set up triangles, half of what the two cores share; vertices of one mesh (render_set_limits)
static uint32_t max_tris = 12000, max_verts = 8192;
static uint32_t max_bins = 60000;  // triangle-in-tile entries, per core
#define MAX_CHUNKS 96
#define CARDS_ITEM 32  // cards in one piece of work
#define MAX_CARDS  1024
#define MAX_ITEMS  (RENDER_MAX_OBJECTS + MAX_CHUNKS + MAX_CARDS / CARDS_ITEM)
#define FAST_VERTS 768   // of one mesh, in internal RAM (2 x 52K)

// ------------------------------------------------------------------ state

// One vertex, worked out once a frame: in camera space, lit, and (when in
// front of the near plane) projected
typedef struct {
    float x, y, z;     // camera space, metres
    float u, v;        // texels
    float l[3];        // light, 1.0 = the texture's own colour
    float f[3];        // fog added, in RGB565 steps (31, 63, 31)
    float sx, sy, iw;  // on the screen, and 1/z (project)
    int   in;          // in front of the near plane
} vert_t;

// One triangle, ready to draw: three edges and the planes of its values,
// a(x, y) = a0 + ax * (x - x0) + ay * (y - y0)
enum { P_IW, P_UW, P_VW, P_LR, P_LG, P_LB, P_FR, P_FG, P_FB, PLANES };
typedef struct {
    float           ea[3], eb[3], ec[3], inv_a[3];
    float           x0, y0;
    float           a0[PLANES], ax[PLANES], ay[PLANES];
    const uint16_t* tex;
    uint16_t        tex_mask_u, tex_shift_v;
    int16_t         bx0, by0, bx1, by1;  // pixels, included
    uint8_t         plain;               // light exactly 1, no fog: the texel as it is
    uint8_t         flat;                // small: one light and fog for the whole triangle
    uint8_t         mode;                // 0: lit per pixel; else 1 + RENDER_OPAQUE...
    const render_tex_t* bt;              // the baked ones' texture
    float           rho;                 // texels to a pixel at 1 m
    int16_t         k[6];                // 8.8: the night's RGB, the fire's
} tri_t;

// A triangle of a shadow on the ground
typedef struct {
    float   ea[3], eb[3], ec[3];
    int16_t bx0, by0, bx1, by1;
    uint8_t dark;
} shade_t;
#define MAX_SHADES 2500  // per core
#define WATER_KEY  0xF81F  // marks water in the picture until reflect() fills it in

// A triangle under FLAT_AREA pixels gets one light and fog, the average of
// its corners: its rows then need no light set up and its pixels no light
// steps. Most of a busy frame's triangles are that small (the probe at
// 100-112 s: 15 pixels a triangle), and Gouraud across a few pixels does not
// show.
#define FLAT_AREA 40.0f

typedef struct {
    tri_t*    tris;
    int16_t (*bbox)[4];            // per triangle: bx0, by0, bx1, by1, for bin()
    int       ntris;
    uint16_t* bin_index;           // max_bins entries: triangle numbers, tile by tile
    int       bin_start[TILES + 1];
    int       bin_count[TILES];
    vert_t*   verts;               // max_verts, PSRAM
    vert_t*   verts_fast;          // FAST_VERTS, internal RAM: for the smaller meshes
    render_stats_t stats;
    uint32_t  pixels, triangles, us;
    uint16_t* tile_colour;         // TILE_W x TILE_H, internal RAM
    float*    tile_depth;
    uint8_t*  tile_mask;           // the shadows on the ground
    shade_t*  shades;
    int       nshades;
    int       water_y0, water_y1;  // rows with water in them
} core_t;

static struct {
    core_t                   core[CORES];
    int                      ready;
    // the frame
    uint16_t*                fb;
    const render_obj_t*      objs;
    int                      count;
    int                      order[MAX_ITEMS];  // near first
    const render_light_t*    light;
    const render_particle_t* parts;
    int                      nparts;
    float                    cam_rot[3][3];  // world to camera
    float                    cam_pos[3];     // metres
    float                    focal;          // 1.0 = small3dlib's 512
    volatile int             next_tile;
    const render_set_t*      set;
    const render_glow_t*     glow;
    float                    pond_iw;   // the depth of the pond's middle
    int                      water_y1;  // water can be no lower than this row; 0: none
    // the work of the first phase: objects, then the set's chunks, then its
    // cards in groups; both cores take from it, near first
    int                      nitems;
    volatile int             next_item;
    // per object, worked out once a frame (render_frame): its rotation, and
    // the mesh drawn (a LOD), or NULL when it is out of sight
    float                    obj_A[RENDER_MAX_OBJECTS][3][3];
    const demo_mesh_t*       obj_mesh[RENDER_MAX_OBJECTS];
    float                    obj_px[RENDER_MAX_OBJECTS];
    float                    fog_k;      // 1 / (fog_end - fog_start)
    render_background_fn     background;
    void (*worker_start)(void (*fn)(void));
    void (*worker_join)(void);
    uint64_t (*clock_us)(void);
    int                      debug;
} R;

void render_set_background(render_background_fn fn) {
    R.background = fn;
}
void render_set_worker(void (*start)(void (*fn)(void)), void (*join)(void)) {
    R.worker_start = start;
    R.worker_join  = join;
}
void render_set_limits(uint32_t tris, uint32_t verts) {
    if (!R.ready) max_tris = tris, max_verts = verts, max_bins = tris * 5;
}

void render_set_clock(uint64_t (*now_us)(void)) {
    R.clock_us = now_us;
}
void render_set_debug(int flags) {
    R.debug = flags;
}
uint32_t render_pixels_drawn(void) {
    return R.core[0].pixels + R.core[1].pixels;
}
uint32_t render_triangles_drawn(void) {
    return R.core[0].triangles + R.core[1].triangles;
}
uint32_t render_band_us(int band) {
    return R.core[band & 1].us;
}
uint32_t render_band_pixels(int band) {
    return R.core[band & 1].pixels;
}

#define LOD_DENSITY 0.15f  // pick_lod
static float lod_density = LOD_DENSITY;

// Core 0 fills the triangles from the front, core 1 from the back: which of
// them gets the many is never the same
static inline int slot(const core_t* k, int i) {
    return k == &R.core[0] ? i : (int)max_tris * CORES - 1 - i;
}
static inline int full(const core_t* k) {
    const core_t* other = &R.core[k == &R.core[0]];
    return k->ntris + __atomic_load_n(&other->ntris, __ATOMIC_RELAXED) >= (int)max_tris * CORES - 8;
}

int render_ready(void) {
    return R.ready;
}

static int init(void) {
#ifndef ESP_PLATFORM
    if (getenv("R3D_DENS")) lod_density = strtof(getenv("R3D_DENS"), NULL);  // desktop: try other densities
#endif
    for (int c = 0; c < CORES; c++) {
        core_t* k      = &R.core[c];
        k->tris        = c ? R.core[0].tris : big_alloc(sizeof(tri_t) * max_tris * CORES);
        k->bin_index   = big_alloc(sizeof(uint16_t) * max_bins);
        k->bbox        = c ? R.core[0].bbox : big_alloc(sizeof(k->bbox[0]) * max_tris * CORES);
        k->verts       = big_alloc(sizeof(vert_t) * max_verts);
        k->verts_fast  = fast_alloc(sizeof(vert_t) * FAST_VERTS);
        k->tile_colour = fast_alloc(sizeof(uint16_t) * TILE_W * TILE_H);
        k->tile_depth  = fast_alloc(sizeof(float) * TILE_W * TILE_H);
        k->tile_mask   = fast_alloc(TILE_W * TILE_H);
        k->shades      = big_alloc(sizeof(shade_t) * MAX_SHADES);
        if (!k->tile_mask || !k->shades) return -1;
        if (!k->tris || !k->bbox || !k->bin_index || !k->verts || !k->verts_fast || !k->tile_colour || !k->tile_depth)
            return -1;
    }
    R.ready = 1;
    return 0;
}

// ---------------------------------------------------------------- matrices

// small3dlib's S3L_makeRotationMatrixZXY in floats: out = A * in, A[out][in],
// angles in 512 to a turn
static void rotation(const float rot[3], float A[3][3]) {
    const float bx = -rot[0] * (2 * PI_F / 512), by = -rot[1] * (2 * PI_F / 512), bz = -rot[2] * (2 * PI_F / 512);
    const float sx = sinf(bx), sy = sinf(by), sz = sinf(bz), cx = cosf(bx), cy = cosf(by), cz = cosf(bz);
    A[0][0] = cy * cz + sy * sx * sz;
    A[0][1] = cz * sy * sx - cy * sz;
    A[0][2] = cx * sy;
    A[1][0] = cx * sz;
    A[1][1] = cx * cz;
    A[1][2] = -sx;
    A[2][0] = cy * sx * sz - cz * sy;
    A[2][1] = cy * cz * sx + sy * sz;
    A[2][2] = cy * cx;
}

void render_camera(const render_cam_t* cam) {
    float A[3][3];
    rotation(cam->rot, A);
    // the inverse of a rotation is its transpose
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) R.cam_rot[i][j] = A[j][i];
    for (int k = 0; k < 3; k++) R.cam_pos[k] = cam->pos[k] / UNIT;
    R.focal = (cam->focal > 0 ? cam->focal : 512) / UNIT;
}

static inline void to_camera(const float w[3], float out[3]) {
    const float d[3] = {w[0] - R.cam_pos[0], w[1] - R.cam_pos[1], w[2] - R.cam_pos[2]};
    for (int i = 0; i < 3; i++) out[i] = R.cam_rot[i][0] * d[0] + R.cam_rot[i][1] * d[1] + R.cam_rot[i][2] * d[2];
}

// small3dlib's screen: x = W/2 + x/z * f * W/2, y = H/2 - y/z * f * W/2
#define HALF_W (DEMO_W * 0.5f)
#define HALF_H (DEMO_H * 0.5f)

int render_project(const float p[3], int* x, int* y, int32_t* depth) {
    float c[3];
    to_camera(p, c);
    if (c[2] <= NEAR_Z) return 0;
    const float k = R.focal * HALF_W / c[2];
    *x            = (int)floorf(HALF_W + c[0] * k);
    *y            = (int)floorf(HALF_H - c[1] * k);
    *depth        = (int32_t)(c[2] * UNIT);
    return 1;
}

// ---------------------------------------------------------------- vertices

// Visible at all; *radius_px: the sphere's radius on the screen, in pixels
static int sphere_visible(const render_obj_t* o, const float A[3][3], float sc, float* radius_px) {
    const demo_mesh_t* m  = o->mesh;
    const float        lc[3] = {m->sphere[0] * sc, m->sphere[1] * sc, m->sphere[2] * sc};
    float              w[3], c[3];
    for (int i = 0; i < 3; i++) w[i] = o->pos[i] / UNIT + A[i][0] * lc[0] + A[i][1] * lc[1] + A[i][2] * lc[2];
    to_camera(w, c);
    const float r = m->sphere[3] * sc;
    // |x| <= z / f, |y| <= z * (H/W) / f
    const float kx = 1.0f / R.focal, ky = (HALF_H / HALF_W) / R.focal;
    if (c[2] < NEAR_Z - r) return 0;
    const float nx = sqrtf(1 + kx * kx), ny = sqrtf(1 + ky * ky);
    if (c[0] - kx * c[2] > r * nx || -c[0] - kx * c[2] > r * nx) return 0;
    if (c[1] - ky * c[2] > r * ny || -c[1] - ky * c[2] > r * ny) return 0;
    *radius_px = c[2] > r ? r * R.focal * HALF_W / c[2] : 1e9f;
    return 1;
}

// The LOD for an object of radius_px on the screen: the finest copy with at
// most LOD_DENSITY triangles per square pixel of its radius. About half the
// triangles face away, and the rest cover some pi r^2 / 2 pixels, so 0.15
// gives a visible triangle some 20 pixels (the probe at 100-112 s: 15 pixels
// a triangle with 6.7K vertices and 2K triangles set up per core; geometry,
// not pixels, cost the time).
static const demo_mesh_t* pick_lod(const demo_mesh_t* m, float radius_px) {
    const float budget = lod_density * radius_px * radius_px;
    int         want   = -1;  // -1: the full mesh
    while (want + 1 < DEMO_LODS && m->lod[want + 1] != NULL &&
           (want < 0 ? m->triangle_count : m->lod[want]->triangle_count) > budget)
        want++;
#ifndef ESP_PLATFORM
    const char* force = getenv("R3D_LOD");
    if (force != NULL) {
        want = atoi(force) - 1;  // 0 full, 1, 2, 3
        while (want >= 0 && m->lod[want] == NULL) want--;
    }
#endif
    return want >= 0 ? m->lod[want] : m;
}

static inline float clamp01(float v) {
    return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
}

// What one object's vertices share: its matrix to the camera, and the lights
// in its own frame (rotated, in metres), so that a vertex needs no world
// position or world normal
typedef struct {
    float M[3][3], t[3];  // camera = M * local + t
    float sun[3];         // the sun's direction
    float fire[3];        // the fire's place
    int   near_fire;      // within the fire's reach at all
    int   two_sided;
} obj_frame_t;

// Light and fog of one vertex at l (the object's frame, metres) with normal n
static void shade(const obj_frame_t* of, const float l[3], const float n[3], float dist, vert_t* v) {
    const render_light_t* L = R.light;
    float                 d = n[0] * of->sun[0] + n[1] * of->sun[1] + n[2] * of->sun[2];
    if (of->two_sided && d < 0.0f) d = -d;
    if (d < 0.0f) d = 0.0f;
    float r = L->ambient[0] + L->sun[0] * d, g = L->ambient[1] + L->sun[1] * d, b = L->ambient[2] + L->sun[2] * d;
    if (of->near_fire) {
        const float dx = of->fire[0] - l[0], dy = of->fire[1] - l[1], dz = of->fire[2] - l[2];
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 < L->fire_radius * L->fire_radius) {
            const float dl  = sqrtf(d2) + 1e-3f;
            const float idl = 1.0f / dl;
            float       att = 1.0f - dl * (1.0f / L->fire_radius);
            att *= att;
            float nf = (n[0] * dx + n[1] * dy + n[2] * dz) * idl;
            if (of->two_sided && nf < 0.0f) nf = -nf;
            nf = 0.35f + 0.65f * (nf > 0.0f ? nf : 0.0f);
            r += L->fire[0] * att * nf;
            g += L->fire[1] * att * nf;
            b += L->fire[2] * att * nf;
        }
    }
    float fog = 0.0f;
    if (L->fog_end > 0.0f) fog = clamp01((dist - L->fog_start) * R.fog_k);
    v->l[0] = r * (1.0f - fog);
    v->l[1] = g * (1.0f - fog);
    v->l[2] = b * (1.0f - fog);
    v->f[0] = L->fog[0] * fog * 31.0f;
    v->f[1] = L->fog[1] * fog * 63.0f;
    v->f[2] = L->fog[2] * fog * 31.0f;
}

// ---------------------------------------------------------------- triangles

static void project(vert_t* v) {
    const float iw = 1.0f / v->z;
    const float k  = R.focal * HALF_W * iw;
    v->sx          = HALF_W + v->x * k;
    v->sy          = HALF_H - v->y * k;
    v->iw          = iw;
}

static void lerp_vert(const vert_t* a, const vert_t* b, float t, vert_t* o) {
    o->x = a->x + (b->x - a->x) * t;
    o->y = a->y + (b->y - a->y) * t;
    o->z = a->z + (b->z - a->z) * t;
    o->u = a->u + (b->u - a->u) * t;
    o->v = a->v + (b->v - a->v) * t;
    for (int c = 0; c < 3; c++) {
        o->l[c] = a->l[c] + (b->l[c] - a->l[c]) * t;
        o->f[c] = a->f[c] + (b->f[c] - a->f[c]) * t;
    }
}

static HOT void setup(core_t* k, const vert_t* p0, const vert_t* p1, const vert_t* p2, const demo_mesh_t* m,
                  int emissive, int cull) {
    // small3dlib's winding: (y1-y0)(x2-x1) - (x1-x0)(y2-y1) < 0 is a back face
    // for culling mode 2. That is the negative of the area below.
    float area = (p1->sx - p0->sx) * (p2->sy - p0->sy) - (p2->sx - p0->sx) * (p1->sy - p0->sy);
    if (cull && area > 0.0f) return;
    if (area > 0.0f) {  // two-sided, seen from behind: turn it
        const vert_t* t = p1;
        p1               = p2;
        p2               = t;
        area             = -area;
    }
    area = -area;  // now positive
    if (area < 1e-6f) return;
    float bx0 = fminf(p0->sx, fminf(p1->sx, p2->sx)), bx1 = fmaxf(p0->sx, fmaxf(p1->sx, p2->sx));
    float by0 = fminf(p0->sy, fminf(p1->sy, p2->sy)), by1 = fmaxf(p0->sy, fmaxf(p1->sy, p2->sy));
    if (bx1 < 0.0f || by1 < 0.0f || bx0 >= DEMO_W || by0 >= DEMO_H) return;
    if (full(k)) return;
    tri_t*         t = &k->tris[slot(k, k->ntris)];
    const vert_t* v[3] = {p0, p2, p1};  // turned so that the edges below are >= 0 inside
    // E_ij(x, y) = (y - yi)(xj - xi) - (x - xi)(yj - yi): A x + B y + C
    for (int e = 0; e < 3; e++) {
        const vert_t* a = v[e];
        const vert_t* b = v[(e + 1) % 3];
        t->ea[e]         = a->sy - b->sy;
        t->eb[e]         = b->sx - a->sx;
        t->ec[e]         = a->sx * b->sy - a->sy * b->sx;
        t->inv_a[e]      = t->ea[e] != 0.0f ? 1.0f / t->ea[e] : 0.0f;
    }
    // Planes from p0, p1, p2
    const float dx1 = p1->sx - p0->sx, dy1 = p1->sy - p0->sy, dx2 = p2->sx - p0->sx, dy2 = p2->sy - p0->sy;
    const float inv = 1.0f / (dx1 * dy2 - dx2 * dy1);
    const float a0[PLANES] = {p0->iw, p0->u * p0->iw, p0->v * p0->iw, p0->l[0], p0->l[1], p0->l[2], p0->f[0], p0->f[1], p0->f[2]};
    const float a1[PLANES] = {p1->iw, p1->u * p1->iw, p1->v * p1->iw, p1->l[0], p1->l[1], p1->l[2], p1->f[0], p1->f[1], p1->f[2]};
    const float a2[PLANES] = {p2->iw, p2->u * p2->iw, p2->v * p2->iw, p2->l[0], p2->l[1], p2->l[2], p2->f[0], p2->f[1], p2->f[2]};
    t->x0 = p0->sx;
    t->y0 = p0->sy;
    int plain = emissive;
    for (int i = 0; i < PLANES; i++) {
        const float d1 = a1[i] - a0[i], d2 = a2[i] - a0[i];
        t->a0[i]       = a0[i];
        t->ax[i]       = (d1 * dy2 - d2 * dy1) * inv;
        t->ay[i]       = (d2 * dx1 - d1 * dx2) * inv;
    }
    t->flat = 0;
    if (!emissive && area < 2.0f * FLAT_AREA) {  // area is twice the triangle's
        for (int i = P_LR; i < PLANES; i++) {
            t->a0[i] = (a0[i] + a1[i] + a2[i]) * (1.0f / 3.0f);
            t->ax[i] = t->ay[i] = 0.0f;
        }
        t->flat = 1;
    }
    if (!emissive) {
        plain = 1;
        for (int i = P_LR; i < PLANES; i++) {
            const float want = i <= P_LB ? 1.0f : 0.0f;
            if (fabsf(a0[i] - want) > 0.002f || fabsf(a1[i] - want) > 0.002f || fabsf(a2[i] - want) > 0.002f) plain = 0;
        }
    }
    t->plain       = (uint8_t)plain;
    t->mode        = 0;
    t->tex         = m->texels;
    t->tex_mask_u  = (uint16_t)(m->tex_w - 1);
    t->tex_shift_v = (uint16_t)(31 - __builtin_clz(m->tex_w));
    t->bx0         = (int16_t)fmaxf(0.0f, floorf(bx0));
    t->by0         = (int16_t)fmaxf(0.0f, floorf(by0));
    t->bx1         = (int16_t)fminf(DEMO_W - 1, ceilf(bx1));
    t->by1         = (int16_t)fminf(DEMO_H - 1, ceilf(by1));
    int16_t* bb    = k->bbox[slot(k, k->ntris)];
    bb[0] = t->bx0, bb[1] = t->by0, bb[2] = t->bx1, bb[3] = t->by1;
    k->ntris++;
}

// One object's triangles (of mesh m, o's mesh or one of its LODs), from its
// vertices in k->verts
static void object_triangles(core_t* k, const render_obj_t* o, const demo_mesh_t* m, const vert_t* vs) {
    const int          cull     = !o->two_sided;
    const int          emissive = o->emissive;
    for (uint32_t t = 0; t < m->triangle_count; t++) {
        const uint16_t* ix = &m->triangles[t * 3];
        const vert_t*   a  = &vs[ix[0]], *b = &vs[ix[1]], *c = &vs[ix[2]];
        const int       in = a->in + b->in + c->in;
        if (in == 0) continue;
        if (in == 3) {
            setup(k, a, b, c, m, emissive, cull);
            continue;
        }
        // Cut at the near plane: one or two triangles
        vert_t poly[4];
        int    n = 0;
        for (int i = 0; i < 3; i++) {
            const vert_t* va = &vs[ix[i]];
            const vert_t* vb = &vs[ix[(i + 1) % 3]];
            const int     ai = va->z >= NEAR_Z, bi = vb->z >= NEAR_Z;
            if (ai) poly[n++] = *va;
            if (ai != bi) lerp_vert(va, vb, (NEAR_Z - va->z) / (vb->z - va->z), &poly[n++]);
        }
        for (int i = 0; i < n; i++) project(&poly[i]);
        for (int i = 2; i < n; i++) setup(k, &poly[0], &poly[i - 1], &poly[i], m, emissive, cull);
    }
}

static uint64_t now(void);
static void object_shadow(core_t* k, int index);

static HOT void object_vertices(core_t* k, int index) {
    const uint64_t      t0 = now();
    const render_obj_t* o  = &R.objs[index];
    const demo_mesh_t*  m  = R.obj_mesh[index];
    if (m == NULL || m->vertex_count > max_verts) return;
    const float sc        = o->scale / UNIT / UNIT;  // mesh units to metres
    const float(*A)[3]    = R.obj_A[index];
    const float radius_px = R.obj_px[index];
#ifndef ESP_PLATFORM
    const int before = k->ntris;
#endif
    const float pos[3] = {o->pos[0] / UNIT, o->pos[1] / UNIT, o->pos[2] / UNIT};
    const float tw = (float)m->tex_w / UNIT, th = (float)m->tex_h / UNIT;  // uv units to texels

    // The object's frame: camera = R (pos + A l - cam) = (R A) l + R (pos - cam)
    obj_frame_t of;
    const float d[3] = {pos[0] - R.cam_pos[0], pos[1] - R.cam_pos[1], pos[2] - R.cam_pos[2]};
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) of.M[i][j] = R.cam_rot[i][0] * A[0][j] + R.cam_rot[i][1] * A[1][j] + R.cam_rot[i][2] * A[2][j];
        of.t[i] = R.cam_rot[i][0] * d[0] + R.cam_rot[i][1] * d[1] + R.cam_rot[i][2] * d[2];
    }
    // directions and places into the object's frame: A's transpose
    const render_light_t* L = R.light;
    const float           fd[3] = {L->fire_pos[0] - pos[0], L->fire_pos[1] - pos[1], L->fire_pos[2] - pos[2]};
    for (int j = 0; j < 3; j++) {
        of.sun[j]  = A[0][j] * L->sun_dir[0] + A[1][j] * L->sun_dir[1] + A[2][j] * L->sun_dir[2];
        of.fire[j] = A[0][j] * fd[0] + A[1][j] * fd[1] + A[2][j] * fd[2];
    }
    of.two_sided = o->two_sided;
    of.near_fire = 0;
    if (L->fire_radius > 0.0f && !o->emissive) {
        // the sphere's centre, in the object's frame, against the fire's reach
        const float c[3] = {m->sphere[0] * sc - of.fire[0], m->sphere[1] * sc - of.fire[1], m->sphere[2] * sc - of.fire[2]};
        const float reach = L->fire_radius + m->sphere[3] * sc;
        of.near_fire      = c[0] * c[0] + c[1] * c[1] + c[2] * c[2] < reach * reach;
    }

    vert_t* vs = m->vertex_count <= FAST_VERTS ? k->verts_fast : k->verts;
    for (uint32_t i = 0; i < m->vertex_count; i++) {
        const int32_t* p    = &m->vertices[i * 3];
        const float    l[3] = {p[0] * sc, p[1] * sc, p[2] * sc};
        vert_t*        v    = &vs[i];
        v->x                = of.M[0][0] * l[0] + of.M[0][1] * l[1] + of.M[0][2] * l[2] + of.t[0];
        v->y                = of.M[1][0] * l[0] + of.M[1][1] * l[1] + of.M[1][2] * l[2] + of.t[1];
        v->z                = of.M[2][0] * l[0] + of.M[2][1] * l[1] + of.M[2][2] * l[2] + of.t[2];
        v->in               = v->z >= NEAR_Z;
        v->u                = m->uvs[i * 2] * tw;
        v->v                = m->uvs[i * 2 + 1] * th;
        if (o->emissive) {
            v->l[0] = v->l[1] = v->l[2] = 1.0f;
            v->f[0] = v->f[1] = v->f[2] = 0.0f;
        } else {
            const float dist = L->fog_end > 0.0f ? sqrtf(v->x * v->x + v->y * v->y + v->z * v->z) : 0.0f;
            shade(&of, l, &m->vtx_normal[i * 3], dist, v);
        }
        if (v->in) project(v);
    }
    k->stats.verts += m->vertex_count;
    const uint64_t t1 = now();
    k->stats.vert_us += (uint32_t)(t1 - t0);
    object_triangles(k, o, m, vs);
    k->stats.tri_us += (uint32_t)(now() - t1);
#ifndef ESP_PLATFORM
    if (getenv("R3D_LIST")) {
        fprintf(stderr, "OBJ %-12s tris %5u set %5d dist %6.2f px %6.1f lod %d nv %u\n", m->name, (unsigned)m->triangle_count,
                k->ntris - before, of.t[2], radius_px, m == o->mesh ? 0 : m == o->mesh->lod[0] ? 1 : m == o->mesh->lod[1] ? 2 : 3, (unsigned)m->vertex_count);
    }
#endif
}

// Bins: which triangles touch which tile, in drawing order
static HOT void bin(core_t* k) {
    memset(k->bin_count, 0, sizeof(k->bin_count));
    for (int i = 0; i < k->ntris; i++) {
        const int16_t* b = k->bbox[slot(k, i)];
        for (int ty = b[1] / TILE_H; ty <= b[3] / TILE_H; ty++)
            for (int tx = b[0] / TILE_W; tx <= b[2] / TILE_W; tx++) k->bin_count[ty * TILES_X + tx]++;
    }
    int total = 0;
    for (int i = 0; i < TILES; i++) {
        k->bin_start[i] = total;
        total += k->bin_count[i];
    }
    k->bin_start[TILES] = total;
    if (total > (int)max_bins) {  // too many: drop the latest triangles
        k->ntris /= 2;
        bin(k);
        return;
    }
    int fill[TILES];
    memcpy(fill, k->bin_start, sizeof(fill));
    for (int i = 0; i < k->ntris; i++) {
        const int16_t* b = k->bbox[slot(k, i)];
        for (int ty = b[1] / TILE_H; ty <= b[3] / TILE_H; ty++)
            for (int tx = b[0] / TILE_W; tx <= b[2] / TILE_W; tx++) k->bin_index[fill[ty * TILES_X + tx]++] = (uint16_t)slot(k, i);
    }
}

// ---------------------------------------------------------------- pixels

static const uint8_t bayer[4][4] = {
    {8, 136, 40, 168}, {200, 72, 232, 104}, {56, 184, 24, 152}, {248, 120, 216, 88}};

static HOT void draw_tri(core_t* k, const tri_t* t, int tx0, int ty0) {
    const int x_lo = tx0, x_hi = tx0 + TILE_W - 1 < DEMO_W - 1 ? tx0 + TILE_W - 1 : DEMO_W - 1;
    const int y_lo = t->by0 > ty0 ? t->by0 : ty0;
    int       y_hi = t->by1 < ty0 + TILE_H - 1 ? t->by1 : ty0 + TILE_H - 1;
    if (y_hi > DEMO_H - 1) y_hi = DEMO_H - 1;
    const uint16_t* tex   = t->tex;
    const uint32_t  mask  = t->tex_mask_u;
    const uint32_t  shift = t->tex_shift_v;
    const int       no_tex = R.debug & RENDER_DEBUG_NO_TEXTURE;
    const int       plain  = t->plain || (R.debug & RENDER_DEBUG_NO_LIGHT);
    int             drawn  = 0;
    // the light and fog steps along a row, 16.16
    int32_t dlr = 0, dlg = 0, dlb = 0, dfr = 0, dfg = 0, dfb = 0;
    // a flat triangle's light and fog, 16.16
    int32_t flr = 0, flg = 0, flb = 0, ffr = 0, ffg = 0, ffb = 0;
    const int flat = t->flat && !plain;
    if (flat) {
        flr = (int32_t)(t->a0[P_LR] * 65536.0f);
        flg = (int32_t)(t->a0[P_LG] * 65536.0f);
        flb = (int32_t)(t->a0[P_LB] * 65536.0f);
        ffr = (int32_t)(t->a0[P_FR] * 65536.0f);
        ffg = (int32_t)(t->a0[P_FG] * 65536.0f);
        ffb = (int32_t)(t->a0[P_FB] * 65536.0f);
    } else if (!plain) {
        dlr = (int32_t)(t->ax[P_LR] * 65536.0f);
        dlg = (int32_t)(t->ax[P_LG] * 65536.0f);
        dlb = (int32_t)(t->ax[P_LB] * 65536.0f);
        dfr = (int32_t)(t->ax[P_FR] * 65536.0f);
        dfg = (int32_t)(t->ax[P_FG] * 65536.0f);
        dfb = (int32_t)(t->ax[P_FB] * 65536.0f);
    }
    for (int y = y_lo; y <= y_hi; y++) {
        const float py = y + 0.5f;
        // bounds on the pixel centre c = x + 0.5
        float lo = x_lo + 0.5f, hi = x_hi + 0.5f;
        int   empty = 0;
        for (int e = 0; e < 3; e++) {
            const float rest = t->eb[e] * py + t->ec[e];
            if (t->ea[e] > 0.0f) {
                const float b = -rest * t->inv_a[e];  // c >= b
                if (b > lo) lo = b;
            } else if (t->ea[e] < 0.0f) {
                const float b = -rest * t->inv_a[e];  // c <= b
                if (b < hi) hi = b;
            } else if (rest < 0.0f) {
                empty = 1;
            }
        }
        if (empty || hi < lo) continue;
        // lo >= x_lo + 0.5 >= 0.5 and hi >= lo: both are >= 0 after the
        // half pixel, where a cast is floor (no libm call)
        const float lo5 = lo - 0.5f, hi5 = hi - 0.5f;
        int         xs  = (int)lo5;
        if ((float)xs < lo5) xs++;
        int xe = (int)hi5;
        if (xs < x_lo) xs = x_lo;
        if (xe > x_hi) xe = x_hi;
        if (xs > xe) continue;

        const float     fx  = xs + 0.5f - t->x0, fy = py - t->y0;
        float           iw  = t->a0[P_IW] + t->ax[P_IW] * fx + t->ay[P_IW] * fy;
        float           uw  = t->a0[P_UW] + t->ax[P_UW] * fx + t->ay[P_UW] * fy;
        float           vw  = t->a0[P_VW] + t->ax[P_VW] * fx + t->ay[P_VW] * fy;
        const float     diw = t->ax[P_IW], duw = t->ax[P_UW], dvw = t->ax[P_VW];
        int32_t         lr = flr, lg = flg, lb = flb, fr = ffr, fg = ffg, fb = ffb;
        if (!plain && !flat) {
            lr  = (int32_t)((t->a0[P_LR] + t->ax[P_LR] * fx + t->ay[P_LR] * fy) * 65536.0f);
            lg  = (int32_t)((t->a0[P_LG] + t->ax[P_LG] * fx + t->ay[P_LG] * fy) * 65536.0f);
            lb  = (int32_t)((t->a0[P_LB] + t->ax[P_LB] * fx + t->ay[P_LB] * fy) * 65536.0f);
            fr  = (int32_t)((t->a0[P_FR] + t->ax[P_FR] * fx + t->ay[P_FR] * fy) * 65536.0f);
            fg  = (int32_t)((t->a0[P_FG] + t->ax[P_FG] * fx + t->ay[P_FG] * fy) * 65536.0f);
            fb  = (int32_t)((t->a0[P_FB] + t->ax[P_FB] * fx + t->ay[P_FB] * fy) * 65536.0f);
        }
        const uint8_t* dither = bayer[y & 3];
        uint16_t* crow = k->tile_colour + (y - ty0) * TILE_W - tx0;
        float*    zrow = k->tile_depth + (y - ty0) * TILE_W - tx0;
        // Texture coordinates exact at the ends of runs of 8, straight between
        float     w0   = 1.0f / iw;
        int32_t   u    = (int32_t)(uw * w0 * 65536.0f), v = (int32_t)(vw * w0 * 65536.0f);
        for (int x = xs; x <= xe;) {
            const int   run = xe - x + 1 < 8 ? xe - x + 1 : 8;
            const float iw1 = iw + diw * run;
            const float w1  = 1.0f / iw1;
            const int32_t u1 = (int32_t)((uw + duw * run) * w1 * 65536.0f);
            const int32_t v1 = (int32_t)((vw + dvw * run) * w1 * 65536.0f);
            // a run of 8 (all but a row's last) divides by a shift
            const int32_t du = run == 8 ? (u1 - u) >> 3 : (u1 - u) / run;
            const int32_t dv = run == 8 ? (v1 - v) >> 3 : (v1 - v) / run;
            for (int i = 0; i < run; i++, x++) {
                if (iw > zrow[x]) {
                    zrow[x] = iw;
                    drawn++;
                    uint32_t tx;
                    if (no_tex) {
                        tx = 0x8410;
                    } else {
                        tx = tex[((((uint32_t)v >> 16) & mask) << shift) | (((uint32_t)u >> 16) & mask)];
                    }
                    if (plain) {
                        crow[x] = (uint16_t)tx;
                    } else {
                        // 32-bit only: the light as 8.8 times the channel, plus a
                        // 4x4 ordered dither below the RGB565 step: no bands
                        const int32_t d = dither[x & 3];
                        int32_t r = ((int32_t)(tx >> 11) * (lr >> 8) + (fr >> 8) + d) >> 8;
                        int32_t g = ((int32_t)((tx >> 5) & 63) * (lg >> 8) + (fg >> 8) + d) >> 8;
                        int32_t b = ((int32_t)(tx & 31) * (lb >> 8) + (fb >> 8) + d) >> 8;
                        r         = r < 0 ? 0 : r > 31 ? 31 : r;
                        g         = g < 0 ? 0 : g > 63 ? 63 : g;
                        b         = b < 0 ? 0 : b > 31 ? 31 : b;
                        crow[x]   = (uint16_t)(r << 11 | g << 5 | b);
                    }
                }
                iw += diw;
                u += du;
                v += dv;
                lr += dlr, lg += dlg, lb += dlb, fr += dfr, fg += dfg, fb += dfb;
            }
            uw += duw * run;
            vw += dvw * run;
            iw = iw1;
            u  = u1;
            v  = v1;
        }
    }
    k->pixels += (uint32_t)drawn;
    k->triangles++;
}

static inline uint16_t add565(uint16_t a, uint32_t r, uint32_t g, uint32_t b) {
    r += a >> 11;
    g += (a >> 5) & 63;
    b += a & 31;
    if (r > 31) r = 31;
    if (g > 63) g = 63;
    if (b > 31) b = 31;
    return (uint16_t)(r << 11 | g << 5 | b);
}


// ------------------------------------------------------------ the baked set

// One baked triangle: the edges and the planes of 1/w, u/w and v/w only
static HOT void setup_baked(core_t* k, const vert_t* p0, const vert_t* p1, const vert_t* p2, const render_tex_t* tex,
                            int mode, int cull, float density, const int16_t light[6]) {
    float area = (p1->sx - p0->sx) * (p2->sy - p0->sy) - (p2->sx - p0->sx) * (p1->sy - p0->sy);
    if (area > 0.0f) {
        if (cull) return;
        const vert_t* t = p1;
        p1               = p2;
        p2               = t;
        area             = -area;
    }
    if (area > -1e-6f) return;
    const float bx0 = fminf(p0->sx, fminf(p1->sx, p2->sx)), bx1 = fmaxf(p0->sx, fmaxf(p1->sx, p2->sx));
    const float by0 = fminf(p0->sy, fminf(p1->sy, p2->sy)), by1 = fmaxf(p0->sy, fmaxf(p1->sy, p2->sy));
    if (bx1 < 0.0f || by1 < 0.0f || bx0 >= DEMO_W || by0 >= DEMO_H) return;
    if (full(k)) return;
    tri_t*         t    = &k->tris[slot(k, k->ntris)];
    const vert_t*  v[3] = {p0, p2, p1};
    for (int e = 0; e < 3; e++) {
        const vert_t* a = v[e];
        const vert_t* b = v[e == 2 ? 0 : e + 1];
        t->ea[e]         = a->sy - b->sy;
        t->eb[e]         = b->sx - a->sx;
        t->ec[e]         = a->sx * b->sy - a->sy * b->sx;
        t->inv_a[e]      = t->ea[e] != 0.0f ? 1.0f / t->ea[e] : 0.0f;
    }
    const float dx1 = p1->sx - p0->sx, dy1 = p1->sy - p0->sy, dx2 = p2->sx - p0->sx, dy2 = p2->sy - p0->sy;
    const float inv   = -1.0f / area;
    const float a0[3] = {p0->iw, p0->u * p0->iw, p0->v * p0->iw};
    const float a1[3] = {p1->iw, p1->u * p1->iw, p1->v * p1->iw};
    const float a2[3] = {p2->iw, p2->u * p2->iw, p2->v * p2->iw};
    const float w     = dx1 * dy2 - dx2 * dy1;  // signed
    const float iv    = w != 0.0f ? 1.0f / w : inv;
    t->x0 = p0->sx;
    t->y0 = p0->sy;
    for (int i = 0; i < 3; i++) {
        const float d1 = a1[i] - a0[i], d2 = a2[i] - a0[i];
        t->a0[i]       = a0[i];
        t->ax[i]       = (d1 * dy2 - d2 * dy1) * iv;
        t->ay[i]       = (d2 * dx1 - d1 * dx2) * iv;
    }
    if (mode == RENDER_WATER && by1 > k->water_y1) k->water_y1 = by1 < DEMO_H ? (int)by1 + 1 : DEMO_H;
    t->mode = (uint8_t)(1 + mode);
    t->bt   = tex;
    t->rho  = density / (R.focal * HALF_W);
    if (light) memcpy(t->k, light, sizeof(t->k));
    t->bx0      = (int16_t)(bx0 > 0.0f ? (int)bx0 : 0);
    t->by0      = (int16_t)(by0 > 0.0f ? (int)by0 : 0);
    t->bx1      = (int16_t)(bx1 < DEMO_W - 2 ? (int)bx1 + 1 : DEMO_W - 1);
    t->by1      = (int16_t)(by1 < DEMO_H - 2 ? (int)by1 + 1 : DEMO_H - 1);
    int16_t* bb = k->bbox[slot(k, k->ntris)];
    bb[0] = t->bx0, bb[1] = t->by0, bb[2] = t->bx1, bb[3] = t->by1;
    k->ntris++;
}

static HOT void tri_baked(core_t* k, const vert_t* a, const vert_t* b, const vert_t* c, const render_tex_t* tex, int mode,
                          int cull, float density, const int16_t light[6]) {
    const int in = a->in + b->in + c->in;
    if (in == 3) {
        setup_baked(k, a, b, c, tex, mode, cull, density, light);
        return;
    }
    if (in == 0) return;
    const vert_t* vs[3] = {a, b, c};
    vert_t        poly[4];
    int           n = 0;
    for (int i = 0; i < 3; i++) {
        const vert_t* va = vs[i];
        const vert_t* vb = vs[(i + 1) % 3];
        if (va->in) poly[n++] = *va;
        if (va->in != vb->in) {
            const float t = (NEAR_Z - va->z) / (vb->z - va->z);
            vert_t*     o = &poly[n++];
            o->x = va->x + (vb->x - va->x) * t, o->y = va->y + (vb->y - va->y) * t, o->z = NEAR_Z;
            o->u = va->u + (vb->u - va->u) * t, o->v = va->v + (vb->v - va->v) * t;
        }
    }
    for (int i = 0; i < n; i++) project(&poly[i]);
    for (int i = 2; i < n; i++) setup_baked(k, &poly[0], &poly[i - 1], &poly[i], tex, mode, cull, density, light);
}

static inline int16_t fix88(float v) {
    return (int16_t)(v < 0.0f ? 0 : v > 8.0f ? 2048 : (int)(v * 256.0f));
}

static int chunk_visible(const render_chunk_t* c) {
    if (c->mode == RENDER_SKY) return 1;
    float p[3];
    to_camera(c->sphere, p);
    const float r  = c->sphere[3];
    const float kx = 1.0f / R.focal, ky = (HALF_H / HALF_W) / R.focal;
    if (p[2] < NEAR_Z - r) return 0;
    const float nx = r * sqrtf(1 + kx * kx), ny = r * sqrtf(1 + ky * ky);
    return !(p[0] - kx * p[2] > nx || -p[0] - kx * p[2] > nx || p[1] - ky * p[2] > ny || -p[1] - ky * p[2] > ny);
}

static HOT void chunk_item(core_t* k, const render_chunk_t* c) {
    const uint64_t t0 = now();
    const render_set_t* S = R.set;
    vert_t*        vs = c->nv <= FAST_VERTS ? k->verts_fast : k->verts;
    // the sky goes with the camera: it is far away
    const float o[3] = {c->mode == RENDER_SKY ? 0 : R.cam_pos[0], c->mode == RENDER_SKY ? 0 : R.cam_pos[1],
                        c->mode == RENDER_SKY ? 0 : R.cam_pos[2]};
    const float kf = R.focal * HALF_W;
    for (int i = 0; i < c->nv; i++) {
        const float* p = &c->verts[i * 5];
        const float  x = p[0] - o[0], y = p[1] - o[1], z = p[2] - o[2];
        vert_t*      v = &vs[i];
        v->x           = R.cam_rot[0][0] * x + R.cam_rot[0][1] * y + R.cam_rot[0][2] * z;
        v->y           = R.cam_rot[1][0] * x + R.cam_rot[1][1] * y + R.cam_rot[1][2] * z;
        v->z           = R.cam_rot[2][0] * x + R.cam_rot[2][1] * y + R.cam_rot[2][2] * z;
        v->u           = p[3];
        v->v           = p[4];
        v->in          = v->z >= NEAR_Z;
        if (v->in) {
            const float iw = 1.0f / v->z;
            v->iw          = iw;
            v->sx          = HALF_W + v->x * kf * iw;
            v->sy          = HALF_H - v->y * kf * iw;
        }
    }
    const uint64_t t1 = now();
    int16_t        light[6];
    for (int i = 0; i < 3; i++) {
        light[i]     = fix88(c->mode == RENDER_SKY ? S->sky[i] : S->ka[i]);
        light[3 + i] = fix88(S->kb[i]);
    }
    const uint16_t* ix = c->tris;
    for (int i = 0; i < c->nt; i++, ix += 3)
        tri_baked(k, &vs[ix[0]], &vs[ix[1]], &vs[ix[2]], c->tex, c->mode, !c->two_sided, c->density, light);
    k->stats.verts += c->nv;
    k->stats.vert_us += (uint32_t)(t1 - t0);
    k->stats.tri_us += (uint32_t)(now() - t1);
}

#define CARD_FAR 11.0f
static HOT void card_item(core_t* k, int first, int last) {
    const uint64_t      t0 = now();
    const render_set_t* S  = R.set;
    const float         kf = R.focal * HALF_W;
    for (int i = first; i < last; i++) {
        const render_card_t* q = &S->cards[i];
        float                c[3];
        to_camera(q->pos, c);
        if (c[2] < NEAR_Z + 0.15f || c[2] > CARD_FAR) continue;
        if (fabsf(c[0]) > c[2] / R.focal + q->w) continue;
        // upright in the world, its width along the camera's x: the corners
        // are the foot and the top, half a width to each side
        const float ux[3] = {R.cam_rot[0][1], R.cam_rot[1][1], R.cam_rot[2][1]};  // the world's up, for the camera
        const float hw = q->w * 0.5f;
        vert_t      v[4];
        for (int j = 0; j < 4; j++) {
            const float up = j >= 2 ? q->h : 0.0f, sd = (j == 1 || j == 2 ? hw : -hw) + (j >= 2 ? q->lean : 0.0f);
            v[j].x  = c[0] + ux[0] * up + sd;
            v[j].y  = c[1] + ux[1] * up;
            v[j].z  = c[2] + ux[2] * up;
            v[j].in = v[j].z >= NEAR_Z;
            v[j].u  = j == 1 || j == 2 ? q->u1 : q->u0;
            v[j].v  = j >= 2 ? q->v0 : q->v1;
            if (v[j].in) {
                v[j].iw = 1.0f / v[j].z;
                v[j].sx = HALF_W + v[j].x * kf * v[j].iw;
                v[j].sy = HALF_H - v[j].y * kf * v[j].iw;
            }
        }
        int16_t light[6];
        for (int j = 0; j < 3; j++) {
            light[j]     = fix88(q->k[j] * S->ka[j]);
            light[3 + j] = fix88(q->k[3 + j] * S->kb[j]);
        }
        const float density = (q->u1 - q->u0) / q->w;
        tri_baked(k, &v[0], &v[1], &v[2], S->card_tex, RENDER_CUTOUT, 0, density, light);
        tri_baked(k, &v[0], &v[2], &v[3], S->card_tex, RENDER_CUTOUT, 0, density, light);
        k->stats.verts += 4;
    }
    k->stats.vert_us += (uint32_t)(now() - t0);
}

// The shadow an object's mesh throws from R.set->shadow_from on the ground
static HOT void object_shadow(core_t* k, int index) {
    const render_obj_t* o = &R.objs[index];
    const demo_mesh_t*  m = o->mesh;
    while (m->triangle_count > 260 && m->lod[0] != NULL) m = m->lod[0];
    if (m->vertex_count > max_verts) return;
    const float  sc = o->scale / UNIT / UNIT;
    const float(*A)[3] = R.obj_A[index];
    const float* L  = R.set->shadow_from;
    vert_t*      vs = m->vertex_count <= FAST_VERTS ? k->verts_fast : k->verts;
    const float  px = o->pos[0] / UNIT, py = o->pos[1] / UNIT, pz = o->pos[2] / UNIT;
    for (uint32_t i = 0; i < m->vertex_count; i++) {
        const int32_t* p = &m->vertices[i * 3];
        const float    l[3] = {p[0] * sc, p[1] * sc, p[2] * sc};
        const float    x = px + A[0][0] * l[0] + A[0][1] * l[1] + A[0][2] * l[2];
        const float    y = py + A[1][0] * l[0] + A[1][1] * l[1] + A[1][2] * l[2];
        const float    z = pz + A[2][0] * l[0] + A[2][1] * l[1] + A[2][2] * l[2];
        float          d = L[1] - y;
        if (d < 0.35f) d = 0.35f;
        const float t    = L[1] / d;
        const float w[3] = {L[0] + (x - L[0]) * t, 0.0f, L[2] + (z - L[2]) * t};
        float       c[3];
        to_camera(w, c);
        vert_t* v = &vs[i];
        v->x = c[0], v->y = c[1], v->z = c[2];
        v->in = c[2] >= NEAR_Z;
        if (v->in) project(v);
    }
    const uint8_t dark = (uint8_t)(R.set->shadow * 255.0f);
    for (uint32_t i = 0; i < m->triangle_count && k->nshades < MAX_SHADES; i++) {
        const uint16_t* ix = &m->triangles[i * 3];
        const vert_t*   a = &vs[ix[0]], *b = &vs[ix[1]], *c = &vs[ix[2]];
        if (!(a->in && b->in && c->in)) continue;
        const float area = (b->sx - a->sx) * (c->sy - a->sy) - (c->sx - a->sx) * (b->sy - a->sy);
        if (area >= -0.5f) continue;  // the side away from the light covers the same ground
        const float bx0 = fminf(a->sx, fminf(b->sx, c->sx)), bx1 = fmaxf(a->sx, fmaxf(b->sx, c->sx));
        const float by0 = fminf(a->sy, fminf(b->sy, c->sy)), by1 = fmaxf(a->sy, fmaxf(b->sy, c->sy));
        if (bx1 < 0 || by1 < 0 || bx0 >= DEMO_W || by0 >= DEMO_H) continue;
        shade_t*      s    = &k->shades[k->nshades++];
        const vert_t* v[3] = {a, c, b};
        for (int e = 0; e < 3; e++) {
            const vert_t* p = v[e];
            const vert_t* q = v[e == 2 ? 0 : e + 1];
            s->ea[e] = p->sy - q->sy, s->eb[e] = q->sx - p->sx, s->ec[e] = p->sx * q->sy - p->sy * q->sx;
        }
        s->bx0  = (int16_t)(bx0 > 0 ? (int)bx0 : 0);
        s->by0  = (int16_t)(by0 > 0 ? (int)by0 : 0);
        s->bx1  = (int16_t)(bx1 < DEMO_W - 1 ? (int)bx1 : DEMO_W - 1);
        s->by1  = (int16_t)(by1 < DEMO_H - 1 ? (int)by1 : DEMO_H - 1);
        s->dark = dark;
    }
}

static HOT void draw_shades(core_t* k, int tx0, int ty0) {
    memset(k->tile_mask, 0, TILE_W * TILE_H);
    for (int c = 0; c < CORES; c++) {
        const core_t* src = &R.core[c];
        for (int i = 0; i < src->nshades; i++) {
            const shade_t* s = &src->shades[i];
            if (s->bx0 >= tx0 + TILE_W || s->bx1 < tx0 || s->by0 >= ty0 + TILE_H || s->by1 < ty0) continue;
            const int x0 = s->bx0 > tx0 ? s->bx0 : tx0, x1 = s->bx1 < tx0 + TILE_W - 1 ? s->bx1 : tx0 + TILE_W - 1;
            const int y0 = s->by0 > ty0 ? s->by0 : ty0, y1 = s->by1 < ty0 + TILE_H - 1 ? s->by1 : ty0 + TILE_H - 1;
            for (int y = y0; y <= y1; y++) {
                uint8_t*    row = k->tile_mask + (y - ty0) * TILE_W - tx0;
                const float py = y + 0.5f, px = x0 + 0.5f;
                float       e0 = s->ea[0] * px + s->eb[0] * py + s->ec[0], e1 = s->ea[1] * px + s->eb[1] * py + s->ec[1],
                      e2 = s->ea[2] * px + s->eb[2] * py + s->ec[2];
                for (int x = x0; x <= x1; x++, e0 += s->ea[0], e1 += s->ea[1], e2 += s->ea[2])
                    if (e0 >= 0 && e1 >= 0 && e2 >= 0) row[x] = s->dark;
            }
        }
    }
}

// Between two texels, each pixel takes one or the other by its place in a
// 4x4 pattern: with the panel's doubling it looks like a smooth picture
static const int32_t soft_u[4][4] = {
    {-30720, 2048, -22528, 10240}, {18432, -14336, 26624, -6144}, {-18432, 14336, -26624, 6144}, {30720, -2048, 22528, -10240}};
static const int32_t soft_v[4][4] = {
    {-10240, 22528, -2048, 30720}, {6144, -26624, 14336, -18432}, {-6144, 26624, -14336, 18432}, {10240, -22528, 2048, -30720}};

static inline __attribute__((always_inline)) void fill_baked(core_t* k, const tri_t* t, int tx0, int ty0, const int mode) {
    const int x_lo = tx0, x_hi = tx0 + TILE_W - 1 < DEMO_W - 1 ? tx0 + TILE_W - 1 : DEMO_W - 1;
    const int y_lo = t->by0 > ty0 ? t->by0 : ty0;
    int       y_hi = t->by1 < ty0 + TILE_H - 1 ? t->by1 : ty0 + TILE_H - 1;
    int       drawn = 0;
    const render_tex_t* tex = t->bt;
    const int32_t ar = t->k[0], ag = t->k[1], ab = t->k[2], br = t->k[3], bg = t->k[4], bb = t->k[5];
    const float   diw = t->ax[P_IW], duw = t->ax[P_UW], dvw = t->ax[P_VW];
    static const int bayer4[4][4] = {{8, 136, 40, 168}, {200, 72, 232, 104}, {56, 184, 24, 152}, {248, 120, 216, 88}};
    for (int y = y_lo; y <= y_hi; y++) {
        const float py = y + 0.5f;
        float       lo = x_lo + 0.5f, hi = x_hi + 0.5f;
        int         empty = 0;
        for (int e = 0; e < 3; e++) {
            const float rest = t->eb[e] * py + t->ec[e];
            if (t->ea[e] > 0.0f) {
                const float b = -rest * t->inv_a[e];
                if (b > lo) lo = b;
            } else if (t->ea[e] < 0.0f) {
                const float b = -rest * t->inv_a[e];
                if (b < hi) hi = b;
            } else if (rest < 0.0f) {
                empty = 1;
            }
        }
        if (empty || hi < lo) continue;
        const float lo5 = lo - 0.5f, hi5 = hi - 0.5f;
        int         xs  = (int)lo5;
        if ((float)xs < lo5) xs++;
        int xe = (int)hi5;
        if (xs < x_lo) xs = x_lo;
        if (xe > x_hi) xe = x_hi;
        if (xs > xe) continue;
        uint16_t* crow = k->tile_colour + (y - ty0) * TILE_W - tx0;
        float*    zrow = k->tile_depth + (y - ty0) * TILE_W - tx0;
        const float fx = xs + 0.5f - t->x0, fy = py - t->y0;
        float       iw = t->a0[P_IW] + t->ax[P_IW] * fx + t->ay[P_IW] * fy;
        if (mode == RENDER_WATER) {
            for (int x = xs; x <= xe; x++, iw += diw) {
                if (iw > zrow[x]) zrow[x] = iw, crow[x] = WATER_KEY, drawn++;
            }
            if (y < k->water_y0) k->water_y0 = y;
            if (y > k->water_y1) k->water_y1 = y;
            continue;
        }
        const uint8_t* mrow = k->tile_mask + (y - ty0) * TILE_W - tx0;
        const int*     dith = bayer4[y & 3];
        const int32_t *su = soft_u[y & 3], *sv = soft_v[y & 3];
        float          uw = t->a0[P_UW] + t->ax[P_UW] * fx + t->ay[P_UW] * fy;
        float          vw = t->a0[P_VW] + t->ax[P_VW] * fx + t->ay[P_VW] * fy;
        float          w0 = 1.0f / iw;
        int32_t        u = (int32_t)(uw * w0 * 65536.0f), v = (int32_t)(vw * w0 * 65536.0f);
        for (int x = xs; x <= xe;) {
            const int     run = xe - x + 1 < 8 ? xe - x + 1 : 8;
            const float   iw1 = iw + diw * run;
            const float   w1  = 1.0f / iw1;
            const int32_t u1 = (int32_t)((uw + duw * run) * w1 * 65536.0f);
            const int32_t v1 = (int32_t)((vw + dvw * run) * w1 * 65536.0f);
            const int32_t du = run == 8 ? (u1 - u) >> 3 : (u1 - u) / run;
            const int32_t dv = run == 8 ? (v1 - v) >> 3 : (v1 - v) / run;
            // the level whose texels are about a pixel: from the exponent of
            // the texels to a pixel, at this run's depth
            int L = tex->first;
            if (mode != RENDER_SKY) {
                union { float f; uint32_t i; } e = {t->rho * w0 * 1.2f};
                L = (int)(e.i >> 23) - 127;
                L = L < tex->first ? tex->first : L >= tex->levels ? tex->levels - 1 : L;
            }
            const uint32_t wl = (uint32_t)tex->w >> L, hl = (uint32_t)tex->h >> L, um = wl - 1, tw = wl >> 2;
            const uint32_t* px32 = tex->level[L];
            const uint16_t* px16 = tex->level[L];
            int32_t uu = u >> L, vv = v >> L;
            const int32_t duu = du >> L, dvv = dv >> L;
            for (int i = 0; i < run; i++, x++, iw += diw, uu += duu, vv += dvv) {
                if (!(iw > zrow[x])) continue;
                const uint32_t tu = ((uint32_t)(uu + su[x & 3]) >> 16) & um;
                uint32_t       tv = (uint32_t)((vv + sv[x & 3]) >> 16);
                if (tv >= hl) tv = (int32_t)tv < 0 ? 0 : hl - 1;
                const uint32_t at = ((tv >> 2) * tw + (tu >> 2)) << 4 | (tv & 3) << 2 | (tu & 3);
                const int32_t  d  = dith[x & 3];
                int32_t        r, g, b;
                if (mode == RENDER_SKY) {
                    const uint32_t a = px16[at];
                    r = ((int32_t)(a >> 11) * ar + d) >> 8;
                    g = ((int32_t)((a >> 5) & 63) * ag + d) >> 8;
                    b = ((int32_t)(a & 31) * ab + d) >> 8;
                } else {
                    const uint32_t a = px32[at];
                    if (mode == RENDER_CUTOUT && a == 0) continue;
                    int32_t cr = br, cg = bg, cb = bb;
                    if (mode == RENDER_GROUND && mrow[x]) {
                        const int32_t l = 256 - mrow[x];
                        cr = cr * l >> 8, cg = cg * l >> 8, cb = cb * l >> 8;
                    }
                    r = ((int32_t)((a >> 11) & 31) * ar + (int32_t)(a >> 27) * cr + d) >> 8;
                    g = ((int32_t)((a >> 5) & 63) * ag + (int32_t)((a >> 21) & 63) * cg + d) >> 8;
                    b = ((int32_t)(a & 31) * ab + (int32_t)((a >> 16) & 31) * cb + d) >> 8;
                }
                r = r > 31 ? 31 : r;
                g = g > 63 ? 63 : g;
                b = b > 31 ? 31 : b;
                zrow[x] = iw;
                crow[x] = (uint16_t)(r << 11 | g << 5 | b);
                drawn++;
            }
            uw += duw * run;
            vw += dvw * run;
            iw = iw1;
            w0 = w1;
            u  = u1;
            v  = v1;
        }
    }
    k->pixels += (uint32_t)drawn;
    k->triangles++;
}

static HOT void draw_opaque(core_t* k, const tri_t* t, int x, int y) { fill_baked(k, t, x, y, RENDER_OPAQUE); }
static HOT void draw_ground(core_t* k, const tri_t* t, int x, int y) { fill_baked(k, t, x, y, RENDER_GROUND); }
static HOT void draw_cutout(core_t* k, const tri_t* t, int x, int y) { fill_baked(k, t, x, y, RENDER_CUTOUT); }
static HOT void draw_skytri(core_t* k, const tri_t* t, int x, int y) { fill_baked(k, t, x, y, RENDER_SKY); }
static HOT void draw_water(core_t* k, const tri_t* t, int x, int y) { fill_baked(k, t, x, y, RENDER_WATER); }

static uint8_t near_mask[(DEMO_W / 2) * (DEMO_H / 2)];

// The water, when the picture is done: each column mirrors what stands above
// its far shore, moved by ripples, darker, with a little of the water's own blue
static HOT void reflect(void) {
    int y0 = R.core[0].water_y0 < R.core[1].water_y0 ? R.core[0].water_y0 : R.core[1].water_y0;
    int y1 = R.core[0].water_y1 > R.core[1].water_y1 ? R.core[0].water_y1 : R.core[1].water_y1;
    if (y1 < y0) return;
    static int16_t top[DEMO_W], shore[DEMO_W];
    for (int x = 0; x < DEMO_W; x++) top[x] = -1;
    int left = DEMO_W;
    for (int y = y0; y <= y1 && left > 0; y++) {
        const uint16_t* row = R.fb + y * DEMO_W;
        for (int x = 0; x < DEMO_W; x++)
            if (top[x] < 0 && row[x] == WATER_KEY) top[x] = (int16_t)y, left--;
    }
    // a post or a reed before the shore hides it: the highest of the neighbours
    for (int x = 0; x < DEMO_W; x++) {
        int best = DEMO_H;
        for (int i = x - 9 < 0 ? 0 : x - 9; i <= x + 9 && i < DEMO_W; i++)
            if (top[i] >= 0 && top[i] < best) best = top[i];
        shore[x] = (int16_t)best;
    }
    const float t = R.set->water_t;
    static uint16_t line[DEMO_W];
    uint32_t        last = 0x0882;  // the night sky, where nothing is known
    for (int y = y0; y <= y1; y++) {
        uint16_t*   out  = R.fb + y * DEMO_W;
        const float near = (float)(y - y0 + 4) / (float)(DEMO_H - y0 + 4);  // 0 far, 1 at our feet
        // the ripples: rows of waves, closer together far away
        const float ph   = 5.0f / (near + 0.05f);
        const float wave = sinf(ph * 2.1f + t * 2.3f) + 0.6f * sinf(ph * 3.7f - t * 1.7f);
        const int   dy   = (int)(wave * (0.6f + 3.5f * near));
        const float amp  = 0.4f + 3.0f * near;
        memcpy(line, out, sizeof(line));
        for (int x = 0; x < DEMO_W; x++) {
            if (line[x] != WATER_KEY) continue;
            const int h  = y - shore[x];
            int       sy = shore[x] - 1 - h + dy;
            int       sx = x + (int)(amp * sinf(x * 0.05f + ph * 1.3f + t * 1.9f));
            if (sy > shore[x] - 1) sy = shore[x] - 1;
            if (sy < 0) sy = 0;
            if (sx < 0) sx = 0;
            if (sx >= DEMO_W) sx = DEMO_W - 1;
            uint32_t c = R.fb[sy * DEMO_W + sx];
            if (c == WATER_KEY || near_mask[(sy >> 1) * (DEMO_W / 2) + (sx >> 1)]) c = last;
            last = c;
            const int k = 225 - (int)(70.0f * near);  // looking down into it, it mirrors less
            out[x] = (uint16_t)(((c >> 11) * k >> 8) << 11 | ((((c >> 5) & 63) * k >> 8) + 1) << 5 | (((c & 31) * k >> 8) + 1));
        }
    }
}

void render_set_set(const render_set_t* set) {
    R.set = set;
}
void render_set_glow(const render_glow_t* g) {
    R.glow = g;
}

// The fire's picture, added; hidden by what is nearer
static void draw_glow(core_t* k, int tx0, int ty0, int tw, int th) {
    const render_glow_t* g = R.glow;
    float                c[3];
    to_camera(g->pos, c);
    if (c[2] <= NEAR_Z) return;
    const float iw = 1.0f / c[2], s = R.focal * HALF_W * iw;
    const float x0 = HALF_W + (c[0] - g->size[0] * 0.5f) * s, y1 = HALF_H - c[1] * s;
    const float gw = g->size[0] * s, gh = g->size[1] * s * R.cam_rot[1][1], y0 = y1 - gh;
    const float front = 1.0f / (c[2] - 0.15f);
    const int32_t du = (int32_t)(g->w * 65536.0f / gw), dv = (int32_t)(g->h * 65536.0f / gh);
    const int xa = (int)fmaxf(x0, tx0), xb = (int)fminf(x0 + gw, tx0 + tw), ya = (int)fmaxf(y0, ty0), yb = (int)fminf(y1, ty0 + th);
    for (int y = ya; y < yb; y++) {
        const int32_t v = (int32_t)((y + 0.5f - y0) * dv);
        for (int x = xa; x < xb; x++) {
            const int o = (y - ty0) * TILE_W + (x - tx0);
            if (front < k->tile_depth[o] || k->tile_colour[o] == WATER_KEY) continue;
            const int tu = (int)(((int32_t)((x + 0.5f - x0) * du) + soft_u[y & 3][x & 3]) >> 16);
            const int tv = (v + soft_v[y & 3][x & 3]) >> 16;
            if (tu < 0 || tu >= g->w || tv < 0 || tv >= g->h) continue;
            const uint32_t p = g->px[tv * g->w + tu];
            if (p) k->tile_colour[o] = add565(k->tile_colour[o], p >> 11, (p >> 5) & 63, p & 31);
        }
    }
}

// Particles on the screen, worked out once a frame
#define MAX_PARTS 512
typedef struct {
    int16_t  sx, sy, rad;
    uint16_t r2;
    float    iw;
    uint8_t  cr, cg, cb, strength;
} spart_t;
static spart_t spart[MAX_PARTS];
static int     nspart;

static void project_particles(void) {
    nspart = 0;
    for (int i = 0; i < R.nparts && nspart < MAX_PARTS; i++) {
        const render_particle_t* q = &R.parts[i];
        float                    c[3];
        if (q->strength == 0) continue;
        to_camera(q->pos, c);
        if (c[2] <= NEAR_Z) continue;
        const float s   = R.focal * HALF_W / c[2];
        const int   sx  = (int)(HALF_W + c[0] * s), sy = (int)(HALF_H - c[1] * s);
        int         rad = (int)(q->size * s);
        if (rad < 1) rad = 1;
        const int most = (R.set ? 64 : 24) * DEMO_W / 400;
        if (rad > most) rad = most;
        if (sx + rad < 0 || sx - rad >= DEMO_W || sy + rad < 0 || sy - rad >= DEMO_H) continue;
        spart_t* p  = &spart[nspart++];
        p->sx       = (int16_t)sx;
        p->sy       = (int16_t)sy;
        p->rad      = (int16_t)rad;
        p->r2       = (uint16_t)(rad * rad);
        p->iw       = 1.0f / c[2];
        p->cr       = (uint8_t)(q->colour >> 11);
        p->cg       = (uint8_t)((q->colour >> 5) & 63);
        p->cb       = (uint8_t)(q->colour & 31);
        p->strength = q->strength;
    }
}

static void draw_particles(core_t* k, int tx0, int ty0, int tw, int th) {
    for (int i = 0; i < nspart; i++) {
        const spart_t* q   = &spart[i];
        const int      rad = q->rad;
        if (q->sx + rad < tx0 || q->sx - rad >= tx0 + tw || q->sy + rad < ty0 || q->sy - rad >= ty0 + th) continue;
        const uint32_t r2 = q->r2;
        for (int dy = -rad; dy <= rad; dy++) {
            const int py = q->sy + dy;
            if (py < ty0 || py >= ty0 + th) continue;
            for (int dx = -rad; dx <= rad; dx++) {
                const int      px = q->sx + dx;
                const uint32_t d2 = (uint32_t)(dx * dx + dy * dy);
                if (px < tx0 || px >= tx0 + tw || d2 > r2) continue;
                const int o = (py - ty0) * TILE_W + (px - tx0);
                if (q->iw < k->tile_depth[o] || k->tile_colour[o] == WATER_KEY) continue;
                // a one-pixel spark is all core: full strength
                const uint32_t a = r2 == 1 ? q->strength : (uint32_t)q->strength * (r2 - d2) / r2;
                k->tile_colour[o] = add565(k->tile_colour[o], q->cr * a >> 8, q->cg * a >> 8, q->cb * a >> 8);
            }
        }
    }
}

static HOT void draw_tiles(core_t* k) {
    for (;;) {
        const int tile = __atomic_fetch_add(&R.next_tile, 1, __ATOMIC_RELAXED);
        if (tile >= TILES) break;
        const int tx0 = (tile % TILES_X) * TILE_W, ty0 = (tile / TILES_X) * TILE_H;
        const int tw  = DEMO_W - tx0 < TILE_W ? DEMO_W - tx0 : TILE_W;
        const int th  = DEMO_H - ty0 < TILE_H ? DEMO_H - ty0 : TILE_H;
        const uint64_t t0 = now();
        memset(k->tile_depth, 0, sizeof(float) * TILE_W * TILE_H);  // 0.0f: infinitely far
        if (R.background != NULL) {
            R.background(k->tile_colour, TILE_W, tx0, ty0, tw, th);
        } else {
            memset(k->tile_colour, 0, sizeof(uint16_t) * TILE_W * TILE_H);
        }
        if (R.set != NULL) draw_shades(k, tx0, ty0);
        const uint64_t t1 = now();
        if (!(R.debug & RENDER_DEBUG_NO_PIXEL)) {
            for (int c = 0; c < CORES; c++) {
                const core_t* src = &R.core[c];
                for (int b = src->bin_start[tile]; b < src->bin_start[tile + 1]; b++) {
                    const tri_t* t = &src->tris[src->bin_index[b]];
                    switch (t->mode) {
                        case 0: draw_tri(k, t, tx0, ty0); break;
                        case 1 + RENDER_OPAQUE: draw_opaque(k, t, tx0, ty0); break;
                        case 1 + RENDER_GROUND: draw_ground(k, t, tx0, ty0); break;
                        case 1 + RENDER_CUTOUT: draw_cutout(k, t, tx0, ty0); break;
                        case 1 + RENDER_SKY: draw_skytri(k, t, tx0, ty0); break;
                        default: draw_water(k, t, tx0, ty0); break;
                    }
                }
            }
        }
        const uint64_t t2 = now();
        if (R.set != NULL && ty0 < R.water_y1) {  // for reflect(): what stands before the water
            for (int y = 0; y < th; y += 2) {
                uint8_t*     o = near_mask + ((ty0 + y) >> 1) * (DEMO_W / 2) + (tx0 >> 1);
                const float* z = k->tile_depth + y * TILE_W;
                for (int x = 0; x < tw; x += 2) *o++ = z[x] > R.pond_iw;
            }
        }
        if (R.glow != NULL) draw_glow(k, tx0, ty0, tw, th);
        draw_particles(k, tx0, ty0, tw, th);
        const uint64_t t3 = now();
        for (int y = 0; y < th; y++) {
            memcpy(R.fb + (ty0 + y) * DEMO_W + tx0, k->tile_colour + y * TILE_W, sizeof(uint16_t) * tw);
        }
        k->stats.bg_us += (uint32_t)(t1 - t0);
        k->stats.raster_us += (uint32_t)(t2 - t1);
        k->stats.part_us += (uint32_t)(t3 - t2);
        k->stats.copy_us += (uint32_t)(now() - t3);
    }
}

// ---------------------------------------------------------------- frame

static void core_setup(int c) {
    core_t* k = &R.core[c];
    k->nshades  = 0;
    k->water_y0 = DEMO_H;
    k->water_y1 = -1;
    for (;;) {
        const int n = __atomic_fetch_add(&R.next_item, 1, __ATOMIC_RELAXED);
        if (n >= R.nitems) break;
        const int i = R.order[n];
        if (i < R.count) {
            object_vertices(k, i);
            if (R.set != NULL && R.objs[i].shadow && R.set->shadow > 0.0f) object_shadow(k, i);
        } else if (i < R.count + R.set->nchunks) {
            chunk_item(k, &R.set->chunks[i - R.count]);
        } else {
            const int g = (i - R.count - R.set->nchunks) * CARDS_ITEM;
            card_item(k, g, g + CARDS_ITEM < R.set->ncards ? g + CARDS_ITEM : R.set->ncards);
        }
    }
    const uint64_t t0 = now();
    bin(k);
    k->stats.bin_us += (uint32_t)(now() - t0);
}

static uint64_t now(void) {
    return R.clock_us ? R.clock_us() : 0;
}

static void phase_setup_1(void) {
    const uint64_t t0 = now();
    core_setup(1);
    R.core[1].us = (uint32_t)(now() - t0);
}
static void phase_tiles_1(void) {
    const uint64_t t0 = now();
    draw_tiles(&R.core[1]);
    R.core[1].us += (uint32_t)(now() - t0);
}

// Near first, so that the depth test turns away hidden pixels before they
// are made; big things (the ground, the mesas) last, everything stands on
// or before them.
static float sort_key[MAX_ITEMS];
static int   by_key(const void* a, const void* b) {
    const float d = sort_key[*(const int*)a] - sort_key[*(const int*)b];
    return d < 0 ? -1 : d > 0;
}

void render_frame(uint16_t* out, const render_obj_t* objs, int count, const render_light_t* l) {
    if (!R.ready && init() != 0) return;
    if (count > RENDER_MAX_OBJECTS) count = RENDER_MAX_OBJECTS;
    R.core[0].ntris = R.core[1].ntris = 0;
    R.fb    = out;
    R.objs  = objs;
    R.count = count;
    R.light = l;
    for (int i = 0; i < count; i++) {
        const render_obj_t* o  = &objs[i];
        const float         dx = o->pos[0] / UNIT - R.cam_pos[0], dz = o->pos[2] / UNIT - R.cam_pos[2];
        const float         r  = o->mesh->sphere[3] * (o->scale / UNIT / UNIT);
        sort_key[i]            = dx * dx + dz * dz + (r > 12.0f ? 1e6f : 0.0f);
        R.order[i]             = i;
    }
    int n = count;
    if (R.set != NULL) {
        for (int i = 0; i < R.set->nchunks; i++) {
            const render_chunk_t* c = &R.set->chunks[i];
            if (n >= MAX_ITEMS) break;
            const float dx = c->sphere[0] - R.cam_pos[0], dz = c->sphere[2] - R.cam_pos[2];
            sort_key[n]    = chunk_visible(c) ? dx * dx + dz * dz + (c->mode == RENDER_OPAQUE ? 0.0f : c->mode * 1e5f + 1e5f) : 1e12f;
            R.order[n]     = n;
            n++;
        }
        for (int i = 0; i * CARDS_ITEM < R.set->ncards && n < MAX_ITEMS; i++) {
            sort_key[n] = 4e4f;  // after what stands, before the ground
            R.order[n]  = n;
            n++;
        }
    }
    qsort(R.order, (size_t)n, sizeof(int), by_key);
    while (n > 0 && sort_key[R.order[n - 1]] >= 1e12f) n--;
    R.nitems    = n;
    R.next_item = 0;
    R.fog_k = l->fog_end > l->fog_start ? 1.0f / (l->fog_end - l->fog_start) : 0.0f;
    // Each object's rotation, and its LOD, or NULL when it is out of sight.
    // The cores then take the work one piece at a time.
    for (int i = 0; i < count; i++) {
        const render_obj_t* o  = &objs[i];
        const float         sc = o->scale / UNIT / UNIT;
        rotation(o->rot, R.obj_A[i]);
        R.obj_mesh[i] = sphere_visible(o, (const float(*)[3])R.obj_A[i], sc, &R.obj_px[i])
                            ? pick_lod(o->mesh, R.obj_px[i])
                            : NULL;
    }
    for (int c = 0; c < CORES; c++) {
        R.core[c].pixels = R.core[c].triangles = 0;
        memset(&R.core[c].stats, 0, sizeof(render_stats_t));
    }

    uint64_t t0 = now();
    if (R.worker_start) {
        R.worker_start(phase_setup_1);
        core_setup(0);
        R.core[0].us = (uint32_t)(now() - t0);
        R.worker_join();
    } else {
        core_setup(0);
        R.core[0].us = (uint32_t)(now() - t0);
        phase_setup_1();
    }
    project_particles();
    R.water_y1 = 0;
    if (R.set != NULL) {
        float c[3];
        to_camera(R.set->pond, c);
        R.pond_iw = c[2] > NEAR_Z ? 1.0f / c[2] : 0.4f;
        for (int c = 0; c < CORES; c++)
            if (R.core[c].water_y1 > R.water_y1) R.water_y1 = R.core[c].water_y1;
        for (int c = 0; c < CORES; c++) R.core[c].water_y0 = DEMO_H, R.core[c].water_y1 = -1;
    }
    R.next_tile = 0;
    t0          = now();
    if (R.worker_start) {
        R.worker_start(phase_tiles_1);
        draw_tiles(&R.core[0]);
        R.core[0].us += (uint32_t)(now() - t0);
        R.worker_join();
    } else {
        draw_tiles(&R.core[0]);
        R.core[0].us += (uint32_t)(now() - t0);
        phase_tiles_1();
    }
    if (R.set != NULL) reflect();
    R.set    = NULL;
    R.glow   = NULL;
    R.parts  = NULL;
    R.nparts = 0;
}

void render_set_particles(const render_particle_t* parts, int count) {
    R.parts  = parts;
    R.nparts = count;
}

render_stats_t render_stats(int core) {
    render_stats_t st = R.core[core & 1].stats;
    st.tris           = (uint32_t)R.core[core & 1].ntris;
    return st;
}
