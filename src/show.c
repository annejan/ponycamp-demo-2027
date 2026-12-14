// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The invitation: a desert camp at sunset that turns to night. Ponies trot
// in the corral, the campfire lights, the text says when.

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "demo.h"
#include "overlay.h"
#include "proc.h"
#include "render.h"
#include "text.h"

#define PI     3.14159265f
#define LENGTH 60000u  // ms, then it loops

static const demo_scene_t* scene;
static render_obj_t        objs[RENDER_MAX_OBJECTS];
static int                 nobj;

static const demo_mesh_t *m_ground, *m_mesa[3], *m_tent[3], *m_tipi, *m_poles, *m_log, *m_stone, *m_coals,
    *m_cactus, *m_corral, *m_hay, *m_tumble, *m_sign, *m_pony, *m_caravan;

static uint64_t (*clock_us)(void);
static demo_stages_t stages;

void demo_set_clock(uint64_t (*now_us)(void)) {
    clock_us = now_us;
    render_set_clock(now_us);
}

demo_stages_t demo_stages(void) {
    return stages;
}

static uint64_t now(void) {
    return clock_us ? clock_us() : 0;
}

uint32_t demo_length_ms(void) {
    return LENGTH;
}

static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : v > hi ? hi : v;
}
static void overlay_init(void);

static float smooth(float e0, float e1, float x) {
    const float t = clampf((x - e0) / (e1 - e0), 0, 1);
    return t * t * (3 - 2 * t);
}
static float mixf(float a, float b, float t) {
    return a + (b - a) * t;
}

// ---------------------------------------------------------------- objects

static int32_t metres(float m) {
    return (int32_t)lroundf(m * 512.0f);
}
static int32_t turns(float degrees) {
    return (int32_t)lroundf(degrees * 512.0f / 360.0f);
}

static render_obj_t* add(const demo_mesh_t* m, float x, float y, float z, float yaw, float scale) {
    if (m == NULL || nobj >= RENDER_MAX_OBJECTS) {
        static render_obj_t spare;
        return &spare;
    }
    render_obj_t* o = &objs[nobj++];
    memset(o, 0, sizeof(*o));
    o->mesh   = m;
    o->pos[0] = metres(x);
    o->pos[1] = metres(y);
    o->pos[2] = metres(z);
    o->rot[1] = turns(yaw);
    o->scale  = (int32_t)lroundf(scale * 512.0f);
    return o;
}

// The scale that makes a converted mesh `height` metres tall
static float fit_height(const demo_mesh_t* m, float height) {
    return m ? height / (m->size[1] / 512.0f) : 1.0f;
}
static float fit_length(const demo_mesh_t* m, float length) {
    if (m == NULL) return 1.0f;
    const int32_t l = m->size[0] > m->size[2] ? m->size[0] : m->size[2];
    return length / (l / 512.0f);
}

int demo_init(demo_scene_t* s) {
    scene = s;
    overlay_init();
    if (proc_build(s) != 0) return -1;
    m_ground   = demo_find_mesh(s, "ground");
    m_mesa[0]  = demo_find_mesh(s, "mesa1");
    m_mesa[1]  = demo_find_mesh(s, "mesa2");
    m_mesa[2]  = demo_find_mesh(s, "mesa3");
    m_tent[0]  = demo_find_mesh(s, "tent_white");
    m_tent[1]  = demo_find_mesh(s, "tent_orange");
    m_tent[2]  = demo_find_mesh(s, "tent_stripes");
    m_tipi     = demo_find_mesh(s, "tipi");
    m_poles    = demo_find_mesh(s, "tipi_poles");
    m_log      = demo_find_mesh(s, "log");
    m_stone    = demo_find_mesh(s, "stone");
    m_coals    = demo_find_mesh(s, "coals");
    m_cactus   = demo_find_mesh(s, "cactus");
    m_corral   = demo_find_mesh(s, "corral");
    m_hay      = demo_find_mesh(s, "hay");
    m_tumble   = demo_find_mesh(s, "tumbleweed");
    m_sign     = demo_find_mesh(s, "sign");
    m_pony     = demo_find_mesh(s, "paard");
    m_caravan  = demo_find_mesh(s, "caravan");
    return 0;
}

// ---------------------------------------------------------------- camera

typedef struct {
    float t;  // seconds
    float pos[3], at[3];
} key_t;

static const key_t keys[] = {
    {0, {0, 1.4f, -14}, {0, 2.6f, 20}},      // the sunset over the mesas
    {8, {-1.5f, 1.6f, -9}, {0, 1.2f, 3}},    // the camp
    {16, {-7.5f, 1.8f, -5.5f}, {-4, 0.9f, 2.5f}},  // caravan and tents
    {24, {-3, 2.0f, -3.5f}, {0, 0.4f, 0}},   // the fire
    {32, {2.5f, 1.3f, -3.5f}, {5.5f, 0.7f, 1.5f}},  // the ponies
    {40, {9.5f, 2.6f, -3}, {4, 0.8f, 2}},
    {48, {4, 3.2f, -9}, {0, 1, 2}},
    {56, {0, 1.6f, -12}, {0, 1.8f, 6}},
    {60, {0, 1.4f, -14}, {0, 2.6f, 20}},
};
#define NKEYS ((int)(sizeof(keys) / sizeof(keys[0])))

static float catmull(float p0, float p1, float p2, float p3, float t) {
    return 0.5f * ((2 * p1) + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t * t +
                   (-p0 + 3 * p1 - 3 * p2 + p3) * t * t * t);
}

static void camera_at(float t, float pos[3], float at[3]) {
    int k = 0;
    while (k < NKEYS - 2 && t >= keys[k + 1].t) k++;
    const float u  = clampf((t - keys[k].t) / (keys[k + 1].t - keys[k].t), 0, 1);
    const int   k0 = k > 0 ? k - 1 : k, k3 = k + 2 < NKEYS ? k + 2 : k + 1;
    for (int i = 0; i < 3; i++) {
        pos[i] = catmull(keys[k0].pos[i], keys[k].pos[i], keys[k + 1].pos[i], keys[k3].pos[i], u);
        at[i]  = catmull(keys[k0].at[i], keys[k].at[i], keys[k + 1].at[i], keys[k3].at[i], u);
    }
}

// ---------------------------------------------------------------- sky

typedef struct {
    float x, y, z;
    uint8_t b;
} star_t;
static star_t stars[260];

static void stars_init(void) {
    uint32_t h = 12345;
    for (unsigned i = 0; i < sizeof(stars) / sizeof(stars[0]); i++) {
        h                = h * 1664525u + 1013904223u;
        const float a    = (h >> 8) / 16777216.0f * 2 * PI;
        h                = h * 1664525u + 1013904223u;
        const float e    = asinf((h >> 8) / 16777216.0f * 0.95f + 0.04f);
        h                = h * 1664525u + 1013904223u;
        stars[i].x       = cosf(e) * sinf(a);
        stars[i].y       = sinf(e);
        stars[i].z       = cosf(e) * cosf(a);
        stars[i].b       = (uint8_t)(80 + (h >> 25));
    }
}

static uint16_t rgbf(float r, float g, float b) {
    r = clampf(r, 0, 1), g = clampf(g, 0, 1), b = clampf(b, 0, 1);
    return (uint16_t)((uint16_t)(r * 31 + 0.5f) << 11 | (uint16_t)(g * 63 + 0.5f) << 5 | (uint16_t)(b * 31 + 0.5f));
}

// The sky: a gradient from the horizon up, the sun, the stars
// The sky is worked out here once a frame and painted by both halves of the
// renderer at the same time (render_set_background), each over its columns.
#define SKY_GLOW (DEMO_H / 6)
#define SKY_SUN  (DEMO_H * 13 / 240)
static struct {
    uint32_t row_pair[DEMO_H];  // two dithered pixels of each row
    int      rows;              // rows to paint: below them the ground covers everything
    struct {
        int16_t  x, y;
        uint16_t c;
    } star[sizeof(stars) / sizeof(stars[0])];
    int      nstar;
    int      sun_x, sun_y, sun_on;
    uint16_t glow_k[SKY_GLOW * SKY_GLOW + 1];  // 0..256 for each squared distance, fade included
    uint8_t  glow_core[SKY_GLOW * SKY_GLOW + 1];
} sky;

static void sky_paint(uint16_t* buf, int stride, int x0, int y0, int w, int h) {
    const int rows = sky.rows < y0 + h ? sky.rows : y0 + h;
    for (int y = y0; y < rows; y++) {
        const uint32_t pair = sky.row_pair[y];
        uint16_t*      row  = buf + (y - y0) * stride;
        // x0 is even (tiles are): the pair's first pixel goes to even columns
        uint32_t* row32 = (uint32_t*)row;
        for (int x = 0; x < w / 2; x++) row32[x] = pair;
        if (w & 1) row[w - 1] = (uint16_t)pair;
    }
#ifdef SKY_HOLE_TEST  // rows the ground must cover: magenta, to find holes
    for (int y = rows > y0 ? rows : y0; y < y0 + h; y++)
        for (int x = 0; x < w; x++) buf[(y - y0) * stride + x] = 0xF81F;
#endif
    for (int i = 0; i < sky.nstar; i++) {
        const int sx = sky.star[i].x - x0, sy = sky.star[i].y - y0;
        if (sx >= 0 && sx < w && sy >= 0 && sy < h && sky.star[i].y < rows) buf[sy * stride + sx] = sky.star[i].c;
    }
    if (!sky.sun_on) return;
    // core: (1, 0.85, 0.55), glow: (1, 0.6, 0.3), in RGB565 steps
    static const int core[3] = {31, 54, 17}, glow[3] = {31, 38, 9};
    for (int dy = -SKY_GLOW; dy <= SKY_GLOW; dy++) {
        const int py = sky.sun_y + dy;
        if (py < y0 || py >= rows) continue;
        for (int dx = -SKY_GLOW; dx <= SKY_GLOW; dx++) {
            const int px = sky.sun_x + dx;
            const int d2 = dx * dx + dy * dy;
            if (px < x0 || px >= x0 + w || d2 > SKY_GLOW * SKY_GLOW) continue;
            const int  k  = sky.glow_k[d2];
            const int* to = sky.glow_core[d2] ? core : glow;
            uint16_t*  o  = buf + (py - y0) * stride + (px - x0);
            const int  r = *o >> 11, g = (*o >> 5) & 63, b = *o & 31;
            *o = (uint16_t)((r + ((to[0] - r) * k >> 8)) << 11 | (g + ((to[1] - g) * k >> 8)) << 5 |
                            (b + ((to[2] - b) * k >> 8)));
        }
    }
}

// Distance from (x, z) along (dx, dz) to the edge of the ground's square
static float ground_edge(float x, float z, float dx, float dz) {
    const float h = 32.0f, z0 = 10.0f;  // proc.c GROUND_SIZE / 2, GROUND_Z
    float       d = 1e9f;
    if (dx > 1e-4f) d = fminf(d, (h - x) / dx);
    if (dx < -1e-4f) d = fminf(d, (-h - x) / dx);
    if (dz > 1e-4f) d = fminf(d, (z0 + h - z) / dz);
    if (dz < -1e-4f) d = fminf(d, (z0 - h - z) / dz);
    return d;
}

static void draw_sky(uint16_t* fb, float t, const float cam[3], const float sun_dir[3], float night, float yaw,
                     float pitch) {
    (void)fb;
    // The horizon's row, and how far below it the far edge of the ground can
    // lie (seen from the camera's height): the ground covers the rest. The
    // view is 90 degrees wide: the edge is looked for straight ahead and at
    // both sides.
    {
        const int horizon = DEMO_H / 2 + (int)(tanf(pitch) * (DEMO_W / 2));
        float     dmin    = 1e9f;
        for (int k = -1; k <= 1; k++) {
            const float a = yaw + k * (PI / 4);
            dmin          = fminf(dmin, ground_edge(cam[0], cam[2], -sinf(a), cosf(a)) * (k ? 0.7071f : 1.0f));
        }
        const int below = (int)((cam[1] + 0.5f) / fmaxf(dmin, 1.0f) * (DEMO_W / 2) * 1.5f) + 6;
        sky.rows        = horizon + below;
        if (sky.rows > DEMO_H) sky.rows = DEMO_H;
        if (sky.rows < 0) sky.rows = 0;
    }
    // The horizon's screen row: a point far ahead at the camera's height
    float ahead[3] = {cam[0] + sun_dir[0] * 0, cam[1], cam[2] + 40};
    int   hx, hy = DEMO_H / 2;
    int32_t depth;
    (void)hx;
    {
        // ahead of the camera, whichever way it looks: try four directions
        static const float dirs[4][2] = {{0, 1}, {1, 0}, {0, -1}, {-1, 0}};
        for (int i = 0; i < 4; i++) {
            ahead[0] = cam[0] + dirs[i][0] * 40;
            ahead[2] = cam[2] + dirs[i][1] * 40;
            ahead[1] = proc_ground_height(0, 40) * 0;
            if (render_project(ahead, &hx, &hy, &depth)) break;
        }
    }
    // Colours: horizon and zenith, from sunset to night
    const float hr = mixf(1.00f, 0.10f, night), hg = mixf(0.55f, 0.08f, night), hb = mixf(0.25f, 0.20f, night);
    const float mr = mixf(0.85f, 0.05f, night), mg = mixf(0.35f, 0.05f, night), mb = mixf(0.40f, 0.16f, night);
    const float zr = mixf(0.25f, 0.01f, night), zg = mixf(0.22f, 0.02f, night), zb = mixf(0.55f, 0.08f, night);
    for (int y = 0; y < DEMO_H; y++) {
        const float u = clampf((hy - y) / (DEMO_H * 2.0f / 3.0f), 0, 1);  // 0 at the horizon, 1 high up
        float       r, g, b;
        if (u < 0.3f) {
            const float k = u / 0.3f;
            r = mixf(hr, mr, k), g = mixf(hg, mg, k), b = mixf(hb, mb, k);
        } else {
            const float k = (u - 0.3f) / 0.7f;
            r = mixf(mr, zr, k), g = mixf(mg, zg, k), b = mixf(mb, zb, k);
        }
        // a little dither between the two nearest RGB565 values
        const uint32_t c0 = rgbf(r, g, b);
        const uint32_t c1 = rgbf(r + 0.5f / 31, g + 0.5f / 63, b + 0.5f / 31);
        sky.row_pair[y]   = (y & 1) ? (c1 | c0 << 16) : (c0 | c1 << 16);  // little endian: x even first
    }
    // Stars
    sky.nstar          = 0;
    const float star_k = smooth(0.45f, 0.9f, night);
    if (star_k > 0) {
        for (unsigned i = 0; i < sizeof(stars) / sizeof(stars[0]); i++) {
            const float p[3] = {cam[0] + stars[i].x * 28, cam[1] + stars[i].y * 28, cam[2] + stars[i].z * 28};
            int         sx, sy;
            if (!render_project(p, &sx, &sy, &depth) || sx < 0 || sx >= DEMO_W || sy < 0 || sy >= DEMO_H) continue;
            const float tw = 0.75f + 0.25f * sinf(t * 3.0f + i * 1.7f);
            const float v  = stars[i].b / 255.0f * star_k * tw;
            sky.star[sky.nstar].x   = (int16_t)sx;
            sky.star[sky.nstar].y   = (int16_t)sy;
            sky.star[sky.nstar++].c = rgbf(v, v, v * 0.9f + 0.1f * star_k);
        }
    }
    // The sun: a disc with a glow, low over the mesas
    const float sp[3] = {cam[0] + sun_dir[0] * 28, cam[1] + sun_dir[1] * 28, cam[2] + sun_dir[2] * 28};
    sky.sun_on        = night < 0.95f && render_project(sp, &sky.sun_x, &sky.sun_y, &depth);
    if (sky.sun_on) {
        static float glow_shape[SKY_GLOW * SKY_GLOW + 1];
        static int   ready;
        if (!ready) {
            for (int d2 = 0; d2 <= SKY_GLOW * SKY_GLOW; d2++) {
                sky.glow_core[d2] = d2 <= SKY_SUN * SKY_SUN;
                glow_shape[d2]    = sky.glow_core[d2] ? 1.0f : 0.35f * (1.0f - sqrtf((float)d2) / SKY_GLOW);
            }
            ready = 1;
        }
        const float fade = 1.0f - night;
        for (int d2 = 0; d2 <= SKY_GLOW * SKY_GLOW; d2++) sky.glow_k[d2] = (uint16_t)(glow_shape[d2] * fade * 256);
    }
}

// ---------------------------------------------------------------- fire

#define FLAMES 36
#define EMBERS 48
#define BULBS  64
#define SPARKS 300
static render_particle_t parts[FLAMES + EMBERS + BULBS + SPARKS];

static float frand(uint32_t i, uint32_t salt) {
    uint32_t h = i * 2654435761u ^ salt * 2246822519u;
    h          = (h ^ (h >> 15)) * 2246822519u;
    return ((h ^ (h >> 13)) & 0xFFFF) / 65535.0f;
}

static int fire_particles(float t, float strength) {
    int n = 0;
    if (strength <= 0) return 0;
    for (int i = 0; i < FLAMES; i++) {
        const float life = 0.7f + 0.4f * frand(i, 1);
        const float age  = fmodf(t + frand(i, 2) * life, life) / life;  // 0..1
        const float a    = frand(i, 3) * 2 * PI;
        const float r    = 0.22f * frand(i, 4) * (1 - age);
        render_particle_t* p = &parts[n++];
        p->pos[0]            = cosf(a) * r + 0.05f * sinf(t * 9 + i);
        p->pos[1]            = 0.1f + age * (0.9f + 0.3f * frand(i, 5)) * strength;
        p->pos[2]            = sinf(a) * r;
        p->size              = (0.16f + 0.08f * frand(i, 6)) * (1.1f - age);
        // yellow, then orange, then red
        p->colour   = age < 0.3f ? rgbf(1.0f, 0.85f, 0.35f) : age < 0.6f ? rgbf(1.0f, 0.5f, 0.1f) : rgbf(0.8f, 0.15f, 0.05f);
        p->strength = (uint8_t)(clampf(strength * (1.0f - age) * 1.3f, 0, 1) * 200);
    }
    for (int i = 0; i < EMBERS; i++) {
        const float life     = 2.0f + 1.5f * frand(i, 11);
        const float age      = fmodf(t + frand(i, 12) * life, life) / life;
        render_particle_t* p = &parts[n++];
        p->pos[0]            = (frand(i, 13) - 0.5f) * 0.4f + sinf(t * 1.3f + i) * 0.3f * age;
        p->pos[1]            = 0.3f + age * (2.5f + frand(i, 14) * 1.5f);
        p->pos[2]            = (frand(i, 15) - 0.5f) * 0.4f + cosf(t * 1.1f + i) * 0.3f * age;
        p->size              = 0.025f;
        p->colour            = rgbf(1.0f, 0.45f + 0.3f * frand(i, 16), 0.1f);
        p->strength          = (uint8_t)(clampf(strength * (1.0f - age), 0, 1) * 255);
    }
    return n;
}

// ---------------------------------------------------------------- party
// The music (tools/make_party.py) is 128 beats a minute: 32 bars of 1.875 s.
// The kick plays from 7.5 to 30 s and from the drop at 37.5 s to the end.

#define BPM 128.0f

static float kick_pulse(float t) {
    if (!((t >= 7.5f && t < 30.0f) || t >= 37.5f)) return 0.0f;
    const float b = t * (BPM / 60.0f);
    return expf(-(b - floorf(b)) * 5.0f);
}

static float beat_count(float t) {
    return floorf(t * (BPM / 60.0f));
}

// Party colours, RGB 0..1
static const float palette[6][3] = {
    {1.0f, 0.15f, 0.55f}, {0.2f, 0.85f, 1.0f}, {1.0f, 0.85f, 0.1f},
    {0.45f, 1.0f, 0.3f},  {0.7f, 0.3f, 1.0f},  {1.0f, 0.45f, 0.1f},
};

// Festoon lights over the camp: from the caravan to the tipi, over the
// tents and the fire to the corral. Each span sags between its ends.
static const float anchors[][3] = {
    {-6.6f, 2.3f, 1.0f}, {-5.8f, 3.4f, 4.8f}, {-3.2f, 2.0f, 2.6f}, {-1.0f, 2.2f, 4.1f},
    {1.8f, 2.2f, 4.6f},  {0.0f, 3.0f, -0.6f}, {3.0f, 2.0f, -1.9f}, {4.6f, 1.6f, -0.9f},
};
#define ANCHORS ((int)(sizeof(anchors) / sizeof(anchors[0])))

static int festoon(render_particle_t* out, float t) {
    const float on = smooth(7.0f, 9.0f, t);
    if (on <= 0.0f) return 0;
    const int   per   = BULBS / (ANCHORS - 1);
    const float kick  = kick_pulse(t);
    const int   beat  = (int)beat_count(t);
    const int   drop  = t >= 37.5f;
    int         n     = 0;
    for (int s = 0; s < ANCHORS - 1; s++) {
        const float* a = anchors[s];
        const float* b = anchors[s + 1];
        for (int i = 0; i < per; i++) {
            const float u = (i + 0.5f) / per;
            render_particle_t* p = &out[n];
            p->pos[0] = mixf(a[0], b[0], u);
            p->pos[1] = mixf(a[1], b[1], u) - 0.45f * 4.0f * u * (1.0f - u);
            p->pos[2] = mixf(a[2], b[2], u);
            p->size   = 0.07f;
            // the colours walk along the line on every beat; in the drop
            // every other bulb flashes with the kick
            const float* c = palette[(n + beat) % 6];
            p->colour      = rgbf(c[0], c[1], c[2]);
            float k        = 0.55f + 0.45f * kick;
            if (drop && ((n + beat) & 1)) k = 0.25f + 0.75f * kick;
            p->strength = (uint8_t)(clampf(on * k, 0, 1) * 255);
            n++;
        }
    }
    return n;
}

// Fireworks: a burst at the drop, then one each bar, then a finale
typedef struct {
    float t, x, y, z;
    int   colour;
} burst_t;

static const burst_t bursts[] = {
    {37.45f, -6, 8.5f, 18, 0},  {37.6f, -1, 10.0f, 20, 1},  {37.8f, -10, 7.5f, 16, 2},  {39.4f, -3, 9.0f, 17, 3},
    {41.3f, -8, 9.5f, 19, 4},   {43.1f, 1, 8.0f, 18, 5},   {45.0f, -5, 9.5f, 20, 0},   {46.9f, -11, 8.5f, 17, 1},
    {48.75f, -2, 9.5f, 18, 2},  {50.6f, -7, 8.0f, 19, 3},  {52.5f, -4, 9.5f, 18, 4},   {52.7f, 0, 8.5f, 17, 1},
    {53.4f, -9, 10.0f, 19, 0}, {54.4f, -2, 7.5f, 16, 2},  {55.3f, 2, 9.5f, 20, 5},    {56.25f, -6, 9.0f, 18, 3},
    {56.6f, -1, 10.5f, 19, 4},   {57.2f, -10, 8.5f, 17, 0},  {58.1f, -4, 9.5f, 18, 1},
};
#define BURSTS   ((int)(sizeof(bursts) / sizeof(bursts[0])))
#define PER_BURST 60
#define CLIMB    0.7f  // seconds from the ground to the burst
#define FADE     1.8f

static float fw_flash[3];  // light the sky's bursts throw on the camp

static int fireworks(render_particle_t* out, float t) {
    int n = 0;
    fw_flash[0] = fw_flash[1] = fw_flash[2] = 0.0f;
    for (int b = 0; b < BURSTS && n < SPARKS; b++) {
        const burst_t* f   = &bursts[b];
        const float    age = t - f->t;
        const float*   c   = palette[f->colour];
        if (age < -CLIMB || age > FADE) continue;
        if (age < 0.0f) {  // the rocket climbs with a short trail
            const float u = 1.0f + age / CLIMB;
            for (int i = 0; i < 4 && n < SPARKS; i++) {
                const float v = fmaxf(0.0f, u - i * 0.04f);
                render_particle_t* p = &out[n++];
                p->pos[0]   = f->x + 0.3f * sinf(v * 9 + b);
                p->pos[1]   = f->y * v * (2.0f - v);
                p->pos[2]   = f->z;
                p->size     = 0.22f - i * 0.04f;
                p->colour   = rgbf(1.0f, 0.8f, 0.5f);
                p->strength = (uint8_t)(220 - i * 50);
            }
            continue;
        }
        // the burst: sparks on a sphere, slowed by the air, falling
        const float spread = 6.5f * (1.0f - expf(-age * 2.6f));
        const float fall   = 1.6f * age * age;
        const float fade   = 1.0f - age / FADE;
        const float flick  = 0.75f + 0.25f * sinf(age * 40.0f + b);
        for (int i = 0; i < PER_BURST && n < SPARKS; i++) {
            const float z  = 2.0f * frand(i, 70 + b) - 1.0f;
            const float a  = 2 * PI * frand(i, 90 + b);
            const float r  = sqrtf(1.0f - z * z);
            render_particle_t* p = &out[n++];
            p->pos[0]   = f->x + cosf(a) * r * spread;
            p->pos[1]   = f->y + z * spread - fall;
            p->pos[2]   = f->z + sinf(a) * r * spread;
            p->size     = 0.30f * (0.6f + 0.4f * fade);
            // white hot at first, then the burst's colour
            const float w = expf(-age * 6.0f);
            p->colour   = rgbf(mixf(c[0], 1.0f, w), mixf(c[1], 1.0f, w), mixf(c[2], 1.0f, w));
            p->strength = (uint8_t)(clampf(fade * flick * (i & 1 ? 1.0f : 0.7f), 0, 1) * 255);
        }
        const float glow = expf(-age * 3.0f) * 0.45f;
        for (int k = 0; k < 3; k++) fw_flash[k] += c[k] * glow;
    }
    return n;
}

// ---------------------------------------------------------------- overlay
// Text and the deFEEST logo at the panel's 800x480, over the scene

typedef struct {
    float              start, end;  // seconds
    const text_font_t* font;
    const char*        text;
    int                y;  // top, in overlay pixels
    uint32_t           colour;
} cue_t;

#define GOLD  0xFFD200
#define CREAM 0xFFF4B0
static const cue_t cues[] = {
    {2.0f, 9.5f, &font_big_hi, "PonyCamp", 50, GOLD},
    {3.0f, 9.5f, &font_big_hi, "2027", 140, CREAM},
    {12.5f, 18.0f, &font_small_hi, "rides again", 225, CREAM},  // under the deFEEST logo
    {19.0f, 26.5f, &font_big_hi, "Country", 60, GOLD},
    {20.0f, 26.5f, &font_big_hi, "& Western", 144, GOLD},
    {27.5f, 35.0f, &font_big_hi, "12 - 15", 60, CREAM},
    {28.5f, 35.0f, &font_big_hi, "August 2027", 148, GOLD},
    {36.0f, 43.0f, &font_small_hi, "Ponies - tents - campfire", 380, CREAM},
    {44.0f, 50.5f, &font_small_hi, "Saddle up, partner!", 400, GOLD},
    {51.0f, 58.5f, &font_big_hi, "PonyCamp 2027", 80, GOLD},
    {52.0f, 58.5f, &font_small_hi, "12 - 15 August", 176, CREAM},
};
#define CUES (sizeof(cues) / sizeof(cues[0]))

static ov_image_t*       cue_img[CUES];
static const ov_image_t* logo;

void demo_set_logo(const void* img) {
    logo = img;
}

static void overlay_init(void) {
    for (unsigned i = 0; i < CUES; i++) {
        if (cue_img[i] == NULL) {
            cue_img[i] = overlay_text(cues[i].font, cues[i].text, cues[i].colour, cues[i].font == &font_big_hi ? 5 : 3);
        }
    }
}

void demo_overlay(ov_frame_t* f, uint32_t t_ms) {
    const float t = (t_ms % LENGTH) / 1000.0f;
    f->count      = 0;

    // deFEEST: spins in like a tossed coin (the PPA scales it in width and
    // mirrors its back), lands facing us, and shrinks away
    if (logo != NULL && t > 10.0f && t < 19.0f) {
        const float land  = smooth(10.0f, 13.0f, t);
        const float angle = (1.0f - land) * 5.0f * PI;  // two and a half turns, slowing down
        const float c     = cosf(angle);
        const float away  = smooth(17.0f, 19.0f, t);
        const float size  = mixf(0.2f, 0.75f, smooth(10.0f, 12.0f, t)) * (1.0f - 0.8f * away);
        const int   h     = (int)(logo->h * size);
        const int   w     = (int)(logo->w * size * fabsf(c));
        const int   alpha = (int)(255 * (1.0f - away));
        overlay_add(f, logo, (OV_W - w) / 2, 50 + (int)(logo->h * 0.75f - h) / 2, w, h, alpha, c < 0.0f);
    }

    // deFEEST again at the end, bouncing on the kick under the fireworks
    const float kick = kick_pulse(t);
    if (logo != NULL && t > 52.0f && t < 58.8f) {
        const float in   = smooth(52.0f, 53.0f, t) * (1.0f - smooth(58.0f, 58.8f, t));
        const float size = 0.5f * (0.85f + 0.15f * in) * (1.0f + 0.06f * kick);
        const int   w = (int)(logo->w * size), h = (int)(logo->h * size);
        overlay_add(f, logo, (OV_W - w) / 2, 330 - h / 2, w, h, (int)(255 * in), false);
    }

    for (unsigned i = 0; i < CUES; i++) {
        const cue_t*      c   = &cues[i];
        const ov_image_t* img = cue_img[i];
        if (img == NULL || t < c->start || t > c->end) continue;
        const float in  = smooth(c->start, c->start + 0.8f, t);
        const float out = 1.0f - smooth(c->end - 0.8f, c->end, t);
        // slide in from above while it fades in, then bounce on the kick
        const float s = 1.0f + 0.05f * kick;
        const int   w = (int)(img->w * s), h = (int)(img->h * s);
        const int   y = c->y - (int)((1.0f - in) * 40) - (h - img->h) / 2;
        overlay_add(f, img, (OV_W - w) / 2, y, w, h, (int)(255 * in * out), false);
    }
}

// ---------------------------------------------------------------- frame

void demo_render(uint16_t* fb, uint32_t t_ms) {
    static int stars_ready;
    if (!stars_ready) {
        stars_init();
        stars_ready = 1;
    }
    const float t = (t_ms % LENGTH) / 1000.0f;

    // Sun: from a little above the horizon to below it; then night
    const float night  = smooth(12.0f, 34.0f, t);
    const float elev   = mixf(7.0f, -8.0f, smooth(0.0f, 30.0f, t)) * PI / 180;
    const float azim   = 8.0f * PI / 180;
    float       sun[3] = {cosf(elev) * sinf(azim), sinf(elev), cosf(elev) * cosf(azim)};

    // Camera
    float pos[3], at[3];
    camera_at(t, pos, at);
    const float  dx = at[0] - pos[0], dy = at[1] - pos[1], dz = at[2] - pos[2];
    const float  yaw   = -atan2f(dx, dz);
    const float  pitch = atan2f(dy, sqrtf(dx * dx + dz * dz));
    render_cam_t cam   = {{metres(pos[0]), metres(pos[1]), metres(pos[2])},
                          {(int32_t)lroundf(pitch * 512 / (2 * PI)), (int32_t)lroundf(yaw * 512 / (2 * PI)), 0},
                          512};
    render_camera(&cam);
    render_set_background(sky_paint);
    uint64_t t0 = now();
    draw_sky(fb, t, pos, sun, night, yaw, pitch);
    uint64_t t1 = now();
    stages.sky  = (uint32_t)(t1 - t0);

    // Light: a low warm sun, then a cool night; the fire lights at 10 s
    const float    fire    = smooth(9.0f, 12.0f, t) * (1.0f + 0.25f * kick_pulse(t));
    int            nparts  = fire_particles(t, fire);
    nparts += festoon(parts + nparts, t);
    nparts += fireworks(parts + nparts, t);
    const float    flicker = 1.0f + 0.12f * sinf(t * 13.0f) + 0.08f * sinf(t * 7.3f + 1.0f) + 0.05f * sinf(t * 23.0f);
    const float    sunk    = clampf(1.0f - night * 1.3f, 0, 1);
    render_light_t light   = {
        {sun[0], fmaxf(sun[1], 0.25f), sun[2]},
        {1.10f * sunk, 0.70f * sunk, 0.45f * sunk},
        {mixf(0.55f, 0.13f, night) + fw_flash[0], mixf(0.42f, 0.15f, night) + fw_flash[1],
         mixf(0.45f, 0.28f, night) + fw_flash[2]},
        {0, 0.4f, 0},
        {1.8f * fire * flicker, 1.0f * fire * flicker, 0.4f * fire * flicker},
        7.0f,
        {mixf(0.85f, 0.08f, night), mixf(0.50f, 0.07f, night), mixf(0.38f, 0.16f, night)},
        10.0f,
        40.0f,
    };

    // The scene
    // The ground first: past 32 m everything has the deepest z (255), and a
    // tie goes to what is drawn later, so the mesas must come after it.
    nobj = 0;
    add(m_ground, 0, 0, 0, 0, 1);
    add(m_mesa[0], -14, 0, 24, 10, 1.6f);
    add(m_mesa[1], 7, 0, 27, 40, 1.5f);
    add(m_mesa[2], 21, 0, 21, 75, 1.4f);
    add(m_mesa[2], -26, 0, 17, 200, 1.5f);
    add(m_tent[0], -3.2f, 0, 2.6f, 25, 1);
    add(m_tent[1], -1.0f, 0, 4.1f, -8, 1);
    add(m_tent[2], 1.8f, 0, 4.6f, 12, 1);
    add(m_tipi, -5.8f, 0, 4.8f, 0, 1);
    add(m_poles, -5.8f, 0, 4.8f, 0, 1);
    add(m_caravan, -6.6f, 0, 1.0f, 70, fit_length(m_caravan, 3.6f));
    add(m_corral, PROC_CORRAL_X, 0, PROC_CORRAL_Z, 0, 1);
    add(m_hay, 2.6f, 0, -1.8f, 20, 1);
    add(m_hay, 3.5f, 0, -2.1f, -10, 1);
    add(m_hay, 3.0f, 0.5f, -1.95f, 5, 1);
    add(m_sign, 1.6f, 0, -6.2f, -15, 1);  // clear of the camera path from 24 to 32 s (z -3.5)
    add(m_cactus, -9, 0, 8, 30, 1);
    add(m_cactus, 9.5f, 0, 7.5f, 200, 0.8f);
    add(m_cactus, -11.5f, 0, -2, 120, 0.9f);
    add(m_cactus, 12.5f, 0, 0.5f, 80, 1.1f);
    add(m_cactus, 3.5f, 0, 12, 260, 1.2f);
    // The campfire: a ring of stones, coals, logs leaning together
    for (int i = 0; i < 9; i++) {
        const float a = 2 * PI * i / 9;
        add(m_stone, cosf(a) * 0.62f, 0, sinf(a) * 0.62f, i * 47.0f, 1);
    }
    render_obj_t* c = add(m_coals, 0, 0, 0, 0, 1);
    c->emissive     = 1;
    for (int i = 0; i < 4; i++) {
        render_obj_t* l = add(m_log, cosf(i * PI / 2) * 0.28f, 0.22f, sinf(i * PI / 2) * 0.28f, -i * 90.0f, 1);
        l->rot[2]       = turns(-38);  // lean in
    }
    // Ponies trot around the corral
    const float pony_s = fit_height(m_pony, 1.35f);
    for (int i = 0; i < 3; i++) {
        const float a   = t * 0.55f + i * 2 * PI / 3;
        const float r   = PROC_CORRAL_R * 0.62f;
        const float bob = fabsf(sinf(t * 7.0f + i)) * 0.07f;
        render_obj_t* p = add(m_pony, PROC_CORRAL_X + cosf(a) * r, bob, PROC_CORRAL_Z + sinf(a) * r,
                              -a * 180 / PI, pony_s);
        p->rot[0] = turns(3.0f * sinf(t * 7.0f + i));
    }
    // A tumbleweed rolls past now and then
    const float tw = fmodf(t, 20.0f);
    if (tw < 9.0f) {
        const float   x = -12 + tw * 2.8f;
        render_obj_t* w = add(m_tumble, x, fabsf(sinf(tw * 3.0f)) * 0.4f, -1.5f, 0, 1);
        w->rot[2]       = turns(-x / 0.35f * 180 / PI);
    }

    t0 = now();
    render_set_particles(parts, nparts);
    render_frame(fb, objs, nobj, &light);
    t1               = now();
    stages.scene     = (uint32_t)(t1 - t0);
    stages.particles = 0;  // drawn in the tiles, with the scene
    stages.text      = 0;  // the overlay draws the text: demo_overlay
}
