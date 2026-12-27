#pragma once
#include "config.h"

void uiInit(const UserSettings &s, bool portrait);
bool uiSetAppearance(const UserSettings &s, bool portrait);
void uiShowSetupScreen();
void uiShowMainScreen();

void uiTick();
void uiSetStatus(bool wifiConnected, int rssi, const char *ip, bool pcOnline);
void uiSetWeather(const WeatherData &w, const char *city);
void uiSetValorant(const ValorantData &v, bool busy, bool configured);
void uiSetPc(const PcData &p, bool online, const char *ip);
void uiSetMedia(const MediaData &m, bool pcOnline, bool audioMuted);
void uiStageMediaArt(const uint8_t *rgb565, bool valid);
void uiCommitMediaArt();
void uiSetDeckConfig(const MacroSlot macros[MACRO_COUNT]);
void uiSetMacroIcons(uint8_t *const icons[MACRO_COUNT], uint8_t mask);
void uiSetMacroState(uint8_t activeMask);
void uiSetTickers(const TickerData &td);
void uiSetEcoflow(const EcoData &e);
void uiSetMascotState(bool pcOnline, float cpu, float gpu, bool musicPlaying, const char *track);
void uiSetOtaProgress(bool active, uint8_t pct);

void uiSetLive(const LiveData &l, bool showEnemyStats);
void uiShowPairCode(const char *code);

void uiSetNight(bool on, uint32_t wakeMs);
bool uiIsNightActive();

uint8_t uiTakeRefreshMask();

void uiAutoScreen(int screen, bool enabled);
void uiShowScreen(int screen);
/// Call regularly. `run` = false pauses the show; `live` = a match is on, so its screen has something to show.
void uiSlideshowTick(bool run, uint16_t secs, bool live);
