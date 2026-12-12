#pragma once
#include "config.h"

void networkStart();

void networkSetReady(bool ready);

void networkApplyTime(const char *tz);

bool timeIsValid();
