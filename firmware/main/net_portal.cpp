#include "net_portal.h"
#include "crash_log.h"
#include "protocol_gen.h"
#include "storage.h"
#include "web_page_gz.h"
#include <algorithm>
#include <cJSON.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <esp_err.h>
#include <esp_event.h>
#include <esp_http_server.h>
#include <esp_log.h>
#include <esp_mac.h>
#include <esp_netif.h>
#include <esp_ota_ops.h>
#include <esp_random.h>
#include <esp_system.h>
#include <esp_wifi.h>
#include <fcntl.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lwip/inet.h>
#include <lwip/sockets.h>
#include <mdns.h>
#include <unistd.h>

namespace {

const char *TAG = "portal";
const char *const CT_JSON = "application/json";
const char *const DISCOVERY_MAGIC = "CYDHUB?";
const size_t MAX_WS_FRAME = 8192;
const uint32_t BODY_DEADLINE_MS = 3000UL;
const uint32_t WS_STALE_MS = 45000UL;
const uint32_t OTA_DEADLINE_MS = 120000UL;

httpd_handle_t s_httpd = nullptr;
volatile int s_wsFd = -1;
volatile int s_wsSlot = -1;
volatile bool s_apMode = false;

esp_netif_t *s_staNetif = nullptr;
volatile bool s_wifiLinked = false;
volatile bool s_staAutoConnect = false;
bool s_mdnsStarted = false;

int s_udpDiscFd = -1;
int s_dnsFd = -1;

bool s_wifiSaved = false;
char s_savedSsid[33] = "";
char s_savedPass[65] = "";

// Single-threaded httpd task scratch buffer (HTTP body, WS frame, OTA chunks never overlap).
uint8_t s_wsBuf[MAX_WS_FRAME + 1];

bool constTimeEq(const char *a, const char *b, size_t len) {
    volatile uint8_t diff = 0;
    for (size_t i = 0; i < len; ++i) diff |= (uint8_t)a[i] ^ (uint8_t)b[i];
    return diff == 0;
}

size_t utf8CharLen(uint8_t lead) {
    if (lead < 0x80) return 1;
    if ((lead & 0xE0) == 0xC0) return 2;
    if ((lead & 0xF0) == 0xE0) return 3;
    if ((lead & 0xF8) == 0xF0) return 4;
    return 0;
}

void sanitizeText(const char *src, char *dst, size_t cap) {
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

void boardId(char out[13]) {
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(out, 13, "%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

const char *disconnectReasonStr(uint8_t r) {
    switch (r) {
        case WIFI_REASON_UNSPECIFIED:              return "UNSPECIFIED";
        case WIFI_REASON_AUTH_EXPIRE:              return "AUTH_EXPIRE";
        case WIFI_REASON_AUTH_LEAVE:               return "AUTH_LEAVE";
        case WIFI_REASON_ASSOC_EXPIRE:             return "ASSOC_EXPIRE";
        case WIFI_REASON_NO_AP_FOUND:              return "NO_AP_FOUND";
        case WIFI_REASON_AUTH_FAIL:                return "AUTH_FAIL";
        case WIFI_REASON_ASSOC_FAIL:               return "ASSOC_FAIL";
        case WIFI_REASON_HANDSHAKE_TIMEOUT:        return "HANDSHAKE_TIMEOUT";
        case WIFI_REASON_CONNECTION_FAIL:          return "CONNECTION_FAIL";
        case WIFI_REASON_BEACON_TIMEOUT:           return "BEACON_TIMEOUT";
        case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:   return "4WAY_TIMEOUT";
        default:                                   return "OTHER";
    }
}

void setApiHeaders(httpd_req_t *req) {
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_type(req, CT_JSON);
}

esp_err_t sendOk(httpd_req_t *req) {
    setApiHeaders(req);
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

esp_err_t sendErr(httpd_req_t *req, const char *status, const char *err = nullptr) {
    httpd_resp_set_status(req, status);
    setApiHeaders(req);
    if (err) {
        char buf[64];
        snprintf(buf, sizeof(buf), "{\"ok\":false,\"error\":\"%s\"}", err);
        return httpd_resp_sendstr(req, buf);
    }
    return httpd_resp_sendstr(req, "{\"ok\":false}");
}

esp_err_t sendJson(httpd_req_t *req, cJSON *doc, const char *status = "200 OK") {
    char *printed = cJSON_PrintUnformatted(doc);
    cJSON_Delete(doc);
    if (!printed) return sendErr(req, "500 Internal Server Error", "oom");
    httpd_resp_set_status(req, status);
    setApiHeaders(req);
    esp_err_t err = httpd_resp_send(req, printed, HTTPD_RESP_USE_STRLEN);
    cJSON_free(printed);
    return err;
}

bool validHost(httpd_req_t *req, char *normOut, size_t cap) {
    char host[64] = "";
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK || !host[0]) return false;
    char *colon = strrchr(host, ':');
    if (colon) {
        if (strcmp(colon + 1, "80") != 0) return false;
        *colon = '\0';
    }
    char localIp[20];
    if (s_apMode) strlcpy(localIp, AP_IP, sizeof(localIp));
    else netWifiIp(localIp, sizeof(localIp));

    bool ok = strcasecmp(host, localIp) == 0 ||
              (!s_apMode && (strcasecmp(host, HOSTNAME ".local") == 0 || strcasecmp(host, HOSTNAME) == 0));
    if (ok && normOut) strlcpy(normOut, host, cap);
    return ok;
}

int tokenSlot(httpd_req_t *req) {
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

bool sameOriginOk(httpd_req_t *req, bool requireUiHeader) {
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

bool authedOrUi(httpd_req_t *req) {
    if (tokenSlot(req) >= 0) return true;
    return sameOriginOk(req, true);
}

int readHttpBody(httpd_req_t *req, char *dst, size_t maxLen) {
    size_t want = req->content_len;
    if (want > maxLen) return -2;
    size_t got = 0;
    uint32_t t0 = millisNow();
    while (got < want) {
        if (millisNow() - t0 > BODY_DEADLINE_MS) return -1;
        int r = httpd_req_recv(req, dst + got, want - got);
        if (r > 0) got += (size_t)r;
        else if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
        else return -1;
    }
    dst[got] = '\0';
    return (int)got;
}

cJSON *readJsonBody(httpd_req_t *req, size_t maxLen, const char **errStatus = nullptr) {
    int n = readHttpBody(req, (char *)s_wsBuf, maxLen);
    if (n <= 0) {
        if (errStatus) *errStatus = (n == -2) ? "413 Payload Too Large" : "400 Bad Request";
        return nullptr;
    }
    cJSON *root = cJSON_ParseWithLength((char *)s_wsBuf, (size_t)n);
    if (!root || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        if (errStatus) *errStatus = "400 Bad Request";
        return nullptr;
    }
    return root;
}

bool validMacroAction(const char *a) {
    if (!a || !a[0]) return true;
    return strncmp(a, "hotkey:", 7) == 0 ||
           strncmp(a, "media:", 6) == 0 ||
           strcmp(a, "sys:mic_mute") == 0 ||
           strcmp(a, "discord:mute") == 0 ||
           strcmp(a, "discord:deafen") == 0 ||
           strncmp(a, "url:https://", 12) == 0 ||
           strncmp(a, "url:http://", 11) == 0;
}

bool liveEqual(const LiveData &a, const LiveData &b) {
    if (a.active != b.active || a.pregame != b.pregame || a.ally != b.ally || a.enemy != b.enemy || a.n != b.n) return false;
    if (strcmp(a.map, b.map) != 0 || strcmp(a.mode, b.mode) != 0) return false;
    for (uint8_t i = 0; i < a.n; ++i) {
        const LivePlayer &x = a.p[i], &y = b.p[i];
        if (x.tier != y.tier || x.peak != y.peak || x.ally != y.ally || x.me != y.me) return false;
        if (std::fabs(x.kd - y.kd) > 1e-3f) return false;
        if (strcmp(x.agent, y.agent) != 0) return false;
    }
    return true;
}

bool mediaEqual(const MediaData &a, const MediaData &b) {
    return a.valid == b.valid && a.playing == b.playing && a.pos == b.pos && a.dur == b.dur &&
           strcmp(a.title, b.title) == 0 && strcmp(a.artist, b.artist) == 0;
}

// --- Wi-Fi events & helpers ---

void onWifiEvent(void *, esp_event_base_t base, int32_t id, void *data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (s_staAutoConnect) esp_wifi_connect();
        return;
    }
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_wifiLinked = true;
        return;
    }
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        auto *ev = static_cast<wifi_event_sta_disconnected_t *>(data);
        if (s_wifiLinked) {
            s_wifiLinked = false;
            uint8_t reason = ev ? ev->reason : 0;
            g_state.wifiDrops.fetch_add(1, std::memory_order_relaxed);
            g_state.wifiLastReason.store(reason, std::memory_order_relaxed);
            ESP_LOGW(TAG, "link lost: reason %u (%s)", reason, disconnectReasonStr(reason));
        }
        if (s_staAutoConnect) esp_wifi_connect();
    }
}

void applyWifiRadio() {
    esp_wifi_set_ps(WIFI_PS_NONE);
    esp_wifi_set_max_tx_power(68);  // 17 dBm in 0.25 dBm units
}

void startMdns() {
    if (s_mdnsStarted) {
        mdns_free();
        s_mdnsStarted = false;
    }
    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(HOSTNAME);
        mdns_instance_name_set("CYD Desktop Hub");
        mdns_service_add("CYD Desktop Hub", "_http", "_tcp", HTTP_PORT, nullptr, 0);
        s_mdnsStarted = true;
    }
}

// --- Binary WebSocket handlers (cyd::proto) ---

void settingsToProto(const UserSettings &s, uint8_t macroIconMask, cyd::proto::BoardSettings &out) {
    strlcpy(out.city, s.city, sizeof(out.city));
    out.lat = s.lat;
    out.lon = s.lon;
    strlcpy(out.tz, s.tz, sizeof(out.tz));
    out.brightness = s.brightness;
    out.autodim = s.autoDim;
    out.autoswitch = s.autoSwitch;
    out.lang = s.lang;
    out.enemy_stats = s.showEnemyStats;
    out.rotation = s.rotation;
    out.night_clock = s.nightClock;
    out.pc_off_clock = s.pcOffClock;
    out.night_brightness = s.nightBrightness;
    out.theme = s.theme;
    for (int i = 0; i < CUSTOM_COLOR_COUNT; ++i) out.custom_colors[i] = s.customColors[i];
    for (int i = 0; i < SCREEN_COUNT; ++i) {
        uint8_t id = s.screenOrder[i] < SCREEN_COUNT ? s.screenOrder[i] : (uint8_t)i;
        out.screens[i].id = id;
        out.screens[i].on = screenEnabled(s, id);
    }
    for (int i = 0; i < TICKER_COUNT; ++i) strlcpy(out.tickers[i], s.tickers[i], sizeof(out.tickers[i]));
    for (int i = 0; i < MACRO_COUNT; ++i) {
        strlcpy(out.macros[i].action, s.macros[i].action, sizeof(out.macros[i].action));
        out.macros[i].icon = s.macros[i].icon;
        out.macros[i].color = s.macros[i].color;
        out.macros[i].toggle = s.macros[i].toggle != 0;
        out.macros[i].has_icon = (macroIconMask & (1U << i)) != 0;
    }
}

esp_err_t wsSendBin(httpd_req_t *req, const uint8_t *buf, size_t len) {
    httpd_ws_frame_t pkt = {};
    pkt.type = HTTPD_WS_TYPE_BINARY;
    pkt.payload = const_cast<uint8_t *>(buf);
    pkt.len = len;
    return httpd_ws_send_frame(req, &pkt);
}

void wsSendHello(httpd_req_t *req) {
    cyd::proto::BoardHello hello{};
    hello.proto = cyd::proto::PROTO_VERSION;
    boardId(hello.id);
    strlcpy(hello.fw, FW_VERSION, sizeof(hello.fw));
    stateLock();
    settingsToProto(g_state.settings, g_state.macroIconMask, hello.settings);
    stateUnlock();
    uint8_t tx[1024];
    size_t n = cyd::proto::encode(hello, tx, sizeof(tx));
    if (n > 0) wsSendBin(req, tx, n);
}

void wsFlushCmdsWork(void *) {
    if (!s_httpd || s_wsFd < 0) return;
    char cmd[24];
    for (;;) {
        stateLock();
        bool has = popPendingCmd(cmd, sizeof(cmd));
        stateUnlock();
        if (!has) break;
        cyd::proto::BoardCmd msg{};
        strlcpy(msg.cmd, cmd, sizeof(msg.cmd));
        uint8_t tx[32];
        size_t n = cyd::proto::encode(msg, tx, sizeof(tx));
        if (!n) continue;
        httpd_ws_frame_t pkt = {};
        pkt.type = HTTPD_WS_TYPE_BINARY;
        pkt.payload = tx;
        pkt.len = n;
        if (httpd_ws_send_frame_async(s_httpd, s_wsFd, &pkt) != ESP_OK) {
            httpd_sess_trigger_close(s_httpd, s_wsFd);
            break;
        }
    }
}

void handlePcUpdateFrame(const uint8_t *buf, size_t len) {
    cyd::proto::PcUpdate msg;
    if (!cyd::proto::decode(buf, len, msg)) return;

    stateLock();
    PcData &p = g_state.pc;
    p.cpu = std::isfinite(msg.cpu) ? std::clamp(msg.cpu, 0.0f, 100.0f) : 0.0f;
    p.cpuT = std::isfinite(msg.cpu_t) ? std::clamp(msg.cpu_t, 0.0f, 150.0f) : 0.0f;
    p.cpuTApprox = msg.cpu_t_approx;
    p.gpu = (!std::isfinite(msg.gpu) || msg.gpu < 0.0f) ? -1.0f : std::clamp(msg.gpu, 0.0f, 100.0f);
    p.gpuT = std::isfinite(msg.gpu_t) ? std::clamp(msg.gpu_t, 0.0f, 150.0f) : 0.0f;
    p.ram = std::isfinite(msg.ram) ? std::clamp(msg.ram, 0.0f, 100.0f) : 0.0f;
    sanitizeText(msg.ram_gb, p.ramGb, sizeof(p.ramGb));
    p.netUp = (std::isfinite(msg.net_up) && msg.net_up >= 0.0f) ? std::min(msg.net_up, 10000000.0f) : -1.0f;
    p.netDown = (std::isfinite(msg.net_down) && msg.net_down >= 0.0f) ? std::min(msg.net_down, 10000000.0f) : -1.0f;

    uint32_t nowMs = millisNow();
    if (nowMs == 0) nowMs = 1;
    p.lastRxMs = nowMs;
    p.gameValorant = (msg.flags & cyd::proto::PC_FLAG_GAME_VAL) != 0;
    if (msg.flags & cyd::proto::PC_FLAG_HAS_AUDIO) {
        p.hasAudioState = true;
        p.audioMuted = (msg.flags & cyd::proto::PC_FLAG_AUDIO_MUTED) != 0;
    }
    if (msg.flags & cyd::proto::PC_FLAG_HAS_MIC) {
        p.hasMicState = true;
        p.micMuted = (msg.flags & cyd::proto::PC_FLAG_MIC_MUTED) != 0;
    }
    p.hasDiscordState = (msg.flags & cyd::proto::PC_FLAG_HAS_DISCORD) != 0;
    if (p.hasDiscordState) {
        p.discordMute = (msg.flags & cyd::proto::PC_FLAG_DISCORD_MUTE) != 0;
        p.discordDeaf = (msg.flags & cyd::proto::PC_FLAG_DISCORD_DEAF) != 0;
    }

    LiveData lv = {};
    if (msg.has_live) {
        lv.active = true;
        lv.pregame = msg.live.pregame;
        sanitizeText(msg.live.map, lv.map, sizeof(lv.map));
        sanitizeText(msg.live.mode, lv.mode, sizeof(lv.mode));
        lv.ally = std::clamp<int>(msg.live.ally, 0, 99);
        lv.enemy = std::clamp<int>(msg.live.enemy, 0, 99);
        uint8_t n = std::min<uint8_t>(msg.live.players_count, MAX_LIVE_PLAYERS);
        lv.n = n;
        for (uint8_t i = 0; i < n; ++i) {
            sanitizeText(msg.live.players[i].agent, lv.p[i].agent, sizeof(lv.p[i].agent));
            float kd = msg.live.players[i].kd;
            lv.p[i].kd = std::isfinite(kd) ? std::clamp(kd, -2.0f, 99.9f) : -1.0f;
            lv.p[i].tier = std::min<uint8_t>(msg.live.players[i].tier, MAX_VAL_TIER);
            lv.p[i].peak = std::min<uint8_t>(msg.live.players[i].peak, MAX_VAL_TIER);
            lv.p[i].ally = msg.live.players[i].ally;
            lv.p[i].me = msg.live.players[i].me;
        }
    }
    if (!liveEqual(lv, g_state.live)) {
        g_state.live = lv;
        g_state.dirtyLive = true;
    }

    MediaData md = {};
    if (msg.has_media && msg.media.title[0]) {
        md.valid = true;
        md.playing = msg.media.playing;
        sanitizeText(msg.media.title, md.title, sizeof(md.title));
        sanitizeText(msg.media.artist, md.artist, sizeof(md.artist));
        md.pos = std::min<uint16_t>(msg.media.pos, MAX_MEDIA_SEC);
        md.dur = std::min<uint16_t>(msg.media.dur, MAX_MEDIA_SEC);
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
    if (!s_lastTempHistMs || nowMs - s_lastTempHistMs >= TEMP_HIST_INTERVAL_MS) {
        s_lastTempHistMs = nowMs;
        TempHistory &th = g_state.tempHist;
        th.cpu[th.head] = (uint8_t)std::clamp((int)std::lroundf(p.cpuT), 0, 120);
        th.gpu[th.head] = (uint8_t)std::clamp((int)std::lroundf(p.gpuT), 0, 120);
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
        bool held = g_state.macroHoldUntil[i] && (int32_t)(nowMs - g_state.macroHoldUntil[i]) < 0;
        bool cur = (newMask & (1U << i)) != 0;
        if (held && pcVal != cur) continue;
        g_state.macroHoldUntil[i] = 0;
        if (pcVal) newMask |= (uint8_t)(1U << i);
        else newMask &= (uint8_t)~(1U << i);
    }
    if (newMask != g_state.macroActiveMask) {
        g_state.macroActiveMask = newMask;
        g_state.dirtyMacroState = true;
    }

    g_state.dirtyPc = true;
    stateUnlock();
}

void handleWeatherUpdateFrame(const uint8_t *buf, size_t len) {
    cyd::proto::WeatherUpdate msg;
    if (!cyd::proto::decode(buf, len, msg)) return;

    stateLock();
    WeatherData &w = g_state.weather;
    w.valid = msg.valid;
    w.temp = std::isfinite(msg.temp) ? msg.temp : 0.0f;
    w.feels = std::isfinite(msg.feels) ? msg.feels : 0.0f;
    w.humidity = std::clamp<int>(msg.humidity, 0, 100);
    w.wind = std::isfinite(msg.wind) ? std::max(0.0f, msg.wind) : 0.0f;
    w.code = msg.code;
    w.isDay = msg.is_day;
    for (int i = 0; i < 3; ++i) {
        w.days[i].wday = (int8_t)std::clamp<int>(msg.days[i].wday, -1, 6);
        w.days[i].code = msg.days[i].code;
        w.days[i].tmin = std::isfinite(msg.days[i].tmin) ? msg.days[i].tmin : 0.0f;
        w.days[i].tmax = std::isfinite(msg.days[i].tmax) ? msg.days[i].tmax : 0.0f;
    }
    sanitizeText(msg.error, w.error, sizeof(w.error));
    uint32_t now = millisNow();
    g_state.weatherPcMs = now ? now : 1;
    g_state.dirtyWeather = true;
    stateUnlock();
}

void handleValorantUpdateFrame(const uint8_t *buf, size_t len) {
    cyd::proto::ValorantUpdate msg;
    if (!cyd::proto::decode(buf, len, msg)) return;

    stateLock();
    if (msg.busy) {
        g_state.valorantBusy = true;
        g_state.dirtyValorant = true;
        stateUnlock();
        return;
    }
    ValorantData &v = g_state.val;
    v.configured = msg.configured;
    v.valid = msg.valid;
    sanitizeText(msg.rank, v.rank, sizeof(v.rank));
    v.tier = std::clamp<int>(msg.tier, 0, MAX_VAL_TIER);
    v.rr = std::clamp<int>(msg.rr, 0, 10000);
    v.lastChange = msg.last_change;
    v.hasMatches = msg.has_matches;
    v.kd = std::isfinite(msg.kd) ? msg.kd : 0.0f;
    v.hsPct = std::isfinite(msg.hs) ? std::clamp(msg.hs, 0.0f, 100.0f) : 0.0f;
    v.winrate = std::clamp<int>(msg.winrate, 0, 100);
    v.sessW = msg.sess_w;
    v.sessL = msg.sess_l;
    v.sessValid = msg.sess_valid;
    v.sessRR = msg.sess_rr;
    v.sessRRValid = msg.sess_rr_valid;
    v.actDelta = msg.act_delta;
    for (int i = 0; i < 5; ++i) v.last5[i] = msg.last5[i];
    uint8_t n = std::min<uint8_t>(msg.rr_hist_count, RR_HIST_LEN);
    v.rrHistN = n;
    for (uint8_t i = 0; i < n; ++i) v.rrHist[i] = msg.rr_hist[i];
    sanitizeText(msg.error, v.error, sizeof(v.error));
    uint32_t now = millisNow();
    v.updatedMs = now ? now : 1;
    g_state.valorantBusy = false;
    g_state.dirtyValorant = true;
    stateUnlock();
}

void handleTickersUpdateFrame(const uint8_t *buf, size_t len) {
    cyd::proto::TickersUpdate msg;
    if (!cyd::proto::decode(buf, len, msg)) return;

    stateLock();
    uint8_t count = std::min<uint8_t>(msg.items_count, TICKER_COUNT);
    bool anyOk = false;
    for (uint8_t i = 0; i < count; ++i) {
        const auto &src = msg.items[i];
        TickerItem &dst = g_state.tickers.items[i];
        if (!src.id[0] || strcmp(src.id, g_state.settings.tickers[i]) != 0) continue;
        strlcpy(dst.id, src.id, sizeof(dst.id));
        dst.valid = src.valid && std::isfinite(src.price) && src.price > 0.0f;
        dst.isFiat = src.is_fiat;
        dst.price = dst.valid ? src.price : 0.0f;
        dst.hasChange = src.has_chg && std::isfinite(src.chg);
        dst.change24h = dst.hasChange ? src.chg : 0.0f;
        uint8_t hn = std::min<uint8_t>(src.hist_count, TICKER_HIST_LEN);
        dst.histN = hn;
        for (uint8_t k = 0; k < hn; ++k) {
            dst.hist[k] = std::isfinite(src.hist[k]) ? src.hist[k] : dst.price;
        }
        if (dst.valid) anyOk = true;
    }
    g_state.tickers.error = !anyOk;
    uint32_t now = millisNow();
    g_state.tickersPcMs = now ? now : 1;
    g_state.dirtyTickers = true;
    stateUnlock();
}

void handleSettingsPushFrame(httpd_req_t *req, const uint8_t *buf, size_t len) {
    cyd::proto::SettingsPush msg;
    if (!cyd::proto::decode(buf, len, msg)) return;

    auto sendAck = [&](bool ok) {
        cyd::proto::SettingsAck ack{ok};
        uint8_t tx[8];
        size_t n = cyd::proto::encode(ack, tx, sizeof(tx));
        if (n) wsSendBin(req, tx, n);
    };

    const auto &bs = msg.settings;
    if (msg.preview) {
        stateLock();
        g_state.settings.brightness = clampU8(bs.brightness, BRIGHTNESS_MIN, BRIGHTNESS_MAX);
        g_state.settings.nightBrightness = clampU8(bs.night_brightness, NIGHT_BRIGHTNESS_MIN, NIGHT_BRIGHTNESS_MAX);
        g_state.dirtySettings = true;
        stateUnlock();
        sendAck(true);
        return;
    }

    uint8_t ord[SCREEN_COUNT];
    uint8_t mask = 0;
    for (int i = 0; i < SCREEN_COUNT; ++i) {
        ord[i] = bs.screens[i].id;
        if (ord[i] < SCREEN_COUNT && bs.screens[i].on) mask |= (uint8_t)(1U << ord[i]);
    }
    bool valid = screenOrderValid(ord);
    for (int i = 0; valid && i < TICKER_COUNT; ++i) {
        if (!validTickerId(bs.tickers[i])) valid = false;
    }
    for (int i = 0; valid && i < MACRO_COUNT; ++i) {
        if (!validMacroAction(bs.macros[i].action)) valid = false;
    }
    if (!valid) {
        sendAck(false);
        return;
    }

    stateLock();
    UserSettings s = g_state.settings;
    if (bs.city[0]) sanitizeText(bs.city, s.city, sizeof(s.city));
    if (std::isfinite(bs.lat) && bs.lat >= -90.0f && bs.lat <= 90.0f) s.lat = bs.lat;
    if (std::isfinite(bs.lon) && bs.lon >= -180.0f && bs.lon <= 180.0f) s.lon = bs.lon;
    if (bs.tz[0]) sanitizeText(bs.tz, s.tz, sizeof(s.tz));
    s.brightness = clampU8(bs.brightness, BRIGHTNESS_MIN, BRIGHTNESS_MAX);
    s.autoDim = bs.autodim;
    s.autoSwitch = bs.autoswitch;
    s.lang = bs.lang == 1 ? 1 : 0;
    s.showEnemyStats = bs.enemy_stats;
    s.rotation = bs.rotation < ROTATION_COUNT ? bs.rotation : 0;
    s.nightClock = bs.night_clock;
    s.pcOffClock = bs.pc_off_clock;
    s.nightBrightness = clampU8(bs.night_brightness, NIGHT_BRIGHTNESS_MIN, NIGHT_BRIGHTNESS_MAX);
    s.theme = bs.theme < THEME_COUNT ? bs.theme : 0;
    for (int i = 0; i < CUSTOM_COLOR_COUNT; ++i) s.customColors[i] = bs.custom_colors[i] & 0xFFFFFFu;
    memcpy(s.screenOrder, ord, sizeof(s.screenOrder));
    s.screenMask = mask ? mask : (uint8_t)(1U << SCR_WEATHER);
    for (int i = 0; i < TICKER_COUNT; ++i) strlcpy(s.tickers[i], bs.tickers[i], sizeof(s.tickers[i]));
    for (int i = 0; i < MACRO_COUNT; ++i) {
        strlcpy(s.macros[i].action, bs.macros[i].action, sizeof(s.macros[i].action));
        s.macros[i].icon = bs.macros[i].icon < MACRO_ICON_COUNT ? bs.macros[i].icon : 0;
        s.macros[i].color = bs.macros[i].color < MACRO_COLOR_COUNT ? bs.macros[i].color : (i % MACRO_COLOR_COUNT);
        s.macros[i].toggle = bs.macros[i].toggle ? 1 : 0;
    }

    g_state.settings = s;
    g_state.dirtySettings = true;
    stateUnlock();

    sendAck(storageSave(s));
}

void handleBinaryFrame(httpd_req_t *req, const uint8_t *buf, size_t len) {
    if (len < 1) return;
    uint8_t op = buf[0];
    switch (op) {
        case cyd::proto::OP_MEDIA_ART: {
            stateLock();
            if (len == 1) {
                g_state.mediaArtValid = false;
                g_state.dirtyMediaArt = true;
            } else if (len == 1 + MEDIA_ART_BYTES) {
                memcpy(g_state.mediaArt, buf + 1, MEDIA_ART_BYTES);
                g_state.mediaArtValid = true;
                g_state.dirtyMediaArt = true;
            }
            stateUnlock();
            break;
        }
        case cyd::proto::OP_MACRO_ICON: {
            if (len < 2) break;
            uint8_t slot = buf[1];
            if (slot >= MACRO_COUNT) break;
            if (len == 2) {
                storageSaveMacroIcon(slot, nullptr);
                stateLock();
                if (!g_state.macroIconsFree[slot]) g_state.macroIconsFree[slot] = g_state.macroIcons[slot];
                else free(g_state.macroIcons[slot]);
                g_state.macroIcons[slot] = nullptr;
                g_state.macroIconMask &= (uint8_t)~(1U << slot);
                g_state.dirtyMacroIcons = true;
                stateUnlock();
            } else if (len == 2 + MACRO_ICON_BYTES) {
                uint8_t *nbuf = (uint8_t *)malloc(MACRO_ICON_BYTES);
                if (!nbuf) break;
                memcpy(nbuf, buf + 2, MACRO_ICON_BYTES);
                storageSaveMacroIcon(slot, nbuf);
                stateLock();
                uint8_t *prev = g_state.macroIcons[slot];
                if (prev && !g_state.macroIconsFree[slot]) g_state.macroIconsFree[slot] = prev;
                else free(prev);
                g_state.macroIcons[slot] = nbuf;
                g_state.macroIconMask |= (uint8_t)(1U << slot);
                g_state.dirtyMacroIcons = true;
                stateUnlock();
            }
            break;
        }
        case cyd::proto::OP_PC_UPDATE:        handlePcUpdateFrame(buf, len); break;
        case cyd::proto::OP_WEATHER_UPDATE:   handleWeatherUpdateFrame(buf, len); break;
        case cyd::proto::OP_VALORANT_UPDATE:  handleValorantUpdateFrame(buf, len); break;
        case cyd::proto::OP_TICKERS_UPDATE:   handleTickersUpdateFrame(buf, len); break;
        case cyd::proto::OP_SETTINGS_PUSH:    handleSettingsPushFrame(req, buf, len); break;
        case cyd::proto::OP_GET_SETTINGS:     wsSendHello(req); break;
        case cyd::proto::OP_TRIGGER_TOUCH_CAL:
            if (!g_state.otaBusy) g_state.startTouchCal = true;
            break;
        default:
            break;
    }
}

esp_err_t handleWs(httpd_req_t *req) {
    if (req->method == HTTP_GET) {
        int fd = httpd_req_to_sockfd(req);
        if (httpd_ws_get_fd_info(req->handle, fd) != HTTPD_WS_CLIENT_WEBSOCKET) {
            sendErr(req, "400 Bad Request", "ws_required");
            return ESP_FAIL;
        }
        int slot = s_apMode ? -1 : tokenSlot(req);
        if (s_apMode || slot < 0) {
            uint8_t code[2] = {
                (uint8_t)(s_apMode ? 0x03 : 0x0F),
                (uint8_t)(s_apMode ? 0xF0 : 0xA1),
            };
            httpd_ws_frame_t closePkt = {};
            closePkt.type = HTTPD_WS_TYPE_CLOSE;
            closePkt.payload = code;
            closePkt.len = sizeof(code);
            httpd_ws_send_frame(req, &closePkt);
            httpd_sess_trigger_close(req->handle, fd);
            return ESP_FAIL;
        }
        int oldFd = s_wsFd;
        if (oldFd >= 0 && oldFd != fd) httpd_sess_trigger_close(req->handle, oldFd);
        s_wsFd = fd;
        s_wsSlot = slot;
        stateLock();
        g_state.wsConnected = true;
        g_state.pc.lastRxMs = millisNow() ? millisNow() : 1;
        g_state.dirtyPc = true;
        stateUnlock();
        wsSendHello(req);
        ESP_LOGI(TAG, "ws PC connected (slot %d, fd %d)", slot, fd);
        return ESP_OK;
    }

    int fd = httpd_req_to_sockfd(req);
    if (fd != s_wsFd) return ESP_FAIL;

    httpd_ws_frame_t pkt = {};
    esp_err_t err = httpd_ws_recv_frame(req, &pkt, 0);
    if (err != ESP_OK) return err;

    if (pkt.len > MAX_WS_FRAME) {
        httpd_sess_trigger_close(req->handle, fd);
        return ESP_FAIL;
    }
    if (pkt.len > 0) {
        pkt.payload = s_wsBuf;
        err = httpd_ws_recv_frame(req, &pkt, pkt.len);
        if (err != ESP_OK) return err;
    }

    if (pkt.type == HTTPD_WS_TYPE_PING) {
        stateLock();
        g_state.pc.lastRxMs = millisNow() ? millisNow() : 1;
        stateUnlock();
        pkt.type = HTTPD_WS_TYPE_PONG;
        return httpd_ws_send_frame(req, &pkt);
    }
    if (pkt.type == HTTPD_WS_TYPE_PONG) {
        stateLock();
        g_state.pc.lastRxMs = millisNow() ? millisNow() : 1;
        stateUnlock();
        return ESP_OK;
    }
    if (pkt.type == HTTPD_WS_TYPE_CLOSE) {
        httpd_sess_trigger_close(req->handle, fd);
        return ESP_OK;
    }
    if (pkt.type == HTTPD_WS_TYPE_BINARY) {
        handleBinaryFrame(req, s_wsBuf, pkt.len);
    }
    return ESP_OK;
}

void onSessionClose(httpd_handle_t, int sockfd) {
    if (sockfd == s_wsFd) {
        s_wsFd = -1;
        s_wsSlot = -1;
        stateLock();
        g_state.wsConnected = false;
        g_state.valorantBusy = false;
        g_state.dirtyPc = true;
        g_state.dirtyValorant = true;
        stateUnlock();
        ESP_LOGI(TAG, "ws PC disconnected (fd %d)", sockfd);
    }
    close(sockfd);
}

// --- HTTP routes ---

esp_err_t handleIndex(httpd_req_t *req) {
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

esp_err_t handleState(httpd_req_t *req) {
    if (!validHost(req, nullptr, 0)) return sendErr(req, "403 Forbidden", "host");
    bool wsUp = webWsConnected();
    stateLock();
    UserSettings s = g_state.settings;
    bool pcOnline = wsUp || (g_state.pc.lastRxMs && millisNow() - g_state.pc.lastRxMs < PC_TIMEOUT_MS);
    int ldr = g_state.ldrRaw;
    uint16_t drops = g_state.wifiDrops.load(std::memory_order_relaxed);
    uint8_t reason = g_state.wifiLastReason.load(std::memory_order_relaxed);
    stateUnlock();

    cJSON *doc = cJSON_CreateObject();
    cJSON *st = cJSON_AddObjectToObject(doc, "status");
    char id[13], ip[20];
    boardId(id);
    if (s_apMode) strlcpy(ip, AP_IP, sizeof(ip));
    else netWifiIp(ip, sizeof(ip));

    cJSON_AddStringToObject(st, "id", id);
    cJSON_AddBoolToObject(st, "ap", s_apMode);
    cJSON_AddStringToObject(st, "ip", ip);
    cJSON_AddNumberToObject(st, "rssi", s_apMode ? 0 : netWifiRssi());
    cJSON_AddNumberToObject(st, "wifi_drops", drops);
    if (drops) cJSON_AddStringToObject(st, "wifi_reason", disconnectReasonStr(reason));
    cJSON_AddNumberToObject(st, "uptime", millisNow() / 1000UL);
    cJSON_AddNumberToObject(st, "heap", esp_get_free_heap_size());
    cJSON_AddBoolToObject(st, "pc", pcOnline);
    cJSON_AddNumberToObject(st, "ldr", ldr);
    cJSON_AddStringToObject(st, "fw", FW_VERSION);
    cJSON_AddNumberToObject(st, "proto", cyd::proto::PROTO_VERSION);
    crashLogToJson(cJSON_AddObjectToObject(st, "crash"));
    cJSON_AddStringToObject(st, "app_url", APP_RELEASES_URL);
    cJSON_AddStringToObject(st, "install_cmd", APP_INSTALL_CMD);

    if (!s_apMode) {
        cJSON *pcs = cJSON_AddArrayToObject(doc, "paired");
        for (int i = 0; i < MAX_PAIRED; ++i) {
            if (!s.paired[i].token[0]) continue;
            cJSON *o = cJSON_CreateObject();
            cJSON_AddNumberToObject(o, "slot", i);
            cJSON_AddStringToObject(o, "name", s.paired[i].name);
            cJSON_AddItemToArray(pcs, o);
        }
    }
    return sendJson(req, doc);
}

esp_err_t handleWifiScan(httpd_req_t *req) {
    if (!s_apMode || !validHost(req, nullptr, 0)) return sendErr(req, "403 Forbidden", "not_ap");
    s_staAutoConnect = false;
    esp_wifi_disconnect();
    wifi_scan_config_t sc = {};
    sc.show_hidden = false;
    cJSON *arr = cJSON_CreateArray();
    if (esp_wifi_scan_start(&sc, true) == ESP_OK) {
        uint16_t num = 0;
        esp_wifi_scan_get_ap_num(&num);
        uint16_t take = std::min<uint16_t>(num, 24);
        auto *recs = take ? (wifi_ap_record_t *)calloc(take, sizeof(wifi_ap_record_t)) : nullptr;
        if (recs && esp_wifi_scan_get_ap_records(&take, recs) == ESP_OK) {
            for (uint16_t i = 0; i < take && cJSON_GetArraySize(arr) < 16; ++i) {
                const char *ssid = (const char *)recs[i].ssid;
                if (!ssid[0]) continue;
                bool dup = false;
                cJSON *item = nullptr;
                cJSON_ArrayForEach(item, arr) {
                    const char *s = cJSON_GetStringValue(cJSON_GetObjectItem(item, "ssid"));
                    if (s && strcmp(s, ssid) == 0) {
                        cJSON *r = cJSON_GetObjectItem(item, "rssi");
                        if (r && recs[i].rssi > r->valueint) cJSON_SetNumberValue(r, recs[i].rssi);
                        dup = true;
                        break;
                    }
                }
                if (dup) continue;
                cJSON *o = cJSON_CreateObject();
                cJSON_AddStringToObject(o, "ssid", ssid);
                cJSON_AddNumberToObject(o, "rssi", recs[i].rssi);
                cJSON_AddBoolToObject(o, "enc", recs[i].authmode != WIFI_AUTH_OPEN);
                cJSON_AddItemToArray(arr, o);
            }
        }
        free(recs);
    }
    return sendJson(req, arr);
}

esp_err_t handleWifiSave(httpd_req_t *req) {
    if (!s_apMode || !sameOriginOk(req, true)) return s_apMode ? ESP_OK : sendErr(req, "403 Forbidden", "not_ap");
    const char *st = "400 Bad Request";
    cJSON *doc = readJsonBody(req, 512, &st);
    if (!doc) return sendErr(req, st);
    const char *ssid = cJSON_GetStringValue(cJSON_GetObjectItem(doc, "ssid"));
    const char *pass = cJSON_GetStringValue(cJSON_GetObjectItem(doc, "pass"));
    if (!ssid || !ssid[0] || strlen(ssid) > 32 || (pass && strlen(pass) > 64)) {
        cJSON_Delete(doc);
        return sendErr(req, "400 Bad Request", "bad_wifi");
    }
    stateLock();
    strlcpy(s_savedSsid, ssid, sizeof(s_savedSsid));
    strlcpy(s_savedPass, pass ? pass : "", sizeof(s_savedPass));
    s_wifiSaved = true;
    stateUnlock();
    cJSON_Delete(doc);
    return sendOk(req);
}

esp_err_t handlePairStart(httpd_req_t *req) {
    if (s_apMode) return sendErr(req, "403 Forbidden", "ap_mode");
    if (!sameOriginOk(req, false)) return ESP_OK;
    uint32_t now = millisNow();
    uint32_t ttlSec = PAIR_CODE_TTL_MS / 1000;
    stateLock();
    bool active = g_state.pairCode[0] && (int32_t)(g_state.pairUntil - now) > 0;
    if (active) {
        ttlSec = std::max<uint32_t>(1, (uint32_t)((g_state.pairUntil - now) / 1000));
        stateUnlock();
        cJSON *doc = cJSON_CreateObject();
        cJSON_AddBoolToObject(doc, "ok", true);
        cJSON_AddNumberToObject(doc, "ttl", ttlSec);
        return sendJson(req, doc);
    }
    if (g_state.pairCooldownUntil && (int32_t)(g_state.pairCooldownUntil - now) > 0) {
        stateUnlock();
        return sendErr(req, "429 Too Many Requests", "cooldown");
    }
    snprintf(g_state.pairCode, sizeof(g_state.pairCode), "%04u", (unsigned)(esp_random() % 10000));
    uint32_t until = now + PAIR_CODE_TTL_MS;
    uint32_t cooldown = now + PAIR_COOLDOWN_MS;
    g_state.pairUntil = until ? until : 1;
    g_state.pairCooldownUntil = cooldown ? cooldown : 1;
    g_state.pairTries = 0;
    g_state.dirtyPair = true;
    stateUnlock();
    cJSON *doc = cJSON_CreateObject();
    cJSON_AddBoolToObject(doc, "ok", true);
    cJSON_AddNumberToObject(doc, "ttl", ttlSec);
    return sendJson(req, doc);
}

esp_err_t handlePair(httpd_req_t *req) {
    if (s_apMode) return sendErr(req, "403 Forbidden", "ap_mode");
    if (!sameOriginOk(req, false)) return ESP_OK;
    const char *errSt = "400 Bad Request";
    cJSON *body = readJsonBody(req, 512, &errSt);
    if (!body) return sendErr(req, errSt);
    const char *rawCode = cJSON_GetStringValue(cJSON_GetObjectItem(body, "code"));
    const char *rawName = cJSON_GetStringValue(cJSON_GetObjectItem(body, "name"));
    char code[PAIR_CODE_LEN + 2] = "";
    strlcpy(code, rawCode ? rawCode : "", sizeof(code));
    char name[24] = "";
    sanitizeText(rawName ? rawName : "PC", name, sizeof(name));
    if (!name[0]) strlcpy(name, "PC", sizeof(name));
    cJSON_Delete(body);

    uint32_t now = millisNow();
    stateLock();
    bool active = g_state.pairCode[0] && (int32_t)(g_state.pairUntil - now) > 0;
    bool match = active && g_state.pairTries < PAIR_MAX_TRIES && strlen(code) == PAIR_CODE_LEN &&
                 constTimeEq(code, g_state.pairCode, PAIR_CODE_LEN);
    if (active && !match && ++g_state.pairTries >= PAIR_MAX_TRIES) {
        g_state.pairCode[0] = '\0';
        uint32_t lockout = now + PAIR_LOCKOUT_MS;
        g_state.pairCooldownUntil = lockout ? lockout : 1;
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
    } else if (s_wsSlot == slot) {
        evictWsFd = s_wsFd;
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
    cJSON *doc = cJSON_CreateObject();
    cJSON_AddBoolToObject(doc, "ok", true);
    cJSON_AddStringToObject(doc, "token", token);
    cJSON_AddStringToObject(doc, "id", id);
    cJSON_AddStringToObject(doc, "name", HOSTNAME);
    return sendJson(req, doc);
}

esp_err_t handleUnpair(httpd_req_t *req) {
    if (s_apMode) return sendErr(req, "403 Forbidden", "ap_mode");
    if (!authedOrUi(req)) return ESP_OK;
    const char *errSt = "400 Bad Request";
    cJSON *body = readJsonBody(req, 256, &errSt);
    if (!body) return sendErr(req, errSt);
    bool all = cJSON_IsTrue(cJSON_GetObjectItem(body, "all"));
    cJSON *js = cJSON_GetObjectItem(body, "slot");
    int slot = cJSON_IsNumber(js) ? js->valueint : -1;
    cJSON_Delete(body);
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

esp_err_t handleOta(httpd_req_t *req) {
    if (s_apMode) return sendErr(req, "403 Forbidden", "ap_mode");
    if (!authedOrUi(req)) return ESP_OK;
    size_t total = req->content_len;
    if (total == 0 || total > OTA_MAX_SIZE) {
        httpd_resp_set_hdr(req, "Connection", "close");
        return sendErr(req, "413 Payload Too Large", "bad_size");
    }

    const esp_partition_t *part = esp_ota_get_next_update_partition(nullptr);
    if (!part) return sendErr(req, "500 Internal Server Error", "no_part");
    if (total > part->size) {
        httpd_resp_set_hdr(req, "Connection", "close");
        sendErr(req, "413 Payload Too Large", "part_size");
        httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req));
        return ESP_FAIL;
    }

    g_state.otaBusy = true;
    g_state.otaPct = 0;
    size_t written = 0;
    esp_ota_handle_t otaH = 0;
    bool started = false;
    const char *errCode = nullptr;
    int timeouts = 0;
    uint32_t t0 = millisNow();

    while (written < total) {
        if (millisNow() - t0 > OTA_DEADLINE_MS) { errCode = "timeout"; break; }
        size_t take = std::min<size_t>(4096, total - written);
        int r = httpd_req_recv(req, (char *)s_wsBuf, take);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++timeouts >= 3) { errCode = "timeout"; break; }
            continue;
        }
        timeouts = 0;
        if (r <= 0) { errCode = "recv"; break; }
        if (!started) {
            if (s_wsBuf[0] != 0xE9) { errCode = "bad_magic"; break; }
            if (esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &otaH) != ESP_OK) { errCode = "ota_begin"; break; }
            started = true;
        }
        if (esp_ota_write(otaH, s_wsBuf, (size_t)r) != ESP_OK) { errCode = "ota_write"; break; }
        written += (size_t)r;
        g_state.otaPct = (uint8_t)std::clamp<int>((int)((uint64_t)written * 100ULL / (uint64_t)total), 0, 99);
    }

    if (errCode || !started || esp_ota_end(otaH) != ESP_OK || esp_ota_set_boot_partition(part) != ESP_OK) {
        if (started && errCode) esp_ota_abort(otaH);
        g_state.otaBusy = false;
        g_state.otaPct = 0;
        httpd_resp_set_hdr(req, "Connection", "close");
        sendErr(req, "400 Bad Request", errCode ? errCode : "ota_end");
        httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req));
        return ESP_FAIL;
    }
    g_state.otaPct = 100;
    sendOk(req);
    vTaskDelay(pdMS_TO_TICKS(350));
    esp_restart();
    return ESP_OK;
}

esp_err_t handleTouchCal(httpd_req_t *req) {
    if (s_apMode) return sendErr(req, "403 Forbidden", "ap_mode");
    if (!authedOrUi(req)) return ESP_OK;
    g_state.startTouchCal = true;
    return sendOk(req);
}

esp_err_t handleCrashClear(httpd_req_t *req) {
    if (s_apMode) return sendErr(req, "403 Forbidden", "ap_mode");
    if (!authedOrUi(req)) return ESP_OK;
    crashLogClear();
    return sendOk(req);
}

esp_err_t handleWifiReset(httpd_req_t *req) {
    if (s_apMode) return sendErr(req, "403 Forbidden", "ap_mode");
    if (!authedOrUi(req)) return ESP_OK;
    sendOk(req);
    vTaskDelay(pdMS_TO_TICKS(250));
    netWifiClearAndRestart();
    return ESP_OK;
}

esp_err_t handleNotFound(httpd_req_t *req, httpd_err_code_t) {
    if (s_apMode) {
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", "http://" AP_IP "/");
        return httpd_resp_send(req, nullptr, 0);
    }
    httpd_resp_set_status(req, "404 Not Found");
    return httpd_resp_sendstr(req, "Not found");
}

void regRoute(const char *uri, httpd_method_t method, esp_err_t (*fn)(httpd_req_t *), bool isWs = false) {
    httpd_uri_t u = {};
    u.uri = uri;
    u.method = method;
    u.handler = fn;
    u.is_websocket = isWs;
    u.handle_ws_control_frames = isWs;
    httpd_register_uri_handler(s_httpd, &u);
}

int openNonBlockUdp(uint16_t port) {
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) return -1;
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    fcntl(fd, F_SETFL, O_NONBLOCK);
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

void pollUdpDiscovery() {
    if (s_udpDiscFd < 0 || s_apMode) return;
    char buf[16];
    sockaddr_in src = {};
    socklen_t slen = sizeof(src);
    int r = recvfrom(s_udpDiscFd, buf, sizeof(buf) - 1, 0, (sockaddr *)&src, &slen);
    if (r <= 0) return;
    buf[r] = '\0';
    if (strncmp(buf, DISCOVERY_MAGIC, strlen(DISCOVERY_MAGIC)) != 0) return;
    char id[13], ip[20], out[160];
    boardId(id);
    netWifiIp(ip, sizeof(ip));
    int n = snprintf(out, sizeof(out),
                     "{\"cydhub\":1,\"proto\":%u,\"id\":\"%s\",\"name\":\"%s\",\"ip\":\"%s\",\"port\":%d,\"fw\":\"%s\"}",
                     (unsigned)cyd::proto::PROTO_VERSION, id, HOSTNAME, ip, HTTP_PORT, FW_VERSION);
    if (n > 0 && n < (int)sizeof(out)) {
        sendto(s_udpDiscFd, out, (size_t)n, 0, (sockaddr *)&src, slen);
    }
}

void pollApDns() {
    if (s_dnsFd < 0 || !s_apMode) return;
    for (int iter = 0; iter < 8; ++iter) {
        uint8_t pkt[256];
        sockaddr_in src = {};
        socklen_t slen = sizeof(src);
        int r = recvfrom(s_dnsFd, pkt, sizeof(pkt) - 20, 0, (sockaddr *)&src, &slen);
        if (r < 0) break;
        if (r < 12 || (pkt[2] & 0x80) != 0) continue;  // ignore malformed or non-queries
        int qEnd = 12;
        while (qEnd < r && pkt[qEnd] != 0) qEnd += pkt[qEnd] + 1;
        if (qEnd + 5 > r) continue;
        uint16_t qtype = (uint16_t)((pkt[qEnd + 1] << 8) | pkt[qEnd + 2]);
        qEnd += 5;

        pkt[2] = (uint8_t)(0x80 | (pkt[2] & 0x01));
        pkt[3] = 0x80;
        pkt[4] = 0; pkt[5] = 1;
        pkt[6] = 0; pkt[7] = (qtype == 1 || qtype == 255) ? 1 : 0;
        pkt[8] = 0; pkt[9] = 0;
        pkt[10] = 0; pkt[11] = 0;

        int respLen = qEnd;
        if (pkt[7] == 1) {
            in_addr_t ip = inet_addr(AP_IP);
            uint8_t rr[16] = {0xC0, 0x0C, 0x00, 0x01, 0x00, 0x01, 0, 0, 0, 60, 0x00, 0x04, 0, 0, 0, 0};
            memcpy(rr + 12, &ip, 4);
            memcpy(pkt + qEnd, rr, sizeof(rr));
            respLen += (int)sizeof(rr);
        }
        sendto(s_dnsFd, pkt, (size_t)respLen, 0, (sockaddr *)&src, slen);
    }
}

}  // namespace

void netWifiInit() {
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_staNetif = esp_netif_create_default_wifi_sta();
    (void)esp_netif_create_default_wifi_ap();
    esp_netif_set_hostname(s_staNetif, HOSTNAME);

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, onWifiEvent, nullptr));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, onWifiEvent, nullptr));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_FLASH));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
}

bool netWifiHasSaved() {
    wifi_config_t conf = {};
    return esp_wifi_get_config(WIFI_IF_STA, &conf) == ESP_OK && conf.sta.ssid[0] != 0;
}

void netWifiConnectSaved() {
    s_wifiLinked = false;
    s_staAutoConnect = true;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    applyWifiRadio();
}

void netWifiConnectCreds(const char *ssid, const char *pass) {
    s_wifiLinked = false;
    s_staAutoConnect = false;
    wifi_config_t conf = {};
    size_t slen = ssid ? strnlen(ssid, sizeof(conf.sta.ssid)) : 0;
    size_t plen = pass ? strnlen(pass, sizeof(conf.sta.password)) : 0;
    memcpy(conf.sta.ssid, ssid ? ssid : "", slen);
    memcpy(conf.sta.password, pass ? pass : "", plen);
    conf.sta.threshold.authmode = plen ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    esp_wifi_disconnect();
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &conf));
    s_staAutoConnect = true;
    esp_wifi_connect();
}

void netWifiRebegin() {
    s_wifiLinked = false;
    s_staAutoConnect = false;
    esp_wifi_disconnect();
    esp_wifi_stop();
    vTaskDelay(pdMS_TO_TICKS(10));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    s_staAutoConnect = true;
    ESP_ERROR_CHECK(esp_wifi_start());
    applyWifiRadio();
}

void netWifiStartAp() {
    s_staAutoConnect = false;
    wifi_config_t ap = {};
    strlcpy((char *)ap.ap.ssid, AP_NAME, sizeof(ap.ap.ssid));
    ap.ap.ssid_len = (uint8_t)strlen(AP_NAME);
    ap.ap.max_connection = 4;
    ap.ap.authmode = WIFI_AUTH_OPEN;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
    esp_wifi_start();
    applyWifiRadio();
}

void netWifiStopAp() {
    wifi_mode_t mode = WIFI_MODE_NULL;
    if (esp_wifi_get_mode(&mode) == ESP_OK && mode != WIFI_MODE_STA) {
        esp_wifi_set_mode(WIFI_MODE_STA);
    }
    applyWifiRadio();
    startMdns();
}

void netWifiClearAndRestart() {
    esp_wifi_restore();
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
}

bool netWifiConnected() { return s_wifiLinked; }

int netWifiRssi() {
    wifi_ap_record_t ap = {};
    return (s_wifiLinked && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) ? ap.rssi : -127;
}

void netWifiIp(char *out, size_t cap) {
    if (!cap) return;
    esp_netif_ip_info_t info = {};
    if (s_wifiLinked && s_staNetif && esp_netif_get_ip_info(s_staNetif, &info) == ESP_OK) {
        snprintf(out, cap, IPSTR, IP2STR(&info.ip));
    } else {
        strlcpy(out, "0.0.0.0", cap);
    }
}

void webBegin(bool apMode) {
    s_apMode = apMode;
    if (apMode && s_dnsFd < 0) s_dnsFd = openNonBlockUdp(53);
    if (!apMode && s_dnsFd >= 0) { close(s_dnsFd); s_dnsFd = -1; }
    if (!apMode && s_udpDiscFd < 0) s_udpDiscFd = openNonBlockUdp(DISCOVERY_PORT);
    if (s_httpd) return;

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = HTTP_PORT;
    cfg.stack_size = 8192;
    cfg.max_uri_handlers = 16;
    cfg.max_open_sockets = 6;
    cfg.lru_purge_enable = true;
    cfg.recv_wait_timeout = 5;
    cfg.send_wait_timeout = 5;
    cfg.keep_alive_enable = true;
    cfg.keep_alive_idle = 15;
    cfg.keep_alive_interval = 5;
    cfg.keep_alive_count = 3;
    cfg.core_id = 0;
    cfg.close_fn = onSessionClose;

    if (httpd_start(&s_httpd, &cfg) != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed");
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
    regRoute("/ws", HTTP_GET, handleWs, true);
    httpd_register_err_handler(s_httpd, HTTPD_404_NOT_FOUND, handleNotFound);
    ESP_LOGI(TAG, "http server started (%s)", apMode ? "AP" : "STA");
}

void webStopApDns() {
    s_apMode = false;
    if (s_dnsFd >= 0) { close(s_dnsFd); s_dnsFd = -1; }
}

void webPollServices() {
    pollApDns();
    pollUdpDiscovery();
}

void webNotifyCmd() {
    if (s_httpd && s_wsFd >= 0) httpd_queue_work(s_httpd, wsFlushCmdsWork, nullptr);
}

bool webWsConnected() {
    if (s_wsFd < 0) return false;
    stateLock();
    uint32_t rx = g_state.pc.lastRxMs;
    stateUnlock();
    return rx != 0 && (millisNow() - rx < WS_STALE_MS);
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
