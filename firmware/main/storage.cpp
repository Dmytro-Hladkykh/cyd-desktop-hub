#include "storage.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <type_traits>
#include <esp_log.h>
#include <esp_partition.h>
#include <nvs.h>
#include <nvs_flash.h>

namespace {

const char *TAG = "storage";
const uint32_t ICON_MAGIC = 0x49434F31;  // 'ICO1'
const uint32_t CACHE_MAGIC = 0x43414331;  // 'CAC1'
const uint32_t CACHE_SAVE_INTERVAL_MS = 30UL * 60UL * 1000UL;
const size_t ICON_SECTOR = 4096;
static_assert(sizeof(ICON_MAGIC) + MACRO_ICON_BYTES <= ICON_SECTOR, "macro icon exceeds 4 KB flash sector");

struct WeatherCacheBlob {
    uint32_t magic;
    float lat;
    float lon;
    WeatherData data;
};

struct TickerCacheBlob {
    uint32_t magic;
    TickerData data;
};

struct ValorantCacheBlob {
    uint32_t magic;
    ValorantData data;
};

static_assert(std::is_trivially_copyable_v<WeatherCacheBlob>);
static_assert(std::is_trivially_copyable_v<TickerCacheBlob>);
static_assert(std::is_trivially_copyable_v<ValorantCacheBlob>);

bool s_wxSaved = false;
uint32_t s_wxLastMs = 0;
WeatherCacheBlob s_wxLastBlob{};

bool s_tkSaved = false;
uint32_t s_tkLastMs = 0;
uint8_t s_tkValidMask = 0;
TickerCacheBlob s_tkLastBlob{};

bool s_valSaved = false;
bool s_valErased = false;
uint32_t s_valLastMs = 0;
ValorantCacheBlob s_valLastBlob{};

bool nvsSaveBlob(const char *key, const void *data, size_t len) {
    nvs_handle_t h = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_blob(h, key, data, len) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

void nvsGetStr(nvs_handle_t h, const char *key, char *dst, size_t cap) {
    size_t len = cap;
    char tmp[64];
    if (cap > sizeof(tmp)) return;
    if (nvs_get_str(h, key, tmp, &len) == ESP_OK) strlcpy(dst, tmp, cap);
}

uint8_t nvsGetU8(nvs_handle_t h, const char *key, uint8_t def) {
    uint8_t v = def;
    return nvs_get_u8(h, key, &v) == ESP_OK ? v : def;
}

bool nvsGetBool(nvs_handle_t h, const char *key, bool def) {
    uint8_t v = def ? 1 : 0;
    return nvs_get_u8(h, key, &v) == ESP_OK ? (v != 0) : def;
}

// Arduino Preferences::putFloat wrote 4-byte NVS blobs; preserve format for v2->v3 OTA.
float nvsGetFloatBlob(nvs_handle_t h, const char *key, float def) {
    float v = def;
    size_t len = sizeof(v);
    return nvs_get_blob(h, key, &v, &len) == ESP_OK && len == sizeof(v) ? v : def;
}

bool nvsGetBytesExact(nvs_handle_t h, const char *key, void *dst, size_t expected) {
    size_t len = expected;
    return nvs_get_blob(h, key, dst, &len) == ESP_OK && len == expected;
}

const esp_partition_t *iconPart() {
    return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, static_cast<esp_partition_subtype_t>(0x40), "icons");
}

}  // namespace

void storageInit() {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "erasing NVS (%s)", esp_err_to_name(err));
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
}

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
    nvs_handle_t h = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) return;

    nvsGetStr(h, "city", s.city, sizeof(s.city));
    float lat = nvsGetFloatBlob(h, "lat", s.lat);
    float lon = nvsGetFloatBlob(h, "lon", s.lon);
    if (std::isfinite(lat) && lat >= -90.0f && lat <= 90.0f) s.lat = lat;
    if (std::isfinite(lon) && lon >= -180.0f && lon <= 180.0f) s.lon = lon;
    nvsGetStr(h, "tz", s.tz, sizeof(s.tz));

    s.brightness = clampU8(nvsGetU8(h, "bright", s.brightness), BRIGHTNESS_MIN, BRIGHTNESS_MAX);
    s.autoDim = nvsGetBool(h, "autodim", s.autoDim);
    s.autoSwitch = nvsGetBool(h, "autosw", s.autoSwitch);
    s.lang = nvsGetU8(h, "lang", s.lang) == 1 ? 1 : 0;
    s.showEnemyStats = nvsGetBool(h, "enemy", s.showEnemyStats);

    uint8_t rot = nvsGetU8(h, "rot", s.rotation);
    s.rotation = rot < ROTATION_COUNT ? rot : 0;

    s.nightClock = nvsGetBool(h, "nightclk", s.nightClock);
    s.pcOffClock = nvsGetBool(h, "pcoffclk", s.pcOffClock);
    s.nightBrightness = clampU8(nvsGetU8(h, "nightbr", s.nightBrightness),
                                NIGHT_BRIGHTNESS_MIN, NIGHT_BRIGHTNESS_MAX);
    uint8_t th = nvsGetU8(h, "theme", s.theme);
    s.theme = th < THEME_COUNT ? th : 0;
    if (nvsGetBytesExact(h, "ctheme", s.customColors, sizeof(s.customColors))) {
        for (uint32_t &c : s.customColors) c &= 0xFFFFFF;
    }

    uint8_t ord[SCREEN_COUNT];
    if (nvsGetBytesExact(h, "sord", ord, sizeof(ord)) && screenOrderValid(ord)) memcpy(s.screenOrder, ord, sizeof(ord));

    uint8_t rawMask = 0;
    if (nvs_get_u8(h, "smask", &rawMask) == ESP_OK) {
        uint8_t m = rawMask & SCREEN_MASK_ALL;
        s.screenMask = m ? m : (uint8_t)(1U << SCR_WEATHER);
    }

    s.ecoOn = nvsGetBool(h, "ecoon", s.ecoOn);

    char tk[TICKER_COUNT][12];
    if (nvsGetBytesExact(h, "ticks", tk, sizeof(tk))) {
        for (int i = 0; i < TICKER_COUNT; ++i) {
            tk[i][sizeof(tk[i]) - 1] = '\0';
            if (validTickerId(tk[i])) strlcpy(s.tickers[i], tk[i], sizeof(s.tickers[i]));
        }
    }
    if (nvsGetBytesExact(h, "macros2", s.macros, sizeof(s.macros))) {
        for (int i = 0; i < MACRO_COUNT; ++i) {
            s.macros[i].action[sizeof(s.macros[i].action) - 1] = '\0';
            if (s.macros[i].icon >= MACRO_ICON_COUNT) s.macros[i].icon = 0;
            if (s.macros[i].color >= MACRO_COLOR_COUNT) s.macros[i].color = i % MACRO_COLOR_COUNT;
            s.macros[i].toggle = s.macros[i].toggle ? 1 : 0;
        }
    }
    nvsGetBytesExact(h, "paired", s.paired, sizeof(s.paired));
    for (auto &pc : s.paired) {
        pc.token[sizeof(pc.token) - 1] = '\0';
        pc.name[sizeof(pc.name) - 1] = '\0';
    }
    nvs_close(h);
}

bool storageSave(const UserSettings &s) {
    nvs_handle_t h = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return false;

    esp_err_t err = ESP_OK;
    auto check = [&](esp_err_t e) {
        if (err == ESP_OK && e != ESP_OK) err = e;
    };
    check(nvs_set_str(h, "city", s.city));
    check(nvs_set_blob(h, "lat", &s.lat, sizeof(s.lat)));
    check(nvs_set_blob(h, "lon", &s.lon, sizeof(s.lon)));
    check(nvs_set_str(h, "tz", s.tz));
    check(nvs_set_u8(h, "bright", s.brightness));
    check(nvs_set_u8(h, "autodim", s.autoDim ? 1 : 0));
    check(nvs_set_u8(h, "autosw", s.autoSwitch ? 1 : 0));
    check(nvs_set_u8(h, "lang", s.lang));
    check(nvs_set_u8(h, "enemy", s.showEnemyStats ? 1 : 0));
    check(nvs_set_u8(h, "rot", s.rotation));
    check(nvs_set_u8(h, "nightclk", s.nightClock ? 1 : 0));
    check(nvs_set_u8(h, "pcoffclk", s.pcOffClock ? 1 : 0));
    check(nvs_set_u8(h, "nightbr", s.nightBrightness));
    check(nvs_set_u8(h, "theme", s.theme));
    check(nvs_set_blob(h, "ctheme", s.customColors, sizeof(s.customColors)));
    check(nvs_set_blob(h, "sord", s.screenOrder, sizeof(s.screenOrder)));
    check(nvs_set_u8(h, "smask", s.screenMask));
    check(nvs_set_u8(h, "ecoon", s.ecoOn ? 1 : 0));
    check(nvs_set_blob(h, "ticks", s.tickers, sizeof(s.tickers)));
    check(nvs_set_blob(h, "macros2", s.macros, sizeof(s.macros)));
    check(nvs_set_blob(h, "paired", s.paired, sizeof(s.paired)));
    if (err == ESP_OK) check(nvs_commit(h));
    nvs_close(h);

    if (err != ESP_OK) ESP_LOGW(TAG, "NVS save failed: %s", esp_err_to_name(err));
    return err == ESP_OK;
}

void storageLoadEcoKeys(EcoKeys &k) {
    nvs_handle_t h = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) return;
    if (!nvsGetBytesExact(h, "ecokeys", &k, sizeof(k))) k = EcoKeys{};
    nvs_close(h);
    k.access[sizeof(k.access) - 1] = k.secret[sizeof(k.secret) - 1] = k.sn[sizeof(k.sn) - 1] = '\0';
}

bool storageSaveEcoKeys(const EcoKeys &k) { return nvsSaveBlob("ecokeys", &k, sizeof(k)); }

bool storageLoadTouchCal(TouchCal &out) {
    nvs_handle_t h = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) return false;
    bool ok = nvsGetBytesExact(h, "tcal", &out, sizeof(out)) && out.magic == TOUCH_CAL_MAGIC;
    nvs_close(h);
    return ok;
}

bool storageSaveTouchCal(const TouchCal &cal) {
    return nvsSaveBlob("tcal", &cal, sizeof(cal));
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
    // Commit payload first so power loss mid-write never leaves valid magic over 0xFF garbage.
    if (esp_partition_write(pt, off + sizeof(magic), data, MACRO_ICON_BYTES) != ESP_OK) return false;
    return esp_partition_write(pt, off, &magic, sizeof(magic)) == ESP_OK;
}

void storageLoadFeedCache(const UserSettings &s, WeatherData &w, TickerData &td, ValorantData &v) {
    nvs_handle_t h = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) return;

    WeatherCacheBlob wb{};
    if (nvsGetBytesExact(h, "cwx", &wb, sizeof(wb)) && wb.magic == CACHE_MAGIC && wb.data.valid &&
        std::fabs(wb.lat - s.lat) < 0.01f && std::fabs(wb.lon - s.lon) < 0.01f) {
        wb.data.error[0] = '\0';
        w = wb.data;
        s_wxLastBlob = wb;
        s_wxSaved = true;
        s_wxLastMs = 0;
    }

    TickerCacheBlob tb{};
    if (nvsGetBytesExact(h, "ctk", &tb, sizeof(tb)) && tb.magic == CACHE_MAGIC) {
        uint8_t validMask = 0;
        for (int i = 0; i < TICKER_COUNT; ++i) {
            auto &it = tb.data.items[i];
            it.id[sizeof(it.id) - 1] = '\0';
            it.hist_count = std::min<uint8_t>(it.hist_count, TICKER_HIST_LEN);
            bool usable = it.valid && std::isfinite(it.price) && it.price > 0.0f;
            if (usable && strcmp(it.id, s.tickers[i]) == 0) {
                td.items[i] = it;
                validMask |= (uint8_t)(1U << i);
            } else {
                it = TickerItem{};
            }
        }
        if (validMask) {
            td.error = false;
            tb.data.error = false;
            s_tkLastBlob = tb;
            s_tkValidMask = validMask;
            s_tkSaved = true;
            s_tkLastMs = 0;
        }
    }

    ValorantCacheBlob vb{};
    if (nvsGetBytesExact(h, "cval", &vb, sizeof(vb)) && vb.magic == CACHE_MAGIC &&
        vb.data.valid && vb.data.configured) {
        vb.data.rank[sizeof(vb.data.rank) - 1] = '\0';
        vb.data.tier = std::min<uint8_t>(vb.data.tier, MAX_VAL_TIER);
        vb.data.rr_hist_count = std::min<uint8_t>(vb.data.rr_hist_count, RR_HIST_LEN);
        vb.data.updatedMs = 0;
        vb.data.error[0] = '\0';
        vb.data.busy = false;
        v = vb.data;
        s_valLastBlob = vb;
        s_valSaved = true;
        s_valErased = false;
        s_valLastMs = 0;
    }
    nvs_close(h);
}

void storageSaveWeatherCache(float lat, float lon, const WeatherData &w) {
    if (!w.valid) return;
    WeatherCacheBlob wb{};
    wb.magic = CACHE_MAGIC;
    wb.lat = lat;
    wb.lon = lon;
    wb.data = w;
    wb.data.error[0] = '\0';

    bool sameCoords = s_wxSaved && std::fabs(lat - s_wxLastBlob.lat) < 0.01f &&
                      std::fabs(lon - s_wxLastBlob.lon) < 0.01f;
    if (sameCoords && wb.data == s_wxLastBlob.data) return;

    uint32_t now = millisNow();
    if (s_wxSaved && sameCoords && s_wxLastMs && now - s_wxLastMs < CACHE_SAVE_INTERVAL_MS) return;

    if (nvsSaveBlob("cwx", &wb, sizeof(wb))) {
        s_wxLastBlob = wb;
        s_wxSaved = true;
        s_wxLastMs = nonZero(now);
    }
}

void storageSaveTickersCache(const TickerData &td) {
    TickerCacheBlob tb{};
    tb.magic = CACHE_MAGIC;
    tb.data = td;
    tb.data.error = false;

    uint8_t validMask = 0;
    bool idsChanged = false;
    bool sameItems = s_tkSaved;
    for (int i = 0; i < TICKER_COUNT; ++i) {
        if (tb.data.items[i].valid) validMask |= (uint8_t)(1U << i);
        if (strcmp(s_tkLastBlob.data.items[i].id, tb.data.items[i].id) != 0) idsChanged = true;
        if (!(tb.data.items[i] == s_tkLastBlob.data.items[i])) sameItems = false;
    }
    if (!validMask || sameItems) return;

    uint32_t now = millisNow();
    bool grew = (validMask & (uint8_t)~s_tkValidMask) != 0;
    if (s_tkSaved && !idsChanged && !grew && s_tkLastMs && now - s_tkLastMs < CACHE_SAVE_INTERVAL_MS) return;

    if (nvsSaveBlob("ctk", &tb, sizeof(tb))) {
        s_tkLastBlob = tb;
        s_tkValidMask = validMask;
        s_tkSaved = true;
        s_tkLastMs = nonZero(now);
    }
}

void storageSaveValorantCache(const ValorantData &v) {
    if (!v.configured) {
        if (s_valErased) return;
        nvs_handle_t h = 0;
        if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return;
        esp_err_t er = nvs_erase_key(h, "cval");
        if (er == ESP_OK) (void)nvs_commit(h);
        nvs_close(h);
        s_valSaved = false;
        s_valLastMs = 0;
        s_valErased = true;
        return;
    }
    if (!v.valid) return;

    ValorantCacheBlob vb{};
    vb.magic = CACHE_MAGIC;
    vb.data = v;
    vb.data.busy = false;
    vb.data.error[0] = '\0';
    vb.data.updatedMs = 0;

    bool sameVal = s_valSaved &&
                   static_cast<const cyd::proto::ValorantUpdate &>(vb.data) ==
                       static_cast<const cyd::proto::ValorantUpdate &>(s_valLastBlob.data);
    if (sameVal) return;

    uint32_t now = millisNow();
    if (s_valSaved && s_valLastMs && now - s_valLastMs < CACHE_SAVE_INTERVAL_MS) return;

    if (nvsSaveBlob("cval", &vb, sizeof(vb))) {
        s_valLastBlob = vb;
        s_valSaved = true;
        s_valErased = false;
        s_valLastMs = nonZero(now);
    }
}
