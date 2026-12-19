// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The overlay on the badge (src/overlay.h): after tpk_display has scaled the
// 400x240 scene into the panel's framebuffer, each item takes two PPA
// operations at the panel's own resolution:
//   1. scale-rotate-mirror (SRM): the ARGB8888 image scaled to the item's
//      size, turned as the panel is (270 degrees on the Tanmatsu), mirrored,
//      its alpha scaled for a fade, into a scratch buffer;
//   2. blend: that scratch block "over" the RGB565 framebuffer, in place.
// The CPU only fills in the list of items.

#include "ppa_overlay.h"

#include "camp.h"
#include "demo.h"

#include <string.h>

#include "driver/ppa.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char* TAG = "overlay";

static ppa_client_handle_t srm_client, blend_client;
static uint32_t*           scratch;
static uint32_t            scratch_bytes;
static ov_frame_t          frames[PPA_OVERLAY_SLOTS];
static const uint16_t*     owners[PPA_OVERLAY_SLOTS];
static volatile uint32_t   busy_us, items_drawn, failures;

static void* alloc_ppa(uint32_t bytes) {
    return heap_caps_aligned_calloc(128, 1, bytes, MALLOC_CAP_SPIRAM);
}

bool ppa_overlay_init(uint32_t bytes) {
    scratch_bytes = (bytes + 127) & ~127u;
    overlay_set_alloc(alloc_ppa);
    scratch = alloc_ppa(scratch_bytes);
    const ppa_client_config_t srm   = {.oper_type = PPA_OPERATION_SRM};
    const ppa_client_config_t blend = {.oper_type = PPA_OPERATION_BLEND};
    if (scratch == NULL || ppa_register_client(&srm, &srm_client) != ESP_OK ||
        ppa_register_client(&blend, &blend_client) != ESP_OK) {
        ESP_LOGE(TAG, "No PPA clients or scratch buffer: no overlay");
        return false;
    }
    return true;
}

ov_frame_t* ppa_overlay_frame(const uint16_t* picture) {
    for (int i = 0; i < PPA_OVERLAY_SLOTS; i++) {
        if (owners[i] == picture || owners[i] == NULL) {
            owners[i] = picture;
            return &frames[i];
        }
    }
    return NULL;
}

// The item's rectangle in the panel, for the rotation that turned the scene
static void place(const ov_item_t* it, int rotation, int* x, int* y, int* w, int* h) {
    switch (rotation) {
        case 90:  // (x, y) -> (y, W-1-x)
            *x = it->y, *y = OV_W - (it->x + it->w), *w = it->h, *h = it->w;
            break;
        case 180:
            *x = OV_W - (it->x + it->w), *y = OV_H - (it->y + it->h), *w = it->w, *h = it->h;
            break;
        case 270:  // the Tanmatsu: (x, y) -> (H-1-y, x)
            *x = OV_H - (it->y + it->h), *y = it->x, *w = it->h, *h = it->w;
            break;
        default:
            *x = it->x, *y = it->y, *w = it->w, *h = it->h;
            break;
    }
}

static void draw_item(const ov_item_t* it, uint16_t* panel, size_t pw, size_t ph, int rotation) {
    const ov_image_t* img = it->img;
    if (it->alpha == 0) return;  // faded out: nothing to draw (and the PPA refuses a scale of 0)
    // The scale the PPA can do (whole part and sixteenths), as close below
    // the asked size as it gets
    float sx = (float)it->w / img->w, sy = (float)it->h / img->h;
    sx       = (int)(sx * 16) / 16.0f;
    sy       = (int)(sy * 16) / 16.0f;
    if (sx < 1.0f / 16 || sy < 1.0f / 16) return;
    ov_item_t real = *it;
    real.w         = (uint16_t)overlay_scaled(img->w, sx);
    real.h         = (uint16_t)overlay_scaled(img->h, sy);
    real.x += (it->w - real.w) / 2;
    real.y += (it->h - real.h) / 2;
    int px, py, bw, bh;
    place(&real, rotation, &px, &py, &bw, &bh);
    if (px < 0 || py < 0 || px + bw > (int)pw || py + bh > (int)ph || bw < 1 || bh < 1) return;

    static const ppa_srm_rotation_angle_t angles[] = {PPA_SRM_ROTATION_ANGLE_0, PPA_SRM_ROTATION_ANGLE_90,
                                                      PPA_SRM_ROTATION_ANGLE_180, PPA_SRM_ROTATION_ANGLE_270};
    // A left-right mirror of the landscape picture is a mirror in the
    // panel's y after a quarter turn
    const bool              turned = rotation == 90 || rotation == 270;
    ppa_srm_oper_config_t   srm    = {
             .in =
            {
                     .buffer  = img->argb,
                     .pic_w   = img->w,
                     .pic_h   = img->h,
                     .block_w = img->w,
                     .block_h = img->h,
                     .srm_cm  = PPA_SRM_COLOR_MODE_ARGB8888,
            },
             .out =
            {
                     .buffer      = scratch,
                     .buffer_size = scratch_bytes,
                     .pic_w       = bw,
                     .pic_h       = bh,
                     .srm_cm      = PPA_SRM_COLOR_MODE_ARGB8888,
            },
             .rotation_angle = angles[(rotation / 90) & 3],
             .scale_x        = sx,
             .scale_y        = sy,
             .mirror_x       = it->mirror && !turned,
             .mirror_y       = it->mirror && turned,
             .mode           = PPA_TRANS_MODE_BLOCKING,
    };
    if (it->alpha < 255) {
        srm.alpha_update_mode = PPA_ALPHA_SCALE;
        srm.alpha_scale_ratio = it->alpha / 256.0f;
    }
    const bool a8 = img->a8 != NULL;
    if (a8 && (rotation != 270 || real.w != img->w || real.h != img->h || it->mirror)) {
        failures++;  // an a8 image is in the panel's order at 270 degrees, at scale 1 only
        return;
    }
    if (!a8 && ppa_do_scale_rotate_mirror(srm_client, &srm) != ESP_OK) {
        failures++;
        return;
    }
    ppa_blend_oper_config_t blend = {
        .in_bg =
            {
                .buffer         = panel,
                .pic_w          = pw,
                .pic_h          = ph,
                .block_w        = bw,
                .block_h        = bh,
                .block_offset_x = px,
                .block_offset_y = py,
                .blend_cm       = PPA_BLEND_COLOR_MODE_RGB565,
            },
        .in_fg =
            {
                .buffer   = scratch,
                .pic_w    = bw,
                .pic_h    = bh,
                .block_w  = bw,
                .block_h  = bh,
                .blend_cm = PPA_BLEND_COLOR_MODE_ARGB8888,
            },
        .out =
            {
                .buffer         = panel,
                .buffer_size    = (pw * ph * 2 + 127) & ~127u,
                .pic_w          = pw,
                .pic_h          = ph,
                .block_offset_x = px,
                .block_offset_y = py,
                .blend_cm       = PPA_BLEND_COLOR_MODE_RGB565,
            },
        .mode = PPA_TRANS_MODE_BLOCKING,
    };
    if (a8) {  // straight from the image: already turned
        blend.in_fg.buffer    = img->a8;
        blend.in_fg.pic_w     = img->h;
        blend.in_fg.pic_h     = img->w;
        blend.in_fg.blend_cm  = PPA_BLEND_COLOR_MODE_A8;
        blend.fg_fix_rgb_val  = (color_pixel_rgb888_data_t){
             .r = (it->rgb >> 16) & 255, .g = (it->rgb >> 8) & 255, .b = it->rgb & 255};
        if (it->alpha < 255) {
            blend.fg_alpha_update_mode = PPA_ALPHA_SCALE;
            blend.fg_alpha_scale_ratio = it->alpha / 256.0f;
        }
    }
    if (ppa_do_blend(blend_client, &blend) != ESP_OK) {
        failures++;
        return;
    }
    items_drawn++;
}

void ppa_overlay_draw(const uint16_t* picture, uint16_t* panel, size_t pw, size_t ph, int rotation, void* ctx) {
    (void)ctx;
    const int64_t t0 = esp_timer_get_time();
    for (int i = 0; i < PPA_OVERLAY_SLOTS; i++) {
        if (owners[i] != picture) continue;
        const ov_frame_t* f = &frames[i];
        for (int k = 0; k < f->count; k++) draw_item(&f->items[k], panel, pw, ph, rotation);
    }
    busy_us += (uint32_t)(esp_timer_get_time() - t0);
}

void ppa_overlay_take_stats(uint32_t* us, uint32_t* items, uint32_t* failed) {
    *us         = busy_us;
    *items      = items_drawn;
    *failed     = failures;
    busy_us     = 0;
    items_drawn = 0;
}

// The story draws its crowded shots smaller (camp_size). tpk_display scales
// every picture by what the first needed, so the linker sends its PPA calls
// here (--wrap, main/CMakeLists.txt) and the picture's own size goes in.
esp_err_t __real_ppa_do_scale_rotate_mirror(ppa_client_handle_t client, const ppa_srm_oper_config_t* config);
esp_err_t __wrap_ppa_do_scale_rotate_mirror(ppa_client_handle_t client, const ppa_srm_oper_config_t* config) {
    int w, h;
    camp_size(config->in.buffer, &w, &h);
    if (client == srm_client || w == DEMO_W) return __real_ppa_do_scale_rotate_mirror(client, config);
    ppa_srm_oper_config_t c = *config;
    c.in.pic_w = c.in.block_w = (uint32_t)w, c.in.pic_h = c.in.block_h = (uint32_t)h;
    c.scale_x *= (float)DEMO_W / (float)w, c.scale_y *= (float)DEMO_H / (float)h;
    return __real_ppa_do_scale_rotate_mirror(client, &c);
}
