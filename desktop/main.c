// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// Desktop build of the demo: the same C code as on the badge, in an SDL2
// window at twice the size (the badge's PPA scales the same way).
//
//   ponycamp [blob] [--copies N] [--shot out.ppm --at MS] [--bench FRAMES] [--mesh N]
//
// Keys: 1-9 copies, Esc quits. --shot renders one frame at MS and writes it
// as a PPM, without a window. --bench renders FRAMES frames at 1, 2 and 4
// copies without a window and prints the render time (the badge's bench).

#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "demo.h"

static uint8_t* read_file(const char* path, size_t* size) {
    FILE* f = fopen(path, "rb");
    if (f == NULL) return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* data = malloc(*size);
    if (data != NULL && fread(data, 1, *size, f) != *size) {
        free(data);
        data = NULL;
    }
    fclose(f);
    return data;
}

static int write_ppm(const char* path, const uint16_t* fb) {
    FILE* f = fopen(path, "wb");
    if (f == NULL) return -1;
    fprintf(f, "P6\n%d %d\n255\n", DEMO_W, DEMO_H);
    for (int i = 0; i < DEMO_W * DEMO_H; i++) {
        const uint16_t c      = fb[i];
        const uint8_t  rgb[3] = {(uint8_t)((c >> 11) * 255 / 31), (uint8_t)(((c >> 5) & 63) * 255 / 63),
                                 (uint8_t)((c & 31) * 255 / 31)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    return 0;
}

int main(int argc, char** argv) {
    const char* blob_path = "data/pauw.bin";
    const char* shot      = NULL;
    uint32_t    at        = 0;
    int         copies    = 1;
    int         bench     = 0;
    int         mesh      = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--copies") == 0 && i + 1 < argc) {
            copies = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--shot") == 0 && i + 1 < argc) {
            shot = argv[++i];
        } else if (strcmp(argv[i], "--mesh") == 0 && i + 1 < argc) {
            mesh = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--bench") == 0 && i + 1 < argc) {
            bench = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--at") == 0 && i + 1 < argc) {
            at = (uint32_t)atoi(argv[++i]);
        } else {
            blob_path = argv[i];
        }
    }

    size_t   size;
    uint8_t* blob = read_file(blob_path, &size);
    if (blob == NULL) {
        fprintf(stderr, "cannot read %s\n", blob_path);
        return 1;
    }
    static demo_scene_t scene;
    if (demo_scene_load(&scene, blob, size) != 0) {
        fprintf(stderr, "%s: %s\n", blob_path, demo_error());
        return 1;
    }
    for (uint32_t i = 0; i < scene.mesh_count; i++) {
        const demo_mesh_t* m = &scene.meshes[i];
        printf("%s: %u vertices, %u triangles, size %d x %d x %d\n", m->name, (unsigned)m->vertex_count,
               (unsigned)m->triangle_count, m->size[0], m->size[1], m->size[2]);
    }
    demo_init(&scene);
    demo_set_mesh(mesh);
    demo_set_copies(copies);

    static uint16_t fb[DEMO_W * DEMO_H];
    if (shot != NULL) {
        demo_render(fb, at);
        printf("%u pixels drawn\n", (unsigned)demo_pixels_drawn());
        return write_ppm(shot, fb) == 0 ? 0 : 1;
    }

    if (bench > 0) {
        static const int counts[] = {1, 2, 4};
        for (int c = 0; c < 3; c++) {
            demo_set_copies(counts[c]);
            uint64_t pix = 0;
            const uint64_t t0 = SDL_GetPerformanceCounter();
            for (int f = 0; f < bench; f++) {
                demo_render(fb, (uint32_t)(f * 1000 / 30));
                pix += demo_pixels_drawn();
            }
            const double ms = (SDL_GetPerformanceCounter() - t0) * 1000.0 / SDL_GetPerformanceFrequency() / bench;
            printf("BENCH copies %d: render %.3f ms, %llu pixels a frame\n", counts[c], ms,
                   (unsigned long long)(pix / bench));
        }
        return 0;
    }

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window*   win = SDL_CreateWindow("PonyCamp demo 2027", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                         DEMO_W * 2, DEMO_H * 2, 0);
    SDL_Renderer* ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_PRESENTVSYNC);
    SDL_Texture*  tex =
        SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, DEMO_W, DEMO_H);

    const uint32_t start  = SDL_GetTicks();
    uint32_t       beat   = start;
    uint64_t       render = 0;
    unsigned       frames = 0;
    for (;;) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) goto out;
            if (e.type == SDL_KEYDOWN) {
                const SDL_Keycode k = e.key.keysym.sym;
                if (k == SDLK_ESCAPE) goto out;
                if (k >= SDLK_1 && k <= SDLK_9) demo_set_copies(k - SDLK_0);
            }
        }
        const uint64_t t0 = SDL_GetPerformanceCounter();
        demo_render(fb, SDL_GetTicks() - start);
        render += SDL_GetPerformanceCounter() - t0;
        frames++;
        SDL_UpdateTexture(tex, NULL, fb, DEMO_W * 2);
        SDL_RenderCopy(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);
        if (SDL_GetTicks() - beat >= 2000) {
            printf("%d copies: %.3f ms render a frame, %u pixels\n", demo_copies(),
                   render * 1000.0 / SDL_GetPerformanceFrequency() / frames, (unsigned)demo_pixels_drawn());
            fflush(stdout);
            beat   = SDL_GetTicks();
            render = 0;
            frames = 0;
        }
    }
out:
    SDL_Quit();
    return 0;
}
