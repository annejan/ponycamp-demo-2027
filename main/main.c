// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// PonyCamp demo 2027 on the Tanmatsu: the badge side of src/demo.c.
//
// The start follows tanmatsu-port-kit's example: crash record, SD log, build
// stamp. Then the scene blob from /sd/ponycamp/camp.bin goes to PSRAM and
// the demo draws 400x240 pictures, which tpk_display scales to the panel.
//
// Every frame's render time goes to the SD log, 16 to a line, and a
// summary per phase (the show, or a number of bench copies).
//
// /sd/ponycamp/autorun.txt (debug builds): line 1 "show", "bench", "probe" or "fly", line 2
// the seconds (for the bench: for each of 1, 2 and 4 copies). The run then
// leaves by itself. Without it the show plays once, fades to black in its
// last DEMO_FADE_MS and goes back to the launcher: keys 1 to 9 switch to the
// bench with that many copies, 0 back to the show, Esc leaves.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "bsp/device.h"
#include "bsp/display.h"
#include "bsp/input.h"
#include "bsp/power.h"
#include "bsp/storage.h"
#include "badge_hid_host.h"
#include "camp.h"
#include "demo.h"
#include "meter.h"
#include "music.h"
#include "sfx.h"
#include "ppa_overlay.h"
#include "render.h"
#include "stage.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "tpk_audio.h"
#include "tpk_crashlog.h"
#include "tpk_display.h"
#include "tpk_sdlog.h"

static char const TAG[] = "ponycamp";

#define SD_ROOT  "/sd"
#define DATA_DIR SD_ROOT "/ponycamp"
#define BLOB     DATA_DIR "/camp.bin"

// The story (src/camp.c) instead of the first show: when its files are there
#define STORY_DIR DATA_DIR "/story"

static demo_scene_t scene;
static bool         story;

// One pass, and its pictures: the story's or the show's
static uint32_t length_ms(void) {
    return story ? camp_length_ms() : demo_length_ms();
}
// Where the renderer's time went: the story has its own (src/stage.c)
static render_stats_t core_stats(int c) {
    return story ? stage_stats(c) : render_stats(c);
}
static uint32_t core_us(int c) {
    return story ? stage_core_us(c) : render_band_us(c);
}
static uint32_t pixels_drawn(void) {
    return story ? stage_pixels() : render_pixels_drawn();
}
static uint32_t triangles_drawn(void) {
    return story ? stage_triangles() : render_triangles_drawn();
}
static void draw(uint16_t* pic, uint32_t t_ms) {
    if (story) {
        camp_render(pic, t_ms);
    } else {
        demo_render(pic, t_ms);
    }
}

static esp_err_t mount_sd_card(void) {
    esp_err_t err = ESP_FAIL;
    for (int attempt = 0; attempt < 3; attempt++) {
        err = bsp_storage_mount(BSP_STORAGE_TYPE_SDCARD, SD_ROOT);
        if (err == ESP_OK) {
            return ESP_OK;
        }
        ESP_LOGW(TAG, "SD mount attempt %d failed: %s", attempt + 1, esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(300));
    }
    return err;
}

static bool audio_on;

static void leave(void) {
    tpk_crashlog_pause(true);
    ESP_LOGI(TAG, "Leaving");
    if (audio_on) {
        tpk_audio_stop();  // a restart while I2S plays can leave a light-blue screen
    }
    tpk_sdlog_flush();
    if (!tpk_display_present_wait_ms(500)) {
        ESP_LOGW(TAG, "The last picture did not finish in 500 ms");
    }
    ESP_LOGI(TAG, "To the launcher");
    tpk_sdlog_flush();
    tpk_sdlog_stop();
    bsp_device_restart_to_launcher();
}

static void (*reading)(size_t n);  // is told of every megabyte

// `room`: at least this much memory, for a file that comes later
static uint8_t* read_blob_room(const char* path, size_t* size, size_t room) {
    FILE* f = fopen(path, "rb");
    if (f == NULL) {
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    // on a cache line: whole sectors go straight to it, and a block of texels is one line
    uint8_t* data = heap_caps_aligned_alloc(64, *size > room ? *size : room, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    for (size_t got = 0; data != NULL && got < *size;) {
        const size_t want = *size - got < 1048576 ? *size - got : 1048576, n = fread(data + got, 1, want, f);
        if (n != want) {
            heap_caps_free(data);
            data = NULL;
        }
        got += n;
        if (data != NULL && reading != NULL) reading(n);
    }
    fclose(f);
    return data;
}

static uint8_t* read_blob(const char* path, size_t* size) {
    return read_blob_room(path, size, 0);
}

// The story's files. The dawn comes later, into the memory of the dark.
static uint8_t* dark_mem;
static size_t   dark_room;
#define DARK_ROOM 4700000  // the dawn is a bit larger
static uint16_t* pictures[3];
static size_t    load_done;
static bool      loading_overlay;

// The logo, and under it a line of fire that grows from left to right
static void load_progress(size_t n) {
    static int which;
    load_done += n;
    uint16_t* pic = pictures[which++ % 3];
    memset(pic, 0, DEMO_W * DEMO_H * 2);
    const int w = (int)((uint64_t)load_done * 240 / 25500000);
    for (int y = 0; y < 3; y++)
        for (int x = 0; x < 240; x++) pic[(170 + y) * DEMO_W + 80 + x] = x < w ? (x > w - 6 ? 0xFFF5 : y == 1 ? 0xFD20 : 0xCA60) : 0x1082;
    ov_frame_t* ov = loading_overlay ? ppa_overlay_frame(pic) : NULL;
    if (ov != NULL) {
        ov->count = 0;
        camp_overlay(ov, 0);
    }
    tpk_display_present(pic);
    tpk_display_present_wait();
}

static bool story_load(void) {
    ESP_LOGI(TAG, "Before the story: PSRAM %u free, largest %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
    if (stage_init() != 0) {
        ESP_LOGE(TAG, "The story's renderer has no memory");
        return false;
    }
    static const char* const names[CAMP_FILES] = {"set.bin", "dark.bin", NULL, "crew.bin", "defeest.ov"};
    static const int order[] = {CAMP_LOGO, CAMP_SET, CAMP_DARK, CAMP_CREW};
    reading = load_progress;
    for (int o = 0; o < 4; o++) {
        const int i = order[o];
        char   path[64];
        size_t size = 0;
        snprintf(path, sizeof(path), STORY_DIR "/%s", names[i]);
        const int64_t t0   = esp_timer_get_time();
        uint8_t*      data = read_blob_room(path, &size, i == CAMP_DARK ? DARK_ROOM : 0);
        const int     r    = data != NULL ? camp_load(i, data, size) : -1;
        ESP_LOGI(TAG, "%s: %u bytes in %lu ms, %s", path, (unsigned)size, (unsigned long)((esp_timer_get_time() - t0) / 1000),
                 r == 0 ? "loaded" : data != NULL ? camp_error() : size ? "no memory" : "not there");
        if ((r != 0 || i == CAMP_LOGO) && data != NULL) heap_caps_free(data);  // the logo is a copy
        if (r != 0 && i == CAMP_SET) return false;
        if (r == 0 && i == CAMP_DARK) dark_mem = data, dark_room = size > DARK_ROOM ? size : DARK_ROOM;
    }
    reading = NULL;
    return true;
}

// While the second party is on: reads the morning over the dark, in small
// pieces, so that the music's reads get their turn
static void dawn_task(void* arg) {
    (void)arg;
    FILE* f = fopen(STORY_DIR "/dawn.bin", "rb");
    if (f != NULL) {
        fseek(f, 0, SEEK_END);
        const size_t size = (size_t)ftell(f);
        fseek(f, 0, SEEK_SET);
        uint8_t* to = dark_mem;
        if (to == NULL || size > dark_room) to = heap_caps_aligned_alloc(64, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        size_t got = 0;
        while (to != NULL && got < size) {
            const size_t n = fread(to + got, 1, size - got < 32768 ? size - got : 32768, f);
            if (n == 0) break;
            got += n;
            vTaskDelay(pdMS_TO_TICKS(30));
        }
        fclose(f);
        const int r = got == size ? camp_load(CAMP_DAWN, to, size) : -1;
        ESP_LOGI(TAG, "The morning: %u of %u bytes, %s", (unsigned)got, (unsigned)size, r == 0 ? "loaded" : camp_error());
    }
    vTaskDelete(NULL);
}

#ifndef PONYCAMP_RELEASE
// /sd/ponycamp/autorun.txt: line 1 what to run, line 2 the seconds.
static bool autorun_read(char* what, size_t size, unsigned* seconds) {
    FILE* f = fopen(DATA_DIR "/autorun.txt", "r");
    if (f == NULL) return false;
    char line[32] = "";
    bool ok       = fgets(what, size, f) != NULL;
    if (ok) what[strcspn(what, "\r\n")] = '\0';
    if (!ok || fgets(line, sizeof(line), f) == NULL || sscanf(line, "%u", seconds) != 1) *seconds = 0;
    fclose(f);
    remove(DATA_DIR "/autorun-done.txt");
    rename(DATA_DIR "/autorun.txt", DATA_DIR "/autorun-done.txt");  // before the run: no crash loop
    if (ok) ESP_LOGI(TAG, "AUTORUN start: %s, %u s", what, *seconds);
    return ok && what[0] != '\0';
}
#endif

// The right half of the 3D scene draws on core 1 while core 0 draws the left
static TaskHandle_t      worker_task;
static SemaphoreHandle_t worker_done;
static void (*volatile worker_fn)(void);

static void worker_loop(void* arg) {
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        worker_fn();
        xSemaphoreGive(worker_done);
    }
}

static void worker_start(void (*fn)(void)) {
    worker_fn = fn;
    xTaskNotifyGive(worker_task);
}

static void worker_join(void) {
    xSemaphoreTake(worker_done, portMAX_DELAY);
}

static bool worker_init(void) {
    worker_done = xSemaphoreCreateBinary();
    return worker_done != NULL &&
           xTaskCreatePinnedToCore(worker_loop, "render1", 6144, NULL, 5, &worker_task, 1) == pdPASS;
}

static uint64_t clock_us(void) {
    return (uint64_t)esp_timer_get_time();
}

// A full screen of one colour, for "no data" and the like
static void fill(uint16_t* pic, uint16_t c) {
    for (int i = 0; i < DEMO_W * DEMO_H; i++) pic[i] = c;
}

// Frame times of one phase (one number of copies)
typedef struct {
    int      copies;
    uint32_t frames;
    uint64_t render_us, total_us;
    uint32_t min_us, max_us;
    uint64_t pixels, triangles;
    uint64_t sky, scene, particles, text;
    uint32_t line[16];
    int      line_n;
    // the stage lines: sums over ST_FRAMES frames
    render_stats_t st[2];
    uint64_t       st_render, st_scene, st_core[2];
    uint32_t       st_n, st_t_ms;
    int64_t  start_us;
    tpk_display_stats_t display0;  // last: phase_begin keeps it
} phase_t;

static void phase_begin(phase_t* p, int copies) {
    uint32_t us, items, failed;
    ppa_overlay_take_stats(&us, &items, &failed);
    tpk_display_get_stats(&p->display0);
    memset(p, 0, sizeof(*p) - sizeof(p->display0));
    p->copies   = copies;
    p->min_us   = UINT32_MAX;
    p->start_us = esp_timer_get_time();
    if (copies > 0) bench_set_copies(copies);
}

static void phase_line(phase_t* p) {
    if (p->line_n == 0) return;
    char  buf[16 * 7 + 16];
    char* s = buf;
    for (int i = 0; i < p->line_n; i++) s += sprintf(s, " %lu", (unsigned long)p->line[i]);
    tpk_sdlog_printf("FT c%d%s\n", p->copies, buf);
    p->line_n = 0;
}

// One "ST" line in the SD log every ST_FRAMES frames: where the frame time
// went, by stage and core (averages, microseconds), and the show time
#define ST_FRAMES 32
static void stage_add(phase_t* p, uint32_t render_us, uint32_t t_ms, uint32_t scene_us) {
    for (int c = 0; c < 2; c++) {
        const render_stats_t q = core_stats(c);
        render_stats_t*      a = &p->st[c];
        a->vert_us += q.vert_us, a->tri_us += q.tri_us, a->bin_us += q.bin_us;
        a->bg_us += q.bg_us, a->raster_us += q.raster_us, a->part_us += q.part_us, a->copy_us += q.copy_us;
        a->verts += q.verts, a->tris += q.tris;
        p->st_core[c] += core_us(c);
    }
    p->st_render += render_us;
    p->st_scene += scene_us;
    if (p->st_n++ == 0) p->st_t_ms = t_ms;
    if (p->st_n < ST_FRAMES) return;
    const uint32_t n = p->st_n;
    char           buf[256];
    char*          s = buf;
    s += sprintf(s, "ST t%lu r%lu s%lu", (unsigned long)p->st_t_ms, (unsigned long)(p->st_render / n),
                 (unsigned long)(p->st_scene / n));
    for (int c = 0; c < 2; c++) {
        const render_stats_t* a = &p->st[c];
        s += sprintf(s, " | c%d %lu: v%lu t%lu b%lu g%lu r%lu p%lu c%lu nv%lu nt%lu", c,
                     (unsigned long)(p->st_core[c] / n), (unsigned long)(a->vert_us / n),
                     (unsigned long)(a->tri_us / n), (unsigned long)(a->bin_us / n), (unsigned long)(a->bg_us / n),
                     (unsigned long)(a->raster_us / n), (unsigned long)(a->part_us / n),
                     (unsigned long)(a->copy_us / n), (unsigned long)(a->verts / n), (unsigned long)(a->tris / n));
    }
    tpk_sdlog_printf("%s\n", buf);
    memset(p->st, 0, sizeof(p->st));
    p->st_render = p->st_scene = p->st_core[0] = p->st_core[1] = 0;
    p->st_n                                              = 0;
}

static void phase_frame(phase_t* p, uint32_t render_us, uint32_t t_ms) {
    p->frames++;
    p->render_us += render_us;
    p->pixels += pixels_drawn();
    p->triangles += triangles_drawn();
    if (p->copies == 0) {
        const demo_stages_t st = story ? (demo_stages_t){.scene = camp_setup_us()} : demo_stages();
        p->sky += st.sky;
        p->scene += st.scene;
        p->particles += st.particles;
        p->text += st.text;
        stage_add(p, render_us, t_ms, st.scene);
    }
    if (render_us < p->min_us) p->min_us = render_us;
    if (render_us > p->max_us) p->max_us = render_us;
    p->line[p->line_n++] = render_us;
    if (p->line_n == 16) phase_line(p);
}

static uint32_t sfx_us, sfx_frames;  // what the sounds cost the audio task
static void phase_end(phase_t* p) {
    phase_line(p);
    if (p->frames == 0) return;
    if (p->triangles == 0) ESP_LOGE(TAG, "BENCH not a measurement: nothing was drawn");
    const float secs = (esp_timer_get_time() - p->start_us) / 1e6f;
    const float avg  = (float)p->render_us / p->frames;
    ESP_LOGI(TAG,
             "BENCH %s %d: %lu frames in %.1f s = %.1f fps shown-loop; render avg %.2f ms (%.1f fps), min "
             "%.2f, max %.2f; %lu triangles drawn, %lu pixels a frame",
             p->copies ? "copies" : "show", p->copies, (unsigned long)p->frames, secs, p->frames / secs,
             avg / 1000.0f, 1e6f / avg, p->min_us / 1000.0f, p->max_us / 1000.0f,
             (unsigned long)(p->triangles / p->frames), (unsigned long)(p->pixels / p->frames));
    if (p->copies == 0) {
        ESP_LOGI(TAG, "BENCH show stages: sky %.2f ms, scene %.2f, particles %.2f, text %.2f",
                 p->sky / 1000.0f / p->frames, p->scene / 1000.0f / p->frames,
                 p->particles / 1000.0f / p->frames, p->text / 1000.0f / p->frames);
    }
    tpk_display_stats_t d;
    tpk_display_get_stats(&d);
    uint32_t us, items, failed;
    ppa_overlay_take_stats(&us, &items, &failed);
    const uint32_t shown = d.presented - p->display0.presented;
    ESP_LOGI(TAG, "BENCH music: %lu ms played, %lu underruns", (unsigned long)music_ms(),
             (unsigned long)music_underruns());
    ESP_LOGI(TAG, "BENCH sounds: at most %d at once, %lu dropped; %.0f us a second of sound", sfx_most(), (unsigned long)sfx_dropped(),
             sfx_frames ? sfx_us * (double)TPK_AUDIO_SAMPLE_RATE / sfx_frames : 0.0);
    sfx_us = sfx_frames = 0;
    ESP_LOGI(TAG, "BENCH panel: %lu shown = %.1f fps, %lu replaced; overlay %.2f ms a shown frame, %lu items, %lu PPA failures",
             (unsigned long)shown, shown / secs, (unsigned long)(d.replaced - p->display0.replaced),
             shown ? us / 1000.0f / shown : 0.0f, (unsigned long)items, (unsigned long)failed);
    tpk_sdlog_flush();
}

// The music's reader: keeps the ring of file blocks full, from the card
static void music_task(void* arg) {
    (void)arg;
    for (;;) {
        if (!music_pump()) vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// The end of the show: its last DEMO_FADE_MS go to black (demo_fade), then it leaves
// How far into its one pass the show is, and how long that pass is
static void show_pass(int64_t start_us, uint32_t* at, uint32_t* total) {
    const uint32_t len = music_length_ms();
    if (audio_on && len > 0) {
        *at    = music_ms();
        *total = len;
    } else {
        *at    = (uint32_t)((esp_timer_get_time() - start_us) / 1000);
        *total = length_ms();
    }
}

// The show's clock: the music's, scaled to the show's length, when there is
// music; the timer otherwise
static uint32_t show_ms(int64_t start_us) {
    const uint32_t len = music_length_ms();
    if (camp_flying() && !audio_on) return CAMP_PARTY_FROM + (uint32_t)((esp_timer_get_time() - start_us) / 1000) % (CAMP_PARTY_TO - CAMP_PARTY_FROM);
    if (audio_on && len > 0) {
        const uint32_t pos = music_ms() % len;
        return story ? pos : (uint32_t)((uint64_t)pos * demo_length_ms() / len);
    }
    return (uint32_t)((esp_timer_get_time() - start_us) / 1000);
}

// ---- The hidden flight: F, then WASD and the arrows, a USB mouse, a USB gamepad
enum { GO_W = 1, GO_S = 2, GO_A = 4, GO_D = 8, GO_UP = 16, GO_DOWN = 32, GO_LEFT = 64, GO_RIGHT = 128, GO_SPACE = 256, GO_C = 512, GO_E = 1024, GO_Q = 2048 };
static unsigned go;  // the keys that are down
static bool fly_alone;  // an unattended run: the sticks move by themselves
static void     fly_key(unsigned code) {
    static const struct {
        uint16_t code, bit;
    } keys[] = {{BSP_INPUT_SCANCODE_W, GO_W}, {BSP_INPUT_SCANCODE_S, GO_S}, {BSP_INPUT_SCANCODE_A, GO_A}, {BSP_INPUT_SCANCODE_D, GO_D},
                {BSP_INPUT_SCANCODE_ESCAPED_GREY_UP, GO_UP}, {BSP_INPUT_SCANCODE_ESCAPED_GREY_DOWN, GO_DOWN}, {BSP_INPUT_SCANCODE_ESCAPED_GREY_LEFT, GO_LEFT},
                {BSP_INPUT_SCANCODE_ESCAPED_GREY_RIGHT, GO_RIGHT}, {BSP_INPUT_SCANCODE_SPACE, GO_SPACE}, {BSP_INPUT_SCANCODE_C, GO_C}, {BSP_INPUT_SCANCODE_E, GO_E}, {BSP_INPUT_SCANCODE_Q, GO_Q}};
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
        if ((code & ~BSP_INPUT_SCANCODE_RELEASE_MODIFIER) == keys[i].code) go = code & BSP_INPUT_SCANCODE_RELEASE_MODIFIER ? go & ~keys[i].bit : go | keys[i].bit;
}
static float axis(unsigned more, unsigned less) {
    return (float)((go & more) != 0) - (float)((go & less) != 0);
}
static float stick(uint8_t v) {  // 128 is the middle; the first bit does nothing
    const float f = (v - 127.5f) / 127.5f, a = f < 0 ? -f : f;
    return a < 0.18f ? 0 : (a - 0.18f) / 0.82f * (f < 0 ? -1 : 1);
}
// One picture's way. True: somebody steers. *land: the gamepad wants to go down
static bool fly_step(uint32_t ms, bool* land) {
    static bool usb, mouse;
    static int  mx, my;
    if (!usb) {  // USB starts with the first flight: the film does not need it
        usb = true;
        QueueHandle_t queue = NULL;
        bsp_input_get_queue(&queue);
        if (bsp_power_set_usb_host_boost_enabled(true) != ESP_OK || badge_hid_init(queue) != ESP_OK) ESP_LOGW(TAG, "No USB mouse or gamepad");
        ESP_LOGI(TAG, "Flying: internal %u free", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    }
    if (fly_alone) {  // the same route each run: from the take-off
        static uint32_t off;
        if (off == 0) off = ms;
        const float t = (ms - off) * 0.001f;
        camp_fly_move(ms, 0.3f + 0.7f * sinf(t * 0.37f), 0.5f * sinf(t * 0.23f), 0.6f * sinf(t * 0.51f), 0.55f * sinf(t * 0.19f), 0.2f * cosf(t * 0.6f));
        return true;
    }
    static badge_hid_state_t st;
    badge_hid_take_state(&st, true, true);
    float ahead = axis(GO_W | GO_UP, GO_S | GO_DOWN), right = axis(GO_D, GO_A), up = axis(GO_SPACE, GO_C), turn = axis(GO_RIGHT, GO_LEFT), look = axis(GO_E, GO_Q);
    bool  used = go != 0;
    if (st.mouse_seen) {
        if (mouse && (st.mouse_x != mx || st.mouse_y != my)) camp_fly_look((st.mouse_x - mx) * 0.0022f, (st.mouse_y - my) * -0.0022f), used = true;
        mouse = true, mx = st.mouse_x, my = st.mouse_y;
        ahead += (float)st.mouse.buttons.button1 - (float)st.mouse.buttons.button2;
    }
    if (st.gamepad_seen && st.gamepad.valid) {
        const gamepad_report_t* g = &st.gamepad;
        const float lx = stick(g->lx), ly = stick(g->ly), rx = stick(g->rx), ry = stick(g->ry);
        const float climb = (g->rt > 30 ? g->rt / 255.0f : (float)(g->buttons.r1 || g->buttons.r2)) - (g->lt > 30 ? g->lt / 255.0f : (float)(g->buttons.l1 || g->buttons.l2));
        ahead -= ly, right += lx, turn += rx, look -= ry, up += climb;
        ahead += (float)g->dpad_up - (float)g->dpad_down, turn += (float)g->dpad_right - (float)g->dpad_left;
        used |= lx != 0 || ly != 0 || rx != 0 || ry != 0 || climb != 0 || g->buttons.val != 0;
        *land = g->buttons.start;
    }
#define ONE(v) ((v) < -1 ? -1 : (v) > 1 ? 1 : (v))
    camp_fly_move(ms, ONE(ahead), ONE(right), ONE(up), ONE(turn), ONE(look));
    return used;
}

// F: from the film into the last party, which goes round and round; and back
// to where the film was
static uint32_t show_ms(int64_t start_us);
static void     fly_switch(int64_t* start_us) {
    static uint32_t film_ms;  // where the film waits
    if (!camp_flying()) film_ms = show_ms(*start_us);
    camp_fly(!camp_flying());
    go = 0;
    if (audio_on) music_go(camp_flying() ? CAMP_PARTY_FROM : film_ms, CAMP_PARTY_FROM, camp_flying() ? CAMP_PARTY_TO : 0);
    *start_us = esp_timer_get_time() - (camp_flying() ? 0 : (int64_t)film_ms * 1000);
    ESP_LOGI(TAG, "%s at %lu ms of the film", camp_flying() ? "Takes off" : "Lands", (unsigned long)film_ms);
}

// The audio callback: the music, and the sounds over it
static void music_and_sounds(int16_t* samples, int frames) {
    music_fill(samples, frames);
    const int64_t t0 = esp_timer_get_time();
    sfx_mix(samples, frames);
    sfx_us += (uint32_t)(esp_timer_get_time() - t0), sfx_frames += (uint32_t)frames;
}

// The volume the launcher has, for the speaker or for headphones; 75 when it
// was never set (its own settings: nvs, "system")
static int launcher_volume(void) {
    bool         phones = false;
    nvs_handle_t h;
    uint8_t      v = 75;
    bsp_input_read_action(BSP_INPUT_ACTION_TYPE_AUDIO_JACK, &phones);
    if (nvs_open("system", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, phones ? "hp.volume" : "speaker.volume", &v);
        nvs_close(h);
    }
    if (v > 100) v = 100;
    ESP_LOGI(TAG, "Volume %u, as the launcher has it for the %s", v, phones ? "headphones" : "speaker");
    return v;
}

// What src/meter.h booked over n frames, a frame
static void probe_meter(int n) {
    for (int c = 0; c < 2; c++)
        for (int i = 1; i < M_COUNT; i++) {
            const meter_t* m = meter_of(c, i);
            if (m->cycles / 1000 == 0) continue;
            ESP_LOGI(TAG, "METER c%d %-15s %6.2f ms, %5lu k instructions, %6lu lines from L2, %6lu from PSRAM, %5lu of code", c, meter_name[i],
                     meter_us(m->cycles) / 1000.0f / n, (unsigned long)(m->instructions / 1000 / n), (unsigned long)(m->l1 / n),
                     (unsigned long)(m->l2 / n), (unsigned long)(m->code / n));
        }
}

// Where the time of a frame goes: the show at 120 fixed moments, 0.1 s apart
// from `start_s`, with the renderer's switches (RENDER_DEBUG_*), on two cores
// and on one.
static void probe(uint16_t* pic, unsigned start_s) {
    ESP_LOGI(TAG, "PROBE from %u s to %u s", start_s, start_s + 12);
    static const struct {
        int         flags, two;
        const char* name;
    } runs[] = {
        {0, 1, "as shown"},
        {RENDER_DEBUG_NO_TEXTURE, 1, "no texture"},
        {RENDER_DEBUG_NO_LIGHT, 1, "no light"},
        {RENDER_DEBUG_NO_PIXEL, 1, "no pixel work"},
        {0, 0, "one core"},
    };
    // the story: as it will be, and all of it in either size
    const unsigned nruns = story ? 3 : sizeof(runs) / sizeof(runs[0]);
    for (unsigned r = 0; r < nruns; r++) {
        const char* name = story ? (const char* const[]){"as shown", "large", "small"}[r] : runs[r].name;
        camp_set_size(story ? (int)r : CAMP_AS_PLANNED);
        render_set_debug(story ? 0 : runs[r].flags);
        render_set_worker(story || runs[r].two ? worker_start : NULL, story || runs[r].two ? worker_join : NULL);
        meter_deep = story;
        meter_reset();
        uint64_t total = 0, scene = 0, sky = 0, b0 = 0, b1 = 0, pixels = 0, tris = 0, rs[2][9] = {{0}};
        uint32_t worst = 0, glow = 0;
        const int n    = 120;
        uint8_t   times[120];
        for (int i = 0; i < n; i++) {
            const int64_t t0 = esp_timer_get_time();
            // the story: moments from all of it, up to the morning (not loaded here)
            draw(pic, story ? 2000u + (uint32_t)i * 1340 : start_s * 1000u + (uint32_t)i * 100);
            const uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
            total += us;
            times[i] = (uint8_t)(us > 255000 ? 255 : us / 1000);
            if (us > worst) worst = us;
            // shown, so the panel is not black during the probe (not timed)
            if ((i & 3) == 3) {
                tpk_display_present(pic);
                tpk_display_present_wait();
            }
            const demo_stages_t st = story ? (demo_stages_t){.scene = camp_setup_us()} : demo_stages();
            scene += st.scene;
            sky += st.sky;
            b0 += core_us(0);
            b1 += core_us(1);
            for (int c = 0; c < 2; c++) {
                const render_stats_t q = core_stats(c);
                rs[c][0] += q.vert_us, rs[c][1] += q.tri_us, rs[c][2] += q.bin_us, rs[c][3] += q.bg_us;
                rs[c][4] += q.raster_us, rs[c][5] += q.part_us, rs[c][6] += q.copy_us, rs[c][7] += q.verts;
                rs[c][8] += q.tris;
            }
            if (story) glow += stage_bloom_us();
            pixels += pixels_drawn();
            tris += triangles_drawn();
            if ((i & 15) == 15) vTaskDelay(1);
        }
        ESP_LOGI(TAG,
                 "PROBE %-14s render %.2f ms (worst %.2f): sky %.2f, scene %.2f (left %.2f, right %.2f); "
                 "%llu pixels, %llu triangles a frame",
                 name, total / 1000.0f / n, worst / 1000.0f, sky / 1000.0f / n, scene / 1000.0f / n,
                 b0 / 1000.0f / n, b1 / 1000.0f / n, (unsigned long long)(pixels / n),
                 (unsigned long long)(tris / n));
        if (story) ESP_LOGI(TAG, "PROBE   the glow, after the tiles: %.2f ms", glow / 1000.0f / n);
        for (int c = 0; c < 2; c++)
            ESP_LOGI(TAG,
                     "PROBE   core %d: vertices %.2f ms, triangles %.2f, bins %.2f | sky %.2f, raster %.2f, "
                     "particles %.2f, copy %.2f | %llu vertices, %llu triangles set up",
                     c, rs[c][0] / 1000.0f / n, rs[c][1] / 1000.0f / n, rs[c][2] / 1000.0f / n,
                     rs[c][3] / 1000.0f / n, rs[c][4] / 1000.0f / n, rs[c][5] / 1000.0f / n,
                     rs[c][6] / 1000.0f / n, (unsigned long long)(rs[c][7] / n), (unsigned long long)(rs[c][8] / n));
        char line[16 * 4 + 1];
        for (int i = 0; i < n; i += 15) {
            char* s = line;
            for (int j = i; j < i + 15; j++) s += sprintf(s, "%4d", times[j]);
            ESP_LOGI(TAG, "PROBE ms from %3d s: %s", story ? 2 + i * 134 / 100 : (int)start_s + i / 10, line);
        }
        if (story) probe_meter(n);
        tpk_sdlog_flush();
    }
    camp_set_size(CAMP_AS_PLANNED);
    render_set_debug(0);
    render_set_worker(worker_start, worker_join);
}

void app_main(void) {
    const bool crashed = tpk_crashlog_pending();
#if !CONFIG_TPK_CRASHLOG
    if (tpk_crashlog_previous_reset_crashed()) {
        bsp_device_restart_to_launcher();
    }
#endif

    esp_err_t res = nvs_flash_init();
    if (res == ESP_ERR_NVS_NO_FREE_PAGES || res == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    const bsp_configuration_t bsp_configuration = {
        .display =
            {
                .requested_color_format = BSP_DISPLAY_COLOR_FORMAT_16_565RGB,
                .num_fbs                = 2,
            },
    };
    res = bsp_device_initialize(&bsp_configuration);
    if (res != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize the BSP: %s", esp_err_to_name(res));
        return;
    }

    const bool have_card = mount_sd_card() == ESP_OK;
    if (have_card) {
        mkdir(DATA_DIR, 0777);
        tpk_sdlog_start(DATA_DIR "/log.txt", DATA_DIR "/log.old.txt");
    }

    const esp_app_desc_t* app = esp_app_get_description();
    char                  elf[17];
    esp_app_get_elf_sha256(elf, sizeof(elf));
    ESP_LOGI(TAG, "PonyCamp demo 2027 %s, ELF %s, %dx%d, z-buffer %d, main on core %d", app->version, elf,
             DEMO_W, DEMO_H, DEMO_ZBUFFER, xPortGetCoreID());

    tpk_crashlog_report();
    tpk_crashlog_report_stall();
    tpk_sdlog_flush();
    if (crashed) {
        tpk_sdlog_stop();
        bsp_device_restart_to_launcher();
        return;
    }
    tpk_crashlog_watch();

    for (int i = 0; i < 3; i++) {
        pictures[i] = tpk_display_alloc_buffer(DEMO_W, DEMO_H);
        if (pictures[i] == NULL) {
            ESP_LOGE(TAG, "No memory for the pictures");
            leave();
        }
    }
    if (tpk_display_init(DEMO_W, DEMO_H) != ESP_OK) {
        ESP_LOGE(TAG, "The display did not start");
        leave();
    }
    // Start the present task now, while there is internal RAM for its
    // stack: the renderer's tiles take 46K of it at the first frame, and
    // without the task every present runs on the render thread (build 8)
    fill(pictures[0], 0);
    tpk_display_present_async(pictures[0]);
    tpk_display_present_wait();

    // The scene: no data is a red screen for 3 s and a line in the log
    size_t   size = 0;
    struct stat st;
    story = have_card && stat(STORY_DIR "/set.bin", &st) == 0;
    // before demo_init: its text pictures go where the PPA reads
    const bool overlay = ppa_overlay_init(story ? 560 * 208 * 4 : OV_W * OV_H * 4);
    if (story) {
        if (overlay) tpk_display_set_overlay(ppa_overlay_draw, NULL);
        loading_overlay = overlay;
        story           = story_load();
    }
    uint8_t* blob = have_card && !story ? read_blob(BLOB, &size) : NULL;
    if (!story && (blob == NULL || demo_scene_load(&scene, blob, size) != 0)) {
        ESP_LOGE(TAG, "No scene: %s %s", BLOB, blob == NULL ? "not found" : demo_error());
        fill(pictures[0], 0xF800);
        tpk_display_present(pictures[0]);
        tpk_sdlog_flush();
        vTaskDelay(pdMS_TO_TICKS(3000));
        leave();
    }
    for (uint32_t i = 0; i < scene.mesh_count; i++) {
        const demo_mesh_t* m = &scene.meshes[i];
        ESP_LOGI(TAG, "%s: %lu vertices, %lu triangles, texture %lux%lu", m->name, (unsigned long)m->vertex_count,
                 (unsigned long)m->triangle_count, (unsigned long)m->tex_w, (unsigned long)m->tex_h);
    }
    if (!story) bench_init(&scene);
    demo_set_clock(clock_us);
    meter_start();
    render_set_clock(clock_us);
    stage_set_clock(clock_us);
    {
        const int bad = stage_glow_test();
        if (bad) ESP_LOGW(TAG, "The glow in vector instructions: %d of 16000 pixels differ from C; C draws it", bad);
        else ESP_LOGI(TAG, "The glow in vector instructions: as C, in 16000 pixels");
        const int off = stage_mist_test();
        ESP_LOGI(TAG, "The mist in vector instructions: %d of 16000 pixels differ from C%s", off, off ? "; C draws it" : "");
    }
    camp_set_clock(clock_us);
    if (worker_init()) {
        render_set_worker(worker_start, worker_join);
        stage_set_worker(worker_start, worker_join);
    } else {
        ESP_LOGW(TAG, "No render task on core 1: one core draws");
    }
    if (!story && demo_init(&scene) != 0) {
        ESP_LOGE(TAG, "No memory for the procedural meshes");
        leave();
    }
    if (overlay && !story) {
        size_t   logo_size = 0;
        uint8_t* logo_blob = read_blob(DATA_DIR "/defeest.ov", &logo_size);
        demo_set_logo(overlay_image_load(logo_blob, (uint32_t)logo_size));
        ESP_LOGI(TAG, "Overlay on the PPA; deFEEST logo %s", logo_blob ? "loaded" : "missing");
        heap_caps_free(logo_blob);
        tpk_display_set_overlay(ppa_overlay_draw, NULL);
    }
    if (!story) {
        // The song map next to music.wav (src/song.h)
        size_t   map_size = 0;
        uint8_t* map      = read_blob(DATA_DIR "/music.map", &map_size);
        if (map != NULL) {
            char* text = malloc(map_size + 1);
            if (text != NULL) {
                memcpy(text, map, map_size);
                text[map_size] = 0;
                char error[96] = "";
                const int r    = demo_set_song(text, error, sizeof(error));
                ESP_LOGI(TAG, "Song map: %s", r == 0 ? "loaded" : error);
                free(text);
            }
            heap_caps_free(map);
        }
        ESP_LOGI(TAG, "Show: %lu ms", (unsigned long)demo_length_ms());
    }
    if (story && sfx_init(TPK_AUDIO_SAMPLE_RATE) != 0) ESP_LOGW(TAG, "No sounds over the music: no memory");
    if (have_card && music_open(story ? STORY_DIR "/music.wav" : DATA_DIR "/music.wav", TPK_AUDIO_SAMPLE_RATE)) {
        while (music_pump()) {
        }
        if (xTaskCreatePinnedToCore(music_task, "music", 4096, NULL, 4, NULL, 0) == pdPASS &&
            tpk_audio_start(music_and_sounds) == ESP_OK) {
            audio_on = true;
            tpk_audio_set_volume(launcher_volume());  // an unattended run turns it down below
        }
        ESP_LOGI(TAG, "Music: %lu ms a loop, %s", (unsigned long)music_length_ms(), audio_on ? "playing" : "no audio");
    } else {
        ESP_LOGW(TAG, "No music: %s", music_error());
    }
    ESP_LOGI(TAG, "%lu meshes", (unsigned long)scene.mesh_count);

    // Autorun: "bench" (1, 2 and 4 copies, `run_s` seconds each) or "show"
    unsigned run_s   = 0;
    bool     bench_s = false;
#ifndef PONYCAMP_RELEASE
    char what[32];
    if (have_card && autorun_read(what, sizeof(what), &run_s)) {
        if (audio_on) tpk_audio_set_volume(15);  // unattended runs: the broker's rule for a shared badge (2026-12-16)
        if (strcmp(what, "bench") == 0) {
            bench_s = true;
        } else if (strcmp(what, "probe") == 0) {
            ESP_LOGI(TAG, "AUTORUN start: probe");
            probe(pictures[0], run_s);
            ESP_LOGI(TAG, "AUTORUN done");
            leave();
        } else if (strcmp(what, "fly") == 0) {
            fly_alone = story;  // 5 s of the film, the flight, 8 s of the film
        } else if (strcmp(what, "show") != 0) {
            ESP_LOGW(TAG, "AUTORUN: unknown '%s'", what);
            run_s = 0;
        }
    }
#endif
    static const int bench_copies[] = {1, 2, 4};
    int              bench_step     = 0;

    QueueHandle_t input = NULL;
    bsp_input_get_queue(&input);
    ESP_LOGI(TAG, "Internal %u free, PSRAM %u free", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    tpk_sdlog_flush();

    phase_t       phase;
    int64_t       start_us = esp_timer_get_time();
    int64_t       volume_us = 0;   // the last volume key
    int64_t       steered_us = 0;  // when somebody last did, in the air
    phase_begin(&phase, bench_s ? bench_copies[0] : 0);
    unsigned frame = 0;
    const unsigned flight_s = run_s;
    if (fly_alone) run_s = 5;

    for (;;) {
        bsp_input_event_t event;
        while (input != NULL && xQueueReceive(input, &event, 0) == pdTRUE) {
            if (event.type == INPUT_EVENT_TYPE_ACTION && event.args_action.type == BSP_INPUT_ACTION_TYPE_POWER_BUTTON &&
                event.args_action.state) {
                phase_end(&phase);
                leave();
            }
            if (audio_on && event.type == INPUT_EVENT_TYPE_NAVIGATION && event.args_navigation.state &&
                (event.args_navigation.key == BSP_INPUT_NAVIGATION_KEY_VOLUME_UP ||
                 event.args_navigation.key == BSP_INPUT_NAVIGATION_KEY_VOLUME_DOWN)) {
                const bool up = event.args_navigation.key == BSP_INPUT_NAVIGATION_KEY_VOLUME_UP;
                int        v  = tpk_audio_get_volume() + (up ? 10 : -10);
                v             = v < 0 ? 0 : v > 100 ? 100 : v;
                tpk_audio_set_volume(v);
                volume_us = esp_timer_get_time();
                ESP_LOGI(TAG, "Volume %d", v);
            }
            if (event.type == INPUT_EVENT_TYPE_NAVIGATION && event.args_navigation.state &&
                event.args_navigation.key == BSP_INPUT_NAVIGATION_KEY_ESC) {
                phase_end(&phase);
                leave();
            }
            if (story && event.type == INPUT_EVENT_TYPE_SCANCODE) {
                const unsigned code = event.args_scancode.scancode;
                if (code == BSP_INPUT_SCANCODE_F && frame > 0) {
                    fly_switch(&start_us);
                    steered_us = esp_timer_get_time();
                } else {
                    fly_key(code);
                }
            }
            if (event.type == INPUT_EVENT_TYPE_KEYBOARD && event.args_keyboard.ascii >= '0' &&
                event.args_keyboard.ascii <= '9' && !story) {
                phase_end(&phase);
                phase_begin(&phase, event.args_keyboard.ascii - '0');
            }
        }
        tpk_crashlog_progress();

        if (run_s && esp_timer_get_time() - phase.start_us >= (int64_t)run_s * 1000000) {
            phase_end(&phase);
            if (fly_alone) {
                fly_switch(&start_us);
                steered_us = esp_timer_get_time();
                fly_alone  = camp_flying();
                run_s      = fly_alone ? flight_s : 8;
                volume_us  = steered_us;  // seen once, unattended too
                phase_begin(&phase, 0);
                continue;
            }
            if (!bench_s || ++bench_step == (int)(sizeof(bench_copies) / sizeof(bench_copies[0]))) {
                ESP_LOGI(TAG, "AUTORUN done");
                leave();
            }
            phase_begin(&phase, bench_copies[bench_step]);
        }

        uint16_t* pic = NULL;
        for (int i = 0; i < 3 && pic == NULL; i++) {
            uint16_t* candidate = pictures[(frame + i) % 3];
            if (!tpk_display_picture_busy(candidate)) {
                pic = candidate;
            }
        }
        if (pic == NULL) {
            tpk_display_present_wait();
            continue;
        }
        if (camp_flying()) {
            bool          land = false;
            const int64_t now  = esp_timer_get_time();
            if (fly_step((uint32_t)(now / 1000), &land)) steered_us = now;
            if (land || now - steered_us > 300000000) fly_switch(&start_us);  // or five minutes and nobody steers
        }
        uint32_t fade_k = 256;  // 256: no fade
        if (phase.copies == 0 && !camp_flying()) {
            uint32_t at, total;
            show_pass(start_us, &at, &total);
            if (at + 40 >= total) {  // black: before the music starts over
                ESP_LOGI(TAG, "Show ended after %lu ms", (unsigned long)at);
                phase_end(&phase);
                leave();
            }
            if (!story) fade_k = demo_fade_k(at, total);  // the story has its own end
        }
        const int64_t t0 = esp_timer_get_time();
        const uint32_t t_ms = phase.copies > 0 ? (uint32_t)((t0 - start_us) / 1000) : show_ms(start_us);
        if (phase.copies > 0) {
            bench_render(pic, t_ms);
        } else {
            draw(pic, t_ms);
        }
        static bool dawn;
        if (story && !dawn && !camp_flying() && camp_dark_done(t_ms)) {
            dawn = true;
            xTaskCreatePinnedToCore(dawn_task, "dawn", 4096, NULL, 3, NULL, 0);
        }
        ov_frame_t* ov = ppa_overlay_frame(pic);
        if (ov != NULL) {
            ov->count = 0;
            if (story) {
                camp_overlay(ov, t_ms);
                if (volume_us && t0 - volume_us < 1500000) camp_overlay_volume(ov, tpk_audio_get_volume());
            } else if (phase.copies == 0) {
                demo_overlay(ov, t_ms);
            }
        }
        if (!story) demo_fade(pic, ov, fade_k);
        const uint32_t render_us = (uint32_t)(esp_timer_get_time() - t0);
        tpk_display_present_async(pic);
        phase_frame(&phase, render_us, t_ms);
        frame++;
        if (frame == 1) {
            ESP_LOGI(TAG, "After the first frame: PSRAM %u free", (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
            ESP_LOGI(TAG, "After the first frame: internal %u free, largest block %u",
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        }
        if ((frame & 63) == 0) {
            vTaskDelay(1);  // let the idle task and the log writer run
        }
    }
}
