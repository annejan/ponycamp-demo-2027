// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// Reads the scene blob that tools/glb2blob.py writes (layout in that file).

#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "demo.h"

static char error[96];

const char* demo_error(void) {
    return error;
}

static uint32_t u32(const uint8_t* p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

#define NEED(n)                                                                          \
    do {                                                                                 \
        if ((size_t)(n) > size - off) {                                                  \
            snprintf(error, sizeof(error), "blob cut off at %zu of %zu", off, size);     \
            return -1;                                                                   \
        }                                                                                \
    } while (0)

int demo_scene_load(demo_scene_t* scene, uint8_t* blob, size_t size) {
    size_t off = 0;
    memset(scene, 0, sizeof(*scene));
    NEED(12);
    if (memcmp(blob, "PC27", 4) != 0 || u32(blob + 4) != 1) {
        snprintf(error, sizeof(error), "not a version 1 PC27 blob");
        return -1;
    }
    uint32_t count = u32(blob + 8);
    off            = 12;
    if (count > DEMO_MAX_MESHES) {
        snprintf(error, sizeof(error), "%u meshes, at most %d", (unsigned)count, DEMO_MAX_MESHES);
        return -1;
    }
    for (uint32_t i = 0; i < count; i++) {
        demo_mesh_t* m = &scene->meshes[i];
        NEED(32);
        memcpy(m->name, blob + off, 15);
        m->vertex_count   = u32(blob + off + 16);
        m->triangle_count = u32(blob + off + 20);
        m->tex_w          = u32(blob + off + 24);
        m->tex_h          = u32(blob + off + 28);
        off += 32;
        if (m->vertex_count > 65535 || m->triangle_count > 65535) {
            snprintf(error, sizeof(error), "%s: too big", m->name);
            return -1;
        }
        NEED(m->vertex_count * 12);
        m->vertices = (int32_t*)(blob + off);
        off += m->vertex_count * 12;
        NEED(m->vertex_count * 8);
        m->uvs = (const int32_t*)(blob + off);
        off += m->vertex_count * 8;
        NEED(m->triangle_count * 6);
        m->triangles = (const uint16_t*)(blob + off);
        off += (m->triangle_count * 6 + 3) & ~3u;
        NEED(m->tex_w * m->tex_h * 2);
        m->texels = (const uint16_t*)(blob + off);
        off += (m->tex_w * m->tex_h * 2 + 3) & ~3u;

        // glTF looks down -Z, small3dlib down +Z: mirror Z. The winding turns
        // with it, which the renderer's culling takes into account.
        int32_t lo[3] = {INT32_MAX, INT32_MAX, INT32_MAX}, hi[3] = {INT32_MIN, INT32_MIN, INT32_MIN};
        for (uint32_t v = 0; v < m->vertex_count; v++) {
            int32_t* p = m->vertices + v * 3;
            p[2]       = -p[2];
            for (int a = 0; a < 3; a++) {
                if (p[a] < lo[a]) lo[a] = p[a];
                if (p[a] > hi[a]) hi[a] = p[a];
            }
        }
        for (int a = 0; a < 3; a++) {
            m->center[a] = (lo[a] + hi[a]) / 2;
            m->size[a]   = hi[a] - lo[a];
        }
        // Around the middle of the box on X and Z, so that a model spins in
        // place, and standing on y = 0
        m->center[1] = lo[1];
        for (uint32_t v = 0; v < m->vertex_count * 3; v++) {
            m->vertices[v] -= m->center[v % 3];
        }
        if (demo_mesh_prepare(m) != 0) {
            snprintf(error, sizeof(error), "%s: no memory for the normals", m->name);
            return -1;
        }
    }
    scene->mesh_count = count;
    return 0;
}

// glTF meshes turn counter-clockwise seen from outside. Mirrored in Z they
// turn the other way, so the outward normal is -(e1 x e2); proc.c builds its
// meshes the same way round.
int demo_mesh_prepare(demo_mesh_t* m) {
    // Bounding sphere: the middle of the box, and the farthest vertex from it
    int32_t lo[3] = {INT32_MAX, INT32_MAX, INT32_MAX}, hi[3] = {INT32_MIN, INT32_MIN, INT32_MIN};
    for (uint32_t v = 0; v < m->vertex_count; v++) {
        for (int a = 0; a < 3; a++) {
            const int32_t c = m->vertices[v * 3 + a];
            if (c < lo[a]) lo[a] = c;
            if (c > hi[a]) hi[a] = c;
        }
    }
    double r2 = 0;
    for (int a = 0; a < 3; a++) m->sphere[a] = (lo[a] + hi[a]) / 2;
    for (uint32_t v = 0; v < m->vertex_count; v++) {
        double d2 = 0;
        for (int a = 0; a < 3; a++) {
            const double d = (double)m->vertices[v * 3 + a] - m->sphere[a];
            d2 += d * d;
        }
        if (d2 > r2) r2 = d2;
    }
    m->sphere[3] = (int32_t)sqrt(r2) + 1;
    free(m->tri_normal);
    free(m->tri_centre);
    m->tri_normal = malloc(m->triangle_count * 3 * sizeof(float));
    m->tri_centre = malloc(m->triangle_count * 3 * sizeof(float));
    if (m->tri_normal == NULL || m->tri_centre == NULL) return -1;
    for (uint32_t t = 0; t < m->triangle_count; t++) {
        const int32_t* a = m->vertices + m->triangles[t * 3] * 3;
        const int32_t* b = m->vertices + m->triangles[t * 3 + 1] * 3;
        const int32_t* c = m->vertices + m->triangles[t * 3 + 2] * 3;
        const float    e1[3] = {(float)(b[0] - a[0]), (float)(b[1] - a[1]), (float)(b[2] - a[2])};
        const float    e2[3] = {(float)(c[0] - a[0]), (float)(c[1] - a[1]), (float)(c[2] - a[2])};
        float          n[3]  = {-(e1[1] * e2[2] - e1[2] * e2[1]), -(e1[2] * e2[0] - e1[0] * e2[2]),
                                -(e1[0] * e2[1] - e1[1] * e2[0])};
        const float    len   = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        for (int k = 0; k < 3; k++) {
            m->tri_normal[t * 3 + k] = len > 0.0f ? n[k] / len : 0.0f;
            m->tri_centre[t * 3 + k] = (a[k] + b[k] + c[k]) / (3.0f * 512.0f);
        }
    }
    return 0;
}

const demo_mesh_t* demo_find_mesh(const demo_scene_t* scene, const char* name) {
    for (uint32_t i = 0; i < scene->mesh_count; i++) {
        if (strcmp(scene->meshes[i].name, name) == 0) return &scene->meshes[i];
    }
    return NULL;
}
