// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The pony field at night. What stands still comes from set.bin, its light
// worked out beforehand in two layers (the night, the fire); what moves is
// made here: the fire, its light and its shadows, sparks, smoke, the bulbs,
// fireworks, the grass in the wind, the camera.

#include "camp.h"

#include "fastmath.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crew.h"
#include "sfx.h"
#include "meter.h"
#include "moves.h"
#include "overlay.h"
#include "render.h"

#define PI 3.14159265f

// The big tables stay out of the badge's internal RAM: the tiles need it
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
static void* big_alloc(size_t n) {
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
#else
#include <stdlib.h>
static void* big_alloc(size_t n) {
    return malloc(n);
}
#endif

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
    stage_tex_t   tex[MAX_TEX];
    stage_chunk_t chunk[MAX_CHUNK];
    stage_card_t* card;        // MAX_CARD
    float          bulb[MAX_BULB][4];
    float          lantern[MAX_LANTERN][3];
    int            ntex, nchunk, ncard, nbulb, nlantern;
    // the same surfaces in another light: the set's own, the dark, the dawn
    struct {
        int          ready;
        stage_tex_t tex[MAX_TEX];
        const float* k;  // 6 for each card
    } mood[3];
    float (*own_k)[6];          // MAX_CARD
    float ground[41][41];
    int   now;  // the mood
} C;
static stage_actor_t* const* frame_actors;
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

static int load_textures(stage_tex_t* out, int n, const uint8_t* b, const uint8_t* p, size_t size) {
    for (int i = 0; i < n; i++, p += 40) {
        stage_tex_t* t = &out[i];
        memset(t, 0, sizeof(*t));
        t->w = (uint16_t)u32(p), t->h = (uint16_t)u32(p + 4), t->levels = (uint8_t)u32(p + 8);
        const uint32_t bytes = u32(p + 12) / 8;
        if (t->levels > STAGE_LEVELS) return fail("too many levels");
        for (int l = 0; l < t->levels; l++) {
            const uint32_t at = u32(p + 16 + l * 4);
            if (at != 0 && at + (size_t)(t->w >> l) * (t->h >> l) * bytes > size) return fail("a texture is cut off");
            t->level[l] = at ? b + at : NULL;
            if (!at) t->first = (uint8_t)(l + 1);
        }
    }
    return 0;
}

// The tufts' pictures are empty at the top: leave that part out
static void trim_cards(void) {
    const stage_tex_t* t = &C.tex[C.ntex - 1];
    const uint32_t*    px = t->level[0];
    for (int i = 0; px != NULL && i < C.ncard; i++) {
        stage_card_t* q   = &C.card[i];
        const int     x0  = (int)q->u0, x1 = (int)q->u1, y1 = (int)q->v1;
        int           top = (int)q->v0, empty = 1;
        for (int j = 0; j < i; j++)  // one of its kind was there before: only v0 was moved
            if (C.card[j].u0 == q->u0 && C.card[j].v1 == q->v1) {
                top = (int)C.card[j].v0 + 3, empty = 0;
                break;
            }
        for (; empty && top < y1; top++)
            for (int x = x0; x < x1; x++)
                if (px[top * t->w + x]) {
                    empty = 0;
                    top--;
                    break;
                }
        top -= 3;  // the small levels spread a little
        if (top <= (int)q->v0) continue;
        q->h *= (q->v1 - top) / (q->v1 - q->v0);
        q->v0 = (float)top;
    }
}

static int load_set(uint8_t* b, size_t size) {
    memset(&C, 0, sizeof(C));
    C.card  = big_alloc(MAX_CARD * sizeof(C.card[0]));
    C.own_k = big_alloc(MAX_CARD * sizeof(C.own_k[0]));
    if (C.card == NULL || C.own_k == NULL) return fail("no memory");
    if (size < 24 || memcmp(b, "PCS3", 4) != 0) return fail("not a PCS3 file");
    C.ntex = (int)u32(b + 4), C.nchunk = (int)u32(b + 8), C.ncard = (int)u32(b + 12), C.nbulb = (int)u32(b + 16);
    C.nlantern = (int)u32(b + 20);
    if ((unsigned)C.ntex > MAX_TEX || (unsigned)C.nchunk > MAX_CHUNK || (unsigned)C.ncard > MAX_CARD || (unsigned)C.nbulb > MAX_BULB ||
        (unsigned)C.nlantern > MAX_LANTERN)
        return fail("too many parts");
    const uint8_t* p = b + 24;
    if (24 + (size_t)C.ntex * 40 + (size_t)C.nchunk * 48 + (size_t)C.ncard * 64 + (size_t)C.nbulb * 16 + (size_t)C.nlantern * 12 + sizeof(C.ground) > size)
        return fail("cut off");
    if (load_textures(C.tex, C.ntex, b, p, size) != 0) return -1;
    p += C.ntex * 40;
    for (int i = 0; i < C.nchunk; i++, p += 48) {
        stage_chunk_t* c = &C.chunk[i];
        const uint32_t  v = u32(p), t = u32(p + 4), nv = u32(p + 8), nt = u32(p + 12), tex = u32(p + 16);
        if (v + (size_t)nv * 20 > size || t + (size_t)nt * 6 > size || tex >= (uint32_t)C.ntex) return fail("a chunk is cut off");
        c->verts = (const float*)(b + v), c->quads = (const uint16_t*)(b + t);
        c->nv = (uint16_t)nv, c->nt = (uint16_t)nt, c->tex = &C.tex[tex];
        c->mode = (uint8_t)u32(p + 20), c->two_sided = (uint8_t)u32(p + 24);
        c->nq = (uint16_t)stage_pair((uint16_t*)(b + t), (int)nt, (const float(*)[5])(b + v), 0.03f, 1.0f);
        c->nt = (uint16_t)(nt - c->nq * 2u);
        memcpy(&c->density, p + 28, 4);
        memcpy(c->sphere, p + 32, 16);
    }
    memcpy(C.card, p, (size_t)C.ncard * 64), p += C.ncard * 64;
    trim_cards();
    memcpy(C.bulb, p, (size_t)C.nbulb * 16), p += C.nbulb * 16;
    memcpy(C.lantern, p, (size_t)C.nlantern * 12), p += C.nlantern * 12;
    memcpy(C.ground, p, sizeof(C.ground));
    for (int i = 0; i < C.ncard; i++) memcpy(C.own_k[i], C.card[i].k, sizeof(C.own_k[i]));
    memcpy(C.mood[0].tex, C.tex, sizeof(C.tex));
    C.mood[0].k     = &C.own_k[0][0];
    C.mood[0].ready = 1;
    C.ready         = 1;
    return 0;
}

// The actors' colours in the light of a mood
static void dress(int mood) {
    static const float night[3][3] = {{0.91f, 0.95f, 1.21f}, {0.67f, 0.82f, 1.16f}, {1.14f, 0.87f, 0.74f}};
    static const float fire[3]     = {1.35f, 0.79f, 0.32f};
    if (crew_ready()) stage_actor_texture(mood, crew_texture(), night[mood], fire);
}

int camp_load(int what, uint8_t* b, size_t size) {
    if (what == CAMP_SET) return load_set(b, size);
    if (!C.ready && what != CAMP_LOGO) return fail("the set comes first");
    if (what == CAMP_CREW) {
        if (crew_load(b, size) != 0) return fail(crew_error());
        for (int m = 0; m < 3; m++) dress(m);  // the dawn's too: no time for it later
        return 0;
    }
    if (what == CAMP_LOGO) return (logo = overlay_image_load(b, (uint32_t)size)) != NULL ? 0 : fail("not an image");
    if (size < 12 || memcmp(b, "PCA3", 4) != 0) return fail("not a PCA3 file");
    if ((int)u32(b + 4) != C.ntex || (int)u32(b + 8) != C.ncard) return fail("made for another set.bin");
    if (12 + (size_t)C.ntex * 40 + (size_t)C.ncard * 24 > size) return fail("cut off");
    const int m = what == CAMP_DARK ? 1 : 2;
    if (load_textures(C.mood[m].tex, C.ntex, b, b + 12, size) != 0) return -1;
    for (int i = 0; i < C.ntex; i++)
        if (C.mood[m].tex[i].w == 0) C.mood[m].tex[i] = C.mood[0].tex[i];
    C.mood[m].k     = (const float*)(b + 12 + C.ntex * 40);
    C.mood[m].ready = 1;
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

static float maxf(float a, float b) {  // fmaxf is a call into the library
    return a > b ? a : b;
}
static float minf(float a, float b) {
    return a < b ? a : b;
}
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

// The ground's height at x, z
static float ground(float x, float z) {
    const float a = clampf((x + 10) * 2, 0, 39.99f), b = clampf((z + 10) * 2, 0, 39.99f);
    const int   i = (int)a, j = (int)b;
    const float u = a - i, v = b - j;
    return mixf(mixf(C.ground[j][i], C.ground[j][i + 1], u), mixf(C.ground[j + 1][i], C.ground[j + 1][i + 1], u), v);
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

// How much of everything there is now; worked out once a frame by state()
static struct {
    float t, b;         // seconds, beats
    float fire;         // the flames, 0 to 1 and a bit
    float glow;         // what is left when they are gone: embers
    float lamps;        // bulbs and lanterns
    float lamps_at;     // when they came on, for the run along the wire
    float flies;        // fireflies
    float fade;         // the whole picture
    float eye[3];       // where the camera is
    int   mood;         // 0 the lamps, 1 the moon alone, 2 the dawn
} N;

static void sparks_and_smoke(float t) {
    const float k = N.fire;
    if (k > 0.05f)
        for (int i = 0; i < 54; i++) {  // embers, carried off by the wind
            const float life = 2.2f + 2.2f * frand(i, 11);
            const float age  = fmodf(t + frand(i, 12) * life, life) / life;
            const float h    = age * (3.2f + frand(i, 14) * 2.4f);
            part((frand(i, 13) - 0.5f) * 0.4f + (0.25f * sinf(t * 1.9f + i * 1.3f) + 0.5f) * age * age * 1.6f, 0.4f + h,
                 (frand(i, 15) - 0.5f) * 0.4f + 0.35f * cosf(t * 1.4f + i) * age, 0.013f, rgbf(1.0f, 0.55f - 0.35f * age, 0.12f),
                 (1.0f - age) * k * (0.65f + 0.35f * sinf(t * 17 + i * 5)) * N.fade);
        }
    const float smoke = clampf(k + N.glow * 0.6f, 0, 1) * N.fade;
    if (smoke > 0.05f)
        for (int i = 0; i < 13; i++) {  // smoke: the fire lights it from below, the moon higher up
            const float life = 5.5f;
            const float age  = fmodf(t + i * life / 13, life) / life;
            const float low  = expf(-age * 5.5f) * clampf(k, 0.15f, 1);
            part(0.15f * sinf(i * 2.4f) + age * age * 1.9f + 0.18f * sinf(t * 0.7f + i), 0.9f + age * 5.2f, 0.12f * cosf(i * 1.7f) + age * 0.6f,
                 0.30f + 1.15f * age, rgbf(0.30f * low + 0.16f, 0.13f * low + 0.19f, 0.04f * low + 0.27f),
                 smooth(0, 0.12f, age) * (1.0f - age) * 0.34f * smoke);
        }
    if (N.glow > 0.02f) {  // the embers in the ashes
        const float g = N.glow * N.fade * (0.8f + 0.2f * sinf(t * 2.2f));
        part(0, 0.22f, 0, 0.55f, rgbf(1.0f, 0.30f, 0.05f), 0.7f * g);
        for (int i = 0; i < 14; i++)
            part((frand(i, 41) - 0.5f) * 0.55f, 0.10f + 0.2f * frand(i, 42), (frand(i, 43) - 0.5f) * 0.55f, 0.035f, rgbf(1.0f, 0.45f, 0.1f),
                 g * (0.5f + 0.5f * sinf(t * (1 + 2 * frand(i, 44)) + i)));
    }
}

static const float bulb_c[5][3] = {{1.0f, 0.62f, 0.25f}, {1.0f, 0.22f, 0.30f}, {0.30f, 1.0f, 0.42f}, {0.30f, 0.58f, 1.0f}, {1.0f, 0.86f, 0.35f}};

static void lights(float t, float kick, int beat) {
    if (N.lamps <= 0) return;
    for (int i = 0; i < C.nbulb; i++) {
        const float* b  = C.bulb[i];
        const float* c  = bulb_c[(int)b[3] % 5];
        const float  on = smooth(0, 0.12f, t - N.lamps_at - i * 0.022f) * N.lamps * N.fade;  // they come on one by one
        const float  k  = ((i + beat) % 5 == 0 ? 0.65f + 0.35f * kick : 0.62f) + 0.05f * sinf(t * 2 + i);
        part(b[0], b[1], b[2], 0.030f, rgbf(1, 0.95f, 0.85f), on);
        part(b[0], b[1], b[2], 0.15f, rgbf(c[0], c[1], c[2]), k * on);
    }
    for (int i = 0; i < C.nlantern; i++) {
        const float* l = C.lantern[i];
        const float  f = (0.92f + 0.08f * sinf(t * 9 + i * 2)) * N.lamps * N.fade;
        part(l[0], l[1], l[2], 0.06f, rgbf(1, 0.92f, 0.7f), f);
        part(l[0], l[1], l[2], 0.42f, rgbf(1, 0.60f, 0.22f), 0.42f * f);
    }
}

// Fireflies: over the pond and round the pony, and at the end over everybody
static void fireflies(float t, float x, float z, float wide, float high) {
    for (int i = 0; i < 70; i++) {
        const float k = N.flies * 70 - i;
        if (k <= 0) break;
        const float a = frand(i, 51) * 6.28f, r = wide * sqrtf(frand(i, 52));
        const float w = 0.35f + 0.4f * frand(i, 53);
        const float px = x + r * cosf(a) + 0.5f * sinf(t * w + i) + 0.2f * sinf(t * w * 2.7f + i * 3);
        const float pz = z + r * sinf(a) + 0.5f * cosf(t * w * 0.9f + i * 2);
        const float py = ground(px, pz) + 0.25f + high * frand(i, 54) + 0.2f * sinf(t * w * 1.7f + i * 5);
        const float ex = px - N.eye[0], ey = py - N.eye[1], ez = pz - N.eye[2];
        if (ex * ex + ey * ey + ez * ez < 1.2f) continue;  // not on the lens
        const float g  = clampf(sinf(t * (0.8f + frand(i, 55)) + i * 1.9f) * 1.6f, 0, 1) * clampf(k, 0, 1) * N.fade;
        part(px, py, pz, 0.016f, rgbf(1.0f, 1.0f, 0.6f), g);
        part(px, py, pz, 0.085f, rgbf(0.65f, 1.0f, 0.15f), 0.6f * g);
    }
}

// ---------------------------------------------------------------- the story

#include "story_song.h"  // when the song does what: T_..., and its words

// --------------------------------------------------------- flying by hand

static struct {
    int      on, fresh;
    uint32_t last;                // ms; 0: not yet
    float    time;                // seconds in the air
    float    pos[3], yaw, pitch;  // the eye
    float    v[5];                // how fast it goes: it glides
    float    pony[2], pony_yaw, steps, pony_v, wary;  // she keeps her distance
} fly;
static float wary_was;  // the pony, a picture ago: for her whinny
static float film_yaw, film_pitch;  // the last picture's camera

// What stands in the camp, in cells of 25 cm: a bit for each 25 cm up
#define CELLS 72
static uint32_t* solid;
static void solid_init(void) {
    solid = big_alloc(CELLS * CELLS * sizeof(*solid));
    if (solid == NULL) return;
    memset(solid, 0, CELLS * CELLS * sizeof(*solid));
    for (int i = 0; i < C.nchunk; i++) {
        const stage_chunk_t* c = &C.chunk[i];
        if (c->mode != STAGE_OPAQUE) continue;
        const uint16_t* ix = c->quads;
        for (int n = 0; n < c->nq * 2 + c->nt; n++) {
            static const uint8_t half[2][3] = {{0, 1, 2}, {0, 2, 3}};
            const uint16_t*      q = n < c->nq * 2 ? ix + (n >> 1) * 4 : ix + c->nq * 4 + (n - c->nq * 2) * 3;
            const uint8_t*       h = half[n < c->nq * 2 ? n & 1 : 0];
            const float *a = c->verts + q[h[0]] * 5, *b = c->verts + q[h[1]] * 5, *d = c->verts + q[h[2]] * 5;
            float u[3], w[3], uu = 0, ww = 0, uw = 0, e = 0;
            for (int k = 0; k < 3; k++) u[k] = b[k] - a[k], w[k] = d[k] - a[k], uu += u[k] * u[k], ww += w[k] * w[k], uw += u[k] * w[k], e += (d[k] - b[k]) * (d[k] - b[k]);
            const float most = maxf(maxf(uu, ww), e), area = sqrtf(maxf(0, uu * ww - uw * uw));
            if (area < 0.05f * sqrtf(most)) continue;  // wires, ropes and thin poles: one slips past
            const int s = 1 + (int)(sqrtf(most) / 0.15f);
            for (int j = 0; j <= s; j++)
                for (int k = 0; k <= s - j; k++) {
                    const float f = (float)j / s, g = (float)k / s;
                    const int   x = (int)((a[0] + u[0] * f + w[0] * g + 9) * 4), y = (int)((a[1] + u[1] * f + w[1] * g) * 4), z = (int)((a[2] + u[2] * f + w[2] * g + 9) * 4);
                    if (x >= 0 && x < CELLS && z >= 0 && z < CELLS && y >= 1 && y < 32) solid[z * CELLS + x] |= 1u << y;
                }
        }
    }
}
// How much is in the way round a point: the near plane's corners are 30 cm from the eye
static int blocked(const float p[3]) {
    const float far = p[0] * p[0] + p[2] * p[2];
    if (far > 8.2f * 8.2f || p[1] > 5.2f || p[1] < ground(p[0], p[2]) + 0.30f || p[1] < 0.22f) return 1000;
    int n = 0;
    for (int i = 0; solid != NULL && i < 27; i++) {
        const int x = (int)((p[0] + (i % 3 - 1) * 0.26f + 9) * 4), y = (int)((p[1] + (i / 3 % 3 - 1) * 0.22f) * 4), z = (int)((p[2] + (i / 9 - 1) * 0.26f + 9) * 4);
        if (x >= 0 && x < CELLS && z >= 0 && z < CELLS && y >= 0 && y < 32) n += solid[z * CELLS + x] >> y & 1;
    }
    return n;
}
// Each way on its own: along a tent, not stuck to it; out of one is always possible
static void fly_by(const float go[3]) {
    for (int i = 0; i < 3; i++) {
        const float was = fly.pos[i];
        const int   n   = blocked(fly.pos);
        fly.pos[i] += go[i];
        const int m = blocked(fly.pos);
        if (m > 0 && m >= n) fly.pos[i] = was;
    }
}

int camp_flying(void) {
    return fly.on;
}
void camp_fly(int on) {
    if (on == fly.on) return;
    memset(&fly, 0, sizeof(fly));
    wary_was = 0;
    if (!on) return;
    if (solid == NULL) solid_init();
    fly.on = 1;
    memcpy(fly.pos, N.eye, sizeof(fly.pos));
    fly.pos[1] = maxf(fly.pos[1], ground(fly.pos[0], fly.pos[2]) + 0.4f);
    fly.yaw = film_yaw, fly.pitch = film_pitch;
    fly.pony[0] = -0.55f, fly.pony[1] = -1.80f, fly.pony_yaw = 0.3f;
}
void camp_fly_look(float yaw, float pitch) {
    fly.yaw += yaw, fly.pitch = clampf(fly.pitch + pitch, -1.2f, 0.76f);  // the sky has a hole from 74 degrees up
}
void camp_fly_move(uint32_t now_ms, float ahead, float right, float up, float turn, float look) {
    const float dt = fly.last ? clampf((now_ms - fly.last) / 1000.0f, 0, 0.1f) : 0, want[5] = {ahead * 3.0f, right * 2.4f, up * 1.8f, turn * 1.7f, look * 1.1f};
    fly.last = now_ms, fly.time += dt;
    for (int i = 0; i < 5; i++) fly.v[i] += (want[i] - fly.v[i]) * (1 - expf(-dt * 6));
    camp_fly_look(fly.v[3] * dt, fly.v[4] * dt);
    const float s = sinf(fly.yaw), c = cosf(fly.yaw), go[3] = {(s * fly.v[0] + c * fly.v[1]) * dt, (fly.v[2] + fly.v[0] * sinf(fly.pitch)) * dt, (c * fly.v[0] - s * fly.v[1]) * dt};
    fly_by(go);
    // at the edge the sky is lower: from high up one would see where the world ends
    const float over = fly.pos[1] - 5.2f + 0.55f * maxf(0, sqrtf(fly.pos[0] * fly.pos[0] + fly.pos[2] * fly.pos[2]) - 4.5f);
    if (over > 0) fly_by((const float[3]){0, -over * minf(1, dt * 8), 0});
    // who moves, and the fire, push the eye aside
    for (int i = -1; i < CREW_COUNT; i++) {
        float mid[3] = {0, 0, 0}, r = 0.85f, tall = 1.2f;
        if (i >= 0 && !crew_body(i, mid, &r, &tall)) continue;
        mid[1] = clampf(fly.pos[1], mid[1], mid[1] + tall);
        const float d[3] = {fly.pos[0] - mid[0], fly.pos[1] - mid[1], fly.pos[2] - mid[2]}, l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (l >= r || l < 0.01f) continue;
        const float k = (r - l) / l * minf(1, dt * 8), out[3] = {d[0] * k, d[1] * k, d[2] * k};
        fly_by(out);
    }
    // The pony: somebody near and low makes her stop and look; nearer, and she
    // steps back, a little way round the fire. Alone again she comes back.
    const float ex = fly.pos[0] - fly.pony[0], ez = fly.pos[2] - fly.pony[1], d = sqrtf(ex * ex + ez * ez) + 0.01f;
    const int   low = fly.pos[1] < 2.4f;
    fly.wary += ((low ? 1 - smooth(2.2f, 3.0f, d) : 0) - fly.wary) * (1 - expf(-dt * 5));
    float wx = 0, wz = 0;
    if (low && d < 1.45f) wx = -ex / d, wz = -ez / d;
    else if (d > 2.6f || !low) {
        const float hx = -0.55f - fly.pony[0], hz = -1.80f - fly.pony[1], h = sqrtf(hx * hx + hz * hz);
        if (h > 0.08f) wx = hx / h, wz = hz / h;
    }
    const float nx = fly.pony[0] + wx * dt * 0.8f, nz = fly.pony[1] + wz * dt * 0.8f, fire = sqrtf(nx * nx + nz * nz);
    const int   free = fire > 1.75f && nx > -2.2f && nx < 0.35f && nz > -3.0f && nz < -1.2f;
    const float v = (wx != 0 || wz != 0) && free ? 1 : 0;
    if (v > 0) fly.pony[0] = nx, fly.pony[1] = nz, fly.steps += dt * 0.8f / 0.55f * (wx * sinf(fly.pony_yaw) + wz * cosf(fly.pony_yaw) < 0 ? -1 : 1);
    fly.pony_v += (v - fly.pony_v) * (1 - expf(-dt * 8));
}
// How far to turn a head to see the eye, when it is near
static float glance(float x, float z, float yaw, float near, float most) {
    if (!fly.on) return 0;
    const float dx = fly.pos[0] - x, dz = fly.pos[2] - z, d = sqrtf(dx * dx + dz * dz);
    float       a = fmodf(atan2f(dx, dz) - yaw + 5 * PI, 2 * PI) - PI;
    // right behind its back it cannot choose a side
    return clampf(a, -most, most) * (1 - smooth(2.6f, 3.1f, fabsf(a))) * (1 - smooth(near * 0.7f, near, d));
}

// Where they stand when they dance: round the fire, the side to the pond open
static const struct {
    float deg, r;  // from the north, clockwise
    int   style;
    float from[2];  // and where each comes from at the start
} place[PEOPLE] = {
    {-118, 1.95f, 0, {-5.0f, -0.4f}},  // Ann, who lights the fire
    {-78, 2.00f, 1, {-5.2f, 0.8f}},    {-42, 1.95f, 3, {-3.0f, 3.2f}}, {-14, 1.90f, 2, {-1.8f, 4.0f}},
    {18, 1.95f, 4, {1.6f, 4.4f}},      {50, 2.00f, 0, {3.0f, 3.6f}},  {86, 1.95f, 1, {3.6f, 2.2f}},
    {122, 1.95f, 2, {4.2f, 0.2f}},
};
#define PONY_A -2.95f, -5.0f   // alone, on the bank
#define PONY_B -3.35f, -3.15f  // behind the lantern, looking
#define PONY_C -1.45f, -2.55f  // where she stamps
#define PONY_D -0.55f, -1.80f  // in the circle

static float turn(float from, float to, float k) {
    float d = fmodf(to - from + 3 * PI, 2 * PI);
    if (d < 0) d += 2 * PI;
    return from + (d - PI) * k;
}

// Walks from a to b between t0 and t1; returns how fast, 0 to 1
static float walk(float t, float t0, float t1, const float a[2], const float b[2], float pos[2], float* yaw, float* steps) {
    const float u = clampf((t - t0) / (t1 - t0), 0, 1), k = smooth(0, 1, u);
    const float dx = b[0] - a[0], dz = b[1] - a[1], len = sqrtf(dx * dx + dz * dz);
    pos[0] = a[0] + dx * k, pos[1] = a[1] + dz * k;
    if (u > 0 && u < 1) *yaw = atan2f(dx, dz);
    *steps = len * k / 0.55f;
    return u > 0 && u < 1 ? clampf(6 * u * (1 - u), 0, 1) : 0;
}

static void people(float t, float b) {
    for (int i = 0; i < PEOPLE; i++) {
        const float a = place[i].deg * PI / 180, s = i * 0.125f + 0.06f;
        const float to[2] = {place[i].r * sinf(a), place[i].r * cosf(a)};
        float       pos[2], yaw = a + PI, steps;
        pose_t      p, q;
        if (t >= T_DAWN) {                        // asleep where they fell
            static const float bed[PEOPLE][3] = {{-1.9f, -0.2f, 0.5f}, {2.1f, 0.5f, -1.8f}, {-1.6f, 1.4f, 2.4f}, {-2.15f, -1.75f, 1}, {0.9f, 1.9f, 0.4f},
                                                 {2.1f, -1.65f, 1},    {1.8f, 1.5f, 1.2f},  {-0.4f, 2.2f, 3.0f}};
            if (i == 3 || i == 5) {
                move_sit(&p, t * 0.4f, s);  // against a log, the chin on the chest
                p.lift[1] -= 0.42f, p.j[P_HEAD].a[0] = 0.75f, p.j[P_HEAD].a[1] = 0.2f, p.j[P_TORSO].a[0] = -0.1f;
                crew_add(i, bed[i][0], ground(bed[i][0], bed[i][1]), bed[i][1], i == 3 ? 0.9f : -0.9f, &p);
            } else {
                move_sleep(&p, t, s);
                crew_add(i, bed[i][0], ground(bed[i][0], bed[i][1]), bed[i][1], bed[i][2], &p);
            }
            continue;
        }
        const float arrive = i == 0 ? T_SPARK - 8 : T_GATHER + (i * 5 % 8) * 0.55f;
        if (t < arrive) continue;  // in the tent still
        const float moving = walk(t, arrive, arrive + 4.5f + 2 * s, place[i].from, to, pos, &yaw, &steps);
        if (moving > 0) {
            move_walk(&p, steps);
            move_stand(&q, t, s);
            pose_mix(&p, &q, &p, moving);
        } else if (i == 0 && t < T_FIRE) {
            pos[0] = 0.85f * sinf(a), pos[1] = 0.85f * cosf(a);
            walk(t, arrive, arrive + 5, place[i].from, pos, pos, &yaw, &steps);
            yaw = a + PI;
            move_crouch(&p, t);
        } else if (t < T_FIRE) {
            move_stand(&p, t, s);
        } else if (t < T_FIRE + 1.2f) {  // the flames leap up, so do they
            move_startle(&p, t, s);
            move_dance(&q, 2, b, s);
            pose_mix(&p, &p, &q, smooth(T_FIRE + 0.5f, T_FIRE + 1.2f, t));
        } else if (t < T_CUT || (t >= T_BACK && t < T_OUTRO)) {
            // each changes steps now and then; the second time round they all know the same one
            const int again = t >= T_BACK, part_ = (int)(b / 16);
            const int style = again && part_ % 2 == 0 ? 0 : (place[i].style + part_ + i * (part_ & 1)) % 5;
            move_dance(&p, style, again ? b : b + (i % 3 == 2 ? 1 : 0), s);
        } else if (t < T_STOMP) {
            move_startle(&p, t - T_CUT, s);
        } else if (t < T_BACK) {  // one after the other they hear her, turn round and join
            const float join = T_STOMP + 5 + i * 0.9f;
            move_stand(&q, t, s);
            move_stomp(&p, t < T_HUSH ? b : 200.5f, s, 1);
            pose_mix(&p, &q, &p, smooth(join, join + 0.8f, t));
            yaw = turn(yaw, atan2f(-1.45f - to[0], -2.55f - to[1]), smooth(join - 2, join - 1.2f, t));
        } else {  // the last song: swaying, then sitting
            move_dance(&p, 4, b * 0.5f, s);
            move_stand(&q, t, s);
            pose_mix(&p, &p, &q, 0.45f);
        }
        p.j[P_HEAD].a[1] += glance(pos[0], pos[1], yaw, 2.6f, 1.0f);
        crew_add(i, pos[0], ground(pos[0], pos[1]), pos[1], yaw, &p);
    }
}

static void pony(float t, float b) {
    static const float A[2] = {PONY_A}, B[2] = {PONY_B}, Cc[2] = {PONY_C}, D[2] = {PONY_D};
    float  pos[2], yaw, steps, v;
    pose_t p;
    if (fly.on) {
        pose_t q;
        yaw = fly.pony_yaw + 0.25f * sinf(b * PI / 8) * (1 - fly.wary);
        move_horse(&p, t, 0.2f, 0, 0);
        move_horse_dance(&p, b);
        move_horse(&q, t, 0.2f, glance(fly.pony[0], fly.pony[1], yaw, 4, 1.3f), 0.1f * sinf(t * 0.9f));  // it must be something
        pose_mix(&p, &p, &q, clampf(maxf(fly.wary, fly.pony_v), 0, 1));
        move_horse_walk(&p, fly.steps, fly.pony_v);
        crew_add(PONY, fly.pony[0], ground(fly.pony[0], fly.pony[1]), fly.pony[1], yaw, &p);
        return;
    }
    if (t >= T_DAWN) {  // asleep with the others
        move_horse_sleep(&p, t);
        crew_add(PONY, -0.75f, ground(-0.75f, -1.7f), -1.7f, 0.9f, &p);
        return;
    }
    if (t < T_CUT) {  // two shy walks, each ends in a stop and a look
        const float half[2] = {(A[0] + B[0]) / 2, (A[1] + B[1]) / 2};
        yaw = 0.50f;
        if (t < T_CREEP + 3.4f) {
            v = walk(t, T_CREEP + 0.2f, T_CREEP + 2.4f, A, half, pos, &yaw, &steps);
        } else {
            v = walk(t, T_CREEP + 3.4f, T_CREEP + 5.6f, half, B, pos, &yaw, &steps);
            if (v == 0) yaw = turn(0.1f, atan2f(-B[0], -B[1]), smooth(T_CREEP + 5.4f, T_CREEP + 6.2f, t));
        }
        // her head: down at the grass, up when something glows
        const float graze = smooth(T_VERSE + 2, T_VERSE + 3.5f, t) * (1 - smooth(T_SPARK - 1.2f, T_SPARK - 0.6f, t));
        const float shy   = smooth(T_CREEP + 2.3f, T_CREEP + 2.6f, t) * (1 - smooth(T_CREEP + 3.1f, T_CREEP + 3.4f, t));
        move_horse(&p, t, 0.2f, 0.35f * sinf(t * 0.5f) * (1 - graze) - 0.8f * shy, 0.85f * graze + 0.25f * shy);
        move_horse_walk(&p, steps, v);
        if (t > T_CREEP + 6.2f) p.j[H_NECK].a[0] += 0.08f * sinf(PI * b);  // she cannot help nodding along
    } else if (t < T_STOMP) {  // in the dark: up with the head, and then she walks to the middle
        yaw = atan2f(-B[0], -B[1]);
        v   = walk(t, T_STOMP - 3.2f, T_STOMP - 0.4f, B, Cc, pos, &yaw, &steps);
        if (v == 0 && t > T_STOMP - 1) yaw = atan2f(-Cc[0], -Cc[1]);
        move_horse(&p, t, 0.2f, 0.7f * sinf(t * 1.7f) * (1 - v), -0.05f);
        move_horse_walk(&p, steps, v);
    } else if (t < T_BACK) {  // one hoof on the ground: on each beat
        const float f = b - floorf(b);
        pos[0] = Cc[0], pos[1] = Cc[1], yaw = atan2f(-Cc[0], -Cc[1]);
        move_horse(&p, t, 0.2f, 0, 0);
        move_horse_stamp(&p, t < T_HUSH ? powf(sinf(PI * clampf(f * 1.15f - 0.15f, 0, 1)), 0.7f) : smooth(T_HUSH, T_HUSH + 0.3f, t));
    } else {
        v = walk(t, T_BACK, T_BACK + 2, Cc, D, pos, &yaw, &steps);
        if (v == 0) yaw = 0.3f + 0.25f * sinf(b * PI / 8);
        move_horse(&p, t, 0.2f, 0, 0);
        move_horse_walk(&p, steps, v);
        if (v == 0 && t < T_OUTRO) move_horse_dance(&p, b);
        // up on her hind legs at the high points
        for (int i = 0; i < 3; i++) {
            const float u = (t - T_REAR[i]) / 1.6f;
            if (u > 0 && u < 1) move_horse_rear(&p, sinf(PI * u));
        }
    }
    crew_add(PONY, pos[0], ground(pos[0], pos[1]), pos[1], yaw, &p);
}

#define GOAT_X 4.35f
#define GOAT_Z -3.25f
static void others(float t, float b) {
    pose_t     p;
    const int  party = (t >= T_FIRE && t < T_CUT) || (t >= T_BACK && t < T_OUTRO);
    // the two who know how this goes: behind the fence, later among the people
    for (int i = 0; i < 2; i++) {
        float x = i ? 7.1f : 6.1f, z = i ? -2.0f : -2.55f, yaw = atan2f(-x, -z);
        if (t >= T_BACK) x = i ? 3.35f : 2.65f, z = i ? -1.75f : -2.55f, yaw = atan2f(-x, -z);
        if (t >= T_DAWN) {
            move_horse(&p, t * 0.6f, i * 0.5f + 0.1f, 0.2f, 1);  // breakfast
            x = i ? 3.9f : 3.0f, z = i ? -1.2f : -2.5f, yaw = i ? 2.6f : -2.2f;
        } else {
            move_horse(&p, t, i * 0.5f + 0.1f, 0.3f * sinf(t * 0.6f + i * 2), t < T_SPARK ? 0.9f : 0);
            if (party) move_horse_dance(&p, b + i);
        }
        p.j[H_NECK].a[1] += 0.45f * glance(x, z, yaw, 3, 1.2f), p.j[H_HEAD].a[1] += 0.55f * glance(x, z, yaw, 3, 1.2f);
        crew_add(i ? PATCH : BROWN, x, ground(x, z), z, yaw, &p);
    }
    // the goat and the cable
    const float gy = ground(GOAT_X, GOAT_Z);
    if (t < T_DAWN) crew_add(POWER, 4.45f, ground(4.45f, -0.75f), -0.75f, PI, NULL);
    if (t < T_CUT) crew_add(CABLE, 4.40f, gy, -0.75f, PI, NULL);
    else if (t < T_DAWN) crew_add(CABLE2, 4.40f, gy, -0.75f, PI, NULL);
    const float chew = sinf(t * 11);
    move_horse(&p, t, 0.77f, 0, t < T_CUT ? 0.33f : 0.0f);
    float gx = GOAT_X, gz = GOAT_Z, gyaw = 0;
    if (t < T_CUT) {
        p.j[H_HEAD].a[2] = 0.12f * chew, p.j[H_HEAD].a[0] += 0.05f * chew;
        const float tug = smooth(T_CUT - 1.6f, T_CUT, t);  // pulls harder and harder
        p.lift[2] = -0.10f * tug * (0.7f + 0.3f * sinf(t * 17));
    } else if (t < T_CUT + 0.9f) {  // zap
        const float u = (t - T_CUT) / 0.9f;
        p.lift[1]     = 0.55f * sinf(PI * clampf(u * 1.6f, 0, 1));
        for (int i = H_FL; i <= H_BR; i += 2) p.j[i].a[2] = (i == H_FL || i == H_BL ? -0.6f : 0.6f) * (1 - u);
        p.j[H_NECK].a[2] = 0.35f * sinf(t * 70) * (1 - u);
        p.j[H_TAIL].a[0] = -0.8f * (1 - u);
    } else if (t >= T_DAWN) {
        gx = -2.95f, gz = -2.45f, gyaw = 0.75f;  // is that jacket food?
        move_horse(&p, t, 0.77f, 0.2f, 0.95f);
    } else if (t >= T_BACK) {
        gx = 1.55f, gz = -2.05f, gyaw = atan2f(-gx, -gz);
        if (t < T_OUTRO) move_horse_dance(&p, b + 1);
    }
    p.j[H_NECK].a[1] += 0.45f * glance(gx, gz, gyaw, 3, 1.2f), p.j[H_HEAD].a[1] += 0.55f * glance(gx, gz, gyaw, 3, 1.2f);
    crew_add(GOAT, gx, ground(gx, gz), gz, gyaw, &p);
    // the peacock on the hay: opens his fan at the drop, shuts it when the light goes
    float fan = smooth(T_DROP, T_DROP + 0.7f, t) * (1 - smooth(T_CUT, T_CUT + 0.25f, t)) + smooth(T_BACK, T_BACK + 0.5f, t) * (1 - smooth(T_OUTRO + 2, T_OUTRO + 4, t));
    move_peacock(&p, t, party ? b : t * 0.3f, fan);
    crew_add(PEACOCK, 3.42f, ground(3.42f, 0.85f) + 0.83f, 0.85f, atan2f(-3.42f, -2.2f), &p);
}

// ---- the camera: a list of shots, each from one place to another
typedef struct {
    float t, pos0[3], at0[3], pos1[3], at1[3];
    int   focal;  // 512: 90 degrees across; more is closer
    int   crowded;  // drawn smaller
} shot_t;
static const shot_t shots[] = {
    // the moon, down to the pond and somebody alone
    {0, {1.9f, 0.55f, -7.6f}, {3.3f, 5.6f, 3.0f}, {1.6f, 0.50f, -7.5f}, {-1.2f, 0.85f, -2.6f}, 560, 0},
    {T_VERSE, {0.6f, 0.42f, -7.2f}, {-2.5f, 0.85f, -4.6f}, {-0.9f, 0.47f, -6.8f}, {-2.7f, 0.80f, -4.7f}, 600, 0},
    {T_VERSE + 7.8f, {-1.65f, 0.95f, -3.9f}, {-2.9f, 0.75f, -4.9f}, {-1.85f, 0.85f, -3.95f}, {-2.75f, 0.80f, -4.6f}, 620, 0},
    // over her back: a light down there
    {T_SPARK - 2.6f, {-3.9f, 1.45f, -7.0f}, {-0.6f, 0.75f, -0.5f}, {-3.8f, 1.40f, -6.8f}, {-0.5f, 0.75f, 0.0f}, 620, 1},
    {T_SPARK + 1.6f, {-1.75f, 1.0f, -3.75f}, {-2.8f, 0.95f, -4.75f}, {-1.85f, 1.0f, -3.85f}, {-2.75f, 0.98f, -4.6f}, 660, 0},
    {T_SPARK + 4.6f, {1.5f, 0.75f, -1.7f}, {-0.5f, 0.50f, -0.1f}, {1.2f, 0.70f, -1.5f}, {-0.4f, 0.55f, -0.1f}, 620, 0},
    // deFEEST is back
    {T_GATHER - 0.2f, {2.6f, 1.2f, -3.4f}, {-1.0f, 1.0f, 2.0f}, {1.5f, 1.15f, -3.7f}, {-0.4f, 1.0f, 1.2f}, 560, 0},
    {T_GATHER + 5.2f, {0.55f, 0.55f, -0.75f}, {-1.2f, 1.35f, 1.4f}, {0.45f, 0.60f, -0.85f}, {0.9f, 1.40f, 1.4f}, 540, 1},
    {T_FIRE - 2.2f, {0.5f, 0.9f, -4.3f}, {0.0f, 0.95f, 0.0f}, {0.4f, 1.0f, -3.9f}, {0.0f, 1.15f, 0.0f}, 560, 1},
    // the party
    {T_FIRE + BAR * 1.5f, {2.9f, 0.42f, -7.3f}, {0.2f, 1.2f, 0.5f}, {0.4f, 0.55f, -6.4f}, {0.0f, 1.2f, 0.5f}, 580, 1},
    {T_FIRE + BAR * 4, {-0.6f, 1.2f, -3.0f}, {-0.9f, 1.1f, 1.5f}, {0.9f, 1.2f, -2.9f}, {0.5f, 1.1f, 1.5f}, 560, 1},
    {T_FIRE + BAR * 6, {0.6f, 1.0f, -0.85f}, {1.9f, 1.15f, 1.6f}, {0.55f, 1.0f, -0.75f}, {2.4f, 1.15f, 0.1f}, 560, 1},
    {T_DROP, {0.2f, 0.75f, -4.4f}, {0.0f, 1.2f, 0.3f}, {-0.2f, 0.65f, -4.0f}, {0.0f, 1.25f, 0.3f}, 560, 1},
    {T_DROP + BAR * 1.5f, {-0.3f, 1.05f, -0.9f}, {-1.9f, 1.15f, 0.6f}, {0.1f, 1.05f, -0.95f}, {-1.0f, 1.2f, 1.9f}, 560, 1},
    {T_DROP + BAR * 3, {4.6f, 1.5f, -4.6f}, {6.4f, 1.0f, -2.2f}, {4.1f, 1.4f, -4.4f}, {6.3f, 1.0f, -2.2f}, 600, 0},
    {T_DROP + BAR * 4.5f, {3.2f, 3.6f, -4.6f}, {-0.3f, 0.8f, 0.4f}, {0.2f, 3.3f, -5.6f}, {-0.2f, 0.9f, 0.4f}, 560, 1},
    // closer, one step at a time
    {T_CREEP - 0.3f, {-1.9f, 0.75f, -4.4f}, {-3.1f, 0.75f, -4.5f}, {-1.95f, 0.75f, -3.6f}, {-3.2f, 0.80f, -3.9f}, 560, 0},
    {T_CREEP + 2.9f, {-4.7f, 1.45f, -5.2f}, {-1.9f, 0.85f, -1.6f}, {-4.6f, 1.4f, -4.9f}, {-1.8f, 0.9f, -1.5f}, 600, 1},
    {T_PEA, {2.3f, 1.25f, -0.72f}, {3.6f, 1.35f, 1.0f}, {2.42f, 1.2f, -0.5f}, {3.55f, 1.45f, 1.0f}, 600, 0},
    {T_PEA + 2.0f, {-2.45f, 0.95f, -2.15f}, {-3.3f, 0.95f, -3.05f}, {-2.55f, 0.97f, -2.2f}, {-3.25f, 0.97f, -2.95f}, 600, 0},
    // the goat
    {T_GOAT, {2.75f, 0.75f, -3.9f}, {4.4f, 0.50f, -2.5f}, {3.15f, 0.62f, -3.35f}, {4.4f, 0.48f, -2.55f}, 600, 0},
    {T_GOAT + 3.9f, {-0.2f, 0.9f, -3.9f}, {0.1f, 1.2f, 0.4f}, {0.2f, 0.9f, -3.7f}, {0.1f, 1.2f, 0.4f}, 560, 1},
    {T_GOAT + 5.7f, {3.65f, 0.42f, -2.15f}, {4.4f, 0.50f, -2.65f}, {3.75f, 0.42f, -2.2f}, {4.4f, 0.50f, -2.65f}, 620, 0},
    {T_CUT - 0.05f, {2.9f, 0.75f, -4.6f}, {4.3f, 0.85f, -2.9f}, {2.95f, 0.75f, -4.5f}, {4.3f, 0.75f, -2.9f}, 540, 0},
    {T_CUT + 1.0f, {0.3f, 1.5f, -4.9f}, {0.0f, 1.1f, 0.5f}, {0.25f, 1.5f, -4.7f}, {0.0f, 1.1f, 0.5f}, 560, 0},
    {T_VOICE + 0.1f, {0.5f, 1.15f, -0.9f}, {-0.6f, 1.25f, 1.9f}, {0.5f, 1.15f, -0.8f}, {0.9f, 1.25f, 1.9f}, 560, 0},
    {T_STOMP - 3.1f, {0.75f, 0.62f, -3.55f}, {-2.7f, 0.85f, -2.75f}, {0.35f, 0.70f, -3.45f}, {-1.9f, 0.88f, -2.6f}, 540, 0},
    // one hoof on the ground
    {T_STOMP, {-0.75f, 0.22f, -1.45f}, {-1.4f, 0.32f, -2.4f}, {-0.72f, 0.24f, -1.40f}, {-1.4f, 0.42f, -2.4f}, 560, 0},
    {T_STOMP + BAR * 2, {-2.4f, 1.35f, -4.3f}, {-0.5f, 0.9f, -0.3f}, {-2.1f, 1.3f, -4.2f}, {-0.4f, 0.95f, -0.2f}, 600, 1},
    {T_STOMP + BAR * 4, {-0.2f, 0.9f, -0.95f}, {-1.45f, 0.95f, -2.6f}, {-0.35f, 0.95f, -1.15f}, {-1.45f, 0.98f, -2.55f}, 560, 0},
    {T_STOMP + BAR * 6, {1.6f, 0.7f, -3.5f}, {-0.6f, 0.95f, -0.5f}, {0.9f, 0.8f, -4.0f}, {-0.4f, 1.0f, -0.3f}, 560, 1},
    {T_STOMP + BAR * 8, {0.3f, 0.85f, -1.0f}, {-1.6f, 1.2f, 1.2f}, {0.3f, 0.85f, -1.0f}, {1.5f, 1.2f, 1.5f}, 540, 1},
    {T_STOMP + BAR * 9.5f, {0.6f, 0.9f, -4.4f}, {-0.5f, 1.0f, -0.6f}, {0.3f, 0.8f, -4.1f}, {-0.5f, 1.0f, -0.6f}, 560, 1},
    // everything back, and more of it
    {T_BACK, {1.4f, 0.9f, -4.6f}, {-0.1f, 1.1f, 0.2f}, {0.2f, 1.1f, -4.3f}, {-0.1f, 1.15f, 0.2f}, 540, 1},
    {T_BACK + BAR * 2, {0.35f, 0.95f, -3.2f}, {-0.45f, 0.95f, -1.6f}, {0.6f, 0.95f, -3.0f}, {-0.45f, 0.95f, -1.6f}, 560, 1},
    {T_BACK + BAR * 4, {-3.0f, 1.1f, 2.3f}, {0.3f, 1.0f, -0.6f}, {-1.5f, 1.15f, 3.0f}, {0.1f, 1.0f, -0.8f}, 560, 1},
    {T_BACK + BAR * 6, {1.3f, 1.0f, -0.6f}, {0.6f, 1.1f, 1.9f}, {1.0f, 1.0f, -0.9f}, {-0.9f, 1.1f, 1.7f}, 560, 1},
    {T_DROP2, {2.8f, 0.45f, -7.2f}, {0.0f, 1.3f, 0.5f}, {1.4f, 0.8f, -6.6f}, {0.0f, 1.3f, 0.5f}, 580, 1},
    {T_DROP2 + BAR * 1.8f, {2.25f, 1.2f, -0.75f}, {3.55f, 1.35f, 1.0f}, {2.4f, 1.2f, -0.55f}, {3.55f, 1.4f, 1.0f}, 600, 0},
    {T_DROP2 + BAR * 3, {-1.7f, 0.8f, -3.4f}, {-0.3f, 0.95f, -1.2f}, {-1.2f, 0.75f, -3.6f}, {-0.3f, 1.0f, -1.2f}, 560, 1},
    {T_DROP2 + BAR * 4.8f, {0.9f, 0.8f, -3.9f}, {2.2f, 0.75f, -2.0f}, {0.6f, 0.8f, -3.8f}, {1.9f, 0.8f, -2.0f}, 560, 1},
    {T_DROP2 + BAR * 6.2f, {-1.9f, 0.9f, -3.0f}, {-0.6f, 1.15f, 0.5f}, {1.2f, 1.0f, -3.3f}, {0.2f, 1.15f, 0.5f}, 550, 1},
    {T_DROP2 + BAR * 8, {0.6f, 1.1f, -3.4f}, {0.0f, 1.3f, 0.3f}, {0.9f, 3.9f, -7.4f}, {0.0f, 1.0f, 0.3f}, 560, 1},
    // the embers
    {T_OUTRO, {0.7f, 0.85f, -3.7f}, {-0.3f, 0.75f, -0.8f}, {0.5f, 0.95f, -4.3f}, {-0.2f, 0.85f, -0.5f}, 560, 1},
    // the morning
    {T_DAWN, {1.7f, 0.42f, -7.3f}, {-0.2f, 1.1f, 0.0f}, {1.0f, 0.60f, -6.9f}, {-0.2f, 1.1f, 0.0f}, 580, 1},
    {T_DAWN + 7, {0.55f, 0.75f, -3.1f}, {-0.9f, 0.35f, -1.4f}, {0.35f, 0.65f, -2.9f}, {-0.8f, 0.38f, -1.5f}, 600, 1},
    {T_DAWN + 13, {2.8f, 1.8f, -5.4f}, {-0.3f, 0.9f, 0.0f}, {1.8f, 3.4f, -7.6f}, {-0.1f, 1.6f, 1.0f}, 560, 1},
};
// ---- What one hears: the fire always, the animals now and then
static void  hear(int id, const float at[3], float gain, float delay_s, uint32_t seed, const stage_cam_t* cam) {
    const float dx = at[0] - cam->pos[0], dy = at[1] - cam->pos[1], dz = at[2] - cam->pos[2], d = sqrtf(dx * dx + dy * dy + dz * dz) + 0.01f;
    const float right = (dx * cosf(cam->yaw) - dz * sinf(cam->yaw)) / d;  // -1 left, 1 right
    sfx_play(id, (uint32_t)(delay_s * 1000), gain / (1 + d * d / 6.0f), right * 0.8f, seed);
}
// Once a picture, from `was` to `t` seconds of the film
static void sounds(float was, float t, const stage_cam_t* cam) {
    static uint32_t rng = 0x9E3779B9u, quiet[3];
    const float     dt = t - was;
    if (!(dt > 0) || dt > 0.25f) return;  // a jump, or the first picture: nothing
    rng ^= (uint32_t)(t * 1000) * 2654435761u;
    const float fire[3] = {0, 0.4f, 0}, n = 3.5f * N.fire * dt;  // crackles a second, as the fire is high
    for (float k = n; k > 0; k -= 1) {
        rng ^= rng << 13, rng ^= rng >> 17, rng ^= rng << 5;
        if ((float)(rng >> 8) * 5.96e-8f < k) hear(SFX_CRACKLE, fire, 0.55f * minf(N.fire, 1.3f), (float)(rng & 255) / 255 * dt, rng, cam);
    }
#define CROSS(cue) (was < (cue) && t >= (cue))
    const float goat[3] = {2.95f, 0.6f, -3.5f}, hay[3] = {3.42f, 1.2f, 0.85f}, cable[3] = {-0.2f, 0.6f, -3.7f};
    if (!fly.on) {  // in the film: the peacock at "the peacocks are dancing", the goat at the cable and the zap
        if (CROSS(T_PEA + 0.6f)) hear(SFX_PEACOCK, hay, 0.9f, 0, 7, cam);
        if (CROSS(T_GOAT + 0.9f)) hear(SFX_BLEAT, goat, 0.9f, 0, 11, cam);
        if (CROSS(T_CUT + 0.15f)) hear(SFX_BLEAT, cable, 1.0f, 0, 13, cam);
        return;
    }
    // in the air: the pony when she steps back, the others when one comes near
    const uint32_t now = (uint32_t)(fly.time * 1000);
    const float    pony[3] = {fly.pony[0], 1.4f, fly.pony[1]};
    if (fly.pony_v > 0.5f && wary_was <= 0.5f && now - quiet[0] > 5000) hear(SFX_NEIGH, pony, 1.0f, 0, now, cam), quiet[0] = now;
    wary_was = fly.pony_v;
    float foot[3], r, tall;
    if (crew_body(GOAT, foot, &r, &tall) && hypotf(fly.pos[0] - foot[0], fly.pos[2] - foot[2]) < 2.2f && fly.pos[1] < 2.5f && now - quiet[1] > 7000)
        foot[1] += 0.6f, hear(SFX_BLEAT, foot, 0.9f, 0.2f, now, cam), quiet[1] = now;
    if (hypotf(fly.pos[0] - hay[0], fly.pos[2] - hay[2]) < 2.6f && now - quiet[2] > 11000) hear(SFX_PEACOCK, hay, 0.9f, 0.3f, now, cam), quiet[2] = now;
}

static const shot_t flying = {0, {0}, {0}, {0}, {0}, 530, 1};  // the eye is camp_fly_move()'s
#define SHOTS ((int)(sizeof(shots) / sizeof(shots[0])))

// The sizes: 2 and 2.5 times to the panel. The words are always 800x480.
#define SMALL_W 320
#define SMALL_H 192
static int size_rule;
static struct {
    const uint16_t* fb;
    int             w, h;
} sizes[4];  // of the last pictures
static int nsizes;

void camp_set_size(int which) {
    size_rule = which;
}
void camp_size(const uint16_t* fb, int* w, int* h) {
    *w = DEMO_W, *h = DEMO_H;
    for (int i = 0; i < 4; i++)
        if (sizes[i].fb == fb && sizes[i].w > 0) *w = sizes[i].w, *h = sizes[i].h;
}
static void choose_size(const uint16_t* fb, int crowded, int* w, int* h) {
    const int small = size_rule == CAMP_SMALL || (size_rule == CAMP_AS_PLANNED && crowded);
    int       i     = 0;
    while (i < 4 && sizes[i].fb != fb) i++;
    if (i == 4) i = nsizes++ & 3;
    *w = sizes[i].w = small ? SMALL_W : DEMO_W, *h = sizes[i].h = small ? SMALL_H : DEMO_H;
    sizes[i].fb = fb;
}

static const shot_t* camera(float t, float pos[3], float at[3]) {
    int k = 0;
    while (k < SHOTS - 1 && t >= shots[k + 1].t) k++;
    const float end = k < SHOTS - 1 ? shots[k + 1].t : T_END;
    float       u   = clampf((t - shots[k].t) / (end - shots[k].t), 0, 1);
    if (end - shots[k].t > 4) u = mixf(u, smooth(0, 1, u), 0.6f);  // a long one starts and stops softly
    for (int i = 0; i < 3; i++) {
        pos[i] = mixf(shots[k].pos0[i], shots[k].pos1[i], u);
        at[i]  = mixf(shots[k].at0[i], shots[k].at1[i], u);
    }
    return &shots[k];
}

static void state(float t) {
    N.t = t;
    // the stamping hoof keeps the same beat
    N.b = song_beat(t);
    // a spark, a small flame, and up
    N.fire = 0.16f * smooth(T_SPARK, T_SPARK + 0.5f, t) + 0.26f * smooth(T_SPARK + 3, T_FIRE - 4, t) + 0.62f * smooth(T_FIRE, T_FIRE + 0.4f, t) +
             0.35f * smooth(T_FIRE, T_FIRE + 0.1f, t) * expf(-maxf(0, t - T_FIRE) * 2.2f);
    if (t >= T_CUT) N.fire = mixf(1.0f, 0.30f, smooth(T_CUT, T_CUT + 0.5f, t)) + 0.22f * smooth(T_STOMP, T_HUSH, t);
    if (t >= T_BACK) N.fire = 1.0f + 0.45f * expf(-(t - T_BACK) * 1.8f);
    if (t >= T_OUTRO) N.fire = mixf(1.0f, 0.12f, smooth(T_OUTRO, T_DAWN - 2, t));
    N.glow = t < T_SPARK ? 0 : t < T_CUT ? 0.3f : 0.7f;
    if (t >= T_DAWN) N.fire = 0, N.glow = 0.5f;
    N.lamps    = (t >= T_FIRE && t < T_CUT) ? 1 : 0;
    N.lamps_at = T_FIRE;
    if (t >= T_BACK && t < T_DAWN) N.lamps = 1 - 0.5f * smooth(T_OUTRO + 1, T_DAWN, t), N.lamps_at = T_BACK;
    if (t > T_CUT - 1.2f && t < T_CUT) N.lamps = frand((uint32_t)(t * 25), 5) < 0.35f ? 0.15f : 1;  // they flicker: the goat
    N.mood  = t >= T_DAWN ? 2 : N.lamps > 0.3f || t > T_BACK ? 0 : 1;
    N.flies = 0.45f * smooth(T_VERSE, T_VERSE + 6, t) * (1 - smooth(T_FIRE, T_FIRE + 3, t));
    if (t > T_CUT && t < T_BACK) N.flies = 0.6f * smooth(T_CUT + 1, T_STOMP, t);
    if (t >= T_DROP2 && t < T_DAWN) N.flies = smooth(T_DROP2, T_DROP2 + 8, t);
    N.fade = smooth(0.3f, 4.0f, t) * (1 - smooth(T_DAWN - 1.5f, T_DAWN - 0.1f, t) * (t < T_DAWN)) * (1 - smooth(T_END - 3.5f, T_END - 0.3f, t));
    if (t >= T_DAWN) N.fade *= smooth(T_DAWN, T_DAWN + 2.5f, t);
    if (fly.on) N.flies = 0.7f;
}

uint32_t camp_length_ms(void) {
    return (uint32_t)(T_END * 1000);
}
int camp_dark_done(uint32_t t_ms) {
    if (t_ms < T_BACK * 1000 + 500) return 0;
    C.mood[1].ready = 0;
    return 1;
}


static uint64_t (*clock_us)(void);
static uint32_t setup_us;

// Everything that glows, for the stage to call when it likes, on either core
static struct {
    float t, kick, thud, flick, heat;
    int   beat;
} J;
static int all_sparks(void) {
    const float t = J.t, kick = J.kick, thud = J.thud, flick = J.flick;
    const int   beat = J.beat;
    np               = 0;
    lights(t, kick, beat);
    sparks_and_smoke(t);
    part(0, 0.75f, 0, 1.5f, rgbf(1.0f, 0.42f, 0.10f), 0.30f * flick * N.fade);  // the glow in the air round it
    if (N.flies > 0) {
        if (t < T_CUT) fireflies(t, -1.6f, -5.0f, 2.6f, 0.9f);
        else if (t < T_BACK) fireflies(t, -1.2f, -3.2f, 2.4f, 1.1f);
        else fireflies(t, 0, -0.8f, 4.2f, 3.2f);
    }

    if (t >= T_CUT && t < T_CUT + 0.8f) {  // sparks out of the cable
        const float age = t - T_CUT;
        for (int i = 0; i < 60; i++) {
            const float a = frand(i, 61) * 6.28f, v = 1.0f + 2.5f * frand(i, 62), up = 2.5f * frand(i, 63);
            part(4.40f + cosf(a) * v * age, 0.5f + up * age - 4.5f * age * age, -2.5f + sinf(a) * v * age, 0.02f, rgbf(0.8f, 0.9f, 1), 1 - age / 0.8f);
        }
        part(4.40f, 0.5f, -2.5f, 1.3f, rgbf(0.7f, 0.85f, 1), expf(-age * 7));
    }
    if (thud > 0) {  // dust from under her hoof
        float       foot[3];
        const float l[3] = {0, -0.24f, 0.1f}, age = N.b - beat;
        crew_point(PONY, H_FR2, l, foot);
        for (int i = 0; i < 16; i++) {
            const float a = i * 0.3927f + beat;
            part(foot[0] + cosf(a) * 0.55f * sqrtf(age), 0.04f + 0.12f * age, foot[2] + sinf(a) * 0.55f * sqrtf(age), 0.09f + 0.1f * age,
                 rgbf(0.40f, 0.36f, 0.32f), 0.40f * (1 - age));
        }
    }

    return np;
}
static void all_flames(void) {
    flame_frame(J.t, (0.75f + 0.25f * clampf(N.fire, 0, 1)) * J.heat * N.fade);
}

void camp_render(uint16_t* fb, uint32_t t_ms) {
    const uint64_t t0 = clock_us != NULL ? clock_us() : 0;
    meter_lap(M_NONE);
    static int init;
    if (!init) {
        flame_init();
        init = 1;
    }
    const float t = t_ms / 1000.0f;
    state(t);
    set_mood(N.mood);
    const int   beat = (int)floorf(N.b);
    const float kick = expf(-(N.b - beat) * 4.5f) * ((t >= T_FIRE && t < T_CUT) || (t >= T_BACK && t < T_OUTRO));
    // her hoof comes down
    const float thud = t >= T_STOMP && t < T_HUSH ? expf(-(N.b - beat) * 5.0f) : 0;

    float     pos[3], at[3];
    const shot_t* shot = camera(t, pos, at);
    pos[1] = maxf(pos[1] + ground(pos[0], pos[2]) * 0.5f, ground(pos[0], pos[2]) + 0.16f);
    if (fly.on) shot = &flying, memcpy(pos, fly.pos, sizeof(pos));
#ifndef ESP_PLATFORM
    const char* look = getenv("CAMP_LOOK");  // x,y,z,x,y,z: a camera by hand
    if (look) sscanf(look, "%f,%f,%f,%f,%f,%f", &pos[0], &pos[1], &pos[2], &at[0], &at[1], &at[2]);
#endif
    memcpy(N.eye, pos, sizeof(N.eye));
    const float  dx = at[0] - pos[0], dy = at[1] - pos[1] - 0.012f * thud, dz = at[2] - pos[2];
    stage_cam_t cam = {.pos = {pos[0], pos[1], pos[2]}, .yaw = atan2f(dx, dz), .pitch = atan2f(dy, sqrtf(dx * dx + dz * dz)), .focal = shot->focal / 512.0f};
    if (fly.on) cam.yaw = fly.yaw, cam.pitch = fly.pitch;
    else film_yaw = cam.yaw, film_pitch = cam.pitch;
    static float heard = -1;
    sounds(heard, t, &cam);
    heard = t;

    // The fire breathes: slow and quick flicker, and a push on the beat
    const float heat  = 1.0f + 0.10f * kick;
    const float flick = N.fire * heat * (0.92f + 0.08f * sinf(t * 11.0f) + 0.06f * sinf(t * 6.3f + 1) + 0.05f * sinf(t * 23.0f)) + 0.05f * N.glow;
    meter_lap(M_SCENE);
    crew_begin();
    people(t, N.b);
    pony(t, N.b);
    others(t, N.b);
    meter_lap(M_CREW);
    stage_set_t set = {
        .tex         = C.tex,
        .ntex        = C.ntex,
        .chunks      = C.chunk,
        .nchunks     = C.nchunk,
        .card_tex    = &C.tex[C.ntex - 1],
        .cards       = C.card,
        .ncards      = C.ncard,
        .shadow_from = {0.06f * sinf(t * 9.0f), 2.5f + 0.06f * sinf(t * 13.0f), 0.06f * cosf(t * 10.0f)},
        .shadow      = 0.78f,
        .t           = t,
        .pond        = {0.7f, -0.13f, -4.6f},
    };
    const float zap = t >= T_CUT ? expf(-(t - T_CUT) * 9) : 0;
    for (int k = 0; k < 3; k++) {
        set.ka[k]  = N.fade * (1 + 0.8f * zap);
        set.kb[k]  = N.fade * flick * (1 + 0.15f * thud);
        set.sky[k] = N.fade;
    }
    stage_glow_t glow = {{0, 0.10f, 0}, {1.25f * (0.35f + 0.65f * clampf(N.fire, 0, 1)), 1.95f * heat * N.fire + 0.1f}, FW, FH, flame_px};

    J.t = t, J.kick = kick, J.thud = thud, J.flick = flick, J.heat = heat, J.beat = beat;
    // What moves is lit here: the sky, the moon or the sun, the lamps, the
    // fire. The colours are in its texture: dress().
    static const float ambient[3] = {0.31f, 0.21f, 0.50f}, sun[3] = {0.35f, 0.73f, 0.50f};
    static const float dir[3][3]  = {{0.28f, 0.43f, 0.85f}, {0.28f, 0.43f, 0.85f}, {0.83f, 0.31f, -0.46f}};
    const int     nactors = crew_actors(&frame_actors);
    stage_frame_t f       = {
              .cam = cam, .set = &set, .glow = N.fire > 0.08f ? &glow : NULL, .flame = all_flames, .parts = parts, .sparks = all_sparks, .actors = frame_actors, .nactors = nactors,
              .light = {.mood = C.now, .ambient = ambient[C.now] * N.fade * (1 + zap), .fire_pos = {0, 0.75f, 0}, .fire = 1.30f * flick * N.fade, .fire_radius = 8.5f},
    };
    for (int k = 0; k < 3; k++) f.light.sun[k] = dir[C.now][k] * sun[C.now] * N.fade;
    setup_us = clock_us != NULL ? (uint32_t)(clock_us() - t0) : 0;
    // Rings on the pond: something touches the water now and then, and each
    // stamp of the hoof sends one over it. Not before the fire and not in the
    // morning: there the still water is the picture
    const float wet = fly.on ? 1 : smooth(T_FIRE, T_FIRE + 2, t) * (1 - smooth(T_OUTRO - 2, T_OUTRO, t));
    for (int i = 0; i < 2 && wet > 0 && (fly.on || t < T_STOMP || t >= T_BACK); i++) {
        const float n = floorf(t / 2.1f) - i, age = t - n * 2.1f;
        const float a = sinf(n * 12.9898f) * 43758.5f, b = sinf(n * 78.233f) * 12543.1f;
        f.ring[f.nrings++] = (stage_ring_t){0.7f + 2.4f * (a - floorf(a) - 0.5f), -4.7f + 1.2f * (b - floorf(b) - 0.5f), 0.05f + age * 0.42f, 0.8f * wet * (1 - age / 4.2f)};
    }
    static const float hoof[2] = {PONY_C};
    if (t >= T_STOMP && t < T_BACK + 2 && !fly.on)
        for (int i = 0; i < 3; i++) {
            const float age = (N.b - (beat - i)) * 60 / BPM;
            if (t - age < T_STOMP - 0.05f || t - age >= T_HUSH) continue;
            f.ring[f.nrings++] = (stage_ring_t){hoof[0], hoof[1], 0.4f + age * 1.5f, maxf(0, 1 - age * BPM / 60 / 3)};
        }
    f.bloom = t >= T_SPARK || fly.on;  // nothing to glow in the dark before it
    f.haze = clampf(N.fire, 0, 1);
    if (t >= T_DAWN && !fly.on) {  // the morning's mist, that the sun takes away
        f.bloom = 0;  // nothing is bright enough, and it costs a millisecond
        f.mist = 0.17f * (1 - 0.65f * smooth(T_DAWN + 5, T_END - 4, t));
        f.mist_rgb[0] = 0.80f * N.fade, f.mist_rgb[1] = 0.64f * N.fade, f.mist_rgb[2] = 0.68f * N.fade;
    }
#ifndef ESP_PLATFORM
    if (getenv("CAMP_RINGS")) f.nrings = 0;
    if (getenv("CAMP_MIST")) f.mist *= (float)atof(getenv("CAMP_MIST"));
    if (getenv("CAMP_HAZE")) f.haze *= (float)atof(getenv("CAMP_HAZE"));
    if (getenv("CAMP_BLOOM")) f.bloom = (float)atof(getenv("CAMP_BLOOM"));
#endif
    if (fly.on) f.still = smooth(-0.35f, -0.75f, fly.pitch - 0.04f * maxf(0, fly.pos[1] - 1.5f));
    choose_size(fb, shot->crowded, &f.w, &f.h);
    stage_draw(fb, &f);
}

void camp_set_clock(uint64_t (*now_us)(void)) {
    clock_us = now_us;
}
uint32_t camp_setup_us(void) {
    return setup_us;
}

// ---------------------------------------------------------------- the words

#define LINES (WORDS + 35)  // the last 11: how loud
static uint32_t words_frame;  // counts the pictures
static const ov_image_t* text(int id, const text_font_t* font, const char* s) {
    static struct {
        ov_image_t* img;
        uint32_t    frame;
    } made[LINES];
    if (made[id].img == NULL) {
        // the lines of a while ago make room: no picture on its way to the panel has them
        for (int i = 0; i < LINES; i++) {
            if (made[i].img != NULL && words_frame - made[i].frame > 30) overlay_image_free(made[i].img), made[i].img = NULL;
        }
        made[id].img = overlay_text_a8_fit(font, s, 690);
    }
    made[id].frame = words_frame;
    return made[id].img;
}

static void words(ov_frame_t* f, int id, const text_font_t* font, const char* s, int y, float k, uint32_t rgb) {
    const ov_image_t* img = k > 0.01f ? text(id, font, s) : NULL;
    if (img == NULL) return;
    const int a = (int)(clampf(k, 0, 1) * 255), x = (OV_W - img->w) / 2;
    overlay_add_a8(f, img, x + 2, y + 2, img->w, img->h, a * 3 / 4, 0x000000);
    overlay_add_a8(f, img, x, y, img->w, img->h, a, rgb);
}

// In, stay, out
static float shown(float t, float from, float to, float soft) {
    return smooth(from, from + soft, t) * (1 - smooth(to - soft, to, t));
}

// A line as long as it is loud, on a dark one
static const ov_image_t* line(int w) {
    static ov_image_t* made[11];
    ov_image_t**       img = &made[w / 24];
    if (*img == NULL && (*img = overlay_image_alloc_a8(w, 8)) != NULL)
        for (int i = 0; i < w * 8; i++) (*img)->a8[i] = 255;
    return *img;
}
void camp_overlay_volume(struct ov_frame_s* f, int percent) {
    char      s[24];
    const int n = percent < 0 ? 0 : percent > 100 ? 10 : percent / 10;
    snprintf(s, sizeof(s), "Volume %d%%", percent);
    words(f, WORDS + 24 + n, &font_small_hi, s, 2, 1, 0xFFF2D8);
    const ov_image_t *all = line(240), *on = n > 0 ? line(n * 24) : NULL;
    if (all != NULL) overlay_add_a8(f, all, (OV_W - 240) / 2, 42, 240, 8, 150, 0x000000);
    if (on != NULL) overlay_add_a8(f, on, (OV_W - 240) / 2, 42, n * 24, 8, 255, 0xFFC44D);
}

void camp_overlay(struct ov_frame_s* f, uint32_t t_ms) {
    const float    t     = t_ms / 1000.0f;
    const uint32_t cream = 0xFFF2D8, gold = 0xFFC44D;
    int            id = WORDS;
    words_frame++;
    if (fly.on) {  // the keys, for a moment
        const float k = shown(fly.time, 0.3f, 9, 0.5f);
        words(f, WORDS + 20, &font_small_hi, "WASD: fly  *  arrows: ahead, turn", 342, k, cream);
        words(f, WORDS + 21, &font_small_hi, "Space, C: up, down  *  E, Q: look", 384, k, cream);
        words(f, WORDS + 22, &font_small_hi, "F: back to the story", 426, k, gold);
        return;
    }
    words(f, WORDS + 23, &font_small_hi, "Press F to fly", 160, shown(t, T_DAWN + 13, T_END - 1, 1), cream);
    if (logo != NULL) {
        const float k = shown(t, -1, T_TITLE - 0.3f, 0.7f);
        if (k > 0.01f) overlay_add(f, logo, (OV_W - logo->w) / 2, 60, logo->w, logo->h, (int)(k * 255), false);
    }
    words(f, id++, &font_small_hi, "presents", 250, shown(t, 1.6f, T_TITLE - 0.3f, 0.6f), cream);
    words(f, id++, &font_big_hi, "The Shy Pony", 60, shown(t, T_TITLE, T_VERSE - 0.2f, 0.7f), gold);
    words(f, id++, &font_small_hi, "a PonyCamp 2027 story", 130, shown(t, T_TITLE + 0.5f, T_VERSE - 0.2f, 0.7f), cream);
    for (int i = 0; i < WORDS; i++) {
        // one line at a time: gone before the next comes
        float to = song_words[i].to + 0.3f;
        if (i + 1 < WORDS && to > song_words[i + 1].from - 0.2f) to = song_words[i + 1].from - 0.2f;
        if (t >= song_words[i].from - 0.2f && t < to)
            words(f, i, &font_small_hi, song_words[i].text, 418, shown(t, song_words[i].from - 0.2f, to, 0.2f), song_words[i].loud ? gold : cream);
    }
    // the morning: where and when, and who
    words(f, id++, &font_big_hi, "PonyCamp 2027", 40, shown(t, T_DAWN + 2.5f, T_END - 1, 1), gold);
    words(f, id++, &font_small_hi, "12 - 15 August  *  the pony field", 112, shown(t, T_DAWN + 3.5f, T_END - 1, 1), cream);
    static const char* const who[] = {"See you there:", "Pokon * Remi * Teddy * Bug * Lenneke", "Anus * Geekabit * Ranzbak * Cuy * Renze", "Spider * Relocker * StickyD * Suuz * Joyce",
                                      "Jacinta * Sabje * Cinder * Niels * Stel * Nastiya", "a deFEEST production by Kloot & Anus"};
    const int   n    = (int)(sizeof(who) / sizeof(who[0]));
    const float from = T_DAWN + 6.4f, each = (T_END - 1 - from) / n;
    for (int i = 0; i < n; i++, id++)
        words(f, id, &font_small_hi, who[i], 418, shown(t, from + i * each, from + (i + 1) * each, 0.3f), i == n - 1 ? gold : cream);
}
