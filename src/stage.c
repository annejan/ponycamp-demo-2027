// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The story's renderer, made for the ESP32-P4: two cores at 360 MHz, 64-byte
// cache lines, and PSRAM where a miss costs some 230 cycles. So:
//
//  - A triangle or quad that is set up is one cache line, its corners in sixteenths
//    of a pixel, and the tiles walk its edges with additions.
//  - An actor's vertices go from the bone straight to the screen, and their
//    lights are two numbers, how much night and how much fire.
//  - A texel is 32 bits with both pictures in it, the one with the night's
//    lamps and the one with the fire's light, 5 or 6 bits a colour, each with
//    room above it. So one multiplication lights three colours, and a
//    pixel is night * ka + fire * kb in two of them. All that is drawn has
//    such texels, the actors too.
//  - Small triangles (nearly all) have straight texture coordinates. The big
//    ones get them right every 16 pixels.
//  - Colour, depth and the fire's shadows of a tile are in internal RAM.
//
// Each picture: both cores take the work (an actor, a piece of the set, some
// tufts of grass) near things first, and set up its triangles. Then they take
// the 25 tiles one by one. Then the pond mirrors what stands above it.

#include "stage.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fastmath.h"
#include "meter.h"

#ifndef DEMO_W
#define DEMO_W 400
#define DEMO_H 240
#endif

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include "esp_heap_caps.h"
#define HOT IRAM_ATTR
static void* big_alloc(size_t n) {
    return heap_caps_aligned_alloc(64, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
static void* fast_alloc(size_t n) {
    return heap_caps_aligned_alloc(64, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}
#else
#define HOT
static void* big_alloc(size_t n) {
    return aligned_alloc(64, (n + 63) & ~(size_t)63);
}
#define fast_alloc big_alloc
#endif

#define INLINE static inline __attribute__((always_inline))

// Not fminf and fmaxf: the library's ask with a call whether a NaN signals
INLINE float minf(float a, float b) {
    return a < b ? a : b;
}
INLINE float maxf(float a, float b) {
    return a > b ? a : b;
}

#define TILE_W    80
#define TILE_H    48
#define TILES_X   ((DEMO_W + TILE_W - 1) / TILE_W)
#define TILES_Y   ((DEMO_H + TILE_H - 1) / TILE_H)
#define TILES     (TILES_X * TILES_Y)
#define CORES     2
#define MAX_TRIS  8000   // of both cores
#define MAX_REFS  14000  // triangles in tiles, of each core
#define MAX_SHADE 2600   // triangles of shadow, of each core
#define MAX_ITEMS 160
#define CARDS_ITEM 24
#define FLAME_ITEM -1
#define SPARKS_ITEM -2
#define MAX_TEX   8  // the last: the actors'
#define ACTOR_TEX (MAX_TEX - 1)
#define NEAR_Z    0.25f
#define CARD_FAR  (S.w == DEMO_W ? 11.0f : 8.0f)
// The picture may be smaller than DEMO_W x DEMO_H (stage_frame_t.w, h)
#define HALF_W    S.half_w
#define HALF_H    S.half_h
#define WATER_KEY 0xF81F
#define BLOOM_X   (DEMO_W / 8)
#define BLOOM_Y   (DEMO_H / 8)
#define BLOOM_T   58  // brighter than this (of 63) glows
#define MIST_ROWS 4  // draw_mist() knows it is 4
#define MIST_TOP  1.5f  // metres
#define TEX_W     512  // the actors'
#define TEX_H     256
#define TEX_LEVELS 3
#define LEVEL_BIAS 1.15f  // more: a level with larger texels sooner, and fewer of them to fetch
#define ACTOR_TEXELS (TEX_W * TEX_H * 21 / 16)  // of the three levels

// ------------------------------------------------------------------- state

// A vertex on the screen
typedef struct {
    int16_t sx, sy;  // sixteenths of a pixel
    int16_t ln, lf;  // how much night and fire, 4096 is 1
    float   iw;      // 1/z; 0: behind the near plane
    float   u, v;    // texels
} sv_t;

enum { K_BAKED, K_GROUND, K_CUTOUT, K_TUFT, K_WATER, K_SKY, K_ACTOR, K_SMALL };  // K_SMALL: of an actor, with one light
#define F_QUAD  1  // four corners
#define F_PERSP 2  // planes of u/z and v/z

typedef struct {
    int16_t x[4], y[4];  // clockwise from the top one; sixteenths
    uint8_t kind, tex, level, flags;
    // planes, at the middle of the pixel with corner 0 in it; to the right; down
    int32_t z, zx, zy;  // 1/z in DEPTH
    union {
        struct {  // what stands still
            union {
                struct {
                    int32_t u, ux, uy, v, vx, vy;  // 16.16, texels of its level
                } i;
                struct {
                    float u, ux, uy, v, vx, vy;  // F_PERSP: u/z, v/z in texels of level 0
                } f;
            };
            uint16_t ka, kb;  // sky and tufts: their light, 0 to 32
            float    rho;     // F_PERSP: texels to a pixel at 1 m
        };
        struct {  // actors
            int32_t u, v;
            int16_t ux, uy, vx, vy;  // 8.8
            int16_t l[6];            // the night at corner 0, to the right, down; the fire
        } a;
    };
} tri_t;
_Static_assert(sizeof(tri_t) == 64, "a triangle is one cache line");

typedef struct {
    int16_t x[4], y[4];
    uint8_t tx0, ty0, tx1, ty1, flags, spare[3];
} shade_t;

// What a pixel adds by its place in a 4x4 pattern: to the texture's place
// (the next texel takes over little by little), to the colour, to the lights
typedef struct {
    int32_t  su, sv;
    uint32_t d;             // three fields of 0 to 15
    uint8_t  ka, kb, dark;  // the set's lights now; `dark`: kb in the fire's shadow
    uint8_t  dk;            // 0 to 63
    uint32_t rb;            // `d` for an actor: red and blue with 6 bits below them
} dots_t;

typedef struct {
    const uint32_t* px[STAGE_LEVELS];
    uint16_t        h;
    uint8_t         shift, first, levels;
} tex_t;

#define CLASSES 3  // what stands; what lies behind that; the sky
typedef struct {
    int       ntris, nrefs, nshades;
    uint16_t  count[TILES * CLASSES], start[TILES * CLASSES + 1];
    uint16_t* refs;
    uint32_t* range;  // of each triangle: its tiles and its class
    sv_t*     verts;
    uint16_t* colour;
    int32_t*  depth;
    uint8_t*  mask;
    shade_t*  shades;
    uint32_t  pixels, triangles, us;
    int       water;  // in this tile
    render_stats_t st;
} core_t;

static struct {
    core_t   core[CORES];
    int      ready;
    tri_t*   tris;  // core 0 fills them from the front, core 1 from the back
    uint32_t* actor_px[STAGE_MOODS];
    tex_t    tex[MAX_TEX];
    dots_t*  dots[4];  // TILE_W + 4 of each row of the pattern, from x & 3 on
    uint16_t* fb;
    const stage_frame_t* f;
    float    R[3][3];  // world to camera
    float    P[3][3];  // the same, x and y in sixteenths of a pixel at 1 m
    int      w, h;  // of this picture
    float    half_w, half_h;
    float    kx, ky;   // a point is in sight when |x| < kx * z
    float    nx, ny;   // a sphere of radius r: kx * z + nx * r
    float    most_night, most_fire;  // of an actor: together 30 sixteenths, so that no field overflows
    int      item[MAX_ITEMS + 2], nitems;
    volatile int next_item, next_tile;
    uint8_t  top[TILES][TILE_W];  // the first row of water in each column of a tile; 255: none
    uint8_t  near[DEMO_H / 2][(DEMO_W / 2 + 7) / 8];  // what stands before the pond
    int32_t  pond_iw;
    int      water;
    volatile int water_y1;
    uint32_t mirror_us, bloom_us;
    // the mist: how much of it (of 256) lies before a pixel, by its row and
    // by 1/z in steps of 1/64; and its colour
    uint8_t  mist[DEMO_H / MIST_ROWS][64];
    uint16_t mist_c;
    int8_t   mist_top[DEMO_W / 8];  // its top goes up and down, in pixels
    // the glow: what is bright in each 8x8 cell (gathered from the tiles,
    // in steps of 2), then blurred and turned into what each cell adds
    uint16_t bright[BLOOM_Y][BLOOM_X][3];
    uint8_t  bloom[BLOOM_Y + 1][BLOOM_X + 1][3];  // at the corners of the cells
    uint8_t  bloom_on[BLOOM_Y][BLOOM_X];           // 0: no corner of this cell glows
    bool     bloom_any;
    int      bloom_w;  // the width it was made for                            // made by the last picture, added by this one
    void (*start)(void (*fn)(void));
    void (*join)(void);
    uint64_t (*clock_us)(void);
} S;

INLINE uint64_t now(void) {
    return S.clock_us != NULL ? S.clock_us() : 0;
}
void stage_set_clock(uint64_t (*f)(void)) {
    S.clock_us = f;
}
void stage_set_worker(void (*start)(void (*fn)(void)), void (*join)(void)) {
    S.start = start, S.join = join;
}
render_stats_t stage_stats(int c) {
    const core_t*  k  = &S.core[c & 1];
    render_stats_t st = k->st;
    st.tris           = (uint32_t)k->ntris;
    // the meter since it was last set to zero
    static uint32_t before[2][7];
    uint32_t        sum[7] = {0};
    static const uint8_t group[M_COUNT] = {
        [M_BONES] = 1, [M_SHADOWS] = 1, [M_VERTS] = 1, [M_SETVERTS] = 1, [M_TRIS] = 2, [M_SETTRIS] = 2, [M_CARDS] = 2, [M_BINS] = 3, [M_CLEAR] = 4, [M_SHADE] = 4,
        [M_BAKED] = 5, [M_GROUND] = 5, [M_CUTOUT] = 5, [M_TUFT] = 5, [M_WATER] = 5, [M_SKY] = 5, [M_ACTOR] = 5, [M_AFTER] = 6, [M_SPARKS] = 6, [M_COPY] = 7, [M_MIRROR] = 7};
    for (int i = 0; i < M_COUNT; i++)
        if (group[i]) sum[group[i] - 1] += meter_us(meter_of(c, i)->cycles);
    uint32_t* to[7] = {&st.vert_us, &st.tri_us, &st.bin_us, &st.bg_us, &st.raster_us, &st.part_us, &st.copy_us};
    for (int i = 0; i < 7; i++) *to[i] = sum[i] >= before[c & 1][i] ? sum[i] - before[c & 1][i] : sum[i], before[c & 1][i] = sum[i];
    return st;
}
uint32_t stage_core_us(int c) {
    return S.core[c & 1].us;
}
uint32_t stage_bloom_us(void) {
    return S.bloom_us;
}
uint32_t stage_mirror_us(void) {
    return S.mirror_us;
}
uint32_t stage_pixels(void) {
    return S.core[0].pixels + S.core[1].pixels;
}
uint32_t stage_triangles(void) {
    return S.core[0].triangles + S.core[1].triangles;
}

static int8_t        wave_table[256];
static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

int stage_init(void) {
    if (S.ready) return 0;
    S.tris     = big_alloc(sizeof(tri_t) * MAX_TRIS);
    if (S.tris == NULL) return -1;
    // the tiles first: they need the internal RAM most
    for (int c = 0; c < CORES; c++) {
        core_t* k = &S.core[c];
        k->colour = fast_alloc(TILE_W * TILE_H * 2);
        k->depth  = fast_alloc(TILE_W * TILE_H * 4);
        k->mask   = fast_alloc(TILE_W * TILE_H);
        if (!k->colour || !k->depth || !k->mask) return -1;
    }
    for (int y = 0; y < 4; y++)
        if ((S.dots[y] = fast_alloc(sizeof(dots_t) * (TILE_W + 4))) == NULL) return -1;
    for (int c = 0; c < CORES; c++) {
        core_t* k = &S.core[c];
        k->verts  = fast_alloc(sizeof(sv_t) * STAGE_VERTS);
        k->refs   = big_alloc(sizeof(uint16_t) * MAX_REFS);
        k->range  = big_alloc(sizeof(uint32_t) * MAX_TRIS);
        k->shades = big_alloc(sizeof(shade_t) * MAX_SHADE);
        if (!k->verts || !k->refs || !k->range || !k->shades) return -1;
    }
    for (int y = 0; y < 4; y++)
        for (int n = 0; n < TILE_W + 4; n++) {
            const int      x = n & 3;
            dots_t*        q = &S.dots[y][n];
            const uint32_t b = bayer[y][x];
            // two more patterns, unlike the first, so that u, v and colour do not go together
            q->su = ((int32_t)bayer[x][y] * 2 - 15) * 2048;
            q->sv = ((int32_t)bayer[3 - y][(x + 2) & 3] * 2 - 15) * 2048;
            q->d  = b | b << 11 | b << 22;
            q->dk = (uint8_t)(bayer[(y + 1) & 3][3 - x] * 4 + 2);
            q->rb = b << 2 | b << 22;
        }
    for (int i = 0; i < 256; i++) wave_table[i] = (int8_t)(127 * sinf(i * 6.2831853f / 256));
    S.ready = 1;
    return 0;
}

// ------------------------------------------------------------- the textures

// blue at bit 0, red at 11, green at 21: shifted 4 down, its halves are RGB565
#define NIGHT 0x07E0F81Fu
#define FIRE  0x07C0F81Fu  // the fire's, 5 bits up; its green has one bit less
#define OVER  0x80100200u  // a colour is more than it can be

// The actors' texels have their own places, 5 bits a colour: blue at 0, green
// at 10, red at 20, the fire's 5 up. Blue and red need 12 bits for 1/64 steps.
int stage_actor_texture(int mood, const uint16_t* px, const float night[3], const float fire[3]) {
    uint32_t* const to = S.actor_px[mood] != NULL ? S.actor_px[mood] : big_alloc(ACTOR_TEXELS * 4);
    if (to == NULL) return -1;
    uint32_t lut[2][3][64];  // where each colour goes
    static const uint8_t at[3] = {20, 10, 0};
    for (int w = 0; w < 2; w++)
        for (int c = 0; c < 3; c++)
            for (int i = 0; i < 64; i++) {
                const int   n = c == 1 ? 63 : 31;
                const float v = (i > n ? n : i) * (31.0f / n) * (w ? fire : night)[c] + 0.5f;
                lut[w][c][i]  = (v > 31 ? 31u : (uint32_t)v) << at[c] << (w ? 5 : 0);
            }
    uint32_t* o = to;
    for (int l = 0; l < TEX_LEVELS; l++) {
        const int w = TEX_W >> l, h = TEX_H >> l, s = 1 << l, n = s * s;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                uint32_t r = 0, g = 0, b = 0;
                for (int j = 0; j < s; j++) {
                    const uint16_t* q = px + (y * s + j) * TEX_W + x * s;
                    for (int i = 0; i < s; i++) r += q[i] >> 11, g += (q[i] >> 5) & 63, b += q[i] & 31;
                }
                r /= n, g /= n, b /= n;
                *o++ = lut[0][0][r] | lut[0][1][g] | lut[0][2][b] | lut[1][0][r] | lut[1][1][g] | lut[1][2][b];
            }
        }
    }
    S.actor_px[mood] = to;
    return 0;
}

static void take_texture(int i, const stage_tex_t* from) {
    tex_t* t = &S.tex[i];
    for (int l = 0; l < STAGE_LEVELS; l++) t->px[l] = from->level[l];
    t->h = from->h, t->first = from->first, t->levels = from->levels;
    t->shift = (uint8_t)(31 - __builtin_clz(from->w | 1));
}

// ------------------------------------------------------------ the triangles

INLINE int tri_slot(const core_t* k, int i) {
    return k == &S.core[0] ? i : MAX_TRIS - 1 - i;
}

INLINE int min3(int a, int b, int c) {
    const int m = a < b ? a : b;
    return m < c ? m : c;
}
INLINE int max3(int a, int b, int c) {
    const int m = a > b ? a : b;
    return m > c ? m : c;
}
// The tiles a triangle reaches; none when it has no pixel's middle
INLINE int reach(int x0, int x1, int y0, int y1, int* tx0, int* tx1, int* ty0, int* ty1) {
    int a = (x0 + 7) >> 4, b = ((x1 + 7) >> 4) - 1, c = (y0 + 7) >> 4, d = ((y1 + 7) >> 4) - 1;
    if (a < 0) a = 0;
    if (c < 0) c = 0;
    if (b > S.w - 1) b = S.w - 1;
    if (d > S.h - 1) d = S.h - 1;
    if (a > b || c > d) return 0;
    *tx0 = a / TILE_W, *tx1 = b / TILE_W, *ty0 = c / TILE_H, *ty1 = d / TILE_H;
    return 1;
}

typedef struct {
    int      kind, tex, cull;
    uint16_t ka, kb;
    float    rho;
} how_t;

#define DEPTH 268435456.0f  // 1/z = 1; the near plane is at 4

INLINE int16_t fit16(float v) {
    return (int16_t)minf(maxf(v, -32000.0f), 32000.0f);
}

// The corners, clockwise from the top one; which way they came does not matter
INLINE void corners(const sv_t* const* v, int n, int clockwise, int16_t* x, int16_t* y) {
    int top = 0;
    for (int i = 1; i < n; i++)
        if (v[i]->sy < v[top]->sy) top = i;
    for (int i = 0, at = top; i < n; i++) {
        x[i] = v[at]->sx, y[i] = v[at]->sy;
        if (clockwise) at = at == n - 1 ? 0 : at + 1;
        else at = at == 0 ? n - 1 : at - 1;
    }
}

INLINE int64_t cross(const sv_t* a, const sv_t* b, const sv_t* c) {  // twice the area; > 0: clockwise
    return (int64_t)(b->sx - a->sx) * (c->sy - a->sy) - (int64_t)(c->sx - a->sx) * (b->sy - a->sy);
}

// Is a, b, c, d without dents and turned one way? `area`: twice its area
INLINE int whole(const sv_t* a, const sv_t* b, const sv_t* c, const sv_t* d, int64_t* area) {
    const int64_t A = cross(a, b, c), B = cross(a, c, d), C = cross(a, b, d), D = A + B - C;
    *area           = A + B;
    return (A < 0 && B < 0 && C < 0 && D < 0) || (A > 0 && B > 0 && C > 0 && D > 0);
}

// A triangle (d: NULL) or a quad without dents; `area`: twice its area
INLINE void setup(core_t* k, const sv_t* a, const sv_t* b, const sv_t* c, const sv_t* d, int64_t area, const how_t* h, const int actor) {
    int x_lo = min3(a->sx, b->sx, c->sx), x_hi = max3(a->sx, b->sx, c->sx), y_lo = min3(a->sy, b->sy, c->sy), y_hi = max3(a->sy, b->sy, c->sy);
    if (d != NULL) {
        x_lo = d->sx < x_lo ? d->sx : x_lo, x_hi = d->sx > x_hi ? d->sx : x_hi;
        y_lo = d->sy < y_lo ? d->sy : y_lo, y_hi = d->sy > y_hi ? d->sy : y_hi;
    }
    int tx0, tx1, ty0, ty1;
    if (!reach(x_lo, x_hi, y_lo, y_hi, &tx0, &tx1, &ty0, &ty1)) return;
    if (S.core[0].ntris + S.core[1].ntris >= MAX_TRIS - 4) return;
    const int refs = (tx1 - tx0 + 1) * (ty1 - ty0 + 1);
    if (k->nrefs + refs > MAX_REFS) return;

    tri_t*            o    = &S.tris[tri_slot(k, k->ntris)];
    const sv_t* const v[4] = {a, b, c, d};
    corners(v, d != NULL ? 4 : 3, area > 0, o->x, o->y);
    int flags = d != NULL ? F_QUAD : 0;

    // Two lines over it: two edges of a triangle, the diagonals of a quad.
    // What goes over it goes evenly along them, from its middle (mx, my).
    float mx, my, x1, y1, x2, y2;
    if (d != NULL) {
        mx = (float)(a->sx + b->sx + c->sx + d->sx) * (1 / 64.0f), my = (float)(a->sy + b->sy + c->sy + d->sy) * (1 / 64.0f);
        x1 = (float)(c->sx - a->sx) * (1 / 16.0f), y1 = (float)(c->sy - a->sy) * (1 / 16.0f);
        x2 = (float)(d->sx - b->sx) * (1 / 16.0f), y2 = (float)(d->sy - b->sy) * (1 / 16.0f);
    } else {
        mx = (float)a->sx * (1 / 16.0f), my = (float)a->sy * (1 / 16.0f);
        x1 = (float)(b->sx - a->sx) * (1 / 16.0f), y1 = (float)(b->sy - a->sy) * (1 / 16.0f);
        x2 = (float)(c->sx - a->sx) * (1 / 16.0f), y2 = (float)(c->sy - a->sy) * (1 / 16.0f);
    }
    const float inv = 1.0f / (x1 * y2 - x2 * y1);
    const float gx1 = y2 * inv, gx2 = -y1 * inv, gy1 = -x2 * inv, gy2 = x1 * inv;
    const float ox = (float)(o->x[0] >> 4) + 0.5f - mx, oy = (float)(o->y[0] >> 4) + 0.5f - my;
#define LINES(F, K)                                                    \
    float at, d1, d2;                                                  \
    if (d != NULL) {                                                   \
        const float fa = F(a), fb = F(b), fc = F(c), fd = F(d);        \
        at = (fa + fb + fc + fd) * 0.25f * (K), d1 = (fc - fa) * (K), d2 = (fd - fb) * (K); \
    } else {                                                           \
        const float fa = F(a);                                         \
        at = fa * (K), d1 = (F(b) - fa) * (K), d2 = (F(c) - fa) * (K); \
    }                                                                  \
    const float gx = d1 * gx1 + d2 * gx2, gy = d1 * gy1 + d2 * gy2;
#define PLANE(T, to, F, K)                                             \
    {                                                                  \
        LINES(F, K)                                                    \
        to##x = (T)gx, to##y = (T)gy;                                  \
        to    = (T)(at + gx * ox + gy * oy);                           \
    }
#define F_IW(p) p->iw
#define F_U(p)  p->u
#define F_V(p)  p->v
#define F_UW(p) p->u* p->iw
#define F_VW(p) p->v* p->iw
#define F_LN(p) (float)p->ln
#define F_LF(p) (float)p->lf
    PLANE(int32_t, o->z, F_IW, DEPTH)

    // The level whose texels are about as large as a pixel
    float u, ux, uy, w, wx, wy;
    PLANE(float, u, F_U, 1.0f)
    PLANE(float, w, F_V, 1.0f)
    const tex_t* tex = &S.tex[h->tex];
    const float  most = maxf(maxf(fabsf(ux), fabsf(uy)), maxf(fabsf(wx), fabsf(wy)));
    union {
        float    f;
        uint32_t i;
    } e   = {most * LEVEL_BIAS};
    int L = (int)(e.i >> 23) - 127;
    L     = L < tex->first ? tex->first : L >= tex->levels ? tex->levels - 1 : L;

    int kind = h->kind;
    if (!actor && kind != K_WATER) {
        // Straight lines are off by about a quarter of the way over the
        // triangle times how much nearer its near end is
        float lo = minf(a->iw, minf(b->iw, c->iw)), hi = maxf(a->iw, maxf(b->iw, c->iw));
        if (d != NULL) lo = minf(lo, d->iw), hi = maxf(hi, d->iw);
        const float du = maxf(fabsf(b->u - a->u), fabsf(c->u - a->u)), dv = maxf(fabsf(b->v - a->v), fabsf(c->v - a->v));
        if (maxf(du, dv) * (hi - lo) > 2.5f * lo * (float)(1 << L)) flags |= F_PERSP;
    }
    if (flags & F_PERSP) {
        PLANE(float, o->f.u, F_UW, 1.0f)
        PLANE(float, o->f.v, F_VW, 1.0f)
    } else {
        static const float one[STAGE_LEVELS] = {65536.0f, 32768.0f, 16384.0f, 8192.0f, 4096.0f, 2048.0f};
        const float        q = one[L];
        if (actor) {
            o->a.u = (int32_t)(u * q), o->a.ux = fit16(ux * q * (1 / 256.0f)), o->a.uy = fit16(uy * q * (1 / 256.0f));
            o->a.v = (int32_t)(w * q), o->a.vx = fit16(wx * q * (1 / 256.0f)), o->a.vy = fit16(wy * q * (1 / 256.0f));
        } else {
            o->i.u = (int32_t)(u * q), o->i.ux = (int32_t)(ux * q), o->i.uy = (int32_t)(uy * q);
            o->i.v = (int32_t)(w * q), o->i.vx = (int32_t)(wx * q), o->i.vy = (int32_t)(wy * q);
        }
    }
    if (actor) {
        if ((area < 0 ? -area : area) > 24 * 512) {
            float n, nx, ny, f, fx, fy;
            PLANE(float, n, F_LN, 1.0f)
            PLANE(float, f, F_LF, 1.0f)
            if (maxf(maxf(fabsf(nx), fabsf(ny)), maxf(fabsf(fx), fabsf(fy))) < 2000.0f) {
                // the sum stays in its field also where the plane goes a bit further than the corners
                o->a.l[0] = (int16_t)n, o->a.l[1] = (int16_t)nx, o->a.l[2] = (int16_t)ny;
                o->a.l[3] = (int16_t)f, o->a.l[4] = (int16_t)fx, o->a.l[5] = (int16_t)fy;
            } else {
                kind = K_SMALL;
            }
        } else {
            kind = K_SMALL;
        }
        if (kind == K_SMALL) {  // under 24 pixels, or a sliver: one light
            o->a.l[0] = (int16_t)((a->ln + b->ln + c->ln) * 85 >> 14), o->a.l[3] = (int16_t)((a->lf + b->lf + c->lf) * 85 >> 14);
        }
    } else {
        o->ka = h->ka, o->kb = h->kb, o->rho = h->rho;
    }
    o->kind = (uint8_t)kind, o->tex = (uint8_t)h->tex, o->level = (uint8_t)L, o->flags = (uint8_t)flags;

    const int cls = h->kind == K_SKY ? 2 : h->kind == K_GROUND || h->kind == K_CUTOUT || h->kind == K_TUFT || h->kind == K_WATER ? 1 : 0;
    k->range[k->ntris++] = (uint32_t)(tx0 | tx1 << 4 | ty0 << 8 | ty1 << 12 | cls << 16);
    k->nrefs += refs;
    for (int ty = ty0; ty <= ty1; ty++)
        for (int tx = tx0; tx <= tx1; tx++) k->count[(ty * TILES_X + tx) * CLASSES + cls]++;
}

INLINE int in_front(const sv_t* a) {
    return a->iw != 0;
}
static HOT void setup_actor(core_t* k, const sv_t* vs, const stage_mesh_t* m) {
    const how_t     how = {.kind = K_ACTOR, .tex = ACTOR_TEX, .cull = 1};
    const uint16_t* ix  = m->quads;
    int64_t         area;
    for (int n = m->nq; n > 0; n--, ix += 4) {
        const sv_t *a = &vs[ix[0]], *b = &vs[ix[1]], *c = &vs[ix[2]], *d = &vs[ix[3]];
        if (!in_front(a) || !in_front(b) || !in_front(c) || !in_front(d)) continue;
        if (whole(a, b, c, d, &area)) {
            if (area < 0) setup(k, a, b, c, d, area, &how, 1);
        } else {
            if ((area = cross(a, b, c)) < 0) setup(k, a, b, c, NULL, area, &how, 1);
            if ((area = cross(a, c, d)) < 0) setup(k, a, c, d, NULL, area, &how, 1);
        }
    }
    for (int n = m->nt; n > 0; n--, ix += 3) {
        const sv_t *a = &vs[ix[0]], *b = &vs[ix[1]], *c = &vs[ix[2]];
        if ((area = cross(a, b, c)) < 0 && in_front(a) && in_front(b) && in_front(c)) setup(k, a, b, c, NULL, area, &how, 1);
    }
}
static HOT void setup_set(core_t* k, const sv_t* a, const sv_t* b, const sv_t* c, const sv_t* d, int64_t area, const how_t* h) {
    setup(k, a, b, c, d, area, h, 0);
}
static void set_tri(core_t* k, const sv_t* a, const sv_t* b, const sv_t* c, const how_t* h) {
    const int64_t area = cross(a, b, c);
    if (area < 0 || (area > 0 && !h->cull)) setup_set(k, a, b, c, NULL, area, h);
}

// Which triangles touch which tile, in the order they came
static HOT void sort_tiles(core_t* k) {
    uint16_t at[TILES * CLASSES];
    uint32_t sum = 0;
    for (int i = 0; i < TILES * CLASSES; i++) at[i] = k->start[i] = (uint16_t)sum, sum += k->count[i];
    k->start[TILES * CLASSES] = (uint16_t)sum;
    for (int i = 0; i < k->ntris; i++) {
        const uint32_t r = k->range[i];
        for (int ty = (r >> 8) & 15; ty <= (int)((r >> 12) & 15); ty++)
            for (int tx = r & 15; tx <= (int)((r >> 4) & 15); tx++)
                k->refs[at[(ty * TILES_X + tx) * CLASSES + (r >> 16)]++] = (uint16_t)tri_slot(k, i);
    }
}

// Two triangles after each other in `tris` that make a flat quad become one,
// in place: first the quads, 4 numbers each, then the triangles that are
// left. `place` is each vertex' x, y, z, u, v. `bend` and `slip`: how far (m)
// the fourth corner may be out of the plane of the others, and how far its u
// and v (texels) from where they would go evenly.
int stage_pair(uint16_t* tris, int nt, const float (*place)[5], float bend, float slip) {
    uint16_t* rest = malloc((size_t)nt * 6 + 6);
    if (rest == NULL) return 0;
    int nq = 0, left = 0;
    for (int i = 0; i < nt; i++) {
        uint16_t t[3], n[3] = {0}, q[4];
        memcpy(t, tris + i * 3, 6);
        int ok = 0;
        if (i + 1 < nt) memcpy(n, tris + i * 3 + 3, 6), ok = 1;
        int found = 0;
        for (int a = 0; ok && a < 3 && !found; a++)
            for (int b = 0; b < 3 && !found; b++)
                if (t[a] == n[(b + 1) % 3] && t[(a + 1) % 3] == n[b]) {
                    q[0] = t[a], q[1] = n[(b + 2) % 3], q[2] = t[(a + 1) % 3], q[3] = t[(a + 2) % 3];
                    found = 1;
                }
        if (found) {
            const float *A = place[q[0]], *B = place[q[1]], *Q = place[q[2]], *D = place[q[3]];
            float        e1[3], e2[3], e[3], g11 = 0, g12 = 0, g22 = 0, h1 = 0, h2 = 0;
            for (int j = 0; j < 3; j++) {
                e1[j] = Q[j] - A[j], e2[j] = D[j] - A[j], e[j] = B[j] - A[j];
                g11 += e1[j] * e1[j], g12 += e1[j] * e2[j], g22 += e2[j] * e2[j], h1 += e[j] * e1[j], h2 += e[j] * e2[j];
            }
            const float det = g11 * g22 - g12 * g12;
            found           = det > 1e-14f;
            if (found) {
                const float m = (h1 * g22 - h2 * g12) / det, n2 = (h2 * g11 - h1 * g12) / det;
                float       off = 0;
                for (int j = 0; j < 3; j++) {
                    const float r = e[j] - m * e1[j] - n2 * e2[j];
                    off += r * r;
                }
                found = off <= bend * bend && n2 < 0;
                for (int j = 3; j < 5; j++) found &= fabsf(B[j] - A[j] - m * (Q[j] - A[j]) - n2 * (D[j] - A[j])) <= slip;
            }
        }
        if (found) {
            memcpy(tris + nq++ * 4, q, 8);  // behind where we read
            i++;
        } else {
            memcpy(rest + left++ * 3, t, 6);
        }
    }
    memcpy(tris + nq * 4, rest, (size_t)left * 6);
    free(rest);
    return nq;
}

// ------------------------------------------------------------- the vertices

INLINE int16_t screen(float v) {  // sixteenths, rounded down
    v = minf(maxf(v, -32000.0f), 32000.0f);
    return (int16_t)((int)(v + 32768.0f) - 32768);
}

static void to_camera(const float w[3], float out[3]) {
    const float* p = S.f->cam.pos;
    const float  x = w[0] - p[0], y = w[1] - p[1], z = w[2] - p[2];
    for (int i = 0; i < 3; i++) out[i] = S.R[i][0] * x + S.R[i][1] * y + S.R[i][2] * z;
}

static int in_sight(const float centre[3], float r, float* z) {
    float c[3];
    to_camera(centre, c);
    *z = c[2];
    if (c[2] < NEAR_Z - r) return 0;
    return fabsf(c[0]) - S.kx * c[2] <= r * S.nx && fabsf(c[1]) - S.ky * c[2] <= r * S.ny;
}

typedef struct {
    float m[3][4];              // to the screen
    float sun[3], fire[3], f0;  // the lights, in its frame
} bone_t;

static HOT void actor_vertices(const bone_t* bones, const stage_mesh_t* m, sv_t* o, float ambient) {
    const stage_vtx_t* v = m->v;
    for (int i = m->nv; i > 0; i--, v++, o++) {
        const bone_t* b = &bones[v->bone];
        const float   x = v->p[0], y = v->p[1], z = v->p[2];
        const float   nx = v->n[0], ny = v->n[1], nz = v->n[2];
        const float   cz = b->m[2][0] * x + b->m[2][1] * y + b->m[2][2] * z + b->m[2][3];
        const float   cx = b->m[0][0] * x + b->m[0][1] * y + b->m[0][2] * z + b->m[0][3];
        const float   cy = b->m[1][0] * x + b->m[1][1] * y + b->m[1][2] * z + b->m[1][3];
        const float   iw = 1.0f / maxf(cz, 0.02f);
        const float   ln = ambient + maxf(0.0f, nx * b->sun[0] + ny * b->sun[1] + nz * b->sun[2]);
        const float   lf = b->f0 + maxf(0.0f, nx * b->fire[0] + ny * b->fire[1] + nz * b->fire[2]);
        o->sx = screen(cx * iw + HALF_W * 16);
        o->sy = screen(cy * iw + HALF_H * 16);
        o->iw = cz < NEAR_Z ? 0.0f : iw;
        o->u = v->u + 0.5f, o->v = v->v + 0.5f;
        // together at most 31, with what the dots add
        o->ln = (int16_t)minf(ln, S.most_night);
        o->lf = (int16_t)minf(lf, S.most_fire);
    }
}

// Where the light throws the vertices on the ground: light, vertex and
// shadow are on one line, which is a matrix too
static HOT void shadow_vertices(const float (*m)[3][4], const stage_mesh_t* mesh, sv_t* o) {
    const stage_vtx_t* v = mesh->v;
    for (int i = mesh->nv; i > 0; i--, v++, o++) {
        const float(*q)[4] = m[v->bone];
        const float x = v->p[0], y = v->p[1], z = v->p[2];
        const float cz = q[2][0] * x + q[2][1] * y + q[2][2] * z + q[2][3];
        o->iw          = cz < 0.05f ? 0.0f : 1.0f;
        const float iw = 1.0f / maxf(cz, 0.02f);
        o->sx          = screen((q[0][0] * x + q[0][1] * y + q[0][2] * z + q[0][3]) * iw + HALF_W * 16);
        o->sy          = screen((q[1][0] * x + q[1][1] * y + q[1][2] * z + q[1][3]) * iw + HALF_H * 16);
    }
}

INLINE void shade(core_t* k, const sv_t* a, const sv_t* b, const sv_t* c, const sv_t* d) {
    int x_lo = min3(a->sx, b->sx, c->sx), x_hi = max3(a->sx, b->sx, c->sx), y_lo = min3(a->sy, b->sy, c->sy), y_hi = max3(a->sy, b->sy, c->sy);
    if (d != NULL) {
        x_lo = d->sx < x_lo ? d->sx : x_lo, x_hi = d->sx > x_hi ? d->sx : x_hi;
        y_lo = d->sy < y_lo ? d->sy : y_lo, y_hi = d->sy > y_hi ? d->sy : y_hi;
    }
    int tx0, tx1, ty0, ty1;
    if (k->nshades >= MAX_SHADE || !reach(x_lo, x_hi, y_lo, y_hi, &tx0, &tx1, &ty0, &ty1)) return;
    shade_t*          s    = &k->shades[k->nshades++];
    const sv_t* const v[4] = {a, b, c, d};
    corners(v, d != NULL ? 4 : 3, 0, s->x, s->y);
    s->tx0 = (uint8_t)tx0, s->tx1 = (uint8_t)tx1, s->ty0 = (uint8_t)ty0, s->ty1 = (uint8_t)ty1;
    s->flags = d != NULL ? F_QUAD : 0;
}
// The side away from the light covers the same ground: left out
static HOT void shadow_triangles(core_t* k, const sv_t* vs, const stage_mesh_t* m) {
    const uint16_t* ix = m->quads;
    int64_t         area;
    for (int n = m->nq; n > 0; n--, ix += 4) {
        const sv_t *a = &vs[ix[0]], *b = &vs[ix[1]], *c = &vs[ix[2]], *d = &vs[ix[3]];
        if (!in_front(a) || !in_front(b) || !in_front(c) || !in_front(d)) continue;
        if (whole(a, b, c, d, &area)) {
            if (area < 0) shade(k, a, b, c, d);
        } else {
            if (cross(a, b, c) < 0) shade(k, a, b, c, NULL);
            if (cross(a, c, d) < 0) shade(k, a, c, d, NULL);
        }
    }
    for (int n = m->nt; n > 0; n--, ix += 3) {
        const sv_t *a = &vs[ix[0]], *b = &vs[ix[1]], *c = &vs[ix[2]];
        if (cross(a, b, c) < 0 && in_front(a) && in_front(b) && in_front(c)) shade(k, a, b, c, NULL);
    }
}

static void actor_item(core_t* k, const stage_actor_t* a) {
    const stage_light_t* L  = &S.f->light;
    const float          s = sinf(a->yaw), c = cosf(a->yaw);
    const float          Y[3][3] = {{c, 0, s}, {0, 1, 0}, {-s, 0, c}};
    const float          mid[3]  = {a->pos[0], a->pos[1] + a->centre, a->pos[2]};
    float                z;
    const int            seen = in_sight(mid, a->radius, &z);
    const int            dark = S.f->set->shadow > 0.02f && a->shadow;
    if (!seen && !dark) return;

    // The shadow's matrix: w = (Ly - y), and a point on the ground is
    // (Lx * w + (x - Lx) * Ly) / w. What the camera makes of it, times w.
    bone_t       bones[STAGE_BONES];
    float        sh[STAGE_BONES][3][4];
    const float* G = S.f->set->shadow_from;
    const float* E = S.f->cam.pos;
    float        Q[3][4];
    for (int i = 0; i < 3; i++) {
        Q[i][0] = S.P[i][0] * G[1];
        Q[i][1] = -(S.P[i][0] * (G[0] - E[0]) + S.P[i][1] * (0 - E[1]) + S.P[i][2] * (G[2] - E[2]));
        Q[i][2] = S.P[i][2] * G[1];
        Q[i][3] = G[1] * (S.P[i][0] * -E[0] + S.P[i][1] * -E[1] + S.P[i][2] * -E[2]);
    }
    const float reach_k = 1.0f / L->fire_radius;
    for (int i = 0; i < a->nbones; i++) {
        float W[3][4];  // from the bone to the world
        for (int r = 0; r < 3; r++)
            for (int j = 0; j < 4; j++) W[r][j] = Y[r][0] * a->M[i][0][j] + Y[r][1] * a->M[i][1][j] + Y[r][2] * a->M[i][2][j];
        for (int r = 0; r < 3; r++) W[r][3] += a->pos[r];
        bone_t* b = &bones[i];
        if (seen) {
            for (int r = 0; r < 3; r++) {
                for (int j = 0; j < 3; j++) b->m[r][j] = S.P[r][0] * W[0][j] + S.P[r][1] * W[1][j] + S.P[r][2] * W[2][j];
                b->m[r][3] = S.P[r][0] * (W[0][3] - E[0]) + S.P[r][1] * (W[1][3] - E[1]) + S.P[r][2] * (W[2][3] - E[2]);
            }
            // both lights in the bone's frame, in 1/256 of 1/16, for normals of 127
            const float d[3] = {L->fire_pos[0] - W[0][3], L->fire_pos[1] - W[1][3], L->fire_pos[2] - W[2][3]};
            const float dl   = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) + 1e-3f;
            const float att  = maxf(0.0f, 1.0f - dl * reach_k);
            const float f    = L->fire * att * att * 4096.0f;
            for (int j = 0; j < 3; j++) {
                b->sun[j]  = (W[0][j] * L->sun[0] + W[1][j] * L->sun[1] + W[2][j] * L->sun[2]) * (4096.0f / 127);
                b->fire[j] = (W[0][j] * d[0] + W[1][j] * d[1] + W[2][j] * d[2]) * (0.65f * f / (dl * 127));
            }
            b->f0 = 0.35f * f + 64;
        }
        if (dark) {
            for (int r = 0; r < 3; r++) {
                for (int j = 0; j < 3; j++) sh[i][r][j] = Q[r][0] * W[0][j] + Q[r][1] * W[1][j] + Q[r][2] * W[2][j];
                sh[i][r][3] = Q[r][0] * W[0][3] + Q[r][1] * W[1][3] + Q[r][2] * W[2][3] + Q[r][3];
            }
        }
    }
    meter_lap(M_BONES);
    if (dark) {
        const stage_mesh_t* m = &a->mesh[STAGE_LODS - 1];
        shadow_vertices((const float(*)[3][4])sh, m, k->verts);
        shadow_triangles(k, k->verts, m);
        k->st.verts += m->nv;
        meter_lap(M_SHADOWS);
    }
    if (!seen) return;
    static float lod[3] = {260, 95, 52};
#ifndef ESP_PLATFORM
    if (getenv("STAGE_LOD")) sscanf(getenv("STAGE_LOD"), "%f,%f,%f", &lod[0], &lod[1], &lod[2]);
#endif
    const float         px = S.f->cam.focal * HALF_W / maxf(z, 0.3f);  // pixels to a metre
    const stage_mesh_t* m  = &a->mesh[px > lod[0] ? 0 : px > lod[1] ? 1 : px > lod[2] ? 2 : 3];
    actor_vertices(bones, m, k->verts, L->ambient * 4096.0f + 64);
    meter_lap(M_VERTS);
    setup_actor(k, k->verts, m);
    k->st.verts += m->nv;
    meter_lap(M_TRIS);
}

static HOT void set_vertices(const float* p, int n, const float at[3], sv_t* o) {
    const float a = S.P[0][0], b = S.P[0][1], c = S.P[0][2], d = S.P[1][0], e = S.P[1][1], f = S.P[1][2], g = S.P[2][0], h = S.P[2][1],
                i = S.P[2][2];
    for (; n > 0; n--, p += 5, o++) {
        const float x = p[0] - at[0], y = p[1] - at[1], z = p[2] - at[2];
        const float cz = g * x + h * y + i * z;
        const float iw = 1.0f / maxf(cz, 0.02f);
        o->sx = screen((a * x + b * y + c * z) * iw + HALF_W * 16);
        o->sy = screen((d * x + e * y + f * z) * iw + HALF_H * 16);
        o->iw = cz < NEAR_Z ? 0.0f : iw;
        o->u = p[3], o->v = p[4];
    }
}

// Cut at the near plane: one or two triangles are left
static void cut(core_t* k, const stage_chunk_t* c, const uint16_t* ix, const float at[3], const how_t* h) {
    float q[3][5];
    for (int i = 0; i < 3; i++) {
        const float* p    = &c->verts[ix[i] * 5];
        const float  d[3] = {p[0] - at[0], p[1] - at[1], p[2] - at[2]};
        for (int r = 0; r < 3; r++) q[i][r] = S.P[r][0] * d[0] + S.P[r][1] * d[1] + S.P[r][2] * d[2];
        q[i][3] = p[3], q[i][4] = p[4];
    }
    sv_t o[4];
    int  n = 0;
    for (int i = 0; i < 3; i++) {
        const float *a = q[i], *b = q[i == 2 ? 0 : i + 1];
        float        e[5];
        for (int way = 0; way < 2; way++) {
            if (way == 0) {
                if (a[2] < NEAR_Z) continue;
                memcpy(e, a, sizeof(e));
            } else {
                if ((a[2] < NEAR_Z) == (b[2] < NEAR_Z)) continue;
                const float t = (NEAR_Z - a[2]) / (b[2] - a[2]);
                for (int j = 0; j < 5; j++) e[j] = a[j] + (b[j] - a[j]) * t;
                e[2] = NEAR_Z;
            }
            o[n].iw = 1.0f / e[2];
            o[n].sx = screen(e[0] * o[n].iw + HALF_W * 16);
            o[n].sy = screen(e[1] * o[n].iw + HALF_H * 16);
            o[n].u = e[3], o[n].v = e[4];
            n++;
        }
    }
    for (int i = 2; i < n; i++) set_tri(k, &o[0], &o[i - 1], &o[i], h);
}

static HOT void chunk_item(core_t* k, const stage_chunk_t* c) {
    const stage_set_t* set   = S.f->set;
    static const float  none[3];
    const float*        at = c->mode == STAGE_SKY ? none : S.f->cam.pos;  // the sky comes along
    set_vertices(c->verts, c->nv, at, k->verts);
    meter_lap(M_SETVERTS);
    static const uint8_t kinds[] = {[STAGE_OPAQUE] = K_BAKED, [STAGE_GROUND] = K_GROUND, [STAGE_CUTOUT] = K_CUTOUT, [STAGE_SKY] = K_SKY, [STAGE_WATER] = K_WATER};
    const int   ka  = (int)(set->sky[0] * 16 + 0.5f);
    const how_t how = {.kind = kinds[c->mode], .tex = (int)(c->tex - set->tex), .cull = !c->two_sided, .ka = (uint16_t)(ka > 16 ? 16 : ka),
                       .rho = c->density / (S.f->cam.focal * HALF_W)};
    const uint16_t* ix = c->quads;
    for (int i = c->nq; i > 0; i--, ix += 4) {
        const sv_t *v0 = &k->verts[ix[0]], *v1 = &k->verts[ix[1]], *v2 = &k->verts[ix[2]], *v3 = &k->verts[ix[3]];
        const int   in = (v0->iw > 0) + (v1->iw > 0) + (v2->iw > 0) + (v3->iw > 0);
        int64_t     area;
        if (in == 4 && whole(v0, v1, v2, v3, &area)) {
            if (area < 0 || !how.cull) setup_set(k, v0, v1, v2, v3, area, &how);
        } else if (in > 0) {
            const uint16_t t[2][3] = {{ix[0], ix[1], ix[2]}, {ix[0], ix[2], ix[3]}};
            for (int j = 0; j < 2; j++) {
                const sv_t *a = &k->verts[t[j][0]], *b = &k->verts[t[j][1]], *e = &k->verts[t[j][2]];
                if (a->iw > 0 && b->iw > 0 && e->iw > 0) set_tri(k, a, b, e, &how);
                else cut(k, c, t[j], at, &how);
            }
        }
    }
    for (int i = c->nt; i > 0; i--, ix += 3) {
        const sv_t *v0 = &k->verts[ix[0]], *v1 = &k->verts[ix[1]], *v2 = &k->verts[ix[2]];
        const int   in = (v0->iw > 0) + (v1->iw > 0) + (v2->iw > 0);
        if (in == 3) set_tri(k, v0, v1, v2, &how);
        else if (in > 0) cut(k, c, ix, at, &how);
    }
    k->st.verts += c->nv;
    meter_lap(M_SETTRIS);
}

static HOT void card_item(core_t* k, int first, int last) {
    const stage_set_t* set = S.f->set;
    const float         up[3] = {S.P[0][1], S.P[1][1], S.P[2][1]}, across = S.f->cam.focal * HALF_W * 16;
    const float         per = 256 / 6.2831853f;
    const int           wind1 = (int)(set->t * 1.6f * per), wind2 = (int)(set->t * 4.1f * per);
    how_t               how = {.kind = K_TUFT, .tex = (int)(set->card_tex - set->tex), .cull = 0};
    for (int i = first; i < last; i++) {
        const stage_card_t* q = &set->cards[i];
        float                c[3];
        to_camera(q->pos, c);
        if (c[2] < NEAR_Z + 0.15f || c[2] > CARD_FAR || fabsf(c[0]) > S.kx * c[2] + q->w) continue;
        const float x = c[0] * across, y = -c[1] * across, hw = q->w * 0.5f * across;
        const float iw0 = 1.0f / c[2], iw1 = 1.0f / maxf(c[2] + up[2] * q->h, 0.1f);
        // the wind: two waves
        const int   w1 = wind1 + (int)((q->pos[0] * 0.7f + q->pos[2] * 0.4f) * per), w2 = wind2 + (int)(q->pos[0] * 3.0f * per);
        const float lean = q->h * (wave_table[w1 & 255] * (0.10f / 127) + wave_table[w2 & 255] * (0.05f / 127)) * across, tx = x + up[0] * q->h + lean, ty = y + up[1] * q->h;
        const sv_t  v[4] = {
            {.sx = screen((x - hw) * iw0 + HALF_W * 16), .sy = screen(y * iw0 + HALF_H * 16), .iw = iw0, .u = q->u0, .v = q->v1},
            {.sx = screen((x + hw) * iw0 + HALF_W * 16), .sy = screen(y * iw0 + HALF_H * 16), .iw = iw0, .u = q->u1, .v = q->v1},
            {.sx = screen((tx + hw) * iw1 + HALF_W * 16), .sy = screen(ty * iw1 + HALF_H * 16), .iw = iw1, .u = q->u1, .v = q->v0},
            {.sx = screen((tx - hw) * iw1 + HALF_W * 16), .sy = screen(ty * iw1 + HALF_H * 16), .iw = iw1, .u = q->u0, .v = q->v0},
        };
        // its own share of both lights: grey is good enough for grass
        const float a = (q->k[0] + 2 * q->k[1] + q->k[2]) * 4 * set->ka[0], b = (q->k[3] + 2 * q->k[4] + q->k[5]) * 4 * set->kb[0];
        const int   kb = (int)minf(b + 0.5f, 20), ka = (int)minf(a + 0.5f, 30 - kb);
        how.ka = (uint16_t)ka, how.kb = (uint16_t)kb;
        int64_t area;
        if (whole(&v[0], &v[1], &v[2], &v[3], &area)) {
            setup_set(k, &v[0], &v[1], &v[2], &v[3], area, &how);
        } else {
            set_tri(k, &v[0], &v[1], &v[2], &how);
            set_tri(k, &v[0], &v[2], &v[3], &how);
        }
    }
    meter_lap(M_CARDS);
}

#define MAX_PARTS 512
static struct {
    int16_t  x, y, r;
    uint8_t  cr, cg, cb;
    uint16_t strength;
    int32_t  iw;
    float    fall;  // strength lost with each pixel of distance, squared
} spark[MAX_PARTS];
static int nsparks;

static void place_sparks(const render_particle_t* p, int n) {
    const int most = S.w * 3 / 20;
    nsparks = 0;
    for (int i = 0; i < n && nsparks < MAX_PARTS; i++, p++) {
        float c[3];
        if (p->strength == 0) continue;
        to_camera(p->pos, c);
        if (c[2] <= NEAR_Z) continue;
        const float s = S.f->cam.focal * HALF_W / c[2];
        const int   x = (int)(HALF_W + c[0] * s), y = (int)(HALF_H - c[1] * s);
        int         r = (int)(p->size * s);
        r             = r < 1 ? 1 : r > most ? most : r;
        if (x + r < 0 || x - r >= S.w || y + r < 0 || y - r >= S.h) continue;
        spark[nsparks].x = (int16_t)x, spark[nsparks].y = (int16_t)y, spark[nsparks].r = (int16_t)r;
        spark[nsparks].cr = (uint8_t)(p->colour >> 11), spark[nsparks].cg = (uint8_t)((p->colour >> 5) & 63), spark[nsparks].cb = (uint8_t)(p->colour & 31);
        spark[nsparks].strength = p->strength, spark[nsparks].iw = (int32_t)(DEPTH / c[2]);
        spark[nsparks].fall = r == 1 ? 0 : p->strength * 256.0f / (r * r);
        nsparks++;
    }
}

static void core_setup(core_t* k) {
    const stage_frame_t* f = S.f;
    for (;;) {
        const int n = __atomic_fetch_add(&S.next_item, 1, __ATOMIC_RELAXED);
        if (n >= S.nitems) break;
        const int i = S.item[n];
        if (i == FLAME_ITEM) {
            f->flame();
            meter_lap(M_FLAME);
        } else if (i == SPARKS_ITEM) {
            place_sparks(f->parts, f->sparks());
            meter_lap(M_LIGHTS);
        } else if (i < f->nactors) {
            actor_item(k, f->actors[i]);
        } else if (i < f->nactors + f->set->nchunks) {
            chunk_item(k, &f->set->chunks[i - f->nactors]);
        } else {
            const int g = (i - f->nactors - f->set->nchunks) * CARDS_ITEM;
            card_item(k, g, g + CARDS_ITEM < f->set->ncards ? g + CARDS_ITEM : f->set->ncards);
        }
    }
    sort_tiles(k);
    meter_lap(M_BINS);
}

// --------------------------------------------------------------- the pixels

// The edges of a triangle, row by row. A pixel belongs to it when its middle
// is inside; two triangles with the same edge share no pixel and leave none.
typedef struct {
    int32_t x, dx;
} edge_t;

INLINE edge_t edge(const int16_t* x, const int16_t* y, int a, int b, int row) {
    const float s = (float)(x[b] - x[a]) / (float)(y[b] - y[a]);
    edge_t      e;
    e.x  = (int32_t)((x[a] + (float)(row * 16 + 8 - y[a]) * s) * 4096.0f) + 0x7FFF;  // >> 16 is the first pixel whose middle is right of it
    e.dx = (int32_t)minf(maxf(s * 65536.0f, -2.0e9f), 2.0e9f);
    return e;
}

// The part of each row of a tile that a shape covers: from tx0 + a on, up to b.
// Returns the first row in the tile, how many there are in *n. The narrow
// loops keep their numbers in registers; with the pixels in them too there
// are not enough.
typedef struct {
    uint8_t a, b;
} row_t;
static HOT int rows_of(const int16_t* px, const int16_t* py, int quad, int tx0, int ty0, row_t* out, int* n) {
    const int count = quad ? 4 : 3;
    int       y = (py[0] + 7) >> 4, end = py[1] > py[2] ? py[1] : py[2];
    if (quad && py[3] > end) end = py[3];
    end = (end + 7) >> 4;
    if (y < ty0) y = ty0;
    if (end > ty0 + TILE_H) end = ty0 + TILE_H;
    if (end > S.h) end = S.h;
    const int width = S.w - tx0 < TILE_W ? S.w - tx0 : TILE_W, first = y - ty0, left = tx0 << 16;
    edge_t    l = {0, 0}, r = {0, 0};
    int       il = 0, ir = 0, l_end = y, r_end = y;  // where the edges go to, and up to which row
    while (y < end) {
        if (l_end <= y) {
            int from;
            do {
                from = il, il = il == 0 ? count - 1 : il - 1, l_end = (py[il] + 7) >> 4;
            } while (l_end <= y);
            l = edge(px, py, from, il, y), l.x -= left;
        }
        if (r_end <= y) {
            int from;
            do {
                from = ir, ir = ir == count - 1 ? 0 : ir + 1, r_end = (py[ir] + 7) >> 4;
            } while (r_end <= y);
            r = edge(px, py, from, ir, y), r.x -= left;
        }
        int stop = l_end < r_end ? l_end : r_end;
        if (stop > end) stop = end;
        for (; y < stop; y++, out++) {
            int a = l.x >> 16, b = r.x >> 16;
            l.x += l.dx, r.x += r.dx;
            if (a < 0) a = 0;
            if (b > width) b = width;
            if (a >= b) a = b = 0;
            out->a = (uint8_t)a, out->b = (uint8_t)b;
        }
    }
    *n = end - ty0 - first;
    return first;
}

static HOT void draw_shade(core_t* k, const shade_t* t, int tx0, int ty0) {
    row_t    rows[TILE_H];
    int      n;
    uint8_t* to = k->mask + rows_of(t->x, t->y, t->flags & F_QUAD, tx0, ty0, rows, &n) * TILE_W;
    for (int i = 0; i < n; i++, to += TILE_W)
        for (int x = rows[i].a; x < rows[i].b; x++) to[x] = 1;
}

// Night times a, fire times b (sixteenths, together at most 31) and the
// dither, to RGB565
INLINE uint16_t lit(uint32_t texel, uint32_t a, uint32_t b, uint32_t d) {
    uint32_t       s    = (texel & NIGHT) * a + ((texel >> 5) & FIRE) * b + d;
    const uint32_t over = s & OVER;
    if (__builtin_expect(over != 0, 0)) s |= over - (over >> 5);
    s = (s >> 4) & NIGHT;
    return (uint16_t)(s | s >> 16);
}

typedef struct {  // a texture's level
    const uint32_t* px;
    uint32_t        um, vm, sh;
} level_t;

INLINE level_t level_of(const tex_t* t, int L) {
    const uint32_t sh = (uint32_t)(t->shift - L);
    return (level_t){t->px[L], (1u << sh) - 1, ((uint32_t)t->h >> L) - 1, sh};
}

// n pixels from x on, u, v in 16.16 texels of the level; returns how many it drew
INLINE int span(const int kind, int32_t* zp, uint16_t* cp, const uint8_t* mp, const dots_t* q, int n, int32_t z, int32_t dz, int32_t u, int32_t du, int32_t v,
                int32_t dv, const level_t t, int32_t ln, int32_t dn, int32_t lf, int32_t df) {
    int32_t* const end = zp + n;
    int32_t*       from = zp;
    int            drawn = 0;
    for (;;) {
        // what is hidden goes by quickly
        if (kind == K_SKY) {
            while (*zp != 0)
                if (++zp == end) return drawn;
        } else {
            while (z <= *zp) {
                z += dz;
                if (++zp == end) return drawn;
            }
        }
        const int by = (int)(zp - from);
        if (by) {
            cp += by, u += du * by, v += dv * by;
            if (kind == K_GROUND) mp += by;
            if (kind != K_SMALL) q += by;
            if (kind == K_ACTOR) ln += dn * by, lf += df * by;
        }
        int32_t* const start = zp;
        do {
            uint32_t tu, tv;
            if (kind == K_SMALL) {
                tu = ((uint32_t)u >> 16) & t.um, tv = (uint32_t)(v >> 16);
            } else {
                tu = ((uint32_t)(u + q->su) >> 16) & t.um, tv = (uint32_t)((v + q->sv) >> 16);
            }
            u += du, v += dv;
            if (__builtin_expect(tv > t.vm, 0)) tv = (int32_t)tv < 0 ? 0 : t.vm;
            if (kind == K_SKY) {
                const uint32_t a = ((const uint16_t*)t.px)[tv << t.sh | tu];
                if (ln == 16) {
                    *cp++ = (uint16_t)a;
                } else {
                    const uint32_t s = (((a | a << 16) & 0x07E0F81Fu) * (uint32_t)ln) >> 4 & 0x07E0F81Fu;
                    *cp++            = (uint16_t)(s | s >> 16);
                }
                q++;
                continue;
            }
            const uint32_t a = t.px[tv << t.sh | tu];
            if (kind == K_ACTOR || kind == K_SMALL) {
                // its light is fainter and has finer steps, 64 to 1: red
                // and blue together, green apart
                uint32_t n1 = (uint32_t)ln, n2 = (uint32_t)lf, d = 0x00800008u;
                if (kind == K_ACTOR) {
                    n1 = (uint32_t)(ln + q->dk) >> 6, n2 = (uint32_t)(lf + q->dk) >> 6, d = q->rb;
                    ln += dn, lf += df, q++;
                }
                const uint32_t g    = ((a >> 10) & 31) * n1 + ((a >> 15) & 31) * n2 + (d & 63);
                uint32_t       rb   = (a & 0x01F0001Fu) * n1 + ((a >> 5) & 0x01F0001Fu) * n2 + d;
                const uint32_t over = rb & 0x80000800u;
                if (__builtin_expect(over != 0, 0)) rb |= over - (over >> 5);
                *cp++ = (uint16_t)(((rb >> 15) & 0xF800) | (g > 2047 ? 2047 : g) >> 5 << 5 | ((rb >> 6) & 31));
            } else {
                if ((kind == K_CUTOUT || kind == K_TUFT) && a == 0) {  // a hole
                    z += dz, cp++, q++, drawn--;
                    continue;
                }
                if (kind == K_TUFT) {
                    *cp++ = lit(a, (uint32_t)ln, (uint32_t)lf, q->d);
                } else {
                    *cp++ = lit(a, q->ka, kind == K_GROUND && *mp ? q->dark : q->kb, q->d);
                }
                q++;
            }
            if (kind == K_GROUND) mp++;
            *zp = z;
            z += dz;
        } while (++zp < end && (kind == K_SKY ? *zp == 0 : z > *zp));
        drawn += (int)(zp - start);
        if (zp >= end) return drawn;
        from = zp;
    }
}

INLINE void fill(core_t* k, const tri_t* t, int tx0, int ty0, const int kind, const int persp) {
    const tex_t* tex   = &S.tex[t->tex];
    int          drawn = 0;
    const int    ax = t->x[0] >> 4, ay = t->y[0] >> 4;
    const int32_t z0 = t->z, dz = t->zx, zy = t->zy;
    const int32_t dn = kind == K_ACTOR ? t->a.l[1] : 0, df = kind == K_ACTOR ? t->a.l[4] : 0;
    const int32_t ny = kind == K_ACTOR ? t->a.l[2] : 0, fy = kind == K_ACTOR ? t->a.l[5] : 0;
    const int32_t n0 = kind == K_ACTOR || kind == K_SMALL ? t->a.l[0] : t->ka, f0 = kind == K_ACTOR || kind == K_SMALL ? t->a.l[3] : t->kb;
    level_t       lev = level_of(tex, t->level);
    if (kind == K_WATER) k->water = 1;
    row_t     rows[TILE_H];
    int       n;
    const int first = rows_of(t->x, t->y, t->flags & F_QUAD, tx0, ty0, rows, &n);
    // the planes at the tile's left edge, in the first row
    const int   dx = tx0 - ax, dy = ty0 + first - ay;
    int32_t*    zp = k->depth + first * TILE_W;
    uint16_t*   cp = k->colour + first * TILE_W;
    const uint8_t* mp = k->mask + first * TILE_W;
    int32_t     z = z0 + dz * dx + zy * dy, ln = n0 + dn * dx + ny * dy, lf = f0 + df * dx + fy * dy;
    const row_t* row = rows;
    if (!persp) {
        const int     act = kind == K_ACTOR || kind == K_SMALL;
        const int32_t ux = act ? t->a.ux * 256 : t->i.ux, uy = act ? t->a.uy * 256 : t->i.uy;
        const int32_t vx = act ? t->a.vx * 256 : t->i.vx, vy = act ? t->a.vy * 256 : t->i.vy;
        int32_t       u = (act ? t->a.u : t->i.u) + ux * dx + uy * dy, v = (act ? t->a.v : t->i.v) + vx * dx + vy * dy;
        for (int y = first; n > 0; n--, y++, row++, zp += TILE_W, cp += TILE_W, mp += TILE_W, z += zy, u += uy, v += vy, ln += ny, lf += fy) {
            const int a = row->a, w = row->b - a;
            if (w <= 0) continue;
            if (kind == K_WATER) {
                int32_t zz = z + dz * a;
                for (int i = a; i < a + w; i++, zz += dz)
                    if (zz > zp[i]) zp[i] = zz, cp[i] = WATER_KEY, drawn++;
            } else {
                drawn += span(kind, zp + a, cp + a, mp + a, S.dots[y & 3] + (a & 3), w, z + dz * a, dz, u + ux * a, ux, v + vx * a, vx, lev, ln + dn * a, dn, lf + df * a, df);
            }
        }
    } else {
        const float ux = t->f.ux, vx = t->f.vx, wx = dz * (1 / DEPTH), rho = t->rho * LEVEL_BIAS;
        float       iw0 = z0 * (1 / DEPTH) + wx * dx + zy * (1 / DEPTH) * dy, uu0 = t->f.u + ux * dx + t->f.uy * dy, vv0 = t->f.v + vx * dx + t->f.vy * dy;
        for (int y = first; n > 0; n--, y++, row++, zp += TILE_W, cp += TILE_W, mp += TILE_W, z += zy, iw0 += zy * (1 / DEPTH), uu0 += t->f.uy, vv0 += t->f.vy) {
            int       x   = row->a;
            const int end = row->b;
            if (x >= end) continue;
            float   iw = iw0 + wx * x, uu = uu0 + ux * x, vv = vv0 + vx * x;
            float   w = 65536.0f / iw;
            int32_t u = (int32_t)(uu * w), v = (int32_t)(vv * w);
            while (x < end) {
                const int run = end - x > 16 ? 16 : end - x;
                int       L   = t->level;
                if (kind != K_SKY) {
                    union {
                        float    f;
                        uint32_t i;
                    } e = {rho * (1 / 65536.0f) * w};
                    L   = (int)(e.i >> 23) - 127;
                    L   = L < tex->first ? tex->first : L >= tex->levels ? tex->levels - 1 : L;
                    lev = level_of(tex, L);
                }
                iw += wx * run, uu += ux * run, vv += vx * run;
                w                 = 65536.0f / iw;
                const int32_t u1 = (int32_t)(uu * w), v1 = (int32_t)(vv * w);
                const int32_t du = run == 16 ? (u1 - u) >> 4 : (u1 - u) / run, dv = run == 16 ? (v1 - v) >> 4 : (v1 - v) / run;
                drawn += span(kind, zp + x, cp + x, mp + x, S.dots[y & 3] + (x & 3), run, z + dz * x, dz, u >> L, du >> L, v >> L, dv >> L, lev, n0, 0, f0, 0);
                u = u1, v = v1, x += run;
            }
        }
    }
    k->pixels += (uint32_t)drawn;
    k->triangles++;
}

#define DRAW(name, kind, persp) \
    static HOT void name(core_t* k, const tri_t* t, int tx0, int ty0) { fill(k, t, tx0, ty0, kind, persp); }
DRAW(draw_baked, K_BAKED, 0)
DRAW(draw_baked_p, K_BAKED, 1)
DRAW(draw_ground, K_GROUND, 0)
DRAW(draw_ground_p, K_GROUND, 1)
DRAW(draw_cutout, K_CUTOUT, 0)
DRAW(draw_cutout_p, K_CUTOUT, 1)
DRAW(draw_tuft, K_TUFT, 0)
DRAW(draw_tuft_p, K_TUFT, 1)
DRAW(draw_sky, K_SKY, 0)
DRAW(draw_sky_p, K_SKY, 1)
DRAW(draw_water, K_WATER, 0)
DRAW(draw_actor, K_ACTOR, 0)
DRAW(draw_small, K_SMALL, 0)

// ------------------------------------------------------ the fire, the sparks

INLINE uint16_t add565(uint32_t a, uint32_t r, uint32_t g, uint32_t b) {
    r += a >> 11, g += (a >> 5) & 63, b += a & 31;
    return (uint16_t)((r > 31 ? 31 : r) << 11 | (g > 63 ? 63 : g) << 5 | (b > 31 ? 31 : b));
}

// The fire's picture, added; hidden by what is nearer
static HOT void draw_glow(core_t* k, const stage_glow_t* g, int tx0, int ty0, int tw, int th) {
    float c[3];
    to_camera(g->pos, c);
    if (c[2] <= NEAR_Z) return;
    const float   s  = S.f->cam.focal * HALF_W / c[2];
    const float   x0 = HALF_W + (c[0] - g->size[0] * 0.5f) * s, y1 = HALF_H - c[1] * s;
    const float   gw = g->size[0] * s, gh = g->size[1] * s * S.R[1][1], y0 = y1 - gh;
    const int32_t front = (int32_t)(DEPTH / (c[2] - 0.15f));
    const int32_t du = (int32_t)(g->w * 65536.0f / gw), dv = (int32_t)(g->h * 65536.0f / gh);
    const int     xa = (int)maxf(x0, tx0), xb = (int)minf(x0 + gw, tx0 + tw), ya = (int)maxf(y0, ty0), yb = (int)minf(y1, ty0 + th);
    for (int y = ya; y < yb; y++) {
        const int32_t v = (int32_t)((y + 0.5f - y0) * dv);
        int32_t       u = (int32_t)((xa + 0.5f - x0) * du);
        for (int x = xa; x < xb; x++, u += du) {
            const int o = (y - ty0) * TILE_W + (x - tx0);
            if (front < k->depth[o] || k->colour[o] == WATER_KEY) continue;
            const dots_t* q  = &S.dots[y & 3][x & 3];
            const int     tu = (u + q->su) >> 16, tv = (v + q->sv) >> 16;
            if ((unsigned)tu >= (unsigned)g->w || (unsigned)tv >= (unsigned)g->h) continue;
            const uint32_t p = g->px[tv * g->w + tu];
            if (p) k->colour[o] = add565(k->colour[o], p >> 11, (p >> 5) & 63, p & 31);
        }
    }
}

// a to b, f of 32
INLINE uint16_t mix565(uint32_t a, uint32_t b, uint32_t f) {
    a = (a | a << 16) & 0x07E0F81Fu, b = (b | b << 16) & 0x07E0F81Fu;
    a = (a * (32 - f) + b * f) >> 5 & 0x07E0F81Fu;
    return (uint16_t)(a | a >> 16);
}

// The hot air above the fire: what is behind it wavers from side to side, in
// waves that rise. A pixel is taken from up to 2 or so beside it, between two
// of them; not in or from what stands before the fire. Within the tile, so at
// its edge a wave can be cut short: not seen, it moves
static HOT void shimmer(core_t* k, const stage_glow_t* g, float haze, int tx0, int ty0, int tw, int th) {
    float c[3];
    to_camera(g->pos, c);
    if (c[2] <= 0.6f) return;
    const float s = S.f->cam.focal * HALF_W / c[2], t = S.f->set->t;
    const float low = 0.75f, high = 3.0f, wide = 0.75f;  // metres above the fire, and to each side
    const float y1 = HALF_H - (c[1] + low * S.R[1][1]) * s, y0 = HALF_H - (c[1] + high * S.R[1][1]) * s, xm = HALF_W + c[0] * s, hw = wide * s;
    const int   xa = (int)maxf(xm - hw, tx0), xb = (int)minf(xm + hw, tx0 + tw), ya = (int)maxf(y0, ty0), yb = (int)minf(y1, ty0 + th);
    if (xa >= xb || ya >= yb) return;
    const float   amp   = haze * minf(0.035f * s, 2.4f);
    const int32_t front = (int32_t)(DEPTH / (c[2] - 0.15f));
    const int32_t dstep = (int32_t)(4096 / hw);
    uint16_t      line[TILE_W];
    for (int y = ya; y < yb; y++) {
        const float     v = (y1 - y) / (y1 - y0), h = low + v * (high - low);  // 0 just over the flames, 1 where it ends
        const float     w = amp * minf(v * 7, 1) * (1 - v) * (256.0f / 127 / 2);
        const int       rise = wave_table[(int)((h * 1.9f - t * 1.55f) * 256) & 255];
        const uint32_t  step = (uint32_t)(int32_t)(1.1f / s * (65536 * 256));  // 1.1 waves a metre across
        const float     ph   = h * 0.9f - t * 0.97f;
        uint32_t        a    = (uint32_t)((ph - floorf(ph)) * (65536 * 255.9f)) + step * (uint32_t)(xa - (int)xm);
        uint16_t*       cp   = k->colour + (y - ty0) * TILE_W;
        const int32_t*  zp   = k->depth + (y - ty0) * TILE_W;
        const int       wi = (int)(w * 256);
        if (wi < 24) continue;  // less than a tenth of a pixel
        int32_t         d  = (int32_t)((xa - xm) / hw * 4096);
        memcpy(line, cp, sizeof(line));
        for (int x = xa; x < xb; x += 4, a += step * 4, d += dstep * 4) {  // four pixels go together
            const int      n   = xb - x < 4 ? xb - x : 4, o = x - tx0;
            const int      off = ((wi * (4096 - (d * d >> 12)) >> 12) * (rise + wave_table[(a >> 16) & 255])) >> 8;  // of 256
            const int      from = o + (off >> 8);
            const uint32_t f = (uint32_t)(off & 255) >> 3;
            if ((unsigned)(off + 8) < 16 || from < 0 || from + n >= tw) continue;
            for (int q = 0; q < n; q++) {
                const uint32_t l = line[from + q], r = line[from + q + 1];
                if (l == r && l == line[o + q]) continue;
                if (zp[o + q] > front || zp[from + q] > front || zp[from + q + 1] > front) continue;
                if (line[o + q] == WATER_KEY || l == WATER_KEY || r == WATER_KEY) continue;
                cp[o + q] = mix565(l, r, f);
            }
        }
    }
}

// Mist is thickest at the ground and gone at MIST_TOP: how much there is
// under a height, a metre of it at the ground being 1
INLINE float under(float h) {
    return h <= 0 ? h : h >= MIST_TOP ? MIST_TOP / 2 : h - h * h * (0.5f / MIST_TOP);
}
// ... and before what is z metres away in a direction that climbs `slope`
// metres each metre: 0 to 1
INLINE float mist_to(float eye, float slope, float z) {
    const float h = eye + slope * z, dh = h - eye;
    const float mean = dh < 0.01f && dh > -0.01f ? maxf(0, 1 - maxf(eye, 0) / MIST_TOP) : (under(h) - under(eye)) / dh;
    const float d = S.f->mist * z * mean;
    return d / (0.6f + d);  // near enough to 1 - exp(-d), and cheap
}
INLINE float climbs(float y) {  // the camera does not roll: the same in all of a row
    return S.R[2][1] + S.R[1][1] * (HALF_H - y) * (1.0f / (S.f->cam.focal * HALF_W));
}
static HOT void mist_table(int from, int to) {
    for (int r = from; r < to; r++) {
        const float slope = climbs((r + 0.5f) * MIST_ROWS);
        for (int i = 0; i < 64; i++) S.mist[r][i] = (uint8_t)(255 * mist_to(S.f->cam.pos[1], slope, 64.0f / (i + 1.6f)));
    }
}
// 8 pixels and how much mist each has (0 to 32), in C and in vector
// instructions; stage_mist_test() compares the two
typedef struct {
    uint16_t f[8];
    uint16_t s[12];  // in the order the assembly reads them
} __attribute__((aligned(16))) mist8_t;
static void mist8_init(mist8_t* m, uint32_t c) {
    const uint16_t s[12] = {1, 0x7E0, 1, 31, (uint16_t)(c >> 11), (uint16_t)((c >> 5) & 63), (uint16_t)(c & 31), 64, 0xF800, 0x7E0, 1, WATER_KEY};
    memcpy(m->s, s, sizeof(s));
}
INLINE void mist8_c(uint16_t* p, const mist8_t* m) {
    const uint32_t c = (uint32_t)m->s[4] << 11 | (uint32_t)m->s[5] << 5 | m->s[6];
    for (int i = 0; i < 8; i++)
        if (p[i] != WATER_KEY) p[i] = mix565(p[i], c, m->f[i]);
}
#if defined(__riscv) && defined(ESP_PLATFORM)
// See glow8_p. Red comes out as 31 x 32 at most: times 64 it is in its place,
// green is there already, and the masks drop what is below the point
#define NEXT "esp.vldbc.16.ip q6, %[s], 2\n"
#define SAR(n) "li %[sar], " #n "\n esp.movx.w.sar %[sar]\n"
INLINE void mist8_p(uint16_t* p, const mist8_t* m) {
    const uint16_t *f = m->f, *s = m->s;
    int             sar = 32;
    __asm__ volatile(
        "esp.vld.128.ip q0, %[p], 0\n esp.vld.128.ip q1, %[f], 0\n"
        SAR(11) NEXT "esp.vmul.u16 q3, q0, q6\n"
        SAR(5) NEXT "esp.andq q4, q0, q6\n" NEXT "esp.vmul.u16 q4, q4, q6\n"
        NEXT "esp.andq q5, q0, q6\n"
        SAR(0)
        // c + (mist - c) f / 32, as c 32 - c f + mist f
        "esp.vmul.u16 q7, q3, q1\n" NEXT "esp.vmul.u16 q6, q6, q1\n esp.vadd.u16 q3, q3, q3\n esp.vadd.u16 q3, q3, q3\n esp.vadd.u16 q3, q3, q3\n esp.vadd.u16 q3, q3, q3\n esp.vadd.u16 q3, q3, q3\n esp.vadd.u16 q3, q3, q6\n esp.vsub.u16 q3, q3, q7\n"
        "esp.vmul.u16 q7, q4, q1\n" NEXT "esp.vmul.u16 q6, q6, q1\n esp.vadd.u16 q4, q4, q4\n esp.vadd.u16 q4, q4, q4\n esp.vadd.u16 q4, q4, q4\n esp.vadd.u16 q4, q4, q4\n esp.vadd.u16 q4, q4, q4\n esp.vadd.u16 q4, q4, q6\n esp.vsub.u16 q4, q4, q7\n"
        "esp.vmul.u16 q7, q5, q1\n" NEXT "esp.vmul.u16 q6, q6, q1\n esp.vadd.u16 q5, q5, q5\n esp.vadd.u16 q5, q5, q5\n esp.vadd.u16 q5, q5, q5\n esp.vadd.u16 q5, q5, q5\n esp.vadd.u16 q5, q5, q5\n esp.vadd.u16 q5, q5, q6\n esp.vsub.u16 q5, q5, q7\n"
        NEXT "esp.vmul.u16 q3, q3, q6\n" NEXT "esp.andq q3, q3, q6\n"
        NEXT "esp.andq q4, q4, q6\n esp.orq q3, q3, q4\n"
        SAR(5) NEXT "esp.vmul.u16 q5, q5, q6\n esp.orq q3, q3, q5\n"
        // the pond's key stays
        NEXT "esp.vcmp.eq.u16 q6, q0, q6\n esp.xorq q7, q3, q0\n esp.andq q7, q7, q6\n esp.xorq q3, q3, q7\n"
        "esp.vst.128.ip q3, %[p], 0\n"
        : [p] "+cr"(p), [f] "+cr"(f), [s] "+cr"(s), [sar] "+cr"(sar)
        :
        : "memory");
}
#undef NEXT
#undef SAR
static bool mist_pie;  // set by stage_mist_test()
#define mist8(p, m) (mist_pie ? mist8_p(p, m) : mist8_c(p, m))
#else
#define mist8 mist8_c
#endif

// As stage_glow_test()
int stage_mist_test(void) {
    int bad = 0;
#if defined(__riscv) && defined(ESP_PLATFORM)
    static uint16_t a[8] __attribute__((aligned(16))), b[8] __attribute__((aligned(16)));
    mist8_t         m;
    uint32_t        r = 54321;
    for (int n = 0; n < 2000; n++) {
        r = r * 1103515245u + 12345u;
        mist8_init(&m, n < 8 ? (n & 1 ? 0xFFFF : 0) : r >> 16);
        for (int i = 0; i < 8; i++) {
            r = r * 1103515245u + 12345u;
            a[i] = b[i] = (r >> 13 & 3) == 0 ? WATER_KEY : n & 7 ? (uint16_t)(r >> 16) : 0xFFFF;
            r = r * 1103515245u + 12345u, m.f[i] = (uint16_t)((r >> 16) % 33);
        }
        mist8_c(a, &m), mist8_p(b, &m);
        for (int i = 0; i < 8; i++) bad += a[i] != b[i];
    }
    mist_pie = bad == 0;
#endif
    return bad;
}

static HOT void draw_mist(core_t* k, int tx0, int ty0, int tw, int th) {
    const int rows = S.h / MIST_ROWS;
    mist8_t   m;
    mist8_init(&m, S.mist_c);
    for (int y = 0; y < th; y++) {
        uint16_t*      cp = k->colour + y * TILE_W;
        const int32_t* zp = k->depth + y * TILE_W;
        uint32_t       dot[4];  // of 64: between two depths, and between two strengths
        for (int i = 0; i < 4; i++) dot[i] = S.dots[y & 3][i].dk;
        for (int x = 0; x < tw; x += 8) {
            const int      r   = (ty0 + y + S.mist_top[(tx0 + x) >> 3]) >> 2;
            const uint8_t* tab = S.mist[r < 0 ? 0 : r >= rows ? rows - 1 : r];
            uint32_t       any = 0;
            for (int i = 0; i < 8; i += 2) {  // two pixels at a time: the depth of the first
                const uint32_t d = dot[i & 3], b = ((uint32_t)zp[x + i] + (d << 16)) >> 22;
                const uint32_t f = (tab[b > 63 ? 63 : b] + (d >> 3)) >> 3;
                m.f[i] = m.f[i + 1] = (uint16_t)f;
                any |= f;
            }
            if (any) mist8(cp + x, &m);
        }
    }
}

static HOT void draw_sparks(core_t* k, int tx0, int ty0, int tw, int th) {
    for (int i = 0; i < nsparks; i++) {
        const int sx = spark[i].x, sy = spark[i].y, r = spark[i].r;
        if (sx + r < tx0 || sx - r >= tx0 + tw || sy + r < ty0 || sy - r >= ty0 + th) continue;
        const int      ya = sy - r > ty0 ? sy - r : ty0, yb = sy + r < ty0 + th - 1 ? sy + r : ty0 + th - 1;
        const int32_t  fall = (int32_t)spark[i].fall, iw = spark[i].iw;
        const uint32_t cr = spark[i].cr, cg = spark[i].cg, cb = spark[i].cb;
        for (int y = ya; y <= yb; y++) {
            const int dy = y - sy, in = r * r - dy * dy;
            const int half = r == 1 ? (dy == 0) : (int)sqrtf((float)in);
            const int xa = sx - half > tx0 ? sx - half : tx0, xb = sx + half < tx0 + tw - 1 ? sx + half : tx0 + tw - 1;
            uint16_t*      cp = k->colour + (y - ty0) * TILE_W - tx0;
            const int32_t* zp = k->depth + (y - ty0) * TILE_W - tx0;
            for (int x = xa; x <= xb; x++) {
                if (iw < zp[x] || cp[x] == WATER_KEY) continue;
                const int      dx = x - sx;
                const uint32_t a  = r == 1 ? spark[i].strength : (uint32_t)(((in - dx * dx) * fall) >> 8);
                if (a < 4) continue;
                cp[x] = add565(cp[x], cr * a >> 8, cg * a >> 8, cb * a >> 8);
            }
        }
    }
}

// ---------------------------------------------------------------- the glow

// What is bright in the tile, into its cells: every other pixel of every
// other row. A cell belongs to one tile, so the cores never share one
static HOT void gather(core_t* k, int tx0, int ty0, int tw, int th) {
    for (int cy = 0; cy < th / 8; cy++)
        for (int cx = 0; cx < tw / 8; cx++) {
            uint32_t r = 0, g = 0, b = 0;
            for (int y = 0; y < 8; y += 2) {
                const uint16_t* p = k->colour + (cy * 8 + y) * TILE_W + cx * 8;
                for (int x = 0; x < 8; x += 2) {
                    const uint32_t c = p[x], cr = c >> 11, cg = (c >> 5) & 63, cb = c & 31;
                    uint32_t       m = cr * 2 > cg ? cr * 2 : cg;
                    m                = cb * 2 > m ? cb * 2 : m;
                    if (m <= BLOOM_T || c == WATER_KEY) continue;
                    r += cr * (m - BLOOM_T), g += cg * (m - BLOOM_T), b += cb * (m - BLOOM_T);
                }
            }
            uint16_t* o = S.bright[(ty0 >> 3) + cy][(tx0 >> 3) + cx];
            o[0] = (uint16_t)r, o[1] = (uint16_t)g, o[2] = (uint16_t)b;
        }
}

// A box of 5 over n values a step apart, twice, the edges held: the
// result is 25 times too large, and is divided here (2621 / 65536 = 1 / 25)
static inline void box2(uint16_t* v, int n, int step) {
    uint32_t t[BLOOM_X > BLOOM_Y ? BLOOM_X : BLOOM_Y];
    uint32_t s = 3u * v[0] + v[n > 1 ? step : 0] + v[(n > 2 ? 2 : n - 1) * step];
    for (int i = 0; i < n; i++) {
        t[i] = s;
        s += v[(i + 3 < n ? i + 3 : n - 1) * step] - v[(i - 2 > 0 ? i - 2 : 0) * step];
    }
    s = 3u * t[0] + t[n > 1 ? 1 : 0] + t[n > 2 ? 2 : n - 1];
    for (int i = 0; i < n; i++) {
        v[i * step] = (uint16_t)(s * 2621u >> 16);
        s += t[i + 3 < n ? i + 3 : n - 1] - t[i - 2 > 0 ? i - 2 : 0];
    }
}

// The cells blurred, twice a box of 5 each way, then how much each corner
// adds. S.bright is blurred where it is. The two cores share each step
static struct {
    int  cw, ch, q;
    bool any[CORES];
} B;

static HOT void blur_rows(int y0, int y1) {
    for (int y = y0; y < y1; y++)
        for (int c = 0; c < 3; c++) box2(&S.bright[y][0][c], B.cw, 3);
}
static HOT void blur_columns(int x0, int x1) {
    for (int x = x0; x < x1; x++)
        for (int c = 0; c < 3; c++) box2(&S.bright[0][x][c], B.ch, BLOOM_X * 3);
}
// Corner rows y0 to y1, in the picture's own units (31 or 63 is all): the
// mean of the cells round each. Less than 2 is not seen, and costs the most.
// A cell glows when one of its corners does (both cores may mark a cell: the
// same value)
static HOT void blur_corners(int y0, int y1, bool* any) {
    const uint16_t(*a)[BLOOM_X][3] = S.bright;
    const int cw = B.cw, ch = B.ch, q = B.q;
    bool      on = false;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x <= cw; x++) {
            const int ya = y > 0 ? y - 1 : 0, yb = y < ch ? y : ch - 1, xa = x > 0 ? x - 1 : 0, xb = x < cw ? x : cw - 1;
            int       lit = 0;
            for (int c = 0; c < 3; c++) {
                const int most = c == 1 ? 63 : 31;
                const int v    = (a[ya][xa][c] + a[ya][xb][c] + a[yb][xa][c] + a[yb][xb][c]) * q >> 16;
                const int o    = v > most ? most : v < 2 ? 0 : v;
                S.bloom[y][x][c] = (uint8_t)o;
                lit |= o;
            }
            if (!lit) continue;
            on = true;
            if (y > 0 && x > 0) S.bloom_on[y - 1][x - 1] = 1;
            if (y > 0 && x < cw) S.bloom_on[y - 1][x] = 1;
            if (y < ch && x > 0) S.bloom_on[y][x - 1] = 1;
            if (y < ch && x < cw) S.bloom_on[y][x] = 1;
        }
    *any = on;
}
static void blur_rows_1(void) {
    blur_rows(B.ch / 2, B.ch);
}
static void blur_columns_1(void) {
    blur_columns(B.cw / 2, B.cw);
}
static void blur_corners_1(void) {
    blur_corners((B.ch + 1) / 2, B.ch + 1, &B.any[1]);
}

// False: nothing glows
static bool blur(int cw, int ch, float k) {
    B.cw = cw, B.ch = ch, B.q = (int)(k * 0.012f * 0.25f * 65536.0f);
    B.any[0] = B.any[1] = false;
    memset(S.bloom_on, 0, sizeof(S.bloom_on));
    if (S.start) S.start(blur_rows_1);
    blur_rows(0, ch / 2);
    if (S.start) S.join();
    else blur_rows_1();
    if (S.start) S.start(blur_columns_1);
    blur_columns(0, cw / 2);
    if (S.start) S.join();
    else blur_columns_1();
    if (S.start) S.start(blur_corners_1);
    blur_corners(0, (ch + 1) / 2, &B.any[0]);
    if (S.start) S.join();
    else blur_corners_1();
    return B.any[0] || B.any[1];
}

// 8 pixels with their glow: A and B are the glow at the left and the right
// corner (red, green, blue; in 1/8), and pixel i gets A (8 - i) / 64 +
// B i / 64, each part rounded down. Below in C, and with the vector
// instructions (PIE) on the badge; stage_glow_test() compares the two
typedef struct {
    uint16_t w0[8], w1[8];  // 8 - i, i
    uint16_t s[14];         // in the order the assembly reads them
} __attribute__((aligned(16))) glow8_t;

static void glow8_init(glow8_t* g) {
    static const uint16_t s[14] = {31, 0x7E0, 1, 0, 0, 0, 0, 0, 0, 31, 63, 2048, 32, WATER_KEY};
    for (int i = 0; i < 8; i++) g->w0[i] = (uint16_t)(8 - i), g->w1[i] = (uint16_t)i;
    memcpy(g->s, s, sizeof(s));
}
INLINE void glow8_set(glow8_t* g, const int a[3], const int b[3]) {
    g->s[3] = (uint16_t)a[0], g->s[4] = (uint16_t)b[0];
    g->s[5] = (uint16_t)a[1], g->s[6] = (uint16_t)b[1];
    g->s[7] = (uint16_t)a[2], g->s[8] = (uint16_t)b[2];
}

INLINE void glow8_c(uint16_t* out, const uint16_t* in, const glow8_t* g) {
    for (int i = 0; i < 8; i++) {
        const uint32_t w0 = g->w0[i], w1 = g->w1[i];
        if (in[i] == WATER_KEY) {  // the pond, for the mirror to fill: it must stay the key
            out[i] = WATER_KEY;
            continue;
        }
        out[i] = add565(in[i], (g->s[3] * w0 >> 6) + (g->s[4] * w1 >> 6), (g->s[5] * w0 >> 6) + (g->s[6] * w1 >> 6),
                        (g->s[7] * w0 >> 6) + (g->s[8] * w1 >> 6));
    }
}

#if defined(__riscv) && defined(ESP_PLATFORM)
// q0 to q7 belong to no compiler; addresses in x8 to x15 only; in and out
// aligned to 16 bytes. vmul.u16 shifts its products down by SAR. Nothing
// here goes past 16 bits, so it does not matter that this revision of the
// chip saturates its products
#define GLOW8_ADD(q)                                                               \
    "esp.vldbc.16.ip q4, %[p], 2\n esp.vmul.u16 q4, q4, q6\n"                      \
    "esp.vldbc.16.ip q5, %[p], 2\n esp.vmul.u16 q5, q5, q7\n"                      \
    "esp.vadd.u16 q4, q4, q5\n esp.vadd.u16 " q ", " q ", q4\n"
INLINE void glow8_p(uint16_t* out, const uint16_t* in, const glow8_t* g) {
    const uint16_t* p   = g->w0;
    int             sar = 0;
    __asm__ volatile(
        "esp.vld.128.ip q6, %[p], 16\n esp.vld.128.ip q7, %[p], 16\n"
        "esp.vld.128.ip q0, %[in], 0\n"
        "esp.vldbc.16.ip q5, %[p], 2\n esp.andq q1, q0, q5\n"  // blue
        "esp.vldbc.16.ip q5, %[p], 2\n esp.andq q2, q0, q5\n"  // green, still high
        "esp.vldbc.16.ip q5, %[p], 2\n"                        // 1
        "li %[sar], 11\n esp.movx.w.sar %[sar]\n esp.vmul.u16 q3, q0, q5\n"  // red
        "li %[sar], 5\n esp.movx.w.sar %[sar]\n esp.vmul.u16 q2, q2, q5\n"   // green
        "li %[sar], 6\n esp.movx.w.sar %[sar]\n"
        GLOW8_ADD("q3") GLOW8_ADD("q2") GLOW8_ADD("q1")
        "esp.vldbc.16.ip q5, %[p], 2\n esp.vmin.u16 q1, q1, q5\n esp.vmin.u16 q3, q3, q5\n"
        "esp.vldbc.16.ip q5, %[p], 2\n esp.vmin.u16 q2, q2, q5\n"
        "li %[sar], 0\n esp.movx.w.sar %[sar]\n"
        "esp.vldbc.16.ip q5, %[p], 2\n esp.vmul.u16 q3, q3, q5\n"
        "esp.vldbc.16.ip q5, %[p], 2\n esp.vmul.u16 q2, q2, q5\n"
        "esp.orq q1, q1, q2\n esp.orq q1, q1, q3\n"
        // the pond's key stays as it was
        "esp.vldbc.16.ip q5, %[p], 2\n esp.vcmp.eq.u16 q5, q0, q5\n"
        "esp.xorq q2, q1, q0\n esp.andq q2, q2, q5\n esp.xorq q1, q1, q2\n"
        "esp.vst.128.ip q1, %[out], 0\n"
        : [in] "+cr"(in), [out] "+cr"(out), [p] "+cr"(p), [sar] "+cr"(sar)
        :
        : "memory");
}
#undef GLOW8_ADD
static bool glow_pie;  // set by stage_glow_test()
#define glow8(out, in, g) (glow_pie ? glow8_p(out, in, g) : glow8_c(out, in, g))
#else
#define glow8 glow8_c
#endif

// Random pixels and glows through both: how many pixels differ. The vector
// version is used only when none does
int stage_glow_test(void) {
    int bad = 0;
#if defined(__riscv) && defined(ESP_PLATFORM)
    static uint16_t in[8] __attribute__((aligned(16))), a[8] __attribute__((aligned(16))), b[8] __attribute__((aligned(16)));
    glow8_t         g;
    glow8_init(&g);
    uint32_t r = 12345;
    for (int n = 0; n < 2000; n++) {
        for (int i = 0; i < 8; i++) {
            r     = r * 1103515245u + 12345u;
            in[i] = (r >> 13 & 3) == 0 ? WATER_KEY : (uint16_t)(r >> 16);  // a quarter the pond's key
        }
        int ga[3], gb[3];
        for (int c = 0; c < 3; c++) {
            const unsigned most = (c == 1 ? 63u : 31u) * 8;
            r = r * 1103515245u + 12345u, ga[c] = (int)((r >> 16) % (most + 1));
            r = r * 1103515245u + 12345u, gb[c] = (int)((r >> 16) % (most + 1));
            if (n < 8) ga[c] = gb[c] = n & 1 ? (int)most : 0;  // the edges
        }
        glow8_set(&g, ga, gb);
        glow8_c(a, in, &g);
        glow8_p(b, in, &g);
        for (int i = 0; i < 8; i++) bad += a[i] != b[i];
    }
    glow_pie = bad == 0;
#endif
    return bad;
}

// The tile into the picture, with the glow the last picture made added: in
// cells of 8x8, drawn straight between their corners. Cells that do not glow
// are copied as they are. Tiles are 80 pixels wide, so a cell never crosses
// the edge of one
static HOT void copy_glow(const core_t* k, int tx0, int ty0, int tw, int th) {
    glow8_t g;
    glow8_init(&g);
    for (int y = 0; y < th; y++) {
        const int       py = ty0 + y, cy = py >> 3, fy = py & 7;
        const uint16_t* in  = k->colour + y * TILE_W;
        uint16_t*       out = S.fb + py * S.w + tx0;
        for (int x = 0; x < tw;) {
            const int cx = (tx0 + x) >> 3;
            if (!S.bloom_on[cy][cx]) {  // a run of cells that do not glow
                int e = x + 8;
                while (e < tw && !S.bloom_on[cy][(tx0 + e) >> 3]) e += 8;
                if (e > tw) e = tw;
                memcpy(out + x, in + x, (size_t)(e - x) * 2);
                x = e;
                continue;
            }
            const uint8_t *p00 = S.bloom[cy][cx], *p01 = S.bloom[cy][cx + 1], *p10 = S.bloom[cy + 1][cx], *p11 = S.bloom[cy + 1][cx + 1];
            int            a[3], b[3];
            for (int c = 0; c < 3; c++) a[c] = p00[c] * (8 - fy) + p10[c] * fy, b[c] = p01[c] * (8 - fy) + p11[c] * fy;
            glow8_set(&g, a, b);
            glow8(out + x, in + x, &g);
            x += 8;
        }
    }
}

// ---------------------------------------------------------------- the tiles

static HOT void draw_tiles(core_t* k) {
    for (;;) {
        const int tile = __atomic_fetch_add(&S.next_tile, 1, __ATOMIC_RELAXED);
        if (tile >= TILES) break;
        const int      tx = tile % TILES_X, ty = tile / TILES_X, tx0 = tx * TILE_W, ty0 = ty * TILE_H;
        const int      tw = S.w - tx0 < TILE_W ? S.w - tx0 : TILE_W, th = S.h - ty0 < TILE_H ? S.h - ty0 : TILE_H;
        if (tw <= 0 || th <= 0) {
            memset(S.top[tile], 255, TILE_W);
            continue;
        }
        memset(k->depth, 0, TILE_W * TILE_H * 4);
        memset(k->mask, 0, TILE_W * TILE_H);
        memset(k->colour, 0, TILE_W * TILE_H * sizeof(k->colour[0]));  // a pixel between two triangles showed another tile's old colour (Nurds & New)
        meter_lap(M_CLEAR);
        for (int c = 0; c < CORES; c++) {
            const shade_t* s = S.core[c].shades;
            for (int i = S.core[c].nshades; i > 0; i--, s++)
                if (tx >= s->tx0 && tx <= s->tx1 && ty >= s->ty0 && ty <= s->ty1) draw_shade(k, s, tx0, ty0);
        }
        meter_lap(M_SHADE);
        k->water = 0;
        int kind = -1;
        for (int cls = 0; cls < CLASSES; cls++) {
            for (int c = 0; c < CORES; c++) {
                const core_t* from = &S.core[c];
                const int     b    = tile * CLASSES + cls;
                for (int i = from->start[b]; i < from->start[b + 1]; i++) {
                    const tri_t* t = &S.tris[from->refs[i]];
                    const int    p = t->flags & F_PERSP;
                    if (meter_deep && t->kind != kind) {
                        if (kind >= 0) meter_lap(M_BAKED + (kind > K_ACTOR ? K_ACTOR : kind));
                        kind = t->kind;
                    }
                    switch (t->kind) {
                        case K_SMALL: draw_small(k, t, tx0, ty0); break;
                        case K_ACTOR: draw_actor(k, t, tx0, ty0); break;
                        case K_BAKED: (p ? draw_baked_p : draw_baked)(k, t, tx0, ty0); break;
                        case K_GROUND: (p ? draw_ground_p : draw_ground)(k, t, tx0, ty0); break;
                        case K_CUTOUT: (p ? draw_cutout_p : draw_cutout)(k, t, tx0, ty0); break;
                        case K_TUFT: (p ? draw_tuft_p : draw_tuft)(k, t, tx0, ty0); break;
                        case K_WATER: draw_water(k, t, tx0, ty0); break;
                        default: (p ? draw_sky_p : draw_sky)(k, t, tx0, ty0); break;
                    }
                }
            }
        }
        meter_lap(M_BAKED + (kind < 0 ? 0 : kind > K_ACTOR ? K_ACTOR : kind));
        // For the pond: where it begins, and what stands before it
        uint8_t* top = S.top[tile];
        memset(top, 255, TILE_W);
        if (k->water) {
            S.water = 1;
            for (int y = 0; y < th; y++) {
                const uint16_t* row = k->colour + y * TILE_W;
                for (int x = 0; x < tw; x++)
                    if (row[x] == WATER_KEY && top[x] == 255) top[x] = (uint8_t)y;
            }
        }
        for (int y = 0; y < th; y += 2) {
            const int32_t* z = k->depth + y * TILE_W;
            uint8_t*       o = S.near[(ty0 + y) >> 1] + (tx0 >> 4);
            for (int x = 0; x < tw; x += 16) {
                unsigned bits = 0;
                for (int b = 0; b < 8; b++) bits |= (unsigned)(z[x + b * 2] > S.pond_iw) << b;
                *o++ = (uint8_t)bits;
            }
        }
        meter_lap(M_AFTER);
        if (S.f->mist > 0) draw_mist(k, tx0, ty0, tw, th);
        if (S.f->glow != NULL) draw_glow(k, S.f->glow, tx0, ty0, tw, th);
        if (S.f->glow != NULL && S.f->haze > 0) shimmer(k, S.f->glow, S.f->haze, tx0, ty0, tw, th);
        draw_sparks(k, tx0, ty0, tw, th);
        meter_lap(M_SPARKS);
        if (S.f->bloom > 0) gather(k, tx0, ty0, tw, th);
        if (S.bloom_any) copy_glow(k, tx0, ty0, tw, th);
        else
            for (int y = 0; y < th; y++) memcpy(S.fb + (ty0 + y) * S.w + tx0, k->colour + y * TILE_W, (size_t)tw * 2);
        meter_lap(M_COPY);
    }
}

// ----------------------------------------------------------------- the pond

static int16_t shore[DEMO_W];
static int     shore_y0;

static void find_shore(void) {
    static int16_t top[DEMO_W];
    shore_y0 = S.h;
    for (int x = 0; x < S.w; x++) {
        top[x] = -1;
        for (int ty = 0; ty < TILES_Y && top[x] < 0; ty++) {
            const uint8_t t = S.top[ty * TILES_X + x / TILE_W][x % TILE_W];
            if (t != 255) top[x] = (int16_t)(ty * TILE_H + t);
        }
        if (top[x] >= 0 && top[x] < shore_y0) shore_y0 = top[x];
    }
    // a post or a reed before the shore hides it: the highest of the neighbours
    for (int x = 0; x < S.w; x++) {
        int best = S.h;
        for (int i = x - 9 < 0 ? 0 : x - 9; i <= x + 9 && i < S.w; i++)
            if (top[i] >= 0 && top[i] < best) best = top[i];
        shore[x] = (int16_t)best;
    }
}

// The rings in one row of the pond, for every 4th pixel from xa to xb: how
// high the water stands (of 64). The row is a straight line over the water
#define RING_WIDE 0.26f  // metres, to either side
static HOT bool rings(int8_t* up, int y, int xa, int xb) {
    const stage_cam_t* cam   = &S.f->cam;
    const float        slope = climbs(y + 0.5f), one = 1.0f / (cam->focal * HALF_W), v = (HALF_H - y - 0.5f) * one;
    if (slope > -0.02f) return false;
    const float z  = (S.f->set->pond[1] - cam->pos[1]) / slope;
    const float dx = z * S.R[0][0] * one, dz = z * S.R[0][2] * one;  // a pixel to the right
    const float px = cam->pos[0] + z * (S.R[2][0] + v * S.R[1][0]) + dx * (0.5f - HALF_W), pz = cam->pos[2] + z * (S.R[2][2] + v * S.R[1][2]) + dz * (0.5f - HALF_W);
    const float dd = dx * dx + dz * dz;
    bool        any = false;
    for (int i = 0; i < S.f->nrings; i++) {
        const stage_ring_t* g  = &S.f->ring[i];
        const float         ox = px - g->x, oz = pz - g->z, far = g->r + RING_WIDE;
        const float         m = -(ox * dx + oz * dz) / dd, in = far * far - (ox * ox + oz * oz) + m * m * dd;  // the nearest pixel, and how far to each side
        if (in <= 0) continue;
        const float half = sqrtf(in / dd);
        const int   a = (int)maxf(m - half, xa) & ~3, b = (int)minf(m + half + 1, xb);
        for (int x = a; x < b; x += 4) {
            const float wx = ox + dx * x, wz = oz + dz * x, e = (sqrtf(wx * wx + wz * wz) - g->r) * (1 / RING_WIDE);
            if (e <= -1 || e >= 1) continue;
            if (!any) memset(up, 0, DEMO_W / 4), any = true;
            up[x >> 2] = (int8_t)(up[x >> 2] + (int)(g->high * (1 - e * e) * wave_table[(int)(e * 192 + 64) & 255] * 0.25f));  // a crest and a trough before and behind it
        }
    }
    return any;
}

// Each column mirrors what stands above its far shore, moved by ripples,
// darker, with a little of the water's own blue
static HOT void mirror(int xa, int xb) {
    const float    t    = S.f->set->t;
    uint32_t       last = 0x0882;  // the night sky, where nothing is known
    uint16_t       line[DEMO_W / 2];
    const uint32_t own  = (uint32_t)(S.f->still * 3 + 0.5f);
    for (int y = shore_y0; y < S.h; y++) {
        uint16_t*   out  = S.fb + y * S.w;
        const float near = (float)(y - shore_y0 + 4) / (float)(S.h - shore_y0 + 4);  // 0 far, 1 at our feet
        // the ripples: rows of waves, closer together far away
        const float ph   = 5.0f / (near + 0.05f);
        const float wave = sinf(ph * 2.1f + t * 2.3f) + 0.6f * sinf(ph * 3.7f - t * 1.7f);
        const int   dy   = (int)(wave * (0.6f + 3.5f * near));
        const int   amp  = (int)((0.4f + 3.0f * near) * 516);  // of 127 to 16.16
        const uint32_t k = (uint32_t)((float)(8 * (225 - (int)(70.0f * near)) / 64) * (1 - S.f->still));  // of 32: looking down into it, it mirrors less
        uint32_t    a = (uint32_t)(int32_t)((ph * 1.3f + t * 1.9f) * (65536 * 256 / 6.2831853f)) + (uint32_t)xa * 133506u;
        // the mist that lies on the water
        const float    slope = S.f->mist > 0 ? climbs(y + 0.5f) : 0;
        const uint32_t veil  = slope < -0.01f ? (uint32_t)(32 * mist_to(S.f->cam.pos[1], slope, minf((S.f->set->pond[1] - S.f->cam.pos[1]) / slope, 40)) + 0.5f) : 0;
        int8_t     up[DEMO_W / 4];
        const bool ring = S.f->nrings > 0 && rings(up, y, xa, xb);
        const int  bend = (int)((2 + 12 * near) * 8);
        memcpy(line, out + xa, (size_t)(xb - xa) * 2);
        for (int x = xa; x < xb; x++, a += 133506u) {  // 0.05 a pixel
            if (line[x - xa] != WATER_KEY) continue;
            const int edge_y = shore[x];
            int       sy = 2 * edge_y - 1 - y + dy, sx = x + ((amp * wave_table[(a >> 16) & 255] + 32768) >> 16);
            const int crest = ring ? up[x >> 2] : 0;
            sy += crest * bend / 128;
            sy = sy > edge_y - 1 ? edge_y - 1 : sy;
            sy = sy < 0 ? 0 : sy;
            sx = sx < 0 ? 0 : sx >= S.w ? S.w - 1 : sx;
            uint32_t c = S.fb[sy * S.w + sx];
            if (c == WATER_KEY || (S.near[sy >> 1][sx >> 4] >> ((sx >> 1) & 7) & 1)) c = last;
            last             = c;
            const uint32_t dim = crest < 0 ? k * (uint32_t)(48 + crest) / 48 : k;  // and the troughs are dark
            const uint32_t s   = (((c | c << 16) & 0x07E0F81Fu) * dim >> 5 & 0x07E0F81Fu);
            const uint32_t lit = crest > 0 ? (uint32_t)crest * 5 >> 3 : 0;  // the crest catches the sky
            out[x]             = add565((s | s >> 16) & 0xFFFF, lit >> 2, 1 + own * 2 + lit, 1 + own + (lit * 5 >> 3));
            if (veil) out[x] = mix565(out[x], S.mist_c, veil);
        }
    }
}

// --------------------------------------------------------------- the picture

static void phase_setup_1(void) {
    meter_lap(M_NONE);
    const uint64_t t0 = now();
    if (S.f->mist > 0) mist_table(S.h / MIST_ROWS / 2, S.h / MIST_ROWS);
    core_setup(&S.core[1]);
    S.core[1].us = (uint32_t)(now() - t0);
}
static void phase_tiles_1(void) {
    meter_lap(M_NONE);
    const uint64_t t0 = now();
    draw_tiles(&S.core[1]);
    S.core[1].us += (uint32_t)(now() - t0);
}
static void phase_mirror_1(void) {
    meter_lap(M_NONE);
    mirror(S.w / 2, S.w);
    meter_lap(M_MIRROR);
}

static float sort_key[MAX_ITEMS];

static void lights(float ka, float kb, float dark) {  // in the dots: steps finer than 1/16
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < TILE_W + 4; x++) {
            dots_t*     q = &S.dots[y][x];
            const float d = q->dk / 64.0f;
            const int   b = (int)minf(kb * 16 + d, 22), s = (int)minf(kb * 16 * (1 - dark) + d, 22);
            q->kb = (uint8_t)b, q->dark = (uint8_t)s;
            q->ka = (uint8_t)minf(ka * 16 + d, 30 - b);
        }
}

void stage_draw(uint16_t* fb, const stage_frame_t* f) {
    if (!S.ready) return;
    S.fb = fb, S.f = f;
    S.w = f->w > 0 && f->w < DEMO_W ? f->w : DEMO_W, S.h = f->h > 0 && f->h < DEMO_H ? f->h : DEMO_H;
    if (S.w != S.bloom_w) S.bloom_any = false;  // made for another size
    S.half_w = S.w / 2.0f, S.half_h = S.h / 2.0f;
    if (f->mist > 0) {
        const float* m = f->mist_rgb;
        S.mist_c       = (uint16_t)((int)(m[0] * 31) << 11 | (int)(m[1] * 63) << 5 | (int)(m[2] * 31));
        for (int x = 0; x < S.w / 8; x++) {  // slow swells, that stay where they are when the camera turns
            const float a = f->cam.yaw + (x * 8 - S.half_w) / (f->cam.focal * HALF_W), t = f->set->t;
            S.mist_top[x] = (int8_t)lrintf(7 * sinf(a * 5 + t * 0.35f) + 3 * sinf(a * 9 - t * 0.5f));
        }
    }
    const float sy = sinf(f->cam.yaw), cy = cosf(f->cam.yaw), sp = sinf(f->cam.pitch), cp = cosf(f->cam.pitch);
    const float R[3][3] = {{cy, 0, -sy}, {-sp * sy, cp, -sp * cy}, {cp * sy, sp, cp * cy}};
    memcpy(S.R, R, sizeof(R));
    const float px = f->cam.focal * HALF_W * 16;
    for (int j = 0; j < 3; j++) S.P[0][j] = R[0][j] * px, S.P[1][j] = -R[1][j] * px, S.P[2][j] = R[2][j];
    S.kx = 1.0f / f->cam.focal, S.ky = HALF_H / HALF_W / f->cam.focal;
    S.nx = sqrtf(1 + S.kx * S.kx), S.ny = sqrtf(1 + S.ky * S.ky);
    const float* sun = f->light.sun;
    S.most_night     = minf((f->light.ambient + sqrtf(sun[0] * sun[0] + sun[1] * sun[1] + sun[2] * sun[2])) * 4096.0f + 64, 28.0f * 256);
    S.most_fire      = 29.0f * 256 - S.most_night;
    lights(f->set->ka[0], f->set->kb[0], f->set->shadow);

    for (int i = 0; i < f->set->ntex && i < ACTOR_TEX; i++) take_texture(i, &f->set->tex[i]);
    const uint32_t* dress = S.actor_px[f->light.mood];
    if (dress == NULL) dress = S.actor_px[0];
    if (dress == NULL) return;
    tex_t* at = &S.tex[ACTOR_TEX];
    at->px[0] = dress, at->px[1] = dress + TEX_W * TEX_H, at->px[2] = dress + TEX_W * TEX_H * 5 / 4;
    at->h = TEX_H, at->shift = 9, at->first = 0, at->levels = TEX_LEVELS;

    int   n = 0;
    float z;
    for (int i = 0; i < f->nactors && n < MAX_ITEMS; i++) {
        const stage_actor_t* a = f->actors[i];
        const float          dx = a->pos[0] - f->cam.pos[0], dz = a->pos[2] - f->cam.pos[2];
        sort_key[i] = dx * dx + dz * dz, S.item[n++] = i;
    }
    for (int i = 0; i < f->set->nchunks && n < MAX_ITEMS; i++) {
        const stage_chunk_t* c = &f->set->chunks[i];
        if (c->mode != STAGE_SKY && !in_sight(c->sphere, c->sphere[3], &z)) continue;
        const float dx = c->sphere[0] - f->cam.pos[0], dz = c->sphere[2] - f->cam.pos[2];
        sort_key[f->nactors + i] = dx * dx + dz * dz + (c->mode == STAGE_OPAQUE ? 0.0f : c->mode * 1e5f + 1e5f);
        S.item[n++]              = f->nactors + i;
    }
    for (int i = 0; i * CARDS_ITEM < f->set->ncards && n < MAX_ITEMS; i++) {
        sort_key[f->nactors + f->set->nchunks + i] = 4e4f;  // after what stands, before the ground
        S.item[n++]                                = f->nactors + f->set->nchunks + i;
    }
    for (int i = 1; i < n; i++) {
        const int   it = S.item[i];
        const float d  = sort_key[it];
        int         j  = i;
        for (; j > 0 && sort_key[S.item[j - 1]] > d; j--) S.item[j] = S.item[j - 1];
        S.item[j] = it;
    }
    // first of all what takes long: the flames and the sparks
    int jobs = 0, job[2];
    if (f->sparks != NULL) job[jobs++] = SPARKS_ITEM;
    if (f->glow != NULL && f->flame != NULL) {
        const float mid[3] = {f->glow->pos[0], f->glow->pos[1] + f->glow->size[1] * 0.5f, f->glow->pos[2]};
        if (in_sight(mid, f->glow->size[0] + f->glow->size[1] * 0.5f, &z)) job[jobs++] = FLAME_ITEM;
    }
    memmove(S.item + jobs, S.item, (size_t)n * sizeof(int));
    memcpy(S.item, job, (size_t)jobs * sizeof(int));
    S.nitems = n + jobs, S.next_item = 0;
    nsparks = 0;
    for (int c = 0; c < CORES; c++) {
        core_t* k = &S.core[c];
        k->ntris = k->nrefs = k->nshades = 0;
        k->pixels = k->triangles = 0;
        memset(k->count, 0, sizeof(k->count));
        memset(&k->st, 0, sizeof(k->st));
    }
    S.water = 0;
    float pond[3];
    to_camera(f->set->pond, pond);
    S.pond_iw = (int32_t)(DEPTH * (pond[2] > NEAR_Z ? 1.0f / pond[2] : 0.4f));

    meter_lap(M_SORT);
    uint64_t t0 = now();
    if (S.start) S.start(phase_setup_1);
    if (f->mist > 0) mist_table(0, S.h / MIST_ROWS / 2);
    core_setup(&S.core[0]);
    S.core[0].us = (uint32_t)(now() - t0);
    if (S.start) S.join();
    else phase_setup_1();

    meter_lap(M_NONE);
    S.next_tile = 0;
    t0          = now();
    if (S.start) S.start(phase_tiles_1);
    draw_tiles(&S.core[0]);
    S.core[0].us += (uint32_t)(now() - t0);
    if (S.start) S.join();
    else phase_tiles_1();

    meter_lap(M_NONE);
    t0 = now();
    if (S.water) {
        find_shore();
        if (S.start) S.start(phase_mirror_1);
        mirror(0, S.w / 2);
        meter_lap(M_MIRROR);
        if (S.start) S.join();
        else phase_mirror_1();
    }
    S.mirror_us = (uint32_t)(now() - t0);
    t0          = now();
    // for the next picture; none after a change of size
    S.bloom_any = f->bloom > 0 && blur(S.w / 8, S.h / 8, f->bloom);
    S.bloom_w   = S.w;
    S.bloom_us = (uint32_t)(now() - t0);
}
