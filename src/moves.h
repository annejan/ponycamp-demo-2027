// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// How the crew moves: poses as functions of the time and the beat.

#pragma once

#include "crew.h"

// People. t: seconds, b: beats, s: 0..1, who it is (nobody moves quite alike)
void move_stand(pose_t* p, float t, float s);
void move_dance(pose_t* p, int style, float b, float s);  // styles 0 to 4
void move_stomp(pose_t* p, float b, float s, float k);    // k: 0 only watching, 1 all in
void move_crouch(pose_t* p, float t);
void move_sit(pose_t* p, float t, float s);
void move_sleep(pose_t* p, float t, float s);
void move_startle(pose_t* p, float t, float s);
void move_walk(pose_t* p, float steps);
// Four legs. look: to the left (radians), down: the head, 0 up to 1 at the grass
void move_horse(pose_t* p, float t, float s, float look, float down);
void move_horse_walk(pose_t* p, float steps, float k);  // on top of it
void move_horse_stamp(pose_t* p, float up);             // the right front leg, 0 to 1
void move_horse_dance(pose_t* p, float b);
void move_horse_rear(pose_t* p, float k);
void move_horse_sleep(pose_t* p, float t);
// The peacock; fan: 0 shut to 1 open
void move_peacock(pose_t* p, float t, float b, float fan);
