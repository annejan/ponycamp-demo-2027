// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
#include "moves.h"

#include "fastmath.h"
#include <string.h>

#define PI 3.14159265f
#define X  a[0]
#define Y  a[1]
#define Z  a[2]

static float hop(float b) {  // 0 on the beat, 1 between two
    return fabsf(sinf(PI * b));
}
static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : v > hi ? hi : v;
}

// Both knees bent so far that the hips come down by `d` metres
static void knees(pose_t* p, float d) {
    const float c = clampf(1.0f - d / 0.80f, 0.15f, 1.0f), a = acosf(c);
    p->j[P_LEG_L].X += -a, p->j[P_SHIN_L].X += 2 * a;
    p->j[P_LEG_R].X += -a, p->j[P_SHIN_R].X += 2 * a;
    p->lift[1] -= d;
}

void move_stand(pose_t* p, float t, float s) {
    memset(p, 0, sizeof(*p));
    const float w = sinf(t * (0.7f + 0.2f * s) + s * 20);
    p->j[P_ROOT].Z  = 0.03f * w;
    p->j[P_TORSO].X = 0.04f + 0.015f * sinf(t * 1.7f + s * 9);
    p->j[P_HEAD].Y  = 0.35f * sinf(t * 0.45f + s * 31);
    p->j[P_HEAD].X  = 0.06f;
    p->j[P_ARM_L].Z = -0.12f, p->j[P_ARM_R].Z = 0.12f;
    p->j[P_ARM_L].X = -0.1f + 0.05f * w, p->j[P_ARM_R].X = -0.1f - 0.05f * w;
    p->j[P_FORE_L].X = -0.35f, p->j[P_FORE_R].X = -0.45f - 0.5f * s;
    p->j[P_LEG_L].Z = -0.05f, p->j[P_LEG_R].Z = 0.05f;
}

void move_dance(pose_t* p, int style, float b, float s) {
    memset(p, 0, sizeof(*p));
    const float h = hop(b), sw = sinf(PI * b), slow = sinf(PI * b / 2);
    switch (style) {
        case 0:  // both arms up, bouncing from side to side
            knees(p, 0.10f * (1 - h));
            p->lift[1] += 0.06f * h;
            p->j[P_ROOT].Y  = 0.25f * slow;
            p->j[P_TORSO].Z = 0.16f * slow;
            p->j[P_HEAD].X  = 0.22f * (1 - h) - 0.1f;
            p->j[P_ARM_L].X = -2.55f - 0.25f * sw, p->j[P_ARM_R].X = -2.55f + 0.25f * sw;
            p->j[P_ARM_L].Z = -0.35f + 0.2f * slow, p->j[P_ARM_R].Z = 0.35f + 0.2f * slow;
            p->j[P_FORE_L].X = -0.5f + 0.3f * h, p->j[P_FORE_R].X = -0.5f + 0.3f * h;
            break;
        case 1:  // side step with pumping arms
            knees(p, 0.07f + 0.05f * (1 - h));
            p->lift[0]      = 0.16f * slow;
            p->j[P_ROOT].Z  = -0.07f * slow;
            p->j[P_TORSO].Y = 0.35f * slow;
            p->j[P_TORSO].X = 0.14f;
            p->j[P_ARM_L].X = -0.75f + 0.55f * sw, p->j[P_ARM_R].X = -0.75f - 0.55f * sw;
            p->j[P_ARM_L].Z = -0.25f, p->j[P_ARM_R].Z = 0.25f;
            p->j[P_FORE_L].X = p->j[P_FORE_R].X = -1.5f;
            p->j[P_HEAD].X = 0.25f * (1 - h);
            p->j[P_LEG_L].Z = -0.12f - 0.10f * slow, p->j[P_LEG_R].Z = 0.12f - 0.10f * slow;
            break;
        case 2: {  // jump on every beat, one fist up
            const float j = powf(h, 0.8f);
            knees(p, 0.16f * (1 - j));
            p->lift[1] += 0.17f * j;
            p->j[P_TORSO].X = 0.08f;
            p->j[P_ARM_R].X = -2.2f - 0.7f * j, p->j[P_ARM_R].Z = 0.15f;
            p->j[P_FORE_R].X = -0.9f + 0.8f * j;
            p->j[P_ARM_L].X = 0.3f - 0.7f * j, p->j[P_ARM_L].Z = -0.4f;
            p->j[P_FORE_L].X = -1.2f;
            p->j[P_LEG_L].X += 0.25f * j, p->j[P_LEG_R].X -= 0.20f * j;
            p->j[P_SHIN_L].X += 0.5f * j;
            p->j[P_HEAD].X = -0.15f * j;
            break;
        }
        case 3:  // the twist, elbows out
            knees(p, 0.14f + 0.06f * sinf(PI * b / 4));
            p->j[P_ROOT].Y  = 0.45f * sw;
            p->j[P_TORSO].Y = -0.85f * sw;
            p->j[P_HEAD].Y  = 0.35f * sw;
            p->j[P_ARM_L].Z = -0.65f, p->j[P_ARM_R].Z = 0.65f;
            p->j[P_ARM_L].X = -0.5f, p->j[P_ARM_R].X = -0.5f;
            p->j[P_FORE_L].X = p->j[P_FORE_R].X = -1.45f;
            break;
        default:  // a wave through both arms held wide, the head nodding
            knees(p, 0.09f * (1 - h));
            p->j[P_ROOT].Y  = 0.5f * sinf(PI * b / 4);
            p->j[P_TORSO].Z = -0.12f * slow;
            p->j[P_ARM_L].Z = -1.45f + 0.45f * sinf(PI * b / 2 + 1.2f), p->j[P_ARM_R].Z = 1.45f + 0.45f * sinf(PI * b / 2 - 1.2f);
            p->j[P_FORE_L].Z = 0.5f * sinf(PI * b / 2 + 0.2f), p->j[P_FORE_R].Z = 0.5f * sinf(PI * b / 2 - 2.2f);
            p->j[P_HEAD].X = 0.28f * (1 - h), p->j[P_HEAD].Z = 0.12f * slow;
            break;
    }
    p->j[P_HEAD].Y += 0.2f * sinf(b * 0.39f + s * 40);
}

void move_stomp(pose_t* p, float b, float s, float k) {
    pose_t still, on;
    move_stand(&still, b * 0.47f, s);
    memset(&on, 0, sizeof(on));
    // a foot comes down on each beat, the hands meet over the head between two
    const float f = b - floorf(b), up = sinf(PI * clampf(f * 1.25f - 0.25f, 0, 1)), clap = expf(-fabsf(f - 0.5f) * 9);
    const int   left = (int)floorf(b) & 1;
    knees(&on, 0.05f);
    on.j[left ? P_LEG_L : P_LEG_R].X += -1.0f * up;
    on.j[left ? P_SHIN_L : P_SHIN_R].X += 1.1f * up;
    on.j[P_ROOT].Z  = (left ? 0.07f : -0.07f) * up;
    on.j[P_ARM_L].X = on.j[P_ARM_R].X = -2.5f;
    on.j[P_ARM_L].Z = -0.55f + 0.75f * clap, on.j[P_ARM_R].Z = 0.55f - 0.75f * clap;
    on.j[P_FORE_L].X = on.j[P_FORE_R].X = -0.35f;
    on.j[P_HEAD].X   = 0.2f * (1 - up);
    pose_mix(p, &still, &on, k);
}

void move_crouch(pose_t* p, float t) {
    memset(p, 0, sizeof(*p));
    knees(p, 0.42f);
    p->j[P_TORSO].X = 0.62f;
    p->j[P_HEAD].X  = 0.15f;
    p->lift[2]      = -0.12f;
    p->j[P_LEG_L].Z = -0.2f, p->j[P_LEG_R].Z = 0.2f;
    p->j[P_ARM_L].X = -1.25f, p->j[P_FORE_L].X = -0.5f, p->j[P_ARM_L].Z = 0.1f;
    p->j[P_ARM_R].X = -1.35f + 0.12f * sinf(t * 9), p->j[P_FORE_R].X = -0.35f + 0.15f * sinf(t * 9 + 1), p->j[P_ARM_R].Z = -0.1f;
}

void move_sit(pose_t* p, float t, float s) {
    move_stand(p, t, s);
    p->lift[1] = -0.36f;
    p->j[P_LEG_L].X = p->j[P_LEG_R].X = -1.42f;
    p->j[P_SHIN_L].X = 1.15f + 0.2f * s, p->j[P_SHIN_R].X = 1.45f - 0.3f * s;
    p->j[P_TORSO].X = 0.15f;
    p->j[P_ARM_L].X = -0.6f, p->j[P_ARM_R].X = -0.7f;
    p->j[P_FORE_L].X = -0.7f;
}

void move_sleep(pose_t* p, float t, float s) {  // on the back, one hand on the belly
    memset(p, 0, sizeof(*p));
    p->j[P_ROOT].X  = -PI / 2;
    p->lift[1]      = -0.82f + 0.15f + 0.008f * sinf(t * 1.3f + s * 9);
    p->j[P_HEAD].Y  = 0.5f * (s - 0.5f);
    p->j[P_HEAD].X  = 0.25f;
    p->j[P_ARM_L].Z = -0.5f, p->j[P_ARM_R].X = -0.45f, p->j[P_FORE_R].X = -1.1f, p->j[P_ARM_R].Z = 0.25f;
    p->j[P_FORE_R].Y = 0.8f;
    p->j[P_LEG_L].X = -0.5f * s, p->j[P_SHIN_L].X = 1.0f * s;
    p->j[P_LEG_R].Z = 0.16f;
}

void move_startle(pose_t* p, float t, float s) {  // "who turned off the lights?"
    memset(p, 0, sizeof(*p));
    knees(p, 0.05f);
    p->j[P_HEAD].Y  = 0.9f * sinf(t * 2.1f + s * 17);
    p->j[P_HEAD].X  = -0.15f;
    p->j[P_ARM_L].X = p->j[P_ARM_R].X = -0.55f;
    p->j[P_ARM_L].Z = -0.55f, p->j[P_ARM_R].Z = 0.55f;
    p->j[P_FORE_L].X = p->j[P_FORE_R].X = -0.9f;
    p->j[P_FORE_L].Z = -0.6f, p->j[P_FORE_R].Z = 0.6f;
}

void move_walk(pose_t* p, float steps) {
    memset(p, 0, sizeof(*p));
    const float a = sinf(PI * steps), c = cosf(PI * steps);
    p->j[P_LEG_L].X = -0.5f * a, p->j[P_LEG_R].X = 0.5f * a;
    p->j[P_SHIN_L].X = 0.12f + 0.6f * clampf(c, 0, 1), p->j[P_SHIN_R].X = 0.12f + 0.6f * clampf(-c, 0, 1);
    p->j[P_ARM_L].X = 0.45f * a, p->j[P_ARM_R].X = -0.45f * a;
    p->j[P_ARM_L].Z = -0.1f, p->j[P_ARM_R].Z = 0.1f;
    p->j[P_FORE_L].X = p->j[P_FORE_R].X = -0.5f;
    p->j[P_TORSO].X = 0.08f, p->j[P_TORSO].Y = 0.1f * a;
    p->lift[1] = 0.03f * fabsf(c) - 0.03f;
}

// ---------------------------------------------------------------- four legs

void move_horse(pose_t* p, float t, float s, float look, float down) {
    memset(p, 0, sizeof(*p));
    p->j[H_NECK].X = -0.10f + 1.35f * down + 0.03f * sinf(t * 1.1f + s * 7);
    p->j[H_NECK].Y = 0.45f * look;
    p->j[H_HEAD].X = 0.28f - 0.25f * down + 0.04f * sinf(t * 1.6f + s * 11);
    p->j[H_HEAD].Y = 0.55f * look;
    p->j[H_TAIL].Z = 0.22f * sinf(t * 1.9f + s * 13), p->j[H_TAIL2].Z = 0.25f * sinf(t * 1.9f + s * 13 - 0.8f);
    // an ear flicks now and then
    const float f = fmodf(t * 0.31f + s * 3, 1.0f), flick = f < 0.07f ? sinf(f / 0.07f * PI * 2) : 0;
    p->j[H_EAR_L].X = 0.1f + 0.5f * flick, p->j[H_EAR_R].X = 0.1f + 0.15f * sinf(t * 0.8f + s);
    p->j[H_EAR_L].Y = 0.4f * flick;
}

void move_horse_walk(pose_t* p, float steps, float k) {
    static const float ph[4] = {0.25f, 0.75f, 0.0f, 0.5f};  // front left, front right, back left, back right
    static const int   up[4] = {H_FL, H_FR, H_BL, H_BR};
    for (int i = 0; i < 4; i++) {
        const float a = 2 * PI * (steps * 0.5f + ph[i]);
        p->j[up[i]].X -= k * 0.42f * sinf(a);
        p->j[up[i] + 1].X += k * 0.75f * clampf(cosf(a), 0, 1);
    }
    p->lift[1] += k * 0.015f * cosf(2 * PI * steps);
    p->j[H_NECK].X += k * 0.07f * sinf(2 * PI * steps);
}

void move_horse_stamp(pose_t* p, float up) {
    p->j[H_FR].X -= 0.95f * up;
    p->j[H_FR2].X += 1.35f * up;
    p->j[H_NECK].X += 0.22f * (1 - up) - 0.1f;
    p->j[H_HEAD].X += 0.10f * (1 - up);
    p->j[H_ROOT].X -= 0.03f * up;
}

void move_horse_dance(pose_t* p, float b) {
    const float h = hop(b), slow = sinf(PI * b / 2);
    const int   left = (int)floorf(b) & 1;
    p->j[left ? H_FL : H_FR].X -= 0.75f * h, p->j[left ? H_FL2 : H_FR2].X += 1.1f * h;
    p->j[left ? H_BR : H_BL].X -= 0.35f * h, p->j[left ? H_BR2 : H_BL2].X += 0.6f * h;
    p->j[H_ROOT].Z += 0.06f * slow;
    p->j[H_ROOT].Y += 0.10f * slow;
    p->lift[1] += 0.03f * h;
    p->j[H_NECK].X += 0.30f * (1 - h) - 0.12f;
    p->j[H_NECK].Y += 0.20f * slow;
    p->j[H_TAIL].Z += 0.5f * slow, p->j[H_TAIL2].Z += 0.5f * sinf(PI * b / 2 - 0.8f);
}

void move_horse_rear(pose_t* p, float k) {
    // up on the back legs, which stay on the ground
    p->j[H_ROOT].X -= 0.85f * k;
    p->j[H_BL].X += 0.80f * k, p->j[H_BR].X += 0.80f * k;
    p->lift[1] += 0.21f * k, p->lift[2] -= 0.10f * k;
    p->j[H_FL].X -= 1.1f * k, p->j[H_FL2].X += 1.5f * k;
    p->j[H_FR].X -= 0.7f * k, p->j[H_FR2].X += 1.2f * k;
    p->j[H_NECK].X += 0.35f * k;
}

void move_horse_sleep(pose_t* p, float t) {
    memset(p, 0, sizeof(*p));
    p->lift[1] = -0.34f + 0.008f * sinf(t * 1.2f);
    for (int i = H_FL; i <= H_BR; i += 2) {
        p->j[i].X     = i < H_BL ? -1.45f : -1.25f;
        p->j[i + 1].X = i < H_BL ? 2.6f : 2.3f;
    }
    p->j[H_ROOT].Z = 0.10f;
    p->j[H_NECK].X = 1.05f + 0.02f * sinf(t * 1.2f), p->j[H_NECK].Y = 0.5f;
    p->j[H_HEAD].X = 0.25f;
    p->j[H_TAIL].X = 0.3f;
    p->j[H_EAR_L].X = p->j[H_EAR_R].X = -0.5f;
}

void move_peacock(pose_t* p, float t, float b, float fan) {
    memset(p, 0, sizeof(*p));
    p->scale[K_FAN]  = 0.02f + 0.98f * fan;
    p->j[K_FAN].X    = -0.2f + 0.05f * sinf(t * 2);
    p->j[K_FAN].Z    = 0.06f * sinf(PI * b);
    p->scale[K_TRAIN] = 1.0f - 0.7f * fan;
    p->j[K_NECK].X = 0.15f * sinf(PI * b), p->j[K_NECK].Y = 0.3f * sinf(t * 0.9f);
    p->j[K_HEAD].X = -0.12f * sinf(PI * b);
}
