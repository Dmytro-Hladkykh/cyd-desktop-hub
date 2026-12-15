#include <Arduino.h>
#include <ESPmDNS.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <WiFi.h>
#include <esp_ota_ops.h>
#include <esp_wifi.h>
#include <lvgl.h>

#include "config.h"
#include "crash_log.h"
#include "i18n.h"
#include "network.h"
#include "storage.h"
#include "touch_cal.h"
#include "ui.h"
#include "web_portal.h"

AppState g_state;
static SemaphoreHandle_t s_mutex;
void stateLock() { xSemaphoreTake(s_mutex, portMAX_DELAY); }
void stateUnlock() { xSemaphoreGive(s_mutex); }

static TFT_eSPI tft;
static SPIClass touchSpi(VSPI);

static const uint32_t BUF_PIXELS = SCREEN_W * (LV_BUF_LINES / 2);
static lv_disp_draw_buf_t s_drawBuf;
static lv_disp_drv_t s_dispDrv;
static lv_indev_drv_t s_indevDrv;

static bool s_portalActive = false;
static bool s_hasSavedWifi = false;
static uint32_t s_portalStartMs = 0;
static bool s_netUp = false;
static volatile uint8_t s_rotation = 0;
static char s_ip[16] = "0.0.0.0";
static char s_appliedTz[48] = "";

static uint8_t tftRotFor(uint8_t rot) {
    static const uint8_t MAP[4] = {1, 2, 3, 0};
    return MAP[rot & 3];
}

static bool isPortraitRot(uint8_t rot) {
    return (rot & 1) != 0;
}

static void applyDisplayRotation(uint8_t rot) {
    rot &= 3;
    s_rotation = rot;
    tft.dmaWait();
    tft.endWrite();
    tft.setRotation(tftRotFor(rot));
    tft.startWrite();
    bool port = isPortraitRot(rot);
    s_dispDrv.hor_res = port ? SCREEN_H : SCREEN_W;
    s_dispDrv.ver_res = port ? SCREEN_W : SCREEN_H;
    lv_disp_t *disp = lv_disp_get_default();
    if (disp) lv_disp_drv_update(disp, &s_dispDrv);
    lv_indev_reset(nullptr, nullptr);
}

static void startTouchCalibration(bool firstBoot) {
    if (g_state.otaBusy) return;
    if (s_rotation != 0) applyDisplayRotation(0);
    touchCalStart(firstBoot);
}

static void dispFlush(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *px) {
    uint32_t w = area->x2 - area->x1 + 1;
    uint32_t h = area->y2 - area->y1 + 1;
    tft.dmaWait();
    tft.pushImageDMA(area->x1, area->y1, w, h, (uint16_t *)&px->full);
    lv_disp_flush_ready(drv);
}

struct TouchSample {
    int16_t x, y;
    bool down;
};
static const uint32_t TOUCH_SAMPLE_MS = 10;
static const int TOUCH_RELEASE_MISSES = 3;
static const uint16_t TOUCH_RING = 64;
static TouchSample s_tRing[TOUCH_RING];
static volatile uint16_t s_tHead = 0, s_tTail = 0;
static TouchSample s_tLast = {0, 0, false};
static SemaphoreHandle_t s_tsMutex = nullptr;

static void touchMapPoint(int rawX, int rawY, int16_t &ox, int16_t &oy) {
    int lx = 0, ly = 0;
    if (!touchCalMap(rawX, rawY, lx, ly)) {
        lx = constrain(map(rawX, TOUCH_MIN_X, TOUCH_MAX_X, 0, SCREEN_W - 1), 0, SCREEN_W - 1);
        ly = constrain(map(rawY, TOUCH_MIN_Y, TOUCH_MAX_Y, 0, SCREEN_H - 1), 0, SCREEN_H - 1);
    }
    int rot = s_rotation;
    int x = lx, y = ly;
    if (rot == 1) {
        x = ly;
        y = SCREEN_W - 1 - lx;
    } else if (rot == 2) {
        x = SCREEN_W - 1 - lx;
        y = SCREEN_H - 1 - ly;
    } else if (rot == 3) {
        x = SCREEN_H - 1 - ly;
        y = lx;
    }
    int maxX = isPortraitRot(rot) ? SCREEN_H - 1 : SCREEN_W - 1;
    int maxY = isPortraitRot(rot) ? SCREEN_W - 1 : SCREEN_H - 1;
    ox = (int16_t)constrain(x, 0, maxX);
    oy = (int16_t)constrain(y, 0, maxY);
}

static void touchPush(const TouchSample &s) {
    uint16_t next = (uint16_t)((s_tHead + 1) % TOUCH_RING);
    if (next == s_tTail) {
        if (!s.down) {
            s_tRing[(s_tHead + TOUCH_RING - 1) % TOUCH_RING] = s;
            asm volatile("" ::: "memory");
        }
        return;
    }
    s_tRing[s_tHead] = s;
    asm volatile("" ::: "memory");
    s_tHead = next;
}

static const int TOUCH_Z_PRESS = 300;
static const int TOUCH_Z_HOLD = 120;
static const int TOUCH_Z_POS = 200;

static int16_t touchBest2(int16_t a, int16_t b, int16_t c) {
    int16_t ab = abs(a - b), ac = abs(a - c), bc = abs(b - c);
    if (ab <= ac && ab <= bc) return (a + b) >> 1;
    if (ac <= ab && ac <= bc) return (a + c) >> 1;
    return (b + c) >> 1;
}

// Direct XPT2046 SPI read shared by runtime sampling and calibration (no external library/ISR).
static void touchReadRaw(int &x, int &y, int &z) {
    int16_t d[6];
    touchSpi.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
    digitalWrite(TOUCH_CS, LOW);
    touchSpi.transfer(0xB1);
    int16_t z1 = touchSpi.transfer16(0xC1) >> 3;
    int16_t z2 = touchSpi.transfer16(0x91) >> 3;
    touchSpi.transfer16(0x91);
    d[0] = touchSpi.transfer16(0xD1) >> 3;
    d[1] = touchSpi.transfer16(0x91) >> 3;
    d[2] = touchSpi.transfer16(0xD1) >> 3;
    d[3] = touchSpi.transfer16(0x91) >> 3;
    d[4] = touchSpi.transfer16(0xD0) >> 3;
    d[5] = touchSpi.transfer16(0) >> 3;
    digitalWrite(TOUCH_CS, HIGH);
    touchSpi.endTransaction();
    z = max(0, z1 + 4095 - z2);
    x = touchBest2(d[0], d[2], d[4]);
    y = touchBest2(d[1], d[3], d[5]);
}

static void touchTask(void *) {
    TouchSample cur = {0, 0, false};
    int misses = 0, hits = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(TOUCH_SAMPLE_MS));
        int rx = 0, ry = 0, z = 0;
        xSemaphoreTake(s_tsMutex, portMAX_DELAY);
        bool cal = touchCalActive();
        if (!cal) touchReadRaw(rx, ry, z);
        xSemaphoreGive(s_tsMutex);
        bool touched = !cal && z >= (cur.down ? TOUCH_Z_HOLD : TOUCH_Z_PRESS);
        if (touched) {
            misses = 0;
            if (++hits < 2 && !cur.down) continue;
            if (z >= TOUCH_Z_POS || !cur.down) touchMapPoint(rx, ry, cur.x, cur.y);
            cur.down = true;
            touchPush(cur);
        } else {
            hits = 0;
            if (cur.down && (cal || ++misses >= TOUCH_RELEASE_MISSES)) {
                cur.down = false;
                misses = 0;
                touchPush(cur);
            }
        }
    }
}

static void touchRead(lv_indev_drv_t *, lv_indev_data_t *data) {
    if (s_tTail != s_tHead) {
        asm volatile("" ::: "memory");
        s_tLast = s_tRing[s_tTail];
        asm volatile("" ::: "memory");
        s_tTail = (uint16_t)((s_tTail + 1) % TOUCH_RING);
        data->continue_reading = (s_tTail != s_tHead);
    }
    data->point.x = s_tLast.x;
    data->point.y = s_tLast.y;
    data->state = s_tLast.down ? LV_INDEV_STATE_PR : LV_INDEV_STATE_REL;
}

static uint8_t pctToDuty(int pct) {
    pct = constrain(pct, 0, 100);
    if (pct == 0) return 0;
    return (uint8_t)max(1, (int)lroundf(255.0f * powf(pct / 100.0f, 1.6f)));
}

static void backlightTask() {
    static uint32_t lastLdr = 0, lastStep = 0;
    static int ldrAvg = -1;
    static bool dark = false;
    static int curDuty = -1;

    uint32_t now = millis();
    if (now - lastLdr >= LDR_POLL_MS) {
        lastLdr = now;
        int raw = analogRead(PIN_LDR);
        ldrAvg = (ldrAvg < 0) ? raw : (ldrAvg * 7 + raw) / 8;
        g_state.ldrRaw = ldrAvg;
#if LDR_DARK_IS_HIGH
        if (!dark && ldrAvg > LDR_DARK_THRESHOLD + LDR_HYSTERESIS) dark = true;
        else if (dark && ldrAvg < LDR_DARK_THRESHOLD - LDR_HYSTERESIS) dark = false;
#else
        if (!dark && ldrAvg < LDR_DARK_THRESHOLD - LDR_HYSTERESIS) dark = true;
        else if (dark && ldrAvg > LDR_DARK_THRESHOLD + LDR_HYSTERESIS) dark = false;
#endif
        g_state.isDark = dark;
    }

    if (curDuty >= 0 && now - lastStep < BL_STEP_MS) return;
    lastStep = now;
    int pct, nightPct;
    bool autoDim;
    stateLock();
    pct = g_state.settings.brightness;
    nightPct = g_state.settings.nightBrightness;
    autoDim = g_state.settings.autoDim;
    stateUnlock();
    // With auto-dim on, the night clock also follows the room light (it shows by day when the PC is off).
    bool dim = autoDim ? dark : uiIsNightActive();
    if (!touchCalActive() && dim) pct = min(pct, nightPct);
    int target = pctToDuty(pct);
    if (curDuty < 0) {
        curDuty = target;
        ledcWrite(BL_LEDC_CH, curDuty);
    } else if (curDuty != target) {
        int step = max(1, abs(target - curDuty) / 8);
        curDuty += (target > curDuty) ? min(step, target - curDuty) : -min(step, curDuty - target);
        ledcWrite(BL_LEDC_CH, curDuty);
    }
}

static void ledStatus(bool wifiOk) {
    static int last = -1;
    if (last == (int)wifiOk) return;
    last = wifiOk;
    ledcWrite(LED_R_LEDC_CH, wifiOk ? LED_R_OFF_DUTY : LED_R_DIM_DUTY);
}

static void serialPoll() {
    static char line[SERIAL_LINE_MAX];
    static size_t len = 0;
    static bool overflow = false;
    while (Serial.available()) {
        char c = (char)Serial.read();
        if (c == '\n' || c == '\r') {
            if (!overflow && len > 0 && line[0] == '{') pcIngestJson(line, len, true);
            len = 0;
            overflow = false;
        } else if (overflow) {
            continue;
        } else if (len < sizeof(line) - 1) {
            line[len++] = c;
        } else {
            len = 0;
            overflow = true;
        }
    }
}

static void wifiApplyRadio() {
    WiFi.setSleep(false);
    WiFi.setTxPower(WIFI_POWER_17dBm);
}

static void wifiRebegin() {
    WiFi.disconnect(true);
    delay(5);
    WiFi.mode(WIFI_STA);
    WiFi.setHostname(HOSTNAME);
    WiFi.setAutoReconnect(true);
    wifiApplyRadio();
    WiFi.begin();
}

static volatile bool s_wifiLinked = false;
static void onWifiEvent(arduino_event_id_t e, arduino_event_info_t info) {
    if (e == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
        s_wifiLinked = true;
        return;
    }
    if (e != ARDUINO_EVENT_WIFI_STA_DISCONNECTED || !s_wifiLinked) return;
    s_wifiLinked = false;
    uint8_t r = info.wifi_sta_disconnected.reason;
    g_state.wifiDrops++;
    g_state.wifiLastReason = r;
    Serial.printf("[wifi] link lost: reason %u (%s)\n", r, WiFi.disconnectReasonName((wifi_err_reason_t)r));
}

static void startMdns() {
    MDNS.end();
    if (MDNS.begin(HOSTNAME)) MDNS.addService("http", "tcp", HTTP_PORT);
}

static void onWifiConnected() {
    webStopApDns();
    if (WiFi.getMode() != WIFI_STA) {
        WiFi.softAPdisconnect(true);
        WiFi.mode(WIFI_STA);
    }
    WiFi.setAutoReconnect(true);
    wifiApplyRadio();
    strlcpy(s_ip, WiFi.localIP().toString().c_str(), sizeof(s_ip));

    char tz[48];
    stateLock();
    strlcpy(tz, g_state.settings.tz, sizeof(tz));
    stateUnlock();
    networkApplyTime(tz);
    strlcpy(s_appliedTz, tz, sizeof(s_appliedTz));
    startMdns();
    webBegin(false);
    uiShowMainScreen();
    s_netUp = true;
    s_portalActive = false;

    Serial.printf("[wifi] connected, IP %s, rssi %d, free heap %u (block %u)\n",
                  s_ip, WiFi.RSSI(), ESP.getFreeHeap(), ESP.getMaxAllocHeap());
    networkSetReady(true);

    stateLock();
    g_state.dirtyPc = true;
    g_state.dirtyValorant = true;
    stateUnlock();
}

static void startApPortal() {
    s_portalActive = true;
    s_portalStartMs = millis() ? millis() : 1;
    WiFi.mode(WIFI_AP_STA);
    WiFi.softAP(AP_NAME);
    webBegin(true);
    uiShowSetupScreen(AP_NAME, AP_IP);
    lv_timer_handler();
    Serial.printf("[wifi] setup AP '%s' at %s\n", AP_NAME, WiFi.softAPIP().toString().c_str());
}

static bool hasSavedWifi() {
    wifi_config_t conf = {};
    return esp_wifi_get_config(WIFI_IF_STA, &conf) == ESP_OK && conf.sta.ssid[0] != 0;
}

static void setupWifi() {
    WiFi.onEvent(onWifiEvent);
    WiFi.mode(WIFI_STA);
    WiFi.setHostname(HOSTNAME);
    WiFi.setAutoReconnect(true);
    wifiApplyRadio();

    s_hasSavedWifi = hasSavedWifi();
    if (!s_hasSavedWifi) {
        startApPortal();
        return;
    }

    WiFi.begin();
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < (uint32_t)WIFI_CONNECT_TIMEOUT_S * 1000UL) {
        lv_timer_handler();
        backlightTask();
        if (touchCalActive()) {
            xSemaphoreTake(s_tsMutex, portMAX_DELAY);
            touchCalTick();
            xSemaphoreGive(s_tsMutex);
        }
        delay(10);
    }
    if (WiFi.status() == WL_CONNECTED) {
        onWifiConnected();
    } else {
        startApPortal();
    }
}

static bool applySettingsUpdate() {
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
        networkApplyTime(s.tz);
        strlcpy(s_appliedTz, s.tz, sizeof(s_appliedTz));
    }
    bool calNow = touchCalActive();
    if (!calNow && s.rotation != s_rotation) {
        applyDisplayRotation(s.rotation);
        lv_obj_invalidate(lv_scr_act());
    }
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

static void applyRemoteUpdates() {
    if (g_state.dirtyWeather) {
        WeatherData w;
        char city[sizeof(g_state.settings.city)];
        stateLock();
        g_state.dirtyWeather = false;
        w = g_state.weather;
        strlcpy(city, g_state.settings.city, sizeof(city));
        stateUnlock();
        uiSetWeather(w, city);
    }
    if (g_state.dirtyValorant) {
        ValorantData v;
        bool busy;
        stateLock();
        g_state.dirtyValorant = false;
        v = g_state.val;
        busy = g_state.valorantBusy;
        stateUnlock();
        uiSetValorant(v, busy, v.configured, s_ip);
    }
    if (g_state.dirtyTickers) {
        TickerData td;
        stateLock();
        g_state.dirtyTickers = false;
        td = g_state.tickers;
        stateUnlock();
        uiSetTickers(td);
    }
}

static void applyUpdates() {
    static uint32_t lastStatus = 0;
    static bool lastPcOnline = false, lastWifi = false, lastPcSerial = false;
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

    bool forceStatus = applySettingsUpdate();
    if (forceStatus) lastStatus = 0;
    applyRemoteUpdates();

    PcData pc;
    bool pcDirty;
    stateLock();
    pc = g_state.pc;
    pcDirty = g_state.dirtyPc;
    g_state.dirtyPc = false;
    stateUnlock();
    bool wsUp = webWsConnected();
    bool pcOnline = wsUp || (pc.lastRxMs && (millis() - pc.lastRxMs < PC_TIMEOUT_MS));
    bool pcSerial = pc.viaSerial && !wsUp;
    if (pcDirty || pcOnline != lastPcOnline) uiSetPc(pc, pcOnline, s_ip);

    static uint32_t offlineSince = 0;
    static bool wentHome = false;
    if (pcOnline) {
        offlineSince = 0;
        wentHome = false;
    } else if (WiFi.status() != WL_CONNECTED) {
        // Our own link is down, so this says nothing about the PC: start counting once it is back.
        offlineSince = 0;
    } else {
        uint32_t now = millis();
        if (!offlineSince) offlineSince = now ? now : 1;
        if (!wentHome && now - offlineSince >= PC_OFFLINE_HOME_MS) {
            wentHome = true;
            uiShowScreen(SCR_WEATHER);
        }
    }

    LiveData live;
    MediaData media;
    bool liveDirty, mediaDirty, artDirty, artValid;
    bool showEnemy, liveEn, valEn, autoSw, nightEn;
    bool pcOffEn, paired = false;
    stateLock();
    // A short dropout says nothing about the game: keep the match until the PC is really gone.
    if (wentHome && g_state.live.active) {
        memset(&g_state.live, 0, sizeof(g_state.live));
        g_state.dirtyLive = true;
    }
    if (!pcOnline && g_state.media.valid) {
        memset(&g_state.media, 0, sizeof(g_state.media));
        g_state.dirtyMedia = true;
        if (g_state.mediaArtValid) {
            g_state.mediaArtValid = false;
            g_state.dirtyMediaArt = true;
        }
    }
    liveDirty = g_state.dirtyLive;
    g_state.dirtyLive = false;
    live = g_state.live;
    mediaDirty = g_state.dirtyMedia;
    g_state.dirtyMedia = false;
    media = g_state.media;
    artDirty = g_state.dirtyMediaArt;
    artValid = g_state.mediaArtValid;
    g_state.dirtyMediaArt = false;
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
    showEnemy = g_state.settings.showEnemyStats;
    liveEn = screenEnabled(g_state.settings, SCR_LIVE);
    valEn = screenEnabled(g_state.settings, SCR_VALORANT);
    autoSw = g_state.settings.autoSwitch;
    nightEn = g_state.settings.nightClock;
    pcOffEn = g_state.settings.pcOffClock;
    for (const PairedPc &p : g_state.settings.paired) paired |= p.token[0] != 0;
    stateUnlock();

    if (liveDirty) uiSetLive(live, showEnemy);
    if (mediaDirty || pcOnline != lastPcOnline) uiSetMedia(media, pcOnline);
    if (pcDirty || mediaDirty || pcOnline != lastPcOnline) {
        uiSetMascotState(pcOnline, pc.cpu, pc.gpu, media.valid && media.playing, media.title);
    }
    if (artDirty) uiSetMediaArt(g_state.mediaArt, artValid);
    if (iconsDirty) {
        uiSetMacroIcons(iconPtrs, iconMask);
        for (int i = 0; i < MACRO_COUNT; ++i) free(toFree[i]);
    }
    if (macStDirty) uiSetMacroState(macActive);
    // A board that never had a PC is a standalone display, so it keeps its screens.
    bool pcOff = pcOffEn && wentHome && paired;
    bool night = (pcOff || (nightEn && g_state.isDark)) && !s_portalActive && !g_state.otaBusy;
    if (!touchCalActive()) uiSetNight(night, pcOff ? PC_OFF_WAKE_MS : NIGHT_WAKE_MS);
    uiSetOtaProgress(g_state.otaBusy, g_state.otaPct);

    char pairCode[PAIR_CODE_LEN + 1] = "";
    bool pairDirty;
    stateLock();
    if (g_state.pairCode[0] && (int32_t)(g_state.pairUntil - millis()) <= 0) {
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
            uint32_t now = millis();
            if (!lastValAutoMs || now - lastValAutoMs >= 60000UL) {
                lastValAutoMs = now ? now : 1;
                stateLock();
                pushPendingCmd("refresh:val");
                stateUnlock();
                webNotifyCmd();
            }
        }
        lastScreen = screen;
        Serial.printf("[game] screen -> %d\n", screen);
    }
    uiAutoScreen(screen, autoSw);

    bool wifi = WiFi.status() == WL_CONNECTED;
    if (wifi && s_netUp) {
        char newIp[16];
        strlcpy(newIp, WiFi.localIP().toString().c_str(), sizeof(newIp));
        if (strcmp(newIp, s_ip) != 0) {
            strlcpy(s_ip, newIp, sizeof(s_ip));
            stateLock();
            g_state.dirtyPc = true;
            g_state.dirtyValorant = true;
            stateUnlock();
            forceStatus = true;
        }
    }
    if (forceStatus || wifi != lastWifi || pcOnline != lastPcOnline || pcSerial != lastPcSerial ||
        millis() - lastStatus > STATUS_REFRESH_MS) {
        uiSetStatus(wifi, wifi ? WiFi.RSSI() : -127, s_ip, pcOnline, pcSerial);
        ledStatus(wifi || s_portalActive);
        lastStatus = millis();
    }
    lastWifi = wifi;
    lastPcOnline = pcOnline;
    lastPcSerial = pcSerial;
}

void setup() {
    Serial.setRxBufferSize(SERIAL_RX_BUF);
    Serial.begin(SERIAL_BAUD);
    Serial.println("\n[boot] CYD Desktop Hub " FW_VERSION);
    crashLogBegin();

    s_mutex = xSemaphoreCreateMutex();
    memset(&g_state, 0, sizeof(g_state));
    storageLoad(g_state.settings);

    ledcSetup(LED_R_LEDC_CH, BL_LEDC_FREQ, BL_LEDC_RES);
    ledcAttachPin(PIN_LED_R, LED_R_LEDC_CH);
    ledcWrite(LED_R_LEDC_CH, LED_R_OFF_DUTY);
    pinMode(PIN_LED_G, OUTPUT);
    pinMode(PIN_LED_B, OUTPUT);
    digitalWrite(PIN_LED_G, HIGH);
    digitalWrite(PIN_LED_B, HIGH);

    ledcSetup(BL_LEDC_CH, BL_LEDC_FREQ, BL_LEDC_RES);
    ledcAttachPin(PIN_BL, BL_LEDC_CH);
    ledcWrite(BL_LEDC_CH, 0);

    analogSetPinAttenuation(PIN_LDR, ADC_0db);

    s_rotation = g_state.settings.rotation & 3;
    tft.begin();
    tft.setRotation(tftRotFor(s_rotation));
    tft.fillScreen(TFT_BLACK);
    tft.initDMA();
    tft.startWrite();

    pinMode(TOUCH_CS, OUTPUT);
    digitalWrite(TOUCH_CS, HIGH);
    touchSpi.begin(TOUCH_CLK, TOUCH_MISO, TOUCH_MOSI, TOUCH_CS);
    touchCalInit(touchReadRaw);
    pinMode(PIN_BOOT_BTN, INPUT_PULLUP);

    lv_init();
    lv_color_t *buf1 = (lv_color_t *)heap_caps_malloc(BUF_PIXELS * sizeof(lv_color_t), MALLOC_CAP_DMA);
    lv_color_t *buf2 = (lv_color_t *)heap_caps_malloc(BUF_PIXELS * sizeof(lv_color_t), MALLOC_CAP_DMA);
    if (!buf1 || !buf2) {
        Serial.println("[boot] FATAL: no memory for LVGL buffers");
        while (true) delay(1000);
    }
    lv_disp_draw_buf_init(&s_drawBuf, buf1, buf2, BUF_PIXELS);

    lv_disp_drv_init(&s_dispDrv);
    s_dispDrv.hor_res = isPortraitRot(s_rotation) ? SCREEN_H : SCREEN_W;
    s_dispDrv.ver_res = isPortraitRot(s_rotation) ? SCREEN_W : SCREEN_H;
    s_dispDrv.flush_cb = dispFlush;
    s_dispDrv.draw_buf = &s_drawBuf;
    lv_disp_drv_register(&s_dispDrv);

    lv_indev_drv_init(&s_indevDrv);
    s_indevDrv.type = LV_INDEV_TYPE_POINTER;
    s_indevDrv.read_cb = touchRead;
    s_indevDrv.scroll_limit = 20;
    lv_indev_drv_register(&s_indevDrv);
    s_tsMutex = xSemaphoreCreateMutex();
    xTaskCreatePinnedToCore(touchTask, "touch", 2048, nullptr, 2, nullptr, ARDUINO_RUNNING_CORE);

    uiInit(g_state.settings, isPortraitRot(s_rotation));
    lv_mem_monitor_t lvMon;
    lv_mem_monitor(&lvMon);
    Serial.printf("[boot] lvgl mem %u%% used (free %u, max %u)\n",
                  (unsigned)lvMon.used_pct, (unsigned)lvMon.free_size, (unsigned)lvMon.free_biggest_size);
    uiSetWeather(g_state.weather, g_state.settings.city);
    uiSetValorant(g_state.val, false, false, "...");
    uiSetPc(g_state.pc, false, "...");
    uiSetMedia(g_state.media, false);
    for (int i = 0; i < TICKER_COUNT; ++i)
        strlcpy(g_state.tickers.items[i].id, g_state.settings.tickers[i], sizeof(g_state.tickers.items[i].id));
    for (uint8_t i = 0; i < MACRO_COUNT; ++i) {
        uint8_t *buf = (uint8_t *)malloc(MACRO_ICON_BYTES);
        if (buf && storageLoadMacroIcon(i, buf)) {
            g_state.macroIcons[i] = buf;
            g_state.macroIconMask |= (uint8_t)(1U << i);
        } else if (buf) {
            free(buf);
        }
    }
    uiSetDeckConfig(g_state.settings.macros);
    uiSetMacroIcons(g_state.macroIcons, g_state.macroIconMask);
    uiSetMacroState(g_state.macroActiveMask);
    uiSetTickers(g_state.tickers);
    uiSetMascotState(false, 0, -1, false, "");
    if (touchCalNeeded()) startTouchCalibration(true);
    lv_timer_handler();
    backlightTask();  // illuminate display immediately instead of 20 s black screen during Wi-Fi connect

    networkStart();
    setupWifi();
    esp_ota_mark_app_valid_cancel_rollback();
    Serial.printf("[boot] free heap %u, max block %u\n", ESP.getFreeHeap(), ESP.getMaxAllocHeap());
}

void loop() {
    static uint32_t lastTick = 0;
    static bool wasCal = false;
    static bool bootPressed = false;
    static bool bootCalFired = false;
    static uint32_t bootDownSince = 0;

    if (digitalRead(PIN_BOOT_BTN) == LOW) {
        if (!bootPressed) {
            bootPressed = true;
            bootCalFired = false;
            bootDownSince = millis();
        } else if (!bootCalFired && millis() - bootDownSince > BOOT_CAL_HOLD_MS && !touchCalActive()) {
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
    if (touchCalActive()) {
        xSemaphoreTake(s_tsMutex, portMAX_DELAY);
        touchCalTick();
        xSemaphoreGive(s_tsMutex);
    }
    bool calNow = touchCalActive();
    if (wasCal && !calNow) {
        stateLock();
        uint8_t targetRot = g_state.settings.rotation;
        g_state.dirtySettings = true;
        stateUnlock();
        if (targetRot != s_rotation) {
            applyDisplayRotation(targetRot);
            lv_obj_invalidate(lv_scr_act());
        }
    }
    wasCal = calNow;

    lv_timer_handler();

    if (s_portalActive) {
        char ssid[33], pass[65];
        if (webTakeWifiSaved(ssid, sizeof(ssid), pass, sizeof(pass))) {
            s_hasSavedWifi = true;
            s_portalStartMs = millis() ? millis() : 1;
            WiFi.begin(ssid, pass);
        }
        if (WiFi.status() == WL_CONNECTED) {
            onWifiConnected();
        } else if (s_hasSavedWifi && millis() - s_portalStartMs >= (uint32_t)WIFI_PORTAL_TIMEOUT_S * 1000UL) {
            webStopApDns();
            s_portalActive = false;
            WiFi.softAPdisconnect(true);
            wifiRebegin();
            uiShowMainScreen();
        }
    } else if (!s_netUp && WiFi.status() == WL_CONNECTED) {
        onWifiConnected();
    } else {
        static uint32_t lostSince = 0;
        static uint32_t lastBegin = 0;
        static const uint32_t stagger = (uint32_t)(ESP.getEfuseMac() & 0xF) * 1000UL;
        uint32_t now = millis();
        if (WiFi.status() == WL_CONNECTED) {
            if (lostSince) {
                Serial.printf("[wifi] back after %lus, rssi %d\n", (unsigned long)((now - lostSince) / 1000), WiFi.RSSI());
                wifiApplyRadio();
                startMdns();
            }
            lostSince = 0;
            lastBegin = 0;
        } else {
            if (!lostSince) lostSince = now ? now : 1;
            uint32_t down = now - lostSince;
            if (down >= WIFI_OFFLINE_REBOOT_MS) crashLogRestart(CrashRestart::WifiOffline);
            if (down >= WIFI_REBEGIN_MS + stagger && (!lastBegin || now - lastBegin >= WIFI_REBEGIN_MS)) {
                lastBegin = now ? now : 1;
                Serial.printf("[wifi] still down after %lus, restarting station\n", (unsigned long)(down / 1000));
                wifiRebegin();
            }
        }
    }

    webLoop();
    serialPoll();
    backlightTask();

    if (millis() - lastTick >= UI_TICK_MS) {
        lastTick = millis();
        uiTick();
        applyUpdates();
    }

    delay(2);
}
