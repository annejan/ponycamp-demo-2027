// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The song the show follows: its tempo, its length and where its sections
// start, from a small text file next to music.wav (music.map). The show is
// laid out over the sections, so a new track, such as a PonyCamp anthem,
// needs only its own map:
//
//   # The Rhythm Of The Badge
//   bpm 134
//   length 216.925      # seconds of audio, the loop
//   0   intro
//   16  riff
//   24  verse
//   32  chorus
//   ...
//   72  build half      # the kick stops halfway
//   80  drop
//   104 outro
//
// A line "<bar> <kind> [nokick | half]" starts a section; bars count from
// 0 at the first sample. Kinds: intro, riff, verse, chorus, break, build,
// drop, outro (rap counts as a verse). "nokick": no kick in it, "half":
// the kick only in its first half. A break has no kick unless it says
// "kick". Without a map the show uses the built-in party track's.

#pragma once

#include <stdint.h>

typedef enum { SEC_INTRO, SEC_RIFF, SEC_VERSE, SEC_CHORUS, SEC_BREAK, SEC_BUILD, SEC_DROP, SEC_OUTRO } sec_kind_t;

enum { KICK_ALL, KICK_NONE, KICK_HALF };

#define SONG_MAX_SECTIONS 32

typedef struct {
    float      start, end;  // seconds
    int        bar, bars;
    sec_kind_t kind;
    uint8_t    kick;  // KICK_*
} song_section_t;

typedef struct {
    float          bpm, bar_s, length_s;
    int            count;
    song_section_t sec[SONG_MAX_SECTIONS];
} song_t;

// Parses a map; returns 0, or -1 with the built-in party track's map in
// `song` and a message in `error`.
int  song_parse(song_t* song, const char* text, char* error, int error_size);
void song_default(song_t* song);

const song_section_t* song_section_at(const song_t* song, float t);
// 1 on each kick, falling to 0 before the next; 0 where the kick rests
float song_kick(const song_t* song, float t);
// Beats since the start
int song_beat(const song_t* song, float t);
