#pragma once

#include "config.h"
#include <lvgl.h>

void displayInit(uint8_t rotation, uint8_t brightness);
void displaySetRotation(uint8_t rotation);
bool displayIsPortrait();
int displayWidth();
int displayHeight();

void displaySetTargetBrightness(uint8_t pct);
void displayTickBacklight();
void displayUpdateLdr();
void displaySetWifiLed(bool ok);

void touchReadRaw(int &x, int &y, int &z);
uint32_t displayLastTouchMs();
void displayResetTouchActivity();
bool displayBootPressed();
