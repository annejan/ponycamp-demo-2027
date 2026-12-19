// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// "The shy pony": the story of one night in the pony field, with light baked
// by Cycles (tools/camp). In step with one song, data/story/music.wav.

#pragma once

#include <stddef.h>
#include <stdint.h>

struct ov_frame_s;

// What it is made of. Only the set is a must; each blob stays in memory,
// 64-byte aligned. The dark is not needed any more when the dawn comes
// (camp_dark_done), so on the badge they can share one piece of memory.
enum { CAMP_SET, CAMP_DARK, CAMP_DAWN, CAMP_CREW, CAMP_LOGO, CAMP_FILES };
// 0, or -1 with a message in camp_error()
int         camp_load(int what, uint8_t* blob, size_t size);
const char* camp_error(void);
// The time before render_frame: who is where, the bones and the skins
void     camp_set_clock(uint64_t (*now_us)(void));
uint32_t camp_setup_us(void);
uint32_t    camp_length_ms(void);
int         camp_dark_done(uint32_t t_ms);
// Draws into fb, which has room for DEMO_W x DEMO_H. The crowded shots are
// drawn smaller, to keep the pace: camp_size() is for who shows the picture.
void        camp_render(uint16_t* fb, uint32_t t_ms);
void        camp_size(const uint16_t* fb, int* w, int* h);
enum { CAMP_AS_PLANNED, CAMP_LARGE, CAMP_SMALL };
void        camp_set_size(int which);  // for measurements
void        camp_overlay(struct ov_frame_s* f, uint32_t t_ms);
// How loud it is, at the top; after camp_overlay()
void        camp_overlay_volume(struct ov_frame_s* f, int percent);
// Out of the film, and fly over the field by hand, from where its camera is.
// Meanwhile the time goes round and round from CAMP_PARTY_FROM to _TO, in the
// last party: music_go() does that. camp_fly(0): back to the film.
#define CAMP_PARTY_FROM 124365u  // 16 bars
#define CAMP_PARTY_TO   154841u
void camp_fly(int on);
int  camp_flying(void);
void camp_fly_look(float yaw, float pitch);  // at once, radians: a mouse
// Once a picture: how the sticks stand, each -1 to 1
void camp_fly_move(uint32_t now_ms, float ahead, float right, float up, float turn, float look);
