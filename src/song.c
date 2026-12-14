// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT

#include "song.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char* const kinds[] = {"intro", "riff", "verse", "chorus", "break", "build", "drop", "outro"};

// tools/make_party.py: 128 bpm, 32 bars of exactly 60 s
static const char party_map[] =
    "bpm 128\n"
    "length 60\n"
    "0 intro nokick\n"
    "4 riff\n"
    "8 verse\n"
    "16 break\n"
    "20 drop\n"
    "28 outro\n";

static int kind_of(const char* w) {
    for (int i = 0; i < (int)(sizeof(kinds) / sizeof(kinds[0])); i++)
        if (strcmp(w, kinds[i]) == 0) return i;
    if (strcmp(w, "rap") == 0) return SEC_VERSE;
    return -1;
}

static int parse(song_t* s, const char* text, char* error, int error_size) {
    memset(s, 0, sizeof(*s));
    char line[128];
    int  n = 0;
    for (const char* p = text; *p;) {
        const char* e   = strchr(p, '\n');
        size_t      len = e ? (size_t)(e - p) : strlen(p);
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = 0;
        p += e ? (size_t)(e - p) + 1 : strlen(p);
        n++;
        char* hash = strchr(line, '#');
        if (hash) *hash = 0;
        char  a[32] = "", b[32] = "", c[32] = "";
        const int got = sscanf(line, "%31s %31s %31s", a, b, c);
        if (got <= 0) continue;
        if (strcmp(a, "bpm") == 0 && got >= 2) {
            s->bpm = strtof(b, NULL);
        } else if (strcmp(a, "length") == 0 && got >= 2) {
            s->length_s = strtof(b, NULL);
        } else if (got >= 2 && (a[0] >= '0' && a[0] <= '9')) {
            const int k = kind_of(b);
            if (k < 0) {
                snprintf(error, error_size, "line %d: '%s'?", n, b);
                return -1;
            }
            if (s->count >= SONG_MAX_SECTIONS) {
                snprintf(error, error_size, "line %d: more than %d sections", n, SONG_MAX_SECTIONS);
                return -1;
            }
            song_section_t* x = &s->sec[s->count++];
            x->bar            = atoi(a);
            x->kind           = (sec_kind_t)k;
            x->kick           = k == SEC_BREAK ? KICK_NONE : KICK_ALL;
            if (got >= 3) {
                if (strcmp(c, "nokick") == 0) {
                    x->kick = KICK_NONE;
                } else if (strcmp(c, "half") == 0) {
                    x->kick = KICK_HALF;
                } else if (strcmp(c, "kick") == 0) {
                    x->kick = KICK_ALL;
                } else {
                    snprintf(error, error_size, "line %d: '%s'? (kick, nokick or half)", n, c);
                    return -1;
                }
            }
        } else {
            snprintf(error, error_size, "line %d: '%s'?", n, a);
            return -1;
        }
    }
    if (!(s->bpm >= 40 && s->bpm <= 300) || !(s->length_s >= 4 && s->length_s <= 3600) || s->count == 0 ||
        s->sec[0].bar != 0) {
        snprintf(error, error_size, "needs bpm (40-300), length (4-3600 s) and a section at bar 0");
        return -1;
    }
    s->bar_s = 240.0f / s->bpm;
    for (int i = 0; i < s->count; i++) {
        song_section_t* x = &s->sec[i];
        if (i > 0 && x->bar <= s->sec[i - 1].bar) {
            snprintf(error, error_size, "bar %d: the sections must go up", x->bar);
            return -1;
        }
        x->start = x->bar * s->bar_s;
        x->end   = i + 1 < s->count ? s->sec[i + 1].bar * s->bar_s : s->length_s;
        if (x->start >= s->length_s - 0.5f * s->bar_s) {
            snprintf(error, error_size, "bar %d starts at or past the length", x->bar);
            return -1;
        }
        if (x->end > s->length_s) x->end = s->length_s;
        x->bars = (int)lroundf((x->end - x->start) / s->bar_s);
        if (x->bars < 1) x->bars = 1;
    }
    return 0;
}

void song_default(song_t* song) {
    char e[8];
    parse(song, party_map, e, sizeof(e));
}

int song_parse(song_t* song, const char* text, char* error, int error_size) {
    if (parse(song, text, error, error_size) == 0) return 0;
    song_default(song);
    return -1;
}

const song_section_t* song_section_at(const song_t* s, float t) {
    int i = 0;
    while (i + 1 < s->count && t >= s->sec[i + 1].start) i++;
    return &s->sec[i];
}

float song_kick(const song_t* s, float t) {
    const song_section_t* x = song_section_at(s, t);
    if (x->kick == KICK_NONE) return 0.0f;
    if (x->kick == KICK_HALF && t >= (x->start + x->end) * 0.5f) return 0.0f;
    const float b = t * s->bpm / 60.0f;
    return expf(-(b - floorf(b)) * 5.0f);
}

int song_beat(const song_t* s, float t) {
    return (int)floorf(t * s->bpm / 60.0f);
}
