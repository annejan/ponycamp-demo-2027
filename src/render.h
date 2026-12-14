// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The 3D renderer: small3dlib draws textured meshes with a light per
// triangle (ambient, a sun, one fire), and additive glow particles that the
// z-buffer hides behind the meshes. Units: 512 = 1.0 (one metre), angles
// 512 = one full turn, as in small3dlib.

#pragma once

#include <stdint.h>

#include "demo.h"

#define RENDER_MAX_OBJECTS 128

typedef struct {
    const demo_mesh_t* mesh;
    int32_t            pos[3];
    int32_t            rot[3];  // x pitch, y yaw, z roll
    int32_t            scale;   // 512 = as converted
    uint8_t            emissive;
    uint8_t            two_sided;
} render_obj_t;

typedef struct {
    int32_t pos[3];
    int32_t rot[3];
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
// Draws the objects over what is in fb (the sky), with a fresh z-buffer.
void render_frame(uint16_t* fb, const render_obj_t* objs, int count, const render_light_t* light);
// Adds particles to fb, hidden where the meshes of the last frame are nearer.
void render_particles(uint16_t* fb, const render_particle_t* parts, int count);
// Screen position and depth (S3L units) of a point in metres. Returns 0
// when it is behind the camera.
int      render_project(const float p[3], int* x, int* y, int32_t* depth);
uint32_t render_pixels_drawn(void);
uint32_t render_triangles_drawn(void);  // counted once per band it reaches
uint32_t render_band_pixels(int band);

// The left and right halves draw at the same time when the platform gives a
// worker on the other core: start(fn) runs fn there, join() waits for it.
// Without one they draw one after the other.
// Paints the background of columns x0 to x1 (not included) of the picture,
// called by each half before it draws its triangles, on its own core.
void render_set_background(void (*fn)(uint16_t* fb, int x0, int x1));

// Switches for measuring (RENDER_DEBUG_*): what a pixel costs without its
// texture read, its light, or anything after small3dlib's depth test.
#define RENDER_DEBUG_NO_TEXTURE 1
#define RENDER_DEBUG_NO_LIGHT   2
#define RENDER_DEBUG_NO_PIXEL   4
void render_set_debug(int flags);
// Microseconds the half took in the last render_frame (background included)
uint32_t render_band_us(int band);
void     render_set_clock(uint64_t (*now_us)(void));

void render_set_worker(void (*start)(void (*fn)(void)), void (*join)(void));
