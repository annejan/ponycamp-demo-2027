// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// Anti-aliased bitmap text on the RGB565 picture (fonts from tools/font2c.py).

#pragma once

#include <stdint.h>

typedef struct {
    uint32_t offset;  // into the font's alpha bytes
    uint8_t  w;
    int8_t   xoff;
    uint8_t  adv;
} text_glyph_t;

typedef struct {
    const uint8_t*      alpha;
    const text_glyph_t* glyphs;  // characters 32 to 126
    int                 height, ascent;
} text_font_t;

extern const text_font_t font_big, font_small;  // for the 400x240 scene
extern const text_font_t font_big_hi, font_small_hi;  // for the 800x480 overlay

int text_width(const text_font_t* font, const char* s);
// Draws `s` with its top left at x, y; `opacity` 0..256 scales the alpha.
// `wave` > 0 bobs each letter by up to that many pixels, phase from `t_ms`.
void text_draw(uint16_t* fb, const text_font_t* font, const char* s, int x, int y, uint16_t colour,
               int opacity, int wave, uint32_t t_ms);
// Into any RGB565 buffer of w x h (stride w), no wave.
void text_draw_into(uint16_t* buf, int w, int h, const text_font_t* font, const char* s, int x, int y,
                    uint16_t colour, int opacity);
// The same, centred on x, with a dark drop shadow.
void text_draw_centred(uint16_t* fb, const text_font_t* font, const char* s, int x, int y, uint16_t colour,
                       int opacity, int wave, uint32_t t_ms);
