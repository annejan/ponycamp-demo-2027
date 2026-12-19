// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// sinf, cosf, expf and powf for pictures: right to about 1 in 5000, in some
// 15 to 30 instructions. The library's are exact, and slow for the large
// angles that a time in seconds makes (t * 17 after two minutes): its long
// division takes over above 200. Include this after math.h.

#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

static inline float fast_turn(float x) {  // the sine of x turns
    x -= (float)(int)(x + (x < 0 ? -0.5f : 0.5f));
    if (x > 0.25f) x = 0.5f - x;
    else if (x < -0.25f) x = -0.5f - x;
    const float z = x * x;
    return x * (6.2831853f - z * (41.341702f - z * (81.605249f - z * 74.5f)));
}
static inline float fast_sin(float x) {
    return fast_turn(x * 0.15915494f);
}
static inline float fast_cos(float x) {
    return fast_turn(x * 0.15915494f + 0.25f);
}
static inline float fast_exp2(float x) {
    if (x < -120) return 0;
    if (x > 120) x = 120;
    const int   i = (int)x - (x < 0);
    const float f = x - (float)i, p = 1 + f * (0.6931472f + f * (0.2401600f + f * (0.0558263f + f * 0.0108660f)));
    const int32_t b = (i + 127) << 23;
    float         s;
    memcpy(&s, &b, 4);
    return p * s;
}
static inline float fast_exp(float x) {
    return fast_exp2(x * 1.4426950f);
}
static inline float fast_pow(float x, float y) {  // x >= 0
    if (x <= 0) return 0;
    int32_t b;
    memcpy(&b, &x, 4);
    const int     e = (b >> 23) - 127;
    const int32_t m = (b & 0x7FFFFF) | 0x3F800000;
    float         f;
    memcpy(&f, &m, 4);
    const float s = (f - 1.41421356f) / (f + 1.41421356f), z = s * s;
    return fast_exp2(y * ((float)e + 0.5f + s * (2.8853901f + z * (0.9617967f + z * 0.5990f))));
}
#define sinf fast_sin
#define cosf fast_cos
#define expf fast_exp
#define powf fast_pow
