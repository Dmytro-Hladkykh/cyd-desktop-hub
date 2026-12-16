#pragma once
#include <cstdint>

struct cJSON;

void crashLogBegin();
void crashLogToJson(cJSON *o);

[[noreturn]] void crashLogRestartWifiOffline();

void crashLogClear();
