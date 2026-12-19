// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
#include "meter.h"

#include <string.h>

int         meter_deep;
const char* meter_name[M_COUNT] = {"-", "scene", "flame", "lights", "crew", "grass", "sort", "bones", "shadows", "actor vertices", "actor triangles",
                                   "set vertices", "set triangles", "tufts", "bins", "clear", "shade", "draw props", "draw ground", "draw cutouts",
                                   "draw tufts", "draw water", "draw sky", "draw actors", "light", "after", "sparks", "copy", "mirror"};
static meter_t book[2][M_COUNT];
static meter_t last[2];

const meter_t* meter_of(int core, int what) {
    return &book[core & 1][what];
}
void meter_reset(void) {
    memset(book, 0, sizeof(book));
}

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include "esp_cpu.h"
#include "riscv/csr.h"
#include "soc/cache_reg.h"
#include "soc/soc.h"

void meter_start(void) {
    REG_WRITE(CACHE_L1_CACHE_ACS_CNT_CTRL_REG, 0xFF);
    REG_WRITE(CACHE_L2_CACHE_ACS_CNT_CTRL_REG, 0xFFFF);
}
uint32_t meter_us(uint64_t cycles) {
    return (uint32_t)(cycles / CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ);
}
IRAM_ATTR void meter_lap(int what) {
    const int      c   = esp_cpu_get_core_id();
    const uint32_t now = RV_READ_CSR(mcycle);
    meter_t*       b   = &book[c][what];
    meter_t*       l   = &last[c];
    b->cycles += (uint32_t)(now - (uint32_t)l->cycles);
    l->cycles = now;
    if (!meter_deep) return;
    const uint32_t i = RV_READ_CSR(minstret), l1 = REG_READ(c ? CACHE_L1_DBUS1_ACS_NXTLVL_RD_CNT_REG : CACHE_L1_DBUS0_ACS_NXTLVL_RD_CNT_REG);
    const uint32_t l2 = REG_READ(c ? CACHE_L2_DBUS1_ACS_NXTLVL_RD_CNT_REG : CACHE_L2_DBUS0_ACS_NXTLVL_RD_CNT_REG);
    const uint32_t co = REG_READ(c ? CACHE_L2_IBUS1_ACS_NXTLVL_RD_CNT_REG : CACHE_L2_IBUS0_ACS_NXTLVL_RD_CNT_REG);
    b->instructions += i - (uint32_t)l->instructions, b->l1 += l1 - (uint32_t)l->l1, b->l2 += l2 - (uint32_t)l->l2, b->code += co - (uint32_t)l->code;
    l->instructions = i, l->l1 = l1, l->l2 = l2, l->code = co;
    l->cycles = RV_READ_CSR(mcycle);  // the reading itself is not counted
}
#else
#include <time.h>
static _Thread_local int worker = -1;
static int threads;
void meter_start(void) {
}
uint32_t meter_us(uint64_t cycles) {  // here nanoseconds
    return (uint32_t)(cycles / 1000);
}
void meter_lap(int what) {
    if (worker < 0) worker = __atomic_fetch_add(&threads, 1, __ATOMIC_RELAXED) & 1;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    const uint64_t now = (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
    book[worker][what].cycles += now - last[worker].cycles;
    last[worker].cycles = now;
}
#endif
