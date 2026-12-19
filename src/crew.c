// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
#include "crew.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include "esp_heap_caps.h"
#define HOT IRAM_ATTR
static void* big_alloc(size_t n) {
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
#else
#include <stdlib.h>
#define HOT
static void* big_alloc(size_t n) {
    return malloc(n);
}
#endif

#define UNIT 512.0f
#define FINE 5.2f  // metres: the fine mesh to here, then the coarse one

typedef struct {
    int32_t parent;
    float   at[3];
} bone_t;
typedef struct {
    float    p[3];
    int8_t   n[3];
    uint8_t  bone;
    uint16_t u, v;
} vtx_t;

typedef struct {
    int           nbones;
    const bone_t* bones;
    const vtx_t*  vtx[2];  // fine, coarse
    demo_mesh_t   mesh[2];
    float         M[CREW_BONES][3][4];  // from a bone to the actor, this frame
    float         pos[3], yaw;
} actor_t;

static struct {
    int          ready;
    actor_t      actor[CREW_COUNT];
    render_obj_t obj[CREW_COUNT];
    int          nobj;
    float        eye[3];
    const char*  error;
} W;

const char* crew_error(void) {
    return W.error ? W.error : "";
}
int crew_ready(void) {
    return W.ready;
}

static uint32_t u32(const uint8_t* p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

int crew_load(uint8_t* b, size_t size) {
    memset(&W, 0, sizeof(W));
    W.error = "not a PCC1 file";
    if (size < 20 || memcmp(b, "PCC1", 4) != 0) return -1;
    const uint32_t n = u32(b + 4), tw = u32(b + 8), th = u32(b + 12), tex = u32(b + 16);
    W.error = "another crew.bin";
    if (n != CREW_COUNT * 2 || 20 + (size_t)n * 36 > size || tex + (size_t)tw * th * 2 > size) return -1;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t* h  = b + 20 + i * 36;
        actor_t*       a  = &W.actor[i / 2];
        demo_mesh_t*   m  = &a->mesh[i & 1];
        const uint32_t nb = u32(h + 12), nv = u32(h + 16), nt = u32(h + 20), bones = u32(h + 24), verts = u32(h + 28), tris = u32(h + 32);
        if (nb > CREW_BONES || bones + nb * 16 > size || verts + (size_t)nv * sizeof(vtx_t) > size || tris + (size_t)nt * 6 > size) return -1;
        memcpy(m->name, h, 12);
        a->nbones = (int)nb, a->bones = (const bone_t*)(b + bones), a->vtx[i & 1] = (const vtx_t*)(b + verts);
        m->vertex_count = nv, m->triangle_count = nt;
        m->tex_w = tw, m->tex_h = th;
        m->texels    = (const uint16_t*)(b + tex);
        m->triangles = (const uint16_t*)(b + tris);
        m->vertices   = big_alloc(nv * 12);
        m->vtx_normal = big_alloc(nv * 12);
        int32_t* uv   = big_alloc(nv * 8);
        W.error       = "no memory";
        if (!m->vertices || !m->vtx_normal || !uv) return -1;
        for (uint32_t v = 0; v < nv; v++) {
            uv[v * 2]     = (int32_t)(a->vtx[i & 1][v].u * 512 + 256) / (int32_t)tw;
            uv[v * 2 + 1] = (int32_t)(a->vtx[i & 1][v].v * 512 + 256) / (int32_t)th;
        }
        m->uvs  = uv;
        W.error = "another crew.bin";
    }
    W.ready = 1;
    return 0;
}

void crew_begin(const float eye[3]) {
    W.nobj = 0;
    memcpy(W.eye, eye, sizeof(W.eye));
}

int crew_objects(const render_obj_t** objs) {
    *objs = W.obj;
    return W.nobj;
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

static HOT void skin(const actor_t* a, int which) {
    const demo_mesh_t* m = &a->mesh[which];
    const vtx_t*       v = a->vtx[which];
    int32_t*           o = m->vertices;
    float*             n = m->vtx_normal;
    for (uint32_t i = 0; i < m->vertex_count; i++, v++, o += 3, n += 3) {
        const float(*M)[4] = a->M[v->bone];
        const float x = v->p[0] * UNIT, y = v->p[1] * UNIT, z = v->p[2] * UNIT;
        const float nx = v->n[0] * (1 / 127.0f), ny = v->n[1] * (1 / 127.0f), nz = v->n[2] * (1 / 127.0f);
        for (int r = 0; r < 3; r++) {
            o[r] = (int32_t)(M[r][0] * x + M[r][1] * y + M[r][2] * z + M[r][3] * UNIT);
            n[r] = M[r][0] * nx + M[r][1] * ny + M[r][2] * nz;
        }
    }
}

void crew_add(int who, float x, float y, float z, float yaw, const pose_t* p) {
    if (!W.ready || W.nobj >= CREW_COUNT) return;
    actor_t* a = &W.actor[who];
    static const float one[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    static const pose_t rest;
    if (p == NULL) p = &rest;
    for (int i = 0; i < a->nbones; i++) {
        const bone_t* b = &a->bones[i];
        float         at[3] = {b->at[0], b->at[1], b->at[2]};
        if (i == 0)
            for (int k = 0; k < 3; k++) at[k] += p->lift[k];
        joint(b->parent < 0 ? one : (const float(*)[4])a->M[b->parent], at, &p->j[i], p->scale[i] > 0 ? p->scale[i] : 1.0f, a->M[i]);
    }
    a->pos[0] = x, a->pos[1] = y, a->pos[2] = z, a->yaw = yaw;
    const float dx = x - W.eye[0], dy = y + 0.8f - W.eye[1], dz = z - W.eye[2];
    const int   far = dx * dx + dy * dy + dz * dz > FINE * FINE;
    demo_mesh_t* m  = &a->mesh[far];
    skin(a, 1);  // its shadow is always the coarse one's
    if (!far) skin(a, 0);
    m->lod[0] = far ? NULL : &a->mesh[1];
    const float r = who < PEOPLE ? 1.15f : who >= POWER ? 2.2f : 1.3f;
    m->sphere[0] = 0, m->sphere[1] = (int32_t)((who < PEOPLE ? 1.0f : 0.6f) * UNIT), m->sphere[2] = 0, m->sphere[3] = (int32_t)(r * UNIT);
    memcpy(a->mesh[1].sphere, m->sphere, sizeof(m->sphere));
    render_obj_t* o = &W.obj[W.nobj++];
    memset(o, 0, sizeof(*o));
    o->mesh   = m;
    o->pos[0] = x * UNIT, o->pos[1] = y * UNIT, o->pos[2] = z * UNIT;
    o->rot[1] = -yaw * 512 / (2 * 3.14159265f);
    o->scale  = 512;
    o->shadow = who < POWER;
}

void crew_point(int who, int bone, const float l[3], float out[3]) {
    const actor_t* a = &W.actor[who];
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
