// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The renderer and the first milestone's bench: N textured peacocks, spinning.
// small3dlib draws; this file only shades the pixels it hands over.

#include <string.h>

#include "demo.h"

#define S3L_RESOLUTION_X           DEMO_W
#define S3L_RESOLUTION_Y           DEMO_H
#define S3L_PIXEL_FUNCTION         demo_pixel
#define S3L_PERSPECTIVE_CORRECTION 2
#define S3L_PC_APPROX_LENGTH       16
#define S3L_NEAR_CROSS_STRATEGY    1
#define S3L_SORT                   0
#define S3L_STENCIL_BUFFER         0
#define S3L_Z_BUFFER DEMO_ZBUFFER
#define S3L_REDUCED_Z_BUFFER_GRANULARITY 5

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define DEMO_HOT IRAM_ATTR
#else
#define DEMO_HOT
#endif


#include "small3dlib.h"

static const demo_scene_t* scene;
static S3L_Model3D         models[DEMO_MAX_COPIES];
static const demo_mesh_t*  model_mesh[DEMO_MAX_COPIES];
static S3L_Scene           s3l_scene;
static int                 copies = 1;
static int                 mesh_index;

static uint16_t* fb;
static uint32_t  pixels;

// The current triangle, fetched once per triangle
static uint32_t        tri_id = UINT32_MAX;
static const uint16_t* tex;
static uint32_t        tex_shift_u, tex_mask_u, tex_mask_v;
static S3L_Vec4        uv0, uv1, uv2;

static inline DEMO_HOT void demo_pixel(S3L_PixelInfo* p) {
    if (p->triangleID != tri_id) {
        tri_id                 = p->triangleID;
        const demo_mesh_t* m   = model_mesh[p->modelIndex];
        tex                    = m->texels;
        S3L_getIndexedTriangleValues(p->triangleIndex, m->triangles, m->uvs, 2, &uv0, &uv1, &uv2);
    }
    // UVs are 0..511 (S3L units); the texture is 128 wide: >> 2
    const S3L_Unit u = S3L_interpolateBarycentric(uv0.x, uv1.x, uv2.x, p->barycentric);
    const S3L_Unit v = S3L_interpolateBarycentric(uv0.y, uv1.y, uv2.y, p->barycentric);
    const uint32_t tx = ((uint32_t)u >> tex_shift_u) & tex_mask_u;
    const uint32_t ty = ((uint32_t)v >> tex_shift_u) & tex_mask_v;
    fb[p->y * DEMO_W + p->x] = tex[(ty << (9 - tex_shift_u)) + tx];
    pixels++;
}

static int log2u(uint32_t v) {
    int n = 0;
    while (v > 1) {
        v >>= 1;
        n++;
    }
    return n;
}

void demo_init(const demo_scene_t* s) {
    scene = s;
    // Every mesh has a square power-of-two texture of the same size (128):
    // the converter writes it so.
    const demo_mesh_t* m = &scene->meshes[0];
    mesh_index           = 0;
    tex_shift_u          = 9 - log2u(m->tex_w);
    tex_mask_u           = m->tex_w - 1;
    tex_mask_v           = m->tex_h - 1;
    demo_set_copies(1);
}

void demo_set_mesh(int index) {
    if (index >= 0 && index < (int)scene->mesh_count) {
        mesh_index = index;
        demo_set_copies(copies);
    }
}

int demo_copies(void) {
    return copies;
}

void demo_set_copies(int n) {
    if (n < 1) n = 1;
    if (n > DEMO_MAX_COPIES) n = DEMO_MAX_COPIES;
    copies               = n;
    const demo_mesh_t* m = &scene->meshes[mesh_index];
    for (int i = 0; i < n; i++) {
        S3L_model3DInit(m->vertices, m->vertex_count, m->triangles, m->triangle_count, &models[i]);
        model_mesh[i]                   = m;
        models[i].config.backfaceCulling = 2;
    }
    S3L_sceneInit(models, n, &s3l_scene);
}

// Night sky: a vertical gradient, row by row
static void sky(uint16_t* out) {
    for (int y = 0; y < DEMO_H; y++) {
        const unsigned r = 2 + y * 6 / DEMO_H, g = 4 + y * 14 / DEMO_H, b = 10 + y * 10 / DEMO_H;
        const uint16_t c = (uint16_t)(r << 11 | g << 5 | b);
        uint16_t*      row = out + y * DEMO_W;
        for (int x = 0; x < DEMO_W; x++) row[x] = c;
    }
}

void demo_render(uint16_t* out, uint32_t t_ms) {
    fb     = out;
    pixels = 0;
    tri_id = UINT32_MAX;
    sky(out);

    // Copies on a grid (1, 2x1, 2x2, 3x3, 4x4), each spinning at its own
    // phase. The camera fits the grid to the screen, so more copies are
    // smaller: the triangle count grows with the copies, the pixel count less.
    const demo_mesh_t* m    = &scene->meshes[mesh_index];
    const S3L_Unit     span = m->size[0] > m->size[2] ? m->size[0] : m->size[2];  // turning
    const int          cols = copies <= 1 ? 1 : copies <= 4 ? 2 : copies <= 9 ? 3 : 4;
    const int          rows = (copies + cols - 1) / cols;
    const S3L_Unit     dx = span * 11 / 10, dy = m->size[1] * 13 / 10;
    for (int i = 0; i < copies; i++) {
        S3L_Transform3D* t = &models[i].transform;
        const int        c = i % cols, r = i / cols;
        t->translation.x   = (2 * c - (cols - 1)) * dx / 2;
        t->translation.y   = ((rows - 1) - 2 * r) * dy / 2;
        t->translation.z   = 0;
        t->rotation.y      = (S3L_Unit)((t_ms * S3L_F / 4000 + i * S3L_F / 7) % S3L_F);  // a turn in 4 s
    }

    // The visible width is about 2.25 times the distance (measured on the
    // desktop): fill about 80% of it, but keep the nearest copy well behind
    // the near plane while it turns.
    S3L_Camera*    cam  = &s3l_scene.camera;
    const S3L_Unit w    = cols * dx;
    const S3L_Unit h    = rows * dy * DEMO_W / DEMO_H;
    const S3L_Unit fit  = (w > h ? w : h) * 55 / 100;
    const S3L_Unit near = span * 9 / 10;
    S3L_cameraInit(cam);
    cam->transform.translation.z = -(fit > near ? fit : near);
    cam->transform.translation.y = dy / 8;
    cam->transform.rotation.x    = -S3L_F / 64;  // look a little down

    S3L_newFrame();
    S3L_drawScene(s3l_scene);
}

uint32_t demo_pixels_drawn(void) {
    return pixels;
}
