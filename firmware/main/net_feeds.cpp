#include "net_feeds.h"
#include "config.h"
#include "net_portal.h"
#include <algorithm>
#include <cJSON.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_log.h>
#include <esp_sntp.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace {

const char *TAG = "feeds";
const char *const OPEN_METEO_HOST = "https://api.open-meteo.com";
const char *const COINGECKO_HOST = "https://api.coingecko.com";
const char *const FX_HOST = "https://open.er-api.com";

const uint32_t NET_LOOP_POLL_MS = 500UL;
const uint32_t WIFI_WAIT_MS = 1000UL;
const int ERR_LOW_HEAP = -100;
const size_t MAX_RESP_BYTES = 24576;

volatile bool s_netReady = false;
UserSettings s_netSettings;
// Static: too big for the net task's stack next to a TLS session.
WeatherData s_weather;
TickerData s_tickers;

double jNum(cJSON *o, const char *k, double def) {
    cJSON *it = o ? cJSON_GetObjectItemCaseSensitive(o, k) : nullptr;
    return cJSON_IsNumber(it) ? it->valuedouble : def;
}

const char *jStr(cJSON *o, const char *k) {
    cJSON *it = o ? cJSON_GetObjectItemCaseSensitive(o, k) : nullptr;
    return (cJSON_IsString(it) && it->valuestring) ? it->valuestring : "";
}

int httpsGetJson(const char *url, cJSON *&doc) {
    doc = nullptr;
    if (!netWifiConnected() || g_state.otaBusy) return -1;

    for (uint32_t t0 = millisNow(); millisNow() - t0 < NET_HEAP_WAIT_MS;) {
        if (esp_get_free_heap_size() >= NET_MIN_HEAP &&
            heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) >= NET_MIN_BLOCK) {
            break;
        }
        if (g_state.otaBusy || webWsConnected()) return -1;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    size_t freeHeap = esp_get_free_heap_size();
    size_t maxBlk = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
    if (freeHeap < NET_MIN_HEAP || maxBlk < NET_MIN_BLOCK) {
        ESP_LOGW(TAG, "skip %s: low heap (%u / block %u)", url, (unsigned)freeHeap, (unsigned)maxBlk);
        return ERR_LOW_HEAP;
    }

    esp_http_client_config_t cfg = {};
    cfg.url = url;
    cfg.timeout_ms = NET_HTTP_TIMEOUT_MS;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.user_agent = "CYD-Desktop-Hub/" FW_VERSION;
    cfg.buffer_size = 2048;
    cfg.buffer_size_tx = 1024;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return -1;
    esp_http_client_set_header(client, "Accept-Encoding", "identity");
    esp_http_client_set_header(client, "Accept", "application/json");

    esp_err_t err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "open failed (%s): %s", esp_err_to_name(err), url);
        esp_http_client_cleanup(client);
        return -1;
    }

    if (esp_http_client_fetch_headers(client) < 0) {
        ESP_LOGW(TAG, "fetch headers failed (%s)", url);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return -1;
    }
    int code = esp_http_client_get_status_code(client);

    char *buf = nullptr;
    size_t len = 0;
    size_t cap = 0;
    if (code == 200) {
        cap = 2048;
        buf = (char *)malloc(cap + 1);
        while (buf) {
            if (len == cap) {
                if (cap >= MAX_RESP_BYTES) {
                    ESP_LOGW(TAG, "response > %u bytes (%s)", (unsigned)MAX_RESP_BYTES, url);
                    free(buf);
                    buf = nullptr;
                    break;
                }
                size_t nextCap = std::min(cap * 2, MAX_RESP_BYTES);
                char *grown = (char *)realloc(buf, nextCap + 1);
                if (!grown) { free(buf); buf = nullptr; break; }
                buf = grown;
                cap = nextCap;
            }
            int r = esp_http_client_read(client, buf + len, (int)(cap - len));
            if (r > 0) len += (size_t)r;
            else if (r < 0) {
                ESP_LOGW(TAG, "read failed (%d, %s)", r, url);
                free(buf);
                buf = nullptr;
                code = -1;
                break;
            } else break;
        }
        if (buf) buf[len] = '\0';
    }

    esp_http_client_close(client);
    esp_http_client_cleanup(client);

    if (code == 200 && buf && len > 0) {
        doc = cJSON_ParseWithLength(buf, len);
        if (!doc) ESP_LOGW(TAG, "JSON parse error (%s)", url);
    }
    free(buf);
    vTaskDelay(pdMS_TO_TICKS(150));
    return code;
}

int weekdayFromIso(const char *iso) {
    int y, m, d;
    if (!iso || sscanf(iso, "%d-%d-%d", &y, &m, &d) != 3) return -1;
    if (y < 1 || m < 1 || m > 12 || d < 1 || d > 31) return -1;
    static const int T[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + T[m - 1] + d) % 7;
}

bool fetchWeather(const UserSettings &s) {
    char url[400];
    snprintf(url, sizeof(url),
             "%s/v1/forecast?latitude=%.4f&longitude=%.4f"
             "&current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,"
             "wind_speed_10m,is_day"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min"
             "&timezone=auto&forecast_days=4&wind_speed_unit=ms",
             OPEN_METEO_HOST, s.lat, s.lon);

    cJSON *doc = nullptr;
    int code = httpsGetJson(url, doc);
    cJSON *cur = doc ? cJSON_GetObjectItemCaseSensitive(doc, "current") : nullptr;

    WeatherData &w = s_weather;
    w = WeatherData{};

    if (code != 200 || !cJSON_IsObject(cur)) {
        if (code == 200) strlcpy(w.error, "Weather parse error", sizeof(w.error));
        else snprintf(w.error, sizeof(w.error), "Weather error %d", code);
        cJSON_Delete(doc);
        stateLock();
        if (code != ERR_LOW_HEAP || !g_state.weather.valid) {
            strlcpy(g_state.weather.error, w.error, sizeof(g_state.weather.error));
            g_state.dirtyWeather = true;
        }
        stateUnlock();
        return false;
    }

    w.temp     = (float)jNum(cur, "temperature_2m", 0.0);
    w.feels    = (float)jNum(cur, "apparent_temperature", 0.0);
    w.humidity = (uint8_t)std::clamp(jNum(cur, "relative_humidity_2m", 0.0), 0.0, 100.0);
    w.wind     = (float)jNum(cur, "wind_speed_10m", 0.0);
    w.code     = (int16_t)jNum(cur, "weather_code", 0.0);
    w.is_day   = ((int)jNum(cur, "is_day", 1.0)) == 1;

    cJSON *daily = cJSON_GetObjectItemCaseSensitive(doc, "daily");
    cJSON *times = daily ? cJSON_GetObjectItemCaseSensitive(daily, "time") : nullptr;
    cJSON *codes = daily ? cJSON_GetObjectItemCaseSensitive(daily, "weather_code") : nullptr;
    cJSON *tmaxs = daily ? cJSON_GetObjectItemCaseSensitive(daily, "temperature_2m_max") : nullptr;
    cJSON *tmins = daily ? cJSON_GetObjectItemCaseSensitive(daily, "temperature_2m_min") : nullptr;
    for (int i = 0; i < 3; ++i) {
        int idx = i + 1;
        cJSON *ti = cJSON_GetArrayItem(times, idx);
        cJSON *ci = cJSON_GetArrayItem(codes, idx);
        cJSON *hi = cJSON_GetArrayItem(tmaxs, idx);
        cJSON *lo = cJSON_GetArrayItem(tmins, idx);
        w.days[i].wday = (int8_t)weekdayFromIso(cJSON_IsString(ti) ? ti->valuestring : "");
        w.days[i].code = cJSON_IsNumber(ci) ? (int16_t)ci->valueint : 0;
        w.days[i].tmax = cJSON_IsNumber(hi) ? (float)hi->valuedouble : 0.0f;
        w.days[i].tmin = cJSON_IsNumber(lo) ? (float)lo->valuedouble : 0.0f;
    }
    w.valid = true;
    w.error[0] = '\0';
    cJSON_Delete(doc);

    stateLock();
    g_state.weather = w;
    g_state.dirtyWeather = true;
    stateUnlock();
    ESP_LOGI(TAG, "offline weather ok: %.1fC code %d", w.temp, w.code);
    return true;
}

void fetchFiatRates(TickerData &td, bool &anyOk) {
    char url[64];
    snprintf(url, sizeof(url), "%s/v6/latest/USD", FX_HOST);
    cJSON *doc = nullptr;
    int code = httpsGetJson(url, doc);
    cJSON *rates = doc ? cJSON_GetObjectItemCaseSensitive(doc, "rates") : nullptr;
    if (code == 200 && cJSON_IsObject(rates)) {
        for (auto &it : td.items) {
            if (!it.is_fiat) continue;
            // validFiatPair() guarantees "AAA/BBB"; the table is per USD and includes USD itself.
            char base[4], quote[4];
            strlcpy(base, it.id, sizeof(base));
            strlcpy(quote, it.id + 4, sizeof(quote));
            float rb = (float)jNum(rates, base, 0.0);
            float rq = (float)jNum(rates, quote, 0.0);
            if (rb > 0.0f && rq > 0.0f) {
                it.price = rq / rb;
                it.valid = true;
                anyOk = true;
            }
        }
    }
    cJSON_Delete(doc);
}

// Runs only while the PC is away; the PC app has fallback providers, the board just retries in a minute.
bool fetchTickers(const UserSettings &s) {
    TickerData &td = s_tickers;
    td = TickerData{};

    char cgIds[160] = "";
    size_t cgPos = 0;
    bool needFiat = false;
    for (int i = 0; i < TICKER_COUNT; ++i) {
        strlcpy(td.items[i].id, s.tickers[i], sizeof(td.items[i].id));
        const char *cg = cryptoGeckoId(s.tickers[i]);
        if (cg && cgPos + 1 < sizeof(cgIds)) {
            int added = snprintf(cgIds + cgPos, sizeof(cgIds) - cgPos, "%s%s", cgPos ? "," : "", cg);
            if (added > 0) cgPos = std::min(sizeof(cgIds) - 1, cgPos + (size_t)added);
        } else if (validFiatPair(s.tickers[i])) {
            td.items[i].is_fiat = true;
            needFiat = true;
        }
    }

    bool anyOk = false;
    if (cgPos > 0) {
        char url[320];
        snprintf(url, sizeof(url),
                 "%s/api/v3/coins/markets?vs_currency=usd&ids=%s&sparkline=true&price_change_percentage=24h",
                 COINGECKO_HOST, cgIds);
        cJSON *doc = nullptr;
        if (httpsGetJson(url, doc) == 200 && cJSON_IsArray(doc)) {
            cJSON *obj = nullptr;
            cJSON_ArrayForEach(obj, doc) {
                const char *cgId = jStr(obj, "id");
                float price = (float)jNum(obj, "current_price", 0.0);
                cJSON *chgIt = cJSON_GetObjectItemCaseSensitive(obj, "price_change_percentage_24h");
                bool hasChg = cJSON_IsNumber(chgIt);
                float chg = hasChg ? (float)chgIt->valuedouble : 0.0f;
                cJSON *spObj = cJSON_GetObjectItemCaseSensitive(obj, "sparkline_in_7d");
                cJSON *sp = spObj ? cJSON_GetObjectItemCaseSensitive(spObj, "price") : nullptr;
                for (int i = 0; i < TICKER_COUNT; ++i) {
                    const char *want = cryptoGeckoId(td.items[i].id);
                    if (!want || strcmp(want, cgId) != 0) continue;
                    td.items[i].valid = std::isfinite(price) && price > 0.0f;
                    td.items[i].price = price;
                    td.items[i].chg = std::isfinite(chg) ? chg : 0.0f;
                    td.items[i].has_chg = hasChg;
                    if (cJSON_IsArray(sp)) {
                        int total = cJSON_GetArraySize(sp);
                        if (total >= 2) {
                            uint8_t n = (uint8_t)std::min<int>(TICKER_HIST_LEN, total);
                            for (uint8_t k = 0; k < n; ++k) {
                                int idx = (n > 1) ? (k * (total - 1)) / (n - 1) : 0;
                                cJSON *pv = cJSON_GetArrayItem(sp, idx);
                                float v = cJSON_IsNumber(pv) ? (float)pv->valuedouble : price;
                                td.items[i].hist[k] = std::isfinite(v) ? v : price;
                            }
                            td.items[i].hist_count = n;
                        }
                    }
                    if (td.items[i].valid) anyOk = true;
                }
            }
        }
        cJSON_Delete(doc);

    }

    if (needFiat) fetchFiatRates(td, anyOk);

    stateLock();
    if (anyOk) {
        for (int i = 0; i < TICKER_COUNT; ++i) {
            if (strcmp(td.items[i].id, g_state.settings.tickers[i]) != 0) continue;
            if (!td.items[i].valid) continue;
            if (td.items[i].hist_count == 0 && g_state.tickers.items[i].hist_count > 0 &&
                strcmp(g_state.tickers.items[i].id, td.items[i].id) == 0) {
                memcpy(td.items[i].hist, g_state.tickers.items[i].hist, sizeof(td.items[i].hist));
                td.items[i].hist_count = g_state.tickers.items[i].hist_count;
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

void netTask(void *) {
    uint32_t lastWeather = 0, lastTickers = 0;
    bool weatherDone = false, tickersDone = false;
    uint32_t weatherRetry = WEATHER_INTERVAL_MS;
    uint32_t tickerRetry = TICKER_INTERVAL_MS;

    for (;;) {
        if (!s_netReady || !netWifiConnected() || g_state.otaBusy || webWsConnected()) {
            vTaskDelay(pdMS_TO_TICKS(WIFI_WAIT_MS));
            continue;
        }

        UserSettings &s = s_netSettings;
        stateLock();
        s = g_state.settings;
        uint32_t wxPcMs = g_state.weatherPcMs;
        uint32_t tkPcMs = g_state.tickersPcMs;
        stateUnlock();

        uint32_t now = millisNow();
        bool wxFreshFromPc = wxPcMs && (now - wxPcMs < WEATHER_INTERVAL_MS);
        if (!g_state.otaBusy && !webWsConnected() &&
            !wxFreshFromPc && (!weatherDone || now - lastWeather >= weatherRetry)) {
            bool ok = fetchWeather(s);
            lastWeather = millisNow();
            weatherDone = true;
            weatherRetry = ok ? WEATHER_INTERVAL_MS : WEATHER_RETRY_MS;
        }

        now = millisNow();
        bool tkFreshFromPc = tkPcMs && (now - tkPcMs < TICKER_INTERVAL_MS);
        if (!g_state.otaBusy && !webWsConnected() && screenEnabled(s, SCR_TICKER) &&
            !tkFreshFromPc && (!tickersDone || now - lastTickers >= tickerRetry)) {
            bool ok = fetchTickers(s);
            lastTickers = millisNow();
            tickersDone = true;
            tickerRetry = ok ? TICKER_INTERVAL_MS : TICKER_RETRY_MS;
        }

        vTaskDelay(pdMS_TO_TICKS(NET_LOOP_POLL_MS));
    }
}

}  // namespace

void netFeedsSetReady(bool ready) { s_netReady = ready; }

void netFeedsApplyTime(const char *tz) {
    stateLock();
    setenv("TZ", (tz && tz[0]) ? tz : "UTC0", 1);
    tzset();
    stateUnlock();
    if (!esp_sntp_enabled()) {
        esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, "pool.ntp.org");
        esp_sntp_setservername(1, "time.google.com");
        esp_sntp_init();
    }
}

void netFeedsStart() {
    xTaskCreatePinnedToCore(netTask, "net", NET_TASK_STACK, nullptr, tskIDLE_PRIORITY + 1, nullptr, 0);
}
