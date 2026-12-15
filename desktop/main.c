// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// Desktop build of the demo: the same C code as on the badge, in an SDL2
// window at twice the size (the badge's PPA scales the same way).
//
//   ponycamp [blob] [--copies N] [--shot out.ppm --at MS] [--bench FRAMES] [--mesh N] [--one-core]
//
// Keys: 0 the show, 1-9 the bench with that many copies, Esc quits. --shot renders one frame at MS and writes it
// as a PPM, without a window. --bench renders FRAMES frames at 1, 2 and 4
// copies without a window and prints the render time (the badge's bench).

#include <SDL2/SDL.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "demo.h"
#include "music.h"
#include "overlay.h"
#include "render.h"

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
    fprintf(f, "P6\n%d %d\n255\n", OV_W, OV_H);
    for (int i = 0; i < OV_W * OV_H; i++) {
        const uint16_t c      = fb[i];
        const uint8_t  rgb[3] = {(uint8_t)((c >> 11) * 255 / 31), (uint8_t)(((c >> 5) & 63) * 255 / 63),
                                 (uint8_t)((c & 31) * 255 / 31)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    return 0;
}

// Music: SDL's callback decodes, a thread reads the file
static void audio_cb(void* ud, Uint8* stream, int len) {
    (void)ud;
    music_fill((int16_t*)stream, len / 4);
}
static void* music_reader(void* arg) {
    (void)arg;
    for (;;) {
        if (!music_pump()) SDL_Delay(10);
    }
    return NULL;
}

// The second band on a thread of its own, as core 1 on the badge
static pthread_t worker;
static void*     worker_run(void* fn) {
    ((void (*)(void))fn)();
    return NULL;
}
static void worker_start(void (*fn)(void)) {
    pthread_create(&worker, NULL, worker_run, (void*)fn);
}
static void worker_join(void) {
    pthread_join(worker, NULL);
}

static uint64_t clock_us(void) {
    return SDL_GetPerformanceCounter() * 1000000 / SDL_GetPerformanceFrequency();
}

int main(int argc, char** argv) {
    const char* blob_path = "data/camp.bin";
    const char* shot      = NULL;
    uint32_t    at        = 0;
    int         copies    = 0;  // 0: the show; N: the bench with N copies
    int         bench     = 0;
    int         mesh      = 0;
    int         one_core  = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--copies") == 0 && i + 1 < argc) {
            copies = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--shot") == 0 && i + 1 < argc) {
            shot = argv[++i];
        } else if (strcmp(argv[i], "--mesh") == 0 && i + 1 < argc) {
            mesh = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--bench") == 0 && i + 1 < argc) {
            bench = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--one-core") == 0) {
            one_core = 1;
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
    bench_init(&scene);
    demo_set_clock(clock_us);
    if (!one_core) render_set_worker(worker_start, worker_join);
    bench_set_mesh(mesh);
    if (copies > 0) bench_set_copies(copies);
    if (demo_init(&scene) != 0) {
        fprintf(stderr, "demo_init failed\n");
        return 1;
    }
    {
        // The deFEEST logo for the overlay, next to the scene: data/defeest.ov
        char        path[512];
        const char* slash = strrchr(blob_path, '/');
        snprintf(path, sizeof(path), "%.*sdefeest.ov", slash ? (int)(slash - blob_path + 1) : 0, blob_path);
        FILE* f = fopen(path, "rb");
        if (f != NULL) {
            static uint8_t buf[OV_W * OV_H * 4 + 12];
            const size_t   n = fread(buf, 1, sizeof(buf), f);
            fclose(f);
            demo_set_logo(overlay_image_load(buf, (uint32_t)n));
        }
        // The song map next to music.wav: data/music.map
        snprintf(path, sizeof(path), "%.*smusic.map", slash ? (int)(slash - blob_path + 1) : 0, blob_path);
        size_t   map_size = 0;
        uint8_t* map      = read_file(path, &map_size);
        if (map != NULL) {
            char* text = malloc(map_size + 1);
            memcpy(text, map, map_size);
            text[map_size] = 0;
            char error[96];
            if (demo_set_song(text, error, sizeof(error)) != 0) fprintf(stderr, "%s: %s\n", path, error);
            free(text);
            free(map);
        }
        printf("Show: %.1f s\n", demo_length_ms() / 1000.0);
    }
    for (uint32_t i = 0; i < scene.mesh_count; i++) {
        const demo_mesh_t* m = &scene.meshes[i];
        printf("%s: %u vertices, %u triangles, size %d x %d x %d\n", m->name, (unsigned)m->vertex_count,
               (unsigned)m->triangle_count, m->size[0], m->size[1], m->size[2]);
    }

    static uint16_t   fb[DEMO_W * DEMO_H];
    static uint16_t   panel[OV_W * OV_H];
    static ov_frame_t ov;
    if (shot != NULL) {
        if (copies > 0) {
            bench_render(fb, at);
            ov.count = 0;
        } else {
            demo_render(fb, at);
            demo_overlay(&ov, at);
            demo_fade(fb, &ov, demo_fade_k(at, demo_length_ms()));
        }
        overlay_composite(fb, &ov, panel);
        printf("%u triangles, %u pixels drawn\n", (unsigned)render_triangles_drawn(),
               (unsigned)render_pixels_drawn());
        return write_ppm(shot, panel) == 0 ? 0 : 1;
    }

    if (bench > 0) {
        static const int counts[] = {1, 2, 4};
        for (int c = 0; c < 3; c++) {
            bench_set_copies(counts[c]);
            uint64_t       pix = 0;
            const uint64_t t0  = SDL_GetPerformanceCounter();
            for (int f = 0; f < bench; f++) {
                bench_render(fb, (uint32_t)(f * 1000 / 30));
                pix += render_pixels_drawn();
            }
            const double ms = (SDL_GetPerformanceCounter() - t0) * 1000.0 / SDL_GetPerformanceFrequency() / bench;
            printf("BENCH copies %d: render %.3f ms, %llu pixels a frame\n", counts[c], ms,
                   (unsigned long long)(pix / bench));
        }
        // The show: every 100 ms of its length
        uint64_t       pix = 0, tris = 0, st_sky = 0, st_scene = 0, st_part = 0, st_text = 0, rs[2][9] = {{0}};
        double         worst = 0;
        const unsigned n     = demo_length_ms() / 100;
        const uint64_t t0    = SDL_GetPerformanceCounter();
        for (unsigned f = 0; f < n; f++) {
            const uint64_t a = SDL_GetPerformanceCounter();
            demo_render(fb, f * 100);
            const double ms = (SDL_GetPerformanceCounter() - a) * 1000.0 / SDL_GetPerformanceFrequency();
            if (ms > worst) worst = ms;
            pix += render_pixels_drawn();
            tris += render_triangles_drawn();
            const demo_stages_t st = demo_stages();
            st_sky += st.sky, st_scene += st.scene, st_part += st.particles, st_text += st.text;
            for (int c = 0; c < 2; c++) {
                const render_stats_t r = render_stats(c);
                rs[c][0] += r.vert_us, rs[c][1] += r.tri_us, rs[c][2] += r.bin_us, rs[c][3] += r.bg_us;
                rs[c][4] += r.raster_us, rs[c][5] += r.part_us, rs[c][6] += r.copy_us, rs[c][7] += r.verts;
                rs[c][8] += r.tris;
            }
        }
        const double ms = (SDL_GetPerformanceCounter() - t0) * 1000.0 / SDL_GetPerformanceFrequency() / n;
        printf("BENCH show: render %.3f ms (worst %.3f), %llu triangles, %llu pixels a frame\n", ms, worst,
               (unsigned long long)(tris / n), (unsigned long long)(pix / n));
        printf("BENCH show stages: sky %.3f ms, scene %.3f, particles %.3f, text %.3f\n", st_sky / 1000.0 / n,
               st_scene / 1000.0 / n, st_part / 1000.0 / n, st_text / 1000.0 / n);
        for (int c = 0; c < 2; c++)
            printf("BENCH core %d: vertices %.3f ms, triangles %.3f, bins %.3f | sky %.3f, raster %.3f, "
                   "particles %.3f, copy %.3f | %llu vertices, %llu triangles set up\n",
                   c, rs[c][0] / 1000.0 / n, rs[c][1] / 1000.0 / n, rs[c][2] / 1000.0 / n, rs[c][3] / 1000.0 / n,
                   rs[c][4] / 1000.0 / n, rs[c][5] / 1000.0 / n, rs[c][6] / 1000.0 / n,
                   (unsigned long long)(rs[c][7] / n), (unsigned long long)(rs[c][8] / n));
        return 0;
    }

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window*   win = SDL_CreateWindow("PonyCamp demo 2027", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                         OV_W, OV_H, 0);
    SDL_Renderer* ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_PRESENTVSYNC);
    SDL_Texture*  tex =
        SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, OV_W, OV_H);

    bool music = false;
    {
        char        path[512];
        const char* slash = strrchr(blob_path, '/');
        snprintf(path, sizeof(path), "%.*smusic.wav", slash ? (int)(slash - blob_path + 1) : 0, blob_path);
        SDL_AudioSpec want = {.freq = 44100, .format = AUDIO_S16SYS, .channels = 2, .samples = 1024, .callback = audio_cb};
        if (music_open(path, 44100)) {
            while (music_pump()) {
            }
            pthread_t reader;
            pthread_create(&reader, NULL, music_reader, NULL);
            if (SDL_OpenAudio(&want, NULL) == 0) {
                SDL_PauseAudio(0);
                music = true;
            }
        } else {
            printf("no music: %s\n", music_error());
        }
    }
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
                if (k >= SDLK_1 && k <= SDLK_9) bench_set_copies(copies = k - SDLK_0);
                if (k == SDLK_0) copies = 0;
            }
        }
        const uint64_t t0 = SDL_GetPerformanceCounter();
        uint32_t now = SDL_GetTicks() - start;
        if (music && music_length_ms() > 0) {
            now = (uint32_t)((uint64_t)(music_ms() % music_length_ms()) * demo_length_ms() / music_length_ms());
        }
        ov.count           = 0;
        if (copies > 0) {
            bench_render(fb, now);
        } else {
            demo_render(fb, now);
            demo_overlay(&ov, now);
            demo_fade(fb, &ov, demo_fade_k(now % demo_length_ms(), demo_length_ms()));
        }
        render += SDL_GetPerformanceCounter() - t0;
        frames++;
        overlay_composite(fb, &ov, panel);
        SDL_UpdateTexture(tex, NULL, panel, OV_W * 2);
        SDL_RenderCopy(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);
        if (SDL_GetTicks() - beat >= 2000) {
            printf("%.3f ms render a frame, %u triangles, %u pixels\n",
                   render * 1000.0 / SDL_GetPerformanceFrequency() / frames, (unsigned)render_triangles_drawn(),
                   (unsigned)render_pixels_drawn());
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
