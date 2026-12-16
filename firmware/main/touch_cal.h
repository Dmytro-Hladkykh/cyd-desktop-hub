#pragma once

using TouchRawFn = void (*)(int &x, int &y, int &z);

void touchCalInit(TouchRawFn readRaw);
bool touchCalNeeded();
bool touchCalActive();
void touchCalStart(bool firstBoot);
void touchCalTick();
bool touchCalMap(int rx, int ry, int &x, int &y);
