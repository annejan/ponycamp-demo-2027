// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The pony field at night. What stands still comes from set.bin, its light
// worked out beforehand in two layers (the night, the fire); what moves is
// made here: the fire, its light and its shadows, sparks, smoke, the bulbs,
// fireworks, the grass in the wind, the camera.

#include "camp.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "crew.h"
#include "overlay.h"
#include "render.h"

#define PI 3.14159265f

static char error[96];
const char* camp_error(void) {
    return error;
}

// ---------------------------------------------------------------- the blob

#define MAX_TEX     8
#define MAX_CHUNK   96
#define MAX_CARD    1024
#define MAX_BULB    96
#define MAX_LANTERN 8

static struct {
    int            ready;
    render_tex_t   tex[MAX_TEX];
    render_chunk_t chunk[MAX_CHUNK];
    render_card_t  card[MAX_CARD];
    float          bulb[MAX_BULB][4];
    float          lantern[MAX_LANTERN][3];
    int            ntex, nchunk, ncard, nbulb, nlantern;
    // the same surfaces in another light: the set's own, the dark, the dawn
    struct {
        int          ready;
        render_tex_t tex[MAX_TEX];
        const float* k;  // 6 for each card
    } mood[3];
    float own_k[MAX_CARD][6];
    int   now;
} C;
static ov_image_t* logo;

static uint32_t u32(const uint8_t* p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static int fail(const char* why) {
    snprintf(error, sizeof(error), "%s", why);
    return -1;
}

static int load_textures(render_tex_t* out, int n, const uint8_t* b, const uint8_t* p, size_t size) {
    for (int i = 0; i < n; i++, p += 40) {
        render_tex_t* t = &out[i];
        memset(t, 0, sizeof(*t));
        t->w = (uint16_t)u32(p), t->h = (uint16_t)u32(p + 4), t->levels = (uint8_t)u32(p + 8);
        const uint32_t bytes = u32(p + 12) / 8;
        if (t->levels > RENDER_LEVELS) return fail("too many levels");
        for (int l = 0; l < t->levels; l++) {
            const uint32_t at = u32(p + 16 + l * 4);
            if (at + (size_t)(t->w >> l) * (t->h >> l) * bytes > size) return fail("a texture is cut off");
            t->level[l] = at ? b + at : NULL;
            if (!at) t->first = (uint8_t)(l + 1);
        }
    }
    return 0;
}

static int load_set(const uint8_t* b, size_t size) {
    memset(&C, 0, sizeof(C));
    if (size < 24 || memcmp(b, "PCS1", 4) != 0) return fail("not a PCS1 file");
    C.ntex = (int)u32(b + 4), C.nchunk = (int)u32(b + 8), C.ncard = (int)u32(b + 12), C.nbulb = (int)u32(b + 16);
    C.nlantern = (int)u32(b + 20);
    if ((unsigned)C.ntex > MAX_TEX || (unsigned)C.nchunk > MAX_CHUNK || (unsigned)C.ncard > MAX_CARD || (unsigned)C.nbulb > MAX_BULB ||
        (unsigned)C.nlantern > MAX_LANTERN)
        return fail("too many parts");
    const uint8_t* p = b + 24;
    if (24 + (size_t)C.ntex * 40 + (size_t)C.nchunk * 48 + (size_t)C.ncard * 64 + (size_t)C.nbulb * 16 + (size_t)C.nlantern * 12 > size)
        return fail("cut off");
    if (load_textures(C.tex, C.ntex, b, p, size) != 0) return -1;
    p += C.ntex * 40;
    for (int i = 0; i < C.nchunk; i++, p += 48) {
        render_chunk_t* c = &C.chunk[i];
        const uint32_t  v = u32(p), t = u32(p + 4), nv = u32(p + 8), nt = u32(p + 12), tex = u32(p + 16);
        if (v + (size_t)nv * 20 > size || t + (size_t)nt * 6 > size || tex >= (uint32_t)C.ntex) return fail("a chunk is cut off");
        c->verts = (const float*)(b + v), c->tris = (const uint16_t*)(b + t);
        c->nv = (uint16_t)nv, c->nt = (uint16_t)nt, c->tex = &C.tex[tex];
        c->mode = (uint8_t)u32(p + 20), c->two_sided = (uint8_t)u32(p + 24);
        memcpy(&c->density, p + 28, 4);
        memcpy(c->sphere, p + 32, 16);
    }
    memcpy(C.card, p, (size_t)C.ncard * 64), p += C.ncard * 64;
    memcpy(C.bulb, p, (size_t)C.nbulb * 16), p += C.nbulb * 16;
    memcpy(C.lantern, p, (size_t)C.nlantern * 12);
    for (int i = 0; i < C.ncard; i++) memcpy(C.own_k[i], C.card[i].k, sizeof(C.own_k[i]));
    memcpy(C.mood[0].tex, C.tex, sizeof(C.tex));
    C.mood[0].k     = &C.own_k[0][0];
    C.mood[0].ready = 1;
    C.ready         = 1;
    return 0;
}

int camp_load(int what, uint8_t* b, size_t size) {
    if (what == CAMP_SET) return load_set(b, size);
    if (!C.ready) return fail("the set comes first");
    if (what == CAMP_CREW) return crew_load(b, size) == 0 ? 0 : fail(crew_error());
    if (what == CAMP_LOGO) return (logo = overlay_image_load(b, (uint32_t)size)) != NULL ? 0 : fail("not an image");
    if (size < 12 || memcmp(b, "PCA1", 4) != 0) return fail("not a PCA1 file");
    if ((int)u32(b + 4) != C.ntex || (int)u32(b + 8) != C.ncard) return fail("made for another set.bin");
    if (12 + (size_t)C.ntex * 40 + (size_t)C.ncard * 24 > size) return fail("cut off");
    const int m = what == CAMP_DARK ? 1 : 2;
    if (load_textures(C.mood[m].tex, C.ntex, b, b + 12, size) != 0) return -1;
    for (int i = 0; i < C.ntex; i++)
        if (C.mood[m].tex[i].w == 0) C.mood[m].tex[i] = C.mood[0].tex[i];
    C.mood[m].k     = (const float*)(b + 12 + C.ntex * 40);
    C.mood[m].ready = 1;
    if (m == 2) C.mood[1].ready = 0;  // the dark may have been where the dawn is now
    return 0;
}

// All surfaces in this light: 0 the lamps, 1 the moon alone, 2 the dawn
static void set_mood(int m) {
    if (!C.mood[m].ready) m = 0;
    if (m == C.now) return;
    C.now = m;
    memcpy(C.tex, C.mood[m].tex, sizeof(C.tex));
    for (int i = 0; i < C.ncard; i++) memcpy(C.card[i].k, C.mood[m].k + i * 6, sizeof(C.card[i].k));
}

// ---------------------------------------------------------------- small maths

static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : v > hi ? hi : v;
}
static float smooth(float a, float b, float x) {
    const float t = clampf((x - a) / (b - a), 0, 1);
    return t * t * (3 - 2 * t);
}
static float mixf(float a, float b, float t) {
    return a + (b - a) * t;
}
static float frand(uint32_t i, uint32_t salt) {
    uint32_t h = i * 2654435761u ^ salt * 2246822519u;
    h          = (h ^ (h >> 15)) * 2246822519u;
    return ((h ^ (h >> 13)) & 0xFFFF) / 65535.0f;
}
static uint16_t rgbf(float r, float g, float b) {
    r = clampf(r, 0, 1), g = clampf(g, 0, 1), b = clampf(b, 0, 1);
    return (uint16_t)((uint16_t)(r * 31 + 0.5f) << 11 | (uint16_t)(g * 63 + 0.5f) << 5 | (uint16_t)(b * 31 + 0.5f));
}

// ---------------------------------------------------------------- the fire

// Noise that rises through a flame's shape, each frame anew: the hotter, the
// whiter. Small: the panel's doubling and the dither make it soft.
#define FW 40
#define FH 64
static uint16_t flame_px[FW * FH];
static uint16_t flame_pal[256];
static uint8_t  noise_t[64][64];

static void flame_init(void) {
    for (int i = 0; i < 256; i++) {
        const float h = i / 255.0f;
        flame_pal[i]  = i < 6 ? 0 : rgbf(powf(h, 0.65f) * 1.15f, powf(h, 1.65f) * 0.95f, powf(h, 4.0f) * 0.75f);
    }
    for (int i = 0; i < 64 * 64; i++) noise_t[i / 64][i & 63] = (uint8_t)(frand((uint32_t)i, 77) * 255);
}

// Smooth noise, 0..255; x and y in 24.8, wraps every 64
static inline int vnoise(int x, int y) {
    const int xi = (x >> 8) & 63, yi = (y >> 8) & 63, fx = x & 255, fy = y & 255;
    const int a = noise_t[yi][xi], b = noise_t[yi][(xi + 1) & 63], c = noise_t[(yi + 1) & 63][xi],
              d  = noise_t[(yi + 1) & 63][(xi + 1) & 63];
    const int t = a * 256 + (b - a) * fx, u = c * 256 + (d - c) * fx;
    return (t * 256 + (u - t) * fy) >> 16;
}

static void flame_frame(float t, float heat) {
    const int r1 = (int)(t * 256 * 5.5f), r2 = (int)(t * 256 * 9.5f);
    for (int y = 0; y < FH; y++) {
        const float v    = (FH - 1 - y) / (float)(FH - 1);  // 0 at the foot
        const float wide = 0.46f * powf(1.0f - v, 0.55f) * smooth(-0.14f, 0.12f, v) + 0.02f;
        const float lick = 0.10f * sinf(t * 5.1f + v * 5.0f) * v + 0.07f * sinf(t * 8.7f - v * 9.0f) * v;
        for (int x = 0; x < FW; x++) {
            const float u = (x + 0.5f) / FW - 0.5f - lick;
            const float s = 1.0f - fabsf(u) / wide;
            if (s <= 0.0f) {
                flame_px[y * FW + x] = 0;
                continue;
            }
            const int n = (vnoise(x * 46, y * 30 + r1) * 5 + vnoise(x * 105 + 999, y * 66 + r2) * 3) >> 3;
            // the noise eats more of the flame the higher it is
            const float h = (s * 1.75f + 0.25f - v * 0.95f) * heat - (n / 255.0f) * (0.55f + 1.05f * v);
            const int   i = (int)(h * 235.0f);
            flame_px[y * FW + x] = flame_pal[i < 0 ? 0 : i > 255 ? 255 : i];
        }
    }
}

// ---------------------------------------------------------------- particles

#define MAX_P 460
static render_particle_t parts[MAX_P];
static int               np;

static render_particle_t* part(float x, float y, float z, float size, uint16_t colour, float strength) {
    static render_particle_t spare;
    if (np >= MAX_P || strength <= 0.004f) return &spare;
    render_particle_t* p = &parts[np++];
    p->pos[0] = x, p->pos[1] = y, p->pos[2] = z;
    p->size     = size;
    p->colour   = colour;
    p->strength = (uint8_t)(clampf(strength, 0, 1) * 255);
    return p;
}

static void sparks_and_smoke(float t, float heat) {
    for (int i = 0; i < 54; i++) {  // embers, carried off by the wind
        const float life = 2.2f + 2.2f * frand(i, 11);
        const float age  = fmodf(t + frand(i, 12) * life, life) / life;
        const float h    = age * (3.2f + frand(i, 14) * 2.4f);
        part((frand(i, 13) - 0.5f) * 0.4f + (0.25f * sinf(t * 1.9f + i * 1.3f) + 0.5f) * age * age * 1.6f, 0.4f + h,
             (frand(i, 15) - 0.5f) * 0.4f + 0.35f * cosf(t * 1.4f + i) * age, 0.013f, rgbf(1.0f, 0.55f - 0.35f * age, 0.12f),
             (1.0f - age) * heat * (0.65f + 0.35f * sinf(t * 17 + i * 5)));
    }
    for (int i = 0; i < 13; i++) {  // smoke: the fire lights it from below, the moon higher up
        const float life = 5.5f;
        const float age  = fmodf(t + i * life / 13, life) / life;
        const float low  = expf(-age * 5.5f);
        part(0.15f * sinf(i * 2.4f) + age * age * 1.9f + 0.18f * sinf(t * 0.7f + i), 0.9f + age * 5.2f, 0.12f * cosf(i * 1.7f) + age * 0.6f,
             0.30f + 1.15f * age, rgbf(0.30f * low + 0.16f, 0.13f * low + 0.19f, 0.04f * low + 0.27f),
             smooth(0, 0.12f, age) * (1.0f - age) * 0.34f);
    }
}

static const float bulb_c[5][3] = {{1.0f, 0.62f, 0.25f}, {1.0f, 0.22f, 0.30f}, {0.30f, 1.0f, 0.42f}, {0.30f, 0.58f, 1.0f}, {1.0f, 0.86f, 0.35f}};

static void lights(float t, float kick, int beat) {
    for (int i = 0; i < C.nbulb; i++) {
        const float* b = C.bulb[i];
        const float* c = bulb_c[(int)b[3] % 5];
        const float  k = ((i + beat) % 5 == 0 ? 0.65f + 0.35f * kick : 0.62f) + 0.05f * sinf(t * 2 + i);
        part(b[0], b[1], b[2], 0.030f, rgbf(1, 0.95f, 0.85f), 1.0f);
        part(b[0], b[1], b[2], 0.15f, rgbf(c[0], c[1], c[2]), k);
    }
    for (int i = 0; i < C.nlantern; i++) {
        const float* l = C.lantern[i];
        const float  f = 0.92f + 0.08f * sinf(t * 9 + i * 2);
        part(l[0], l[1], l[2], 0.06f, rgbf(1, 0.92f, 0.7f), f);
        part(l[0], l[1], l[2], 0.42f, rgbf(1, 0.60f, 0.22f), 0.42f * f);
    }
}

// Fireworks beyond the trees: the sky, the pond and the whole field answer
typedef struct {
    float t, x, y, z;
    int   c;
} shell_t;
static const float shell_c[6][3] = {{1.0f, 0.25f, 0.45f}, {0.35f, 0.75f, 1.0f}, {1.0f, 0.78f, 0.25f}, {0.40f, 1.0f, 0.45f}, {0.75f, 0.40f, 1.0f}, {1.0f, 0.50f, 0.15f}};
#define SHELL_LIFE 2.3f
#define CLIMB      1.0f
static float flash[3];

static void shell(const shell_t* s, float t, uint32_t id) {
    const float  age = t - s->t;
    const float* c   = shell_c[s->c];
    if (age < -CLIMB || age > SHELL_LIFE) return;
    if (age < 0) {
        const float u = 1 + age / CLIMB;
        for (int i = 0; i < 6; i++) {
            const float v = fmaxf(0, u - i * 0.035f);
            part(s->x, s->y * v * (2 - v), s->z, 0.16f - 0.02f * i, rgbf(1, 0.8f, 0.5f), 0.9f - 0.14f * i);
        }
        return;
    }
    const float fade = 1 - age / SHELL_LIFE;
    const float hot  = expf(-age * 5);
    for (int i = 0; i < 62; i++) {
        const float z = 2 * frand(i, 70 + id) - 1, a = 2 * PI * frand(i, 90 + id), r = sqrtf(1 - z * z);
        const float speed = 7.0f * (0.85f + 0.3f * frand(i, 110 + id));
        for (int k = 0; k < 2; k++) {  // each star and its tail
            const float b  = fmaxf(0, age - k * 0.10f);
            const float sp = speed * (1 - expf(-b * 2.1f));
            part(s->x + cosf(a) * r * sp, s->y + z * sp - 1.1f * b * b, s->z + sinf(a) * r * sp * 0.6f, k ? 0.10f : 0.15f,
                 rgbf(mixf(c[0], 1, hot), mixf(c[1], 1, hot), mixf(c[2], 1, hot)),
                 (k ? 0.45f : 1.0f) * powf(fade, 0.8f) * (fade < 0.5f ? 0.6f + 0.4f * sinf(t * 37 + i * 3) : 1));
        }
    }
    part(s->x, s->y, s->z, 5.5f, rgbf(c[0] * 0.7f, c[1] * 0.7f, c[2] * 0.7f), 0.75f * expf(-age * 3.2f));
    for (int k = 0; k < 3; k++) flash[k] += c[k] * expf(-age * 2.4f);
}

// ---------------------------------------------------------------- the camera

typedef struct {
    float t, pos[3], at[3];
} key_t;
// x right, y up, z north; a pair of equal times is a cut
static const key_t keys[] = {
    // over the pond, just above the water
    {0.0f, {2.6f, 0.42f, -7.9f}, {0.4f, 1.15f, 0.5f}},
    {7.0f, {1.5f, 0.50f, -6.6f}, {0.0f, 1.15f, 0.5f}},
    {14.0f, {0.2f, 1.05f, -4.6f}, {0.0f, 1.0f, 0.5f}},
    // round the fire, close to those who dance
    {14.0f, {-3.3f, 1.15f, -2.2f}, {0.4f, 1.0f, 0.5f}},
    {20.0f, {-2.6f, 1.0f, -3.2f}, {0.4f, 1.0f, 0.6f}},
    {26.0f, {-0.2f, 1.0f, -3.9f}, {0.3f, 1.1f, 0.8f}},
    // from the bar, the tents behind
    {26.0f, {3.1f, 1.7f, -2.3f}, {-1.6f, 1.0f, 1.2f}},
    {32.0f, {3.4f, 2.3f, -3.3f}, {-1.2f, 1.1f, 1.2f}},
    // up and back: the whole camp, and the fireworks
    {32.0f, {1.2f, 0.75f, -6.9f}, {0.2f, 2.2f, 2.0f}},
    {39.0f, {1.0f, 1.7f, -7.4f}, {0.1f, 2.7f, 2.0f}},
    {45.0f, {0.8f, 3.2f, -8.2f}, {0.0f, 2.2f, 2.0f}},
};
#define KEYS ((int)(sizeof(keys) / sizeof(keys[0])))

static const shell_t shells[] = {
    {33.2f, 2.0f, 15.0f, 24, 0}, {34.6f, -6.0f, 13.5f, 25, 1}, {36.0f, 8.0f, 14.0f, 25, 2}, {37.2f, -1.5f, 16.5f, 24, 4},
    {38.6f, 5.0f, 13.0f, 25, 3}, {39.6f, -8.0f, 15.5f, 25, 5}, {40.6f, 1.0f, 14.0f, 24, 1}, {41.3f, 7.5f, 16.0f, 25, 0},
    {42.2f, -4.5f, 14.5f, 24, 2}, {43.0f, 3.0f, 16.0f, 24, 4}, {3.6f, -3.0f, 13.0f, 25, 2}, {9.0f, 4.0f, 14.0f, 25, 1},
};

static float catmull(float a, float b, float c, float d, float u) {
    return 0.5f * (2 * b + (c - a) * u + (2 * a - 5 * b + 4 * c - d) * u * u + (3 * b - a - 3 * c + d) * u * u * u);
}

static void camera(float t, float pos[3], float at[3]) {
    int k = 0;
    while (k < KEYS - 2 && t >= keys[k + 1].t) k++;
    if (keys[k + 1].t == keys[k].t) k++;
    const float u = clampf((t - keys[k].t) / (keys[k + 1].t - keys[k].t), 0, 1);
    // no look across a cut
    const int a = k > 0 && keys[k - 1].t < keys[k].t ? k - 1 : k, d = k + 2 < KEYS && keys[k + 2].t > keys[k + 1].t ? k + 2 : k + 1;
    for (int i = 0; i < 3; i++) {
        pos[i] = catmull(keys[a].pos[i], keys[k].pos[i], keys[k + 1].pos[i], keys[d].pos[i], u);
        at[i]  = catmull(keys[a].at[i], keys[k].at[i], keys[k + 1].at[i], keys[d].at[i], u);
    }
}

// ---------------------------------------------------------------- the frame

static void nothing_behind(uint16_t* buf, int stride, int x0, int y0, int w, int h) {
    (void)x0, (void)y0;
    for (int y = 0; y < h; y++) memset(buf + y * stride, 0, (size_t)w * 2);  // the sky covers it all
}

#define CAMP_LENGTH_MS 45000
uint32_t camp_length_ms(void) {
    return CAMP_LENGTH_MS;
}
int camp_dark_done(uint32_t t_ms) {
    return 0;
}
void camp_overlay(struct ov_frame_s* f, uint32_t t_ms) {
}
void camp_render(uint16_t* fb, uint32_t t_ms) {
    const uint32_t song_ms = t_ms;
    static int init;
    if (!init) {
        flame_init();
        init = 1;
    }
    const float t     = (t_ms % CAMP_LENGTH_MS) / 1000.0f;
    const float beats = song_ms * (128.0f / 60000.0f);  // the song's 128 a minute
    const int   beat  = (int)beats;
    const float kick  = expf(-(beats - beat) * 4.5f);

    float pos[3], at[3];
    camera(t, pos, at);
    const float  dx = at[0] - pos[0], dy = at[1] - pos[1], dz = at[2] - pos[2];
    render_cam_t cam = {{(int32_t)lroundf(pos[0] * 512), (int32_t)lroundf(pos[1] * 512), (int32_t)lroundf(pos[2] * 512)},
                        {atan2f(dy, sqrtf(dx * dx + dz * dz)) * 512 / (2 * PI), -atan2f(dx, dz) * 512 / (2 * PI), 0},
                        560};
    render_camera(&cam);
    render_set_background(nothing_behind);

    // The fire breathes: slow and quick flicker, and a push on the beat
    const float heat  = 1.0f + 0.10f * kick;
    const float flick = heat * (0.92f + 0.08f * sinf(t * 11.0f) + 0.06f * sinf(t * 6.3f + 1) + 0.05f * sinf(t * 23.0f));
    np                = 0;
    flash[0] = flash[1] = flash[2] = 0;
    flame_frame(t, heat);
    for (int i = 0; i < (int)(sizeof(shells) / sizeof(shells[0])); i++) shell(&shells[i], t, (uint32_t)i);
    lights(t, kick, beat);
    sparks_and_smoke(t, heat);
    // the glow in the air round the fire
    part(0, 0.75f, 0, 1.5f, rgbf(1.0f, 0.42f, 0.10f), 0.30f * flick);

    // The grass leans with the wind
    for (int i = 0; i < C.ncard; i++) {
        render_card_t* q = &C.card[i];
        q->lean          = q->h * (0.10f * sinf(t * 1.6f + q->pos[0] * 0.7f + q->pos[2] * 0.4f) + 0.05f * sinf(t * 4.1f + q->pos[0] * 3.0f));
    }

    render_set_t set = {
        .chunks   = C.chunk,
        .nchunks  = C.nchunk,
        .card_tex = &C.tex[C.ntex - 1],
        .cards    = C.card,
        .ncards   = C.ncard,
        .shadow_from = {0.06f * sinf(t * 9.0f), 2.5f + 0.06f * sinf(t * 13.0f), 0.06f * cosf(t * 10.0f)},
        .shadow   = 0.78f,
        .water_t  = t,
    };
    for (int k = 0; k < 3; k++) {
        set.ka[k]  = 1.0f + 0.9f * flash[k];
        set.kb[k]  = 1.0f * flick;
        set.sky[k] = 1.0f + 0.35f * flash[k];
    }
    render_set_set(&set);
    const render_glow_t glow = {{0, 0.10f, 0}, {1.25f, 1.95f * heat}, FW, FH, flame_px};
    render_set_glow(&glow);
    render_set_particles(parts, np);

    // What moves is lit here: the night from the moon's side, the fire
    render_light_t light = {
        {0.28f, 0.43f, 0.85f},
        {0.30f + 0.4f * flash[0], 0.36f + 0.4f * flash[1], 0.55f + 0.4f * flash[2]},
        {0.22f + 0.35f * flash[0], 0.24f + 0.35f * flash[1], 0.34f + 0.35f * flash[2]},
        {0, 0.75f, 0},
        {1.75f * flick, 1.02f * flick, 0.42f * flick},
        8.5f,
        {0, 0, 0}, 0, 0,
    };
    static render_obj_t objs[RENDER_MAX_OBJECTS];
    const int           n = crew_place(objs, RENDER_MAX_OBJECTS, t, beats);
    render_frame(fb, objs, n, &light);
}
