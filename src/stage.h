// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The renderer of the story: a set whose light was worked out before
// (stage_set_t, tools/camp), and actors on skeletons in front of it.

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "render.h"

// ---- The baked set (tools/camp): surfaces whose light Cycles worked out.
// A texel holds two pictures, one for each group of lights: the night's blue
// at bit 0 (5 bits), red at 11 (5), green at 21 (6), the camp fire's in the
// gaps at 5, 16 and 27 (5 each); a pixel is night * ka + fire * kb. A texel of 0 is a hole (STAGE_CUTOUT).
#define STAGE_LEVELS 6
typedef struct {
    uint16_t    w, h;  // level 0; w a power of two
    uint8_t     levels;
    uint8_t     first;  // the levels before it are not there
    const void* level[STAGE_LEVELS];  // uint32_t, or uint16_t for STAGE_SKY
} stage_tex_t;

enum { STAGE_OPAQUE, STAGE_GROUND, STAGE_CUTOUT, STAGE_SKY, STAGE_WATER };

typedef struct {
    const float*        verts;  // x, y, z in metres, u, v in texels
    const uint16_t*     quads;  // 4 numbers each, then the triangles, 3 each (stage_pair)
    uint16_t            nv, nq, nt;
    float               sphere[4];  // metres
    const stage_tex_t* tex;
    float               density;  // texels a metre, to choose the level
    uint8_t             mode;
    uint8_t             two_sided;
} stage_chunk_t;

// A picture that stands on the ground and turns to the camera: grass, reeds
typedef struct {
    float pos[3];
    float w, h, spare;  // metres
    float u0, v0, u1, v1;
    float k[6];  // RGB for the night's half, RGB for the fire's
} stage_card_t;

typedef struct {
    const stage_chunk_t* chunks;
    int                   nchunks;
    const stage_tex_t*    tex;  // all there are
    int                   ntex;
    const stage_tex_t*   card_tex;
    const stage_card_t*  cards;
    int                   ncards;
    float                 ka[3], kb[3];  // the two groups' light now, 1.0 = as baked
    float                 sky[3];
    // the fire's shadows: from this point on to the ground at y = 0; 0 none, 1 all
    float                 shadow_from[3], shadow;
    float                 t;  // seconds, for the ripples and the wind
    float                 pond[3];  // its middle: what is nearer than this is not mirrored
} stage_set_t;

// A picture added to what is behind it, upright, turned to the camera: fire.
// `w` x `h` RGB565, row 0 at the top.
typedef struct {
    float           pos[3];  // the middle of its foot
    float           size[2];
    int             w, h;
    const uint16_t* px;
} stage_glow_t;

// ---- Those who move
#define STAGE_BONES  18
#define STAGE_ACTORS 16
#define STAGE_LODS   5  // fine to coarse; the last one throws the shadow
#define STAGE_VERTS  1500  // of one mesh

typedef struct {
    float    p[3];  // metres, in the bone's frame
    int8_t   n[3];
    uint8_t  bone;
    uint16_t u, v;
} stage_vtx_t;

// Stiff parts on bones
typedef struct {
    const stage_vtx_t* v;
    const uint16_t*    quads;  // 4 numbers each, then the triangles, 3 each (stage_pair)
    uint16_t           nv, nq, nt;
} stage_mesh_t;

typedef struct {
    stage_mesh_t mesh[STAGE_LODS];  // fine to coarse
    int          nbones;
    float        M[STAGE_BONES][3][4];  // from each bone to the actor
    float        pos[3], yaw;
    float        centre, radius;  // of the sphere round it: its height, its size
    uint8_t      shadow;
} stage_actor_t;

// The light on the actors. Colours are in the actors' texture
// (stage_actor_texture), here is only how much: 1 is the texture as it is.
typedef struct {
    int   mood;  // which of stage_actor_texture's
    float ambient;
    float sun[3];  // towards it, as long as it is strong
    float fire_pos[3], fire, fire_radius;
} stage_light_t;

typedef struct {
    float pos[3];
    float yaw, pitch;  // radians; 0, 0: to the north (+z), level
    float focal;       // 1: 90 degrees across
} stage_cam_t;

// A ring that spreads over the pond
#define STAGE_RINGS 6
typedef struct {
    float x, z, r;  // round where, how far it is
    float high;     // 0 to 1
} stage_ring_t;

typedef struct {
    stage_cam_t              cam;
    const stage_set_t*      set;
    const stage_glow_t*     glow;  // or NULL
    void (*flame)(void);             // draws glow->px, or NULL; called on either core when it is in sight
    const render_particle_t* parts;  // filled by sparks(), which returns how many; on either core
    int (*sparks)(void);
    stage_actor_t* const*    actors;
    int                      nactors;
    stage_light_t            light;
    float                    bloom;  // 0: none; 1: bright light glows over what is round it
    float                    haze;   // 0: none; 1: the hot air above `glow` bends what is behind it
    float                    mist;   // 0: none; how thick it lies on the ground, a metre of it
    float                    mist_rgb[3];  // 0 to 1
    stage_ring_t             ring[STAGE_RINGS];
    int                      nrings;
    float                    still;  // 0 to 1: the pond is its own dark water, not a mirror (seen from above)
    int                      w, h;  // of the picture, its lines without a gap; 0: DEMO_W x DEMO_H, the most
} stage_frame_t;

// Takes the memory it needs; -1: there is not enough
int  stage_init(void);
// The actors' texture (RGB565, 512 x 256) in the colour of the night's light
// and of the fire's, for one mood (stage_light_t); -1: no memory
#define STAGE_MOODS 3
int  stage_actor_texture(int mood, const uint16_t* px, const float night[3], const float fire[3]);
void stage_draw(uint16_t* fb, const stage_frame_t* f);
// For the loaders: makes quads of the triangles that are halves of one
int  stage_pair(uint16_t* tris, int nt, const float (*place)[5], float bend, float slip);

void stage_set_clock(uint64_t (*now_us)(void));
void stage_set_worker(void (*start)(void (*fn)(void)), void (*join)(void));

// About the last picture
render_stats_t stage_stats(int core);
uint32_t       stage_core_us(int core);
uint32_t       stage_mirror_us(void);
uint32_t       stage_bloom_us(void);  // of the last picture
int            stage_mist_test(void);  // as the next
int            stage_glow_test(void);  // the badge: 0 when the vector glow gives what C gives
uint32_t       stage_pixels(void);
uint32_t       stage_triangles(void);
