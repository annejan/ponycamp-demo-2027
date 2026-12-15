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
#include "song.h"
#include "text.h"

#define PI     3.14159265f

static const demo_scene_t* scene;
static render_obj_t        objs[RENDER_MAX_OBJECTS];
static int                 nobj;

static const demo_mesh_t *m_ground, *m_mesa[3], *m_tent[3], *m_tipi, *m_poles, *m_log, *m_stone, *m_coals,
    *m_cactus, *m_corral, *m_hay, *m_tumble, *m_sign, *m_pony, *m_caravan, *m_bitter, *m_goat, *m_cavia,
    *m_poplar, *m_oak, *m_camper[6], *m_gazebo, *m_peacock, *m_mate, *m_unicorn, *m_drone;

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

static song_t song;
static int    song_ready;
static void   timeline_build(void);

static void song_ensure(void) {
    if (!song_ready) {
        song_default(&song);
        timeline_build();
        song_ready = 1;
    }
}

int demo_set_song(const char* map, char* error, int error_size) {
    const int r = song_parse(&song, map, error, error_size);
    timeline_build();
    song_ready = 1;
    return r;
}

uint32_t demo_length_ms(void) {
    song_ensure();
    return (uint32_t)(song.length_s * 1000.0f);
}

static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : v > hi ? hi : v;
}
static void overlay_init(void);

static float smooth(float e0, float e1, float x) {
    if (!(e1 > e0)) return x >= e0 ? 1.0f : 0.0f;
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
static float turns(float degrees) {
    return degrees * 512.0f / 360.0f;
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
    m_bitter   = demo_find_mesh(s, "bitterbal");
    m_goat     = demo_find_mesh(s, "geit");
    m_cavia    = demo_find_mesh(s, "cavia");
    m_poplar   = demo_find_mesh(s, "poplar");
    m_oak      = demo_find_mesh(s, "oak");
    m_gazebo   = demo_find_mesh(s, "gazebo");
    m_mate     = demo_find_mesh(s, "mate");
    m_unicorn  = demo_find_mesh(s, "unicorn");
    m_drone    = demo_find_mesh(s, "drone");
    m_peacock  = demo_find_mesh(s, "pauw");
    for (int i = 0; i < 6; i++) {
        char name[16];
        snprintf(name, sizeof(name), "camper%d", i);
        m_camper[i] = demo_find_mesh(s, name);
    }
    return 0;
}

// ---------------------------------------------------------------- camera

typedef struct {
    float t;  // seconds
    float pos[3], at[3];
} key_t;

#define MAX_KEYS 64
static key_t keys[MAX_KEYS];
static int   nkeys;

static float catmull(float p0, float p1, float p2, float p3, float t) {
    return 0.5f * ((2 * p1) + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t * t +
                   (-p0 + 3 * p1 - 3 * p2 + p3) * t * t * t);
}

static void camera_at(float t, float pos[3], float at[3]) {
    int k = 0;
    while (k < nkeys - 2 && t >= keys[k + 1].t) k++;
    const float u  = clampf((t - keys[k].t) / (keys[k + 1].t - keys[k].t), 0, 1);
    const int   k0 = k > 0 ? k - 1 : k, k3 = k + 2 < nkeys ? k + 2 : k + 1;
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
static render_particle_t parts[FLAMES + EMBERS + BULBS + SPARKS + 8];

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
// The beat comes from the song map (src/song.c); the whole show is laid out
// over its sections by timeline_build().

static float kick_pulse(float t) {
    return song_kick(&song, t);
}

static int beat_count(float t) {
    return song_beat(&song, t);
}

// ---------------------------------------------------------------- timeline

// Where the camera looks from, by name
enum { V_SUNSET, V_CAMP, V_CARAVAN, V_FIRE, V_PONIES, V_CORRAL, V_HIGH, V_WIDE, V_CRANE, V_FIRE_LOW, V_SKY,
       V_SKY2, VIEWS };
static const key_t views[VIEWS] = {
    {0, {0, 1.4f, -14}, {0, 2.6f, 20}},           // the sunset over the mesas
    {0, {-1.5f, 1.6f, -9}, {0, 1.2f, 3}},         // the camp
    {0, {-7.5f, 1.8f, -5.5f}, {-4, 0.9f, 2.5f}},  // caravan and tents
    {0, {-3, 2.0f, -3.5f}, {0, 0.4f, 0}},         // the fire
    {0, {2.5f, 1.3f, -3.5f}, {5.5f, 0.7f, 1.5f}}, // the ponies
    {0, {9.5f, 2.6f, -3}, {4, 0.8f, 2}},          // over the corral
    {0, {4, 3.2f, -9}, {0, 1, 2}},                // high, from the front
    {0, {0, 1.6f, -12}, {0, 1.8f, 6}},            // wide
    {0, {0.5f, 8.5f, -7}, {0, 0, 2}},             // the crane, looking down
    {0, {1.0f, 0.8f, -2.3f}, {-1.2f, 1.1f, 1.6f}},// low by the fire
    {0, {-3, 1.2f, -7}, {-4, 4.5f, 16}},          // up at the sky over the camp
    {0, {5, 1.8f, -8}, {-4, 4.0f, 16}},           // the sky, from the right
};

// The talk: lines the show says in order, one or two per section
enum { T_PONYCAMP, T_2027, T_RIDES, T_COUNTRY, T_WESTERN, T_DATES, T_AUGUST, T_PONIES, T_STARS, T_SADDLE,
       T_ZONDER, T_KUT, T_MET, T_ALTIJD, T_STOKE, T_FINAL, T_FINAL2, T_PRODUCTION, T_CREDITS, TEXTS };
#define GOLD  0xFFD200
#define CREAM 0xFFF4B0
static const struct {
    const text_font_t* font;
    const char*        text;
    uint32_t           colour;
} texts[TEXTS] = {
    {&font_big_hi, "PonyCamp", GOLD},
    {&font_big_hi, "2027", CREAM},
    {&font_small_hi, "rides again", CREAM},
    {&font_big_hi, "Country", GOLD},
    {&font_big_hi, "& Western", GOLD},
    {&font_big_hi, "12 - 15", CREAM},
    {&font_big_hi, "August 2027", GOLD},
    {&font_small_hi, "Ponies, goats & peacocks", CREAM},
    {&font_small_hi, "Every year, the pony field", CREAM},
    {&font_small_hi, "Saddle up, partner!", GOLD},
    {&font_big_hi, "Zonder deFEEST...", CREAM},
    {&font_big_hi, "...is het kut", CREAM},
    {&font_big_hi, "Met deFEEST!", GOLD},
    {&font_small_hi, "Altijd feest!", GOLD},
    {&font_small_hi, "Stoke the fire!", GOLD},
    {&font_big_hi, "PonyCamp 2027", GOLD},
    {&font_small_hi, "12 - 15 August", CREAM},
    {&font_small_hi, "a deFEEST production", CREAM},
    {&font_small_hi, "by Kloot & Anus", GOLD},
};

typedef struct {
    float start, end;  // seconds
    int   text, y;     // y: top, in overlay pixels
} cue_t;
#define MAX_CUES 40
static cue_t cues[MAX_CUES];
static int   ncues;

static void cue(int text, float start, float end, int y) {
    if (ncues < MAX_CUES && end > start + 0.5f) cues[ncues++] = (cue_t){start, end, text, y};
}

// Fireworks
typedef struct {
    float t, x, y, z;
    int   colour;
} burst_t;
#define MAX_BURSTS 128
static burst_t bursts[MAX_BURSTS];
static int     nbursts;

static float frand(uint32_t i, uint32_t salt);

static void burst(float t) {
    if (nbursts >= MAX_BURSTS) return;
    const int i       = nbursts;
    bursts[nbursts++] = (burst_t){t, -11 + 13 * frand(i, 301), 7.5f + 3 * frand(i, 302), 16 + 4 * frand(i, 303), i % 6};
}

// The arc, in seconds of the song; < 0: not in this song
static struct {
    float title0, title1;  // the intro's title
    float pitch0, pitch1;  // the camp pitches in, prop by prop on the beat
    float coin;            // the deFEEST logo flips in
    float sun1, night0, night1;
    float away0;           // the camp flies away (the break)
    float back0, back1;    // ... and comes back down (the build)
    float stoke0, stoke1;
    float met;             // the drop after the break
    float finale0, finale1;  // the outro: title, logo, credits, greetings
} tl;

static void key(float t, int view) {
    if (nkeys >= MAX_KEYS) return;
    keys[nkeys]   = views[view];
    keys[nkeys].t = t;
    nkeys++;
}

static void timeline_build(void) {
    const float L = song.length_s, bar = song.bar_s;
    memset(&tl, 0, sizeof(tl));
    tl.away0 = tl.back0 = tl.back1 = tl.stoke0 = tl.stoke1 = tl.met = -1;
    nkeys = ncues = nbursts = 0;

    int brk = -1, drop = -1, build = -1, first = song.count > 1 ? 1 : 0;
    for (int i = 0; i < song.count; i++) {
        if (song.sec[i].kind == SEC_BREAK && brk < 0) brk = i;
        if (song.sec[i].kind == SEC_DROP && (drop < 0 || (brk >= 0 && drop < brk && i > brk))) drop = i;
    }
    const song_section_t* s0 = &song.sec[0];
    const song_section_t* s1 = &song.sec[first];

    // The intro's title, then the camp pitches in over the next section
    tl.title0 = s0->start + fminf(2.0f, (s0->end - s0->start) * 0.15f);
    tl.title1 = fminf(s0->end - 0.5f, tl.title0 + 14.0f);
    tl.pitch0 = s1->start - 1.5f * bar;
    tl.pitch1 = s1->end;
    tl.coin   = s1->start + 1.0f;

    // Sunset to night, done before the break (or at 57% of the song)
    tl.night1 = 0.57f * L;
    if (brk >= 0 && song.sec[brk].start < tl.night1) tl.night1 = song.sec[brk].start;
    if (tl.night1 < fminf(4 * bar, 0.5f * L)) tl.night1 = fminf(4 * bar, 0.5f * L);
    tl.night0 = 0.35f * tl.night1;
    tl.sun1   = 0.88f * tl.night1;

    // Zonder deFEEST: the camp flies away; it comes back in the build
    if (brk >= 0) {
        tl.away0 = song.sec[brk].start + 0.5f * bar;
        const song_section_t* b = brk + 1 < song.count && song.sec[brk + 1].kind == SEC_BUILD ? &song.sec[brk + 1] : NULL;
        build    = b ? brk + 1 : -1;
        tl.back0 = b ? b->start : song.sec[brk].end - 2 * bar;
        tl.back1 = b ? b->end - bar : song.sec[brk].end;
        if (b) {
            tl.stoke0 = b->start + 0.5f * (b->end - b->start);  // once the camp is back
            tl.stoke1 = b->end;
        }
        if (brk + 1 < song.count) tl.met = (b && brk + 2 < song.count) ? song.sec[brk + 2].start : song.sec[brk + 1].start;
    }
    // The finale: over the outro, or over a last section with room for it
    const int             fin  = song.count - 1;
    const song_section_t* last = &song.sec[fin];
    const int finale = fin > first && (last->kind == SEC_OUTRO || last->kind == SEC_RIFF || last->kind == SEC_VERSE ||
                                       last->kind == SEC_CHORUS);
    tl.finale0 = finale ? last->start : L + 1.0f;
    tl.finale1 = L;
    if (first == 0) tl.coin = -100.0f;  // one section: no room for the logo

    // Text: the talk goes out in order over the sections that have room
    static const int talk[][2] = {{T_COUNTRY, T_WESTERN}, {T_DATES, T_AUGUST}, {T_PONIES, -1},
                                  {T_STARS, -1},          {T_SADDLE, -1}};
    int said = 0;
    cue(T_PONYCAMP, tl.title0, tl.title1, 50);
    cue(T_2027, tl.title0 + 1.0f, tl.title1, 140);
    cue(T_RIDES, tl.coin + 2.5f, tl.coin + 8.0f, 225);
    for (int i = 0; i < song.count; i++) {
        const song_section_t* x = &song.sec[i];
        const float           a = x->start, e = x->end;
        switch (x->kind) {
            case SEC_RIFF:
            case SEC_VERSE:
            case SEC_CHORUS: {
                if (i == 0 || i == first || (finale && i == fin)) break;  // the title's, the logo's, the finale's
                const int halves = x->bars >= 12 ? 2 : 1;
                for (int h = 0; h < halves && said < (int)(sizeof(talk) / sizeof(talk[0])); h++, said++) {
                    float h0 = a + (e - a) * h / halves + 1.0f;
                    if (h0 < tl.coin + 9.5f && tl.coin > 0) h0 = tl.coin + 9.5f;  // after the logo
                    const float h1 = fminf(a + (e - a) * (h + 1) / halves - 0.5f, h0 + 9.0f);
                    const int   big = texts[talk[said][0]].font == &font_big_hi;
                    cue(talk[said][0], h0, h1, big ? 60 : 390);
                    if (talk[said][1] >= 0) cue(talk[said][1], h0 + 1.0f, h1, 146);
                }
                break;
            }
            case SEC_BREAK:
                if (i == brk) {
                    cue(T_ZONDER, a + 1.5f * bar, e - 0.5f * bar, 70);
                    cue(T_KUT, (a + e) * 0.5f, e - 0.5f * bar, 160);
                }
                break;
            case SEC_BUILD:
                if (i == build) cue(T_STOKE, tl.stoke0, tl.stoke1 - 0.3f, 330);
                break;
            case SEC_DROP:
                if (a == tl.met) {
                    cue(T_MET, a + 0.3f, a + 7.0f, 60);
                    cue(T_ALTIJD, a + 1.3f, a + 7.0f, 150);
                } else if (said < (int)(sizeof(talk) / sizeof(talk[0]))) {
                    cue(talk[said][0], a + 1.0f, fminf(e - 0.5f, a + 9.0f), 390);
                    said++;
                }
                break;
            case SEC_OUTRO:
            case SEC_INTRO:
                break;
        }
    }
    if (finale) {
        cue(T_FINAL, tl.finale0 + 1.0f, tl.finale1 - 1.0f, 40);
        cue(T_FINAL2, tl.finale0 + 2.0f, tl.finale1 - 1.0f, 130);
        cue(T_PRODUCTION, tl.finale0 + 4.0f, tl.finale1 - 1.0f, 318);
        cue(T_CREDITS, tl.finale0 + 5.0f, tl.finale1 - 1.0f, 356);
    }

    // Fireworks: at the night's choruses, all through the drops, at the outro
    for (int i = 0; i < song.count; i++) {
        const song_section_t* x = &song.sec[i];
        if (x->kind == SEC_DROP) {
            burst(x->start - 0.05f), burst(x->start + 0.1f), burst(x->start + 0.3f);
            for (int b = 1; b < x->bars; b++) burst(x->start + b * bar - 0.05f);
        } else if (x->kind == SEC_CHORUS && x->start > tl.night0 + 0.5f * (tl.night1 - tl.night0)) {
            burst(x->start - 0.05f), burst(x->start + 0.2f), burst((x->start + x->end) * 0.5f);
        } else if (x->kind == SEC_OUTRO) {
            for (int b = 0; b < 4; b++) burst(x->start + b * bar * 0.5f);
        }
    }

    // The camera: a viewpoint for each section, by its kind; the choruses
    // and drops cut every two bars (see camera_cut)
    static const int talky[] = {V_CAMP, V_CARAVAN, V_FIRE, V_PONIES, V_CORRAL, V_HIGH};
    int              next    = 0;
    for (int i = 0; i < song.count; i++) {
        const song_section_t* x = &song.sec[i];
        switch (x->kind) {
            case SEC_INTRO: key(x->start, V_SUNSET); break;
            case SEC_BREAK: key(x->start, V_FIRE_LOW), key((x->start + x->end) * 0.5f, V_WIDE); break;
            case SEC_BUILD: key(x->start, V_CRANE), key(x->start + 0.55f * (x->end - x->start), V_FIRE); break;
            case SEC_DROP: key(x->start, V_SKY), key((x->start + x->end) * 0.5f, V_SKY2); break;
            case SEC_OUTRO: key(x->start, V_WIDE); break;
            default:
                key(x->start, talky[next++ % (int)(sizeof(talky) / sizeof(talky[0]))]);
                if (x->bars >= 12) key((x->start + x->end) * 0.5f, talky[next++ % (int)(sizeof(talky) / sizeof(talky[0]))]);
                break;
        }
    }
    key(L, V_SUNSET);
}

// Hard cuts in the choruses and drops: every two bars another viewpoint,
// drifting slowly; NULL outside them
static const int cut_views[] = {V_FIRE, V_PONIES, V_CRANE, V_CAMP, V_CORRAL, V_CARAVAN, V_SKY, V_HIGH};

static int camera_cut(float t, float pos[3], float at[3]) {
    const song_section_t* x = song_section_at(&song, t);
    if (x->kind != SEC_CHORUS && x->kind != SEC_DROP) return 0;
    const float rel  = (t - x->start) / (2 * song.bar_s);
    const int   shot = (int)rel;
    if (shot == 0) return 0;  // each section opens on its own key
    const key_t* v   = &views[cut_views[(shot * 3 + (int)(x->start)) % (int)(sizeof(cut_views) / sizeof(cut_views[0]))]];
    const float  u   = rel - shot;  // 0..1 through the shot
    // a slow dolly in, sideways a little
    for (int i = 0; i < 3; i++) {
        pos[i] = v->pos[i] + (v->at[i] - v->pos[i]) * 0.12f * u;
        at[i]  = v->at[i];
    }
    pos[0] += (u - 0.5f) * 0.8f;
    return 1;
}

// ---------------------------------------------------------------- the camp
// Props pitch in one by one on the beat, fly away at the break, come back
// in the build. camp_offset gives the prop's lift and spin; 0: not there.

static int camp_props;       // counted by demo_render each frame
static int camp_total = 29;  // how many there were in the last frame

// Props land one by one over [from, to): on whole beats when there is room
static float prop_step(float from, float to) {
    const float beat = 60.0f / song.bpm;
    const float step = (to - from) / (float)(camp_total > 0 ? camp_total : 1);
    return step >= beat ? floorf(step / beat) * beat : step >= 0.5f * beat ? 0.5f * beat : fmaxf(step, 0.02f);
}

static float landing(float t, float land) {
    if (t >= land) {  // a bounce, dying away
        const float a = t - land;
        return a < 0.6f ? 0.35f * fabsf(sinf(a * PI / 0.3f)) * expf(-a * 5.0f) : 0.0f;
    }
    const float u = (land - t) / 0.6f;  // falls from 14 m in 0.6 s
    return 14.0f * u * u;
}

static int camp_offset(int k, float t, float* lift, float* spin, float* side) {
    const float land = tl.pitch0 + k * prop_step(tl.pitch0, tl.pitch1);
    *spin = *side = 0.0f;
    if (tl.back0 >= 0) {
        const float back = tl.back0 + k * prop_step(tl.back0, tl.back1);
        if (t >= back - 0.6f) {
            *lift = landing(t, back);
            return 1;
        }
        const float away = tl.away0 + k * 0.07f;
        if (t >= away) {
            const float a = t - away;
            *lift         = 1.5f * a * a + 0.8f * a;
            *spin         = a * 70.0f * (k & 1 ? 1 : -1);
            *side         = a * a * 0.6f * (k % 3 - 1);
            return *lift < 45.0f;
        }
    }
    if (t < land - 0.6f) return 0;
    *lift = landing(t, land);
    return 1;
}

// How much of the camp stands: 0 to 1, for the fire and the lights
static float camp_standing(float t) {
    float on = smooth(tl.pitch1 - 2.0f, tl.pitch1, t);
    if (tl.away0 >= 0 && t >= tl.away0) on = 1.0f - smooth(tl.away0, tl.away0 + 1.0f, t);
    if (tl.back1 >= 0 && t >= tl.back1 - 1.0f) on = smooth(tl.back1 - 1.0f, tl.back1 + 0.5f, t);
    return on;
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
    const float on = camp_standing(t);
    if (on <= 0.0f) return 0;
    const int   per   = BULBS / (ANCHORS - 1);
    const float kick  = kick_pulse(t);
    const int   beat  = beat_count(t);
    const int   drop  = song_section_at(&song, t)->kind == SEC_DROP;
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

#define PER_BURST 60
#define CLIMB    0.7f  // seconds from the ground to the burst
#define FADE     1.8f

static float fw_flash[3];  // light the sky's bursts throw on the camp

static int fireworks(render_particle_t* out, float t) {
    int n = 0;
    fw_flash[0] = fw_flash[1] = fw_flash[2] = 0.0f;
    for (int b = 0; b < nbursts && n < SPARKS; b++) {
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
// Text, the deFEEST logo, the upload bar and the greetings scroller, at the
// panel's 800x480 over the scene

static ov_image_t*       text_img[TEXTS];
static const ov_image_t* logo;

// The greetings: a sine scroller along the bottom in the outro. Its long
// strip is drawn once; each frame copies an 800 pixel window into one of
// two pictures (the PPA may still read the other).
static const char greetings[] =
    "See you in the pony field:   Pokon   *   Remi   *   Teddy   *   Bug   *   Lenneke   *   Anus   *   "
    "Geekabit   *   Ranzbak   *   Cuy   *   Renze   *   Spider   *   Relocker   *   StickyD   *   Suuz   *   "
    "Els   *   Joyce   *   Jacinta   *   Sabje   *   Cinder   *   Niels   *   Stel   *   aula   *   "
    "bring a tent, a chair, a towel and an inflatable unicorn ...          "
    "deFEEST greets ...   badge.team   *   Desire   *   Fairlight   *   TempesT   *   Nuance   *   Haujobb   *   "
    "Rebels   *   The Solaris Agency   *   TRSI   *   Hokuto Force   *   Abyss-Connection   *   Extend   *   "
    "Atlantis   *   Radwar   *   Fake   *   Slackers   *   Resistance   *   Poo-Brain   *   Rabenauge   *   "
    "Limp Ninja   *   Wildfurs   *   Trepaan   *   Success & The Ruling Company   *   Turboanalisis   *   "
    "5711   *   Loonies   *   Triad   *   RBBS   *   ... and everyone at PonyCamp!          ";
#define SCROLL_AMP   16
#define SCROLL_SPEED 200.0f  // pixels a second
#define SCROLL_W     (OV_W - 4)  // room for the shadow 3 to the right, at scale 1 (an even width)
static ov_image_t* scroll_strip;
static ov_image_t* scroll_pic[2];
static int         scroll_flip;

void demo_set_logo(const void* img) {
    logo = img;
}

static void overlay_init(void) {
    for (int i = 0; i < TEXTS; i++) {
        if (text_img[i] == NULL) text_img[i] = overlay_text(texts[i].font, texts[i].text, texts[i].colour, texts[i].font == &font_big_hi ? 5 : 3);
    }
    if (scroll_strip == NULL) scroll_strip = overlay_text_a8(&font_small_hi, greetings);
#ifndef ESP_PLATFORM
    extern char* getenv(const char*);  // not stdlib.h: its key_t
    if (getenv("R3D_LIST") && scroll_strip) fprintf(stderr, "SCROLL strip %d x %d\n", scroll_strip->w, scroll_strip->h);
#endif
    for (int i = 0; i < 2 && scroll_strip != NULL; i++) {
        if (scroll_pic[i] == NULL) scroll_pic[i] = overlay_image_alloc_a8(SCROLL_W, scroll_strip->h + 2 * SCROLL_AMP);
    }
}

// The scroller's picture for time u (seconds since it started)
static const ov_image_t* scroller(float u) {
    if (scroll_strip == NULL || scroll_pic[0] == NULL || scroll_pic[1] == NULL) return NULL;
    ov_image_t* pic = scroll_pic[scroll_flip ^= 1];
    const int   sw = scroll_strip->w, sh = scroll_strip->h;
    const int   x0 = (int)(u * SCROLL_SPEED) - SCROLL_W;  // in from the right
    // Each column's place in the strip (-1: none yet) and its wave height
    static int16_t col_sx[SCROLL_W], col_dy[SCROLL_W];
    for (int x = 0; x < SCROLL_W; x++) {
        const int sx = x0 + x;
        col_sx[x]    = (int16_t)(sx < 0 || sx >= sw ? -1 : sx);  // once, not round again
        col_dy[x]    = (int16_t)(SCROLL_AMP + (int)(SCROLL_AMP * sinf(x * 0.012f + u * 3.0f)));
    }
    // Row by row: the writes run along the picture, and the reads along a row
    // of the strip (the wave moves a column at most 0.2 pixels from the
    // next); every pixel is written, so no clearing first
    for (int y = 0; y < pic->h; y++) {
        uint8_t* dst = pic->a8 + y * pic->w;
        for (int x = 0; x < SCROLL_W; x++) {
            const int sy = y - col_dy[x];
            dst[x]       = (col_sx[x] >= 0 && sy >= 0 && sy < sh) ? scroll_strip->a8[sy * sw + col_sx[x]] : 0u;
        }
    }
    return pic;
}

void demo_overlay(ov_frame_t* f, uint32_t t_ms) {
    song_ensure();
    const float t    = (float)(t_ms % demo_length_ms()) / 1000.0f;
    const float kick = kick_pulse(t);
    f->count         = 0;

    // deFEEST: spins in like a tossed coin (the PPA scales it in width and
    // mirrors its back), lands facing us, and shrinks away
    const float c0 = tl.coin;
    if (logo != NULL && t > c0 && t < c0 + 9.0f) {
        const float land  = smooth(c0, c0 + 3.0f, t);
        const float angle = (1.0f - land) * 5.0f * PI;  // two and a half turns, slowing down
        const float c     = cosf(angle);
        const float away  = smooth(c0 + 7.0f, c0 + 9.0f, t);
        const float size  = mixf(0.2f, 0.75f, smooth(c0, c0 + 2.0f, t)) * (1.0f - 0.8f * away) * (1.0f + 0.04f * kick);
        const int   h     = (int)(logo->h * size);
        const int   w     = (int)(logo->w * size * fabsf(c));
        const int   alpha = (int)(255 * (1.0f - away));
        overlay_add(f, logo, (OV_W - w) / 2, 50 + (int)(logo->h * 0.75f - h) / 2, w, h, alpha, c < 0.0f);
    }

    // The greetings scroll along the bottom, started so that the last letter
    // leaves the panel as the fade to black begins (the strip is 13008
    // pixels: 69 s at 200 a second, from the last chorus on), but not before
    // the middle of the show
    if (scroll_strip != NULL) {
        const float s0 = fmaxf(0.5f * tl.finale1,
                               tl.finale1 - DEMO_FADE_MS / 1000.0f - (scroll_strip->w + SCROLL_W) / SCROLL_SPEED);
        if (t > s0) {
            const ov_image_t* sc = scroller(t - s0);
            const float       in = smooth(s0, s0 + 1.0f, t);
            if (sc != NULL) {  // the shadow 3 pixels down right, then the gold
                overlay_add_a8(f, sc, 3, OV_H - sc->h - 3, sc->w, sc->h, (int)(255 * in), 0x140804);
                overlay_add_a8(f, sc, 0, OV_H - sc->h - 6, sc->w, sc->h, (int)(255 * in), 0xFFE060);
            }
        }
    }

    // The finale: the logo bounces on the kick under the title
    if (t > tl.finale0) {
        const float in = smooth(tl.finale0, tl.finale0 + 1.0f, t) * (1.0f - smooth(tl.finale1 - 0.8f, tl.finale1, t));
        if (logo != NULL) {
            const float size = 0.45f * (0.85f + 0.15f * in) * (1.0f + 0.15f * kick);
            const int   w = (int)(logo->w * size), h = (int)(logo->h * size);
            overlay_add(f, logo, (OV_W - w) / 2, 250 - h / 2, w, h, (int)(255 * in), false);
        }
    }

    for (int i = 0; i < ncues; i++) {
        const cue_t*      c   = &cues[i];
        const ov_image_t* img = text_img[c->text];
        if (img == NULL || t < c->start || t > c->end) continue;
        const float in  = smooth(c->start, c->start + 0.8f, t);
        const float out = 1.0f - smooth(c->end - 0.8f, c->end, t);
        // slide in from above while it fades in, then hop on the kick (a
        // hop, not a swell: the PPA scales in steps of 1/16)
        const int y = c->y - (int)((1.0f - in) * 40) - (int)(7.0f * kick);
        overlay_add(f, img, (OV_W - img->w) / 2, y, img->w, img->h, (int)(255 * in * out), false);
    }
}

// ---------------------------------------------------------------- frame

// A camp prop: pitched in, flown away and brought back by camp_offset
static render_obj_t* camp(const demo_mesh_t* m, float x, float y, float z, float yaw, float scale, float t) {
    float lift, spin, side;
    if (m == NULL || !camp_offset(camp_props++, t, &lift, &spin, &side)) return NULL;
    render_obj_t* o = add(m, x + side * (x < 0 ? -1 : 1), y + lift, z, yaw + spin, scale);
    if (o != NULL && spin != 0.0f) o->rot[2] = turns(spin * 0.5f);
    return o;
}

void demo_render(uint16_t* fb, uint32_t t_ms) {
    static int stars_ready;
    if (!stars_ready) {
        stars_init();
        stars_ready = 1;
    }
    song_ensure();
    const float t    = (float)(t_ms % demo_length_ms()) / 1000.0f;
    const float kick = kick_pulse(t);
    const sec_kind_t kind = song_section_at(&song, t)->kind;
    const int   party = kind == SEC_CHORUS || kind == SEC_DROP;

    // Sun: from a little above the horizon to below it; then night
    const float night  = smooth(tl.night0, tl.night1, t);
    const float elev   = mixf(7.0f, -8.0f, smooth(0.0f, tl.sun1, t)) * PI / 180;
    const float azim   = 8.0f * PI / 180;
    float       sun[3] = {cosf(elev) * sinf(azim), sinf(elev), cosf(elev) * cosf(azim)};

    // Camera: the keys, or a hard cut in the party; it leans in on the kick
    float pos[3], at[3];
    if (!camera_cut(t, pos, at)) camera_at(t, pos, at);
    for (int i = 0; i < 3; i++) pos[i] += (at[i] - pos[i]) * 0.025f * kick * (party ? 1.0f : 0.4f);
    const float  dx = at[0] - pos[0], dy = at[1] - pos[1], dz = at[2] - pos[2];
    const float  yaw   = -atan2f(dx, dz);
    const float  pitch = atan2f(dy, sqrtf(dx * dx + dz * dz));
    render_cam_t cam   = {{metres(pos[0]), metres(pos[1]), metres(pos[2])},
                          {pitch * 512 / (2 * PI), yaw * 512 / (2 * PI), 0},
                          512};
    render_camera(&cam);
    render_set_background(sky_paint);
    uint64_t t0 = now();
    draw_sky(fb, t, pos, sun, night, yaw, pitch);
    uint64_t t1 = now();
    stages.sky  = (uint32_t)(t1 - t0);

    // Light: a low warm sun, then a cool night; the fire burns while the
    // camp stands, and jumps on the kick
    const float    standing = camp_standing(t);
    // the build stokes the fire: it grows up to three times as tall by the drop
    const float stoke = tl.stoke0 >= 0 && t > tl.stoke0 - 0.5f && t < tl.stoke1 + 0.5f
                            ? smooth(tl.stoke0, tl.stoke1, t) * (1.0f - smooth(tl.stoke1, tl.stoke1 + 0.5f, t))
                            : 0.0f;
    const float    fire    = standing * (1.0f + 0.25f * kick) * (1.0f + 2.0f * stoke);
    int            nparts  = fire_particles(t, fire);
    nparts += festoon(parts + nparts, t);
    nparts += fireworks(parts + nparts, t);
    // the drop after the break flashes white on every beat
    const float    strobe  = (tl.met >= 0 && kind == SEC_DROP && t >= tl.met) ? 0.35f * kick * kick : 0.0f;
    const float    flicker = 1.0f + 0.12f * sinf(t * 13.0f) + 0.08f * sinf(t * 7.3f + 1.0f) + 0.05f * sinf(t * 23.0f);
    const float    sunk    = clampf(1.0f - night * 1.3f, 0, 1);
    render_light_t light   = {
        {sun[0], fmaxf(sun[1], 0.25f), sun[2]},
        {1.10f * sunk, 0.70f * sunk, 0.45f * sunk},
        {mixf(0.55f, 0.13f, night) + fw_flash[0] + strobe, mixf(0.42f, 0.15f, night) + fw_flash[1] + strobe,
         mixf(0.45f, 0.28f, night) + fw_flash[2] + strobe},
        {0, 0.4f, 0},
        {1.8f * fminf(fire, 1.8f) * flicker, 1.0f * fminf(fire, 1.8f) * flicker, 0.4f * fminf(fire, 1.8f) * flicker},
        7.0f,
        {mixf(0.85f, 0.08f, night), mixf(0.50f, 0.07f, night), mixf(0.38f, 0.16f, night)},
        10.0f,
        40.0f,
    };

    // The scene: the pony field stays, with its row of poplars and a few
    // oaks; the camp comes and goes
    nobj       = 0;
    camp_props = 0;
    add(m_ground, 0, 0, 0, 0, 1);
    for (int i = 0; i < 11; i++) {
        const float x = -25.0f + i * 5.0f + 1.2f * sinf(i * 2.3f);
        add(m_poplar, x, proc_ground_height(x, 22), 22.0f + 1.5f * sinf(i * 1.7f), i * 37.0f, 0.9f + 0.2f * frand(i, 3));
    }
    add(m_oak, -12, 0, 9, 30, 1.1f);
    add(m_oak, 12.5f, 0, 8, 200, 0.9f);
    add(m_oak, -13, 0, -3, 120, 1.0f);
    add(m_oak, 14, 0, -1, 80, 1.2f);
    add(m_oak, 18, proc_ground_height(18, 15), 15, 10, 1.3f);
    // the fire first, then the camp around it
    for (int i = 0; i < 9; i++) {
        const float a = 2 * PI * i / 9;
        camp(m_stone, cosf(a) * 0.62f, 0, sinf(a) * 0.62f, i * 47.0f, 1, t);
    }
    render_obj_t* c = camp(m_coals, 0, 0, 0, 0, 1, t);
    if (c) c->emissive = 1;
    for (int i = 0; i < 4; i++) {
        render_obj_t* l = camp(m_log, cosf(i * PI / 2) * 0.28f, 0.22f, sinf(i * PI / 2) * 0.28f, -i * 90.0f, 1, t);
        if (l && l->rot[2] == 0) l->rot[2] = turns(-38);  // lean in
    }
    camp(m_tent[0], -3.2f, 0, 2.6f, 25, 1, t);
    camp(m_tent[1], -1.0f, 0, 4.1f, -8, 1, t);
    camp(m_tent[2], 1.8f, 0, 4.6f, 12, 1, t);
    camp(m_tipi, -5.8f, 0, 4.8f, 0, 1, t);
    camp(m_poles, -5.8f, 0, 4.8f, 0, 1, t);
    camp(m_caravan, -6.6f, 0, 1.0f, 70, fit_length(m_caravan, 3.6f), t);
    camp(m_corral, PROC_CORRAL_X, 0, PROC_CORRAL_Z, 0, 1, t);
    camp(m_hay, 2.6f, 0, -1.8f, 20, 1, t);
    camp(m_hay, 3.5f, 0, -2.1f, -10, 1, t);
    camp(m_hay, 3.0f, 0.5f, -1.95f, 5, 1, t);
    camp(m_sign, 1.6f, 0, -6.2f, -15, 1, t);
    if (m_gazebo) camp(m_gazebo, 3.6f, 0, 7.2f, 8, 1, t);
    // four crates of club-mate under the party tent
    for (int i = 0; m_mate && i < 4; i++)
        camp(m_mate, 3.0f + 0.42f * (i & 1), 0.3f * (i >> 1), 7.0f, 4 * i - 6, 1, t);
    // the inflatable unicorn by the tents; in the drop it takes off
    if (m_unicorn) {
        const float lift = kind == SEC_DROP && tl.met >= 0 && t >= tl.met ? (t - tl.met) : 0.0f;
        const float up   = lift > 0 ? 0.25f * lift * lift : 0.04f * sinf(t * 1.1f);
        render_obj_t* u  = camp(m_unicorn, -2.6f + 0.3f * lift, up, 0.9f, 200 + 25 * lift, 1, t);
        if (u) u->rot[2] = turns(4.0f * sinf(t * 0.9f) + 8.0f * lift);
    }
    // The goats graze around the hay and steal from it
    for (int i = 0; m_goat && i < 3; i++) {
        const float a = t * (0.12f + 0.03f * i) + i * 2.1f;
        camp(m_goat, 3.2f + 1.3f * cosf(a), 0, -2.6f + 0.9f * sinf(a) - 0.4f * i, -a * 180 / PI + 90 * (i & 1),
             fit_height(m_goat, 0.7f + 0.05f * i), t);
    }
    if (m_cavia) camp(m_cavia, -1.3f, 0, -0.9f, 200 + 25 * sinf(t * 0.7f), fit_length(m_cavia, 0.35f), t);

    // The peacocks: two strut the field, one keeps watch on the hay; they
    // turn on the beat in the party
    for (int i = 0; m_peacock && i < 3; i++) {
        float x, y = 0, z, yaw;
        if (i == 2) {
            x = 3.0f, y = 1.0f, z = -1.95f, yaw = 150 + 20 * sinf(t * 0.4f);
        } else {
            const float a = t * 0.09f * (i ? -1 : 1) + i * PI;
            x = (i ? -1.5f : 1.2f) + 1.6f * cosf(a), z = -4.5f + 1.2f * sinf(a);
            yaw = -a * 180 / PI + (i ? 180 : 0);
        }
        if (party) yaw += 45.0f * kick * ((beat_count(t) + i) & 1 ? 1 : -1);
        render_obj_t* p = camp(m_peacock, x, y, z, yaw, fit_height(m_peacock, 0.95f), t);
        if (p && i < 2) p->pos[1] = metres(0.03f * fabsf(sinf(t * 5.0f + i)));
    }

    // deFEEST around the fire: they sit (low) by day, stand at night, and
    // jump and sway on the kick in the party. One feeds the ponies.
    for (int i = 0; i < 6; i++) {
        if (m_camper[i] == NULL) continue;
        float x, z, yaw;
        if (i == 5) {
            x = PROC_CORRAL_X - PROC_CORRAL_R - 0.5f, z = PROC_CORRAL_Z - 0.4f, yaw = -90;
        } else {
            const float a = i * 2 * PI / 5 + 0.4f + (party ? 0.15f * sinf(t * 0.8f) : 0.0f);
            x = cosf(a) * 1.6f, z = sinf(a) * 1.6f;
            yaw = 90 - a * 180 / PI;  // facing the fire
        }
        const float hop = party ? 0.28f * kick * ((beat_count(t) + i) % 3 != 0) : 0.0f;
        render_obj_t* c = camp(m_camper[i], x, hop, z, yaw, 1, t);
        if (c) c->rot[2] = turns((party ? 9.0f : 2.0f) * sinf(t * (party ? song.bpm / 60.0f * PI : 1.3f) + i));
    }

    // Bug's drones: three hover over the camp in the party, red and green
    // lights blinking on the beat
    if (m_drone && party && standing > 0.5f) {
        for (int i = 0; i < 3; i++) {
            const float a = t * (0.35f + 0.1f * i) + i * 2.1f;
            const float x = 2.6f * cosf(a), y = 3.4f + 0.6f * sinf(t * 0.7f + i) + 0.3f * i, z = 2.0f + 2.2f * sinf(a);
            render_obj_t* d = add(m_drone, x, y, z, a * 180 / PI, 1);
            if (d) d->rot[0] = turns(6.0f * sinf(t * 2.0f + i));
            for (int k = 0; k < 2 && nparts < (int)(sizeof(parts) / sizeof(parts[0])); k++) {
                render_particle_t* p = &parts[nparts++];
                p->pos[0]   = x + (k ? 0.25f : -0.25f) * cosf(a);
                p->pos[1]   = y - 0.04f;
                p->pos[2]   = z - (k ? 0.25f : -0.25f) * sinf(a);
                p->size     = 0.12f;
                p->colour   = k ? rgbf(0.2f, 1.0f, 0.3f) : rgbf(1.0f, 0.15f, 0.1f);
                p->strength = (uint8_t)(120 + 135 * kick);
            }
        }
    }

    // Ponies trot around the corral, and dance in the party: a jump on the
    // kick, a rear every other beat. The first one never leaves.
    const float pony_s = fit_height(m_pony, 1.35f);
    for (int i = 0; i < 3; i++) {
        const float a    = t * 0.55f + i * 2 * PI / 3;
        const float r    = PROC_CORRAL_R * 0.62f;
        const float bob  = fabsf(sinf(t * 7.0f + i)) * 0.07f + (party ? 0.25f * kick : 0.0f);
        const float rear = party && ((beat_count(t) + i) & 1) ? 18.0f * kick : 0.0f;
        render_obj_t* p  = i == 0 ? add(m_pony, PROC_CORRAL_X + cosf(a) * r, bob, PROC_CORRAL_Z + sinf(a) * r, -a * 180 / PI, pony_s)
                                  : camp(m_pony, PROC_CORRAL_X + cosf(a) * r, bob, PROC_CORRAL_Z + sinf(a) * r, -a * 180 / PI, pony_s, t);
        if (p) p->rot[0] = turns(3.0f * sinf(t * 7.0f + i) - rear);
    }

    // Bitterballen: deFEEST's catering circles the camp in the party, each on
    // its own Lissajous path, and swells on the kick
    if (m_bitter && party && standing > 0.5f) {
        const float in = smooth(song_section_at(&song, t)->start, song_section_at(&song, t)->start + 1.0f, t);
        for (int i = 0; i < 8; i++) {
            const float ph = i * 0.785f;
            const float x  = 3.2f * sinf(t * (0.31f + 0.04f * i) + ph);
            const float y  = 2.6f + 0.9f * sinf(t * (0.53f + 0.05f * i) + 2 * ph) + (1.0f - in) * 12.0f;
            const float z  = 1.5f + 2.6f * sinf(t * (0.27f + 0.03f * i) + 3 * ph);
            render_obj_t* b = add(m_bitter, x, y, z, t * 90 + i * 40, fit_height(m_bitter, 0.32f) * (1.0f + 0.25f * kick));
            if (b) b->rot[0] = turns(t * 70 + i * 30);
        }
    }

    // A tumbleweed rolls past now and then
    const float tw = fmodf(t, 20.0f);
    if (tw < 9.0f) {
        const float   x = -12 + tw * 2.8f;
        render_obj_t* w = add(m_tumble, x, fabsf(sinf(tw * 3.0f)) * 0.4f, -1.5f, 0, 1);
        if (w) w->rot[2] = turns(-x / 0.35f * 180 / PI);
    }

    camp_total = camp_props;
    t0 = now();
    render_set_particles(parts, nparts);
    render_frame(fb, objs, nobj, &light);
    t1               = now();
    stages.scene     = (uint32_t)(t1 - t0);
    stages.particles = 0;  // drawn in the tiles, with the scene
    stages.text      = 0;  // the overlay draws the text: demo_overlay
}

uint32_t demo_fade_k(uint32_t at, uint32_t total) {
    if (at >= total) return 0;
    return at + DEMO_FADE_MS > total ? (total - at) * 256 / DEMO_FADE_MS : 256;
}

void demo_fade(uint16_t* fb, ov_frame_t* f, uint32_t k) {
    if (k >= 256) return;
    for (int i = 0; i < DEMO_W * DEMO_H; i++) {
        const uint32_t c = fb[i];
        const uint32_t r = ((c >> 11) * k) >> 8, g = (((c >> 5) & 63) * k) >> 8, b = ((c & 31) * k) >> 8;
        fb[i]            = (uint16_t)((r << 11) | (g << 5) | b);
    }
    if (f != NULL)
        for (int i = 0; i < f->count; i++) f->items[i].alpha = (uint8_t)(f->items[i].alpha * k >> 8);
}
