#pragma once
#include <stdint.h>
#include "config.h"

// Dock preset icons: 24x24 4-bit alpha bitmaps, tinted at draw time.
// Generated into macro_icons.cpp by scripts/gen_macro_icons.py.
#define MACRO_PRESET_SIZE 24

struct MacroPresetIcon {
    const uint8_t *img;    // normal glyph
    const uint8_t *imgOn;  // glyph while a toggle is on (e.g. microphone-off), or nullptr
    uint32_t brand;        // solid tile color for brand icons, 0 = use the slot color
};

extern const MacroPresetIcon MACRO_PRESET_ICONS[MACRO_ICON_COUNT];

// Tab bar icons (22x22 4-bit alpha), indexed by ScreenId.
#define TAB_ICON_SIZE 22
extern const uint8_t TAB_ICONS[SCREEN_COUNT][TAB_ICON_SIZE * TAB_ICON_SIZE / 2];
