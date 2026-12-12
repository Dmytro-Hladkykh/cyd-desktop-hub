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
void uiSetMacroIcons(const uint8_t icons[MACRO_COUNT][MACRO_ICON_BYTES], uint8_t mask);
void uiSetMacroState(uint8_t activeMask);
void uiSetTickers(const TickerData &td);
void uiSetMascotState(bool pcOnline, float cpu, float gpu, bool musicPlaying, const char *track);
void uiSetOtaProgress(bool active, uint8_t pct);

void uiSetLive(const LiveData &l, bool showEnemyStats);
void uiShowPairCode(const char *code);

void uiSetNight(bool darkAndEnabled);
bool uiIsNightActive();

void uiAutoScreen(int screen, bool enabled);
