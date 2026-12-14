// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// Meshes and textures made in code: the ground, the mesas, tents, a tipi,
// the campfire's logs and stones, cacti, the corral, hay bales, a
// tumbleweed. Each is added to the scene under its name.

#pragma once

#include "demo.h"

// Adds every procedural mesh to `scene`. 0, or -1 when out of memory or
// out of mesh slots.
int proc_build(demo_scene_t* scene);

// Height of the ground at x, z (metres)
float proc_ground_height(float x, float z);

// The corral: centre and radius (metres)
#define PROC_CORRAL_X 5.5f
#define PROC_CORRAL_Z 1.5f
#define PROC_CORRAL_R 3.0f
