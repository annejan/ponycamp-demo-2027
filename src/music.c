// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT

#include "music.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RING_BLOCKS 16
#define MAX_BLOCK   4096

static struct {
    FILE*    f;
    char     error[64];
    uint16_t format, channels, block_align;
    uint32_t rate, out_rate;
    uint32_t data_start, data_len, read_pos;
    int      samples_per_block;  // per channel
    uint8_t* ring;               // RING_BLOCKS x block_align
    volatile uint32_t head, tail;  // blocks written, blocks taken
    int16_t* pcm;                // one decoded block, interleaved
    int      pcm_n, pcm_i;       // frames in it, the frame being played
    int16_t  prev[2];            // the frame before pcm[pcm_i]
    uint32_t frac, step;         // 16.16 between prev and pcm[pcm_i]
    uint64_t frames_out;
    // where each block in the ring belongs: its place in the file, the first
    // and last frame of it to play, and after which music_go() it was read
    struct {
        uint32_t block, from, to, go;
        bool     jump;  // not the one after the last
    } slot[RING_BLOCKS];
    volatile uint32_t go_ms, loop_a, loop_b, gone;  // music_go(); loop_a and _b in frames of the file
    uint32_t          read_go, play_go;
    uint32_t underruns;
    bool     open;
} m;

const char* music_error(void) {
    return m.error;
}

static uint32_t le32(const uint8_t* p) {
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint16_t le16(const uint8_t* p) {
    return (uint16_t)(p[0] | p[1] << 8);
}

bool music_open(const char* path, uint32_t out_rate) {
    memset(&m, 0, sizeof(m));
    m.f = fopen(path, "rb");
    if (m.f == NULL) {
        snprintf(m.error, sizeof(m.error), "no %s", path);
        return false;
    }
    uint8_t h[12];
    if (fread(h, 1, 12, m.f) != 12 || memcmp(h, "RIFF", 4) != 0 || memcmp(h + 8, "WAVE", 4) != 0) {
        snprintf(m.error, sizeof(m.error), "not a WAV file");
        goto fail;
    }
    for (;;) {
        uint8_t c[8];
        if (fread(c, 1, 8, m.f) != 8) {
            snprintf(m.error, sizeof(m.error), "no data chunk");
            goto fail;
        }
        const uint32_t size = le32(c + 4);
        if (memcmp(c, "fmt ", 4) == 0) {
            uint8_t f[20] = {0};
            const uint32_t n = size < sizeof(f) ? size : sizeof(f);
            if (fread(f, 1, n, m.f) != n) goto fail;
            fseek(m.f, (long)(size - n + (size & 1)), SEEK_CUR);
            m.format      = le16(f);
            m.channels    = le16(f + 2);
            m.rate        = le32(f + 4);
            m.block_align = le16(f + 12);
            const uint16_t bits = le16(f + 14);
            if (m.format == 17 && bits == 4) {
                m.samples_per_block = n >= 20 ? le16(f + 18) : (m.block_align - 4 * m.channels) * 2 / m.channels + 1;
            } else if (m.format == 1 && bits == 16) {
                m.block_align       = (uint16_t)(512 * m.channels * 2);  // our own blocks of 512 frames
                m.samples_per_block = 512;
            } else {
                snprintf(m.error, sizeof(m.error), "format %u, %u bits: not IMA ADPCM or PCM16", m.format, bits);
                goto fail;
            }
        } else if (memcmp(c, "data", 4) == 0) {
            m.data_start = (uint32_t)ftell(m.f);
            m.data_len   = size;
            break;
        } else {
            fseek(m.f, (long)(size + (size & 1)), SEEK_CUR);
        }
    }
    if (m.channels < 1 || m.channels > 2 || m.block_align == 0 || m.block_align > MAX_BLOCK || m.rate == 0) {
        snprintf(m.error, sizeof(m.error), "%u channels, blocks of %u", m.channels, m.block_align);
        goto fail;
    }
    m.data_len -= m.data_len % m.block_align;
    m.ring = malloc((size_t)RING_BLOCKS * m.block_align);
    m.pcm  = malloc((size_t)m.samples_per_block * m.channels * sizeof(int16_t));
    if (m.ring == NULL || m.pcm == NULL || m.data_len == 0) {
        snprintf(m.error, sizeof(m.error), "no memory or no data");
        goto fail;
    }
    m.out_rate = out_rate;
    m.step     = (uint32_t)(((uint64_t)m.rate << 16) / out_rate);
    m.open     = true;
    return true;
fail:
    fclose(m.f);
    m.f = NULL;
    return false;
}

bool music_playing(void) {
    return m.open;
}

bool music_pump(void) {
    if (!m.open) return false;
    if (m.head - __atomic_load_n(&m.tail, __ATOMIC_ACQUIRE) >= RING_BLOCKS) return false;
    const uint32_t go = __atomic_load_n(&m.gone, __ATOMIC_ACQUIRE), spb = (uint32_t)m.samples_per_block;
    uint32_t       from = 0, to = spb;
    bool           jump = false;
    if (go != m.read_go) {  // music_go()
        const uint32_t at = (uint32_t)((uint64_t)m.go_ms * m.rate / 1000);
        m.read_go = go, m.read_pos = at / spb * m.block_align, from = at % spb, jump = true;
        if (m.read_pos >= m.data_len) m.read_pos = 0, from = 0;
        fseek(m.f, (long)(m.data_start + m.read_pos), SEEK_SET);
    } else if (m.loop_b != 0 && m.read_pos / m.block_align * spb >= m.loop_b) {
        m.read_pos = m.loop_a / spb * m.block_align, from = m.loop_a % spb, jump = true;
        fseek(m.f, (long)(m.data_start + m.read_pos), SEEK_SET);
    } else if (m.read_pos >= m.data_len) {  // loop
        m.read_pos = 0;
        fseek(m.f, (long)m.data_start, SEEK_SET);
    }
    const uint32_t block = m.read_pos / m.block_align, slot = m.head % RING_BLOCKS;
    if (m.loop_b != 0 && (block + 1) * spb > m.loop_b) to = m.loop_b - block * spb;
    m.slot[slot].block = block, m.slot[slot].from = from, m.slot[slot].to = to, m.slot[slot].go = go, m.slot[slot].jump = jump;
    uint8_t* dst = m.ring + (size_t)(m.head % RING_BLOCKS) * m.block_align;
    size_t   n   = fread(dst, 1, m.block_align, m.f);
    if (n < m.block_align) memset(dst + n, 0, m.block_align - n);
    m.read_pos += m.block_align;
    __atomic_store_n(&m.head, m.head + 1, __ATOMIC_RELEASE);
    return true;
}

static const int16_t ima_step[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,
    31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,
    130,   143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,   494,
    544,   598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
    2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,
    9493,  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
static const int8_t ima_index[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

static inline int16_t ima_nibble(int* pred, int* index, int nib) {
    // The exact form, as ffmpeg's encoder and decoder use it (the shift-add
    // form of the IMA reference rounds differently and drifts from it)
    const int diff = ((2 * (nib & 7) + 1) * ima_step[*index]) >> 3;
    *pred += (nib & 8) ? -diff : diff;
    if (*pred > 32767) *pred = 32767;
    if (*pred < -32768) *pred = -32768;
    *index += ima_index[nib];
    if (*index < 0) *index = 0;
    if (*index > 88) *index = 88;
    return (int16_t)*pred;
}

// The next block from the ring into m.pcm; false when the reader is behind.
// `done`: the frames of this call so far, not in frames_out yet
static bool next_block(int done) {
    // what was read before the last music_go() is not played
    const uint32_t go = __atomic_load_n(&m.gone, __ATOMIC_ACQUIRE);
    while (__atomic_load_n(&m.head, __ATOMIC_ACQUIRE) != m.tail && m.slot[m.tail % RING_BLOCKS].go != go) __atomic_store_n(&m.tail, m.tail + 1, __ATOMIC_RELEASE);
    if (__atomic_load_n(&m.head, __ATOMIC_ACQUIRE) == m.tail) return false;
    const uint8_t* b  = m.ring + (size_t)(m.tail % RING_BLOCKS) * m.block_align;
    const int      ch = m.channels;
    if (m.format == 1) {
        memcpy(m.pcm, b, (size_t)m.samples_per_block * ch * 2);
    } else {
        int pred[2], index[2];
        for (int c = 0; c < ch; c++) {
            pred[c]          = (int16_t)le16(b + 4 * c);
            index[c]         = b[4 * c + 2] > 88 ? 88 : b[4 * c + 2];
            m.pcm[c]         = (int16_t)pred[c];
        }
        const uint8_t* d = b + 4 * ch;
        if (ch == 1) {
            for (int i = 1; i < m.samples_per_block; i += 2, d++) {
                m.pcm[i] = ima_nibble(&pred[0], &index[0], *d & 15);
                if (i + 1 < m.samples_per_block) m.pcm[i + 1] = ima_nibble(&pred[0], &index[0], *d >> 4);
            }
        } else {
            // 4 bytes (8 samples) of the left, then 4 of the right
            for (int i = 1; i < m.samples_per_block; i += 8) {
                for (int c = 0; c < 2; c++, d += 4) {
                    for (int k = 0; k < 8 && i + k < m.samples_per_block; k++) {
                        m.pcm[(i + k) * 2 + c] = ima_nibble(&pred[c], &index[c], (d[k / 2] >> ((k & 1) * 4)) & 15);
                    }
                }
            }
        }
    }
    const uint32_t slot = m.tail % RING_BLOCKS, from = m.slot[slot].from;
    m.pcm_n = (int)m.slot[slot].to;
    m.pcm_i = (int)from;
    if (m.slot[slot].jump) {
        m.frames_out = ((uint64_t)m.slot[slot].block * (uint64_t)m.samples_per_block + from) * m.out_rate / m.rate - (uint64_t)done;
        __atomic_store_n(&m.play_go, go, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&m.tail, m.tail + 1, __ATOMIC_RELEASE);
    return true;
}

void music_fill(int16_t* out, int frames) {
    if (!m.open) {
        memset(out, 0, (size_t)frames * 4);
        return;
    }
    const int ch = m.channels;
    if (m.play_go != m.gone) m.pcm_i = m.pcm_n;  // music_go(): not a frame more of this
    for (int i = 0; i < frames; i++) {
        while (m.frac >= 65536) {
            m.frac -= 65536;
            if (m.pcm_i < m.pcm_n) {
                m.prev[0] = m.pcm[m.pcm_i * ch];
                m.prev[1] = m.pcm[m.pcm_i * ch + ch - 1];
                m.pcm_i++;
            }
        }
        if (m.pcm_i >= m.pcm_n && !next_block(i)) {
            if (m.play_go == m.gone) m.underruns++;  // after music_go() the card takes a moment
            memset(out + i * 2, 0, (size_t)(frames - i) * 4);
            m.frames_out += (uint64_t)(frames - i);
            return;
        }
        const int16_t* s = m.pcm + m.pcm_i * ch;
        const int32_t  f = (int32_t)m.frac;
        out[i * 2]       = (int16_t)(m.prev[0] + (((s[0] - m.prev[0]) * f) >> 16));
        out[i * 2 + 1]   = (int16_t)(m.prev[1] + (((s[ch - 1] - m.prev[1]) * f) >> 16));
        m.frac += m.step;
    }
    m.frames_out += (uint64_t)frames;
}

void music_go(uint32_t ms, uint32_t from, uint32_t to) {
    if (!m.open) return;
    m.loop_a = (uint32_t)((uint64_t)from * m.rate / 1000), m.loop_b = (uint32_t)((uint64_t)to * m.rate / 1000);
    m.go_ms  = ms;
    __atomic_store_n(&m.gone, m.gone + 1, __ATOMIC_RELEASE);
}

uint32_t music_ms(void) {
    if (__atomic_load_n(&m.play_go, __ATOMIC_ACQUIRE) != m.gone) return m.go_ms;  // on its way there
    return m.out_rate ? (uint32_t)(m.frames_out * 1000 / m.out_rate) : 0;
}

uint32_t music_underruns(void) {
    return m.underruns;
}

uint32_t music_length_ms(void) {
    if (!m.open || m.rate == 0) return 0;
    const uint64_t frames = (uint64_t)(m.data_len / m.block_align) * (uint64_t)m.samples_per_block;
    return (uint32_t)(frames * 1000 / m.rate);
}
