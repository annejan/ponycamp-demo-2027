// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The sounds of sfx.h. The fire: ticks of high noise and a few duller pops.
// The animals: one small voice model, a sawtooth through two formants, with a
// pitch that moves, vibrato and a flutter in its loudness; each animal is a
// set of numbers for it.

#include "sfx.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
static void* big_alloc(size_t n) {
    return heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
#else
static void* big_alloc(size_t n) {
    return calloc(1, n);
}
#endif

#define VOICES 12
#define RING   32  // a power of two
#define LEVEL  0.30f
#define CEIL   30500
#define BLOCK  64  // frames worked out at a time

typedef struct {
    uint8_t  id;
    uint32_t delay_ms;
    float    gain, pan;
    uint32_t seed;
} req_t;

// How an animal sounds
typedef struct {
    float len;                // seconds of one call
    float f0, f1, f2, t1;     // pitch: f0 to f1 in t1 seconds, then to f2 at the end
    float vib, vib_hz;        // vibrato: part of the pitch, how fast
    float flut, flut1, fl_hz;  // flutter in loudness: at the start, at the end; how fast
    float form[2], q[2], amp[2];
    float breath;  // noise in the voice
    int   calls;   // one after the other
    float gap;     // seconds from one call's start to the next
} beast_t;

static const beast_t beasts[SFX_COUNT] = {
    [SFX_NEIGH]   = {1.45f, 620, 1050, 430, 0.16f, 0.015f, 5, 0.15f, 0.95f, 11, {1050, 2400}, {4, 6}, {1, 0.55f}, 0.22f, 1, 0},
    [SFX_BLEAT]   = {0.70f, 470, 500, 420, 0.08f, 0.035f, 7, 0.55f, 0.75f, 8, {640, 1850}, {5, 7}, {1, 0.6f}, 0.12f, 1, 0},
    [SFX_PEACOCK] = {0.48f, 720, 1320, 1080, 0.10f, 0.01f, 6, 0.1f, 0.25f, 30, {1500, 3100}, {3.5f, 5}, {1, 0.7f}, 0.10f, 2, 0.72f},
};

typedef struct {
    int      id;  // -1: free
    int32_t  wait, age, len;
    float    gl, gr, gain, level;  // level: how loud now, for who makes room
    uint32_t rng;
    // the fire
    float tick, prev, pop, plp, p;
    // an animal
    float ph, vph, fph, lo[2], bp[2], scale, f, env, fl;  // f, env, fl: worked out every 32 samples
    int   calls;
} voice_t;

static struct {
    uint32_t          rate;
    float             inv;
    req_t*            ring;
    volatile uint32_t head, tail;
    voice_t*          v;
    float*            acc;  // BLOCK stereo frames
    float             lim;
    uint32_t          dropped, full;
    int               most;
} S;

static inline uint32_t xs(uint32_t* r) {
    uint32_t x = *r;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return *r = x;
}
static inline float noise(uint32_t* r) {  // -1 to 1
    return (float)(int32_t)xs(r) * 4.656613e-10f;
}
static inline float uni(uint32_t* r) {  // 0 to 1
    return (float)(xs(r) >> 8) * 5.9604645e-8f;
}
static inline float sine(float ph) {  // ph -1 to 1: about sin(pi ph)
    return 4 * ph * (1 - (ph < 0 ? -ph : ph));
}
static inline float wrap(float ph) {
    return ph >= 1 ? ph - 2 : ph;
}

int sfx_init(uint32_t rate) {
    if (S.v != NULL) return 0;
    char* m = big_alloc(sizeof(req_t) * RING + sizeof(voice_t) * VOICES + sizeof(float) * 2 * BLOCK);
    if (m == NULL) return -1;
    voice_t* v = (voice_t*)(m + sizeof(req_t) * RING);
    S.ring = (req_t*)m, S.acc = (float*)(m + sizeof(req_t) * RING + sizeof(voice_t) * VOICES);
    for (int i = 0; i < VOICES; i++) v[i].id = -1;
    S.rate = rate, S.inv = 1.0f / (float)rate, S.lim = 1;
    __atomic_store_n(&S.v, v, __ATOMIC_RELEASE);
    return 0;
}

// ---- the render side
void sfx_play(int id, uint32_t delay_ms, float gain, float pan, uint32_t seed) {
    if (__atomic_load_n(&S.v, __ATOMIC_ACQUIRE) == NULL || id < 0 || id >= SFX_COUNT || !(gain > 0.002f)) return;
    const uint32_t h = S.head;
    if (h - __atomic_load_n(&S.tail, __ATOMIC_ACQUIRE) >= RING) {
        S.full++;
        return;
    }
    S.ring[h % RING] = (req_t){(uint8_t)id, delay_ms, gain > 1 ? 1 : gain, pan < -1 ? -1 : pan > 1 ? 1 : pan, seed | 1};
    __atomic_store_n(&S.head, h + 1, __ATOMIC_RELEASE);
}

// ---- the audio side
static void start(voice_t* v, const req_t* q) {
    const float a = (q->pan + 1) * 0.7853982f, g = q->gain * LEVEL * 32767;  // as loud in the middle as at a side
    memset(v, 0, sizeof(*v));
    v->id = q->id, v->rng = q->seed, v->gain = v->level = q->gain;
    v->gl = g * cosf(a), v->gr = g * sinf(a);
    for (int i = 0; i < 3; i++) xs(&v->rng);
    if (q->id == SFX_CRACKLE) {
        v->len = (int32_t)((0.25f + 0.9f * uni(&v->rng)) * S.rate), v->p = (30 + 90 * uni(&v->rng)) * S.inv;
    } else {
        const beast_t* b = &beasts[q->id];
        v->scale = 0.9f + 0.2f * uni(&v->rng);  // nobody calls twice the same
        v->calls = b->calls > 1 ? b->calls + (int)(xs(&v->rng) % 2) : 1;
        v->len   = (int32_t)(((v->calls - 1) * b->gap + b->len) * S.rate);
    }
    if (v->len <= 0) v->id = -1;
}

static void crackle(voice_t* v, float* out, int n) {
    uint32_t    r = v->rng;
    const float gl = v->gl, gr = v->gr;
    float       tick = v->tick, prev = v->prev, pop = v->pop, plp = v->plp;
    for (int i = 0; i < n; i++) {
        const uint32_t u = xs(&r);
        const float    x = (float)(int32_t)u * 4.656613e-10f, hp = x - prev;
        prev = x;
        if ((float)(u & 0xFFFF) * (1 / 65536.0f) < v->p) {  // a tick, or now and then a pop
            if ((u >> 16 & 15) == 0) pop = 0.9f;
            else tick = 0.3f + 0.7f * (float)(u >> 24) * (1 / 255.0f);
        }
        plp += 0.12f * (x - plp);  // the pop: duller noise
        const float d = hp * tick + plp * pop * 3;
        out[2 * i] += d * gl, out[2 * i + 1] += d * gr;
        tick *= 0.93f, pop *= 0.985f;
    }
    if (tick < 1e-5f) tick = 0;  // never into the denormals: they are slow
    if (pop < 1e-5f) pop = 0;
    v->tick = tick, v->prev = prev, v->pop = pop, v->plp = plp, v->rng = r, v->age += n;
    v->level = v->gain * 0.5f;  // the fire makes room first
}

static void call(voice_t* v, float* out, int n) {
    const beast_t* b  = &beasts[v->id];
    uint32_t       r  = v->rng;
    const float    gl = v->gl, gr = v->gr, inv = S.inv;
    float          fc[2];
    for (int k = 0; k < 2; k++) fc[k] = 2 * sinf(3.1415927f * b->form[k] * v->scale * inv);
    for (int i = 0; i < n; i++, v->age++) {
        if ((v->age & 31) == 0) {  // pitch and loudness move slowly
            float t = (float)v->age * inv;
            if (v->calls > 1) t = fmodf(t, b->gap);
            const float u = t < b->t1 ? t / b->t1 : (t - b->t1) / (b->len - b->t1);
            v->f   = t > b->len ? 0 : (t < b->t1 ? b->f0 * powf(b->f1 / b->f0, u) : b->f1 * powf(b->f2 / b->f1, u)) * v->scale;
            v->env = t > b->len ? 0 : (t < 0.03f ? t / 0.03f : 1) * (t > b->len - 0.08f ? (b->len - t) / 0.08f : 1);
            v->fl  = b->flut + (b->flut1 - b->flut) * (t / b->len);
        }
        if (v->env <= 0) continue;  // between two calls
        const float f = v->f;
        v->vph        = wrap(v->vph + 2 * b->vib_hz * inv), v->fph = wrap(v->fph + 2 * b->fl_hz * inv);
        v->ph += f * (1 + b->vib * sine(v->vph)) * inv;
        if (v->ph >= 1) v->ph -= 1;
        const float x = (2 * v->ph - 1) * (1 - b->breath) + noise(&r) * b->breath * 2;
        float       y = 0;
        for (int k = 0; k < 2; k++) {  // a state-variable filter: the formant
            v->lo[k] += fc[k] * v->bp[k];
            v->bp[k] += fc[k] * (x - v->lo[k] - v->bp[k] / b->q[k]);
            y += v->bp[k] * b->amp[k];
        }
        const float env = v->env * (1 - v->fl * (0.5f + 0.5f * sine(v->fph)));
        const float d   = y * env * 0.35f;
        out[2 * i] += d * gl, out[2 * i + 1] += d * gr;
    }
    for (int k = 0; k < 2; k++)
        if (fabsf(v->lo[k]) < 1e-12f) v->lo[k] = 0, v->bp[k] = 0;
    v->rng = r, v->level = v->gain;
}

// A request into a voice: a free one, or the quietest's when it is quieter
static void take(const req_t* q) {
    voice_t* best = NULL;
    for (int i = 0; i < VOICES; i++) {
        voice_t* v = &S.v[i];
        if (v->id < 0) {
            best = v;
            break;
        }
        if (best == NULL || v->level < best->level) best = v;
    }
    if (best->id >= 0) {
        S.dropped++;
        if (best->level >= q->gain) return;
    }
    start(best, q);
    best->wait = (int32_t)((uint64_t)q->delay_ms * S.rate / 1000);
}

void sfx_mix(int16_t* io, int frames) {
    if (__atomic_load_n(&S.v, __ATOMIC_ACQUIRE) == NULL) return;
    for (uint32_t t = S.tail; t != __atomic_load_n(&S.head, __ATOMIC_ACQUIRE); t++) {
        take(&S.ring[t % RING]);
        __atomic_store_n(&S.tail, t + 1, __ATOMIC_RELEASE);
    }
    for (int at = 0; at < frames; at += BLOCK) {
        const int n = frames - at < BLOCK ? frames - at : BLOCK;
        int       now = 0;
        for (int i = 0; i < VOICES && now == 0; i++) now = S.v[i].id >= 0;
        if (now == 0 && S.lim == 1) continue;  // nothing sounds: the music as it is
        now = 0;
        memset(S.acc, 0, sizeof(float) * 2 * BLOCK);
        for (int i = 0; i < VOICES; i++) {
            voice_t* v = &S.v[i];
            if (v->id < 0) continue;
            now++;
            if (v->wait >= n) {
                v->wait -= n;
                continue;
            }
            const int skip = v->wait, left = v->len - v->age, m = n - skip < left ? n - skip : left;
            v->wait = 0;
            if (v->id == SFX_CRACKLE) crackle(v, S.acc + 2 * skip, m);
            else call(v, S.acc + 2 * skip, m);
            if (v->age >= v->len) v->id = -1;
        }
        if (now > S.most) S.most = now;
        if (now == 0 && S.lim == 1) continue;  // the music as it is
        // the sum, and a limiter: down at once, slowly back up
        int16_t* o    = io + 2 * at;
        float    peak = 0;
        for (int i = 0; i < 2 * n; i++) {
            const float x = (float)o[i] + S.acc[i];
            S.acc[i]      = x;
            peak          = x > peak ? x : -x > peak ? -x : peak;
        }
        float g = S.lim + (1 - S.lim) * 0.02f;
        if (peak * g > CEIL) g = CEIL / peak;
        S.lim = g > 0.9999f ? 1 : g;
        for (int i = 0; i < 2 * n; i++) o[i] = (int16_t)lrintf(S.acc[i] * g);
    }
}

uint32_t sfx_dropped(void) {
    return S.dropped + S.full;
}
int sfx_most(void) {
    return S.most;
}
