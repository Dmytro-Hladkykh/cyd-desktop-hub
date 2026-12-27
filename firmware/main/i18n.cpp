#include "i18n.h"
#include <cstdio>
#include <cstring>

static uint8_t s_lang = LANG_EN;

#define I18N_ROW(id, en, uk) {en, uk},
static const char *const STR[S__COUNT][2] = {
    I18N_TABLE(I18N_ROW)
};
#undef I18N_ROW

static const char *const WDAY_SHORT[2][7] = {
    {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"},
    {"НД", "ПН", "ВТ", "СР", "ЧТ", "ПТ", "СБ"},
};
static const char *const WDAY_LONG[2][7] = {
    {"SUNDAY", "MONDAY", "TUESDAY", "WEDNESDAY", "THURSDAY", "FRIDAY", "SATURDAY"},
    {"НЕДІЛЯ", "ПОНЕДІЛОК", "ВІВТОРОК", "СЕРЕДА", "ЧЕТВЕР", "П'ЯТНИЦЯ", "СУБОТА"},
};
static const char *const MONTH_DATE[2][12] = {
    {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October",
     "November", "December"},
    {"січня", "лютого", "березня", "квітня", "травня", "червня", "липня", "серпня", "вересня", "жовтня",
     "листопада", "грудня"},
};

void i18nSet(uint8_t lang) { s_lang = lang == LANG_UK ? LANG_UK : LANG_EN; }
uint8_t i18nLang() { return s_lang; }
const char *T(Str id) { return id < S__COUNT ? STR[id][s_lang] : ""; }

const char *i18nWeekdayShort(int w) { return (w >= 0 && w < 7) ? WDAY_SHORT[s_lang][w] : "---"; }
const char *i18nWeekdayLong(int w) { return (w >= 0 && w < 7) ? WDAY_LONG[s_lang][w] : "---"; }
const char *i18nMonthDate(int m) { return (m >= 0 && m < 12) ? MONTH_DATE[s_lang][m] : ""; }

const char *i18nError(const char *en) {
    if (s_lang == LANG_EN || !en || !*en) return en;
    static const char *const MAP[][2] = {
        {"API key rejected", "Ключ API відхилено"},
        {"Player not found", "Гравця не знайдено"},
        {"API timeout", "Тайм-аут API"},
        {"Rate limited", "Забагато запитів"},
        {"MMR error", "Помилка MMR"},
        {"MMR parse error", "Помилка розбору MMR"},
        {"Weather parse error", "Помилка розбору погоди"},
        {"Matches parse error", "Помилка розбору матчів"},
        {"Matches error", "Помилка матчів"},
        {"Station not found", "Станцію не знайдено"},
        {"EcoFlow keys rejected", "EcoFlow відхилив ключі"},
        {"Station not supported", "Станція не підтримується"},
        {"EcoFlow error", "Помилка EcoFlow"},
        {"Weather error", "Помилка погоди"},
    };
    static char buf[64];
    for (const auto &m : MAP) {
        size_t n = strlen(m[0]);
        if (strncmp(en, m[0], n) == 0) {
            snprintf(buf, sizeof(buf), "%s%s", m[1], en + n);
            return buf;
        }
    }
    return en;
}
