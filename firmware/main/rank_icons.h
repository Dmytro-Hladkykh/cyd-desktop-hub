#pragma once

#include <lvgl.h>

static const int ICON_BIG = 44;
static const int ICON_SMALL = 18;

// Built-in minimalist VALORANT rank icons stored in .rodata (0 bytes RAM).
// Supports tiers 3..27 (Iron 1 .. Radiant) in 44x44 and 18x18 (RGB565A8 planar).
const lv_image_dsc_t *builtinRankIcon(int tier, int size);
