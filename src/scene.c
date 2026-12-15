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

#ifdef ESP_PLATFORM
// Everything here to PSRAM: malloc puts blocks under 16K in internal RAM,
// and the meshes' many small arrays would take what the tasks' stacks and
// the renderer's tiles need.
#include "esp_heap_caps.h"
#define PS_CAPS          (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
#define malloc(n)        heap_caps_malloc((n), PS_CAPS)
#define calloc(n, s)     heap_caps_calloc((n), (s), PS_CAPS)
#define realloc(p, n)    heap_caps_realloc((p), (n), PS_CAPS)
#endif

static char error[96];

static int demo_mesh_prepare_one(demo_mesh_t* m);
void       demo_mesh_free_lod(demo_mesh_t* l);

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
static const demo_mesh_t* sort_mesh;
static int by_position(const void* a, const void* b) {
    const int32_t* p = sort_mesh->vertices + *(const uint32_t*)a * 3;
    const int32_t* q = sort_mesh->vertices + *(const uint32_t*)b * 3;
    for (int k = 0; k < 3; k++) {
        if (p[k] != q[k]) return p[k] < q[k] ? -1 : 1;
    }
    return 0;
}

// Vertices at one place that differ only in their texture coordinates (a UV
// seam) share their normals, where the surfaces meet at less than about 60
// degrees: a seam is not lit as an edge, and a box keeps its edges.
static void smooth_seams(demo_mesh_t* m) {
    const uint32_t n     = m->vertex_count;
    uint32_t*      order = malloc(n * sizeof(uint32_t));
    float*         sum   = malloc(n * 3 * sizeof(float));
    if (order == NULL || sum == NULL) {
        free(order);
        free(sum);
        return;
    }
    for (uint32_t i = 0; i < n; i++) order[i] = i;
    sort_mesh = m;
    qsort(order, n, sizeof(uint32_t), by_position);
    memcpy(sum, m->vtx_normal, n * 3 * sizeof(float));
    for (uint32_t i = 0; i < n;) {
        uint32_t j = i + 1;
        while (j < n && by_position(&order[i], &order[j]) == 0) j++;
        for (uint32_t a = i; a < j; a++) {
            const float* na = m->vtx_normal + order[a] * 3;
            const float  la = sqrtf(na[0] * na[0] + na[1] * na[1] + na[2] * na[2]) + 1e-20f;
            for (uint32_t b = i; b < j; b++) {
                if (a == b) continue;
                const float* nb = m->vtx_normal + order[b] * 3;
                const float  lb = sqrtf(nb[0] * nb[0] + nb[1] * nb[1] + nb[2] * nb[2]) + 1e-20f;
                if ((na[0] * nb[0] + na[1] * nb[1] + na[2] * nb[2]) / (la * lb) > 0.5f) {
                    for (int k = 0; k < 3; k++) sum[order[a] * 3 + k] += nb[k];
                }
            }
        }
        i = j;
    }
    memcpy(m->vtx_normal, sum, n * 3 * sizeof(float));
    free(order);
    free(sum);
}

// ------------------------------------------------------------------ LODs
//
// A simpler copy of a mesh by vertex clustering: the vertices in one cell of
// a grid over the mesh's box become one, at their average place. Vertices
// whose texture coordinates are far apart (both sides of a UV seam) keep one
// vertex each, at that same place: no cracks, and no triangle stretched
// across the texture. The triangles that lose a corner go.

typedef struct {
    uint32_t key_pos, key_uv, index;
} lod_key_t;

static int by_lod_key(const void* a, const void* b) {
    const lod_key_t* p = a;
    const lod_key_t* q = b;
    if (p->key_pos != q->key_pos) return p->key_pos < q->key_pos ? -1 : 1;
    if (p->key_uv != q->key_uv) return p->key_uv < q->key_uv ? -1 : 1;
    return p->index < q->index ? -1 : p->index > q->index;
}

#define LOD_UV_CELLS 8  // across the texture

static demo_mesh_t* make_lod(const demo_mesh_t* m, int grid) {
    const uint32_t n = m->vertex_count;
    int32_t        lo[3] = {INT32_MAX, INT32_MAX, INT32_MAX}, hi[3] = {INT32_MIN, INT32_MIN, INT32_MIN};
    for (uint32_t v = 0; v < n; v++) {
        for (int a = 0; a < 3; a++) {
            const int32_t c = m->vertices[v * 3 + a];
            if (c < lo[a]) lo[a] = c;
            if (c > hi[a]) hi[a] = c;
        }
    }
    int32_t ext = 1;
    for (int a = 0; a < 3; a++) {
        if (hi[a] - lo[a] > ext) ext = hi[a] - lo[a];
    }
    const int64_t cell = ext / grid + 1;

    lod_key_t* keys    = malloc(n * sizeof(lod_key_t));
    uint32_t*  remap   = malloc(n * sizeof(uint32_t));
    int32_t*   verts   = malloc(n * 3 * sizeof(int32_t));
    int32_t*   uvs     = malloc(n * 2 * sizeof(int32_t));
    uint16_t*  tris    = malloc(m->triangle_count * 3 * sizeof(uint16_t));
    demo_mesh_t* l     = calloc(1, sizeof(demo_mesh_t));
    if (!keys || !remap || !verts || !uvs || !tris || !l) goto fail;

    const int32_t uv_cell = 512 / LOD_UV_CELLS;
    for (uint32_t v = 0; v < n; v++) {
        uint32_t kp = 0;
        for (int a = 0; a < 3; a++) {
            const uint32_t c = (uint32_t)((m->vertices[v * 3 + a] - lo[a]) / cell);
            kp               = kp * 1024u + (c & 1023u);
        }
        const int32_t u  = m->uvs[v * 2], w = m->uvs[v * 2 + 1];
        const int32_t cu = (u >= 0 ? u : u - uv_cell + 1) / uv_cell, cw = (w >= 0 ? w : w - uv_cell + 1) / uv_cell;
        keys[v]          = (lod_key_t){kp, (uint32_t)(cu & 0xffff) << 16 | (uint32_t)(cw & 0xffff), v};
    }
    qsort(keys, n, sizeof(lod_key_t), by_lod_key);

    // One new vertex per (place, UV area); the place is the average of the
    // whole cell, so every vertex of a cell lands on the same point
    uint32_t out = 0;
    for (uint32_t i = 0; i < n;) {
        uint32_t j = i;
        int64_t  sum[3] = {0, 0, 0};
        while (j < n && keys[j].key_pos == keys[i].key_pos) {
            for (int a = 0; a < 3; a++) sum[a] += m->vertices[keys[j].index * 3 + a];
            j++;
        }
        const int32_t place[3] = {(int32_t)(sum[0] / (int64_t)(j - i)), (int32_t)(sum[1] / (int64_t)(j - i)),
                                  (int32_t)(sum[2] / (int64_t)(j - i))};
        for (uint32_t a = i; a < j;) {
            uint32_t b     = a;
            int64_t  su    = 0, sw = 0;
            while (b < j && keys[b].key_uv == keys[a].key_uv) {
                su += m->uvs[keys[b].index * 2];
                sw += m->uvs[keys[b].index * 2 + 1];
                remap[keys[b].index] = out;
                b++;
            }
            for (int c = 0; c < 3; c++) verts[out * 3 + c] = place[c];
            uvs[out * 2]     = (int32_t)(su / (int64_t)(b - a));
            uvs[out * 2 + 1] = (int32_t)(sw / (int64_t)(b - a));
            out++;
            a = b;
        }
        i = j;
    }

    uint32_t nt = 0;
    for (uint32_t t = 0; t < m->triangle_count; t++) {
        const uint32_t a = remap[m->triangles[t * 3]], b = remap[m->triangles[t * 3 + 1]],
                       c = remap[m->triangles[t * 3 + 2]];
        const int32_t* pa = verts + a * 3;
        const int32_t* pb = verts + b * 3;
        const int32_t* pc = verts + c * 3;
        // gone: two corners at one place (a seam keeps two vertices there)
        if (memcmp(pa, pb, 12) == 0 || memcmp(pb, pc, 12) == 0 || memcmp(pa, pc, 12) == 0) continue;
        tris[nt * 3]     = (uint16_t)a;
        tris[nt * 3 + 1] = (uint16_t)b;
        tris[nt * 3 + 2] = (uint16_t)c;
        nt++;
    }
    if (nt == 0) goto fail;

    memcpy(l->name, m->name, sizeof(l->name));
    l->vertex_count   = out;
    l->triangle_count = nt;
    l->tex_w          = m->tex_w;
    l->tex_h          = m->tex_h;
    l->vertices       = realloc(verts, out * 3 * sizeof(int32_t));
    l->uvs            = realloc(uvs, out * 2 * sizeof(int32_t));
    l->triangles      = realloc(tris, nt * 3 * sizeof(uint16_t));
    l->texels         = m->texels;
    memcpy(l->center, m->center, sizeof(l->center));
    memcpy(l->size, m->size, sizeof(l->size));
    free(keys);
    free(remap);
    if (l->vertices == NULL || l->uvs == NULL || l->triangles == NULL || demo_mesh_prepare_one(l) != 0) {
        demo_mesh_free_lod(l);
        return NULL;
    }
    return l;

fail:
    free(keys);
    free(remap);
    free(verts);
    free(uvs);
    free(tris);
    free(l);
    return NULL;
}

void demo_mesh_free_lod(demo_mesh_t* l) {
    if (l == NULL) return;
    free(l->vertices);
    free((void*)l->uvs);
    free((void*)l->triangles);
    free(l->vtx_normal);
    free(l->tri_normal);
    free(l->tri_centre);
    free(l);
}

// What the LODs keep of the full mesh's triangles, at most
static const float lod_share[DEMO_LODS] = {0.35f, 0.12f, 0.04f};
// The grids tried, cells across the mesh's longest side, finest first
static const int lod_grids[] = {40, 32, 26, 21, 17, 14, 12, 10, 8, 7, 6, 5, 4, 3};
#define LOD_MIN_TRIANGLES 200  // fewer: low-poly already; a copy loses heads and horns (campers: 170)

int demo_mesh_prepare(demo_mesh_t* m) {
    if (demo_mesh_prepare_one(m) != 0) return -1;
    for (int i = 0; i < DEMO_LODS; i++) {
        demo_mesh_free_lod(m->lod[i]);
        m->lod[i] = NULL;
    }
    if (m->triangle_count < LOD_MIN_TRIANGLES) return 0;
    size_t g = 0;
    for (int i = 0; i < DEMO_LODS; i++) {
        // the finest grid that keeps at most this LOD's share
        const uint32_t want = (uint32_t)(m->triangle_count * lod_share[i]);
        demo_mesh_t*   l    = NULL;
        for (; g < sizeof(lod_grids) / sizeof(lod_grids[0]); g++) {
            demo_mesh_t* t = make_lod(m, lod_grids[g]);
            if (t != NULL && t->triangle_count <= want) {
                l = t;
                break;
            }
            demo_mesh_free_lod(t);
        }
        if (l != NULL && i > 0 && l->triangle_count >= m->lod[i - 1]->triangle_count) {
            demo_mesh_free_lod(l);  // a coarser grid can keep more
            l = NULL;
        }
        if (l == NULL) break;
        // the copy is culled and sorted with the full mesh's sphere
        memcpy(l->sphere, m->sphere, sizeof(l->sphere));
        m->lod[i] = l;
        g++;
    }
#ifndef ESP_PLATFORM
    if (getenv("R3D_LIST")) {
        fprintf(stderr, "LOD %-12s %5u", m->name, (unsigned)m->triangle_count);
        for (int i = 0; i < DEMO_LODS; i++) fprintf(stderr, " %5u", m->lod[i] ? (unsigned)m->lod[i]->triangle_count : 0u);
        fprintf(stderr, "\n");
    }
#endif
    return 0;
}

static int demo_mesh_prepare_one(demo_mesh_t* m) {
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
    free(m->vtx_normal);
    m->vtx_normal = calloc(m->vertex_count * 3, sizeof(float));
    if (m->vtx_normal == NULL) return -1;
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
            // vertex normals: the sum of the faces', weighted by their area
            for (int v = 0; v < 3; v++) m->vtx_normal[m->triangles[t * 3 + v] * 3 + k] += n[k];
        }
    }
    smooth_seams(m);
    for (uint32_t v = 0; v < m->vertex_count; v++) {
        float*      n   = m->vtx_normal + v * 3;
        const float len = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (len > 0.0f) {
            n[0] /= len, n[1] /= len, n[2] /= len;
        } else {
            n[1] = 1.0f;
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
