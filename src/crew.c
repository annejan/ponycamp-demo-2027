// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
#include "crew.h"

#include "fastmath.h"
#include <stdio.h>
#include <string.h>

#include <stdlib.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
static void* big_alloc(size_t n) {
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
#else
#define big_alloc malloc
#endif


typedef struct {
    int32_t parent;
    float   at[3];
} bone_t;

static struct {
    int            ready;
    stage_actor_t* actor;  // CREW_COUNT
    const bone_t*  bones[CREW_COUNT];
    stage_actor_t* here[CREW_COUNT];
    int            nhere;
    const uint16_t* texture;
    const char*    error;
} W;

const char* crew_error(void) {
    return W.error ? W.error : "";
}
int crew_ready(void) {
    return W.ready;
}
const uint16_t* crew_texture(void) {
    return W.texture;
}

static uint32_t u32(const uint8_t* p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

int crew_load(uint8_t* b, size_t size) {
    stage_actor_t* actors = W.actor != NULL ? W.actor : big_alloc(CREW_COUNT * sizeof(stage_actor_t));
    memset(&W, 0, sizeof(W));
    W.actor = actors;
    W.error = "not a PCC3 file";
    if (size < 20 || memcmp(b, "PCC3", 4) != 0) return -1;
    W.error = "no memory";
    if (actors == NULL) return -1;
    memset(actors, 0, CREW_COUNT * sizeof(stage_actor_t));
    const uint32_t n = u32(b + 4), tw = u32(b + 8), th = u32(b + 12), tex = u32(b + 16);
    W.error = "another crew.bin";
    if (n != CREW_COUNT * STAGE_LODS || tw != 512 || th != 256 || 20 + (size_t)n * 36 > size || tex + (size_t)tw * th * 2 > size) return -1;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t* h   = b + 20 + i * 36;
        const int      who = (int)i / STAGE_LODS;
        stage_actor_t* a   = &W.actor[who];
        const uint32_t nb = u32(h + 12), nv = u32(h + 16), nt = u32(h + 20), bones = u32(h + 24), verts = u32(h + 28), tris = u32(h + 32);
        if (nb > CREW_BONES || nv > STAGE_VERTS || nt > 65535) return -1;
        if (bones + nb * 16 > size || verts + (size_t)nv * sizeof(stage_vtx_t) > size || tris + (size_t)nt * 6 > size) return -1;
        a->nbones = (int)nb, W.bones[who] = (const bone_t*)(b + bones);
        const stage_vtx_t* v = (const stage_vtx_t*)(b + verts);
        float(*place)[5] = malloc(nv * sizeof(*place));
        for (uint32_t j = 0; place != NULL && j < nv; j++) {
            memcpy(place[j], v[j].p, 12);
            place[j][3] = v[j].u, place[j][4] = v[j].v;
        }
        static const float slip[STAGE_LODS] = {3, 6, 12, 20, 1e9f};  // less detail, less care; the shadow has no texture
        const int nq = place != NULL ? stage_pair((uint16_t*)(b + tris), (int)nt, (const float(*)[5])place, 0.02f, slip[i % STAGE_LODS]) : 0;
        free(place);
        a->mesh[i % STAGE_LODS] = (stage_mesh_t){.v = v, .quads = (const uint16_t*)(b + tris), .nv = (uint16_t)nv, .nq = (uint16_t)nq, .nt = (uint16_t)(nt - (uint32_t)nq * 2)};
#ifndef ESP_PLATFORM
        if (getenv("CREW_LIST")) printf("%s: %u vertices, %u triangles, %d quads\n", (const char*)h, (unsigned)nv, (unsigned)nt, nq);
#endif
        a->centre = who < PEOPLE ? 1.0f : 0.6f;
        a->radius = who < PEOPLE ? 1.15f : who >= POWER ? 2.2f : 1.3f;
        a->shadow = who < POWER;
    }
    W.texture = (const uint16_t*)(b + tex);
    W.ready   = 1;
    return 0;
}

void crew_begin(void) {
    W.nhere = 0;
}

int crew_actors(stage_actor_t* const** actors) {
    *actors = W.here;
    return W.nhere;
}

int crew_body(int who, float foot[3], float* r, float* tall) {
    if (who > PEACOCK) return 0;
    for (int i = 0; i < W.nhere; i++)
        if (W.here[i] == &W.actor[who]) {
            memcpy(foot, W.here[i]->pos, 3 * sizeof(float));
            *r    = who < PEOPLE ? 0.55f : who < GOAT ? 0.85f : 0.60f;
            *tall = who < PEOPLE ? 1.75f : who < GOAT ? 1.35f : 0.80f;
            return 1;
        }
    return 0;
}

// parent * (move by `at`, turn, size)
static void joint(const float P[3][4], const float at[3], const joint_t* j, float s, float M[3][4]) {
    const float sx = sinf(j->a[0]), cx = cosf(j->a[0]), sy = sinf(j->a[1]), cy = cosf(j->a[1]), sz = sinf(j->a[2]), cz = cosf(j->a[2]);
    // turned round x first, then z, then y
    const float R[3][3] = {{cy * cz, -cy * sz * cx + sy * sx, cy * sz * sx + sy * cx},
                           {sz, cz * cx, -cz * sx},
                           {-sy * cz, sy * sz * cx + cy * sx, -sy * sz * sx + cy * cx}};
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) M[r][c] = (P[r][0] * R[0][c] + P[r][1] * R[1][c] + P[r][2] * R[2][c]) * s;
        M[r][3] = P[r][0] * at[0] + P[r][1] * at[1] + P[r][2] * at[2] + P[r][3];
    }
}

void crew_add(int who, float x, float y, float z, float yaw, const pose_t* p) {
    if (!W.ready || W.nhere >= CREW_COUNT) return;
    stage_actor_t* a = &W.actor[who];
    static const float one[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    static const pose_t rest;
    if (p == NULL) p = &rest;
    for (int i = 0; i < a->nbones; i++) {
        const bone_t* b = &W.bones[who][i];
        float         at[3] = {b->at[0], b->at[1], b->at[2]};
        if (i == 0)
            for (int k = 0; k < 3; k++) at[k] += p->lift[k];
        joint(b->parent < 0 ? one : (const float(*)[4])a->M[b->parent], at, &p->j[i], p->scale[i] > 0 ? p->scale[i] : 1.0f, a->M[i]);
    }
    a->pos[0] = x, a->pos[1] = y, a->pos[2] = z, a->yaw = yaw;
    W.here[W.nhere++] = a;
}

void crew_point(int who, int bone, const float l[3], float out[3]) {
    const stage_actor_t* a = &W.actor[who];
    const float(*M)[4] = a->M[bone];
    float p[3];
    for (int r = 0; r < 3; r++) p[r] = M[r][0] * l[0] + M[r][1] * l[1] + M[r][2] * l[2] + M[r][3];
    const float s = sinf(a->yaw), c = cosf(a->yaw);
    out[0] = a->pos[0] + c * p[0] + s * p[2];
    out[1] = a->pos[1] + p[1];
    out[2] = a->pos[2] - s * p[0] + c * p[2];
}

void pose_mix(pose_t* out, const pose_t* a, const pose_t* b, float k) {
    const float* p = (const float*)a;
    const float* q = (const float*)b;
    float*       o = (float*)out;
    for (size_t i = 0; i < sizeof(pose_t) / sizeof(float); i++) o[i] = p[i] + (q[i] - p[i]) * k;
}
