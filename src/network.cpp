#include "network.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <time.h>

static const char *const HENRIK_HOST = "https://api.henrikdev.xyz";
static const char *const OPEN_METEO_HOST = "https://api.open-meteo.com";
static const char *const COINGECKO_HOST = "https://api.coingecko.com";
static const char *const BINANCE_HOST = "https://api.binance.com";
static const char *const FX_HOST = "https://open.er-api.com";
static const char *const FX_FALLBACK_HOST = "https://cdn.jsdelivr.net";
static const uint32_t CLOCK_READY_FALLBACK_MS = 30000UL;
static const uint32_t NET_LOOP_POLL_MS = 300UL;
static const uint32_t WIFI_WAIT_MS = 1000UL;
static const int ERR_LOW_HEAP = -100;
static volatile bool s_netReady = false;

void networkSetReady(bool ready) {
    s_netReady = ready;
}

class BufferedTlsStream : public Stream {
public:
    BufferedTlsStream(WiFiClient &c, uint32_t timeoutMs) : _c(c), _timeout(timeoutMs) {}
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
        uint32_t t0 = millis();
        for (;;) {
            int n = _c.available();
            if (n > 0) {
                if (n > (int)sizeof(_buf)) n = sizeof(_buf);
                int r = _c.read(_buf, n);
                if (r > 0) { _len = r; _pos = 0; return true; }
            }
            if (!_c.connected() || millis() - t0 > _timeout) { _len = _pos = 0; return false; }
            vTaskDelay(pdMS_TO_TICKS(2));
        }
    }
    WiFiClient &_c;
    uint32_t _timeout;
    uint8_t _buf[768];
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

static void setErr(char *dst, size_t cap, const char *fmt, int v = 0) {
    snprintf(dst, cap, fmt, v);
}

static const char *httpErrText(int code) {
    switch (code) {
        case 401: case 403: return "API key rejected";
        case 404:           return "Player not found";
        case 408:           return "API timeout";
        case 429:           return "Rate limited";
        default:            return nullptr;
    }
}

static int httpsGetJson(const String &url, const char *auth, JsonDocument &doc,
                        const JsonDocument &filter, bool &jsonOk) {
    jsonOk = false;
    if (WiFi.status() != WL_CONNECTED) return -1;
    // A short dip (web request, redraw, Wi-Fi bookkeeping) is common right after
    // boot: wait it out instead of skipping until the next retry interval.
    for (uint32_t t0 = millis(); millis() - t0 < NET_HEAP_WAIT_MS;) {
        if (ESP.getFreeHeap() >= NET_MIN_HEAP && ESP.getMaxAllocHeap() >= NET_MIN_BLOCK) break;
        if (g_state.otaBusy) return -1;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (ESP.getFreeHeap() < NET_MIN_HEAP || ESP.getMaxAllocHeap() < NET_MIN_BLOCK) {
        Serial.printf("[net] skip %s: low heap (%u / block %u)\n",
                      url.c_str(), ESP.getFreeHeap(), ESP.getMaxAllocHeap());
        return ERR_LOW_HEAP;
    }
    WiFiClientSecure client;
    client.setInsecure();
    client.setHandshakeTimeout(10);
    HTTPClient http;
    http.useHTTP10(true);
    http.setReuse(false);
    http.setTimeout(NET_HTTP_TIMEOUT_MS);
    http.setConnectTimeout(NET_CONNECT_TIMEOUT_MS);
    http.setUserAgent("CYD-Desktop-Hub/" FW_VERSION);
    if (!http.begin(client, url)) return -1;
    if (auth && *auth) http.addHeader("Authorization", auth);
    http.addHeader("Accept-Encoding", "identity");
    http.addHeader("Accept", "application/json");

    int code = http.GET();
    if (code == HTTP_CODE_OK) {
        BufferedTlsStream bs(client, NET_HTTP_TIMEOUT_MS);
        DeserializationError err = deserializeJson(
            doc, bs, DeserializationOption::Filter(filter), DeserializationOption::NestingLimit(32));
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
    vTaskDelay(pdMS_TO_TICKS(250));
    return code;
}

void networkApplyTime(const char *tz) {
    stateLock();
    configTzTime(tz, "pool.ntp.org", "time.google.com", "time.cloudflare.com");
    stateUnlock();
}

bool timeIsValid() {
    return time(nullptr) > TIME_VALID_EPOCH;
}

static time_t localDayStart(time_t now) {
    struct tm lt;
    stateLock();
    localtime_r(&now, &lt);
    lt.tm_hour = 0;
    lt.tm_min = 0;
    lt.tm_sec = 0;
    lt.tm_isdst = -1;
    time_t res = mktime(&lt);
    stateUnlock();
    return res;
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
    int code = httpsGetJson(url, nullptr, doc, filter, ok);

    WeatherData w;
    stateLock();
    w = g_state.weather;
    stateUnlock();

    if (code != 200 || !ok || doc["current"].isNull()) {
        setErr(w.error, sizeof(w.error), "Weather error %d", code);
        Serial.printf("[net] weather failed: %d\n", code);
        stateLock();
        strlcpy(g_state.weather.error, w.error, sizeof(w.error));
        g_state.dirtyWeather = true;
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
    w.updatedMs = millis();
    w.error[0] = '\0';

    stateLock();
    g_state.weather = w;
    g_state.dirtyWeather = true;
    stateUnlock();
    Serial.printf("[net] weather ok: %.1fC code %d\n", w.temp, w.code);
    return true;
}

static bool fetchValMmr(const UserSettings &s, const String &region, const String &name, const String &tag,
                        ValorantData &v) {
    JsonDocument filter;
    JsonObject cd = filter["data"]["current_data"].to<JsonObject>();
    cd["currenttier"] = true;
    cd["currenttierpatched"] = true;
    cd["ranking_in_tier"] = true;
    cd["mmr_change_to_last_game"] = true;

    JsonDocument doc;
    bool ok = false;
    String url = String(HENRIK_HOST) + "/valorant/v2/mmr/" + region + "/" + name + "/" + tag;
    int code = httpsGetJson(url, s.apiKey, doc, filter, ok);
    if (code == 200 && ok) {
        JsonObject c = doc["data"]["current_data"];
        strlcpy(v.rank, c["currenttierpatched"] | "Unrated", sizeof(v.rank));
        for (char *p = v.rank; *p; ++p) *p = toupper(*p);
        v.tier = c["currenttier"] | 0;
        v.rr = c["ranking_in_tier"] | 0;
        v.lastChange = c["mmr_change_to_last_game"] | 0;
        v.valid = true;
        v.error[0] = '\0';
        return true;
    }
    const char *t = httpErrText(code);
    if (t) strlcpy(v.error, t, sizeof(v.error));
    else setErr(v.error, sizeof(v.error), "MMR error %d", code);
    Serial.printf("[net] mmr failed: %d\n", code);
    return false;
}

static time_t isoToEpoch(const char *iso) {
    int y, mo, d, hh, mm, ss;
    if (!iso || sscanf(iso, "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &hh, &mm, &ss) != 6) return 0;
    if (y < 2000 || mo < 1 || mo > 12 || d < 1 || d > 31) return 0;
    long yr = y - (mo <= 2 ? 1 : 0);
    long era = (yr >= 0 ? yr : yr - 399) / 400;
    unsigned yoe = (unsigned)(yr - era * 400);
    unsigned doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long days = era * 146097L + (long)doe - 719468L;
    return (time_t)(days * 86400L + hh * 3600L + mm * 60L + ss);
}

static bool fetchValMatches(const UserSettings &s, const String &region, const String &name, const String &tag,
                            ValorantData &v) {
    JsonDocument filter;
    JsonObject m = filter["data"][0].to<JsonObject>();
    m["meta"]["started_at"] = true;
    m["teams"]["red"] = true;
    m["teams"]["blue"] = true;
    JsonObject st = m["stats"].to<JsonObject>();
    st["team"] = true;
    st["kills"] = true;
    st["deaths"] = true;
    st["shots"]["head"] = true;
    st["shots"]["body"] = true;
    st["shots"]["leg"] = true;
    st["headshots"] = true;
    st["bodyshots"] = true;
    st["legshots"] = true;

    JsonDocument doc;
    bool ok = false;
    String url = String(HENRIK_HOST) + "/valorant/v1/stored-matches/" + region + "/" + name + "/" + tag +
                 "?mode=competitive&size=" + String(VAL_RECENT_MATCHES);
    uint32_t t0 = millis();
    int code = httpsGetJson(url, s.apiKey, doc, filter, ok);
    Serial.printf("[net] matches: %d ok=%d in %lums, heap %u\n",
                  code, ok ? 1 : 0, (unsigned long)(millis() - t0), ESP.getFreeHeap());

    if (code != 200 || !ok) {
        if (!v.error[0]) {
            const char *t = httpErrText(code);
            if (t) strlcpy(v.error, t, sizeof(v.error));
            else if (code == 200) strlcpy(v.error, "Matches parse error", sizeof(v.error));
            else setErr(v.error, sizeof(v.error), "Matches error %d", code);
        }
        return false;
    }

    long kills = 0, deaths = 0, hs = 0, shots = 0;
    int wins = 0, games = 0, sw = 0, sl = 0;
    int8_t results[VAL_RECENT_MATCHES];
    int nres = 0;
    time_t dayStart = timeIsValid() ? localDayStart(time(nullptr)) : 0;

    for (JsonObject match : doc["data"].as<JsonArray>()) {
        JsonObject st2 = match["stats"];
        if (st2.isNull()) continue;

        const char *team = st2["team"] | "";
        int redScore = match["teams"]["red"] | -1;
        int blueScore = match["teams"]["blue"] | -1;
        int8_t res = 2;
        if (redScore >= 0 && blueScore >= 0) {
            if (redScore == blueScore) res = 2;
            else res = ((strcasecmp(team, "red") == 0) ? (redScore > blueScore) : (blueScore > redScore)) ? 1 : 0;
        }

        kills  += st2["kills"] | 0;
        deaths += st2["deaths"] | 0;
        long h = st2["shots"]["head"].is<long>() ? (long)st2["shots"]["head"] : (long)(st2["headshots"] | 0);
        long b = st2["shots"]["body"].is<long>() ? (long)st2["shots"]["body"] : (long)(st2["bodyshots"] | 0);
        long l = st2["shots"]["leg"].is<long>()  ? (long)st2["shots"]["leg"]  : (long)(st2["legshots"] | 0);
        hs    += h;
        shots += h + b + l;
        games++;
        if (res == 1) wins++;
        if (nres < VAL_RECENT_MATCHES) results[nres++] = res;

        time_t start = isoToEpoch(match["meta"]["started_at"] | "");
        if (dayStart > 0 && start >= dayStart) {
            if (res == 1) sw++;
            else if (res == 0) sl++;
        }
    }

    v.hasMatches = games > 0;
    v.kd = deaths > 0 ? (float)kills / deaths : (float)kills;
    v.hsPct = shots > 0 ? 100.0f * hs / shots : 0.0f;
    v.winrate = games > 0 ? (int)lroundf(100.0f * wins / games) : 0;
    v.sessW = sw;
    v.sessL = sl;
    v.sessValid = dayStart > 0;
    for (int i = 0; i < 5; ++i) {
        int src = 4 - i;
        v.last5[i] = (src < nres) ? results[src] : -1;
    }
    return true;
}

static void fetchValHistory(const UserSettings &s, const String &region, const String &name, const String &tag,
                            ValorantData &v) {
    JsonDocument filter;
    filter["data"][0]["mmr_change_to_last_game"] = true;
    filter["data"][0]["date_raw"] = true;
    filter["data"][0]["elo"] = true;
    filter["data"][0]["season_id"] = true;

    JsonDocument doc;
    bool ok = false;
    String url = String(HENRIK_HOST) + "/valorant/v1/mmr-history/" + region + "/" + name + "/" + tag;
    int code = httpsGetJson(url, s.apiKey, doc, filter, ok);
    if (code != 200 || !ok) {
        v.sessRRValid = false;
        return;
    }

    time_t dayStart = timeIsValid() ? localDayStart(time(nullptr)) : 0;
    int sum = 0, rn = 0, actSum = 0, histW = 0, histL = 0;
    int16_t revElo[RR_HIST_LEN];
    const char *actSeason = nullptr;
    for (JsonObject e : doc["data"].as<JsonArray>()) {
        int chg = e["mmr_change_to_last_game"] | 0;
        long ts = e["date_raw"] | 0L;
        if (dayStart > 0 && ts >= dayStart) {
            sum += chg;
            if (chg > 0) histW++;
            else if (chg < 0) histL++;
        }

        const char *sid = e["season_id"] | "";
        if (!actSeason && sid[0]) actSeason = sid;
        bool sameAct = !actSeason || !sid[0] || strcmp(sid, actSeason) == 0;
        int elo = e["elo"] | 0;
        if (sameAct && elo > 0 && rn < RR_HIST_LEN) {
            revElo[rn++] = (int16_t)constrain(elo, 0, 30000);
            actSum += chg;
        }
    }
    v.rrHistN = (uint8_t)rn;
    for (int i = 0; i < rn; ++i) v.rrHist[i] = revElo[rn - 1 - i];
    v.actDelta = (int16_t)constrain(actSum, -9999, 9999);
    // If the user played > VAL_RECENT_MATCHES games today, mmr-history sees more of them.
    if (dayStart > 0 && (histW + histL) > (v.sessW + v.sessL)) {
        v.sessW = histW;
        v.sessL = histL;
        v.sessValid = true;
    }
    v.sessRR = sum;
    v.sessRRValid = dayStart > 0;
}

static bool fetchValorant(const UserSettings &s) {
    ValorantData v;
    uint32_t gen;
    stateLock();
    v = g_state.val;
    gen = g_state.valGen;
    g_state.valorantBusy = true;
    g_state.dirtyValorant = true;
    stateUnlock();

    String name = urlEncode(s.riotName);
    String tag  = urlEncode(s.riotTag);
    String region = s.region;

    if (fetchValMmr(s, region, name, tag, v)) {
        fetchValMatches(s, region, name, tag, v);
        fetchValHistory(s, region, name, tag, v);
    }

    v.updatedMs = millis();
    stateLock();
    if (g_state.valGen == gen) g_state.val = v;
    g_state.valorantBusy = false;
    g_state.dirtyValorant = true;
    stateUnlock();
    return v.valid && !v.error[0];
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

static bool fetchTickers(const UserSettings &s) {
    TickerData td;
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
        bool cryptoOk = false;
        int code = httpsGetJson(url, nullptr, doc, filter, ok);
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
        } else {
            Serial.printf("[net] coingecko failed: %d\n", code);
        }

        // Fast Binance fallback if CoinGecko is unreachable or rate-limited
        if (!cryptoOk) {
            String syms = "[";
            int cnt = 0;
            for (int i = 0; i < TICKER_COUNT; ++i) {
                if (!cryptoGeckoId(td.items[i].id)) continue;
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
            int bCode = httpsGetJson(bUrl, nullptr, bDoc, bFilter, bOk);
            if (bCode == 200 && bOk && bDoc.is<JsonArray>()) {
                for (JsonObject obj : bDoc.as<JsonArray>()) {
                    const char *bs = obj["symbol"] | "";
                    float price = atof(obj["lastPrice"] | "0");
                    float chg = atof(obj["priceChangePercent"] | "0");
                    for (int i = 0; i < TICKER_COUNT; ++i) {
                        String want = String(td.items[i].id) + "USDT";
                        if (!want.equalsIgnoreCase(bs)) continue;
                        td.items[i].valid = isfinite(price) && price > 0.0f;
                        td.items[i].price = price;
                        td.items[i].change24h = isfinite(chg) ? chg : 0.0f;
                        td.items[i].hasChange = true;
                        if (td.items[i].valid) anyOk = true;
                    }
                }
            } else {
                Serial.printf("[net] binance fallback failed: %d\n", bCode);
            }
        }
    }

    if (needFiat) {
        JsonDocument filter;
        JsonObject fr = filter["rates"].to<JsonObject>();
        fr["USD"] = true;
        for (int i = 0; i < TICKER_COUNT; ++i) {
            if (!td.items[i].isFiat) continue;
            const char *slash = strchr(td.items[i].id, '/');
            if (!slash) continue;
            char base[6] = {0}, quote[6] = {0};
            size_t bl = min((size_t)(slash - td.items[i].id), sizeof(base) - 1);
            memcpy(base, td.items[i].id, bl);
            strlcpy(quote, slash + 1, sizeof(quote));
            fr[base] = true;
            fr[quote] = true;
        }

        JsonDocument doc;
        bool ok = false;
        bool fiatOk = false;
        String url = String(FX_HOST) + "/v6/latest/USD";
        int code = httpsGetJson(url, nullptr, doc, filter, ok);
        if (code == 200 && ok && !doc["rates"].isNull()) {
            JsonObject rates = doc["rates"];
            for (int i = 0; i < TICKER_COUNT; ++i) {
                if (!td.items[i].isFiat) continue;
                const char *slash = strchr(td.items[i].id, '/');
                if (!slash) continue;
                char base[6] = {0}, quote[6] = {0};
                size_t bl = min((size_t)(slash - td.items[i].id), sizeof(base) - 1);
                memcpy(base, td.items[i].id, bl);
                strlcpy(quote, slash + 1, sizeof(quote));
                float rb = (strcmp(base, "USD") == 0) ? 1.0f : (rates[base] | 0.0f);
                float rq = (strcmp(quote, "USD") == 0) ? 1.0f : (rates[quote] | 0.0f);
                if (rb > 0.0f && rq > 0.0f) {
                    td.items[i].price = rq / rb;
                    td.items[i].valid = true;
                    td.items[i].hasChange = false;
                    anyOk = true;
                    fiatOk = true;
                }
            }
        } else {
            Serial.printf("[net] fx tickers failed: %d\n", code);
        }

        // jsDelivr currency-api fallback (supports UAH and 150+ world currencies)
        if (!fiatOk) {
            JsonDocument f2;
            JsonObject fu = f2["usd"].to<JsonObject>();
            fu["usd"] = true;
            for (int i = 0; i < TICKER_COUNT; ++i) {
                if (!td.items[i].isFiat) continue;
                const char *slash = strchr(td.items[i].id, '/');
                if (!slash) continue;
                char base[6] = {0}, quote[6] = {0};
                size_t bl = min((size_t)(slash - td.items[i].id), sizeof(base) - 1);
                for (size_t k = 0; k < bl; ++k) base[k] = (char)tolower((unsigned char)td.items[i].id[k]);
                for (size_t k = 0; slash[1 + k] && k < sizeof(quote) - 1; ++k)
                    quote[k] = (char)tolower((unsigned char)slash[1 + k]);
                fu[base] = true;
                fu[quote] = true;
            }
            JsonDocument d2;
            bool ok2 = false;
            String u2 = String(FX_FALLBACK_HOST) + "/npm/@fawazahmed0/currency-api@latest/v1/currencies/usd.min.json";
            int c2 = httpsGetJson(u2, nullptr, d2, f2, ok2);
            if (c2 == 200 && ok2 && !d2["usd"].isNull()) {
                JsonObject rates = d2["usd"];
                for (int i = 0; i < TICKER_COUNT; ++i) {
                    if (!td.items[i].isFiat) continue;
                    const char *slash = strchr(td.items[i].id, '/');
                    if (!slash) continue;
                    char base[6] = {0}, quote[6] = {0};
                    size_t bl = min((size_t)(slash - td.items[i].id), sizeof(base) - 1);
                    for (size_t k = 0; k < bl; ++k) base[k] = (char)tolower((unsigned char)td.items[i].id[k]);
                    for (size_t k = 0; slash[1 + k] && k < sizeof(quote) - 1; ++k)
                        quote[k] = (char)tolower((unsigned char)slash[1 + k]);
                    float rb = (strcmp(base, "usd") == 0) ? 1.0f : (rates[base] | 0.0f);
                    float rq = (strcmp(quote, "usd") == 0) ? 1.0f : (rates[quote] | 0.0f);
                    if (rb > 0.0f && rq > 0.0f) {
                        td.items[i].price = rq / rb;
                        td.items[i].valid = true;
                        td.items[i].hasChange = false;
                        anyOk = true;
                    }
                }
            } else {
                Serial.printf("[net] fx fallback failed: %d\n", c2);
            }
        }
    }

    td.updatedMs = millis();
    if (!anyOk) strlcpy(td.error, "Market update failed", sizeof(td.error));
    stateLock();
    if (anyOk) {
        // Preserve previously valid slots if only one of crypto/fx succeeded this round
        for (int i = 0; i < TICKER_COUNT; ++i) {
            if (!td.items[i].valid && g_state.tickers.items[i].valid &&
                strcmp(td.items[i].id, g_state.tickers.items[i].id) == 0) {
                td.items[i] = g_state.tickers.items[i];
            }
        }
        g_state.tickers = td;
    } else {
        strlcpy(g_state.tickers.error, td.error, sizeof(g_state.tickers.error));
    }
    g_state.dirtyTickers = true;
    stateUnlock();
    Serial.printf("[net] tickers %s\n", anyOk ? "ok" : "failed");
    return anyOk;
}

static void netTask(void *) {
    uint32_t lastWeather = 0, lastVal = 0, lastTickers = 0;
    bool weatherDone = false, valDone = false, tickersDone = false;
    uint32_t weatherRetry = WEATHER_INTERVAL_MS;
    uint32_t valRetry = VALORANT_INTERVAL_MS;
    uint32_t tickerRetry = TICKER_INTERVAL_MS;
    int lastLocalYday = -1;

    for (;;) {
        if (!s_netReady || WiFi.status() != WL_CONNECTED || g_state.otaBusy) {
            vTaskDelay(pdMS_TO_TICKS(WIFI_WAIT_MS));
            continue;
        }

        UserSettings s;
        bool clockReady = timeIsValid() || millis() > CLOCK_READY_FALLBACK_MS;
        stateLock();
        s = g_state.settings;
        bool fw = g_state.forceWeather;
        bool ft = g_state.forceTickers;
        g_state.forceWeather = false;
        g_state.forceTickers = false;
        bool fv = false;
        if (clockReady || !settingsValConfigured(s)) {
            fv = g_state.forceValorant;
            g_state.forceValorant = false;
        }
        stateUnlock();

        if (timeIsValid()) {
            time_t tnow = time(nullptr);
            struct tm lt;
            stateLock();
            localtime_r(&tnow, &lt);
            stateUnlock();
            if (lastLocalYday != -1 && lt.tm_yday != lastLocalYday) {
                fv = true;
            }
            lastLocalYday = lt.tm_yday;
        }

        uint32_t now = millis();

        bool wxNeeded = screenEnabled(s, SCR_WEATHER) || s.nightClock;
        if (!g_state.otaBusy && wxNeeded && (fw || !weatherDone || now - lastWeather >= weatherRetry)) {
            bool ok = fetchWeather(s);
            lastWeather = millis();
            weatherDone = true;
            weatherRetry = ok ? WEATHER_INTERVAL_MS : WEATHER_RETRY_MS;
        }

        now = millis();
        bool valNeeded = screenEnabled(s, SCR_VALORANT);
        bool valConfigured = settingsValConfigured(s);

        clockReady = timeIsValid() || now > CLOCK_READY_FALLBACK_MS;
        if (!g_state.otaBusy && valNeeded && valConfigured && clockReady && (fv || !valDone || now - lastVal >= valRetry)) {
            bool ok = fetchValorant(s);
            lastVal = millis();
            valDone = true;
            valRetry = ok ? VALORANT_INTERVAL_MS : VALORANT_RETRY_MS;
        } else if (!g_state.otaBusy && valNeeded && !valConfigured && fv) {
            stateLock();
            strlcpy(g_state.val.error, "Set Riot ID in web panel", sizeof(g_state.val.error));
            g_state.dirtyValorant = true;
            stateUnlock();
        }

        now = millis();
        if (!g_state.otaBusy && screenEnabled(s, SCR_TICKER) &&
            (ft || !tickersDone || now - lastTickers >= tickerRetry)) {
            bool ok = fetchTickers(s);
            lastTickers = millis();
            tickersDone = true;
            tickerRetry = ok ? TICKER_INTERVAL_MS : TICKER_RETRY_MS;
        }

        vTaskDelay(pdMS_TO_TICKS(NET_LOOP_POLL_MS));
    }
}

void networkStart() {
    // Idle priority: a TLS handshake or a long JSON parse is CPU-bound for seconds.
    // At priority 1 it starved IDLE0 while OTA flash writes also stalled core 0,
    // and the task watchdog fired. Time slicing with IDLE0 keeps it fed.
    xTaskCreatePinnedToCore(netTask, "net", NET_TASK_STACK, nullptr, tskIDLE_PRIORITY, nullptr, 0);
}
