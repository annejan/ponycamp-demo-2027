// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// Where each core's time goes. meter_lap(x) books what went by since the
// last lap on this core under x. With meter_deep set it also books
// instructions and what the caches had to fetch (ESP32-P4 only).

#pragma once

#include <stdint.h>

enum {
    M_NONE,  // not counted
    M_SCENE, M_FLAME, M_LIGHTS, M_CREW, M_GRASS,  // src/camp.c, core 0
    M_SORT, M_BONES, M_SHADOWS, M_VERTS, M_TRIS, M_SETVERTS, M_SETTRIS, M_CARDS, M_BINS,
    M_CLEAR, M_SHADE, M_BAKED, M_GROUND, M_CUTOUT, M_TUFT, M_WATER, M_SKY, M_ACTOR, M_LIGHT, M_AFTER, M_SPARKS, M_COPY, M_MIRROR,
    M_COUNT
};
typedef struct {
    uint64_t cycles, instructions, l1, l2, code;  // lines from L2, from PSRAM, of code from flash
} meter_t;

extern int           meter_deep;
extern const char*   meter_name[M_COUNT];
void                 meter_start(void);  // once
void                 meter_reset(void);
void                 meter_lap(int what);
const meter_t*       meter_of(int core, int what);
uint32_t             meter_us(uint64_t cycles);
