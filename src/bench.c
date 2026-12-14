// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The first milestone's bench: N copies of one mesh, spinning, on a grid
// that the camera fits to the screen. Lit by a plain white light (1.0
// everywhere), so each pixel costs what it did in build 1.

#include "demo.h"
#include "render.h"

static const demo_scene_t* scene;
static int                 mesh_index;
static int                 copies = 1;
static render_obj_t        objs[DEMO_MAX_COPIES];

void bench_init(const demo_scene_t* s) {
    scene      = s;
    mesh_index = 0;
    copies     = 1;
}

void bench_set_mesh(int index) {
    if (index >= 0 && index < (int)scene->mesh_count) mesh_index = index;
}

void bench_set_copies(int n) {
    if (n < 1) n = 1;
    if (n > DEMO_MAX_COPIES) n = DEMO_MAX_COPIES;
    copies = n;
}

int bench_copies(void) {
    return copies;
}

static void sky(uint16_t* out) {
    for (int y = 0; y < DEMO_H; y++) {
        const unsigned r = 2 + y * 6 / DEMO_H, g = 4 + y * 14 / DEMO_H, b = 10 + y * 10 / DEMO_H;
        const uint16_t c   = (uint16_t)(r << 11 | g << 5 | b);
        uint16_t*      row = out + y * DEMO_W;
        for (int x = 0; x < DEMO_W; x++) row[x] = c;
    }
}

// The bench's background: a dark blue gradient
static void bench_background(uint16_t* buf, int stride, int x0, int y0, int w, int h) {
    (void)x0;
    for (int y = 0; y < h; y++) {
        const int      yy = y0 + y;
        const unsigned r = 2 + yy * 6 / DEMO_H, g = 4 + yy * 14 / DEMO_H, b = 10 + yy * 10 / DEMO_H;
        const uint16_t c = (uint16_t)(r << 11 | g << 5 | b);
        for (int x = 0; x < w; x++) buf[y * stride + x] = c;
    }
}

void bench_render(uint16_t* out, uint32_t t_ms) {
    render_set_background(bench_background);
    sky(out);
    const demo_mesh_t* m    = &scene->meshes[mesh_index];
    const int32_t      span = m->size[0] > m->size[2] ? m->size[0] : m->size[2];  // turning
    const int          cols = copies <= 1 ? 1 : copies <= 4 ? 2 : copies <= 9 ? 3 : 4;
    const int          rows = (copies + cols - 1) / cols;
    const int32_t      dx = span * 11 / 10, dy = m->size[1] * 13 / 10;
    for (int i = 0; i < copies; i++) {
        render_obj_t* o = &objs[i];
        const int     c = i % cols, r = i / cols;
        o->mesh         = m;
        o->pos[0]       = (2 * c - (cols - 1)) * dx / 2;
        o->pos[1]       = ((rows - 1) - 2 * r) * dy / 2 - m->size[1] / 2;  // meshes stand on y = 0
        o->pos[2]       = 0;
        o->rot[0] = o->rot[2] = 0;
        o->rot[1]             = (int32_t)((t_ms * 512 / 4000 + i * 512 / 7) % 512);  // a turn in 4 s
        o->scale              = 512;
        o->emissive           = 1;  // no light: the cost of build 1
        o->two_sided          = 0;
    }
    // The visible width is about 2.25 times the distance: fill about 80% of
    // it, but keep the nearest copy well behind the near plane while it turns.
    const int32_t w    = cols * dx;
    const int32_t h    = rows * dy * DEMO_W / DEMO_H;
    const int32_t fit  = (w > h ? w : h) * 55 / 100;
    const int32_t near = span * 9 / 10;
    render_cam_t  cam  = {{0, dy / 8, -(fit > near ? fit : near)}, {-512 / 64, 0, 0}, 512};
    static const render_light_t none = {{0, 1, 0}, {0, 0, 0}, {1, 1, 1}, {0, 0, 0}, {0, 0, 0}, 0, {0, 0, 0}, 0, 0};
    render_camera(&cam);
    render_frame(out, objs, copies, &none);
}
