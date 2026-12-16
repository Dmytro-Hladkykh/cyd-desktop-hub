#include "ui_internal.h"

namespace cyd::ui {

namespace {

enum WxKind { WX_CLEAR, WX_PARTLY, WX_CLOUDY, WX_FOG, WX_DRIZZLE, WX_RAIN, WX_SNOW, WX_THUNDER };

struct Widgets {
    lv_obj_t *city, *clock, *secbar, *wday, *date;
    lv_obj_t *temp, *feels, *icon, *meta;
    lv_obj_t *f_day[3], *f_icon[3], *f_tmax[3], *f_tmin[3];
} S;

int s_wxLastCode = -1, s_wxLastDay = -1, s_wxPrevSec = -1;
int s_fLastCode[3] = {-1, -1, -1};
lv_point_precise_t s_bolt[2][4];

WxKind wxKind(int code) {
    if (code == 0) return WX_CLEAR;
    if (code == 1 || code == 2) return WX_PARTLY;
    if (code == 3) return WX_CLOUDY;
    if (code == 45 || code == 48) return WX_FOG;
    if (code >= 51 && code <= 57) return WX_DRIZZLE;
    if ((code >= 61 && code <= 67) || (code >= 80 && code <= 82)) return WX_RAIN;
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return WX_SNOW;
    if (code >= 95) return WX_THUNDER;
    return WX_CLOUDY;
}

void drawSun(lv_obj_t *box, int x, int y, int d) {
    lv_obj_t *s = circle(box, x, y, d, g_ui.th.yellow);
    int halo = d >= 20 ? 3 : 1;
    lv_obj_set_style_outline_color(s, COL(g_ui.th.yellow), 0);
    lv_obj_set_style_outline_width(s, halo, 0);
    lv_obj_set_style_outline_pad(s, halo, 0);
    lv_obj_set_style_outline_opa(s, LV_OPA_30, 0);
}

void drawMoon(lv_obj_t *box, int x, int y, int d) {
    circle(box, x, y, d, g_ui.th.lavender);
    circle(box, x + d / 3, y - d / 6, d, g_ui.th.base);
}

void drawCloud(lv_obj_t *box, int x, int y, int w, uint32_t color) {
    int h = w * 38 / 100;
    circle(box, x + w * 12 / 100, y - h * 55 / 100, w * 45 / 100, color);
    circle(box, x + w * 34 / 100, y - h * 95 / 100, w * 58 / 100, color);
    pill(box, x, y, w, h, color);
}

void drawBolt(lv_obj_t *box, int x, int y, int s, int slot) {
    lv_point_precise_t *pt = s_bolt[slot];
    pt[0] = {(lv_value_precise_t)(s * 6 / 10), 0};
    pt[1] = {(lv_value_precise_t)(s * 2 / 10), (lv_value_precise_t)(s * 5 / 10)};
    pt[2] = {(lv_value_precise_t)(s * 5 / 10), (lv_value_precise_t)(s * 5 / 10)};
    pt[3] = {(lv_value_precise_t)(s * 3 / 10), (lv_value_precise_t)s};
    lv_obj_t *l = lv_line_create(box);
    lv_line_set_points(l, pt, 4);
    lv_obj_set_style_line_width(l, s >= 16 ? 3 : 2, 0);
    lv_obj_set_style_line_color(l, COL(g_ui.th.yellow), 0);
    lv_obj_set_style_line_rounded(l, true, 0);
    lv_obj_set_pos(l, x, y);
}

void drawWeatherIcon(lv_obj_t *box, int code, bool day, int sz) {
    lv_obj_clean(box);
    const ThemePalette &th = g_ui.th;
    WxKind k = wxKind(code);
    int cw = sz * 82 / 100;
    int cx = (sz - cw) / 2;
    int cy = sz * 50 / 100;
    uint32_t cloudCol = (k == WX_CLOUDY || k == WX_FOG) ? th.subtext0 : th.text;
    if (k == WX_RAIN || k == WX_THUNDER) cloudCol = th.surface2;

    switch (k) {
        case WX_CLEAR:
            if (day) drawSun(box, sz * 18 / 100, sz * 18 / 100, sz * 64 / 100);
            else drawMoon(box, sz * 18 / 100, sz * 18 / 100, sz * 64 / 100);
            break;
        case WX_PARTLY:
            if (day) drawSun(box, sz * 42 / 100, sz * 6 / 100, sz * 46 / 100);
            else drawMoon(box, sz * 42 / 100, sz * 6 / 100, sz * 46 / 100);
            drawCloud(box, cx - sz / 20, cy + sz / 10, cw * 85 / 100, th.text);
            break;
        case WX_CLOUDY:
            drawCloud(box, cx + sz / 8, cy - sz / 10, cw * 70 / 100, th.surface2);
            drawCloud(box, cx, cy + sz / 12, cw * 85 / 100, cloudCol);
            break;
        case WX_FOG: {
            int lh = sz >= 30 ? 4 : 2;
            for (int i = 0; i < 3; ++i) {
                int w = sz * (i == 1 ? 80 : 62) / 100;
                pill(box, (sz - w) / 2 + (i == 2 ? sz / 10 : 0),
                     sz * 28 / 100 + i * (lh + sz / 8), w, lh, th.subtext0);
            }
            break;
        }
        case WX_DRIZZLE:
        case WX_RAIN:
        case WX_SNOW:
        case WX_THUNDER: {
            drawCloud(box, cx, cy - sz / 10, cw, cloudCol);
            int baseY = cy - sz / 10 + cw * 38 / 100 + sz / 14;
            if (k == WX_THUNDER) {
                drawBolt(box, sz * 36 / 100, baseY - sz / 12, sz * 42 / 100, sz >= 30 ? 0 : 1);
            } else {
                int n = (k == WX_DRIZZLE) ? 2 : 3;
                for (int i = 0; i < n; ++i) {
                    int x = sz * (k == WX_DRIZZLE ? 32 : 24) / 100 + i * sz * 22 / 100;
                    if (k == WX_SNOW) {
                        int d = sz >= 30 ? 5 : 3;
                        circle(box, x, baseY + (i % 2) * sz / 10, d, th.text);
                    } else {
                        int dw = sz >= 30 ? 3 : 2;
                        pill(box, x, baseY + (i % 2) * sz / 12, dw, sz * 18 / 100, th.blue);
                    }
                }
            }
            break;
        }
    }
}

}  // namespace

void uiWeatherReset() {
    s_wxLastCode = s_wxLastDay = s_wxPrevSec = -1;
    s_fLastCode[0] = s_fLastCode[1] = s_fLastCode[2] = -1;
    S = Widgets{};
}

void uiWeatherBuild(lv_obj_t *tile) {
    const ThemePalette &th = g_ui.th;
    lv_obj_t *c = mkCard(tile, pl(5, 7), pl(5, 7), pl(230, 150), pl(108, 170));
    S.city = mkLabel(c, F12, th.subtext0, LV_SYMBOL_GPS " ---");
    lv_obj_set_width(S.city, pl(212, 134));
    lv_label_set_long_mode(S.city, LV_LABEL_LONG_DOT);
    lv_obj_align(S.city, LV_ALIGN_TOP_LEFT, 0, pl(-2, 0));
    S.clock = mkLabel(c, &lv_font_montserrat_44, th.text, "--:--");
    lv_obj_set_style_text_letter_space(S.clock, -1, 0);
    lv_obj_align(S.clock, LV_ALIGN_TOP_MID, 0, pl(14, 22));
    S.secbar = mkBar(c, pl(150, 112), 4, th.blue, th.sky);
    lv_bar_set_range(S.secbar, 0, 59);
    lv_obj_align(S.secbar, LV_ALIGN_TOP_MID, 0, pl(64, 76));
    S.wday = mkLabel(c, pl(F14, F16), th.yellow, "---");
    lv_obj_align(S.wday, pl(LV_ALIGN_BOTTOM_LEFT, LV_ALIGN_TOP_MID), pl(2, 0), pl(2, 94));
    S.date = mkLabel(c, F12, th.subtext0, "--");
    lv_obj_align(S.date, pl(LV_ALIGN_BOTTOM_RIGHT, LV_ALIGN_TOP_MID), pl(-2, 0), pl(1, 118));

    lv_obj_t *n = mkCard(tile, pl(5, 163), pl(118, 7), pl(230, 150), pl(68, 82));
    S.temp = mkLabel(n, &lv_font_montserrat_28, th.text, "--\xC2\xB0");
    lv_obj_align(S.temp, LV_ALIGN_TOP_LEFT, 0, -4);
    S.feels = mkLabel(n, F12, th.subtext0, "");
    lv_obj_set_width(S.feels, pl(96, 88));
    lv_label_set_long_mode(S.feels, LV_LABEL_LONG_DOT);
    lv_obj_align(S.feels, LV_ALIGN_TOP_LEFT, pl(72, 0), pl(4, 28));
    S.meta = mkLabel(n, F12, th.subtext0, "");
    lv_obj_set_width(S.meta, pl(210, 132));
    lv_label_set_long_mode(S.meta, LV_LABEL_LONG_DOT);
    lv_obj_align(S.meta, LV_ALIGN_BOTTOM_LEFT, 0, 2);
    S.icon = mkBox(n);
    lv_obj_set_size(S.icon, 40, 40);
    lv_obj_align(S.icon, LV_ALIGN_TOP_RIGHT, pl(0, 2), -2);

    lv_obj_t *f = mkCard(tile, pl(5, 163), pl(191, 95), pl(230, 150), pl(68, 82));
    lv_obj_set_style_pad_hor(f, pl(4, 3), 0);
    lv_obj_set_style_pad_ver(f, pl(5, 6), 0);
    for (int i = 0; i < 3; ++i) {
        lv_obj_t *col = mkBox(f);
        lv_obj_set_size(col, pl(72, 47), pl(54, 66));
        lv_obj_set_pos(col, i * pl(74, 48), 0);
        if (i > 0) {
            lv_obj_set_style_border_side(col, LV_BORDER_SIDE_LEFT, 0);
            lv_obj_set_style_border_color(col, COL(th.surface0), 0);
            lv_obj_set_style_border_width(col, 1, 0);
        }
        S.f_day[i] = mkLabel(col, F12, th.subtext0, "---");
        lv_obj_align(S.f_day[i], LV_ALIGN_TOP_MID, 0, 0);
        S.f_icon[i] = mkBox(col);
        lv_obj_set_size(S.f_icon[i], 20, 20);
        lv_obj_align(S.f_icon[i], LV_ALIGN_TOP_MID, 0, pl(15, 14));
        if (g_ui.portrait) {
            lv_obj_t *trow = mkBox(col);
            lv_obj_set_size(trow, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
            lv_obj_set_flex_flow(trow, LV_FLEX_FLOW_ROW);
            lv_obj_set_style_pad_column(trow, 4, 0);
            lv_obj_align(trow, LV_ALIGN_BOTTOM_MID, 0, 1);
            S.f_tmax[i] = mkLabel(trow, F12, th.text, "--");
            S.f_tmin[i] = mkLabel(trow, F12, th.subtext0, "--");
        } else {
            S.f_tmax[i] = mkLabel(col, F12, th.text, "--");
            lv_obj_align(S.f_tmax[i], LV_ALIGN_TOP_MID, 0, 36);
            S.f_tmin[i] = mkLabel(col, F12, th.subtext0, "--");
            lv_obj_align(S.f_tmin[i], LV_ALIGN_TOP_MID, 0, 50);
        }
    }
}

void uiWeatherClockTick(const struct tm &t, bool secChanged, bool minChanged) {
    if (secChanged && S.secbar) {
        lv_bar_set_value(S.secbar, t.tm_sec, (s_wxPrevSec >= 0 && t.tm_sec > s_wxPrevSec) ? LV_ANIM_ON : LV_ANIM_OFF);
        s_wxPrevSec = t.tm_sec;
    }
    if (minChanged) {
        char buf[32];
        strftime(buf, sizeof(buf), "%H:%M", &t);
        if (S.clock) lv_label_set_text(S.clock, buf);
        if (S.wday) lv_label_set_text(S.wday, i18nWeekdayLong(t.tm_wday));
        snprintf(buf, sizeof(buf), "%02d %s %d", t.tm_mday, i18nMonthDate(t.tm_mon), t.tm_year + 1900);
        if (S.date) lv_label_set_text(S.date, buf);
    }
}

}  // namespace cyd::ui

using namespace cyd::ui;

void uiSetWeather(const WeatherData &w, const char *city) {
    char buf[64];
    if (w.valid) {
        fmtTemp(buf, sizeof(buf), w.temp);
        setNightTempText(buf);
    }
    if (!tileBuilt(SCR_WEATHER)) return;
    snprintf(buf, sizeof(buf), LV_SYMBOL_GPS "  %s", city);
    lv_label_set_text(S.city, buf);
    if (!w.valid) {
        if (w.error[0]) lv_label_set_text(S.feels, i18nError(w.error));
        return;
    }
    fmtTemp(buf, sizeof(buf), w.temp);
    lv_label_set_text(S.temp, buf);
    char ft[12];
    fmtTemp(ft, sizeof(ft), w.feels);
    snprintf(buf, sizeof(buf), T(S_FEELS_FMT), ft);
    lv_label_set_text(S.feels, buf);
    snprintf(buf, sizeof(buf), T(S_WEATHER_META_FMT), w.humidity, w.wind);
    lv_label_set_text(S.meta, buf);

    if (w.code != s_wxLastCode || (int)w.is_day != s_wxLastDay) {
        drawWeatherIcon(S.icon, w.code, w.is_day, 40);
        s_wxLastCode = w.code;
        s_wxLastDay = w.is_day;
    }

    for (int i = 0; i < 3; ++i) {
        const auto &d = w.days[i];
        lv_label_set_text(S.f_day[i], i18nWeekdayShort(d.wday));
        char mx[12], mn[12];
        fmtTemp(mx, sizeof(mx), d.tmax, false);
        fmtTemp(mn, sizeof(mn), d.tmin, false);
        lv_label_set_text(S.f_tmax[i], mx);
        lv_label_set_text(S.f_tmin[i], mn);
        if (d.code != s_fLastCode[i]) {
            drawWeatherIcon(S.f_icon[i], d.code, true, 20);
            s_fLastCode[i] = d.code;
        }
    }
}
