#pragma once
#include "config.h"

void webBegin();
void webLoop();

bool pcIngestJson(const char *json, size_t len, bool viaSerial);
