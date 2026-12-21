// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// Desktop build of the story (src/camp.c): the same C code as on the badge.
//
//   story [--at MS --shot out.ppm] [--video FPS [--from MS] [--to MS] [--sound out.raw]] [--bench] [--mute]
//
// Without an option: a window with the music. --video writes raw RGB565
// pictures of 800x480 to stdout, for ffmpeg. --bench times every 100 ms of it.

#include <SDL2/SDL.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "camp.h"
#include "demo.h"
#include "music.h"
#include "sfx.h"
#include "overlay.h"
#include "meter.h"
#include "stage.h"

static uint8_t* read_file(const char* path, size_t* size) {
    FILE* f = fopen(path, "rb");
    if (f == NULL) return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* data = aligned_alloc(64, (*size + 63) & ~(size_t)63);
    if (data != NULL && fread(data, 1, *size, f) != *size) {
        free(data);
        data = NULL;
    }
    fclose(f);
    return data;
}

static void audio_cb(void* ud, Uint8* stream, int len) {
    (void)ud;
    music_fill((int16_t*)stream, len / 4);
    sfx_mix((int16_t*)stream, len / 4);
}
static void* music_reader(void* arg) {
    (void)arg;
    for (;;) {
        if (!music_pump()) SDL_Delay(10);
    }
    return NULL;
}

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

static uint16_t   fb[DEMO_W * DEMO_H];
static uint16_t   panel[OV_W * OV_H];
static ov_frame_t ov;

// A smaller picture to the size of the others, as the badge's PPA does on its
// way to the panel
static void enlarge(void) {
    static uint16_t small[DEMO_W * DEMO_H];
    int             w, h;
    camp_size(fb, &w, &h);
    if (w == DEMO_W) return;
    memcpy(small, fb, (size_t)w * h * 2);
    for (int y = 0; y < OV_H; y++)
        for (int x = 0; x < OV_W; x++) {
            const int sx = (2 * x + 1) * w * 128 / OV_W - 128, sy = (2 * y + 1) * h * 128 / OV_H - 128;  // 24.8
            const int x0 = sx < 0 ? 0 : sx >> 8, y0 = sy < 0 ? 0 : sy >> 8, x1 = x0 + 1 < w ? x0 + 1 : x0, y1 = y0 + 1 < h ? y0 + 1 : y0;
            const int fx = sx < 0 ? 0 : sx & 255, fy = sy < 0 ? 0 : sy & 255;
            const int a = small[y0 * w + x0], b = small[y0 * w + x1], c = small[y1 * w + x0], d = small[y1 * w + x1];
#define MIX(at, n) ((((a >> at & n) * (256 - fx) + (b >> at & n) * fx) * (256 - fy) + ((c >> at & n) * (256 - fx) + (d >> at & n) * fx) * fy + 32768) >> 16)
            panel[y * OV_W + x] = (uint16_t)(MIX(11, 31) << 11 | MIX(5, 63) << 5 | MIX(0, 31));
        }
}

static void picture(uint32_t t) {
    int w, h;
    ov.count = 0;
    camp_render(fb, t);
    camp_overlay(&ov, t);
    if (getenv("CAMP_VOLUME")) camp_overlay_volume(&ov, atoi(getenv("CAMP_VOLUME")));
    camp_size(fb, &w, &h);
    if (w != DEMO_W) {
        enlarge();
        overlay_composite(NULL, &ov, panel);
        return;
    }
    overlay_composite(fb, &ov, panel);
}

int main(int argc, char** argv) {
    const char *shot = NULL, *flight = NULL, *sound = NULL;
    uint32_t    at = 0, from = 0, to = 0;
    int         fps = 0, bench = 0, mute = 0;
    for (int i = 1; i < argc; i++) {
        const int more = i + 1 < argc;
        if (strcmp(argv[i], "--sound") == 0 && more) sound = argv[++i];
        else if (strcmp(argv[i], "--shot") == 0 && more) shot = argv[++i];
        else if (strcmp(argv[i], "--at") == 0 && more) at = (uint32_t)atoi(argv[++i]);
        else if (strcmp(argv[i], "--from") == 0 && more) from = (uint32_t)atoi(argv[++i]);
        else if (strcmp(argv[i], "--to") == 0 && more) to = (uint32_t)atoi(argv[++i]);
        else if (strcmp(argv[i], "--video") == 0 && more) fps = atoi(argv[++i]);
        else if (strcmp(argv[i], "--fly") == 0 && more) flight = argv[++i];
        else if (strcmp(argv[i], "--bench") == 0) bench = 1;
        else if (strcmp(argv[i], "--mute") == 0) mute = 1;
        else if (strcmp(argv[i], "--small") == 0) camp_set_size(CAMP_SMALL);
        else if (strcmp(argv[i], "--large") == 0) camp_set_size(CAMP_LARGE);
    }
    // what the story is made of, data/story/...; only the set is a must
    static const char* const names[CAMP_FILES] = {"set.bin", "dark.bin", "dawn.bin", "crew.bin", "defeest.ov"};
    for (int i = 0; i < CAMP_FILES; i++) {
        char   path[64];
        size_t size = 0;
        snprintf(path, sizeof(path), "data/story/%s", names[i]);
        uint8_t* data = read_file(path, &size);
        if ((data == NULL || camp_load(i, data, size) != 0) && (i == CAMP_SET || data != NULL)) {
            fprintf(stderr, "%s: %s\n", path, data ? camp_error() : "cannot read it");
            if (i == CAMP_SET) return 1;
        }
    }
    if (stage_init() != 0) return 1;
    stage_set_clock(clock_us);
    stage_set_worker(worker_start, worker_join);

    if (flight != NULL) {  // --fly, from --at: a letter for each 0.1 s: wasd, space, c; l, r turn; u, n look up, down; . waits
        uint32_t ms = 1, t = CAMP_PARTY_FROM;
        picture(at);
        camp_fly(1);
        for (const char* f = flight; *f; f++) {
            for (int i = 0; i < 3; i++, ms += 33, t += 33)
                camp_fly_move(ms, (*f == 'w') - (*f == 's'), (*f == 'd') - (*f == 'a'), (*f == ' ') - (*f == 'c'), (*f == 'r') - (*f == 'l'), (*f == 'u') - (*f == 'n')), camp_render(fb, t);
        }
        at = t;
    }
    if (shot != NULL) {
        if (at >= 40) picture(at - 40);  // the glow is made one picture before it is seen
        picture(at);
        FILE* f = fopen(shot, "wb");
        if (f == NULL) return 1;
        fprintf(f, "P6\n%d %d\n255\n", OV_W, OV_H);
        for (int i = 0; i < OV_W * OV_H; i++) {
            const uint16_t c      = panel[i];
            const uint8_t  rgb[3] = {(uint8_t)((c >> 11) * 255 / 31), (uint8_t)(((c >> 5) & 63) * 255 / 63), (uint8_t)((c & 31) * 255 / 31)};
            fwrite(rgb, 1, 3, f);
        }
        fclose(f);
        printf("%u triangles, %u pixels drawn\n", (unsigned)stage_triangles(), (unsigned)stage_pixels());
        return 0;
    }
    if (to == 0) to = camp_length_ms();
    if (fps > 0) {
        // --sound FILE: the sounds that code makes, without the song: raw,
        // 16 bits, stereo, 44100 Hz, as long as the pictures
        FILE* wav = sound != NULL ? fopen(sound, "wb") : NULL;
        if (sound != NULL && wav == NULL) return 1;
        if (wav != NULL) sfx_init(44100);
        uint32_t heard = 0;
        for (uint32_t f = 0;; f++) {
            const uint32_t t = from + (uint32_t)((uint64_t)f * 1000 / (unsigned)fps);
            if (t >= to) {
                if (wav != NULL) fclose(wav);
                return 0;
            }
            picture(t);
            if (wav != NULL) {
                static int16_t pcm[44100 * 2];
                const uint32_t end = (uint32_t)((uint64_t)(f + 1) * 44100 / (unsigned)fps), n = end - heard;
                memset(pcm, 0, n * 4);
                sfx_mix(pcm, (int)n);
                fwrite(pcm, 4, n, wav);
                heard = end;
            }
            if (fwrite(panel, 1, sizeof(panel), stdout) != sizeof(panel)) return 1;
        }
    }
    if (bench) {
        meter_deep = 1;
        double   worst = 0, all = 0;
        uint32_t n = 0, worst_at = 0;
        uint64_t pix = 0, tris = 0, glow = 0;
        uint32_t most[2] = {0}, vmost = 0;
        for (uint32_t t = from; t < to; t += 100, n++) {
            const uint64_t a = clock_us();
            camp_render(fb, t);
            const double ms = (clock_us() - a) / 1000.0;
            all += ms, pix += stage_pixels(), tris += stage_triangles();
            glow += stage_bloom_us();
            if (ms > worst) worst = ms, worst_at = t;
            const render_stats_t a0 = stage_stats(0), a1 = stage_stats(1);
            if (a0.tris + a1.tris > most[0]) most[0] = a0.tris + a1.tris, most[1] = t;
            if (a0.verts + a1.verts > vmost) vmost = a0.verts + a1.verts;
        }
        printf("BENCH story: %.2f ms a frame, worst %.2f at %u ms, %llu triangles, %llu pixels\n", all / n, worst, (unsigned)worst_at,
               (unsigned long long)(tris / n), (unsigned long long)(pix / n));
        printf("BENCH story: the glow after the tiles %.3f ms\n", glow / 1000.0 / n);
        for (int i = 1; i < M_COUNT; i++)
            printf("  %-16s %7.3f %7.3f ms\n", meter_name[i], meter_us(meter_of(0, i)->cycles) / 1000.0 / n, meter_us(meter_of(1, i)->cycles) / 1000.0 / n);
        printf("BENCH story: at most %u triangles set up (%u ms), %u vertices\n", (unsigned)most[0], (unsigned)most[1], (unsigned)vmost);
        return 0;
    }

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) return 1;
    SDL_Window*   win = SDL_CreateWindow("PonyCamp 2027", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, OV_W, OV_H, 0);
    SDL_Renderer* ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_PRESENTVSYNC);
    SDL_Texture*  tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, OV_W, OV_H);
    int           music = 0;
    sfx_init(44100);
    if (!mute && music_open("data/story/music.wav", 44100)) {
        while (music_pump()) {
        }
        pthread_t     reader;
        SDL_AudioSpec want = {.freq = 44100, .format = AUDIO_S16SYS, .channels = 2, .samples = 1024, .callback = audio_cb};
        pthread_create(&reader, NULL, music_reader, NULL);
        if (SDL_OpenAudio(&want, NULL) == 0) SDL_PauseAudio(0), music = 1;
    }
    uint32_t start = SDL_GetTicks() - from, film = 0;
    int f_key = 0;
    for (;;) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_f) f_key = 1;
            if (e.type == SDL_QUIT || (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_ESCAPE)) {
                SDL_Quit();
                return 0;
            }
        }
        const uint32_t t = music ? music_ms() : camp_flying() ? CAMP_PARTY_FROM + (SDL_GetTicks() - start) % (CAMP_PARTY_TO - CAMP_PARTY_FROM) : SDL_GetTicks() - start;
        if (f_key) {  // F: fly, and back to where the film was
            f_key = 0;
            if (!camp_flying()) film = t;
            camp_fly(!camp_flying());
            SDL_SetRelativeMouseMode(camp_flying() ? SDL_TRUE : SDL_FALSE);
            music_go(camp_flying() ? CAMP_PARTY_FROM : film, CAMP_PARTY_FROM, camp_flying() ? CAMP_PARTY_TO : 0);
            start = SDL_GetTicks() - (camp_flying() ? 0 : film);
            continue;
        }
        if (camp_flying()) {
            const Uint8* k = SDL_GetKeyboardState(NULL);
            int          mx = 0, my = 0;
            SDL_GetRelativeMouseState(&mx, &my);
            camp_fly_look(mx * 0.0022f, my * -0.0022f);
            camp_fly_move(SDL_GetTicks(), (float)((k[SDL_SCANCODE_W] | k[SDL_SCANCODE_UP]) - (k[SDL_SCANCODE_S] | k[SDL_SCANCODE_DOWN])), (float)(k[SDL_SCANCODE_D] - k[SDL_SCANCODE_A]),
                          (float)(k[SDL_SCANCODE_SPACE] - k[SDL_SCANCODE_C]), (float)(k[SDL_SCANCODE_RIGHT] - k[SDL_SCANCODE_LEFT]), (float)(k[SDL_SCANCODE_E] - k[SDL_SCANCODE_Q]));
        }
        if (t >= camp_length_ms()) break;
        picture(t);
        SDL_UpdateTexture(tex, NULL, panel, OV_W * 2);
        SDL_RenderCopy(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);
    }
    SDL_Quit();
    return 0;
}
