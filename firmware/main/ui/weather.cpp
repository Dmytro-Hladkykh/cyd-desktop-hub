#include "ui_internal.h"

namespace cyd::ui {

namespace {

enum WxKind { WX_CLEAR, WX_PARTLY, WX_CLOUDY, WX_FOG, WX_DRIZZLE, WX_RAIN, WX_SNOW, WX_THUNDER };

lv_obj_t *w_city = nullptr, *w_clock = nullptr, *w_secbar = nullptr, *w_wday = nullptr, *w_date = nullptr;
lv_obj_t *w_temp = nullptr, *w_feels = nullptr, *w_icon = nullptr, *w_meta = nullptr;
lv_obj_t *f_day[3]{}, *f_icon[3]{}, *f_temp[3]{};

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
    w_city = w_clock = w_secbar = w_wday = w_date = nullptr;
    w_temp = w_feels = w_icon = w_meta = nullptr;
    for (int i = 0; i < 3; ++i) f_day[i] = f_icon[i] = f_temp[i] = nullptr;
    s_wxLastCode = s_wxLastDay = s_wxPrevSec = -1;
    s_fLastCode[0] = s_fLastCode[1] = s_fLastCode[2] = -1;
}

void uiWeatherBuild(lv_obj_t *tile) {
    const ThemePalette &th = g_ui.th;
    if (g_ui.portrait) {
        lv_obj_t *c = mkCard(tile, 5, 5, 230, 108);
        w_city = mkLabel(c, F12, th.subtext0, LV_SYMBOL_GPS " ---");
        lv_obj_set_width(w_city, 212);
        lv_label_set_long_mode(w_city, LV_LABEL_LONG_DOT);
        lv_obj_align(w_city, LV_ALIGN_TOP_LEFT, 0, -2);

        w_clock = mkLabel(c, &lv_font_montserrat_44, th.text, "--:--");
        lv_obj_set_style_text_letter_space(w_clock, -1, 0);
        lv_obj_align(w_clock, LV_ALIGN_TOP_MID, 0, 14);

        w_secbar = mkBar(c, 150, 4, th.blue, th.sky);
        lv_bar_set_range(w_secbar, 0, 59);
        lv_obj_align(w_secbar, LV_ALIGN_TOP_MID, 0, 64);

        w_wday = mkLabel(c, F14, th.yellow, "---");
        lv_obj_align(w_wday, LV_ALIGN_BOTTOM_LEFT, 2, 2);

        w_date = mkLabel(c, F12, th.subtext0, "--");
        lv_obj_align(w_date, LV_ALIGN_BOTTOM_RIGHT, -2, 1);

        lv_obj_t *n = mkCard(tile, 5, 118, 230, 68);
        w_temp = mkLabel(n, &lv_font_montserrat_28, th.text, "--\xC2\xB0");
        lv_obj_align(w_temp, LV_ALIGN_TOP_LEFT, 0, -4);
        w_feels = mkLabel(n, F12, th.subtext0, "");
        lv_obj_set_width(w_feels, 102);
        lv_label_set_long_mode(w_feels, LV_LABEL_LONG_DOT);
        lv_obj_align(w_feels, LV_ALIGN_TOP_LEFT, 74, 4);
        w_meta = mkLabel(n, F12, th.subtext0, "");
        lv_obj_set_width(w_meta, 210);
        lv_label_set_long_mode(w_meta, LV_LABEL_LONG_DOT);
        lv_obj_align(w_meta, LV_ALIGN_BOTTOM_LEFT, 0, 2);
        w_icon = mkBox(n);
        lv_obj_set_size(w_icon, 40, 40);
        lv_obj_align(w_icon, LV_ALIGN_TOP_RIGHT, 0, -2);

        lv_obj_t *f = mkCard(tile, 5, 191, 230, 68);
        lv_obj_set_style_pad_hor(f, 4, 0);
        lv_obj_set_style_pad_ver(f, 6, 0);
        for (int i = 0; i < 3; ++i) {
            lv_obj_t *col = mkBox(f);
            lv_obj_set_size(col, 72, 54);
            lv_obj_set_pos(col, i * 74, 0);
            if (i > 0) {
                lv_obj_set_style_border_side(col, LV_BORDER_SIDE_LEFT, 0);
                lv_obj_set_style_border_color(col, COL(th.surface0), 0);
                lv_obj_set_style_border_width(col, 1, 0);
            }
            f_day[i] = mkLabel(col, F12, th.subtext0, "---");
            lv_obj_align(f_day[i], LV_ALIGN_TOP_MID, 0, 0);
            f_icon[i] = mkBox(col);
            lv_obj_set_size(f_icon[i], 20, 20);
            lv_obj_align(f_icon[i], LV_ALIGN_TOP_MID, 0, 15);
            f_temp[i] = mkLabel(col, F12, th.text, "--");
            lv_obj_align(f_temp[i], LV_ALIGN_BOTTOM_MID, 0, 2);
        }
        return;
    }

    lv_obj_t *c = mkCard(tile, 7, 7, 150, 170);
    w_city = mkLabel(c, F12, th.subtext0, LV_SYMBOL_GPS " ---");
    lv_obj_set_width(w_city, 134);
    lv_label_set_long_mode(w_city, LV_LABEL_LONG_DOT);
    lv_obj_align(w_city, LV_ALIGN_TOP_LEFT, 0, 0);

    w_clock = mkLabel(c, &lv_font_montserrat_44, th.text, "--:--");
    lv_obj_set_style_text_letter_space(w_clock, -1, 0);
    lv_obj_align(w_clock, LV_ALIGN_TOP_MID, 0, 22);

    w_secbar = mkBar(c, 112, 4, th.blue, th.sky);
    lv_bar_set_range(w_secbar, 0, 59);
    lv_obj_align(w_secbar, LV_ALIGN_TOP_MID, 0, 76);

    w_wday = mkLabel(c, F16, th.yellow, "---");
    lv_obj_align(w_wday, LV_ALIGN_TOP_MID, 0, 94);

    w_date = mkLabel(c, F12, th.subtext0, "--");
    lv_obj_align(w_date, LV_ALIGN_TOP_MID, 0, 118);

    lv_obj_t *n = mkCard(tile, 163, 7, 150, 82);
    w_temp = mkLabel(n, &lv_font_montserrat_28, th.text, "--\xC2\xB0");
    lv_obj_align(w_temp, LV_ALIGN_TOP_LEFT, 0, -4);
    w_feels = mkLabel(n, F12, th.subtext0, "");
    lv_obj_set_width(w_feels, 96);
    lv_label_set_long_mode(w_feels, LV_LABEL_LONG_DOT);
    lv_obj_align(w_feels, LV_ALIGN_TOP_LEFT, 0, 28);
    w_meta = mkLabel(n, F12, th.subtext0, "");
    lv_obj_set_width(w_meta, 132);
    lv_label_set_long_mode(w_meta, LV_LABEL_LONG_DOT);
    lv_obj_align(w_meta, LV_ALIGN_BOTTOM_LEFT, 0, 2);
    w_icon = mkBox(n);
    lv_obj_set_size(w_icon, 40, 40);
    lv_obj_align(w_icon, LV_ALIGN_TOP_RIGHT, 2, -2);

    lv_obj_t *f = mkCard(tile, 163, 95, 150, 82);
    lv_obj_set_style_pad_hor(f, 3, 0);
    for (int i = 0; i < 3; ++i) {
        lv_obj_t *col = mkBox(f);
        lv_obj_set_size(col, 47, 66);
        lv_obj_set_pos(col, i * 48, 0);
        if (i > 0) {
            lv_obj_set_style_border_side(col, LV_BORDER_SIDE_LEFT, 0);
            lv_obj_set_style_border_color(col, COL(th.surface0), 0);
            lv_obj_set_style_border_width(col, 1, 0);
        }
        f_day[i] = mkLabel(col, F12, th.subtext0, "---");
        lv_obj_align(f_day[i], LV_ALIGN_TOP_MID, 0, 0);
        f_icon[i] = mkBox(col);
        lv_obj_set_size(f_icon[i], 20, 20);
        lv_obj_align(f_icon[i], LV_ALIGN_TOP_MID, 0, 19);
        f_temp[i] = mkLabel(col, F12, th.text, "--");
        lv_obj_align(f_temp[i], LV_ALIGN_TOP_MID, 0, 46);
    }
}

void uiWeatherClockTick(const struct tm &t, bool secChanged, bool minChanged) {
    if (secChanged && w_secbar) {
        lv_bar_set_value(w_secbar, t.tm_sec, (s_wxPrevSec >= 0 && t.tm_sec > s_wxPrevSec) ? LV_ANIM_ON : LV_ANIM_OFF);
        s_wxPrevSec = t.tm_sec;
    }
    if (minChanged) {
        char buf[32];
        strftime(buf, sizeof(buf), "%H:%M", &t);
        if (w_clock) lv_label_set_text(w_clock, buf);
        if (w_wday) lv_label_set_text(w_wday, i18nWeekdayLong(t.tm_wday));
        snprintf(buf, sizeof(buf), "%02d %s %d", t.tm_mday, i18nMonthDate(t.tm_mon), t.tm_year + 1900);
        if (w_date) lv_label_set_text(w_date, buf);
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
    lv_label_set_text(w_city, buf);
    if (!w.valid) {
        if (w.error[0]) lv_label_set_text(w_feels, i18nError(w.error));
        return;
    }
    fmtTemp(buf, sizeof(buf), w.temp);
    lv_label_set_text(w_temp, buf);
    char ft[12];
    fmtTemp(ft, sizeof(ft), w.feels);
    snprintf(buf, sizeof(buf), T(S_FEELS_FMT), ft);
    lv_label_set_text(w_feels, buf);
    snprintf(buf, sizeof(buf), T(S_WEATHER_META_FMT), w.humidity, w.wind);
    lv_label_set_text(w_meta, buf);

    if (w.code != s_wxLastCode || (int)w.isDay != s_wxLastDay) {
        drawWeatherIcon(w_icon, w.code, w.isDay, 40);
        s_wxLastCode = w.code;
        s_wxLastDay = w.isDay;
    }

    for (int i = 0; i < 3; ++i) {
        const ForecastDay &d = w.days[i];
        lv_label_set_text(f_day[i], i18nWeekdayShort(d.wday));
        char mx[12], mn[12];
        fmtTemp(mx, sizeof(mx), d.tmax, false);
        fmtTemp(mn, sizeof(mn), d.tmin, false);
        const char *sep = (!g_ui.portrait && (strlen(mx) + strlen(mn) >= 7)) ? "/" : " ";
        snprintf(buf, sizeof(buf), "%s%s%s", mx, sep, mn);
        lv_label_set_text(f_temp[i], buf);
        if (d.code != s_fLastCode[i]) {
            drawWeatherIcon(f_icon[i], d.code, true, 20);
            s_fLastCode[i] = d.code;
        }
    }
}
