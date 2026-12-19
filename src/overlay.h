// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// High resolution over low resolution: the 3D scene is DEMO_W x DEMO_H,
// scaled up to the panel; text, the logo and sprites are drawn over it at
// the panel's own OV_W x OV_H. On the badge the PPA scales, rotates, mirrors
// and blends each item (main/ppa_overlay.c); on the desktop
// overlay_composite() does the same in software.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "text.h"

#define OV_W         800
#define OV_H         480
#define OV_MAX_ITEMS 16

// ARGB8888, 0xAARRGGBB per pixel, rows of w, landscape. Allocate with
// overlay_image_alloc: the PPA reads it as-is. Or alpha only, a byte a pixel
// (a8, argb NULL; overlay_image_alloc_a8), drawn in the item's colour, at
// scale 1, not mirrored. An a8 image is kept column by column, each column
// from the bottom up (byte x * h + (h - 1 - y) is pixel x, y): the Tanmatsu
// panel's own order at its 270 degree turn, so the PPA blends it straight
// onto the panel (its scale-rotate unit takes no GRAY8 on this chip:
// "unsupported color mode"), and a column is one row of bytes to write.
typedef struct {
    uint32_t* argb;
    uint8_t*  a8;
    uint16_t  w, h;
} ov_image_t;

// One picture on the panel: `img` scaled to w x h (at most 16 times, in
// steps of 1/16 on the badge) with its top left at x, y, mirrored left to
// right if `mirror`, its alpha times `alpha` (255: as drawn). The whole of
// it must be on the panel.
typedef struct {
    const ov_image_t* img;
    int16_t           x, y;
    uint16_t          w, h;
    uint8_t           alpha;
    bool              mirror;
    uint32_t          rgb;  // an a8 image's colour, 0xRRGGBB
} ov_item_t;

typedef struct ov_frame_s {
    int       count;
    ov_item_t items[OV_MAX_ITEMS];
} ov_frame_t;

// Adds an item, clipped to the panel by moving it inside; false when full.
bool overlay_add(ov_frame_t* f, const ov_image_t* img, int x, int y, int w, int h, int alpha, bool mirror);
// The same for an a8 image, in colour rgb (0xRRGGBB).
bool overlay_add_a8(ov_frame_t* f, const ov_image_t* img, int x, int y, int w, int h, int alpha, uint32_t rgb);

// The size the PPA gives `n` pixels scaled by `scale` (steps of 1/16).
int overlay_scaled(int n, float scale);

ov_image_t* overlay_image_alloc(int w, int h);
ov_image_t* overlay_image_alloc_a8(int w, int h);
// `s` as alpha only (no shadow: draw it twice, offset, in two colours).
ov_image_t* overlay_text_a8(const text_font_t* font, const char* s);
// The same, made smaller when it is wider than `most` (the PPA turns an a8
// picture only as it is)
ov_image_t* overlay_text_a8_fit(const text_font_t* font, const char* s, int most);
void        overlay_image_free(ov_image_t* img);
// "OV32" blob from tools/img2ov.py; NULL when it is not one.
ov_image_t* overlay_image_load(const uint8_t* blob, uint32_t size);
// `s` in `colour` (0xRRGGBB) with a dark shadow `shadow` pixels down right.
ov_image_t* overlay_text(const text_font_t* font, const char* s, uint32_t colour, int shadow);

// Software path: `scene` (DEMO_W x DEMO_H) scaled to OV_W x OV_H into `out`,
// then the items over it. scene NULL: over what `out` has.
void overlay_composite(const uint16_t* scene, const ov_frame_t* f, uint16_t* out);

// The platform hands out memory the PPA can read: 128-byte aligned, in
// PSRAM on the badge. NULL: plain malloc.
void overlay_set_alloc(void* (*alloc)(uint32_t bytes));
