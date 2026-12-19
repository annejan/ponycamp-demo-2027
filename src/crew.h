// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// Those who move in the story (tools/camp/crew.py): deFEEST round the fire,
// the ponies, the goat, the peacock. Each is a skeleton of stiff parts; an
// actor's pose is a few angles for each bone, made anew for every frame.

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "stage.h"

#define CREW_BONES STAGE_BONES

enum { ANN, BOB, CAS, DEE, ELI, FOX, GUS, HAL, PONY, BROWN, PATCH, GOAT, PEACOCK, POWER, CABLE, CABLE2, CREW_COUNT };
#define PEOPLE 8

// The bones, in the order of crew.py
enum { P_ROOT, P_TORSO, P_HEAD, P_ARM_L, P_FORE_L, P_LEG_L, P_SHIN_L, P_ARM_R, P_FORE_R, P_LEG_R, P_SHIN_R };
enum { H_ROOT, H_NECK, H_HEAD, H_TAIL, H_TAIL2, H_FL, H_FL2, H_FR, H_FR2, H_BL, H_BL2, H_BR, H_BR2, H_EAR_L, H_EAR_R };
enum { K_ROOT, K_NECK, K_HEAD, K_FAN, K_TRAIN };

typedef struct {
    float a[3];  // radians round x (forwards), y (to its left), z
} joint_t;
typedef struct {
    joint_t j[CREW_BONES];
    float   lift[3];  // moves the root: x, y, z in its own frame, metres
    float   scale[CREW_BONES];  // 0 is 1: all its size
} pose_t;

int         crew_load(uint8_t* blob, size_t size);
const char* crew_error(void);
int         crew_ready(void);

// A new frame: forget everybody
void crew_begin(void);
// Puts `who` at x, z on height y, turned `yaw` radians (0: to the north),
// in this pose. Each may stand there once.
void crew_add(int who, float x, float y, float z, float yaw, const pose_t* p);
// All who were added, for stage_draw
int crew_actors(stage_actor_t* const** actors);
// Where `who` stands in this picture, how thick and how tall; 0: not there, or a thing
int crew_body(int who, float foot[3], float* r, float* tall);
// Their colours, for stage_actor_texture
const uint16_t* crew_texture(void);
// Where a point of a bone is now, in the world
void crew_point(int who, int bone, const float local[3], float out[3]);

void pose_mix(pose_t* out, const pose_t* a, const pose_t* b, float k);
