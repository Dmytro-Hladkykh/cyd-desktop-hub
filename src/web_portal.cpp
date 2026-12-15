#include "web_portal.h"
#include "crash_log.h"
#include "storage.h"
#include "ui.h"
#include "web_page_gz.h"
#include <lvgl.h>
#include <WiFi.h>
#include <WebServer.h>
#include <WiFiUdp.h>
#include <Update.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <lwip/sockets.h>
#include <ArduinoJson.h>
#include <math.h>

// The stock server gives a connected-but-silent client HTTP_MAX_DATA_WAIT (5 s) and
// serves nobody else meanwhile. Browsers open such sockets ahead of time, so a few
// of them were enough to time out the PC app. Real clients send the request right
// after connecting, so drop a silent one quickly.
class CydWebServer : public WebServer {
public:
    using WebServer::WebServer;
    void dropIdleClient(uint32_t idleMs) {
        if (_currentStatus != HC_WAIT_READ || _currentClient.available()) return;
        if (millis() - _statusChange < idleMs) return;
        _currentClient.stop();
        _currentClient = WiFiClient();
        _currentStatus = HC_NONE;
    }
};

static const uint32_t WEB_IDLE_CLIENT_MS = 500;
static CydWebServer server(HTTP_PORT);
static WiFiUDP s_udp;
static bool s_started = false;
static bool s_wakeSent = false;

static const char *const CT_JSON = "application/json";
static const char *const DISCOVERY_MAGIC = "CYDHUB?";
static const char *const WAKE_SUB_MAGIC = "CYDHUB+";
static const char *const WAKE_MSG = "CYDHUB!";
static const uint32_t WAKE_SUB_TTL_MS = 30000;  // app re-subscribes every 10 s
static const size_t MAX_PC_BODY = 4096;
static const size_t MAX_SETTINGS_BODY = 3072;
static const size_t MAX_PAIR_BODY = 512;
static const size_t MAX_UNPAIR_BODY = 256;

// Body of the current JSON POST, filled by JsonBodyHandler. Requests are handled one
// at a time in the loop task, so one static buffer serves every route and nothing is
// allocated per request.
static const size_t MAX_JSON_BODY = MAX_PC_BODY;
static_assert(MAX_SETTINGS_BODY <= MAX_JSON_BODY && MAX_PAIR_BODY <= MAX_JSON_BODY &&
                  MAX_UNPAIR_BODY <= MAX_JSON_BODY,
              "s_jsonBody must fit every JSON route");
static char s_jsonBody[MAX_JSON_BODY + 1];
static size_t s_jsonLen = 0;
static bool s_jsonShort = false;  // client sent less than Content-Length

static void sendApiHeaders() {
    server.sendHeader("Cache-Control", "no-store");
    server.sendHeader("X-Content-Type-Options", "nosniff");
}

static void sendOk() {
    sendApiHeaders();
    server.send(200, CT_JSON, "{\"ok\":true}");
}

static void sendErr(int code, const char *err = nullptr) {
    sendApiHeaders();
    if (err) {
        char buf[64];
        snprintf(buf, sizeof(buf), "{\"ok\":false,\"error\":\"%s\"}", err);
        server.send(code, CT_JSON, buf);
    } else {
        server.send(code, CT_JSON, "{\"ok\":false}");
    }
}

static bool constTimeEq(const char *a, const char *b, size_t len) {
    uint8_t diff = 0;
    for (size_t i = 0; i < len; ++i) diff |= (uint8_t)a[i] ^ (uint8_t)b[i];
    return diff == 0;
}

static bool contentTooLarge(size_t maxLen) {
    int cl = server.clientContentLength();
    return cl < 0 || (size_t)cl > maxLen;
}

static bool normalizedHost(String &hostOut) {
    String host = server.hostHeader();
    if (!host.length()) return false;
    int colon = host.lastIndexOf(':');
    if (colon > 0) {
        String port = host.substring(colon + 1);
        if (port == String(HTTP_PORT)) host = host.substring(0, colon);
        else return false;
    }
    if (!host.equalsIgnoreCase(WiFi.localIP().toString()) &&
        !host.equalsIgnoreCase(HOSTNAME ".local") &&
        !host.equalsIgnoreCase(HOSTNAME)) {
        return false;
    }
    hostOut = host;
    return true;
}

static bool validHostHeader() {
    String host;
    return normalizedHost(host);
}

// Returns nullptr if the request passes the same-origin checks, else the error code.
static const char *sameOriginError(bool requireUiHeader) {
    String normHost;
    if (!normalizedHost(normHost)) return "host";
    String origin = server.header("Origin");
    if (origin.length() > 0) {
        String rawHost = server.hostHeader();
        if (!origin.equalsIgnoreCase("http://" + normHost) &&
            !origin.equalsIgnoreCase("http://" + rawHost)) {
            return "origin";
        }
    }
    if (requireUiHeader && server.header("X-CYD-UI") != "1") return "csrf";
    return nullptr;
}

static bool sameOriginOk(bool requireUiHeader) {
    const char *err = sameOriginError(requireUiHeader);
    if (err) sendErr(403, err);
    return !err;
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

static int tokenSlot() {
    String tok = server.header("X-CYD-Token");
    if (tok.length() != TOKEN_LEN) return -1;
    int slot = -1;
    stateLock();
    for (int i = 0; i < MAX_PAIRED; ++i) {
        const char *stored = g_state.settings.paired[i].token;
        if (stored[0] && strlen(stored) == TOKEN_LEN && constTimeEq(tok.c_str(), stored, TOKEN_LEN)) slot = i;
    }
    stateUnlock();
    return slot;
}

static bool requireToken() {
    if (tokenSlot() >= 0) return true;
    sendErr(401, "unpaired");
    return false;
}

// Stack-buffered Print sink so JSON responses stream directly without growing a
// multi-KB heap String via realloc() while netTask holds mbedTLS buffers.
class WebJsonSink : public Print {
public:
    size_t write(uint8_t b) override {
        _buf[_pos++] = (char)b;
        if (_pos == sizeof(_buf)) flushBuf();
        return 1;
    }
    size_t write(const uint8_t *buf, size_t size) override {
        size_t sent = 0;
        while (sent < size) {
            size_t room = sizeof(_buf) - _pos;
            size_t take = (size - sent < room) ? (size - sent) : room;
            memcpy(_buf + _pos, buf + sent, take);
            _pos += take;
            sent += take;
            if (_pos == sizeof(_buf)) flushBuf();
        }
        return size;
    }
    void flushBuf() {
        if (!_pos) return;
        server.sendContent(_buf, _pos);
        _pos = 0;
    }

private:
    char _buf[256];
    size_t _pos = 0;
};

static void sendJson(JsonDocument &doc, int code = 200) {
    size_t len = measureJson(doc);
    sendApiHeaders();
    server.setContentLength(len);
    server.send(code, CT_JSON, "");
    WebJsonSink sink;
    serializeJson(doc, sink);
    sink.flushBuf();
}

static String boardId() {
    uint8_t mac[6];
    WiFi.macAddress(mac);
    char buf[13];
    snprintf(buf, sizeof(buf), "%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return buf;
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

bool pcIngestJson(const char *json, size_t len, bool viaSerial) {
    if (!json || len == 0 || len > MAX_PC_BODY) return false;
    JsonDocument doc;
    if (deserializeJson(doc, json, len)) return false;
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

    LiveData lv;
    memset(&lv, 0, sizeof(lv));
    JsonObject jl = doc["live"];
    if (!jl.isNull()) {
        const char *st = jl["state"] | "";
        lv.active = true;
        lv.pregame = strcmp(st, "PREGAME") == 0;
        sanitizeText(jl["map"] | "", lv.map, sizeof(lv.map));
        sanitizeText(jl["mode"] | "", lv.mode, sizeof(lv.mode));
        lv.ally = constrain(jl["ally"] | 0, 0, 99);
        lv.enemy = constrain(jl["enemy"] | 0, 0, 99);
        for (JsonObject jp : jl["players"].as<JsonArray>()) {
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

    MediaData md;
    memset(&md, 0, sizeof(md));
    JsonObject jm = doc["media"];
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

static void handlePc() {
    if (!requireToken()) return;
    if (contentTooLarge(MAX_PC_BODY)) {
        sendErr(413, "too_large");
        return;
    }
    if (s_jsonShort || !pcIngestJson(s_jsonBody, s_jsonLen, false)) {
        sendErr(400);
        return;
    }
    char cmd[16] = "";
    bool syncCfg = false;
    stateLock();
    popPendingCmd(cmd, sizeof(cmd));
    if (g_state.agentConfigDirty) {
        syncCfg = true;
        g_state.agentConfigDirty = false;
    }
    stateUnlock();
    if (cmd[0]) s_wakeSent = false;  // re-arm wake if another queued command remains
    if (cmd[0] || syncCfg) {
        JsonDocument resp;
        resp["ok"] = true;
        if (cmd[0]) resp["cmd"] = cmd;
        if (syncCfg) resp["sync"] = true;
        sendJson(resp);
    } else {
        sendOk();
    }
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

static int b64Val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return 26 + (c - 'a');
    if (c >= '0' && c <= '9') return 52 + (c - '0');
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static size_t b64DecodeExact(const char *src, size_t len, uint8_t *dst, size_t cap) {
    if (len == 0 || (len & 3) != 0) return 0;
    size_t out = 0;
    for (size_t i = 0; i < len; i += 4) {
        int a = b64Val(src[i]), b = b64Val(src[i + 1]);
        bool p2 = (src[i + 2] == '='), p3 = (src[i + 3] == '=');
        int c = p2 ? 0 : b64Val(src[i + 2]);
        int d = p3 ? 0 : b64Val(src[i + 3]);
        if (a < 0 || b < 0 || c < 0 || d < 0) return 0;
        if (p2 && !p3) return 0;
        if ((p2 || p3) && i + 4 != len) return 0;
        uint32_t v = ((uint32_t)a << 18) | ((uint32_t)b << 12) | ((uint32_t)c << 6) | (uint32_t)d;
        if (out >= cap) return 0;
        dst[out++] = (uint8_t)((v >> 16) & 0xFF);
        if (!p2) {
            if (out >= cap) return 0;
            dst[out++] = (uint8_t)((v >> 8) & 0xFF);
        }
        if (!p3) {
            if (out >= cap) return 0;
            dst[out++] = (uint8_t)(v & 0xFF);
        }
    }
    return out;
}

// Incremental base64 decoder for request bodies that arrive in raw chunks.
class B64Stream {
public:
    void begin(uint8_t *dst, size_t cap) {
        _dst = dst;
        _cap = cap;
        _out = 0;
        _quadLen = 0;
        _padded = false;
        _bad = (dst == nullptr);
    }
    void feed(const uint8_t *p, size_t n) {
        for (size_t i = 0; i < n && !_bad; ++i) feedChar((char)p[i]);
    }
    void operator()(const uint8_t *p, size_t n) { feed(p, n); }  // readRawBody() sink
    void fail() { _bad = true; }
    // True when all input was valid base64 that decoded to exactly `cap` bytes.
    bool complete() const { return !_bad && _quadLen == 0 && _out == _cap; }

private:
    void feedChar(char ch) {
        if (_padded) {  // nothing may follow '=' padding
            _bad = true;
            return;
        }
        _quad[_quadLen++] = ch;
        if (_quadLen < 4) return;
        _quadLen = 0;
        size_t room = _cap - _out;
        size_t n = b64DecodeExact(_quad, 4, _dst + _out, room < 3 ? room : 3);
        if (n == 0) {
            _bad = true;
            return;
        }
        _out += n;
        _padded = (_quad[3] == '=');
    }

    uint8_t *_dst = nullptr;
    size_t _cap = 0;
    size_t _out = 0;
    size_t _quadLen = 0;
    bool _padded = false;
    bool _bad = true;
    char _quad[4];
};

// handleClient() watchdog. WebServer has two multipart reads that can block the loop
// task, so UI and HTTP, for good: the file loop waits for each byte with no timeout
// while the socket is open (_uploadReadByte), and the text-field loop retries
// readStringUntil() without checking for a disconnect. Any POST with a multipart
// body reaches them, whatever the route. A periodic timer watches each
// handleClient() call: after WEB_STALL_US without progress it shuts the client
// socket down, which ends the file loop; if the call still has not returned
// WEB_HANG_US later, it records "web_hang" and restarts the board.
static const uint32_t WEB_STALL_MS = 10000UL;
static const uint32_t WEB_HANG_MS = 20000UL;
static esp_timer_handle_t s_webWdt = nullptr;
static volatile bool s_webBusy = false;
static volatile bool s_webShut = false;
static volatile uint32_t s_webDeadline = 0;

static void webProgress() { s_webDeadline = millis() + WEB_STALL_MS; }

static void webWdtTick(void *) {
    if (!s_webBusy) return;
    uint32_t now = millis();
    if ((int32_t)(now - s_webDeadline) < 0) return;
    if (!s_webShut) {
        // The loop task is stuck inside handleClient(), so the current client is
        // not changing under us.
        s_webShut = true;
        s_webDeadline = now + WEB_HANG_MS;
        int fd = server.client().fd();
        Serial.printf("[web] request stalled, closing client (fd %d)\n", fd);
        if (fd >= 0) shutdown(fd, SHUT_RDWR);
        return;
    }
    crashLogRestart(CrashRestart::WebHang);
}

static const uint32_t RAW_BODY_IDLE_MS = 2000;

// Reads the request body at RAW_START in min(remaining, buf) pieces, the way
// ESPHome loops over httpd_req_recv(). WebServer's own raw loop asks readBytes()
// for a full buffer every time, so it stalls on a short last piece until the
// socket timeout. Marking the body consumed makes WebServer skip that loop.
// Returns the number of bytes read; fewer than Content-Length means the client
// stopped sending.
template <class Sink>
static size_t readRawBody(HTTPRaw &r, Sink &&sink) {
    size_t want = (size_t)server.clientContentLength();
    size_t got = 0;
    WiFiClient client = server.client();
    uint32_t lastData = millis();
    while (got < want) {
        int avail = client.available();
        if (avail > 0) {
            size_t n = want - got;
            if (n > (size_t)avail) n = (size_t)avail;
            if (n > sizeof(r.buf)) n = sizeof(r.buf);
            int rd = client.read(r.buf, n);
            if (rd > 0) {
                sink(r.buf, (size_t)rd);
                webProgress();
                got += (size_t)rd;
                lastData = millis();
                continue;
            }
        }
        if (!client.connected() || millis() - lastData > RAW_BODY_IDLE_MS) break;
        delay(1);
    }
    return got;
}

// Tells WebServer the body has been dealt with (read, or deliberately left unread
// for a request we are going to reject), so it skips its own read loop.
static void markRawBodyDone(HTTPRaw &r) {
    r.totalSize = (size_t)server.clientContentLength();
}

// /api/media-art receives the body as a raw stream and base64-decodes it chunk by
// chunk straight into g_state.mediaArt. The default WebServer path buffers the body
// with realloc() and then copies it into a String (two ~8 KB heap blocks); while
// netTask holds TLS buffers that copy fails and String::move() dereferences NULL
// (LoadProhibited in WebServer::_parseRequest).
// Safe to write g_state.mediaArt here: it is read only by the UI, which runs in
// this same loop task after handleClient() returns.
class MediaArtHandler : public RequestHandler {
public:
    bool canHandle(HTTPMethod method, String uri) override {
        return method == HTTP_POST && uri == "/api/media-art";
    }
    bool canRaw(String uri) override { return uri == "/api/media-art"; }

    void raw(WebServer &, String, HTTPRaw &r) override {
        if (r.status == RAW_START) {
            _sawRaw = true;
            _authed = tokenSlot() >= 0;
            _tooLarge = contentTooLarge(MEDIA_ART_B64_LEN);
            _total = 0;
            _dec.begin(g_state.mediaArt, MEDIA_ART_BYTES);
            if (_authed && !_tooLarge) _total = readRawBody(r, _dec);
            markRawBodyDone(r);
            return;
        }
        if (r.status == RAW_ABORTED) _dec.fail();
    }

    bool handle(WebServer &, HTTPMethod method, String uri) override {
        if (!canHandle(method, uri)) return false;
        bool sawRaw = _sawRaw;
        bool authed = sawRaw ? _authed : (tokenSlot() >= 0);
        bool tooLarge = sawRaw ? _tooLarge : contentTooLarge(MEDIA_ART_B64_LEN);
        size_t total = sawRaw ? _total : 0;
        _sawRaw = false;
        _authed = false;
        _tooLarge = false;
        _total = 0;
        if (!authed) {
            sendErr(401, "unpaired");
            return true;
        }
        if (tooLarge) {
            sendErr(413, "too_large");
            return true;
        }
        if (!sawRaw && server.clientContentLength() > 0) {
            sendErr(400, "bad_body");
            return true;
        }
        if (total == 0) {
            stateLock();
            g_state.mediaArtValid = false;
            g_state.dirtyMediaArt = true;
            stateUnlock();
            sendOk();
            return true;
        }
        bool ok = total == MEDIA_ART_B64_LEN && _dec.complete();
        stateLock();
        g_state.mediaArtValid = ok;
        g_state.dirtyMediaArt = true;
        stateUnlock();
        if (!ok) {
            sendErr(400, total != MEDIA_ART_B64_LEN ? "bad_size" : "bad_b64");
            return true;
        }
        sendOk();
        return true;
    }

private:
    B64Stream _dec;
    bool _sawRaw = false;
    bool _authed = false;
    bool _tooLarge = false;
    size_t _total = 0;
};

// POST /api/macro-icon/<slot>: same streaming approach as media art. The slot is in
// the path because WebServer does not parse query arguments on the raw-body path.
class MacroIconHandler : public RequestHandler {
public:
    bool canHandle(HTTPMethod method, String uri) override {
        return method == HTTP_POST && uri.startsWith(PREFIX);
    }
    bool canRaw(String uri) override { return uri.startsWith(PREFIX); }

    void raw(WebServer &, String uri, HTTPRaw &r) override {
        if (r.status == RAW_START) {
            release();
            _sawRaw = true;
            _slot = slotFromUri(uri);
            _originErr = sameOriginError(true);
            _tooLarge = contentTooLarge(MACRO_ICON_B64_LEN);
            _total = 0;
            _oom = false;
            if (!_originErr && _slot >= 0 && !_tooLarge && server.clientContentLength() > 0) {
                _buf = (uint8_t *)malloc(MACRO_ICON_BYTES);
                _oom = (_buf == nullptr);
            }
            _dec.begin(_buf, MACRO_ICON_BYTES);
            if (_buf) _total = readRawBody(r, _dec);
            markRawBodyDone(r);
            return;
        }
        if (r.status == RAW_ABORTED) {
            _dec.fail();
            release();
        }
    }

    bool handle(WebServer &, HTTPMethod method, String uri) override {
        if (!canHandle(method, uri)) return false;
        if (!_sawRaw) {
            release();
            _slot = slotFromUri(uri);
            _originErr = sameOriginError(true);
            _tooLarge = contentTooLarge(MACRO_ICON_B64_LEN);
            _total = 0;
            _oom = false;
        }
        reply();
        release();
        return true;
    }

private:
    static constexpr const char *PREFIX = "/api/macro-icon/";

    static int slotFromUri(const String &uri) {
        const char *s = uri.c_str() + strlen(PREFIX);
        if (!*s || strlen(s) > 2) return -1;
        for (const char *p = s; *p; ++p)
            if (!isdigit((unsigned char)*p)) return -1;
        int slot = atoi(s);
        return slot < MACRO_COUNT ? slot : -1;
    }

    void reply() {
        if (_originErr) { sendErr(403, _originErr); return; }
        if (_slot < 0) { sendErr(400, "bad_slot"); return; }
        if (_tooLarge) { sendErr(413, "too_large"); return; }
        if (_oom) { sendErr(500, "oom"); return; }  // before the empty check: _total stays 0
        if (!_sawRaw && server.clientContentLength() > 0) { sendErr(400, "bad_body"); return; }
        if (_total == 0) {
            storageSaveMacroIcon((uint8_t)_slot, nullptr);
            stateLock();
            g_state.macroIconMask &= (uint8_t)~(1U << _slot);
            g_state.dirtyMacroIcons = true;
            stateUnlock();
            sendOk();
            return;
        }
        if (_total != MACRO_ICON_B64_LEN || !_buf) { sendErr(400, "bad_size"); return; }
        if (!_dec.complete()) { sendErr(400, "bad_b64"); return; }
        if (!storageSaveMacroIcon((uint8_t)_slot, _buf)) { sendErr(500, "flash"); return; }
        stateLock();
        if (!g_state.macroIcons[_slot]) {
            g_state.macroIcons[_slot] = _buf;  // state takes ownership
            _buf = nullptr;
        } else {
            memcpy(g_state.macroIcons[_slot], _buf, MACRO_ICON_BYTES);
        }
        g_state.macroIconMask |= (uint8_t)(1U << _slot);
        g_state.dirtyMacroIcons = true;
        stateUnlock();
        sendOk();
    }

    void release() {
        free(_buf);
        _buf = nullptr;
        _sawRaw = false;
        _originErr = nullptr;
        _slot = -1;
        _tooLarge = false;
        _oom = false;
        _total = 0;
    }

    B64Stream _dec;
    uint8_t *_buf = nullptr;
    const char *_originErr = nullptr;
    int _slot = -1;
    bool _sawRaw = false;
    bool _tooLarge = false;
    bool _oom = false;
    size_t _total = 0;
};

// JSON POST routes read their body through the raw path into s_jsonBody instead of
// WebServer's plain-body String copy, which has the same NULL-String crash as
// media-art had when the heap has no block of that size. The route function still
// does its own auth and size checks and then parses s_jsonBody.
class JsonBodyHandler : public RequestHandler {
public:
    JsonBodyHandler(const char *uri, size_t maxLen, void (*fn)()) : _uri(uri), _maxLen(maxLen), _fn(fn) {}

    bool canHandle(HTTPMethod method, String uri) override { return method == HTTP_POST && uri == _uri; }
    bool canRaw(String uri) override { return uri == _uri; }

    void raw(WebServer &, String, HTTPRaw &r) override {
        if (r.status != RAW_START) return;
        _sawRaw = true;
        s_jsonLen = 0;
        s_jsonShort = false;
        if (!contentTooLarge(_maxLen)) {
            // readRawBody stops at Content-Length, which is <= _maxLen <= MAX_JSON_BODY.
            size_t got = readRawBody(r, [](const uint8_t *p, size_t n) {
                memcpy(s_jsonBody + s_jsonLen, p, n);
                s_jsonLen += n;
            });
            s_jsonShort = got < (size_t)server.clientContentLength();
        }
        s_jsonBody[s_jsonLen] = '\0';
        markRawBodyDone(r);
    }

    bool handle(WebServer &, HTTPMethod method, String uri) override {
        if (!canHandle(method, uri)) return false;
        if (!_sawRaw) {
            s_jsonLen = 0;
            s_jsonShort = server.clientContentLength() > 0;
            s_jsonBody[0] = '\0';
        }
        _fn();
        s_jsonLen = 0;
        s_jsonShort = false;
        s_jsonBody[0] = '\0';
        _sawRaw = false;
        return true;
    }

private:
    const char *_uri;
    size_t _maxLen;
    void (*_fn)();
    bool _sawRaw = false;
};

static void handleIndex() {
    server.sendHeader("Cache-Control", "no-store");
    server.sendHeader("X-Content-Type-Options", "nosniff");
    server.sendHeader("X-Frame-Options", "DENY");
    server.sendHeader("Referrer-Policy", "no-referrer");
    server.sendHeader(
        "Content-Security-Policy",
        "default-src 'self'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; img-src 'self' data:; connect-src 'self'; frame-ancestors 'none'");
    server.sendHeader("Content-Encoding", "gzip");
    server.sendHeader("Vary", "Accept-Encoding");
    server.send_P(200, "text/html; charset=utf-8", (const char *)WEB_INDEX_HTML_GZ, WEB_INDEX_HTML_GZ_LEN);
}

static void handleState() {
    if (!validHostHeader()) {
        sendErr(403, "host");
        return;
    }
    UserSettings s;
    bool pcOnline;
    char valErr[48];
    int ldr;
    uint8_t iconMask;
    stateLock();
    s = g_state.settings;
    pcOnline = g_state.pc.lastRxMs && millis() - g_state.pc.lastRxMs < PC_TIMEOUT_MS;
    strlcpy(valErr, g_state.val.error, sizeof(valErr));
    ldr = g_state.ldrRaw;
    iconMask = g_state.macroIconMask;
    stateUnlock();

    JsonDocument doc;
    JsonObject js = doc["settings"].to<JsonObject>();
    js["city"] = s.city;
    js["lat"] = serialized(String(s.lat, 4));
    js["lon"] = serialized(String(s.lon, 4));
    js["tz"] = s.tz;
    js["region"] = s.region;
    js["rname"] = s.riotName;
    js["rtag"] = s.riotTag;

    size_t kl = strlen(s.apiKey);
    if (kl) {
        char masked[24];
        snprintf(masked, sizeof(masked), "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2%s", kl > 4 ? s.apiKey + kl - 4 : "");
        js["apikey"] = masked;
    } else {
        js["apikey"] = "";
    }
    js["brightness"] = s.brightness;
    js["autodim"] = s.autoDim;
    js["autoswitch"] = s.autoSwitch;
    js["lang"] = s.lang == 1 ? "uk" : "en";
    js["enemy_stats"] = s.showEnemyStats;
    js["rotation"] = s.rotation;
    js["night_clock"] = s.nightClock;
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
        o["label"] = s.macros[i].label;
        o["action"] = s.macros[i].action;
        o["icon"] = s.macros[i].icon;
        o["color"] = s.macros[i].color;
        o["toggle"] = s.macros[i].toggle != 0;
        o["has_icon"] = (iconMask & (1U << i)) != 0;
    }
    JsonArray pcs = doc["paired"].to<JsonArray>();
    for (int i = 0; i < MAX_PAIRED; ++i) {
        if (!s.paired[i].token[0]) continue;
        JsonObject o = pcs.add<JsonObject>();
        o["slot"] = i;
        o["name"] = s.paired[i].name;
    }

    JsonObject st = doc["status"].to<JsonObject>();
    st["id"] = boardId();
    st["ip"] = WiFi.localIP().toString();
    st["rssi"] = WiFi.RSSI();
    st["wifi_drops"] = g_state.wifiDrops;
    if (g_state.wifiDrops) st["wifi_reason"] = WiFi.disconnectReasonName((wifi_err_reason_t)g_state.wifiLastReason);
    st["uptime"] = millis() / 1000;
    st["heap"] = ESP.getFreeHeap();
    st["pc"] = pcOnline;
    st["ldr"] = ldr;
    st["val_error"] = valErr;
    st["fw"] = FW_VERSION;
    crashLogToJson(st["crash"].to<JsonObject>());
    st["app_url"] = APP_RELEASES_URL;
    st["install_cmd"] = APP_INSTALL_CMD;
    sendJson(doc);
}

static void copyField(JsonDocument &doc, const char *key, char *dst, size_t cap, bool *changed = nullptr) {
    if (!doc[key].is<const char *>()) return;
    char clean[80];
    sanitizeText(doc[key].as<const char *>(), clean, min(cap, sizeof(clean)));
    if (strcmp(dst, clean) != 0) {
        strlcpy(dst, clean, cap);
        if (changed) *changed = true;
    }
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

static void handleSettings() {
    if (!sameOriginOk(true)) return;
    if (contentTooLarge(MAX_SETTINGS_BODY)) {
        sendErr(413, "too_large");
        return;
    }
    JsonDocument doc;
    if (s_jsonShort || deserializeJson(doc, (const char *)s_jsonBody, s_jsonLen)) {
        sendErr(400);
        return;
    }

    bool preview = doc["preview"] | false;
    bool locChanged = false, valChanged = false;

    uint32_t parsedColors[CUSTOM_COLOR_COUNT];
    bool hasColors = false;
    if (doc["custom_colors"].is<JsonArray>()) {
        JsonArray arr = doc["custom_colors"].as<JsonArray>();
        if ((int)arr.size() != CUSTOM_COLOR_COUNT) { sendErr(400, "bad_colors"); return; }
        for (int i = 0; i < CUSTOM_COLOR_COUNT; ++i) {
            if (!arr[i].is<const char *>() || !parseHexColor(arr[i].as<const char *>(), parsedColors[i])) {
                sendErr(400, "bad_colors");
                return;
            }
        }
        hasColors = true;
    }

    uint8_t parsedOrd[SCREEN_COUNT];
    uint8_t parsedMask = 0;
    bool hasScreens = false;
    bool hasTickers = false, hasMacros = false;
    char parsedTickers[TICKER_COUNT][12];
    MacroSlot parsedMacros[MACRO_COUNT];
    bool hasLat = false, hasLon = false, hasRegion = false, hasApiKey = false;
    float parsedLat = 0.0f, parsedLon = 0.0f;
    const char *parsedRegion = nullptr;
    String parsedKey;

    if (!preview) {
        if (doc["screens"].is<JsonArray>()) {
            JsonArray arr = doc["screens"].as<JsonArray>();
            if ((int)arr.size() != SCREEN_COUNT) { sendErr(400, "bad_screens"); return; }
            for (int i = 0; i < SCREEN_COUNT; ++i) {
                int id = arr[i]["id"] | -1;
                bool on = arr[i]["on"] | false;
                if (id < 0 || id >= SCREEN_COUNT) { sendErr(400, "bad_screens"); return; }
                parsedOrd[i] = (uint8_t)id;
                if (on) parsedMask |= (uint8_t)(1U << id);
            }
            if (!screenOrderValid(parsedOrd) || parsedMask == 0) { sendErr(400, "bad_screens"); return; }
            hasScreens = true;
        }
        if (doc["lat"].is<float>()) {
            parsedLat = doc["lat"].as<float>();
            if (!isfinite(parsedLat) || parsedLat < -90.0f || parsedLat > 90.0f) { sendErr(400, "bad_coords"); return; }
            hasLat = true;
        }
        if (doc["lon"].is<float>()) {
            parsedLon = doc["lon"].as<float>();
            if (!isfinite(parsedLon) || parsedLon < -180.0f || parsedLon > 180.0f) { sendErr(400, "bad_coords"); return; }
            hasLon = true;
        }
        if (doc["region"].is<const char *>()) {
            parsedRegion = doc["region"].as<const char *>();
            if (!validRegion(parsedRegion)) { sendErr(400, "bad_region"); return; }
            hasRegion = true;
        }
        if (doc["apikey"].is<const char *>()) {
            parsedKey = doc["apikey"].as<const char *>();
            parsedKey.trim();
            bool ok = parsedKey.length() > 0 && parsedKey.length() < sizeof(g_state.settings.apiKey);
            for (size_t i = 0; ok && i < parsedKey.length(); ++i)
                ok = isalnum((unsigned char)parsedKey[i]) || parsedKey[i] == '-' || parsedKey[i] == '_';
            if (!ok) { sendErr(400, "bad_apikey"); return; }
            hasApiKey = true;
        }
        if (doc["tickers"].is<JsonArray>()) {
            JsonArray arr = doc["tickers"].as<JsonArray>();
            if ((int)arr.size() != TICKER_COUNT) { sendErr(400, "bad_tickers"); return; }
            for (int i = 0; i < TICKER_COUNT; ++i) {
                if (!arr[i].is<const char *>() || !validTickerId(arr[i].as<const char *>())) {
                    sendErr(400, "bad_tickers");
                    return;
                }
                strlcpy(parsedTickers[i], arr[i].as<const char *>(), sizeof(parsedTickers[i]));
            }
            hasTickers = true;
        }
        if (doc["macros"].is<JsonArray>()) {
            JsonArray arr = doc["macros"].as<JsonArray>();
            if ((int)arr.size() != MACRO_COUNT) { sendErr(400, "bad_macros"); return; }
            memset(parsedMacros, 0, sizeof(parsedMacros));
            for (int i = 0; i < MACRO_COUNT; ++i) {
                sanitizeText(arr[i]["label"] | "", parsedMacros[i].label, sizeof(parsedMacros[i].label));
                sanitizeText(arr[i]["action"] | "", parsedMacros[i].action, sizeof(parsedMacros[i].action));
                if (!validMacroAction(parsedMacros[i].action)) { sendErr(400, "bad_macros"); return; }
                parsedMacros[i].icon = (uint8_t)constrain(arr[i]["icon"] | 0, 0, MACRO_ICON_COUNT - 1);
                parsedMacros[i].color = (uint8_t)constrain(arr[i]["color"] | (i % MACRO_COLOR_COUNT), 0, MACRO_COLOR_COUNT - 1);
                parsedMacros[i].toggle = (arr[i]["toggle"] | false) ? 1 : 0;
            }
            hasMacros = true;
        }
    }

    stateLock();
    UserSettings &s = g_state.settings;
    if (doc["brightness"].is<int>()) s.brightness = constrain(doc["brightness"].as<int>(), BRIGHTNESS_MIN, BRIGHTNESS_MAX);
    if (doc["night_brightness"].is<int>())
        s.nightBrightness = constrain(doc["night_brightness"].as<int>(), NIGHT_BRIGHTNESS_MIN, NIGHT_BRIGHTNESS_MAX);
    if (doc["theme"].is<int>()) s.theme = (uint8_t)constrain(doc["theme"].as<int>(), 0, THEME_COUNT - 1);
    if (hasColors) memcpy(s.customColors, parsedColors, sizeof(parsedColors));
    if (!preview) {
        copyField(doc, "city", s.city, sizeof(s.city), &locChanged);
        if (hasLat && fabsf(parsedLat - s.lat) > 1e-5f) { s.lat = parsedLat; locChanged = true; }
        if (hasLon && fabsf(parsedLon - s.lon) > 1e-5f) { s.lon = parsedLon; locChanged = true; }
        copyField(doc, "tz", s.tz, sizeof(s.tz));
        if (hasRegion && strcmp(s.region, parsedRegion) != 0) {
            strlcpy(s.region, parsedRegion, sizeof(s.region));
            valChanged = true;
        }
        copyField(doc, "rname", s.riotName, sizeof(s.riotName), &valChanged);
        copyField(doc, "rtag", s.riotTag, sizeof(s.riotTag), &valChanged);
        if (hasApiKey && parsedKey != s.apiKey) {
            strlcpy(s.apiKey, parsedKey.c_str(), sizeof(s.apiKey));
            valChanged = true;
        }
        if (doc["autodim"].is<bool>()) s.autoDim = doc["autodim"];
        if (doc["autoswitch"].is<bool>()) s.autoSwitch = doc["autoswitch"];
        if (doc["lang"].is<const char *>()) {
            uint8_t nl = strcmp(doc["lang"].as<const char *>(), "uk") == 0 ? 1 : 0;
            if (nl != s.lang) { s.lang = nl; g_state.agentConfigDirty = true; }
        }
        if (doc["enemy_stats"].is<bool>()) {
            bool ne = doc["enemy_stats"];
            if (ne != s.showEnemyStats) { s.showEnemyStats = ne; g_state.agentConfigDirty = true; }
            g_state.dirtyLive = true;
        }
        if (hasScreens) {
            uint8_t oldMask = s.screenMask;
            bool liveWasOn = screenEnabled(s, SCR_LIVE);
            bool valWasOn = screenEnabled(s, SCR_VALORANT);
            bool wxWasOn = screenEnabled(s, SCR_WEATHER);
            bool tkWasOn = screenEnabled(s, SCR_TICKER);
            memcpy(s.screenOrder, parsedOrd, sizeof(parsedOrd));
            s.screenMask = parsedMask;
            if (oldMask != s.screenMask) g_state.agentConfigDirty = true;
            bool liveNowOn = screenEnabled(s, SCR_LIVE);
            if (liveWasOn != liveNowOn && !liveNowOn) {
                memset(&g_state.live, 0, sizeof(g_state.live));
                g_state.dirtyLive = true;
            }
            if (!valWasOn && screenEnabled(s, SCR_VALORANT)) g_state.forceValorant = true;
            if (!wxWasOn && screenEnabled(s, SCR_WEATHER)) g_state.forceWeather = true;
            if (!tkWasOn && screenEnabled(s, SCR_TICKER)) g_state.forceTickers = true;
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
                g_state.forceTickers = true;
                g_state.dirtyTickers = true;
            }
        }
        if (hasMacros) {
            if (memcmp(s.macros, parsedMacros, sizeof(parsedMacros)) != 0) {
                memcpy(s.macros, parsedMacros, sizeof(parsedMacros));
                for (int i = 0; i < MACRO_COUNT; ++i)
                    if (!s.macros[i].toggle) g_state.macroActiveMask &= (uint8_t)~(1U << i);
                g_state.dirtyMacroState = true;
                g_state.agentConfigDirty = true;
            }
        }
        if (doc["rotation"].is<int>()) s.rotation = (uint8_t)constrain(doc["rotation"].as<int>(), 0, ROTATION_COUNT - 1);
        if (doc["night_clock"].is<bool>()) s.nightClock = doc["night_clock"];
        if (locChanged) g_state.forceWeather = true;
        if (valChanged) {
            g_state.valGen++;
            memset(&g_state.val, 0, sizeof(g_state.val));
            g_state.forceValorant = true;
            g_state.dirtyValorant = true;
            g_state.agentConfigDirty = true;
        }
    }
    g_state.dirtySettings = true;
    UserSettings copy = s;
    stateUnlock();

    if (!preview) storageSave(copy);
    sendOk();
}

static void handleRefresh() {
    if (!sameOriginOk(true)) return;
    static uint32_t lastRefreshMs = 0;
    uint32_t now = millis();
    if (!lastRefreshMs || now - lastRefreshMs >= 10000UL) {
        lastRefreshMs = now ? now : 1;
        stateLock();
        g_state.forceWeather = true;
        if (!g_state.valorantBusy && !g_state.forceValorant) g_state.forceValorant = true;
        g_state.forceTickers = true;
        stateUnlock();
    }
    sendOk();
}

static void handleWifiReset() {
    if (!sameOriginOk(true)) return;
    sendOk();
    server.client().stop();
    delay(250);
    WiFi.disconnect(true, true);
    delay(250);
    ESP.restart();
}

static void handlePairStart() {
    if (!sameOriginOk(false)) return;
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
            sendJson(doc);
            return;
        }
        stateUnlock();
        sendErr(429, "cooldown");
        return;
    }
    char code[PAIR_CODE_LEN + 1];
    snprintf(code, sizeof(code), "%04u", (unsigned)(esp_random() % 10000));
    strlcpy(g_state.pairCode, code, sizeof(g_state.pairCode));
    g_state.pairUntil = now + PAIR_CODE_TTL_MS;
    if (g_state.pairUntil == 0) g_state.pairUntil = 1;
    g_state.pairCooldownUntil = now + PAIR_COOLDOWN_MS;
    if (g_state.pairCooldownUntil == 0) g_state.pairCooldownUntil = 1;
    g_state.pairTries = 0;
    g_state.dirtyPair = true;
    stateUnlock();

    JsonDocument doc;
    doc["ok"] = true;
    doc["ttl"] = ttlSec;
    sendJson(doc);
}

static void handlePair() {
    if (!sameOriginOk(false)) return;
    if (contentTooLarge(MAX_PAIR_BODY)) {
        sendErr(413, "too_large");
        return;
    }
    JsonDocument req;
    if (s_jsonShort || deserializeJson(req, (const char *)s_jsonBody, s_jsonLen)) {
        sendErr(400);
        return;
    }
    const char *code = req["code"] | "";
    char name[24];
    sanitizeText(req["name"] | "PC", name, sizeof(name));
    if (!name[0]) strlcpy(name, "PC", sizeof(name));

    uint32_t now = millis();
    stateLock();
    bool active = g_state.pairCode[0] && (int32_t)(g_state.pairUntil - now) > 0;
    bool match = active && g_state.pairTries < PAIR_MAX_TRIES && strlen(code) == PAIR_CODE_LEN &&
                 constTimeEq(code, g_state.pairCode, PAIR_CODE_LEN);
    if (active && !match && ++g_state.pairTries >= PAIR_MAX_TRIES) {
        g_state.pairCode[0] = '\0';
        g_state.pairCooldownUntil = now + PAIR_LOCKOUT_MS;
        if (g_state.pairCooldownUntil == 0) g_state.pairCooldownUntil = 1;
        g_state.dirtyPair = true;
    }
    if (!match) {
        stateUnlock();
        sendErr(403, active ? "wrong_code" : "no_code");
        return;
    }

    UserSettings &s = g_state.settings;
    int slot = -1;
    for (int i = 0; i < MAX_PAIRED && slot < 0; ++i)
        if (s.paired[i].token[0] && strcmp(s.paired[i].name, name) == 0) slot = i;
    for (int i = 0; i < MAX_PAIRED && slot < 0; ++i)
        if (!s.paired[i].token[0]) slot = i;
    if (slot < 0) {
        for (int i = 0; i + 1 < MAX_PAIRED; ++i) s.paired[i] = s.paired[i + 1];
        slot = MAX_PAIRED - 1;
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
    storageSave(copy);

    JsonDocument doc;
    doc["ok"] = true;
    doc["token"] = token;
    doc["id"] = boardId();
    doc["name"] = HOSTNAME;
    sendJson(doc);
}

static void handleAgentConfig() {
    if (!requireToken()) return;
    JsonDocument doc;
    stateLock();
    doc["henrik_key"] = g_state.settings.apiKey;
    doc["region"] = g_state.settings.region;
    doc["enemy_stats"] = g_state.settings.showEnemyStats;
    doc["live_enabled"] = screenEnabled(g_state.settings, SCR_LIVE);
    doc["screen_mask"] = g_state.settings.screenMask;
    doc["lang"] = g_state.settings.lang == 1 ? "uk" : "en";
    JsonArray mcs = doc["macros"].to<JsonArray>();
    for (int i = 0; i < MACRO_COUNT; ++i) mcs.add(g_state.settings.macros[i].action);
    stateUnlock();
    doc["id"] = boardId();
    sendJson(doc);
}

static void handleUnpair() {
    if (!sameOriginOk(true)) return;
    if (contentTooLarge(MAX_UNPAIR_BODY)) {
        sendErr(413, "too_large");
        return;
    }
    if (s_jsonShort) {  // a cut-off body must not fall through to "unpair all"
        sendErr(400);
        return;
    }
    JsonDocument req;
    if (deserializeJson(req, (const char *)s_jsonBody, s_jsonLen)) {
        sendErr(400);
        return;
    }
    int slot = req["slot"] | -1;
    if (slot >= MAX_PAIRED) {
        sendErr(400, "bad_slot");
        return;
    }
    stateLock();
    for (int i = 0; i < MAX_PAIRED; ++i)
        if (slot < 0 || slot == i) memset(&g_state.settings.paired[i], 0, sizeof(PairedPc));
    UserSettings copy = g_state.settings;
    stateUnlock();
    storageSave(copy);
    sendOk();
}

// Wake-ups: the PC app polls /api/pc every 1.5 s, so a button press used to wait up
// to that long. The app subscribes from its own UDP socket ("CYDHUB+") and we send
// "CYDHUB!" back to that address when a command is queued; it then polls at once.
// Answering the subscriber's own address passes Windows Firewall like a discovery
// reply does. The datagram only triggers a poll: the command itself still travels in
// the token-checked /api/pc response.
struct WakeSub {
    IPAddress ip;
    uint16_t port = 0;
    uint32_t seenMs = 0;
};
static WakeSub s_wakeSubs[2];

static void wakeSubscribe(IPAddress ip, uint16_t port) {
    uint32_t now = millis();
    int slot = 0;
    for (int i = 0; i < 2; ++i) {
        if (s_wakeSubs[i].port && s_wakeSubs[i].ip == ip) { slot = i; break; }
        if (s_wakeSubs[i].seenMs < s_wakeSubs[slot].seenMs) slot = i;
    }
    s_wakeSubs[slot].ip = ip;
    s_wakeSubs[slot].port = port;
    s_wakeSubs[slot].seenMs = now ? now : 1;
}

static void wakeLoop() {
    stateLock();
    bool hasCmd = g_state.pendingTail != g_state.pendingHead;
    stateUnlock();
    if (!hasCmd) {
        s_wakeSent = false;
        return;
    }
    if (s_wakeSent) return;
    s_wakeSent = true;
    uint32_t now = millis();
    for (WakeSub &w : s_wakeSubs) {
        if (!w.port || now - w.seenMs > WAKE_SUB_TTL_MS) continue;
        s_udp.beginPacket(w.ip, w.port);
        s_udp.write((const uint8_t *)WAKE_MSG, strlen(WAKE_MSG));
        s_udp.endPacket();
    }
}

static void discoveryLoop() {
    int len = s_udp.parsePacket();
    if (len <= 0) return;
    char buf[16] = {0};
    s_udp.read(buf, sizeof(buf) - 1);
    if (strcmp(buf, WAKE_SUB_MAGIC) == 0) {
        wakeSubscribe(s_udp.remoteIP(), s_udp.remotePort());
        return;
    }
    if (strncmp(buf, DISCOVERY_MAGIC, strlen(DISCOVERY_MAGIC)) != 0) return;
    JsonDocument doc;
    doc["cydhub"] = 1;
    doc["id"] = boardId();
    doc["name"] = HOSTNAME;
    doc["ip"] = WiFi.localIP().toString();
    doc["port"] = HTTP_PORT;
    doc["fw"] = FW_VERSION;
    String out;
    serializeJson(doc, out);
    s_udp.beginPacket(s_udp.remoteIP(), s_udp.remotePort());
    s_udp.write((const uint8_t *)out.c_str(), out.length());
    s_udp.endPacket();
}

static bool s_otaAuthOk = false;
static bool s_otaOk = false;
static bool s_otaStarted = false;
static size_t s_otaWritten = 0;
static uint8_t s_otaUiPct = 255;
static char s_otaErr[32] = "";

static void pumpOtaUi(bool active, uint8_t pct) {
    if (!active || s_otaUiPct == 255 || pct >= s_otaUiPct + 5 || pct == 100) {
        s_otaUiPct = active ? pct : 255;
        uiSetOtaProgress(active, pct);
        lv_timer_handler();
    }
}

static void handleOtaUpload() {
    HTTPUpload &up = server.upload();
    webProgress();  // every 1436-byte chunk, so a slow but moving upload is never cut
    if (up.status == UPLOAD_FILE_START) {
        if (s_otaStarted) Update.abort();
        const char *originErr = sameOriginError(true);
        s_otaAuthOk = (originErr == nullptr);
        s_otaOk = false;
        s_otaStarted = false;
        s_otaWritten = 0;
        s_otaUiPct = 255;
        s_otaErr[0] = '\0';
        if (!s_otaAuthOk) {
            strlcpy(s_otaErr, originErr, sizeof(s_otaErr));
            return;
        }
        if (!up.filename.endsWith(".bin")) {
            strlcpy(s_otaErr, "bad_file", sizeof(s_otaErr));
            return;
        }
        g_state.otaBusy = true;
        g_state.otaPct = 0;
        pumpOtaUi(true, 0);
    } else if (up.status == UPLOAD_FILE_WRITE) {
        if (!s_otaAuthOk || s_otaErr[0]) return;
        if (!s_otaStarted) {
            if (up.currentSize < 1 || up.buf[0] != 0xE9) {
                strlcpy(s_otaErr, "bad_magic", sizeof(s_otaErr));
                g_state.otaBusy = false;
                pumpOtaUi(false, 0);
                return;
            }
            if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
                strlcpy(s_otaErr, "ota_begin", sizeof(s_otaErr));
                g_state.otaBusy = false;
                pumpOtaUi(false, 0);
                return;
            }
            s_otaStarted = true;
        }
        if (s_otaWritten + up.currentSize > OTA_MAX_SIZE) {
            Update.abort();
            s_otaStarted = false;
            strlcpy(s_otaErr, "too_large", sizeof(s_otaErr));
            g_state.otaBusy = false;
            pumpOtaUi(false, 0);
            return;
        }
        if (Update.write(up.buf, up.currentSize) != up.currentSize) {
            Update.abort();
            s_otaStarted = false;
            strlcpy(s_otaErr, "ota_write", sizeof(s_otaErr));
            g_state.otaBusy = false;
            pumpOtaUi(false, 0);
            return;
        }
        s_otaWritten += up.currentSize;
        int total = server.clientContentLength();
        if (total > 0) {
            int pct = (int)((uint64_t)s_otaWritten * 100ULL / (uint64_t)total);
            g_state.otaPct = (uint8_t)constrain(pct, 0, 99);
            pumpOtaUi(true, g_state.otaPct);
        }
    } else if (up.status == UPLOAD_FILE_END) {
        if (s_otaStarted && !s_otaErr[0]) {
            if (Update.end(true)) {
                s_otaOk = true;
                s_otaStarted = false;
                g_state.otaPct = 100;
                pumpOtaUi(true, 100);
            } else {
                s_otaStarted = false;
                strlcpy(s_otaErr, "ota_end", sizeof(s_otaErr));
                g_state.otaBusy = false;
                pumpOtaUi(false, 0);
            }
        }
    } else if (up.status == UPLOAD_FILE_ABORTED) {
        if (s_otaStarted) Update.abort();
        s_otaStarted = false;
        s_otaOk = false;
        g_state.otaBusy = false;
        pumpOtaUi(false, 0);
    }
}

static void handleOtaDone() {
    bool authOk = s_otaAuthOk;
    bool ok = s_otaOk;
    char err[32];
    strlcpy(err, s_otaErr, sizeof(err));
    s_otaAuthOk = false;
    s_otaOk = false;
    s_otaStarted = false;
    s_otaWritten = 0;
    s_otaUiPct = 255;
    s_otaErr[0] = '\0';

    if (!authOk) {
        sendErr(403, err[0] ? err : "csrf");
        return;
    }
    if (!ok) {
        g_state.otaBusy = false;
        pumpOtaUi(false, 0);
        sendErr(400, err[0] ? err : "ota_failed");
        return;
    }
    sendOk();
    server.client().stop();
    delay(300);
    ESP.restart();
}

void webBegin() {
    if (s_started) return;
    server.on("/", HTTP_GET, handleIndex);
    server.on("/api/state", HTTP_GET, handleState);
    server.addHandler(new JsonBodyHandler("/api/settings", MAX_SETTINGS_BODY, handleSettings));
    server.on("/api/refresh", HTTP_POST, handleRefresh);
    server.on("/api/wifi-reset", HTTP_POST, handleWifiReset);
    server.addHandler(new JsonBodyHandler("/api/pc", MAX_PC_BODY, handlePc));
    server.addHandler(new MediaArtHandler());
    server.addHandler(new MacroIconHandler());
    server.on("/api/pair/start", HTTP_POST, handlePairStart);
    server.addHandler(new JsonBodyHandler("/api/pair", MAX_PAIR_BODY, handlePair));
    server.on("/api/agent-config", HTTP_GET, handleAgentConfig);
    server.addHandler(new JsonBodyHandler("/api/unpair", MAX_UNPAIR_BODY, handleUnpair));
    server.on("/api/ota", HTTP_POST, handleOtaDone, handleOtaUpload);
    server.on("/api/touch-calibrate", HTTP_POST, [] {
        if (!sameOriginOk(true)) return;
        g_state.startTouchCal = true;
        sendOk();
    });
    server.on("/api/crash-clear", HTTP_POST, [] {
        if (!sameOriginOk(true)) return;
        crashLogClear();
        sendOk();
    });
    server.on("/favicon.ico", HTTP_GET, [] { server.send(204); });
    server.onNotFound([] { server.send(404, "text/plain", "Not found"); });
    static const char *headers[] = {"X-CYD-Token", "X-CYD-UI", "Origin"};
    server.collectHeaders(headers, 3);
    server.begin();
    if (!s_webWdt) {
        esp_timer_create_args_t args = {};
        args.callback = webWdtTick;
        args.name = "web_wdt";
        if (esp_timer_create(&args, &s_webWdt) == ESP_OK) esp_timer_start_periodic(s_webWdt, 1000 * 1000);
    }
    s_udp.begin(DISCOVERY_PORT);
    s_started = true;
    Serial.printf("[web] http://%s/\n", WiFi.localIP().toString().c_str());
}

void webLoop() {
    if (!s_started) return;
    s_webShut = false;
    webProgress();
    s_webBusy = true;
    server.dropIdleClient(WEB_IDLE_CLIENT_MS);
    server.handleClient();
    s_webBusy = false;
    discoveryLoop();
    wakeLoop();
}
