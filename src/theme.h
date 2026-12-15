#pragma once

#include "config.h"

struct ThemePalette {
    uint32_t crust;     // Screen background
    uint32_t mantle;    // Status bar / tab bar background
    uint32_t base;      // Card surface
    uint32_t surface0;  // Card border / muted tracks
    uint32_t surface1;  // Elevated control / pressed
    uint32_t surface2;  // Secondary muted surface / storm cloud
    uint32_t overlay0;  // Muted text / inactive tabs
    uint32_t text;      // Primary text
    uint32_t subtext0;  // Secondary text
    uint32_t blue;      // Weather accent
    uint32_t yellow;    // Highlights / weekday / me row
    uint32_t red;       // Valorant / negative / live dot
    uint32_t green;     // Positive / online / network
    uint32_t mauve;     // PC / GPU / media accent
    uint32_t sky;       // CPU / humidity
    uint32_t peach;     // RAM / LIVE tab
    uint32_t teal;      // Wind / secondary
    uint32_t lavender;  // Moon / silver rank accent
    uint32_t rosewater; // Radiant rank accent
};

// Text colors (overlay0, text, subtext0, accents) keep >= 4.5:1 contrast on `base`: most labels are 12 px.
static const ThemePalette THEMES[THEME_PRESET_COUNT] = {
    // 0: Catppuccin Mocha (default)
    {0x11111B, 0x181825, 0x1E1E2E, 0x313244, 0x45475A, 0x585B70, 0x83879B, 0xCDD6F4, 0xA6ADC8,
     0x89B4FA, 0xF9E2AF, 0xF38BA8, 0xA6E3A1, 0xCBA6F7, 0x89DCEB, 0xFAB387, 0x94E2D5, 0xB4BEFE, 0xF5E0DC},
    // 1: VALORANT Tactical Crimson
    {0x0B1219, 0x101A24, 0x162330, 0x26384B, 0x364D66, 0x4B627A, 0x788CA1, 0xECE8E1, 0x9FB0C2,
     0x53B9FF, 0xFFD166, 0xFF4655, 0x34E08A, 0xFF6B7A, 0x5CE1E6, 0xFF9F68, 0x4FD6BE, 0xB8C7E0, 0xFFE6D6},
    // 2: Pure OLED Black
    {0x000000, 0x07080B, 0x101218, 0x232736, 0x343B52, 0x4E5670, 0x767E98, 0xF4F6FC, 0x98A1BA,
     0x6EA8FF, 0xFFE082, 0xFF5C77, 0x3CE396, 0xC084FC, 0x56E1FF, 0xFFA26B, 0x45E3C8, 0xC2CBFF, 0xFFE8E2},
    // 3: Nord Frost
    {0x1E222A, 0x242933, 0x2E3440, 0x3B4252, 0x4C566A, 0x616E88, 0x939EB2, 0xECEFF4, 0xB8C2D4,
     0x81A1C1, 0xEBCB8B, 0xD08B92, 0xA3BE8C, 0xB792B0, 0x88C0D0, 0xD28C75, 0x8FBCBB, 0xB4BEFE, 0xEFE0DC},
};

inline uint32_t themeMix(uint32_t a, uint32_t b, uint8_t pctA) {
    if (pctA > 100) pctA = 100;
    uint32_t pctB = 100 - pctA;
    uint32_t r = (((a >> 16) & 0xFF) * pctA + ((b >> 16) & 0xFF) * pctB) / 100;
    uint32_t g = (((a >> 8) & 0xFF) * pctA + ((b >> 8) & 0xFF) * pctB) / 100;
    uint32_t bl = ((a & 0xFF) * pctA + (b & 0xFF) * pctB) / 100;
    return (r << 16) | (g << 8) | bl;
}

inline ThemePalette themeResolve(uint8_t idx, const uint32_t custom[CUSTOM_COLOR_COUNT]) {
    if (idx < THEME_PRESET_COUNT || !custom) {
        return THEMES[idx < THEME_PRESET_COUNT ? idx : 0];
    }
    uint32_t bg   = custom[0] & 0xFFFFFF;
    uint32_t card = custom[1] & 0xFFFFFF;
    uint32_t txt  = custom[2] & 0xFFFFFF;
    uint32_t acc1 = custom[3] & 0xFFFFFF;
    uint32_t acc2 = custom[4] & 0xFFFFFF;
    ThemePalette p;
    p.crust     = bg;
    p.mantle    = themeMix(bg, card, 55);
    p.base      = card;
    p.surface0  = themeMix(card, txt, 84);
    p.surface1  = themeMix(card, txt, 72);
    p.surface2  = themeMix(card, txt, 58);
    p.overlay0  = themeMix(txt, card, 58);
    p.text      = txt;
    p.subtext0  = themeMix(txt, card, 74);
    p.blue      = acc1;
    p.yellow    = 0xFFD166;
    p.red       = acc2;
    p.green     = 0x34E08A;
    p.mauve     = themeMix(acc2, acc1, 55);
    p.sky       = themeMix(acc1, 0xFFFFFF, 78);
    p.peach     = themeMix(acc2, 0xFFD166, 55);
    p.teal      = themeMix(acc1, 0x34E08A, 55);
    p.lavender  = themeMix(acc1, txt, 65);
    p.rosewater = themeMix(acc2, 0xFFFFFF, 45);
    return p;
}
