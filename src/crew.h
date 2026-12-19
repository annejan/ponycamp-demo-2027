// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// Those who move in the camp (tools/camp/crew.py): deFEEST round the fire,
// the ponies, the goat, the peacock.

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "render.h"

int         crew_load(uint8_t* blob, size_t size);
const char* crew_error(void);
// Fills objs with everybody at t seconds, `beats` into the song; how many
int crew_place(render_obj_t* objs, int max, float t, float beats);
