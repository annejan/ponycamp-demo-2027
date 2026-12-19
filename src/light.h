// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// A tile's light, all at once: 32-bit pixels that hold a texel with both its
// pictures, night and fire, become RGB565. With the ESP32-P4's vector
// instructions (PIE) 8 pixels at a time, and the same in C: the desktop draws
// with that one, and light_test() compares the two on the badge.
//
// A pixel is a texel of the set (see NIGHT and FIRE in stage.c), or has its
// light already: LIT, with RGB565 in the upper half. No texel has bit 10.

#pragma once

#include <stdint.h>

#define LIT 0x0400u

typedef uint32_t __attribute__((may_alias)) raw_t;
typedef uint16_t __attribute__((may_alias)) out_t;

// What a row of the 4x4 pattern needs, in the order the assembly reads it;
// some of it twice, so that it only ever reads on
#define LIGHT_ROWS 21
typedef struct {
    uint16_t v[LIGHT_ROWS][8];
    uint8_t  ka[4], kb[4], d[4];  // for the C version
} __attribute__((aligned(16))) light_row_t;

// Night times ka, fire times kb (sixteenths, together at most 31), and the
// dither d (0 to 15; twice that for green), for the columns x & 3
static inline void light_row(light_row_t* r, const uint8_t ka[4], const uint8_t kb[4], const uint8_t d[4]) {
    for (int i = 0; i < 8; i++) {
        const unsigned a = ka[i & 3], b = kb[i & 3], e = d[i & 3];
        const unsigned v[LIGHT_ROWS] = {
            0x1F, a * 32, 0x3E0, b, e, 511,                // blue
            0xF800, a, 0x1F, b * 2048, e * 64, 511 * 64,   // the fire's green, red
            0x7E0, a * 32, e * 64, 1023 * 32,              // green
            0x1F0, 0x7E00, 2, 0xF800, LIT};                // together
        for (int j = 0; j < LIGHT_ROWS; j++) r->v[j][i] = (uint16_t)v[j];
        r->ka[i & 3] = (uint8_t)a, r->kb[i & 3] = (uint8_t)b, r->d[i & 3] = (uint8_t)e;
    }
}

// n pixels, a multiple of 8, aligned to 16 bytes; `to` may be `from`
static inline void light_c(out_t* to, const raw_t* from, int n, const light_row_t* r) {
    for (int x = 0; x < n; x++) {
        const uint32_t p = from[x];
        if ((p & 0xFFFF) == LIT) {
            to[x] = (uint16_t)(p >> 16);
            continue;
        }
        const uint32_t ka = r->ka[x & 3], kb = r->kb[x & 3], d = r->d[x & 3];
        uint32_t       blue = (p & 31) * ka + (p >> 5 & 31) * kb + d, red = (p >> 11 & 31) * ka + (p >> 16 & 31) * kb + d;
        uint32_t       green = (p >> 21 & 63) * ka + (p >> 27 & 31) * 2 * kb + d * 2;
        blue = blue > 511 ? 511 : blue, red = red > 511 ? 511 : red, green = green > 1023 ? 1023 : green;
        to[x] = (uint16_t)(red >> 4 << 11 | green >> 4 << 5 | blue >> 4);
    }
}

#if defined(__riscv) && defined(ESP_PLATFORM)
#define LIGHT_PIE 1
// One block: q0 to q7 belong to no compiler. Addresses in x8 to x15 only.
// All products are shifted down by 5 (SAR); each colour is summed as high in
// its 16 bits as it can be, so that one shift by 4 at the end fits two.
static inline __attribute__((always_inline)) void light_p(out_t* to, const raw_t* from, int n, const light_row_t* r) {
#define K6 "esp.vld.128.ip q6, %[k], 16\n"
#define K7 "esp.vld.128.ip q7, %[k], 16\n"
    const uint16_t* k = r->v[0];
    n >>= 3;
    __asm__ volatile(
        "esp.movx.w.sar %[sar]\n"
        "1:\n"
        "esp.vld.128.ip q0, %[from], 16\n esp.vld.128.ip q1, %[from], 16\n" K6 K7
        "esp.vunzip.16 q0, q1\n"  // q0: blue, the fire's blue, red. q1: the fire's red, green, the fire's green
        // blue
        "esp.andq q2, q0, q6\n" K6 "esp.vmul.u16 q2, q2, q7\n" K7
        "esp.andq q5, q0, q6\n" K6 "esp.vmul.u16 q5, q5, q7\n"
        "esp.vadd.u16 q2, q2, q6\n" K6 "esp.vadd.u16 q2, q2, q5\n"
        // the fire's green, red
        "esp.vmin.u16 q2, q2, q6\n" K6
        "esp.andq q4, q1, q6\n esp.andq q3, q0, q6\n esp.vmul.u16 q4, q4, q7\n" K7 K6 "esp.vmul.u16 q3, q3, q7\n" K7
        "esp.andq q5, q1, q6\n" K6 "esp.vmul.u16 q5, q5, q7\n"
        "esp.vadd.u16 q3, q3, q6\n" K6 "esp.vadd.u16 q3, q3, q5\n"
        // green
        "esp.vmin.u16 q3, q3, q6\n" K6 K7
        "esp.andq q5, q1, q6\n" K6 "esp.vmul.u16 q5, q5, q7\n"
        "esp.vadd.u16 q4, q4, q6\n" K6 "esp.vadd.u16 q4, q4, q5\n esp.vmin.u16 q4, q4, q6\n"
        // together
        K6 "esp.vadd.u16 q3, q3, q3\n esp.andq q2, q2, q6\n" K6 "esp.andq q4, q4, q6\n" K6
        "esp.orq q2, q2, q4\n esp.vmul.u16 q2, q2, q6\n" K6 "esp.andq q3, q3, q6\n" K6
        "esp.orq q2, q2, q3\n"
        // or what was lit before
        "esp.vcmp.eq.u16 q5, q0, q6\n esp.xorq q3, q2, q1\n esp.andq q3, q3, q5\n esp.xorq q2, q2, q3\n"
        "addi %[n], %[n], -1\n addi %[k], %[k], -336\n"
        "esp.vst.128.ip q2, %[to], 16\n"
        "bnez %[n], 1b\n"
        : [to] "+cr"(to), [from] "+cr"(from), [k] "+cr"(k), [n] "+r"(n) : [sar] "cr"(5) : "memory");
#undef K6
#undef K7
}
#endif

#ifdef LIGHT_PIE
#define light_up light_p
#else
#define light_up light_c
#endif
