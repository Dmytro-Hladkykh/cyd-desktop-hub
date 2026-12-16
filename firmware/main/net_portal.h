#pragma once
#include "config.h"
#include <cstddef>

void netWifiInit();
bool netWifiHasSaved();
void netWifiConnectSaved();
void netWifiConnectCreds(const char *ssid, const char *pass);
void netWifiRebegin();
void netWifiStartAp();
void netWifiStopAp();
void netWifiClearAndRestart();

bool netWifiConnected();
int netWifiRssi();
void netWifiIp(char *out, size_t cap);

void webBegin(bool apMode);
void webStopApDns();
void webPollServices();
void webNotifyCmd();
bool webWsConnected();
bool webTakeWifiSaved(char *ssid, size_t ssidCap, char *pass, size_t passCap);
