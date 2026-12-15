// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The demo, without any platform: the desktop (SDL2) and the badge both call
// these functions with the same scene blob.

#pragma once

#include <stddef.h>
#include <stdint.h>

#ifndef DEMO_W
#define DEMO_W 400
#endif
#ifndef DEMO_H
#define DEMO_H 240
#endif

#ifndef DEMO_ZBUFFER
#define DEMO_ZBUFFER 2  // small3dlib z-buffer: 1 is 32-bit, 2 is 8-bit (a quarter of the memory)
#endif

#define DEMO_MAX_MESHES 48
#define DEMO_MAX_COPIES 16

// A mesh: from the blob, or built in proc.c. Every texture is 128x128.
#define DEMO_LODS 3  // simpler copies of a mesh, for when it is small on the screen
typedef struct demo_mesh_s {
    char            name[16];
    uint32_t        vertex_count;
    uint32_t        triangle_count;
    uint32_t        tex_w, tex_h;
    int32_t*        vertices;    // x, y, z in S3L units (512 = 1 m)
    const int32_t*  uvs;         // u, v in S3L units, 512 = one texture width
    const uint16_t* triangles;   // 3 indices per triangle
    const uint16_t* texels;      // RGB565, tex_w * tex_h
    int32_t         center[3];   // middle of the bounding box, before centring
    int32_t         size[3];     // extent of the bounding box
    float*          vtx_normal;  // per vertex, smoothed over its triangles (demo_mesh_prepare)
    int32_t         sphere[4];   // bounding sphere of the vertices: centre, radius (demo_mesh_prepare)
    float*          tri_normal;  // per triangle, unit length, outwards
    float*          tri_centre;  // per triangle, in metres of the mesh
    // lod[0] has about a third of the triangles, lod[1] about a tenth, lod[2]
    // about a twenty-fifth; NULL
    // when the mesh is too small to gain (demo_mesh_prepare)
    struct demo_mesh_s* lod[DEMO_LODS];
} demo_mesh_t;

typedef struct {
    uint32_t    mesh_count;
    demo_mesh_t meshes[DEMO_MAX_MESHES];
} demo_scene_t;

// Parses a blob from tools/glb2blob.py into the first meshes of `scene`.
// The blob must stay in memory and be writable: the vertices are changed in
// place (Z mirrored, centred on X and Z, the bottom at y = 0). Returns 0, or
// -1 with a message in demo_error().
int         demo_scene_load(demo_scene_t* scene, uint8_t* blob, size_t size);
const char* demo_error(void);
// The per-triangle normals and centres (malloc); 0, or -1 when out of memory
int demo_mesh_prepare(demo_mesh_t* m);
// A mesh by name, or NULL
const demo_mesh_t* demo_find_mesh(const demo_scene_t* scene, const char* name);

// The invitation: builds its own meshes into `scene` after the loaded ones.
int      demo_init(demo_scene_t* scene);
void     demo_render(uint16_t* fb, uint32_t t_ms);  // fb: DEMO_W x DEMO_H RGB565
uint32_t demo_length_ms(void);
// The song the show follows (src/song.h: the music.map format). Returns 0,
// or -1 with a message, the built-in party track's map then in use.
int demo_set_song(const char* map, char* error, int error_size);
// The overlay of the frame at t_ms, at OV_W x OV_H (src/overlay.h)
struct ov_frame_s;
void demo_overlay(struct ov_frame_s* f, uint32_t t_ms);

// The end: the last DEMO_FADE_MS of a pass go to black. demo_fade_k gives the
// brightness, 0 to 256, at `at` ms of a pass of `total` ms; demo_fade darkens
// the picture and the overlay's items (f may be NULL) by it.
#define DEMO_FADE_MS 4000
uint32_t demo_fade_k(uint32_t at, uint32_t total);
void     demo_fade(uint16_t* fb, struct ov_frame_s* f, uint32_t k);
// The deFEEST logo for the overlay (an ov_image_t), or NULL
void demo_set_logo(const void* img);

// Time of each stage of the last demo_render, in microseconds, measured with
// the clock the platform gives demo_set_clock (none: all zero).
typedef struct {
    uint32_t sky, scene, particles, text;
} demo_stages_t;
void          demo_set_clock(uint64_t (*now_us)(void));
demo_stages_t demo_stages(void);

// The milestone bench: `copies` copies of one mesh, spinning.
void bench_init(const demo_scene_t* scene);
void bench_set_mesh(int index);
void bench_set_copies(int copies);
int  bench_copies(void);
void bench_render(uint16_t* fb, uint32_t t_ms);
