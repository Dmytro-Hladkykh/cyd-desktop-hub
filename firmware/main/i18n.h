#pragma once

#include <cstdint>
#include <lvgl.h>

enum Lang : uint8_t { LANG_EN = 0, LANG_UK = 1 };

#define I18N_TABLE(X) \
    X(S_NO_WIFI,          "no Wi-Fi",                                                "немає Wi-Fi") \
    X(S_PC_ON,            "PC: ON",                                                  "ПК онлайн") \
    X(S_PC_OFF,           "PC: OFF",                                                 "ПК офлайн") \
    X(S_FEELS_FMT,        "Feels %s",                                                "Відчув. %s") \
    X(S_WEATHER_META_FMT, LV_SYMBOL_TINT " %d%%   wind %.1f m/s",                    LV_SYMBOL_TINT " %d%%   вітер %.1f м/с") \
    X(S_WAITING_DATA,     "waiting for data",                                        "очікування даних") \
    X(S_UPDATING,         "updating...",                                             "оновлення...") \
    X(S_JUST_NOW,         LV_SYMBOL_REFRESH "  just now",                            LV_SYMBOL_REFRESH "  щойно") \
    X(S_MIN_AGO_FMT,      LV_SYMBOL_REFRESH "  %lu min ago",                         LV_SYMBOL_REFRESH "  %lu хв тому") \
    X(S_RR_LAST_FMT,      "%+d RR last",                                             "%+d RR за гру") \
    X(S_RR_LAST_ZERO,     "0 RR last",                                               "0 RR за гру") \
    X(S_HS,               "HS %",                                                    "HS %") \
    X(S_WINRATE,          "WIN %",                                                   "WIN %") \
    X(S_SESSION,          "SESSION  \xE2\x80\xA2  TODAY",                            "СЕСІЯ  \xE2\x80\xA2  СЬОГОДНІ") \
    X(S_NO_GAMES,         "no games yet",                                            "ще немає ігор") \
    X(S_SESSION_WL_FMT,   "%dW - %dL",                                               "%dВ - %dП") \
    X(S_VAL_NOT_SET,      "Valorant not set up",                                     "Valorant не налаштовано") \
    X(S_VAL_NOT_SET_HINT, "Set up your Riot ID in the PC app",                       "Налаштуйте Riot ID у застосунку на ПК") \
    X(S_OPEN_URL_FMT,     "Open http://%s",                                          "Відкрийте http://%s") \
    X(S_ALLIES,           "ALLIES",                                                  "СОЮЗНИКИ") \
    X(S_ENEMIES,          "ENEMIES",                                                 "ВОРОГИ") \
    X(S_PICKING,          "picking",                                                 "обирає") \
    X(S_AGENT_SELECT,     "AGENT SELECT",                                            "ВИБІР АГЕНТІВ") \
    X(S_ROUND_FMT,        "\xE2\x80\xA2 RND %d",                                     "\xE2\x80\xA2 РАУНД %d") \
    X(S_ROUND_SHORT_FMT,  "\xE2\x80\xA2 R%d",                                       "\xE2\x80\xA2 Р%d") \
    X(S_WIN_SHORT,        "W",                                                       "В") \
    X(S_LOSS_SHORT,       "L",                                                       "П") \
    X(S_NO_MATCH,         "No live match",                                           "Матчу зараз немає") \
    X(S_NO_MATCH_HINT,    "Switches automatically when a match starts",              "Відкриється сам, коли почнеться матч") \
    X(S_WAITING_MATCH,    "Waiting for a match...",                                  "Очікування матчу...") \
    X(S_TEMP,             "TEMP",                                                    "ТЕМП") \
    X(S_GB_USED,          "GB USED",                                                 "ГБ ЗАЙНЯТО") \
    X(S_GB_OF_FMT,        "/ %s GB",                                                 "/ %s ГБ") \
    X(S_NETWORK,          "NETWORK",                                                 "МЕРЕЖА") \
    X(S_KBS,              "KB/s",                                                    "КБ/с") \
    X(S_MBS,              "MB/s",                                                    "МБ/с") \
    X(S_LIVE_WIFI,        LV_SYMBOL_WIFI "  Live \xE2\x80\xA2 Wi-Fi",                LV_SYMBOL_WIFI "  Онлайн \xE2\x80\xA2 Wi-Fi") \
    X(S_PC_OFFLINE,       "PC not connected",                                        "ПК не підключено") \
    X(S_PC_OFFLINE_HINT,  "Launch CYD Desktop Hub on your PC",                       "Запустіть CYD Desktop Hub на ПК") \
    X(S_MEDIA_IDLE,       "No media",                                                "Тиша") \
    X(S_MEDIA_PLAYING,    "PLAYING",                                                 "ГРАЄ") \
    X(S_MEDIA_PAUSED,     "PAUSED",                                                  "ПАУЗА") \
    X(S_CHART_RR_TITLE,   "ACT RR HISTORY",                                          "ГРАФІК RR · АКТ") \
    X(S_CHART_RR_SUB_FMT, "Last %d games",                                           "Останні %d ігор") \
    X(S_CHART_RR_EMPTY,   "Not enough ranked games yet",                             "Поки недостатньо рейтингових ігор") \
    X(S_CHART_TEMP_TITLE, "CPU & GPU TEMP",                                          "ТЕМП. CPU ТА GPU") \
    X(S_CHART_TEMP_EMPTY, "Collecting temperature data...",                          "Збір даних температури...") \
    X(S_CHART_NOW,        "now",                                                     "зараз") \
    X(S_CHART_SEC_FMT,    "-%ds",                                                    "-%d с") \
    X(S_CHART_MIN_FMT,    "-%dm",                                                    "-%d хв") \
    X(S_CHART_DAY_FMT,    "-%dd",                                                    "-%d д") \
    X(S_CHART_MAX_FMT,    "max %s / %s",                                             "макс. %s / %s") \
    X(S_MEDIA_STREAM,     "LIVE",                                                    "ЕФІР") \
    X(S_CHART_PRICE_SUB,  "7-day trend",                                             "Тренд за 7 днів") \
    X(S_CHART_PRICE_NONE, "No chart data for this ticker",                           "Немає графіка для цього тікера") \
    X(S_TICKER_LOADING,   "Loading...",                                              "Завантаження...") \
    X(S_ECO_IN,           "IN",                                                      "ВХІД") \
    X(S_ECO_OUT,          "OUT",                                                     "ВИХІД") \
    X(S_ECO_W_FMT,        "%u W",                                                    "%u Вт") \
    X(S_ECO_SOLAR_FMT,    "Solar  %u",                                               "Сонце  %u") \
    X(S_ECO_HM_FMT,       "%d h %02d min",                                           "%d г %02d хв") \
    X(S_ECO_M_FMT,        "%d min",                                                  "%d хв") \
    X(S_ECO_CHARGING,     "Charging",                                                "Заряджається") \
    X(S_ECO_FULL,         "Full",                                                    "Заряджено") \
    X(S_ECO_DISCHARGING,  "Discharging",                                             "Розряджається") \
    X(S_ECO_IDLE,         "No load",                                                 "Без навантаж.") \
    X(S_ECO_OFFLINE,      "Offline",                                                 "Не в мережі") \
    X(S_ECO_WAITING,      "Waiting for EcoFlow",                                     "Очікування EcoFlow") \
    X(S_ECO_NOT_SET,      "EcoFlow not set up",                                      "EcoFlow не налаштовано") \
    X(S_ECO_NOT_SET_HINT, "Add the keys in the PC app",                              "Додайте ключі в застосунку на ПК") \
    X(S_MASCOT_SLEEP,     "Sleeping...",                                             "Спить...") \
    X(S_MASCOT_VIBE,      "Vibing to music",                                         "Слухає музику") \
    X(S_MASCOT_WORK,      "Working hard!",                                           "Працює щосили!") \
    X(S_MASCOT_TURBO,     "MAX TURBO!",                                              "МАКС. ТУРБО!") \
    X(S_MASCOT_PURR,      "Purr! (%lu)",                                             "Мур! (%lu)") \
    X(S_MASCOT_NOM,       "Nom nom!",                                                "Ням-ням!") \
    X(S_MASCOT_BONGO,     "Bongo solo!",                                             "Бонго соло!") \
    X(S_MASCOT_FEED,      "Feed",                                                    "Корм") \
    X(S_MASCOT_COAT,      "Coat",                                                    "Образ") \
    X(S_MASCOT_LVL,       "LV.%u",                                                   "РІВ.%u") \
    X(S_MASCOT_TAP,       "Tap cat, desk or pills",                                  "Торкнись кота чи столу") \
    X(S_OTA_TITLE,        "Updating firmware",                                       "Оновлення прошивки") \
    X(S_OTA_HINT,         "Do not unplug power...",                                  "Не вимикайте живлення...") \
    X(S_TAP_CLOSE,        "Tap to close",                                            "Закрити") \
    X(S_NIGHT_TAP,        "Tap to wake",                                             "Торкніться, щоб увімкнути") \
    X(S_WIFI_SETUP,       "Wi-Fi setup",                                             "Налаштування Wi-Fi") \
    X(S_SETUP_STEP1,      "1. Connect your phone to network",                        "1. Підключіть телефон до мережі") \
    X(S_SETUP_STEP2,      "2. Open in browser (if no popup)",                        "2. Відкрийте цю адресу в браузері") \
    X(S_PAIR_TITLE,       "Connect a PC",                                            "Підключення ПК") \
    X(S_PAIR_HINT,        "Enter this code in the CYD Desktop Hub app",              "Введіть цей код у застосунку CYD Desktop Hub") \
    X(S_CAL_TITLE,        "Touch calibration",                                       "Калібрування сенсора") \
    X(S_CAL_HINT_FMT,     "Tap the center of the target  (%d/4)",                    "Торкніться центру мішені  (%d/4)") \
    X(S_CAL_RETRY,        "That did not match - let's try again",                    "Не збіглося - спробуймо ще раз") \
    X(S_CAL_DONE,         "Done! Touch is calibrated",                               "Готово! Сенсор відкалібровано") \
    X(S_CAL_FOOTER,       "To redo: hold BOOT for 3 s or use the web panel",         "Повторити: BOOT 3 секунди або веб-панель")

#define I18N_ENUM(id, en, uk) id,
enum Str : uint16_t {
    I18N_TABLE(I18N_ENUM)
    S__COUNT
};
#undef I18N_ENUM

void i18nSet(uint8_t lang);
uint8_t i18nLang();
const char *T(Str id);

const char *i18nWeekdayShort(int wday);
const char *i18nWeekdayLong(int wday);
const char *i18nMonthDate(int month0);

const char *i18nError(const char *en);
