#pragma once

#include <lvgl.h>

static const int ICON_BIG = 44;
static const int ICON_SMALL = 18;

const lv_img_dsc_t *iconGet(int tier, int size);
