// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
#include "crew.h"

const char* crew_error(void) {
    return "";
}
int crew_load(uint8_t* blob, size_t size) {
    (void)blob, (void)size;
    return 0;
}
int crew_place(render_obj_t* objs, int max, float t, float beats) {
    (void)objs, (void)max, (void)t, (void)beats;
    return 0;
}
