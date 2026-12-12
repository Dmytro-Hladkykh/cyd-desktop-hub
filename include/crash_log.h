#pragma once
#include <ArduinoJson.h>

// Records why the board restarted. A panic (crash or watchdog) is captured by a
// wrapper around esp_panic_handler (-Wl,--wrap) into RTC memory, which survives
// the restart; on the next boot it is moved to NVS so it can be read later from
// /api/state without a serial cable.

// Call once, early in setup(), after Serial.begin().
void crashLogBegin();

// Adds {"reset": ..., "crashes": N, "last": {...}} to `o`.
void crashLogToJson(JsonObject o);

// Restarts the board and records `why` as the cause for the next boot.
enum class CrashRestart : uint8_t { WebHang = 0, WifiOffline = 1 };
[[noreturn]] void crashLogRestart(CrashRestart why);

// Forgets the stored crash and resets the counter.
void crashLogClear();
