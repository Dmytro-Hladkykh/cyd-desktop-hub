#pragma once
#include <Arduino.h>
#include <XPT2046_Touchscreen.h>

void touchCalInit(XPT2046_Touchscreen *ts);
bool touchCalNeeded();
bool touchCalActive();
void touchCalStart(bool firstBoot);
void touchCalTick();
bool touchCalMap(int rx, int ry, int &x, int &y);
