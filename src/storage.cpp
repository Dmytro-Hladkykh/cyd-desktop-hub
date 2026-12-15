#include "storage.h"
#include <Preferences.h>
#include <esp_partition.h>
#include <math.h>

static const uint32_t ICON_MAGIC = 0x49434F31;  // 'ICO1'
static const size_t ICON_SECTOR = 4096;
static_assert(sizeof(ICON_MAGIC) + MACRO_ICON_BYTES <= ICON_SECTOR, "macro icon exceeds 4 KB flash sector");

void storageDefaults(UserSettings &s) {
    memset(&s, 0, sizeof(s));
    strlcpy(s.city, "Kyiv", sizeof(s.city));
    s.lat = 50.4501f;
    s.lon = 30.5234f;
    strlcpy(s.tz, "EET-2EEST,M3.5.0/3,M10.5.0/4", sizeof(s.tz));
    s.brightness = BRIGHTNESS_DEFAULT;
    s.autoDim = false;
    s.autoSwitch = true;
    s.lang = 0;
    s.showEnemyStats = false;
    s.rotation = 0;
    s.nightClock = false;
    s.pcOffClock = true;
    s.nightBrightness = NIGHT_BRIGHTNESS_DEFAULT;
    s.theme = 0;
    s.customColors[0] = 0x11111B;
    s.customColors[1] = 0x1E1E2E;
    s.customColors[2] = 0xCDD6F4;
    s.customColors[3] = 0x89B4FA;
    s.customColors[4] = 0xF38BA8;
    for (uint8_t i = 0; i < SCREEN_COUNT; ++i) s.screenOrder[i] = i;
    s.screenMask = SCREEN_MASK_DEFAULT;
    static const char *const DEF_TICKERS[TICKER_COUNT] = {"BTC", "ETH", "USD/UAH", "EUR/UAH"};
    for (int i = 0; i < TICKER_COUNT; ++i) strlcpy(s.tickers[i], DEF_TICKERS[i], sizeof(s.tickers[i]));

    static const MacroSlot DEF_MACROS[MACRO_COUNT] = {
        {"sys:mic_mute",       0, 2, 1},
        {"hotkey:win+shift+s", 1, 0, 0},
        {"hotkey:alt+f10",     2, 1, 0},
        {"media:play_pause",   4, 3, 1},
        {"media:mute",         6, 4, 1},
        {"hotkey:win+l",       3, 5, 0},
    };
    memcpy(s.macros, DEF_MACROS, sizeof(s.macros));
}

void storageLoad(UserSettings &s) {
    storageDefaults(s);
    Preferences p;
    if (!p.begin(NVS_NAMESPACE, true)) return;
    p.getString("city", s.city, sizeof(s.city));
    float lat = p.getFloat("lat", s.lat);
    float lon = p.getFloat("lon", s.lon);
    if (isfinite(lat) && lat >= -90.0f && lat <= 90.0f) s.lat = lat;
    if (isfinite(lon) && lon >= -180.0f && lon <= 180.0f) s.lon = lon;
    p.getString("tz", s.tz, sizeof(s.tz));
    uint8_t br = p.getUChar("bright", s.brightness);
    s.brightness = constrain(br, BRIGHTNESS_MIN, BRIGHTNESS_MAX);
    s.autoDim = p.getBool("autodim", s.autoDim);
    s.autoSwitch = p.getBool("autosw", s.autoSwitch);
    s.lang = p.getUChar("lang", s.lang) == 1 ? 1 : 0;
    s.showEnemyStats = p.getBool("enemy", s.showEnemyStats);
    if (p.isKey("rot")) {
        uint8_t r = p.getUChar("rot", 0);
        s.rotation = r < ROTATION_COUNT ? r : 0;
    } else {
        s.rotation = p.getBool("flip180", false) ? 2 : 0;
    }
    s.nightClock = p.getBool("nightclk", s.nightClock);
    s.pcOffClock = p.getBool("pcoffclk", s.pcOffClock);
    uint8_t nbr = p.getUChar("nightbr", s.nightBrightness);
    s.nightBrightness = constrain(nbr, NIGHT_BRIGHTNESS_MIN, NIGHT_BRIGHTNESS_MAX);
    uint8_t th = p.getUChar("theme", s.theme);
    s.theme = th < THEME_COUNT ? th : 0;
    if (p.getBytesLength("ctheme") == sizeof(s.customColors)) {
        p.getBytes("ctheme", s.customColors, sizeof(s.customColors));
        for (int i = 0; i < CUSTOM_COLOR_COUNT; ++i) s.customColors[i] &= 0xFFFFFF;
    }
    size_t ordLen = p.getBytesLength("sord");
    if (ordLen == sizeof(s.screenOrder)) {
        uint8_t ord[SCREEN_COUNT];
        p.getBytes("sord", ord, sizeof(ord));
        if (screenOrderValid(ord)) memcpy(s.screenOrder, ord, sizeof(ord));
    } else if (ordLen == 5) {
        uint8_t oldOrd[5];
        p.getBytes("sord", oldOrd, 5);
        uint8_t ord[SCREEN_COUNT];
        memcpy(ord, oldOrd, 5);
        for (uint8_t i = 5; i < SCREEN_COUNT; ++i) ord[i] = i;
        if (screenOrderValid(ord)) memcpy(s.screenOrder, ord, sizeof(ord));
    }
    if (p.isKey("smask")) {
        uint8_t m = p.getUChar("smask", SCREEN_MASK_DEFAULT) & SCREEN_MASK_ALL;
        if (ordLen == 5) m |= (uint8_t)((1U << SCR_DECK) | (1U << SCR_TICKER) | (1U << SCR_MASCOT));
        s.screenMask = m ? m : (uint8_t)(1U << SCR_WEATHER);
    }
    if (p.getBytesLength("ticks") == sizeof(s.tickers)) {
        char tk[TICKER_COUNT][12];
        p.getBytes("ticks", tk, sizeof(tk));
        for (int i = 0; i < TICKER_COUNT; ++i) {
            tk[i][sizeof(tk[i]) - 1] = '\0';
            if (validTickerId(tk[i])) strlcpy(s.tickers[i], tk[i], sizeof(s.tickers[i]));
        }
    }
    if (p.getBytesLength("macros2") == sizeof(s.macros)) {
        p.getBytes("macros2", s.macros, sizeof(s.macros));
        for (int i = 0; i < MACRO_COUNT; ++i) {
            s.macros[i].action[sizeof(s.macros[i].action) - 1] = '\0';
            if (s.macros[i].icon >= MACRO_ICON_COUNT) s.macros[i].icon = 0;
            if (s.macros[i].color >= MACRO_COLOR_COUNT) s.macros[i].color = i % MACRO_COLOR_COUNT;
            s.macros[i].toggle = s.macros[i].toggle ? 1 : 0;
        }
    }
    if (p.getBytesLength("paired") == sizeof(s.paired)) p.getBytes("paired", s.paired, sizeof(s.paired));
    for (auto &pc : s.paired) {
        pc.token[sizeof(pc.token) - 1] = '\0';
        pc.name[sizeof(pc.name) - 1] = '\0';
    }
    p.end();
}

bool storageSave(const UserSettings &s) {
    Preferences p;
    if (!p.begin(NVS_NAMESPACE, false)) return false;
    bool ok = true;
    ok &= p.putString("city", s.city) == strlen(s.city);
    ok &= p.putFloat("lat", s.lat) == sizeof(float);
    ok &= p.putFloat("lon", s.lon) == sizeof(float);
    ok &= p.putString("tz", s.tz) == strlen(s.tz);
    ok &= p.putUChar("bright", s.brightness) == 1;
    ok &= p.putBool("autodim", s.autoDim) == 1;
    ok &= p.putBool("autosw", s.autoSwitch) == 1;
    ok &= p.putUChar("lang", s.lang) == 1;
    ok &= p.putBool("enemy", s.showEnemyStats) == 1;
    ok &= p.putUChar("rot", s.rotation) == 1;
    ok &= p.putBool("nightclk", s.nightClock) == 1;
    ok &= p.putBool("pcoffclk", s.pcOffClock) == 1;
    ok &= p.putUChar("nightbr", s.nightBrightness) == 1;
    ok &= p.putUChar("theme", s.theme) == 1;
    ok &= p.putBytes("ctheme", s.customColors, sizeof(s.customColors)) == sizeof(s.customColors);
    ok &= p.putBytes("sord", s.screenOrder, sizeof(s.screenOrder)) == sizeof(s.screenOrder);
    ok &= p.putUChar("smask", s.screenMask) == 1;
    ok &= p.putBytes("ticks", s.tickers, sizeof(s.tickers)) == sizeof(s.tickers);
    ok &= p.putBytes("macros2", s.macros, sizeof(s.macros)) == sizeof(s.macros);
    ok &= p.putBytes("paired", s.paired, sizeof(s.paired)) == sizeof(s.paired);
    p.end();
    if (!ok) Serial.println("[storage] NVS save failed");
    return ok;
}

static const esp_partition_t *iconPart() {
    return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "icons");
}

bool storageLoadMacroIcon(uint8_t slot, uint8_t out[MACRO_ICON_BYTES]) {
    if (slot >= MACRO_COUNT || !out) return false;
    const esp_partition_t *pt = iconPart();
    if (!pt || (size_t)(slot + 1) * ICON_SECTOR > pt->size) return false;
    uint32_t magic = 0;
    if (esp_partition_read(pt, (size_t)slot * ICON_SECTOR, &magic, sizeof(magic)) != ESP_OK) return false;
    if (magic != ICON_MAGIC) return false;
    return esp_partition_read(pt, (size_t)slot * ICON_SECTOR + sizeof(magic), out, MACRO_ICON_BYTES) == ESP_OK;
}

bool storageSaveMacroIcon(uint8_t slot, const uint8_t *data) {
    if (slot >= MACRO_COUNT) return false;
    const esp_partition_t *pt = iconPart();
    if (!pt || (size_t)(slot + 1) * ICON_SECTOR > pt->size) return false;
    size_t off = (size_t)slot * ICON_SECTOR;
    if (esp_partition_erase_range(pt, off, ICON_SECTOR) != ESP_OK) return false;
    if (!data) return true;
    uint32_t magic = ICON_MAGIC;
    // Commit payload first so power loss mid-write never leaves valid magic over 0xFF garbage
    if (esp_partition_write(pt, off + sizeof(magic), data, MACRO_ICON_BYTES) != ESP_OK) return false;
    return esp_partition_write(pt, off, &magic, sizeof(magic)) == ESP_OK;
}
