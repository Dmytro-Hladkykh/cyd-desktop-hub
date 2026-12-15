#pragma once
#include "config.h"

void uiInit(const UserSettings &s, bool portrait);
bool uiSetAppearance(const UserSettings &s, bool portrait);
void uiShowSetupScreen(const char *apName, const char *apIp);
void uiShowMainScreen();

void uiTick();
void uiSetStatus(bool wifiConnected, int rssi, const char *ip, bool pcOnline, bool pcViaSerial);
void uiSetWeather(const WeatherData &w, const char *city);
void uiSetValorant(const ValorantData &v, bool busy, bool configured, const char *ip);
void uiSetPc(const PcData &p, bool online, const char *ip);
void uiSetMedia(const MediaData &m, bool pcOnline);
void uiSetMediaArt(const uint8_t *rgb565, bool valid);
void uiSetDeckConfig(const MacroSlot macros[MACRO_COUNT]);
void uiSetMacroIcons(uint8_t *const icons[MACRO_COUNT], uint8_t mask);
void uiSetMacroState(uint8_t activeMask);
void uiSetTickers(const TickerData &td);
void uiSetMascotState(bool pcOnline, float cpu, float gpu, bool musicPlaying, const char *track);
void uiSetOtaProgress(bool active, uint8_t pct);

void uiSetLive(const LiveData &l, bool showEnemyStats);
void uiShowPairCode(const char *code);

// wakeMs: how long a tap keeps the normal screens up, counted from the last touch.
void uiSetNight(bool on, uint32_t wakeMs);
bool uiIsNightActive();

// Bit (1 << SCR_*) for each tile built since the last call: its widgets are new
// and need the current data again.
uint8_t uiTakeRefreshMask();

void uiAutoScreen(int screen, bool enabled);
void uiShowScreen(int screen);
