// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// What the story needs to know of its song (data/story/music.wav, cut by
// tools/camp/song.py): the beat, the moments things happen on, the words and
// when they are sung. Seconds.

#pragma once

#define BPM 126.0f
#define BAR (240.0f / BPM)

#define T_TITLE  4.2f
#define T_VERSE  11.0f
#define T_SPARK  25.3f  // "a flicker, a glow"
#define T_GATHER 33.5f  // they come out of their tents
#define T_FIRE   45.29f  // the first chorus: the fire and the lamps
#define T_DROP   61.5f
#define T_CREEP  74.6f  // "she comes a bit closer"
#define T_PEA    79.8f  // "the peacocks are dancing"
#define T_GOAT   83.6f  // "the goat finds a cable"
#define T_CUT    91.36f  // everything off
#define T_VOICE  94.2f
#define T_STOMP  100.16f  // the first stamp
#define T_HUSH   120.7f   // one held breath
#define T_BACK   122.46f  // everything on
#define T_DROP2  136.7f
#define T_OUTRO  158.75f
#define T_DAWN   162.3f  // "the morning is near"
#define T_END    185.5f
static const float T_REAR[3] = {T_BACK + BAR * 2.1f, T_DROP2 + BAR * 3.2f, T_DROP2 + BAR * 8.2f};

// Beats since the music began; the stamps have a beat of their own
static inline float song_beat(float t) {
    const float k = BPM / 60.0f;
    return t < T_STOMP - 1 || t >= T_HUSH ? (t - 5.29f) * k : (t - T_STOMP) * k + 200;
}

static const struct {
    float       from, to;
    const char* text;
    int         loud;
} song_words[] = {
    {11.34f, 14.95f, "Moon on the water, dark in the trees", 0},
    {15.22f, 18.90f, "One little pony, alone in the breeze", 0},
    {18.98f, 22.60f, "Too shy to come closer, too curious to go", 0},
    {22.76f, 26.90f, "Then down in the field there's a flicker, a glow", 0},
    {30.40f, 34.40f, "One spark in the darkness, one light on the ground", 0},
    {37.76f, 42.00f, "deFEEST is back, and they're gathering round", 0},
    {45.14f, 48.40f, "Come to the fire, come out of the night", 1},
    {48.52f, 52.50f, "There's room in the circle, there's room in the light", 1},
    {52.78f, 56.20f, "Come to the fire, you're not on your own", 1},
    {56.32f, 60.60f, "PonyCamp, PonyCamp, PonyCamp's home", 1},
    {75.60f, 79.80f, "She comes a bit closer, one step at a time", 0},
    {79.94f, 83.60f, "The peacocks are dancing, the tents in a line", 0},
    {83.70f, 87.45f, "The goat finds a cable, he's having a bite", 0},
    {87.54f, 91.10f, "And out goes the music, and out goes the light", 0},
    {94.31f, 97.01f, "Hey, who turned off the lights?", 0},
    {102.72f, 106.76f, "One hoof on the ground, one hoof on the ground", 0},
    {106.88f, 110.46f, "One little pony is making a sound", 0},
    {110.60f, 114.56f, "One hoof on the ground, now everyone stand", 0},
    {114.70f, 118.66f, "Stamp with the pony and clap with your hands", 0},
    {121.36f, 124.76f, "Come to the fire, come out of the night", 1},
    {124.88f, 128.56f, "There's room in the circle, there's room in the light", 1},
    {128.68f, 132.46f, "Come to the fire, you're not on your own", 1},
    {132.60f, 136.66f, "PonyCamp, PonyCamp, PonyCamp's home", 1},
    {160.42f, 163.76f, "Embers are glowing, the morning is near", 0},
    {163.94f, 168.36f, "One little pony says: same time next year", 0},
};
#define WORDS ((int)(sizeof(song_words) / sizeof(song_words[0])))
