// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// Music streamed from a WAV file (IMA ADPCM or 16-bit PCM, mono or
// stereo), looped. A reader (music_pump, on a task of its own) keeps a ring
// of the file's blocks full; the audio callback (music_fill) decodes them
// and resamples to the output rate. The show's clock is the music's: the
// frames played, so pictures and sound stay together whatever rate the
// codec really runs at.

#pragma once

#include <stdbool.h>
#include <stdint.h>

// Opens `path`; false with a reason in music_error() when it is not a WAV
// this player takes.
bool        music_open(const char* path, uint32_t out_rate);
const char* music_error(void);
// Reads blocks into the ring while there is room. Returns false when the
// ring is full (sleep a little), true when it read something.
bool music_pump(void);
// `frames` interleaved stereo int16 frames at the output rate.
void music_fill(int16_t* samples, int frames);
// Milliseconds of music played (counting on through each loop)
uint32_t music_ms(void);
// Length of one pass through the file, in milliseconds
uint32_t music_length_ms(void);
// Blocks the reader had not delivered in time (silence played instead)
uint32_t music_underruns(void);
bool     music_playing(void);
// Goes on from `ms`; from `to` on it starts again at `from`, to the sample.
// to 0: it plays to the end of the file. music_ms() is the place in the file
// from then on, and at once.
void music_go(uint32_t ms, uint32_t from, uint32_t to);
