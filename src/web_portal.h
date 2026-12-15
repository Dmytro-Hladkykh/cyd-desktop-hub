#pragma once
#include "config.h"
#include <stddef.h>

void webBegin(bool apMode);
void webStopApDns();
void webLoop();
void webNotifyCmd();
bool webWsConnected();
bool webTakeWifiSaved(char *ssid, size_t ssidCap, char *pass, size_t passCap);
bool pcIngestJson(const char *json, size_t len, bool viaSerial);
