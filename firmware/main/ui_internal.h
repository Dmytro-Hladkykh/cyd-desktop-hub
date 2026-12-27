#pragma once

#include "config.h"
#include "i18n.h"
#include "theme.h"
#include "ui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <lvgl.h>

LV_FONT_DECLARE(lv_font_montserrat_12_ua);
LV_FONT_DECLARE(lv_font_montserrat_14_ua);
LV_FONT_DECLARE(lv_font_montserrat_16_ua);
LV_FONT_DECLARE(lv_font_montserrat_20_ua);
LV_FONT_DECLARE(lv_font_clock_72);

#define COL(hex) lv_color_hex(hex)
#define F12 (&lv_font_montserrat_12_ua)
#define F14 (&lv_font_montserrat_14_ua)
#define F16 (&lv_font_montserrat_16_ua)
#define F20 (&lv_font_montserrat_20_ua)
#define F_NIGHT (&lv_font_clock_72)

namespace cyd::ui {

inline constexpr int STATUS_H = 24;
inline constexpr int TABS_H = 32;
inline constexpr uint32_t IP_POPUP_MS = 5000;
inline constexpr uint32_t ARC_ANIM_MS = 600;
inline constexpr uint32_t VAL_AGO_REFRESH_MS = 15000;
inline constexpr int RSSI_GOOD = -67;
inline constexpr int RSSI_FAIR = -78;
inline constexpr float TEMP_WARN_C = 70.0f;
inline constexpr float TEMP_HOT_C = 85.0f;
inline constexpr float LIVE_KD_GOOD = 1.1f;
inline constexpr float LIVE_KD_LOW = 0.9f;
inline constexpr uint32_t NIGHT_BG_COL = 0x000000;
inline constexpr uint32_t NIGHT_CLOCK_COL = 0x9AA2BA;
inline constexpr uint32_t NIGHT_DIV_COL = 0x262A38;
inline constexpr uint32_t NIGHT_DATE_COL = 0x58607A;
inline constexpr uint32_t NIGHT_TEMP_COL = 0x7680A0;
inline constexpr uint32_t NIGHT_HINT_COL = 0x363B4C;

struct UiShared {
    bool portrait = false;
    int scrW = SCREEN_W;
    int scrH = SCREEN_H;
    int workH = SCREEN_H - STATUS_H - TABS_H;
    ThemePalette th = THEMES[0];
    uint8_t curTheme = 0;
    uint32_t curCustom[CUSTOM_COLOR_COUNT] = {0x11111B, 0x1E1E2E, 0xCDD6F4, 0x89B4FA, 0xF38BA8};

    uint8_t screenOrder[SCREEN_COUNT] = {0, 1, 2, 3, 4, 5, 6, 7};
    uint8_t screenMask = SCREEN_MASK_DEFAULT;
    bool ecoOn = false;
    uint8_t visCount = 0;
    uint8_t visScreens[SCREEN_TOTAL]{};
    int8_t tileForScreen[SCREEN_TOTAL] = {-1, -1, -1, -1, -1, -1, -1, -1, -1};

    lv_obj_t *tiles[SCREEN_TOTAL]{};
    bool tileBuilt[SCREEN_TOTAL]{};
    uint8_t refreshMask = 0;

    lv_obj_t *tabLiveDot = nullptr;
    lv_obj_t *chartBox = nullptr;
    bool pcOnline = false;
    char offlineUrl[48] = "";
};

extern UiShared g_ui;

inline bool tileBuilt(uint8_t scr) { return scr < SCREEN_TOTAL && g_ui.tileBuilt[scr]; }

/// Layout constant for the current orientation.
template <typename T>
T pl(T portrait, T landscape) { return g_ui.portrait ? portrait : landscape; }

int activeTile();
uint8_t activeScreen();
void queueBoardCmd(const char *cmd);

lv_obj_t *mkBox(lv_obj_t *parent);
lv_obj_t *mkCard(lv_obj_t *parent, int x, int y, int w, int h);
/// Makes a card react to taps: pressed color plus a click handler.
void onTap(lv_obj_t *card, lv_event_cb_t cb, void *user = nullptr);
/// Centered card on the top layer (charts, pairing code, OTA).
lv_obj_t *mkModalCard(lv_obj_t *parent, int w, int h, uint32_t border);
/// Centered text wrapped to width `w`.
lv_obj_t *mkText(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *text, int w);
/// Deletes an object and clears the pointer to it.
void del(lv_obj_t *&obj);
lv_obj_t *mkLabel(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *text);
lv_obj_t *mkBar(lv_obj_t *parent, int w, int h, uint32_t c1, uint32_t c2);
lv_obj_t *circle(lv_obj_t *p, int x, int y, int d, uint32_t color, lv_opa_t opa = LV_OPA_COVER);
lv_obj_t *pill(lv_obj_t *p, int x, int y, int w, int h, uint32_t color);
lv_obj_t *metricCard(lv_obj_t *tile, int x, int y, int w, int h, const char *title, lv_obj_t **value);
lv_obj_t *mkOverlay(lv_obj_t *tile, uint32_t accent, const char *icon, const char *title,
                    lv_obj_t **ipLabel, const char *hint);

/// Centered note in a chart modal that has nothing to plot yet.
void mkChartNote(lv_obj_t *box, const char *text);
lv_obj_t *openChartModal(uint32_t borderCol, const char *title, const char *rightTxt, uint32_t rightCol);
void addChartAxes(lv_obj_t *box, int chX, int chY, int chW, int chH,
                  const char *yTop, const char *yMid, const char *yBot,
                  const char *xLeft, const char *xMid, const char *xRight);
lv_obj_t *createStyledChart(lv_obj_t *parent, int x, int y, int w, int h,
                            int pointCount, int yMin, int yMax, int dotSize);

void fmtTemp(char *buf, size_t n, float t, bool withSign = true);
void fmtSigned(char *buf, size_t n, int v);
void fmtMmSs(char *buf, size_t n, uint16_t sec);
int roundDownStep(int v, int step);
int roundUpStep(int v, int step);
uint32_t rankColor(int tier);
void setNightTempText(const char *txt);

// Per-screen module entry points
void uiWeatherBuild(lv_obj_t *tile);
void uiWeatherReset();
void uiWeatherClockTick(const struct tm &t, bool secChanged, bool minChanged);

void uiPcBuild(lv_obj_t *tile);
void uiPcReset();

void uiValBuild(lv_obj_t *tile);
void uiValReset();
void uiValTick();

void uiLiveBuild(lv_obj_t *tile);
void uiLiveReset();

void uiMediaBuild(lv_obj_t *tile);
void uiMediaReset();
void uiMediaTick();
void uiMediaSyncArtVis();

void uiDeckSetOverlay(bool offline, const char *ipTxt);
void uiDeckBuild(lv_obj_t *tile);
void uiDeckReset();
void uiDeckApplyAll();

void uiMediaSetOverlayIp(const char *ipTxt);

void uiTickerBuild(lv_obj_t *tile);
void uiTickerReset();
void uiTickerApplyCache();

void uiEcoBuild(lv_obj_t *tile);
void uiEcoReset();
void uiEcoTick();
void uiEcoApplyCache();

void uiMascotBuild(lv_obj_t *tile);
void uiMascotReset();
void uiMascotTick();
void uiMascotApplySub();

}  // namespace cyd::ui
