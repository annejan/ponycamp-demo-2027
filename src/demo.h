// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The demo, without any platform: the desktop (SDL2) and the badge both call
// these functions with the same scene blob.

#pragma once

#include <stddef.h>
#include <stdint.h>

#define DEMO_W 400
#define DEMO_H 240

#ifndef DEMO_ZBUFFER
#define DEMO_ZBUFFER 2  // small3dlib z-buffer: 1 is 32-bit, 2 is 8-bit (a quarter of the memory)
#endif

#define DEMO_MAX_MESHES 16
#define DEMO_MAX_COPIES 16

typedef struct {
    char            name[16];
    uint32_t        vertex_count;
    uint32_t        triangle_count;
    uint32_t        tex_w, tex_h;
    int32_t*        vertices;   // x, y, z in S3L units, Z flipped and centred at load
    const int32_t*  uvs;        // u, v in S3L units
    const uint16_t* triangles;  // 3 indices per triangle
    const uint16_t* texels;     // RGB565, tex_w * tex_h
    int32_t         center[3];  // middle of the bounding box, before centring
    int32_t         size[3];    // extent of the bounding box
} demo_mesh_t;

typedef struct {
    uint32_t    mesh_count;
    demo_mesh_t meshes[DEMO_MAX_MESHES];
} demo_scene_t;

// Parses a blob from tools/glb2blob.py. The blob must stay in memory and be
// writable: the vertices are changed in place. Returns 0, or -1 with a
// message in demo_error().
int         demo_scene_load(demo_scene_t* scene, uint8_t* blob, size_t size);
const char* demo_error(void);

// The milestone bench: `copies` copies of one mesh (0 at the start), spinning.
void     demo_init(const demo_scene_t* scene);
void     demo_set_mesh(int index);
void     demo_set_copies(int copies);
int      demo_copies(void);
void     demo_render(uint16_t* fb, uint32_t t_ms);  // fb: DEMO_W x DEMO_H RGB565
uint32_t demo_pixels_drawn(void);                    // in the last demo_render
