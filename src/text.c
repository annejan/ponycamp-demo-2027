// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// Bitmap text. The glyphs are Rye (Sorkin Type Co, SIL Open Font License
// 1.1, LICENSES/OFL-1.1.txt), rendered by tools/font2c.py.

#include "text.h"

#include "demo.h"
#include "font_big.h"
#include "font_big_hi.h"
#include "font_small.h"
#include "font_small_hi.h"

const text_font_t font_big   = {font_big_data_alpha, font_big_data_glyphs, FONT_BIG_DATA_HEIGHT,
                                FONT_BIG_DATA_ASCENT};
const text_font_t font_small = {font_small_data_alpha, font_small_data_glyphs, FONT_SMALL_DATA_HEIGHT,
                                FONT_SMALL_DATA_ASCENT};

const text_font_t font_big_hi   = {font_big_hi_data_alpha, font_big_hi_data_glyphs, FONT_BIG_HI_DATA_HEIGHT,
                                   FONT_BIG_HI_DATA_ASCENT};
const text_font_t font_small_hi = {font_small_hi_data_alpha, font_small_hi_data_glyphs,
                                   FONT_SMALL_HI_DATA_HEIGHT, FONT_SMALL_HI_DATA_ASCENT};

// A small sine table: 64 steps, -64..64
static const int8_t wave_table[64] = {
    0,   6,   12,  19,  24,  30,  36,  41,  45,  49,  53,  56,  59,  61,  63,  64,  64,  64,  63,  61,  59, 56,
    53,  49,  45,  41,  36,  30,  24,  19,  12,  6,   0,   -6,  -12, -19, -24, -30, -36, -41, -45, -49, -53, -56,
    -59, -61, -63, -64, -64, -64, -63, -61, -59, -56, -53, -49, -45, -41, -36, -30, -24, -19, -12, -6,
};

int text_width(const text_font_t* font, const char* s) {
    int w = 0;
    for (; *s; s++) {
        const unsigned c = (unsigned char)*s;
        if (c >= 32 && c < 127) w += font->glyphs[c - 32].adv;
    }
    return w;
}

static inline uint16_t blend(uint16_t dst, uint16_t src, unsigned a) {  // a: 0..32
    const unsigned d = (dst | (unsigned)dst << 16) & 0x07E0F81F;
    const unsigned s = (src | (unsigned)src << 16) & 0x07E0F81F;
    const unsigned r = (d + (((s - d) * a) >> 5)) & 0x07E0F81F;
    return (uint16_t)(r | r >> 16);
}

static void draw(uint16_t* fb, int fw, int fh, const text_font_t* font, const char* s, int x, int y,
                 uint16_t colour, int opacity, int wave, uint32_t t_ms) {
    if (opacity <= 0) return;
    if (opacity > 256) opacity = 256;
    int i = 0;
    for (; *s; s++, i++) {
        const unsigned c = (unsigned char)*s;
        if (c < 32 || c >= 127) continue;
        const text_glyph_t* g  = &font->glyphs[c - 32];
        int                 gy = y;
        if (wave > 0) gy += wave * wave_table[(t_ms / 16 + i * 6) & 63] / 64;
        const int gx = x + g->xoff;
        for (int row = 0; row < font->height; row++) {
            const int py = gy + row;
            if (py < 0 || py >= fh) continue;
            const uint8_t* a   = font->alpha + g->offset + row * g->w;
            uint16_t*      out = fb + py * fw;
            for (int col = 0; col < g->w; col++) {
                const int px = gx + col;
                if (px < 0 || px >= fw || a[col] == 0) continue;
                const unsigned al = ((unsigned)a[col] * (unsigned)opacity) >> 11;  // 0..32
                out[px]           = blend(out[px], colour, al);
            }
        }
        x += g->adv;
    }
}

void text_draw(uint16_t* fb, const text_font_t* font, const char* s, int x, int y, uint16_t colour,
               int opacity, int wave, uint32_t t_ms) {
    draw(fb, DEMO_W, DEMO_H, font, s, x, y, colour, opacity, wave, t_ms);
}

void text_draw_into(uint16_t* buf, int w, int h, const text_font_t* font, const char* s, int x, int y,
                    uint16_t colour, int opacity) {
    draw(buf, w, h, font, s, x, y, colour, opacity, 0, 0);
}

void text_draw_centred(uint16_t* fb, const text_font_t* font, const char* s, int x, int y, uint16_t colour,
                       int opacity, int wave, uint32_t t_ms) {
    const int left = x - text_width(font, s) / 2;
    text_draw(fb, font, s, left + 2, y + 2, 0x0000, opacity * 3 / 4, wave, t_ms);
    text_draw(fb, font, s, left, y, colour, opacity, wave, t_ms);
}
