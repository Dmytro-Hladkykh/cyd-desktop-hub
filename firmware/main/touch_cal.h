#pragma once

void touchCalInit();
bool touchCalNeeded();
bool touchCalActive();
void touchCalStart(bool firstBoot);
void touchCalTick();
bool touchCalMap(int rx, int ry, int &x, int &y);
