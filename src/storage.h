#pragma once
#include "config.h"

void storageDefaults(UserSettings &s);
void storageLoad(UserSettings &s);
void storageSave(const UserSettings &s);

bool storageLoadMacroIcon(uint8_t slot, uint8_t out[MACRO_ICON_BYTES]);
bool storageSaveMacroIcon(uint8_t slot, const uint8_t *data);  // nullptr clears slot
