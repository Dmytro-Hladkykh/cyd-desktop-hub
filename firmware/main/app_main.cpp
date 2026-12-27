#include "config.h"
#include "crash_log.h"
#include "display.h"
#include "i18n.h"
#include "net_feeds.h"
#include "net_portal.h"
#include "storage.h"
#include "touch_cal.h"
#include "ui.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_mac.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <lvgl.h>

AppState g_state;
static SemaphoreHandle_t s_mutex = nullptr;
void stateLock() { xSemaphoreTake(s_mutex, portMAX_DELAY); }
void stateUnlock() { xSemaphoreGive(s_mutex); }

namespace {

const char *TAG = "main";

bool s_portalActive = false;
bool s_hasSavedWifi = false;
uint32_t s_portalStartMs = 0;
bool s_netUp = false;
uint8_t s_rotation = 0;
char s_ip[20] = "0.0.0.0";
char s_appliedTz[48] = "";

bool isPortraitRot(uint8_t rot) { return (rot & 1) != 0; }

void applyRotation(uint8_t rot) {
    s_rotation = rot & 3;
    displaySetRotation(s_rotation);
    lv_obj_invalidate(lv_screen_active());
}

void startTouchCalibration(bool firstBoot) {
    if (g_state.otaBusy) return;
    if (s_rotation != 0) applyRotation(0);
    touchCalStart(firstBoot);
}

void updateBacklightAndLdr() {
    displayUpdateLdr();
    stateLock();
    uint8_t pct = g_state.settings.brightness;
    uint8_t nightPct = g_state.settings.nightBrightness;
    bool autoDim = g_state.settings.autoDim;
    bool dark = g_state.isDark;
    stateUnlock();
    // Only dim in a dark room; the PC-off clock stays readable in daylight.
    bool dim = dark && (autoDim || uiIsNightActive());
    if (!touchCalActive() && dim) pct = std::min(pct, nightPct);
    displaySetTargetBrightness(pct);
    displayTickBacklight();
}

void onWifiConnected() {
    webStopApDns();
    netWifiStopAp();
    netWifiIp(s_ip, sizeof(s_ip));

    char tz[48];
    stateLock();
    strlcpy(tz, g_state.settings.tz, sizeof(tz));
    stateUnlock();
    netFeedsApplyTime(tz);
    strlcpy(s_appliedTz, tz, sizeof(s_appliedTz));
    webBegin(false);
    uiShowMainScreen();
    s_netUp = true;
    s_portalActive = false;

    ESP_LOGI(TAG, "wifi connected, IP %s, rssi %d, heap %u (block %u)", s_ip, netWifiRssi(),
             (unsigned)esp_get_free_heap_size(),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    netFeedsSetReady(true);

    stateLock();
    g_state.dirtyPc = true;
    g_state.dirtyValorant = true;
    stateUnlock();
}

void startApPortal() {
    s_portalActive = true;
    s_portalStartMs = nonZero(millisNow());
    netWifiStartAp();
    webBegin(true);
    uiShowSetupScreen();
    lv_timer_handler();
    ESP_LOGI(TAG, "setup AP '%s' at %s", AP_NAME, AP_IP);
}

bool applySettingsUpdate() {
    if (!g_state.dirtySettings) return false;
    static char s_lastCity[sizeof(UserSettings::city)] = "";
    static MacroSlot s_lastMacros[MACRO_COUNT];
    static bool s_initDone = false;

    UserSettings s;
    WeatherData w;
    stateLock();
    g_state.dirtySettings = false;
    s = g_state.settings;
    w = g_state.weather;
    stateUnlock();

    if (strcmp(s.tz, s_appliedTz) != 0) {
        netFeedsApplyTime(s.tz);
        strlcpy(s_appliedTz, s.tz, sizeof(s_appliedTz));
    }
    bool calNow = touchCalActive();
    if (!calNow && s.rotation != s_rotation) applyRotation(s.rotation);

    bool rebuilt = !calNow && uiSetAppearance(s, isPortraitRot(s_rotation));
    if (rebuilt) {
        uiTick();
        stateLock();
        g_state.dirtyPc = true;
        g_state.dirtyLive = true;
        g_state.dirtyMedia = true;
        g_state.dirtyMediaArt = true;
        g_state.dirtyMacroIcons = true;
        g_state.dirtyMacroState = true;
        g_state.dirtyTickers = true;
        g_state.dirtyPair = true;
        g_state.dirtyValorant = true;
        stateUnlock();
    }
    if (rebuilt || !s_initDone || strcmp(s_lastCity, s.city) != 0) {
        strlcpy(s_lastCity, s.city, sizeof(s_lastCity));
        uiSetWeather(w, s.city);
    }
    if (rebuilt || !s_initDone || memcmp(s_lastMacros, s.macros, sizeof(s_lastMacros)) != 0) {
        memcpy(s_lastMacros, s.macros, sizeof(s_lastMacros));
        uiSetDeckConfig(s.macros);
    }
    s_initDone = true;
    return rebuilt;
}

void applyRemoteUpdates() {
    if (g_state.dirtyWeather) {
        WeatherData w;
        char city[sizeof(g_state.settings.city)];
        float lat, lon;
        stateLock();
        g_state.dirtyWeather = false;
        w = g_state.weather;
        lat = g_state.settings.lat;
        lon = g_state.settings.lon;
        strlcpy(city, g_state.settings.city, sizeof(city));
        stateUnlock();
        uiSetWeather(w, city);
        if (w.valid) storageSaveWeatherCache(lat, lon, w);
    }
    if (g_state.dirtyValorant) {
        ValorantData v;
        bool busy;
        stateLock();
        g_state.dirtyValorant = false;
        v = g_state.val;
        busy = g_state.valorantBusy;
        stateUnlock();
        uiSetValorant(v, busy, v.configured);
        if (!busy && (v.valid || !v.configured)) storageSaveValorantCache(v);
    }
    if (g_state.dirtyTickers) {
        TickerData td;
        stateLock();
        g_state.dirtyTickers = false;
        td = g_state.tickers;
        stateUnlock();
        uiSetTickers(td);
        bool any = false;
        for (const auto &it : td.items) any |= it.valid;
        if (any) storageSaveTickersCache(td);
    }
    if (g_state.dirtyEco) {
        stateLock();
        g_state.dirtyEco = false;
        EcoData e = g_state.eco;
        stateUnlock();
        uiSetEcoflow(e);
    }
}

void applyUpdates() {
    static uint32_t lastStatus = 0;
    static bool lastPcOnline = false, lastWifi = false;
    static int lastScreen = -1;

    if (uint8_t need = uiTakeRefreshMask()) {
        stateLock();
        if (need & (1U << SCR_WEATHER)) g_state.dirtyWeather = true;
        if (need & (1U << SCR_VALORANT)) g_state.dirtyValorant = true;
        if (need & (1U << SCR_LIVE)) g_state.dirtyLive = true;
        if (need & (1U << SCR_MEDIA)) g_state.dirtyMedia = true;
        g_state.dirtyPc = true;
        stateUnlock();
    }

    if (applySettingsUpdate()) lastStatus = 0;
    applyRemoteUpdates();

    PcData pc;
    bool pcDirty;
    stateLock();
    pc = g_state.pc;
    pcDirty = g_state.dirtyPc;
    g_state.dirtyPc = false;
    stateUnlock();
    bool wsUp = webWsConnected();
    bool pcOnline = wsUp || (pc.lastRxMs && (millisNow() - pc.lastRxMs < PC_TIMEOUT_MS));
    if (pcDirty || pcOnline != lastPcOnline) uiSetPc(pc, pcOnline, s_ip);

    static uint32_t offlineSince = 0;
    static bool wentHome = false;
    if (pcOnline) {
        offlineSince = 0;
        wentHome = false;
    } else if (!netWifiConnected()) {
        offlineSince = 0;
    } else {
        uint32_t now = millisNow();
        if (!offlineSince) offlineSince = nonZero(now);
        if (!wentHome && now - offlineSince >= PC_OFFLINE_HOME_MS) {
            wentHome = true;
            uiShowScreen(SCR_WEATHER);
        }
    }

    stateLock();
    if (wentHome && g_state.live.active) {
        g_state.live = LiveData{};
        g_state.dirtyLive = true;
    }
    if (!pcOnline && g_state.media.valid) {
        g_state.media = MediaData{};
        g_state.dirtyMedia = true;
        if (g_state.mediaArtValid) {
            g_state.mediaArtValid = false;
            g_state.dirtyMediaArt = true;
        }
    }
    bool liveDirty = g_state.dirtyLive;
    g_state.dirtyLive = false;
    LiveData live = g_state.live;
    bool mediaDirty = g_state.dirtyMedia;
    g_state.dirtyMedia = false;
    MediaData media = g_state.media;
    bool artDirty = g_state.dirtyMediaArt;
    if (artDirty) {
        uiStageMediaArt(g_state.mediaArtValid ? g_state.mediaArt : nullptr, g_state.mediaArtValid);
        g_state.dirtyMediaArt = false;
    }

    bool iconsDirty = g_state.dirtyMacroIcons;
    uint8_t iconMask = g_state.macroIconMask;
    uint8_t *iconPtrs[MACRO_COUNT];
    uint8_t *toFree[MACRO_COUNT] = {};
    if (iconsDirty) {
        memcpy(iconPtrs, g_state.macroIcons, sizeof(iconPtrs));
        memcpy(toFree, g_state.macroIconsFree, sizeof(toFree));
        memset(g_state.macroIconsFree, 0, sizeof(g_state.macroIconsFree));
        g_state.dirtyMacroIcons = false;
    }
    bool macStDirty = g_state.dirtyMacroState;
    uint8_t macActive = g_state.macroActiveMask;
    g_state.dirtyMacroState = false;
    bool showEnemy = g_state.settings.showEnemyStats;
    bool liveEn = screenEnabled(g_state.settings, SCR_LIVE);
    bool valEn = screenEnabled(g_state.settings, SCR_VALORANT);
    bool autoSw = g_state.settings.autoSwitch;
    bool nightEn = g_state.settings.nightClock;
    bool pcOffEn = g_state.settings.pcOffClock;
    cyd::proto::Slideshow slide = g_state.slideshow;
    bool paired = false;
    for (const PairedPc &p : g_state.settings.paired) paired |= p.token[0] != 0;
    stateUnlock();

    if (liveDirty) uiSetLive(live, showEnemy);
    if (mediaDirty || pcDirty || pcOnline != lastPcOnline) uiSetMedia(media, pcOnline, pc.audioMuted);
    if (pcDirty || mediaDirty || pcOnline != lastPcOnline) {
        uiSetMascotState(pcOnline, pc.cpu, pc.gpu, media.valid && media.playing, media.title);
    }
    if (artDirty) uiCommitMediaArt();
    if (iconsDirty) {
        uiSetMacroIcons(iconPtrs, iconMask);
        for (int i = 0; i < MACRO_COUNT; ++i) free(toFree[i]);
    }
    if (macStDirty) uiSetMacroState(macActive);

    bool pcOff = pcOffEn && wentHome && paired;
    bool night = (pcOff || (nightEn && g_state.isDark)) && !s_portalActive && !g_state.otaBusy;
    if (!touchCalActive()) uiSetNight(night, pcOff ? PC_OFF_WAKE_MS : NIGHT_WAKE_MS);
    uiSetOtaProgress(g_state.otaBusy, g_state.otaPct);

    char pairCode[PAIR_CODE_LEN + 1] = "";
    bool pairDirty;
    stateLock();
    if (g_state.pairCode[0] && (int32_t)(g_state.pairUntil - millisNow()) <= 0) {
        g_state.pairCode[0] = '\0';
        g_state.dirtyPair = true;
    }
    pairDirty = g_state.dirtyPair;
    g_state.dirtyPair = false;
    strlcpy(pairCode, g_state.pairCode, sizeof(pairCode));
    stateUnlock();
    if (pairDirty) uiShowPairCode(pairCode);

    int screen = (liveEn && live.active) ? SCR_LIVE : (valEn && !wentHome && pc.gameValorant) ? SCR_VALORANT : -1;
    if (screen != lastScreen) {
        static uint32_t lastValAutoMs = 0;
        if (pcOnline && valEn && (lastScreen == SCR_LIVE || screen == SCR_VALORANT)) {
            uint32_t now = millisNow();
            if (!lastValAutoMs || now - lastValAutoMs >= 60000UL) {
                lastValAutoMs = nonZero(now);
                stateLock();
                pushPendingCmd("refresh:val");
                stateUnlock();
                webNotifyCmd();
            }
        }
        lastScreen = screen;
    }
    uiAutoScreen(screen, autoSw);
    // Only a live match holds its screen: the game may stay open in the menu for hours.
    bool matchHoldsScreen = autoSw && screen == SCR_LIVE;
    uiSlideshowTick(slide.on && pcOnline && !matchHoldsScreen && !touchCalActive(), slide.secs, live.active);

    bool wifi = netWifiConnected();
    if (wifi && s_netUp) {
        char newIp[20];
        netWifiIp(newIp, sizeof(newIp));
        if (strcmp(newIp, s_ip) != 0) {
            strlcpy(s_ip, newIp, sizeof(s_ip));
            stateLock();
            g_state.dirtyPc = true;
            g_state.dirtyValorant = true;
            stateUnlock();
            lastStatus = 0;
        }
    }
    if (!lastStatus || wifi != lastWifi || pcOnline != lastPcOnline ||
        millisNow() - lastStatus > STATUS_REFRESH_MS) {
        uiSetStatus(wifi, wifi ? netWifiRssi() : -127, s_ip, pcOnline);
        displaySetWifiLed(wifi || s_portalActive);
        lastStatus = millisNow();
    }
    lastWifi = wifi;
    lastPcOnline = pcOnline;
}

uint32_t boardStaggerMs() {
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    return (uint32_t)(mac[5] & 0x0F) * 1000UL;
}

}  // namespace

extern "C" void app_main(void) {
    ESP_LOGI(TAG, "CYD Desktop Hub " FW_VERSION);
    storageInit();
    crashLogBegin();

    s_mutex = xSemaphoreCreateMutex();
    storageLoad(g_state.settings);
    storageLoadEcoKeys(g_state.ecoKeys);
    g_state.eco.configured = g_state.ecoKeys.configured();

    s_rotation = g_state.settings.rotation & 3;
    displayInit(s_rotation, 0);
    touchCalInit();

    for (int i = 0; i < TICKER_COUNT; ++i) {
        strlcpy(g_state.tickers.items[i].id, g_state.settings.tickers[i], sizeof(g_state.tickers.items[i].id));
    }
    storageLoadFeedCache(g_state.settings, g_state.weather, g_state.tickers, g_state.val);

    uiInit(g_state.settings, isPortraitRot(s_rotation));
    uiSetWeather(g_state.weather, g_state.settings.city);
    uiSetValorant(g_state.val, false, g_state.val.configured);
    uiSetPc(g_state.pc, false, "...");
    uiSetMedia(g_state.media, false, false);
    for (uint8_t i = 0; i < MACRO_COUNT; ++i) {
        uint8_t *buf = (uint8_t *)malloc(MACRO_ICON_BYTES);
        if (buf && storageLoadMacroIcon(i, buf)) {
            g_state.macroIcons[i] = buf;
            g_state.macroIconMask |= (uint8_t)(1U << i);
        } else {
            free(buf);
        }
    }
    uiSetDeckConfig(g_state.settings.macros);
    uiSetMacroIcons(g_state.macroIcons, g_state.macroIconMask);
    uiSetMacroState(g_state.macroActiveMask);
    uiSetTickers(g_state.tickers);
    uiSetEcoflow(g_state.eco);
    uiSetMascotState(false, 0, -1, false, "");

    bool wasCal = false;
    auto syncCalFinish = [&]() {
        bool calNow = touchCalActive();
        if (wasCal && !calNow) {
            stateLock();
            uint8_t targetRot = g_state.settings.rotation;
            g_state.dirtySettings = true;
            stateUnlock();
            if (targetRot != s_rotation) applyRotation(targetRot);
        }
        wasCal = calNow;
    };

    if (touchCalNeeded()) {
        startTouchCalibration(true);
        wasCal = touchCalActive();
    }
    lv_timer_handler();
    updateBacklightAndLdr();

    netFeedsStart();
    netWifiInit();
    s_hasSavedWifi = netWifiHasSaved();
    if (!s_hasSavedWifi) {
        startApPortal();
    } else {
        netWifiConnectSaved();
        uint32_t t0 = millisNow();
        while (!netWifiConnected() && millisNow() - t0 < (uint32_t)WIFI_CONNECT_TIMEOUT_S * 1000UL) {
            lv_timer_handler();
            updateBacklightAndLdr();
            if (touchCalActive()) touchCalTick();
            syncCalFinish();
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        if (netWifiConnected()) onWifiConnected();
        else startApPortal();
    }

    esp_ota_mark_app_valid_cancel_rollback();
    ESP_LOGI(TAG, "boot complete: free heap %u, max block %u",
             (unsigned)esp_get_free_heap_size(),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));

    const uint32_t stagger = boardStaggerMs();
    uint32_t lastTick = 0;
    bool bootPressed = false, bootCalFired = false;
    uint32_t bootDownSince = 0;
    uint32_t lostSince = 0, lastBegin = 0;

    for (;;) {
        if (displayBootPressed()) {
            if (!bootPressed) {
                bootPressed = true;
                bootCalFired = false;
                bootDownSince = millisNow();
            } else if (!bootCalFired && millisNow() - bootDownSince > BOOT_CAL_HOLD_MS && !touchCalActive()) {
                bootCalFired = true;
                startTouchCalibration(false);
            }
        } else {
            bootPressed = false;
            bootCalFired = false;
        }
        if (g_state.startTouchCal) {
            g_state.startTouchCal = false;
            startTouchCalibration(false);
        }
        if (touchCalActive()) touchCalTick();
        syncCalFinish();

        lv_timer_handler();

        if (s_portalActive) {
            char ssid[33], pass[65];
            if (webTakeWifiSaved(ssid, sizeof(ssid), pass, sizeof(pass))) {
                s_hasSavedWifi = true;
                s_portalStartMs = nonZero(millisNow());
                netWifiConnectCreds(ssid, pass);
            }
            if (netWifiConnected()) {
                onWifiConnected();
            } else if (s_hasSavedWifi && millisNow() - s_portalStartMs >= (uint32_t)WIFI_PORTAL_TIMEOUT_S * 1000UL) {
                webStopApDns();
                s_portalActive = false;
                netWifiRebegin();
                uiShowMainScreen();
            }
        } else if (!s_netUp && netWifiConnected()) {
            onWifiConnected();
        } else {
            uint32_t now = millisNow();
            if (netWifiConnected()) {
                if (lostSince) {
                    ESP_LOGI(TAG, "wifi back after %lus, rssi %d",
                             (unsigned long)((now - lostSince) / 1000), netWifiRssi());
                    netWifiStopAp();
                }
                lostSince = 0;
                lastBegin = 0;
            } else {
                if (!lostSince) lostSince = nonZero(now);
                uint32_t down = now - lostSince;
                if (down >= WIFI_OFFLINE_REBOOT_MS) crashLogRestartWifiOffline();
                if (down >= WIFI_REBEGIN_MS + stagger && (!lastBegin || now - lastBegin >= WIFI_REBEGIN_MS)) {
                    lastBegin = nonZero(now);
                    ESP_LOGW(TAG, "wifi still down after %lus, restarting station", (unsigned long)(down / 1000));
                    netWifiRebegin();
                }
            }
        }

        webPollServices();
        updateBacklightAndLdr();

        if (millisNow() - lastTick >= UI_TICK_MS) {
            lastTick = millisNow();
            uiTick();
            applyUpdates();
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}
