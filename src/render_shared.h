// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// What render.c works out once a frame and both bands (render_core.c, built
// twice) read while they draw.

#pragma once

#include "render.h"

#define RENDER_BANDS    2
#define RENDER_BAND_W   (DEMO_W / RENDER_BANDS)
// 8-bit depth in steps of 64/512: 1/8 m, 32 m deep
#define RENDER_Z_GRANULARITY 6

typedef struct {
    uint16_t*             fb;
    const render_obj_t*   objs;
    int                   count;
    const render_light_t* light;
    float                 obj_sun[RENDER_MAX_OBJECTS][3];
    float                 obj_fire[RENDER_MAX_OBJECTS][3];
    float                 obj_scale[RENDER_MAX_OBJECTS];
    float                 obj_rot[RENDER_MAX_OBJECTS][3][3];  // object to world
    float                 obj_pos[RENDER_MAX_OBJECTS][3];     // metres
    float                 cam_pos[3];
    int32_t               cam_matrix[4][4];  // small3dlib's S3L_Mat4: [column][row]
    int32_t               focal;
    void (*background)(uint16_t* fb, int x0, int x1);
    int                   debug;
    uint64_t (*clock_us)(void);
    uint32_t              band_us[RENDER_BANDS];
} render_shared_t;

extern render_shared_t render_shared;

// Band 0 (render_core.c) also does the frame's shared work, with its
// small3dlib.
void rc0_prepare_camera(const render_cam_t* cam);
void rc0_prepare_objects(void);
void rc0_draw(void);
void rc1_draw(void);
uint8_t  rc0_zbuf(int x, int y);
uint8_t  rc1_zbuf(int x, int y);
uint32_t rc0_pixels(void), rc1_pixels(void), rc0_triangles(void), rc1_triangles(void);
