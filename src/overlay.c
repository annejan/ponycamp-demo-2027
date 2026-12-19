// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT

#include "overlay.h"

#include <stdlib.h>
#include <string.h>

#include "demo.h"

static void* (*alloc_fn)(uint32_t bytes);

void overlay_set_alloc(void* (*alloc)(uint32_t bytes)) {
    alloc_fn = alloc;
}

int overlay_scaled(int n, float scale) {
    // As esp_driver_ppa ppa_srm.c: whole part, then 4 bits of fraction
    const int whole = (int)scale;
    const int frag  = (int)(scale * 16) & 15;
    return whole * n + frag * n / 16;
}

bool overlay_add(ov_frame_t* f, const ov_image_t* img, int x, int y, int w, int h, int alpha, bool mirror) {
    if (img == NULL || f->count >= OV_MAX_ITEMS || alpha <= 0 || w < 2 || h < 2) return false;
    if (w > OV_W) w = OV_W;
    if (h > OV_H) h = OV_H;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x + w > OV_W) x = OV_W - w;
    if (y + h > OV_H) y = OV_H - h;
    ov_item_t* it = &f->items[f->count++];
    it->img       = img;
    it->x         = (int16_t)x;
    it->y         = (int16_t)y;
    it->w         = (uint16_t)w;
    it->h         = (uint16_t)h;
    it->alpha     = (uint8_t)(alpha > 255 ? 255 : alpha);
    it->mirror    = mirror;
    it->rgb       = 0;
    return true;
}

bool overlay_add_a8(ov_frame_t* f, const ov_image_t* img, int x, int y, int w, int h, int alpha, uint32_t rgb) {
    if (img == NULL || img->a8 == NULL || !overlay_add(f, img, x, y, w, h, alpha, false)) return false;
    f->items[f->count - 1].rgb = rgb & 0xFFFFFF;
    return true;
}

ov_image_t* overlay_image_alloc(int w, int h) {
    ov_image_t* img = calloc(1, sizeof(*img));
    if (img == NULL) return NULL;
    const uint32_t bytes = ((uint32_t)w * (uint32_t)h * 4 + 127) & ~127u;
    img->argb            = alloc_fn != NULL ? alloc_fn(bytes) : malloc(bytes);
    if (img->argb == NULL) {
        free(img);
        return NULL;
    }
    memset(img->argb, 0, bytes);
    img->w = (uint16_t)w;
    img->h = (uint16_t)h;
    return img;
}

ov_image_t* overlay_image_alloc_a8(int w, int h) {
    ov_image_t* img = calloc(1, sizeof(*img));
    if (img == NULL) return NULL;
    const uint32_t bytes = ((uint32_t)w * (uint32_t)h + 127) & ~127u;
    img->a8              = alloc_fn != NULL ? alloc_fn(bytes) : malloc(bytes);
    if (img->a8 == NULL) {
        free(img);
        return NULL;
    }
    memset(img->a8, 0, bytes);
    img->w = (uint16_t)w;
    img->h = (uint16_t)h;
    return img;
}

ov_image_t* overlay_text_a8(const text_font_t* font, const char* s) {
    int w = text_width(font, s) + 4;
    w     = (w + 1) & ~1;
    ov_image_t* img = overlay_image_alloc_a8(w, font->height);
    if (img == NULL) return NULL;
    int x = 2;
    for (; *s; s++) {
        const unsigned c = (unsigned char)*s;
        if (c < 32 || c >= 127) continue;
        const text_glyph_t* g = &font->glyphs[c - 32];
        for (int row = 0; row < font->height; row++) {
            const uint8_t* a = font->alpha + g->offset + row * g->w;
            for (int col = 0; col < g->w; col++) {
                const int px = x + g->xoff + col;
                if (px < 0 || px >= img->w) continue;
                uint8_t* p = &img->a8[px * img->h + (img->h - 1 - row)];
                if (a[col] > *p) *p = a[col];
            }
        }
        x += g->adv;
    }
    return img;
}

void overlay_image_free(ov_image_t* img) {
    if (img == NULL) return;
    free(img->argb);
    free(img->a8);
    free(img);
}

ov_image_t* overlay_text_a8_fit(const text_font_t* font, const char* s, int most) {
    ov_image_t* big = overlay_text_a8(font, s);
    if (big == NULL || big->w <= most) return big;
    const int   w = most & ~1, h = (big->h * w / big->w + 1) & ~1;
    ov_image_t* img = overlay_image_alloc_a8(w, h);
    if (img != NULL) {
        for (int x = 0; x < w; x++) {  // each point the mean of what it covers
            const float x0 = (float)x * big->w / w, x1 = (float)(x + 1) * big->w / w;
            for (int y = 0; y < h; y++) {
                const float y0 = (float)y * big->h / h, y1 = (float)(y + 1) * big->h / h;
                float       sum = 0, area = 0;
                for (int i = (int)x0; i < big->w && i < x1; i++) {
                    const float wx = (i + 1 < x1 ? i + 1 : x1) - (i > x0 ? i : x0);
                    for (int j = (int)y0; j < big->h && j < y1; j++) {
                        const float a = wx * ((j + 1 < y1 ? j + 1 : y1) - (j > y0 ? j : y0));
                        sum += a * big->a8[i * big->h + j], area += a;
                    }
                }
                img->a8[x * h + y] = (uint8_t)(area > 0 ? sum / area + 0.5f : 0);
            }
        }
    }
    overlay_image_free(big);
    return img;
}

static uint32_t u32le(const uint8_t* p) {
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

ov_image_t* overlay_image_load(const uint8_t* blob, uint32_t size) {
    if (blob == NULL || size < 12 || memcmp(blob, "OV32", 4) != 0) return NULL;
    const uint32_t w = u32le(blob + 4), h = u32le(blob + 8);
    if (w == 0 || h == 0 || w > OV_W || h > OV_H || size < 12 + w * h * 4) return NULL;
    ov_image_t* img = overlay_image_alloc((int)w, (int)h);
    if (img == NULL) return NULL;
    for (uint32_t i = 0; i < w * h; i++) img->argb[i] = u32le(blob + 12 + i * 4);
    return img;
}

// "Over" of one pixel: a 0..255
static inline uint32_t over(uint32_t dst, uint32_t rgb, uint32_t a) {
    const uint32_t da = dst >> 24;
    const uint32_t oa = a + da * (255 - a) / 255;
    if (oa == 0) return 0;
    uint32_t out = oa << 24;
    for (int sh = 0; sh <= 16; sh += 8) {
        const uint32_t s = (rgb >> sh) & 255, d = (dst >> sh) & 255;
        out |= ((s * a + d * da * (255 - a) / 255) / oa) << sh;
    }
    return out;
}

static void glyphs(ov_image_t* img, const text_font_t* font, const char* s, int x, int y, uint32_t rgb) {
    for (; *s; s++) {
        const unsigned c = (unsigned char)*s;
        if (c < 32 || c >= 127) continue;
        const text_glyph_t* g = &font->glyphs[c - 32];
        for (int row = 0; row < font->height; row++) {
            const int py = y + row;
            if (py < 0 || py >= img->h) continue;
            const uint8_t* a = font->alpha + g->offset + row * g->w;
            for (int col = 0; col < g->w; col++) {
                const int px = x + g->xoff + col;
                if (px < 0 || px >= img->w || a[col] == 0) continue;
                uint32_t* p = &img->argb[py * img->w + px];
                *p          = over(*p, rgb, a[col]);
            }
        }
        x += g->adv;
    }
}

ov_image_t* overlay_text(const text_font_t* font, const char* s, uint32_t colour, int shadow) {
    int w = text_width(font, s) + shadow + 4;
    w     = (w + 1) & ~1;
    ov_image_t* img = overlay_image_alloc(w, font->height + shadow);
    if (img == NULL) return NULL;
    if (shadow > 0) glyphs(img, font, s, 2 + shadow, shadow, 0x140804);
    glyphs(img, font, s, 2, 0, colour & 0xFFFFFF);
    return img;
}

static inline uint16_t blend565(uint16_t d, uint32_t argb, uint32_t a) {  // a 0..255
    const uint32_t r = (argb >> 16) & 255, g = (argb >> 8) & 255, b = argb & 255;
    uint32_t       dr = (d >> 11) << 3, dg = ((d >> 5) & 63) << 2, db = (d & 31) << 3;
    dr += ((int32_t)r - (int32_t)dr) * (int32_t)a / 255;
    dg += ((int32_t)g - (int32_t)dg) * (int32_t)a / 255;
    db += ((int32_t)b - (int32_t)db) * (int32_t)a / 255;
    return (uint16_t)((dr >> 3) << 11 | (dg >> 2) << 5 | (db >> 3));
}

void overlay_composite(const uint16_t* scene, const ov_frame_t* f, uint16_t* out) {
    for (int y = 0; scene != NULL && y < OV_H; y++) {
        const uint16_t* src = scene + (y * DEMO_H / OV_H) * DEMO_W;
        uint16_t*       dst = out + y * OV_W;
        for (int x = 0; x < OV_W; x++) dst[x] = src[x * DEMO_W / OV_W];
    }
    for (int i = 0; f != NULL && i < f->count; i++) {
        const ov_item_t*  it  = &f->items[i];
        const ov_image_t* img = it->img;
        if (img->a8 != NULL) {
            for (int y = 0; y < it->h; y++) {
                const int sy  = img->h - 1 - y * img->h / it->h;
                uint16_t* dst = out + (it->y + y) * OV_W + it->x;
                for (int x = 0; x < it->w; x++) {
                    const uint32_t a = img->a8[(x * img->w / it->w) * img->h + sy] * it->alpha / 255;
                    if (a) dst[x] = blend565(dst[x], it->rgb, a);
                }
            }
            continue;
        }
        for (int y = 0; y < it->h; y++) {
            const uint32_t* row = img->argb + (y * img->h / it->h) * img->w;
            uint16_t*       dst = out + (it->y + y) * OV_W + it->x;
            for (int x = 0; x < it->w; x++) {
                int sx = x * img->w / it->w;
                if (it->mirror) sx = img->w - 1 - sx;
                const uint32_t p = row[sx];
                const uint32_t a = (p >> 24) * it->alpha / 255;
                if (a) dst[x] = blend565(dst[x], p, a);
            }
        }
    }
}
