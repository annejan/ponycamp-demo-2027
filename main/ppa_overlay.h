// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The overlay (src/overlay.h) on the badge, drawn by the PPA: the hook that
// tpk_display calls after it has scaled the scene into the panel.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "overlay.h"

#define PPA_OVERLAY_SLOTS 3  // one per picture buffer

// `bytes`: of the largest picture in colours (ARGB) on the panel; the a8 ones need nothing
bool ppa_overlay_init(uint32_t bytes);
// The overlay frame that goes with `picture`: fill it before the present.
ov_frame_t* ppa_overlay_frame(const uint16_t* picture);
// For tpk_display_set_overlay
void ppa_overlay_draw(const uint16_t* picture, uint16_t* panel, size_t pw, size_t ph, int rotation, void* ctx);
// Time the overlay took, items drawn, failed PPA calls (all since the last call)
void ppa_overlay_take_stats(uint32_t* us, uint32_t* items, uint32_t* failed);
