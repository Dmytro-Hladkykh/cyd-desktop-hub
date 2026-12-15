#include "web_portal.h"
#include "crash_log.h"
#include "storage.h"
#include <Arduino.h>
#include <ArduinoJson.h>
#include <DNSServer.h>
#include <Update.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <esp_http_server.h>
#include <esp_random.h>
#include <lwip/sockets.h>
#include <math.h>
#include <unistd.h>
#include "web_page_gz.h"

static httpd_handle_t s_httpd = nullptr;
static volatile int s_wsFd = -1;
static volatile int s_wsSlot = -1;
static volatile bool s_apMode = false;
static DNSServer s_dns;
static bool s_dnsStarted = false;
static WiFiUDP s_udp;
static bool s_udpStarted = false;

static bool s_wifiSaved = false;
static char s_savedSsid[33] = "";
static char s_savedPass[65] = "";

static const char *const CT_JSON = "application/json";
static const char *const DISCOVERY_MAGIC = "CYDHUB?";
static const size_t MAX_HTTP_BODY = 2048;
static const size_t MAX_WS_FRAME = 8192;
static const uint32_t BODY_DEADLINE_MS = 3000UL;
static const uint32_t WS_STALE_MS = 45000UL;
static const uint32_t OTA_DEADLINE_MS = 120000UL;

// Single-threaded httpd task shared scratch buffer (HTTP body, WS frame, and OTA chunks never overlap).
static uint8_t s_wsBuf[MAX_WS_FRAME + 1];
static char *const s_httpBuf = (char *)s_wsBuf;

static bool constTimeEq(const char *a, const char *b, size_t len) {
    uint8_t diff = 0;
    for (size_t i = 0; i < len; ++i) diff |= (uint8_t)a[i] ^ (uint8_t)b[i];
    return diff == 0;
}

static size_t utf8CharLen(uint8_t lead) {
    if (lead < 0x80) return 1;
    if ((lead & 0xE0) == 0xC0) return 2;
    if ((lead & 0xF0) == 0xE0) return 3;
    if ((lead & 0xF8) == 0xF0) return 4;
    return 0;
}

static void sanitizeText(const char *src, char *dst, size_t cap) {
    if (!cap) return;
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 1 < cap; ++i) {
        unsigned char c = (unsigned char)src[i];
        if (c >= 0x20 && c != 0x7F) dst[j++] = (char)c;
    }
    while (j > 0) {
        size_t k = j - 1;
        while (k > 0 && ((unsigned char)dst[k] & 0xC0) == 0x80) --k;
        size_t need = utf8CharLen((uint8_t)dst[k]);
        if (need == 0 || (j - k) < need) j = k;
        else break;
    }
    dst[j] = '\0';
}

static void boardId(char out[13]) {
    uint8_t mac[6];
    WiFi.macAddress(mac);
    snprintf(out, 13, "%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

static void setApiHeaders(httpd_req_t *req) {
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_type(req, CT_JSON);
}

static esp_err_t sendOk(httpd_req_t *req) {
    setApiHeaders(req);
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

static esp_err_t sendErr(httpd_req_t *req, const char *status, const char *err = nullptr) {
    httpd_resp_set_status(req, status);
    setApiHeaders(req);
    if (err) {
        char buf[64];
        snprintf(buf, sizeof(buf), "{\"ok\":false,\"error\":\"%s\"}", err);
        return httpd_resp_sendstr(req, buf);
    }
    return httpd_resp_sendstr(req, "{\"ok\":false}");
}

class ChunkedJsonSink : public Print {
public:
    explicit ChunkedJsonSink(httpd_req_t *req) : _req(req) {}
    size_t write(uint8_t b) override {
        if (_err != ESP_OK) return 0;
        _buf[_pos++] = (char)b;
        if (_pos == sizeof(_buf)) flushBuf();
        return 1;
    }
    size_t write(const uint8_t *buf, size_t size) override {
        if (_err != ESP_OK) return 0;
        size_t sent = 0;
        while (sent < size && _err == ESP_OK) {
            size_t room = sizeof(_buf) - _pos;
            size_t take = (size - sent < room) ? (size - sent) : room;
            memcpy(_buf + _pos, buf + sent, take);
            _pos += take;
            sent += take;
            if (_pos == sizeof(_buf)) flushBuf();
        }
        return sent;
    }
    esp_err_t finish() {
        flushBuf();
        if (_err == ESP_OK) _err = httpd_resp_send_chunk(_req, nullptr, 0);
        return _err;
    }

private:
    void flushBuf() {
        if (!_pos || _err != ESP_OK) return;
        _err = httpd_resp_send_chunk(_req, _buf, _pos);
        _pos = 0;
    }
    httpd_req_t *_req;
    char _buf[256];
    size_t _pos = 0;
    esp_err_t _err = ESP_OK;
};

static esp_err_t sendJson(httpd_req_t *req, const JsonDocument &doc, const char *status = "200 OK") {
    httpd_resp_set_status(req, status);
    setApiHeaders(req);
    ChunkedJsonSink sink(req);
    serializeJson(doc, sink);
    return sink.finish();
}

static bool validHost(httpd_req_t *req, char *normOut, size_t cap) {
    char host[64] = "";
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK || !host[0]) return false;
    char *colon = strrchr(host, ':');
    if (colon) {
        if (strcmp(colon + 1, "80") != 0) return false;
        *colon = '\0';
    }
    char localIp[20];
    strlcpy(localIp, (s_apMode ? WiFi.softAPIP() : WiFi.localIP()).toString().c_str(), sizeof(localIp));
    bool ok = strcasecmp(host, localIp) == 0 ||
              (!s_apMode && (strcasecmp(host, HOSTNAME ".local") == 0 || strcasecmp(host, HOSTNAME) == 0));
    if (ok && normOut) strlcpy(normOut, host, cap);
    return ok;
}

static int tokenSlot(httpd_req_t *req) {
    char tok[TOKEN_LEN + 2] = "";
    if (httpd_req_get_hdr_value_str(req, "X-CYD-Token", tok, sizeof(tok)) != ESP_OK) return -1;
    if (strlen(tok) != TOKEN_LEN) return -1;
    int slot = -1;
    stateLock();
    for (int i = 0; i < MAX_PAIRED; ++i) {
        const char *stored = g_state.settings.paired[i].token;
        if (stored[0] && strlen(stored) == TOKEN_LEN && constTimeEq(tok, stored, TOKEN_LEN)) slot = i;
    }
    stateUnlock();
    return slot;
}

static bool sameOriginOk(httpd_req_t *req, bool requireUiHeader) {
    char normHost[64];
    if (!validHost(req, normHost, sizeof(normHost))) {
        sendErr(req, "403 Forbidden", "host");
        return false;
    }
    char origin[96] = "";
    esp_err_t oe = httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin));
    if (oe != ESP_ERR_NOT_FOUND) {
        char expect[80];
        snprintf(expect, sizeof(expect), "http://%s", normHost);
        char rawHost[64] = "";
        httpd_req_get_hdr_value_str(req, "Host", rawHost, sizeof(rawHost));
        char expectRaw[80];
        snprintf(expectRaw, sizeof(expectRaw), "http://%s", rawHost);
        if (oe != ESP_OK || (strcasecmp(origin, expect) != 0 && strcasecmp(origin, expectRaw) != 0)) {
            sendErr(req, "403 Forbidden", "origin");
            return false;
        }
    }
    if (requireUiHeader) {
        char uiHdr[8] = "";
        if (httpd_req_get_hdr_value_str(req, "X-CYD-UI", uiHdr, sizeof(uiHdr)) != ESP_OK || strcmp(uiHdr, "1") != 0) {
            sendErr(req, "403 Forbidden", "csrf");
            return false;
        }
    }
    return true;
}

static bool authedOrUi(httpd_req_t *req) {
    if (tokenSlot(req) >= 0) return true;
    return sameOriginOk(req, true);
}

// Total wall-clock deadline prevents slowloris clients from stalling the httpd task.
static int readHttpBody(httpd_req_t *req, char *dst, size_t maxLen) {
    size_t want = req->content_len;
    if (want > maxLen) return -2;
    size_t got = 0;
    uint32_t t0 = millis();
    while (got < want) {
        if (millis() - t0 > BODY_DEADLINE_MS) return -1;
        int r = httpd_req_recv(req, dst + got, want - got);
        if (r > 0) {
            got += (size_t)r;
        } else if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        } else {
            return -1;
        }
    }
    dst[got] = '\0';
    return (int)got;
}

static bool parseHexColor(const char *s, uint32_t &out) {
    if (!s) return false;
    if (*s == '#') ++s;
    if (strlen(s) != 6) return false;
    uint32_t v = 0;
    for (int i = 0; i < 6; ++i) {
        char c = s[i];
        uint8_t d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = 10 + (c - 'a');
        else if (c >= 'A' && c <= 'F') d = 10 + (c - 'A');
        else return false;
        v = (v << 4) | d;
    }
    out = v;
    return true;
}

static bool validMacroAction(const char *a) {
    if (!a || !a[0]) return true;
    return strncmp(a, "hotkey:", 7) == 0 ||
           strncmp(a, "media:", 6) == 0 ||
           strcmp(a, "sys:mic_mute") == 0 ||
           strcmp(a, "discord:mute") == 0 ||
           strcmp(a, "discord:deafen") == 0 ||
           strncmp(a, "url:https://", 12) == 0 ||
           strncmp(a, "url:http://", 11) == 0;
}

static bool liveEqual(const LiveData &a, const LiveData &b) {
    if (a.active != b.active || a.pregame != b.pregame || a.ally != b.ally || a.enemy != b.enemy || a.n != b.n) return false;
    if (strcmp(a.map, b.map) != 0 || strcmp(a.mode, b.mode) != 0) return false;
    for (uint8_t i = 0; i < a.n; ++i) {
        const LivePlayer &x = a.p[i], &y = b.p[i];
        if (x.tier != y.tier || x.peak != y.peak || x.ally != y.ally || x.me != y.me) return false;
        if (fabsf(x.kd - y.kd) > 1e-3f) return false;
        if (strcmp(x.agent, y.agent) != 0) return false;
    }
    return true;
}

static bool mediaEqual(const MediaData &a, const MediaData &b) {
    return a.valid == b.valid && a.playing == b.playing && a.pos == b.pos && a.dur == b.dur &&
           strcmp(a.title, b.title) == 0 && strcmp(a.artist, b.artist) == 0;
}

static bool pcIngestDoc(const JsonDocument &doc, bool viaSerial) {
    if (!doc["cpu"].is<float>() && !doc["ram"].is<float>()) return false;

    stateLock();
    PcData &p = g_state.pc;
    float fcpu = doc["cpu"] | 0.0f;
    float fcpuT = doc["cpu_t"] | 0.0f;
    float fg = doc["gpu"] | -1.0f;
    float fgpuT = doc["gpu_t"] | 0.0f;
    float fram = doc["ram"] | 0.0f;
    float fup = doc["net_up"] | -1.0f;
    float fdn = doc["net_down"] | -1.0f;
    p.cpu = isfinite(fcpu) ? constrain(fcpu, 0.0f, 100.0f) : 0.0f;
    p.cpuT = isfinite(fcpuT) ? constrain(fcpuT, 0.0f, 150.0f) : 0.0f;
    p.cpuTApprox = doc["cpu_t_approx"] | false;
    p.gpu = (!isfinite(fg) || fg < 0.0f) ? -1.0f : constrain(fg, 0.0f, 100.0f);
    p.gpuT = isfinite(fgpuT) ? constrain(fgpuT, 0.0f, 150.0f) : 0.0f;
    p.ram = isfinite(fram) ? constrain(fram, 0.0f, 100.0f) : 0.0f;
    sanitizeText(doc["ram_gb"] | "", p.ramGb, sizeof(p.ramGb));
    p.netUp = (isfinite(fup) && fup >= 0.0f) ? min(fup, 10000000.0f) : -1.0f;
    p.netDown = (isfinite(fdn) && fdn >= 0.0f) ? min(fdn, 10000000.0f) : -1.0f;
    p.lastRxMs = millis();
    if (p.lastRxMs == 0) p.lastRxMs = 1;
    p.viaSerial = viaSerial;
    p.gameValorant = strcasecmp(doc["game"] | "", "valorant") == 0;
    if (doc["audio_muted"].is<bool>()) { p.audioMuted = doc["audio_muted"].as<bool>(); p.hasAudioState = true; }
    if (doc["mic_muted"].is<bool>()) { p.micMuted = doc["mic_muted"].as<bool>(); p.hasMicState = true; }
    p.hasDiscordState = doc["discord_mute"].is<bool>() && doc["discord_deaf"].is<bool>();
    if (p.hasDiscordState) {
        p.discordMute = doc["discord_mute"].as<bool>();
        p.discordDeaf = doc["discord_deaf"].as<bool>();
    }

    LiveData lv = {};
    JsonObjectConst jl = doc["live"];
    if (!jl.isNull()) {
        const char *st = jl["state"] | "";
        lv.active = true;
        lv.pregame = strcmp(st, "PREGAME") == 0;
        sanitizeText(jl["map"] | "", lv.map, sizeof(lv.map));
        sanitizeText(jl["mode"] | "", lv.mode, sizeof(lv.mode));
        lv.ally = constrain(jl["ally"] | 0, 0, 99);
        lv.enemy = constrain(jl["enemy"] | 0, 0, 99);
        for (JsonObjectConst jp : jl["players"].as<JsonArrayConst>()) {
            if (lv.n >= MAX_LIVE_PLAYERS) break;
            LivePlayer &pl = lv.p[lv.n++];
            sanitizeText(jp["a"] | "", pl.agent, sizeof(pl.agent));
            float fkd = jp["k"] | -1.0f;
            pl.kd = isfinite(fkd) ? constrain(fkd, -2.0f, 99.9f) : -1.0f;
            pl.tier = constrain(jp["r"] | 0, 0, MAX_VAL_TIER);
            pl.peak = constrain(jp["p"] | 0, 0, MAX_VAL_TIER);
            pl.ally = (jp["t"] | 0) == 0;
            pl.me = (jp["me"] | 0) != 0;
        }
    }
    if (!liveEqual(lv, g_state.live)) {
        g_state.live = lv;
        g_state.dirtyLive = true;
    }

    MediaData md = {};
    JsonObjectConst jm = doc["media"];
    if (!jm.isNull()) {
        const char *ttl = jm["title"] | "";
        if (ttl[0]) {
            md.valid = true;
            md.playing = jm["playing"] | false;
            sanitizeText(ttl, md.title, sizeof(md.title));
            sanitizeText(jm["artist"] | "", md.artist, sizeof(md.artist));
            md.pos = (uint16_t)constrain(jm["pos"] | 0, 0, MAX_MEDIA_SEC);
            md.dur = (uint16_t)constrain(jm["dur"] | 0, 0, MAX_MEDIA_SEC);
        }
    }
    if (!mediaEqual(md, g_state.media)) {
        bool wasValid = g_state.media.valid;
        g_state.media = md;
        g_state.dirtyMedia = true;
        if (wasValid && !md.valid && g_state.mediaArtValid) {
            g_state.mediaArtValid = false;
            g_state.dirtyMediaArt = true;
        }
    }

    static uint32_t s_lastTempHistMs = 0;
    uint32_t nowMs = millis();
    if (!s_lastTempHistMs || nowMs - s_lastTempHistMs >= TEMP_HIST_INTERVAL_MS) {
        s_lastTempHistMs = nowMs;
        TempHistory &th = g_state.tempHist;
        th.cpu[th.head] = (uint8_t)constrain((int)lroundf(p.cpuT), 0, 120);
        th.gpu[th.head] = (uint8_t)constrain((int)lroundf(p.gpuT), 0, 120);
        th.head = (th.head + 1) % TEMP_HIST_LEN;
        if (th.count < TEMP_HIST_LEN) th.count++;
    }

    uint8_t newMask = g_state.macroActiveMask;
    for (int i = 0; i < MACRO_COUNT; ++i) {
        const MacroSlot &ms = g_state.settings.macros[i];
        if (!ms.toggle) continue;
        bool hasPc = false, pcVal = false;
        if (strcmp(ms.action, "media:mute") == 0 && p.hasAudioState) {
            hasPc = true; pcVal = p.audioMuted;
        } else if (strcmp(ms.action, "sys:mic_mute") == 0 && p.hasMicState) {
            hasPc = true; pcVal = p.micMuted;
        } else if (strcmp(ms.action, "discord:mute") == 0 && p.hasDiscordState) {
            hasPc = true; pcVal = p.discordMute;
        } else if (strcmp(ms.action, "discord:deafen") == 0 && p.hasDiscordState) {
            hasPc = true; pcVal = p.discordDeaf;
        } else if (strcmp(ms.action, "media:play_pause") == 0) {
            hasPc = true; pcVal = md.valid && md.playing;
        }
        if (!hasPc) continue;
        uint8_t bit = (uint8_t)(1U << i);
        bool curVal = (g_state.macroActiveMask & bit) != 0;
        bool holding = g_state.macroHoldUntil[i] && (int32_t)(g_state.macroHoldUntil[i] - nowMs) > 0;
        if (holding) {
            if (pcVal == curVal) g_state.macroHoldUntil[i] = 0;
            continue;
        }
        g_state.macroHoldUntil[i] = 0;
        if (pcVal) newMask |= bit; else newMask &= (uint8_t)~bit;
    }
    if (newMask != g_state.macroActiveMask) {
        g_state.macroActiveMask = newMask;
        g_state.dirtyMacroState = true;
    }

    g_state.dirtyPc = true;
    stateUnlock();
    return true;
}

bool pcIngestJson(const char *json, size_t len, bool viaSerial) {
    if (!json || len == 0 || len > MAX_WS_FRAME) return false;
    JsonDocument doc;
    if (deserializeJson(doc, json, len)) return false;
    return pcIngestDoc(doc, viaSerial);
}

static void ingestWeatherDoc(const JsonDocument &doc) {
    WeatherData w = {};
    w.valid = doc["valid"] | false;
    float temp = doc["temp"] | 0.0f;
    float feels = doc["feels"] | 0.0f;
    float wind = doc["wind"] | 0.0f;
    w.temp = isfinite(temp) ? temp : 0.0f;
    w.feels = isfinite(feels) ? feels : 0.0f;
    w.humidity = constrain(doc["humidity"] | 0, 0, 100);
    w.wind = isfinite(wind) ? max(0.0f, wind) : 0.0f;
    w.code = doc["code"] | 0;
    w.isDay = doc["is_day"] | true;
    sanitizeText(doc["error"] | "", w.error, sizeof(w.error));
    JsonArrayConst days = doc["days"].as<JsonArrayConst>();
    for (int i = 0; i < 3; ++i) {
        if (i < (int)days.size()) {
            JsonObjectConst d = days[i];
            w.days[i].wday = (int8_t)constrain(d["wday"] | -1, -1, 6);
            w.days[i].code = d["code"] | 0;
            float tmin = d["tmin"] | 0.0f;
            float tmax = d["tmax"] | 0.0f;
            w.days[i].tmin = isfinite(tmin) ? tmin : 0.0f;
            w.days[i].tmax = isfinite(tmax) ? tmax : 0.0f;
        } else {
            w.days[i].wday = -1;
        }
    }
    stateLock();
    if (w.valid || !g_state.weather.valid) g_state.weather = w;
    else strlcpy(g_state.weather.error, w.error, sizeof(g_state.weather.error));
    if (w.valid) {
        uint32_t now = millis();
        g_state.weatherPcMs = now ? now : 1;
    }
    g_state.dirtyWeather = true;
    stateUnlock();
}

static void ingestValorantDoc(const JsonDocument &doc) {
    if (doc["busy"].is<bool>() && doc["busy"].as<bool>()) {
        stateLock();
        g_state.valorantBusy = true;
        g_state.dirtyValorant = true;
        stateUnlock();
        return;
    }
    ValorantData v = {};
    v.configured = doc["cfg"] | false;
    v.valid = doc["valid"] | false;
    sanitizeText(doc["rank"] | "UNRATED", v.rank, sizeof(v.rank));
    v.tier = constrain(doc["tier"] | 0, 0, MAX_VAL_TIER);
    v.rr = constrain(doc["rr"] | 0, 0, 2000);
    v.lastChange = constrain(doc["last_change"] | 0, -200, 200);
    v.hasMatches = doc["has_matches"] | false;
    float kd = doc["kd"] | 0.0f;
    float hs = doc["hs"] | 0.0f;
    v.kd = isfinite(kd) ? constrain(kd, 0.0f, 99.9f) : 0.0f;
    v.hsPct = isfinite(hs) ? constrain(hs, 0.0f, 100.0f) : 0.0f;
    v.winrate = constrain(doc["wr"] | 0, 0, 100);
    v.sessW = constrain(doc["sw"] | 0, 0, 99);
    v.sessL = constrain(doc["sl"] | 0, 0, 99);
    v.sessValid = doc["svalid"] | false;
    v.sessRR = constrain(doc["srr"] | 0, -9999, 9999);
    v.sessRRValid = doc["srr_valid"] | false;
    v.actDelta = (int16_t)constrain(doc["act_delta"] | 0, -9999, 9999);
    sanitizeText(doc["error"] | "", v.error, sizeof(v.error));
    JsonArrayConst l5 = doc["last5"].as<JsonArrayConst>();
    for (int i = 0; i < 5; ++i) v.last5[i] = (i < (int)l5.size()) ? (int8_t)(l5[i] | -1) : -1;
    JsonArrayConst hist = doc["rr_hist"].as<JsonArrayConst>();
    int n = min((int)hist.size(), RR_HIST_LEN);
    v.rrHistN = (uint8_t)n;
    for (int i = 0; i < n; ++i) v.rrHist[i] = (int16_t)constrain(hist[i] | 0, 0, 30000);
    uint32_t now = millis();
    v.updatedMs = now ? now : 1;

    stateLock();
    if (v.valid || !v.configured) g_state.val = v;
    else {
        g_state.val.configured = v.configured;
        strlcpy(g_state.val.error, v.error, sizeof(g_state.val.error));
        g_state.val.updatedMs = v.updatedMs;
    }
    g_state.valorantBusy = false;
    g_state.dirtyValorant = true;
    stateUnlock();
}

static void ingestTickersDoc(const JsonDocument &doc) {
    TickerData td = {};
    JsonArrayConst arr = doc["items"].as<JsonArrayConst>();
    bool anyOk = false;
    for (int i = 0; i < TICKER_COUNT && i < (int)arr.size(); ++i) {
        JsonObjectConst o = arr[i];
        TickerItem &it = td.items[i];
        sanitizeText(o["id"] | "", it.id, sizeof(it.id));
        it.valid = o["valid"] | false;
        it.isFiat = o["fiat"] | false;
        float price = o["price"] | 0.0f;
        float chg = o["chg"] | 0.0f;
        it.price = isfinite(price) ? price : 0.0f;
        it.change24h = isfinite(chg) ? chg : 0.0f;
        it.hasChange = o["has_chg"] | false;
        JsonArrayConst h = o["hist"].as<JsonArrayConst>();
        int hn = min((int)h.size(), TICKER_HIST_LEN);
        it.histN = (uint8_t)hn;
        for (int k = 0; k < hn; ++k) {
            float v = h[k] | it.price;
            it.hist[k] = isfinite(v) ? v : it.price;
        }
        if (it.valid) anyOk = true;
    }
    stateLock();
    if (anyOk) {
        for (int i = 0; i < TICKER_COUNT; ++i) {
            if (strcmp(td.items[i].id, g_state.settings.tickers[i]) != 0) continue;
            if (td.items[i].valid) {
                if (td.items[i].histN == 0 && g_state.tickers.items[i].histN > 0 &&
                    strcmp(g_state.tickers.items[i].id, td.items[i].id) == 0) {
                    memcpy(td.items[i].hist, g_state.tickers.items[i].hist, sizeof(td.items[i].hist));
                    td.items[i].histN = g_state.tickers.items[i].histN;
                }
                g_state.tickers.items[i] = td.items[i];
            }
        }
        g_state.tickers.error = false;
        uint32_t now = millis();
        g_state.tickersPcMs = now ? now : 1;
    } else {
        g_state.tickers.error = true;
    }
    g_state.dirtyTickers = true;
    stateUnlock();
}

static void fillSettingsJson(JsonObject js, const UserSettings &s, uint8_t iconMask) {
    js["city"] = s.city;
    js["lat"] = serialized(String(s.lat, 4));
    js["lon"] = serialized(String(s.lon, 4));
    js["tz"] = s.tz;
    js["brightness"] = s.brightness;
    js["autodim"] = s.autoDim;
    js["autoswitch"] = s.autoSwitch;
    js["lang"] = s.lang == 1 ? "uk" : "en";
    js["enemy_stats"] = s.showEnemyStats;
    js["rotation"] = s.rotation;
    js["night_clock"] = s.nightClock;
    js["pc_off_clock"] = s.pcOffClock;
    js["night_brightness"] = s.nightBrightness;
    js["theme"] = s.theme;
    JsonArray cc = js["custom_colors"].to<JsonArray>();
    for (int i = 0; i < CUSTOM_COLOR_COUNT; ++i) {
        char hx[8];
        snprintf(hx, sizeof(hx), "#%06lx", (unsigned long)(s.customColors[i] & 0xFFFFFF));
        cc.add(hx);
    }
    JsonArray scr = js["screens"].to<JsonArray>();
    for (int i = 0; i < SCREEN_COUNT; ++i) {
        JsonObject o = scr.add<JsonObject>();
        uint8_t id = s.screenOrder[i];
        o["id"] = id;
        o["on"] = screenEnabled(s, id);
    }
    JsonArray tks = js["tickers"].to<JsonArray>();
    for (int i = 0; i < TICKER_COUNT; ++i) tks.add(s.tickers[i]);
    JsonArray mcs = js["macros"].to<JsonArray>();
    for (int i = 0; i < MACRO_COUNT; ++i) {
        JsonObject o = mcs.add<JsonObject>();
        o["action"] = s.macros[i].action;
        o["icon"] = s.macros[i].icon;
        o["color"] = s.macros[i].color;
        o["toggle"] = s.macros[i].toggle != 0;
        o["has_icon"] = (iconMask & (1U << i)) != 0;
    }
}

static bool applySettingsDoc(const JsonDocument &doc) {
    bool preview = doc["preview"] | false;
    uint32_t parsedColors[CUSTOM_COLOR_COUNT];
    bool hasColors = false;
    if (doc["custom_colors"].is<JsonArrayConst>()) {
        JsonArrayConst arr = doc["custom_colors"].as<JsonArrayConst>();
        if ((int)arr.size() != CUSTOM_COLOR_COUNT) return false;
        for (int i = 0; i < CUSTOM_COLOR_COUNT; ++i) {
            if (!arr[i].is<const char *>() || !parseHexColor(arr[i].as<const char *>(), parsedColors[i])) return false;
        }
        hasColors = true;
    }
    uint8_t parsedOrd[SCREEN_COUNT];
    uint8_t parsedMask = 0;
    bool hasScreens = false, hasTickers = false, hasMacros = false, hasLat = false, hasLon = false;
    char parsedTickers[TICKER_COUNT][12];
    MacroSlot parsedMacros[MACRO_COUNT];
    float parsedLat = 0.0f, parsedLon = 0.0f;

    if (!preview) {
        if (doc["screens"].is<JsonArrayConst>()) {
            JsonArrayConst arr = doc["screens"].as<JsonArrayConst>();
            if ((int)arr.size() != SCREEN_COUNT) return false;
            for (int i = 0; i < SCREEN_COUNT; ++i) {
                int id = arr[i]["id"] | -1;
                bool on = arr[i]["on"] | false;
                if (id < 0 || id >= SCREEN_COUNT) return false;
                parsedOrd[i] = (uint8_t)id;
                if (on) parsedMask |= (uint8_t)(1U << id);
            }
            if (!screenOrderValid(parsedOrd) || parsedMask == 0) return false;
            hasScreens = true;
        }
        if (doc["lat"].is<float>()) {
            parsedLat = doc["lat"].as<float>();
            if (!isfinite(parsedLat) || parsedLat < -90.0f || parsedLat > 90.0f) return false;
            hasLat = true;
        }
        if (doc["lon"].is<float>()) {
            parsedLon = doc["lon"].as<float>();
            if (!isfinite(parsedLon) || parsedLon < -180.0f || parsedLon > 180.0f) return false;
            hasLon = true;
        }
        if (doc["tickers"].is<JsonArrayConst>()) {
            JsonArrayConst arr = doc["tickers"].as<JsonArrayConst>();
            if ((int)arr.size() != TICKER_COUNT) return false;
            for (int i = 0; i < TICKER_COUNT; ++i) {
                if (!arr[i].is<const char *>() || !validTickerId(arr[i].as<const char *>())) return false;
                strlcpy(parsedTickers[i], arr[i].as<const char *>(), sizeof(parsedTickers[i]));
            }
            hasTickers = true;
        }
        if (doc["macros"].is<JsonArrayConst>()) {
            JsonArrayConst arr = doc["macros"].as<JsonArrayConst>();
            if ((int)arr.size() != MACRO_COUNT) return false;
            memset(parsedMacros, 0, sizeof(parsedMacros));
            for (int i = 0; i < MACRO_COUNT; ++i) {
                sanitizeText(arr[i]["action"] | "", parsedMacros[i].action, sizeof(parsedMacros[i].action));
                if (!validMacroAction(parsedMacros[i].action)) return false;
                parsedMacros[i].icon = (uint8_t)constrain(arr[i]["icon"] | 0, 0, MACRO_ICON_COUNT - 1);
                parsedMacros[i].color = (uint8_t)constrain(arr[i]["color"] | (i % MACRO_COLOR_COUNT), 0, MACRO_COLOR_COUNT - 1);
                parsedMacros[i].toggle = (arr[i]["toggle"] | false) ? 1 : 0;
            }
            hasMacros = true;
        }
    }

    bool locChanged = false;
    stateLock();
    UserSettings &s = g_state.settings;
    if (doc["brightness"].is<int>()) s.brightness = constrain(doc["brightness"].as<int>(), BRIGHTNESS_MIN, BRIGHTNESS_MAX);
    if (doc["night_brightness"].is<int>())
        s.nightBrightness = constrain(doc["night_brightness"].as<int>(), NIGHT_BRIGHTNESS_MIN, NIGHT_BRIGHTNESS_MAX);
    if (doc["theme"].is<int>()) s.theme = (uint8_t)constrain(doc["theme"].as<int>(), 0, THEME_COUNT - 1);
    if (hasColors) memcpy(s.customColors, parsedColors, sizeof(parsedColors));
    if (!preview) {
        if (doc["city"].is<const char *>()) {
            char clean[sizeof(s.city)];
            sanitizeText(doc["city"].as<const char *>(), clean, sizeof(clean));
            if (strcmp(s.city, clean) != 0) { strlcpy(s.city, clean, sizeof(s.city)); locChanged = true; }
        }
        if (hasLat && fabsf(parsedLat - s.lat) > 1e-5f) { s.lat = parsedLat; locChanged = true; }
        if (hasLon && fabsf(parsedLon - s.lon) > 1e-5f) { s.lon = parsedLon; locChanged = true; }
        if (doc["tz"].is<const char *>()) sanitizeText(doc["tz"].as<const char *>(), s.tz, sizeof(s.tz));
        if (doc["autodim"].is<bool>()) s.autoDim = doc["autodim"];
        if (doc["autoswitch"].is<bool>()) s.autoSwitch = doc["autoswitch"];
        if (doc["lang"].is<const char *>()) s.lang = strcmp(doc["lang"].as<const char *>(), "uk") == 0 ? 1 : 0;
        if (doc["enemy_stats"].is<bool>()) {
            s.showEnemyStats = doc["enemy_stats"];
            g_state.dirtyLive = true;
        }
        if (hasScreens) {
            bool liveWasOn = screenEnabled(s, SCR_LIVE);
            memcpy(s.screenOrder, parsedOrd, sizeof(parsedOrd));
            s.screenMask = parsedMask;
            if (liveWasOn && !screenEnabled(s, SCR_LIVE)) {
                memset(&g_state.live, 0, sizeof(g_state.live));
                g_state.dirtyLive = true;
            }
        }
        if (hasTickers) {
            bool tkDiff = false;
            for (int i = 0; i < TICKER_COUNT; ++i) {
                if (strcmp(s.tickers[i], parsedTickers[i]) != 0) {
                    strlcpy(s.tickers[i], parsedTickers[i], sizeof(s.tickers[i]));
                    memset(&g_state.tickers.items[i], 0, sizeof(TickerItem));
                    strlcpy(g_state.tickers.items[i].id, parsedTickers[i], sizeof(g_state.tickers.items[i].id));
                    tkDiff = true;
                }
            }
            if (tkDiff) {
                g_state.tickersPcMs = 0;
                g_state.forceTickers = true;
                g_state.dirtyTickers = true;
            }
        }
        if (hasMacros && memcmp(s.macros, parsedMacros, sizeof(parsedMacros)) != 0) {
            memcpy(s.macros, parsedMacros, sizeof(parsedMacros));
            for (int i = 0; i < MACRO_COUNT; ++i)
                if (!s.macros[i].toggle) g_state.macroActiveMask &= (uint8_t)~(1U << i);
            g_state.dirtyMacroState = true;
        }
        if (doc["rotation"].is<int>()) s.rotation = (uint8_t)constrain(doc["rotation"].as<int>(), 0, ROTATION_COUNT - 1);
        if (doc["night_clock"].is<bool>()) s.nightClock = doc["night_clock"];
        if (doc["pc_off_clock"].is<bool>()) s.pcOffClock = doc["pc_off_clock"];
        if (locChanged) {
            g_state.weatherPcMs = 0;
            g_state.forceWeather = true;
        }
    }
    g_state.dirtySettings = true;
    UserSettings copy = s;
    stateUnlock();
    return preview ? true : storageSave(copy);
}

#ifdef CONFIG_HTTPD_WS_SUPPORT
static void wsSendText(httpd_req_t *req, const char *txt, size_t len) {
    httpd_ws_frame_t resp = {};
    resp.type = HTTPD_WS_TYPE_TEXT;
    resp.payload = (uint8_t *)txt;
    resp.len = len;
    httpd_ws_send_frame(req, &resp);
}

static void wsSendSettings(httpd_req_t *req) {
    UserSettings s;
    uint8_t mask;
    stateLock();
    s = g_state.settings;
    mask = g_state.macroIconMask;
    stateUnlock();
    JsonDocument out;
    out["t"] = "settings";
    char id[13];
    boardId(id);
    out["id"] = id;
    out["fw"] = FW_VERSION;
    fillSettingsJson(out["settings"].to<JsonObject>(), s, mask);
    size_t n = serializeJson(out, (char *)s_wsBuf, MAX_WS_FRAME);
    wsSendText(req, (const char *)s_wsBuf, n);
}

static void wsFlushCmdsWork(void *) {
    int fd = s_wsFd;
    if (!s_httpd || fd < 0) return;
    char cmd[16];
    for (;;) {
        stateLock();
        bool has = popPendingCmd(cmd, sizeof(cmd));
        stateUnlock();
        if (!has) break;
        char payload[48];
        int n = snprintf(payload, sizeof(payload), "{\"t\":\"cmd\",\"cmd\":\"%s\"}", cmd);
        if (n <= 0 || n >= (int)sizeof(payload)) continue;
        httpd_ws_frame_t pkt = {};
        pkt.type = HTTPD_WS_TYPE_TEXT;
        pkt.payload = (uint8_t *)payload;
        pkt.len = (size_t)n;
        if (httpd_ws_send_frame_async(s_httpd, fd, &pkt) != ESP_OK) {
            httpd_sess_trigger_close(s_httpd, fd);
            break;
        }
    }
}

static esp_err_t handleWs(httpd_req_t *req) {
    if (req->method == HTTP_GET) {
        int slot = s_apMode ? -1 : tokenSlot(req);
        if (slot < 0) {
            // esp_http_server already sent 101 Switching Protocols; send explicit WS Close 4001
            // so the PC companion immediately unpairs instead of looping reconnects.
            uint8_t code[2] = {0x0F, 0xA1};  // 4001 big-endian
            httpd_ws_frame_t cl = {};
            cl.type = HTTPD_WS_TYPE_CLOSE;
            cl.payload = code;
            cl.len = sizeof(code);
            httpd_ws_send_frame(req, &cl);
            Serial.println("[ws] rejected unauthorized client (4001)");
            return ESP_FAIL;
        }
        int fd = httpd_req_to_sockfd(req);
        int prev = s_wsFd;
        if (prev >= 0 && prev != fd) httpd_sess_trigger_close(req->handle, prev);
        s_wsFd = fd;
        s_wsSlot = slot;
        stateLock();
        g_state.wsConnected = true;
        g_state.pc.lastRxMs = millis() ? millis() : 1;
        g_state.dirtyPc = true;
        stateUnlock();
        Serial.printf("[ws] PC connected (fd %d, slot %d)\n", fd, slot);
        wsSendSettings(req);
        return ESP_OK;
    }

    httpd_ws_frame_t pkt = {};
    pkt.type = HTTPD_WS_TYPE_TEXT;
    esp_err_t err = httpd_ws_recv_frame(req, &pkt, 0);
    if (err != ESP_OK) return err;

    if (pkt.len > MAX_WS_FRAME) {
        Serial.printf("[ws] frame too large (%u)\n", (unsigned)pkt.len);
        return ESP_FAIL;
    }
    pkt.payload = s_wsBuf;
    if (pkt.len > 0) {
        err = httpd_ws_recv_frame(req, &pkt, pkt.len);
        if (err != ESP_OK) return err;
    }
    s_wsBuf[pkt.len] = '\0';

    if (pkt.type == HTTPD_WS_TYPE_PING) {
        stateLock();
        g_state.pc.lastRxMs = millis() ? millis() : 1;
        stateUnlock();
        pkt.type = HTTPD_WS_TYPE_PONG;
        return httpd_ws_send_frame(req, &pkt);
    }
    if (pkt.type == HTTPD_WS_TYPE_CLOSE) return ESP_FAIL;
    if (pkt.type == HTTPD_WS_TYPE_PONG) {
        stateLock();
        g_state.pc.lastRxMs = millis() ? millis() : 1;
        stateUnlock();
        return ESP_OK;
    }

    if (pkt.type == HTTPD_WS_TYPE_BINARY) {
        if (pkt.len < 1) return ESP_OK;
        uint8_t op = s_wsBuf[0];
        if (op == 0x01) {
            if (pkt.len == 1) {
                stateLock();
                g_state.mediaArtValid = false;
                g_state.dirtyMediaArt = true;
                stateUnlock();
            } else if (pkt.len == 1 + MEDIA_ART_BYTES) {
                stateLock();
                memcpy(g_state.mediaArt, s_wsBuf + 1, MEDIA_ART_BYTES);
                g_state.mediaArtValid = true;
                g_state.dirtyMediaArt = true;
                stateUnlock();
            }
        } else if (op == 0x02 && pkt.len >= 2) {
            uint8_t slot = s_wsBuf[1];
            if (slot >= MACRO_COUNT) return ESP_OK;
            if (pkt.len == 2) {
                storageSaveMacroIcon(slot, nullptr);
                uint8_t *immediateFree = nullptr;
                stateLock();
                g_state.macroIconMask &= (uint8_t)~(1U << slot);
                // Defer free() to Core 1 after LVGL detaches the image descriptor pointer.
                // If macroIconsFree[slot] is already occupied, Core 1 still holds that older
                // buffer and has never seen macroIcons[slot], so macroIcons[slot] can be freed now.
                if (g_state.macroIcons[slot]) {
                    if (!g_state.macroIconsFree[slot]) g_state.macroIconsFree[slot] = g_state.macroIcons[slot];
                    else immediateFree = g_state.macroIcons[slot];
                    g_state.macroIcons[slot] = nullptr;
                }
                g_state.dirtyMacroIcons = true;
                stateUnlock();
                free(immediateFree);
            } else if (pkt.len == 2 + MACRO_ICON_BYTES) {
                if (storageSaveMacroIcon(slot, s_wsBuf + 2)) {
                    uint8_t *fresh = (uint8_t *)malloc(MACRO_ICON_BYTES);
                    if (fresh) {
                        memcpy(fresh, s_wsBuf + 2, MACRO_ICON_BYTES);
                        stateLock();
                        if (g_state.macroIcons[slot] && !g_state.macroIconsFree[slot]) {
                            g_state.macroIconsFree[slot] = g_state.macroIcons[slot];
                        } else if (g_state.macroIcons[slot]) {
                            // Overwrite in place only if a previous free is still pending on Core 1
                            memcpy(g_state.macroIcons[slot], fresh, MACRO_ICON_BYTES);
                            free(fresh);
                            fresh = nullptr;
                        }
                        if (fresh) g_state.macroIcons[slot] = fresh;
                        g_state.macroIconMask |= (uint8_t)(1U << slot);
                        g_state.dirtyMacroIcons = true;
                        stateUnlock();
                    }
                }
            }
        }
        return ESP_OK;
    }

    if (pkt.type == HTTPD_WS_TYPE_TEXT) {
        JsonDocument doc;
        if (deserializeJson(doc, (const char *)s_wsBuf, pkt.len)) return ESP_OK;
        const char *type = doc["t"] | "";
        if (strcmp(type, "pc") == 0) {
            pcIngestDoc(doc, false);
        } else if (strcmp(type, "weather") == 0) {
            ingestWeatherDoc(doc);
        } else if (strcmp(type, "val") == 0) {
            ingestValorantDoc(doc);
        } else if (strcmp(type, "tickers") == 0) {
            ingestTickersDoc(doc);
        } else if (strcmp(type, "settings") == 0) {
            bool ok = applySettingsDoc(doc);
            const char *ack = ok ? "{\"t\":\"ack\",\"ok\":true}" : "{\"t\":\"ack\",\"ok\":false}";
            wsSendText(req, ack, strlen(ack));
        } else if (strcmp(type, "get_settings") == 0) {
            wsSendSettings(req);
        } else if (strcmp(type, "cal") == 0) {
            g_state.startTouchCal = true;
        } else if (strcmp(type, "ping") == 0) {
            stateLock();
            g_state.pc.lastRxMs = millis() ? millis() : 1;
            stateUnlock();
            wsSendText(req, "{\"t\":\"pong\"}", 12);
        }
    }
    return ESP_OK;
}
#endif

// TCP keep-alive drops dead peers; httpd_config_t has no keep_alive_* fields in this ESP-IDF (4.4).
static esp_err_t onSessionOpen(httpd_handle_t, int fd) {
    int on = 1, idle = 15, interval = 5, count = 3;
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof(interval));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof(count));
    return ESP_OK;
}

static void onSessionClose(httpd_handle_t, int sockfd) {
    if (sockfd == s_wsFd) {
        s_wsFd = -1;
        s_wsSlot = -1;
        stateLock();
        g_state.wsConnected = false;
        g_state.valorantBusy = false;
        g_state.dirtyPc = true;
        g_state.dirtyValorant = true;
        stateUnlock();
        Serial.printf("[ws] PC disconnected (fd %d)\n", sockfd);
    }
    close(sockfd);
}

static esp_err_t handleIndex(httpd_req_t *req) {
    if (s_apMode && !validHost(req, nullptr, 0)) {
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", "http://" AP_IP "/");
        return httpd_resp_send(req, nullptr, 0);
    }
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(req, "Referrer-Policy", "no-referrer");
    httpd_resp_set_hdr(req, "Content-Security-Policy",
                       "default-src 'self'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, (const char *)WEB_INDEX_HTML_GZ, WEB_INDEX_HTML_GZ_LEN);
}

static esp_err_t handleState(httpd_req_t *req) {
    if (!validHost(req, nullptr, 0)) return sendErr(req, "403 Forbidden", "host");
    UserSettings s;
    bool pcOnline;
    int ldr;
    bool wsUp = webWsConnected();  // acquires stateLock() internally; must stay outside lock below
    stateLock();
    s = g_state.settings;
    pcOnline = wsUp || (g_state.pc.lastRxMs && millis() - g_state.pc.lastRxMs < PC_TIMEOUT_MS);
    ldr = g_state.ldrRaw;
    stateUnlock();

    JsonDocument doc;
    JsonObject st = doc["status"].to<JsonObject>();
    char id[13];
    boardId(id);
    st["id"] = id;
    st["ap"] = s_apMode;
    st["ip"] = (s_apMode ? WiFi.softAPIP() : WiFi.localIP()).toString();
    st["rssi"] = s_apMode ? 0 : WiFi.RSSI();
    st["wifi_drops"] = g_state.wifiDrops;
    if (g_state.wifiDrops) st["wifi_reason"] = WiFi.disconnectReasonName((wifi_err_reason_t)g_state.wifiLastReason);
    st["uptime"] = millis() / 1000;
    st["heap"] = ESP.getFreeHeap();
    st["pc"] = pcOnline;
    st["ldr"] = ldr;
    st["fw"] = FW_VERSION;
    st["proto"] = 2;
    crashLogToJson(st["crash"].to<JsonObject>());
    st["app_url"] = APP_RELEASES_URL;
    st["install_cmd"] = APP_INSTALL_CMD;

    if (!s_apMode) {
        JsonArray pcs = doc["paired"].to<JsonArray>();
        for (int i = 0; i < MAX_PAIRED; ++i) {
            if (!s.paired[i].token[0]) continue;
            JsonObject o = pcs.add<JsonObject>();
            o["slot"] = i;
            o["name"] = s.paired[i].name;
        }
    }
    return sendJson(req, doc);
}

static esp_err_t handleWifiScan(httpd_req_t *req) {
    if (!s_apMode || !validHost(req, nullptr, 0)) return sendErr(req, "403 Forbidden", "not_ap");
    int n = WiFi.scanNetworks(false, false);
    JsonDocument doc;
    JsonArray arr = doc.to<JsonArray>();
    for (int i = 0; i < n && arr.size() < 16; ++i) {
        String ssid = WiFi.SSID(i);
        if (!ssid.length()) continue;
        bool dup = false;
        for (JsonObject o : arr) {
            if (ssid == (o["ssid"] | "")) {
                if (WiFi.RSSI(i) > (o["rssi"] | -127)) o["rssi"] = WiFi.RSSI(i);
                dup = true;
                break;
            }
        }
        if (dup) continue;
        JsonObject o = arr.add<JsonObject>();
        o["ssid"] = ssid;
        o["rssi"] = WiFi.RSSI(i);
        o["enc"] = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
    }
    WiFi.scanDelete();
    return sendJson(req, doc);
}

static esp_err_t handleWifiSave(httpd_req_t *req) {
    if (!s_apMode || !sameOriginOk(req, true)) return s_apMode ? ESP_OK : sendErr(req, "403 Forbidden", "not_ap");
    int n = readHttpBody(req, s_httpBuf, 512);
    if (n <= 0) return sendErr(req, n == -2 ? "413 Payload Too Large" : "400 Bad Request");
    JsonDocument doc;
    if (deserializeJson(doc, s_httpBuf, n)) return sendErr(req, "400 Bad Request");
    const char *ssid = doc["ssid"] | "";
    const char *pass = doc["pass"] | "";
    if (!ssid[0] || strlen(ssid) > 32 || strlen(pass) > 64) return sendErr(req, "400 Bad Request", "bad_wifi");
    stateLock();
    strlcpy(s_savedSsid, ssid, sizeof(s_savedSsid));
    strlcpy(s_savedPass, pass, sizeof(s_savedPass));
    s_wifiSaved = true;
    stateUnlock();
    return sendOk(req);
}

static esp_err_t handlePairStart(httpd_req_t *req) {
    if (s_apMode) return sendErr(req, "403 Forbidden", "ap_mode");
    if (!sameOriginOk(req, false)) return ESP_OK;
    uint32_t now = millis();
    uint32_t ttlSec = PAIR_CODE_TTL_MS / 1000;
    stateLock();
    bool active = g_state.pairCode[0] && (int32_t)(g_state.pairUntil - now) > 0;
    if (g_state.pairCooldownUntil && (int32_t)(g_state.pairCooldownUntil - now) > 0) {
        if (active) {
            ttlSec = (uint32_t)((g_state.pairUntil - now) / 1000);
            stateUnlock();
            JsonDocument doc;
            doc["ok"] = true;
            doc["ttl"] = ttlSec;
            return sendJson(req, doc);
        }
        stateUnlock();
        return sendErr(req, "429 Too Many Requests", "cooldown");
    }
    snprintf(g_state.pairCode, sizeof(g_state.pairCode), "%04u", (unsigned)(esp_random() % 10000));
    g_state.pairUntil = now + PAIR_CODE_TTL_MS;
    if (!g_state.pairUntil) g_state.pairUntil = 1;
    g_state.pairCooldownUntil = now + PAIR_COOLDOWN_MS;
    if (!g_state.pairCooldownUntil) g_state.pairCooldownUntil = 1;
    g_state.pairTries = 0;
    g_state.dirtyPair = true;
    stateUnlock();
    JsonDocument doc;
    doc["ok"] = true;
    doc["ttl"] = ttlSec;
    return sendJson(req, doc);
}

static esp_err_t handlePair(httpd_req_t *req) {
    if (s_apMode) return sendErr(req, "403 Forbidden", "ap_mode");
    if (!sameOriginOk(req, false)) return ESP_OK;
    int n = readHttpBody(req, s_httpBuf, 512);
    if (n <= 0) return sendErr(req, n == -2 ? "413 Payload Too Large" : "400 Bad Request");
    JsonDocument body;
    if (deserializeJson(body, s_httpBuf, n)) return sendErr(req, "400 Bad Request");
    const char *code = body["code"] | "";
    char name[24];
    sanitizeText(body["name"] | "PC", name, sizeof(name));
    if (!name[0]) strlcpy(name, "PC", sizeof(name));

    uint32_t now = millis();
    stateLock();
    bool active = g_state.pairCode[0] && (int32_t)(g_state.pairUntil - now) > 0;
    bool match = active && g_state.pairTries < PAIR_MAX_TRIES && strlen(code) == PAIR_CODE_LEN &&
                 constTimeEq(code, g_state.pairCode, PAIR_CODE_LEN);
    if (active && !match && ++g_state.pairTries >= PAIR_MAX_TRIES) {
        g_state.pairCode[0] = '\0';
        g_state.pairCooldownUntil = now + PAIR_LOCKOUT_MS;
        if (!g_state.pairCooldownUntil) g_state.pairCooldownUntil = 1;
        g_state.dirtyPair = true;
    }
    if (!match) {
        stateUnlock();
        return sendErr(req, "403 Forbidden", active ? "wrong_code" : "no_code");
    }

    UserSettings &s = g_state.settings;
    int slot = -1;
    for (int i = 0; i < MAX_PAIRED && slot < 0; ++i)
        if (s.paired[i].token[0] && strcmp(s.paired[i].name, name) == 0) slot = i;
    for (int i = 0; i < MAX_PAIRED && slot < 0; ++i)
        if (!s.paired[i].token[0]) slot = i;
    int evictWsFd = -1;
    if (slot < 0) {
        for (int i = 0; i + 1 < MAX_PAIRED; ++i) s.paired[i] = s.paired[i + 1];
        slot = MAX_PAIRED - 1;
        if (s_wsSlot == 0) evictWsFd = s_wsFd;
        else if (s_wsSlot > 0) s_wsSlot--;
    }
    for (int i = 0; i < TOKEN_LEN; i += 8) snprintf(s.paired[slot].token + i, 9, "%08lx", (unsigned long)esp_random());
    strlcpy(s.paired[slot].name, name, sizeof(s.paired[slot].name));
    char token[TOKEN_LEN + 1];
    strlcpy(token, s.paired[slot].token, sizeof(token));
    g_state.pairCode[0] = '\0';
    g_state.pairCooldownUntil = 0;
    g_state.dirtyPair = true;
    UserSettings copy = s;
    stateUnlock();
    if (!storageSave(copy)) return sendErr(req, "500 Internal Server Error", "nvs");
    if (evictWsFd >= 0) httpd_sess_trigger_close(req->handle, evictWsFd);

    char id[13];
    boardId(id);
    JsonDocument doc;
    doc["ok"] = true;
    doc["token"] = token;
    doc["id"] = id;
    doc["name"] = HOSTNAME;
    return sendJson(req, doc);
}

static esp_err_t handleUnpair(httpd_req_t *req) {
    if (s_apMode) return sendErr(req, "403 Forbidden", "ap_mode");
    if (!authedOrUi(req)) return ESP_OK;
    int n = readHttpBody(req, s_httpBuf, 256);
    if (n <= 0) return sendErr(req, n == -2 ? "413 Payload Too Large" : "400 Bad Request");
    JsonDocument body;
    if (deserializeJson(body, s_httpBuf, n)) return sendErr(req, "400 Bad Request");
    bool all = body["all"] | false;
    int slot = body["slot"].is<int>() ? body["slot"].as<int>() : -1;
    if (!all && (slot < 0 || slot >= MAX_PAIRED)) return sendErr(req, "400 Bad Request", "bad_slot");
    stateLock();
    for (int i = 0; i < MAX_PAIRED; ++i)
        if (all || slot == i) memset(&g_state.settings.paired[i], 0, sizeof(PairedPc));
    UserSettings copy = g_state.settings;
    stateUnlock();
    if (!storageSave(copy)) return sendErr(req, "500 Internal Server Error", "nvs");
    if (s_wsFd >= 0 && (all || slot == s_wsSlot)) httpd_sess_trigger_close(req->handle, s_wsFd);
    return sendOk(req);
}

static esp_err_t handleOta(httpd_req_t *req) {
    if (s_apMode) return sendErr(req, "403 Forbidden", "ap_mode");
    if (!authedOrUi(req)) return ESP_OK;
    size_t total = req->content_len;
    if (total == 0 || total > OTA_MAX_SIZE) {
        httpd_resp_set_hdr(req, "Connection", "close");
        return sendErr(req, "413 Payload Too Large", "bad_size");
    }

    g_state.otaBusy = true;
    g_state.otaPct = 0;
    size_t written = 0;
    bool started = false;
    const char *errCode = nullptr;
    int timeouts = 0;
    uint32_t t0 = millis();

    while (written < total) {
        if (millis() - t0 > OTA_DEADLINE_MS) { errCode = "timeout"; break; }
        size_t take = min((size_t)1024, total - written);
        int r = httpd_req_recv(req, (char *)s_wsBuf, take);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++timeouts >= 3) { errCode = "timeout"; break; }
            continue;
        }
        timeouts = 0;
        if (r <= 0) { errCode = "recv"; break; }
        if (!started) {
            if (s_wsBuf[0] != 0xE9) { errCode = "bad_magic"; break; }
            if (!Update.begin(total, U_FLASH)) { errCode = "ota_begin"; break; }
            started = true;
        }
        if (Update.write(s_wsBuf, (size_t)r) != (size_t)r) { errCode = "ota_write"; break; }
        written += (size_t)r;
        g_state.otaPct = (uint8_t)constrain((int)((uint64_t)written * 100ULL / (uint64_t)total), 0, 99);
    }

    if (errCode || !started || !Update.end(true)) {
        if (started) Update.abort();
        g_state.otaBusy = false;
        g_state.otaPct = 0;
        httpd_resp_set_hdr(req, "Connection", "close");
        return sendErr(req, "400 Bad Request", errCode ? errCode : "ota_end");
    }
    g_state.otaPct = 100;
    sendOk(req);
    vTaskDelay(pdMS_TO_TICKS(350));
    ESP.restart();
    return ESP_OK;
}

static esp_err_t handleTouchCal(httpd_req_t *req) {
    if (s_apMode) return sendErr(req, "403 Forbidden", "ap_mode");
    if (!authedOrUi(req)) return ESP_OK;
    g_state.startTouchCal = true;
    return sendOk(req);
}

static esp_err_t handleCrashClear(httpd_req_t *req) {
    if (s_apMode) return sendErr(req, "403 Forbidden", "ap_mode");
    if (!authedOrUi(req)) return ESP_OK;
    crashLogClear();
    return sendOk(req);
}

static esp_err_t handleWifiReset(httpd_req_t *req) {
    if (s_apMode) return sendErr(req, "403 Forbidden", "ap_mode");
    if (!authedOrUi(req)) return ESP_OK;
    sendOk(req);
    vTaskDelay(pdMS_TO_TICKS(250));
    WiFi.disconnect(true, true);
    vTaskDelay(pdMS_TO_TICKS(250));
    ESP.restart();
    return ESP_OK;
}

static esp_err_t handleNotFound(httpd_req_t *req, httpd_err_code_t) {
    if (s_apMode) {
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", "http://" AP_IP "/");
        return httpd_resp_send(req, nullptr, 0);
    }
    httpd_resp_set_status(req, "404 Not Found");
    return httpd_resp_sendstr(req, "Not found");
}

static void regRoute(const char *uri, httpd_method_t method, esp_err_t (*fn)(httpd_req_t *), bool isWs = false) {
    httpd_uri_t u = {};
    u.uri = uri;
    u.method = method;
    u.handler = fn;
#ifdef CONFIG_HTTPD_WS_SUPPORT
    u.is_websocket = isWs;
    u.handle_ws_control_frames = isWs;
#else
    (void)isWs;
#endif
    httpd_register_uri_handler(s_httpd, &u);
}

void webBegin(bool apMode) {
    s_apMode = apMode;
    if (apMode && !s_dnsStarted) {
        s_dns.start(53, "*", WiFi.softAPIP());
        s_dnsStarted = true;
    }
    if (!apMode && s_dnsStarted) {
        s_dns.stop();
        s_dnsStarted = false;
    }
    if (!apMode && !s_udpStarted) {
        s_udp.begin(DISCOVERY_PORT);
        s_udpStarted = true;
    }
    if (s_httpd) return;

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = HTTP_PORT;
    cfg.stack_size = 8192;
    cfg.max_uri_handlers = 16;
    cfg.max_open_sockets = 5;
    cfg.lru_purge_enable = true;
    cfg.recv_wait_timeout = 5;
    cfg.send_wait_timeout = 5;
    cfg.core_id = 0;
    cfg.open_fn = onSessionOpen;
    cfg.close_fn = onSessionClose;

    if (httpd_start(&s_httpd, &cfg) != ESP_OK) {
        Serial.println("[web] httpd_start failed");
        return;
    }

    regRoute("/", HTTP_GET, handleIndex);
    regRoute("/api/state", HTTP_GET, handleState);
    regRoute("/api/wifi/scan", HTTP_GET, handleWifiScan);
    regRoute("/api/wifi/save", HTTP_POST, handleWifiSave);
    regRoute("/api/pair/start", HTTP_POST, handlePairStart);
    regRoute("/api/pair", HTTP_POST, handlePair);
    regRoute("/api/unpair", HTTP_POST, handleUnpair);
    regRoute("/api/ota", HTTP_POST, handleOta);
    regRoute("/api/touch-calibrate", HTTP_POST, handleTouchCal);
    regRoute("/api/crash-clear", HTTP_POST, handleCrashClear);
    regRoute("/api/wifi-reset", HTTP_POST, handleWifiReset);
#ifdef CONFIG_HTTPD_WS_SUPPORT
    regRoute("/ws", HTTP_GET, handleWs, true);
#endif
    httpd_register_err_handler(s_httpd, HTTPD_404_NOT_FOUND, handleNotFound);
    Serial.printf("[web] esp_http_server started (%s)\n", apMode ? "AP" : WiFi.localIP().toString().c_str());
}

void webStopApDns() {
    s_apMode = false;
    if (s_dnsStarted) {
        s_dns.stop();
        s_dnsStarted = false;
    }
}

void webNotifyCmd() {
#ifdef CONFIG_HTTPD_WS_SUPPORT
    if (s_httpd && s_wsFd >= 0) httpd_queue_work(s_httpd, wsFlushCmdsWork, nullptr);
#endif
}

bool webWsConnected() {
    if (s_wsFd < 0) return false;
    stateLock();
    uint32_t rx = g_state.pc.lastRxMs;
    stateUnlock();
    return rx != 0 && (millis() - rx < WS_STALE_MS);
}

bool webTakeWifiSaved(char *ssid, size_t ssidCap, char *pass, size_t passCap) {
    bool saved = false;
    stateLock();
    if (s_wifiSaved) {
        strlcpy(ssid, s_savedSsid, ssidCap);
        strlcpy(pass, s_savedPass, passCap);
        s_wifiSaved = false;
        saved = true;
    }
    stateUnlock();
    return saved;
}

void webLoop() {
    if (s_dnsStarted) s_dns.processNextRequest();
    if (!s_udpStarted || s_apMode) return;
    int len = s_udp.parsePacket();
    if (len <= 0) return;
    char buf[16] = {0};
    s_udp.read(buf, sizeof(buf) - 1);
    if (strncmp(buf, DISCOVERY_MAGIC, strlen(DISCOVERY_MAGIC)) != 0) return;
    char id[13];
    boardId(id);
    char out[160];
    int n = snprintf(out, sizeof(out),
                     "{\"cydhub\":1,\"proto\":2,\"id\":\"%s\",\"name\":\"%s\",\"ip\":\"%s\",\"port\":%d,\"fw\":\"%s\"}",
                     id, HOSTNAME, WiFi.localIP().toString().c_str(), HTTP_PORT, FW_VERSION);
    if (n > 0 && n < (int)sizeof(out)) {
        s_udp.beginPacket(s_udp.remoteIP(), s_udp.remotePort());
        s_udp.write((const uint8_t *)out, (size_t)n);
        s_udp.endPacket();
    }
}
