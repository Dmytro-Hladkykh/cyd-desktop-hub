#include "network.h"
#include "web_portal.h"
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <time.h>

static const char *const OPEN_METEO_HOST = "https://api.open-meteo.com";
static const char *const COINGECKO_HOST = "https://api.coingecko.com";
static const char *const BINANCE_HOST = "https://api.binance.com";
static const char *const FX_HOST = "https://open.er-api.com";
static const char *const FX_FALLBACK_HOST = "https://cdn.jsdelivr.net";
static const uint32_t NET_LOOP_POLL_MS = 500UL;
static const uint32_t WIFI_WAIT_MS = 1000UL;
static const int ERR_LOW_HEAP = -100;
static volatile bool s_netReady = false;

// Single-instance netTask scratch kept off the task stack for mbedTLS headroom.
static UserSettings s_netSettings;
static union {
    WeatherData weather;
    TickerData tickers;
} s_netScratch;

void networkSetReady(bool ready) {
    s_netReady = ready;
}

class BufferedTlsStream : public Stream {
public:
    BufferedTlsStream(WiFiClient &c, uint32_t totalTimeoutMs)
        : _c(c), _deadline(millis() + totalTimeoutMs) {}
    int available() override { return (int)(_len - _pos) + _c.available(); }
    int read() override {
        if (_pos >= _len && !fill()) return -1;
        return _buf[_pos++];
    }
    int peek() override {
        if (_pos >= _len && !fill()) return -1;
        return _buf[_pos];
    }
    size_t write(uint8_t) override { return 0; }
    void flush() override {}

private:
    bool fill() {
        for (;;) {
            int n = _c.available();
            if (n > 0) {
                if (n > (int)sizeof(_buf)) n = sizeof(_buf);
                int r = _c.read(_buf, n);
                if (r > 0) { _len = r; _pos = 0; return true; }
            }
            if ((!_c.connected() && _c.available() == 0) || (int32_t)(millis() - _deadline) >= 0) {
                _len = _pos = 0;
                return false;
            }
            vTaskDelay(pdMS_TO_TICKS(2));
        }
    }
    WiFiClient &_c;
    uint32_t _deadline;
    uint8_t _buf[256];
    size_t _len = 0, _pos = 0;
};

static String urlEncode(const char *s) {
    static const char *hex = "0123456789ABCDEF";
    String out;
    out.reserve(strlen(s) * 3);
    for (const uint8_t *p = (const uint8_t *)s; *p; ++p) {
        uint8_t c = *p;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += (char)c;
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

static int httpsGetJson(const String &url, JsonDocument &doc, const JsonDocument &filter, bool &jsonOk) {
    jsonOk = false;
    if (WiFi.status() != WL_CONNECTED || g_state.otaBusy) return -1;
    for (uint32_t t0 = millis(); millis() - t0 < NET_HEAP_WAIT_MS;) {
        if (ESP.getFreeHeap() >= NET_MIN_HEAP && ESP.getMaxAllocHeap() >= NET_MIN_BLOCK) break;
        if (g_state.otaBusy || webWsConnected()) return -1;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (ESP.getFreeHeap() < NET_MIN_HEAP || ESP.getMaxAllocHeap() < NET_MIN_BLOCK) {
        Serial.printf("[net] skip %s: low heap (%u / block %u)\n",
                      url.c_str(), ESP.getFreeHeap(), ESP.getMaxAllocHeap());
        return ERR_LOW_HEAP;
    }
    WiFiClientSecure client;
    // shortcut: fallback offline Weather/Tickers skip TLS cert verification (no API keys sent); upgrade to setCACertBundle if flash budget allows
    client.setInsecure();
    client.setHandshakeTimeout(10);
    HTTPClient http;
    http.useHTTP10(true);
    http.setReuse(false);
    http.setTimeout(NET_HTTP_TIMEOUT_MS);
    http.setConnectTimeout(NET_CONNECT_TIMEOUT_MS);
    http.setUserAgent("CYD-Desktop-Hub/" FW_VERSION);
    if (!http.begin(client, url)) return -1;
    http.addHeader("Accept-Encoding", "identity");
    http.addHeader("Accept", "application/json");

    int code = http.GET();
    if (code == HTTP_CODE_OK) {
        BufferedTlsStream bs(client, NET_HTTP_TIMEOUT_MS);
        DeserializationError err = deserializeJson(
            doc, bs, DeserializationOption::Filter(filter), DeserializationOption::NestingLimit(24));
        jsonOk = !err;
        if (err) Serial.printf("[net] JSON error: %s\n", err.c_str());
    } else if (code < 0) {
        char tlsErr[96] = "";
        client.lastError(tlsErr, sizeof(tlsErr));
        Serial.printf("[net] GET failed (%d, tls='%s'), heap %u/%u\n",
                      code, tlsErr, ESP.getFreeHeap(), ESP.getMaxAllocHeap());
    }
    http.end();
    client.stop();
    vTaskDelay(pdMS_TO_TICKS(200));
    return code;
}

void networkApplyTime(const char *tz) {
    stateLock();
    configTzTime(tz, "pool.ntp.org", "time.google.com", "time.cloudflare.com");
    stateUnlock();
}

static int weekdayFromIso(const char *iso) {
    int y, m, d;
    if (!iso || sscanf(iso, "%d-%d-%d", &y, &m, &d) != 3) return -1;
    if (y < 1 || m < 1 || m > 12 || d < 1 || d > 31) return -1;
    static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

static bool fetchWeather(const UserSettings &s) {
    char url[400];
    snprintf(url, sizeof(url),
             "%s/v1/forecast?latitude=%.4f&longitude=%.4f"
             "&current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,"
             "wind_speed_10m,is_day"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min"
             "&timezone=auto&forecast_days=4&wind_speed_unit=ms",
             OPEN_METEO_HOST, s.lat, s.lon);

    JsonDocument filter;
    JsonObject fc = filter["current"].to<JsonObject>();
    fc["temperature_2m"] = true;
    fc["relative_humidity_2m"] = true;
    fc["apparent_temperature"] = true;
    fc["weather_code"] = true;
    fc["wind_speed_10m"] = true;
    fc["is_day"] = true;
    JsonObject fd = filter["daily"].to<JsonObject>();
    fd["time"] = true;
    fd["weather_code"] = true;
    fd["temperature_2m_max"] = true;
    fd["temperature_2m_min"] = true;

    JsonDocument doc;
    bool ok = false;
    int code = httpsGetJson(url, doc, filter, ok);

    WeatherData &w = s_netScratch.weather;
    stateLock();
    w = g_state.weather;
    stateUnlock();

    if (code != 200 || !ok || doc["current"].isNull()) {
        if (code == 200) strlcpy(w.error, "Weather parse error", sizeof(w.error));
        else snprintf(w.error, sizeof(w.error), "Weather error %d", code);
        stateLock();
        if (code != ERR_LOW_HEAP || !g_state.weather.valid) {
            strlcpy(g_state.weather.error, w.error, sizeof(g_state.weather.error));
            g_state.dirtyWeather = true;
        }
        stateUnlock();
        return false;
    }

    JsonObject cur = doc["current"];
    w.temp     = cur["temperature_2m"] | 0.0f;
    w.feels    = cur["apparent_temperature"] | 0.0f;
    w.humidity = cur["relative_humidity_2m"] | 0;
    w.wind     = cur["wind_speed_10m"] | 0.0f;
    w.code     = cur["weather_code"] | 0;
    w.isDay    = (cur["is_day"] | 1) == 1;

    JsonObject daily = doc["daily"];
    for (int i = 0; i < 3; ++i) {
        int idx = i + 1;
        w.days[i].wday = weekdayFromIso(daily["time"][idx] | "");
        w.days[i].code = daily["weather_code"][idx] | 0;
        w.days[i].tmax = daily["temperature_2m_max"][idx] | 0.0f;
        w.days[i].tmin = daily["temperature_2m_min"][idx] | 0.0f;
    }
    w.valid = true;
    w.error[0] = '\0';

    stateLock();
    g_state.weather = w;
    g_state.dirtyWeather = true;
    stateUnlock();
    Serial.printf("[net] offline weather ok: %.1fC code %d\n", w.temp, w.code);
    return true;
}

struct CryptoMap { const char *sym; const char *cgId; };
static const CryptoMap CRYPTO_MAP[] = {
    {"BTC", "bitcoin"}, {"ETH", "ethereum"}, {"SOL", "solana"}, {"TON", "the-open-network"},
    {"BNB", "binancecoin"}, {"XRP", "ripple"}, {"DOGE", "dogecoin"}, {"LTC", "litecoin"},
    {"ADA", "cardano"}, {"AVAX", "avalanche-2"}, {"DOT", "polkadot"}, {"LINK", "chainlink"},
    {"POL", "polygon-ecosystem-token"}, {"SUI", "sui"}, {"ARB", "arbitrum"},
    {"OP", "optimism"}, {"NEAR", "near"}, {"TRX", "tron"},
};

static const char *cryptoGeckoId(const char *sym) {
    for (const auto &m : CRYPTO_MAP)
        if (strcmp(sym, m.sym) == 0) return m.cgId;
    return nullptr;
}

static bool splitFiatPair(const char *id, bool lower, char base[6], char quote[6]) {
    const char *slash = strchr(id, '/');
    if (!slash) return false;
    size_t bl = min((size_t)(slash - id), (size_t)5);
    for (size_t k = 0; k < bl; ++k) base[k] = lower ? (char)tolower((unsigned char)id[k]) : id[k];
    base[bl] = '\0';
    size_t ql = 0;
    for (; slash[1 + ql] && ql < 5; ++ql) quote[ql] = lower ? (char)tolower((unsigned char)slash[1 + ql]) : slash[1 + ql];
    quote[ql] = '\0';
    return bl > 0 && ql > 0;
}

static bool fetchFiatRates(const String &url, const char *rootKey, bool lower, TickerData &td, bool &anyOk) {
    JsonDocument filter;
    JsonObject fr = filter[rootKey].to<JsonObject>();
    const char *usdKey = lower ? "usd" : "USD";
    fr[usdKey] = true;
    char base[6], quote[6];
    for (int i = 0; i < TICKER_COUNT; ++i) {
        if (!td.items[i].isFiat || !splitFiatPair(td.items[i].id, lower, base, quote)) continue;
        fr[base] = true;
        fr[quote] = true;
    }
    JsonDocument doc;
    bool ok = false;
    int code = httpsGetJson(url, doc, filter, ok);
    if (code != 200 || !ok || doc[rootKey].isNull()) return false;
    JsonObject rates = doc[rootKey];
    bool fiatOk = false;
    for (int i = 0; i < TICKER_COUNT; ++i) {
        if (!td.items[i].isFiat || !splitFiatPair(td.items[i].id, lower, base, quote)) continue;
        float rb = (strcmp(base, usdKey) == 0) ? 1.0f : (rates[base] | 0.0f);
        float rq = (strcmp(quote, usdKey) == 0) ? 1.0f : (rates[quote] | 0.0f);
        if (rb > 0.0f && rq > 0.0f) {
            td.items[i].price = rq / rb;
            td.items[i].valid = true;
            td.items[i].hasChange = false;
            anyOk = true;
            fiatOk = true;
        }
    }
    return fiatOk;
}

static bool fetchTickers(const UserSettings &s) {
    TickerData &td = s_netScratch.tickers;
    memset(&td, 0, sizeof(td));
    String cgIds;
    bool needFiat = false;

    for (int i = 0; i < TICKER_COUNT; ++i) {
        strlcpy(td.items[i].id, s.tickers[i], sizeof(td.items[i].id));
        const char *cg = cryptoGeckoId(s.tickers[i]);
        if (cg) {
            if (cgIds.length()) cgIds += ',';
            cgIds += cg;
        } else if (strchr(s.tickers[i], '/') != nullptr) {
            td.items[i].isFiat = true;
            needFiat = true;
        }
    }

    bool anyOk = false;
    if (cgIds.length()) {
        bool cryptoOk = false;
        {
            JsonDocument filter;
            JsonObject f0 = filter[0].to<JsonObject>();
            f0["id"] = true;
            f0["current_price"] = true;
            f0["price_change_percentage_24h"] = true;
            f0["sparkline_in_7d"]["price"] = true;
            JsonDocument doc;
            bool ok = false;
            String url = String(COINGECKO_HOST) + "/api/v3/coins/markets?vs_currency=usd&ids=" + cgIds +
                         "&sparkline=true&price_change_percentage=24h";
            int code = httpsGetJson(url, doc, filter, ok);
            if (code == 200 && ok && doc.is<JsonArray>()) {
                for (JsonObject obj : doc.as<JsonArray>()) {
                    const char *cgId = obj["id"] | "";
                    float price = obj["current_price"] | 0.0f;
                    float chg = obj["price_change_percentage_24h"] | 0.0f;
                    JsonArray sp = obj["sparkline_in_7d"]["price"].as<JsonArray>();
                    for (int i = 0; i < TICKER_COUNT; ++i) {
                        const char *want = cryptoGeckoId(td.items[i].id);
                        if (!want || strcmp(want, cgId) != 0) continue;
                        td.items[i].valid = isfinite(price) && price > 0.0f;
                        td.items[i].price = price;
                        td.items[i].change24h = isfinite(chg) ? chg : 0.0f;
                        td.items[i].hasChange = !obj["price_change_percentage_24h"].isNull();
                        if (!sp.isNull() && sp.size() >= 2) {
                            size_t total = sp.size();
                            uint8_t n = (uint8_t)min((size_t)TICKER_HIST_LEN, total);
                            for (uint8_t k = 0; k < n; ++k) {
                                size_t idx = (n > 1) ? (k * (total - 1)) / (n - 1) : 0;
                                float v = sp[idx] | price;
                                td.items[i].hist[k] = isfinite(v) ? v : price;
                            }
                            td.items[i].histN = n;
                        }
                        if (td.items[i].valid) { anyOk = true; cryptoOk = true; }
                    }
                }
            }
        }

        if (!cryptoOk) {
            String syms = "[";
            int cnt = 0;
            for (int i = 0; i < TICKER_COUNT; ++i) {
                if (!cryptoGeckoId(td.items[i].id)) continue;
                bool dup = false;
                for (int j = 0; j < i; ++j)
                    if (strcmp(td.items[j].id, td.items[i].id) == 0) dup = true;
                if (dup) continue;
                if (cnt++) syms += ',';
                syms += "\"";
                syms += td.items[i].id;
                syms += "USDT\"";
            }
            syms += "]";
            JsonDocument bFilter;
            bFilter[0]["symbol"] = true;
            bFilter[0]["lastPrice"] = true;
            bFilter[0]["priceChangePercent"] = true;
            JsonDocument bDoc;
            bool bOk = false;
            String bUrl = String(BINANCE_HOST) + "/api/v3/ticker/24hr?symbols=" + urlEncode(syms.c_str());
            int bCode = httpsGetJson(bUrl, bDoc, bFilter, bOk);
            if (bCode == 200 && bOk && bDoc.is<JsonArray>()) {
                for (JsonObject obj : bDoc.as<JsonArray>()) {
                    const char *bs = obj["symbol"] | "";
                    float price = atof(obj["lastPrice"] | "0");
                    float chg = atof(obj["priceChangePercent"] | "0");
                    for (int i = 0; i < TICKER_COUNT; ++i) {
                        char want[16];
                        snprintf(want, sizeof(want), "%sUSDT", td.items[i].id);
                        if (strcasecmp(want, bs) != 0) continue;
                        td.items[i].valid = isfinite(price) && price > 0.0f;
                        td.items[i].price = price;
                        td.items[i].change24h = isfinite(chg) ? chg : 0.0f;
                        td.items[i].hasChange = true;
                        if (td.items[i].valid) anyOk = true;
                    }
                }
            }
        }
    }

    if (needFiat) {
        if (!fetchFiatRates(String(FX_HOST) + "/v6/latest/USD", "rates", false, td, anyOk)) {
            fetchFiatRates(String(FX_FALLBACK_HOST) + "/npm/@fawazahmed0/currency-api@latest/v1/currencies/usd.min.json",
                           "usd", true, td, anyOk);
        }
    }

    stateLock();
    if (anyOk) {
        for (int i = 0; i < TICKER_COUNT; ++i) {
            if (strcmp(td.items[i].id, g_state.settings.tickers[i]) != 0) continue;
            if (!td.items[i].valid) continue;
            // Preserve existing 7d sparkline when Binance fallback returns no history.
            if (td.items[i].histN == 0 && g_state.tickers.items[i].histN > 0 &&
                strcmp(g_state.tickers.items[i].id, td.items[i].id) == 0) {
                memcpy(td.items[i].hist, g_state.tickers.items[i].hist, sizeof(td.items[i].hist));
                td.items[i].histN = g_state.tickers.items[i].histN;
            }
            g_state.tickers.items[i] = td.items[i];
        }
        g_state.tickers.error = false;
    } else {
        g_state.tickers.error = true;
    }
    g_state.dirtyTickers = true;
    stateUnlock();
    return anyOk;
}

static void netTask(void *) {
    uint32_t lastWeather = 0, lastTickers = 0;
    bool weatherDone = false, tickersDone = false;
    uint32_t weatherRetry = WEATHER_INTERVAL_MS;
    uint32_t tickerRetry = TICKER_INTERVAL_MS;

    for (;;) {
        // Hybrid v2: when the PC companion is connected over WebSocket, the PC fetches
        // Weather, Tickers, and VALORANT with proper TLS and pushes them over WS.
        // ESP32 only polls Weather & Tickers autonomously while PC is offline.
        if (!s_netReady || WiFi.status() != WL_CONNECTED || g_state.otaBusy || webWsConnected()) {
            vTaskDelay(pdMS_TO_TICKS(WIFI_WAIT_MS));
            continue;
        }

        UserSettings &s = s_netSettings;
        stateLock();
        s = g_state.settings;
        bool fw = g_state.forceWeather;
        bool ft = g_state.forceTickers;
        uint32_t wxPcMs = g_state.weatherPcMs;
        uint32_t tkPcMs = g_state.tickersPcMs;
        g_state.forceWeather = false;
        g_state.forceTickers = false;
        stateUnlock();

        uint32_t now = millis();
        bool wxFreshFromPc = wxPcMs && (now - wxPcMs < WEATHER_INTERVAL_MS);
        bool wxNeeded = screenEnabled(s, SCR_WEATHER) || s.nightClock;
        if (!g_state.otaBusy && !webWsConnected() && wxNeeded &&
            (fw || (!wxFreshFromPc && (!weatherDone || now - lastWeather >= weatherRetry)))) {
            bool ok = fetchWeather(s);
            lastWeather = millis();
            weatherDone = true;
            weatherRetry = ok ? WEATHER_INTERVAL_MS : WEATHER_RETRY_MS;
        }

        now = millis();
        bool tkFreshFromPc = tkPcMs && (now - tkPcMs < TICKER_INTERVAL_MS);
        if (!g_state.otaBusy && !webWsConnected() && screenEnabled(s, SCR_TICKER) &&
            (ft || (!tkFreshFromPc && (!tickersDone || now - lastTickers >= tickerRetry)))) {
            bool ok = fetchTickers(s);
            lastTickers = millis();
            tickersDone = true;
            tickerRetry = ok ? TICKER_INTERVAL_MS : TICKER_RETRY_MS;
        }

        vTaskDelay(pdMS_TO_TICKS(NET_LOOP_POLL_MS));
    }
}

void networkStart() {
    xTaskCreatePinnedToCore(netTask, "net", NET_TASK_STACK, nullptr, tskIDLE_PRIORITY, nullptr, 0);
}
