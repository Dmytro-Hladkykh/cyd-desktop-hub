#include <Arduino.h>
#include <SPI.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <WiFiManager.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>
#include <lvgl.h>

#include "config.h"
#include "crash_log.h"
#include "storage.h"
#include "network.h"
#include "web_portal.h"
#include "ui.h"
#include "i18n.h"
#include "touch_cal.h"

AppState g_state;
static SemaphoreHandle_t s_mutex;
void stateLock() { xSemaphoreTake(s_mutex, portMAX_DELAY); }
void stateUnlock() { xSemaphoreGive(s_mutex); }

static TFT_eSPI tft;
static SPIClass touchSpi(VSPI);
static XPT2046_Touchscreen ts(TOUCH_CS, TOUCH_IRQ);
static WiFiManager *s_wm = nullptr;

static void freeWifiManager() {
    if (!s_wm) return;
    if (s_wm->getConfigPortalActive()) s_wm->stopConfigPortal();
    delete s_wm;
    s_wm = nullptr;
}

static const uint32_t BUF_PIXELS = SCREEN_W * (LV_BUF_LINES / 2);
static lv_disp_draw_buf_t s_drawBuf;
static lv_disp_drv_t s_dispDrv;
static lv_indev_drv_t s_indevDrv;

static bool s_portalActive = false;
static bool s_netUp = false;
static uint8_t s_rotation = 0;  // 0=0°, 1=90°(portrait), 2=180°, 3=270°(portrait)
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

static void touchRead(lv_indev_drv_t *, lv_indev_data_t *data) {
    if (touchCalActive()) {
        data->state = LV_INDEV_STATE_REL;
        return;
    }
    if (ts.tirqTouched() && ts.touched()) {
        TS_Point p = ts.getPoint();
        int lx = 0, ly = 0;
        if (!touchCalMap(p.x, p.y, lx, ly)) {
            int rx = p.x, ry = p.y;
#if TOUCH_SWAP_XY
            int t = rx; rx = ry; ry = t;
#endif
            lx = map(rx, TOUCH_MIN_X, TOUCH_MAX_X, 0, SCREEN_W - 1);
            ly = map(ry, TOUCH_MIN_Y, TOUCH_MAX_Y, 0, SCREEN_H - 1);
#if TOUCH_INVERT_X
            lx = SCREEN_W - 1 - lx;
#endif
#if TOUCH_INVERT_Y
            ly = SCREEN_H - 1 - ly;
#endif
            lx = constrain(lx, 0, SCREEN_W - 1);
            ly = constrain(ly, 0, SCREEN_H - 1);
        }
        int x = lx, y = ly;
        if (s_rotation == 1) {
            x = ly;
            y = SCREEN_W - 1 - lx;
        } else if (s_rotation == 2) {
            x = SCREEN_W - 1 - lx;
            y = SCREEN_H - 1 - ly;
        } else if (s_rotation == 3) {
            x = SCREEN_H - 1 - ly;
            y = lx;
        }
        int maxX = isPortraitRot(s_rotation) ? SCREEN_H - 1 : SCREEN_W - 1;
        int maxY = isPortraitRot(s_rotation) ? SCREEN_W - 1 : SCREEN_H - 1;
        data->point.x = constrain(x, 0, maxX);
        data->point.y = constrain(y, 0, maxY);
        data->state = LV_INDEV_STATE_PR;
#if TOUCH_DEBUG
        Serial.printf("[touch] raw %d,%d z=%d -> %d,%d\n", p.x, p.y, p.z, data->point.x, data->point.y);
#endif
    } else {
        data->state = LV_INDEV_STATE_REL;
    }
}

static uint8_t pctToDuty(int pct) {
    pct = constrain(pct, 0, 100);
    if (pct == 0) return 0;
    float f = pct / 100.0f;
    return (uint8_t)max(1, (int)lroundf(255.0f * powf(f, 1.6f)));
}

static void backlightTask() {
    static uint32_t lastLdr = 0, lastStep = 0;
    static int ldrAvg = -1;
    static bool dark = false;
    static int curDuty = 0;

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

    if (now - lastStep < BL_STEP_MS) return;
    lastStep = now;
    int pct, nightPct;
    bool autoDim;
    stateLock();
    pct = g_state.settings.brightness;
    nightPct = g_state.settings.nightBrightness;
    autoDim = g_state.settings.autoDim;
    stateUnlock();
    if (!touchCalActive() && (uiIsNightActive() || (autoDim && dark))) pct = min(pct, nightPct);
    int target = pctToDuty(pct);
    if (curDuty != target) {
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

// Re-applied after every station start: a mode change resets TX power.
static void wifiApplyRadio() {
    WiFi.setSleep(false);
    WiFi.setTxPower(WIFI_POWER_17dBm);
}

// Full station restart, as WLED and Tasmota do instead of WiFi.reconnect(), which
// can be ignored while the driver is still in the middle of its own attempt.
static void wifiRebegin() {
    WiFi.disconnect(true);
    delay(5);
    WiFi.mode(WIFI_STA);
    WiFi.setHostname(HOSTNAME);
    WiFi.setAutoReconnect(true);
    wifiApplyRadio();
    WiFi.begin();
}

// Logs why the link went down (reason codes tell an AP kick from a lost signal) and
// counts real drops: the driver retries while down report more disconnects, which
// are ignored until the link has been up again.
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

static void onWifiConnected() {
    freeWifiManager();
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
    if (MDNS.begin(HOSTNAME)) MDNS.addService("http", "tcp", HTTP_PORT);
    webBegin();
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

static void onPortalStarted(WiFiManager *) {
    s_portalActive = true;
    uiShowSetupScreen(AP_NAME, AP_IP);
    lv_timer_handler();
}

static void setupWifi() {
    WiFi.onEvent(onWifiEvent);
    WiFi.mode(WIFI_STA);
    WiFi.setHostname(HOSTNAME);
    WiFi.setAutoReconnect(true);
    wifiApplyRadio();

    s_wm = new WiFiManager();
    if (!s_wm) {
        WiFi.begin();
        return;
    }
    s_wm->setDebugOutput(false);
    s_wm->setConfigPortalBlocking(false);
    s_wm->setConnectTimeout(WIFI_CONNECT_TIMEOUT_S);
    s_wm->setConfigPortalTimeout(s_wm->getWiFiIsSaved() ? WIFI_PORTAL_TIMEOUT_S : 0);
    s_wm->setTitle("CYD Desktop Hub");
    s_wm->setDarkMode(true);
    s_wm->setScanDispPerc(true);
    s_wm->setShowInfoUpdate(false);
    static const char *menu[] = {"wifi", "wifinoscan", "info"};
    s_wm->setMenu(menu, 3);
    s_wm->setAPCallback(onPortalStarted);

    if (s_wm->autoConnect(AP_NAME)) {
        onWifiConnected();
    } else if (!s_portalActive && !s_wm->getConfigPortalActive()) {
        freeWifiManager();
    }
}

static bool applySettingsUpdate() {
    if (!g_state.dirtySettings) return false;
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
        stateUnlock();
    }
    uiSetWeather(w, s.city);
    uiSetDeckConfig(s.macros);
    stateLock();
    g_state.dirtyValorant = true;
    stateUnlock();
    return rebuilt;
}

static void applyRemoteUpdates() {
    if (g_state.dirtyWeather) {
        WeatherData w;
        char city[32];
        stateLock();
        g_state.dirtyWeather = false;
        w = g_state.weather;
        strlcpy(city, g_state.settings.city, sizeof(city));
        stateUnlock();
        uiSetWeather(w, city);
    }
    if (g_state.dirtyValorant) {
        ValorantData v;
        bool busy, cfg;
        stateLock();
        g_state.dirtyValorant = false;
        v = g_state.val;
        busy = g_state.valorantBusy;
        cfg = settingsValConfigured(g_state.settings);
        stateUnlock();
        uiSetValorant(v, busy, cfg, s_ip);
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

    // Tiles are built lazily; a freshly built one needs its data re-sent.
    if (uint8_t need = uiTakeRefreshMask()) {
        stateLock();
        if (need & (1U << SCR_WEATHER)) g_state.dirtyWeather = true;
        if (need & (1U << SCR_VALORANT)) g_state.dirtyValorant = true;
        if (need & (1U << SCR_LIVE)) g_state.dirtyLive = true;
        if (need & (1U << SCR_MEDIA)) g_state.dirtyMedia = true;
        g_state.dirtyPc = true;  // PC, media and deck overlays follow the PC link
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
    bool pcOnline = pc.lastRxMs && (millis() - pc.lastRxMs < PC_TIMEOUT_MS);
    bool pcSerial = pc.viaSerial;
    if (pcDirty || pcOnline != lastPcOnline) uiSetPc(pc, pcOnline, s_ip);

    LiveData live;
    MediaData media;
    bool liveDirty, mediaDirty, artDirty, artValid;
    bool showEnemy, liveEn, valEn, autoSw, nightEn;
    stateLock();
    if (!pcOnline && g_state.live.active) {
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
    g_state.dirtyMacroIcons = false;
    bool macStDirty = g_state.dirtyMacroState;
    uint8_t macActive = g_state.macroActiveMask;
    g_state.dirtyMacroState = false;
    showEnemy = g_state.settings.showEnemyStats;
    liveEn = screenEnabled(g_state.settings, SCR_LIVE);
    valEn = screenEnabled(g_state.settings, SCR_VALORANT);
    autoSw = g_state.settings.autoSwitch;
    nightEn = g_state.settings.nightClock;
    stateUnlock();

    if (liveDirty) uiSetLive(live, showEnemy);
    if (mediaDirty || pcOnline != lastPcOnline) uiSetMedia(media, pcOnline);
    if (pcDirty || mediaDirty || pcOnline != lastPcOnline) {
        uiSetMascotState(pcOnline, pc.cpu, pc.gpu, media.valid && media.playing, media.title);
    }
    if (artDirty) {
        stateLock();
        uiSetMediaArt(g_state.mediaArt, artValid);
        stateUnlock();
    }
    if (iconsDirty) {
        stateLock();
        uiSetMacroIcons(g_state.macroIcons, iconMask);
        stateUnlock();
    }
    if (macStDirty) uiSetMacroState(macActive);
    if (!touchCalActive()) uiSetNight(nightEn && g_state.isDark && !s_portalActive && !g_state.otaBusy);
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

    int screen = (liveEn && live.active) ? SCR_LIVE : (valEn && pcOnline && pc.gameValorant) ? SCR_VALORANT : -1;
    if (screen != lastScreen) {
        if ((lastScreen == SCR_LIVE || screen == SCR_VALORANT) && valEn) {
            stateLock();
            g_state.forceValorant = true;
            stateUnlock();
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

    touchSpi.begin(TOUCH_CLK, TOUCH_MISO, TOUCH_MOSI, TOUCH_CS);
    ts.begin(touchSpi);
    touchCalInit(&ts);
    pinMode(PIN_BOOT_BTN, INPUT_PULLUP);
    ts.setRotation(1);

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
    lv_indev_drv_register(&s_indevDrv);

    uiInit(g_state.settings, isPortraitRot(s_rotation));
    lv_mem_monitor_t lvMon;
    lv_mem_monitor(&lvMon);
    Serial.printf("[boot] lvgl mem %u%% used (free %u, max %u)\n",
                  (unsigned)lvMon.used_pct, (unsigned)lvMon.free_size, (unsigned)lvMon.free_biggest_size);
    uiSetWeather(g_state.weather, g_state.settings.city);
    uiSetValorant(g_state.val, false, settingsValConfigured(g_state.settings), "...");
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

    networkStart();
    setupWifi();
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
    touchCalTick();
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
        if (s_wm) s_wm->process();
        if (WiFi.status() == WL_CONNECTED) {
            onWifiConnected();
        } else if (!s_wm || !s_wm->getConfigPortalActive()) {
            freeWifiManager();
            s_portalActive = false;
            WiFi.softAPdisconnect(true);
            WiFi.mode(WIFI_STA);
            WiFi.begin();
            uiShowMainScreen();
        }
    } else if (!s_netUp && WiFi.status() == WL_CONNECTED) {
        onWifiConnected();
    } else if (s_netUp) {
        static uint32_t lostSince = 0;
        static uint32_t lastBegin = 0;
        // Per-board stagger (Tasmota) so several boards do not retry in step.
        static const uint32_t stagger = (uint32_t)(ESP.getEfuseMac() & 0xF) * 1000UL;
        uint32_t now = millis();
        if (WiFi.status() == WL_CONNECTED) {
            if (lostSince) {
                Serial.printf("[wifi] back after %lus, rssi %d\n", (unsigned long)((now - lostSince) / 1000), WiFi.RSSI());
                wifiApplyRadio();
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
