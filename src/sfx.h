// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// Sounds over the music, all made by code: the fire, the pony, the goat, the
// peacock. After Nurds & New's src/sfx.c: requests come from the render side
// through a lock-free ring (one producer: the task that draws), the audio
// callback starts each to the sample and adds the voices to the music.

#pragma once

#include <stdint.h>

enum { SFX_CRACKLE, SFX_NEIGH, SFX_BLEAT, SFX_PEACOCK, SFX_COUNT };

// Ready for `rate` frames a second; before it sfx_play() does nothing. 0, or -1
int sfx_init(uint32_t rate);
// Sound `id`, `delay_ms` from now, loudness 0 to 1, pan -1 (left) to 1 (right);
// `seed` picks its variation
void sfx_play(int id, uint32_t delay_ms, float gain, float pan, uint32_t seed);
// The audio side: adds the sounds to `frames` interleaved stereo frames
void sfx_mix(int16_t* io, int frames);
// Requests dropped (ring or voices full), the most voices at once
uint32_t sfx_dropped(void);
int      sfx_most(void);
