#pragma once
#include "config.h"

struct TouchCal {
    float k[6];
    uint32_t magic;
};

static const uint32_t TOUCH_CAL_MAGIC = 0x43414C31;  // "CAL1"

void storageInit();
void storageDefaults(UserSettings &s);
void storageLoad(UserSettings &s);
bool storageSave(const UserSettings &s);

void storageLoadEcoKeys(EcoKeys &k);
bool storageSaveEcoKeys(const EcoKeys &k);

bool storageLoadTouchCal(TouchCal &out);
bool storageSaveTouchCal(const TouchCal &cal);

bool storageLoadMacroIcon(uint8_t slot, uint8_t out[MACRO_ICON_BYTES]);
bool storageSaveMacroIcon(uint8_t slot, const uint8_t *data);  // nullptr clears slot

void storageLoadFeedCache(const UserSettings &s, WeatherData &w, TickerData &td, ValorantData &v);
void storageSaveWeatherCache(float lat, float lon, const WeatherData &w);
void storageSaveTickersCache(const TickerData &td);
void storageSaveValorantCache(const ValorantData &v);
