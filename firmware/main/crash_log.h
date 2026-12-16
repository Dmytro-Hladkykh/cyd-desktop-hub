#pragma once
#include <cstdint>

struct cJSON;

void crashLogBegin();
void crashLogToJson(cJSON *o);

enum class CrashRestart : uint8_t { WifiOffline = 0 };
[[noreturn]] void crashLogRestart(CrashRestart why);

void crashLogClear();
