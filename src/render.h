// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The 3D renderer (src/r3d.c): textured meshes lit per vertex (ambient, a
// sun, one fire) with fog, drawn in tiles on both cores, and additive glow
// particles hidden behind the meshes. Units: 512 = 1.0 (one metre), angles
// 512 = one full turn, as in small3dlib, which it replaces.

#pragma once

#include <stdint.h>

#include "demo.h"

#define RENDER_MAX_OBJECTS 128

typedef struct {
    const demo_mesh_t* mesh;
    int32_t            pos[3];
    float              rot[3];  // x pitch, y yaw, z roll; 512 = a turn, not rounded
    int32_t            scale;   // 512 = as converted
    uint8_t            emissive;
    uint8_t            two_sided;
    uint8_t            shadow;  // casts one on RENDER_GROUND (render_set_shadow)
} render_obj_t;

typedef struct {
    int32_t pos[3];
    float   rot[3];  // 512 = a turn, not rounded: whole steps of 0.7 degrees jerk a slow pan
    int32_t focal;  // 512 = 90 degrees across
} render_cam_t;

typedef struct {
    float sun_dir[3];  // towards the sun, unit length
    float sun[3];      // RGB, 1.0 = the texture's own colour
    float ambient[3];
    float fire_pos[3];  // in metres
    float fire[3];
    float fire_radius;  // metres
    float fog[3];       // RGB the far triangles fade to
    float fog_start, fog_end;  // metres from the camera; fog_end 0: none
} render_light_t;

typedef struct {
    float    pos[3];  // metres
    float    size;    // radius in metres
    uint16_t colour;  // RGB565 at full strength
    uint8_t  strength;
} render_particle_t;

// Sets the camera for render_project, render_frame and render_particles.
void render_camera(const render_cam_t* cam);
// Draws the frame: the background (render_set_background), the objects, then
// the particles given to render_set_particles before it.
void render_frame(uint16_t* fb, const render_obj_t* objs, int count, const render_light_t* light);
// Particles for the next render_frame, hidden where a mesh is nearer.
void render_set_particles(const render_particle_t* parts, int count);
// Screen position and depth (S3L units) of a point in metres. Returns 0
// when it is behind the camera.
int      render_project(const float p[3], int* x, int* y, int32_t* depth);
uint32_t render_pixels_drawn(void);
uint32_t render_triangles_drawn(void);  // counted once per tile it reaches
uint32_t render_band_pixels(int band);

// The left and right halves draw at the same time when the platform gives a
// worker on the other core: start(fn) runs fn there, join() waits for it.
// Without one they draw one after the other.
// Paints the background of the block x0, y0, w x h of the picture into
// `buf` (its rows `stride` pixels apart), before the triangles; called for
// each tile, on whichever core draws it.
typedef void (*render_background_fn)(uint16_t* buf, int stride, int x0, int y0, int w, int h);
void render_set_background(render_background_fn fn);

// Switches for measuring (RENDER_DEBUG_*): what a pixel costs without its
// texture read, its light, or anything after small3dlib's depth test.
#define RENDER_DEBUG_NO_TEXTURE 1
#define RENDER_DEBUG_NO_LIGHT   2
#define RENDER_DEBUG_NO_PIXEL   4
void render_set_debug(int flags);
// ---- The baked set (tools/camp): surfaces whose light Cycles worked out.
// A texel holds two RGB565 pictures, one for each group of lights (the night
// in the low half, the camp fire in the high half); a pixel is
// night * ka + fire * kb. Texels lie in blocks of 4x4, so that a cache line
// is a block and not a row. A texel of 0 is a hole (RENDER_CUTOUT).
#define RENDER_LEVELS 6
typedef struct {
    uint16_t    w, h;  // level 0; w a power of two
    uint8_t     levels;
    uint8_t     first;  // the levels before it are not there
    const void* level[RENDER_LEVELS];  // uint32_t, or uint16_t for RENDER_SKY
} render_tex_t;

enum { RENDER_OPAQUE, RENDER_GROUND, RENDER_CUTOUT, RENDER_SKY, RENDER_WATER };

typedef struct {
    const float*        verts;  // x, y, z in metres, u, v in texels
    const uint16_t*     tris;
    uint16_t            nv, nt;
    float               sphere[4];  // metres
    const render_tex_t* tex;
    float               density;  // texels a metre, to choose the level
    uint8_t             mode;
    uint8_t             two_sided;
} render_chunk_t;

// A picture that stands on the ground and turns to the camera: grass, reeds
typedef struct {
    float pos[3];
    float w, h, lean;  // metres; lean: how far the top is blown aside
    float u0, v0, u1, v1;
    float k[6];  // RGB for the night's half, RGB for the fire's
} render_card_t;

typedef struct {
    const render_chunk_t* chunks;
    int                   nchunks;
    const render_tex_t*   card_tex;
    const render_card_t*  cards;
    int                   ncards;
    float                 ka[3], kb[3];  // the two groups' light now, 1.0 = as baked
    float                 sky[3];
    // the fire's shadows: from this point on to the ground at y = 0; 0 none, 1 all
    float                 shadow_from[3], shadow;
    float                 water_t;  // seconds, for the ripples
    float                 pond[3];  // its middle: what is nearer than this is not mirrored
} render_set_t;
// For the next render_frame only
void render_set_set(const render_set_t* set);

// A picture added to what is behind it, upright, turned to the camera: fire.
// `w` x `h` RGB565, row 0 at the top.
typedef struct {
    float           pos[3];  // the middle of its foot
    float           size[2];
    int             w, h;
    const uint16_t* px;
} render_glow_t;
void render_set_glow(const render_glow_t* g);

// Where each core's time went in the last render_frame, in microseconds
typedef struct {
    uint32_t vert_us, tri_us, bin_us;            // set-up: vertices, triangles, tiles
    uint32_t bg_us, raster_us, part_us, copy_us; // the tiles it drew
    uint32_t verts, tris;                        // vertices worked, triangles set up
} render_stats_t;
render_stats_t render_stats(int core);
// Microseconds each core worked on the last render_frame (setup and tiles)
uint32_t render_band_us(int band);
void     render_set_clock(uint64_t (*now_us)(void));
// Less memory, before the first picture: triangles for each core, vertices of a mesh
void     render_set_limits(uint32_t tris, uint32_t verts);
// 0: there was no memory for the buffers, and nothing is drawn
int      render_ready(void);

void render_set_worker(void (*start)(void (*fn)(void)), void (*join)(void));
