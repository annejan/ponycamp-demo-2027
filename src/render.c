// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The renderer's front: the frame's shared work, then the two bands
// (render_core.c) at the same time when the platform gives a worker on the
// other core, one after the other otherwise. Points and particles use the
// full screen's projection, and each band's z-buffer.

#include "render.h"

#include "render_shared.h"

render_shared_t render_shared;

static void (*worker_start)(void (*fn)(void));
static void (*worker_join)(void);

void render_set_worker(void (*start)(void (*fn)(void)), void (*join)(void)) {
    worker_start = start;
    worker_join  = join;
}

void render_set_background(void (*fn)(uint16_t* fb, int x0, int x1)) {
    render_shared.background = fn;
}

void render_set_debug(int flags) {
    render_shared.debug = flags;
}

void render_set_clock(uint64_t (*now_us)(void)) {
    render_shared.clock_us = now_us;
}

uint32_t render_band_us(int band) {
    return render_shared.band_us[band & 1];
}

void render_camera(const render_cam_t* cam) {
    rc0_prepare_camera(cam);
}

void render_frame(uint16_t* out, const render_obj_t* objs, int count, const render_light_t* l) {
    if (count > RENDER_MAX_OBJECTS) count = RENDER_MAX_OBJECTS;
    render_shared.fb    = out;
    render_shared.objs  = objs;
    render_shared.count = count;
    render_shared.light = l;
    rc0_prepare_objects();
    if (worker_start != NULL) {
        worker_start(rc1_draw);
        rc0_draw();
        worker_join();
    } else {
        rc0_draw();
        rc1_draw();
    }
}

// small3dlib's S3L_vec3Xmat4 with the camera matrix: [column][row], F = 512
static void to_camera(const int32_t in[3], int32_t out[3]) {
    const int32_t(*m)[4] = render_shared.cam_matrix;
    for (int c = 0; c < 3; c++) {
        out[c] = (in[0] * m[c][0]) / 512 + (in[1] * m[c][1]) / 512 + (in[2] * m[c][2]) / 512 + m[c][3];
    }
}

int render_project(const float p[3], int* x, int* y, int32_t* depth) {
    const int32_t in[3] = {(int32_t)(p[0] * 512), (int32_t)(p[1] * 512), (int32_t)(p[2] * 512)};
    int32_t       v[3];
    to_camera(in, v);
    if (v[2] <= 512 / 4) return 0;  // small3dlib's near plane
    const int64_t f = render_shared.focal;
    *x              = DEMO_W / 2 + (int)((int64_t)v[0] * f / v[2] * (DEMO_W / 2) / 512);
    *y              = DEMO_H / 2 - (int)((int64_t)v[1] * f / v[2] * (DEMO_W / 2) / 512);
    *depth          = v[2];
    return 1;
}

static inline uint8_t zbuf(int x, int y) {
    return x < RENDER_BAND_W ? rc0_zbuf(x, y) : rc1_zbuf(x - RENDER_BAND_W, y);
}

static inline uint16_t add565(uint16_t a, uint32_t r, uint32_t g, uint32_t b) {
    r += a >> 11;
    g += (a >> 5) & 63;
    b += a & 31;
    if (r > 31) r = 31;
    if (g > 63) g = 63;
    if (b > 31) b = 31;
    return (uint16_t)(r << 11 | g << 5 | b);
}

void render_particles(uint16_t* out, const render_particle_t* parts, int count) {
    const int64_t f = render_shared.focal;
    for (int i = 0; i < count; i++) {
        const render_particle_t* q = &parts[i];
        int                      sx, sy;
        int32_t                  depth;
        if (q->strength == 0 || !render_project(q->pos, &sx, &sy, &depth)) continue;
        int rad = (int)(q->size * 512 * f / depth * (DEMO_W / 2) / 512);
        if (rad < 1) rad = 1;
        if (rad > 24) rad = 24;
        if (sx + rad < 0 || sx - rad >= DEMO_W || sy + rad < 0 || sy - rad >= DEMO_H) continue;
        int32_t z = depth >> RENDER_Z_GRANULARITY;
        if (z > 255) z = 255;
        const uint32_t cr = q->colour >> 11, cg = (q->colour >> 5) & 63, cb = q->colour & 31;
        const int      r2 = rad * rad;
        for (int dy = -rad; dy <= rad; dy++) {
            const int py = sy + dy;
            if (py < 0 || py >= DEMO_H) continue;
            for (int dx = -rad; dx <= rad; dx++) {
                const int px = sx + dx;
                const int d2 = dx * dx + dy * dy;
                if (px < 0 || px >= DEMO_W || d2 > r2) continue;
                if (DEMO_ZBUFFER == 2 && z > zbuf(px, py)) continue;
                // Brightest in the middle
                const uint32_t k = (uint32_t)q->strength * (uint32_t)(r2 - d2) / (uint32_t)r2;  // 0..255
                uint16_t*      o = out + py * DEMO_W + px;
                *o               = add565(*o, cr * k >> 8, cg * k >> 8, cb * k >> 8);
            }
        }
    }
}

uint32_t render_pixels_drawn(void) {
    return rc0_pixels() + rc1_pixels();
}

uint32_t render_triangles_drawn(void) {
    return rc0_triangles() + rc1_triangles();
}

uint32_t render_band_pixels(int band) {
    return band == 0 ? rc0_pixels() : rc1_pixels();
}
