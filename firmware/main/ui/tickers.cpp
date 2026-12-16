#include "ui_internal.h"
#include <cstdlib>

namespace cyd::ui {

namespace {

struct Widgets {
    lv_obj_t *cards[TICKER_COUNT], *sym[TICKER_COUNT];
    lv_obj_t *price[TICKER_COUNT], *chgBg[TICKER_COUNT], *chg[TICKER_COUNT];
} S;
TickerData s_tickersCache{};

void fmtTickerPrice(char *buf, size_t n, float price, bool isFiat) {
    const char *pfx = isFiat ? "" : "$";
    if (price >= 1000.0f) {
        long ip = std::lroundf(price);
        snprintf(buf, n, "%s%ld,%03ld", pfx, ip / 1000L, std::labs(ip % 1000L));
    } else if (price >= 10.0f) {
        snprintf(buf, n, "%s%.2f", pfx, price);
    } else if (price >= 1.0f) {
        snprintf(buf, n, "%s%.3f", pfx, price);
    } else if (price >= 0.01f) {
        snprintf(buf, n, "%s%.4f", pfx, price);
    } else if (price > 0.0f) {
        snprintf(buf, n, "%s%.6f", pfx, price);
    } else {
        snprintf(buf, n, "--");
    }
}

uint32_t tickerAccent(int idx) {
    const uint32_t pal[TICKER_COUNT] = {g_ui.th.peach, g_ui.th.blue, g_ui.th.green, g_ui.th.sky};
    return pal[idx % TICKER_COUNT];
}

void onShowTickerChart(lv_event_t *e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= TICKER_COUNT) return;
    const TickerItem &it = s_tickersCache.items[idx];
    if (!it.valid) return;

    const ThemePalette &th = g_ui.th;
    char rightTxt[32] = "";
    uint32_t col = it.has_chg ? (it.chg >= 0.0f ? th.green : th.red) : tickerAccent(idx);
    if (it.has_chg) snprintf(rightTxt, sizeof(rightTxt), "%+.1f%%", it.chg);
    else fmtTickerPrice(rightTxt, sizeof(rightTxt), it.price, it.is_fiat);

    lv_obj_t *box = openChartModal(col, it.id, rightTxt, col);
    if (it.hist_count < 2) {
        mkChartNote(box, T(S_CHART_PRICE_NONE));
        return;
    }

    float lo = it.hist[0], hi = it.hist[0];
    for (int i = 1; i < it.hist_count; ++i) {
        if (it.hist[i] < lo) lo = it.hist[i];
        if (it.hist[i] > hi) hi = it.hist[i];
    }
    float span = hi - lo;
    if (span <= std::max(lo * 0.002f, 1e-6f)) {
        float pad = std::max(lo * 0.01f, 0.0001f);
        lo -= pad;
        hi += pad;
        span = hi - lo;
    }
    float mid = (lo + hi) * 0.5f;

    int inW = g_ui.scrW - 38;
    int inH = g_ui.scrH - 46;
    int chX = 58, chY = 22, chW = inW - chX, chH = inH - 54;
    lv_obj_t *ch = createStyledChart(box, chX, chY, chW, chH, it.hist_count, 0, 1000, 0);
    lv_chart_series_t *ser = lv_chart_add_series(ch, COL(col), LV_CHART_AXIS_PRIMARY_Y);
    for (int i = 0; i < it.hist_count; ++i) {
        int32_t pt = std::clamp((int)std::lroundf((it.hist[i] - lo) * 1000.0f / span), 0, 1000);
        lv_chart_set_value_by_id(ch, ser, (uint32_t)i, pt);
    }
    lv_chart_refresh(ch);

    char yt[16], ym[16], yb[16];
    fmtTickerPrice(yt, sizeof(yt), hi, it.is_fiat);
    fmtTickerPrice(ym, sizeof(ym), mid, it.is_fiat);
    fmtTickerPrice(yb, sizeof(yb), lo, it.is_fiat);
    char xl[12], xm[12];
    snprintf(xl, sizeof(xl), T(S_CHART_DAY_FMT), 7);
    snprintf(xm, sizeof(xm), T(S_CHART_DAY_FMT), 3);
    addChartAxes(box, chX, chY, chW, chH, yt, ym, yb, xl, xm, T(S_CHART_NOW));

    lv_obj_t *sl = mkLabel(box, F12, th.subtext0, T(S_CHART_PRICE_SUB));
    lv_obj_align(sl, LV_ALIGN_BOTTOM_LEFT, 0, 2);
}

}  // namespace

void uiTickerReset() {
    S = Widgets{};
}

void uiTickerBuild(lv_obj_t *tile) {
    const ThemePalette &th = g_ui.th;
    for (int i = 0; i < TICKER_COUNT; ++i) {
        int x, y, cw, ch;
        if (g_ui.portrait) {
            x = 5; y = 5 + i * 65; cw = 230; ch = 59;
        } else {
            int col = i % 2, row = i / 2;
            x = 5 + col * 158; y = 5 + row * 90; cw = 152; ch = 84;
        }
        lv_obj_t *c = mkCard(tile, x, y, cw, ch);
        lv_obj_set_style_pad_hor(c, g_ui.portrait ? 10 : 9, 0);
        lv_obj_set_style_pad_ver(c, g_ui.portrait ? 7 : 8, 0);
        onTap(c, onShowTickerChart, (void *)(intptr_t)i);

        lv_obj_t *dot = mkBox(c);
        lv_obj_set_size(dot, g_ui.portrait ? 4 : 3, g_ui.portrait ? 34 : 16);
        lv_obj_set_style_radius(dot, 2, 0);
        lv_obj_set_style_bg_color(dot, COL(tickerAccent(i)), 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_align(dot, g_ui.portrait ? LV_ALIGN_LEFT_MID : LV_ALIGN_TOP_LEFT, 0, g_ui.portrait ? 0 : 2);

        lv_obj_t *sym = mkLabel(c, F16, th.text, "---");
        lv_label_set_long_mode(sym, LV_LABEL_LONG_DOT);
        lv_obj_set_width(sym, g_ui.portrait ? 96 : 76);
        lv_obj_align(sym, LV_ALIGN_TOP_LEFT, g_ui.portrait ? 10 : 8, g_ui.portrait ? 1 : 0);

        lv_obj_t *p = mkBox(c);
        lv_obj_set_size(p, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_style_radius(p, 6, 0);
        lv_obj_set_style_pad_hor(p, 5, 0);
        lv_obj_set_style_pad_ver(p, 1, 0);
        lv_obj_set_style_bg_color(p, COL(th.surface0), 0);
        lv_obj_set_style_bg_opa(p, LV_OPA_80, 0);
        lv_obj_align(p, g_ui.portrait ? LV_ALIGN_BOTTOM_LEFT : LV_ALIGN_TOP_RIGHT, g_ui.portrait ? 10 : 0, 0);
        lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);

        lv_obj_t *chg = mkLabel(p, F12, th.subtext0, "");
        lv_obj_center(chg);

        lv_obj_t *pr = mkLabel(c, F12, th.overlay0, T(S_TICKER_LOADING));
        lv_obj_align(pr, g_ui.portrait ? LV_ALIGN_RIGHT_MID : LV_ALIGN_BOTTOM_LEFT, 0, g_ui.portrait ? 1 : 3);

        S.cards[i] = c;
        S.sym[i] = sym;
        S.price[i] = pr;
        S.chgBg[i] = p;
        S.chg[i] = chg;
    }
}

void uiTickerApplyCache() { uiSetTickers(s_tickersCache); }

}  // namespace cyd::ui

using namespace cyd::ui;

void uiSetTickers(const TickerData &td) {
    if (&td != &s_tickersCache) s_tickersCache = td;
    if (!tileBuilt(SCR_TICKER)) return;
    const ThemePalette &th = g_ui.th;
    char buf[32];
    for (int i = 0; i < TICKER_COUNT; ++i) {
        if (!S.cards[i]) continue;
        const TickerItem &it = td.items[i];
        lv_obj_set_style_text_font(S.sym[i], (!g_ui.portrait && strlen(it.id) >= 6) ? F14 : F16, 0);
        lv_label_set_text(S.sym[i], it.id[0] ? it.id : "---");
        if (!it.valid) {
            lv_obj_set_style_text_font(S.price[i], F12, 0);
            lv_label_set_text(S.price[i], td.error ? "--" : T(S_TICKER_LOADING));
            lv_obj_set_style_text_color(S.price[i], COL(th.overlay0), 0);
            lv_obj_add_flag(S.chgBg[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        fmtTickerPrice(buf, sizeof(buf), it.price, it.is_fiat);
        const lv_font_t *pf = (strlen(buf) <= (g_ui.portrait ? 6u : 8u)) ? &lv_font_montserrat_28 : F20;
        lv_obj_set_style_text_font(S.price[i], pf, 0);
        lv_label_set_text(S.price[i], buf);
        lv_obj_set_style_text_color(S.price[i], COL(th.text), 0);
        lv_obj_remove_flag(S.chgBg[i], LV_OBJ_FLAG_HIDDEN);
        if (it.has_chg) {
            uint32_t col = it.chg >= 0.0f ? th.green : th.red;
            if (std::fabs(it.chg) >= 100.0f) snprintf(buf, sizeof(buf), "%+d%%", (int)std::lroundf(it.chg));
            else snprintf(buf, sizeof(buf), "%+.1f%%", it.chg);
            lv_label_set_text(S.chg[i], buf);
            lv_obj_set_style_text_color(S.chg[i], COL(col), 0);
            lv_obj_set_style_bg_color(S.chgBg[i], COL(col), 0);
            lv_obj_set_style_bg_opa(S.chgBg[i], LV_OPA_20, 0);
        } else {
            lv_label_set_text(S.chg[i], "FX");
            lv_obj_set_style_text_color(S.chg[i], COL(th.subtext0), 0);
            lv_obj_set_style_bg_color(S.chgBg[i], COL(th.surface0), 0);
            lv_obj_set_style_bg_opa(S.chgBg[i], LV_OPA_80, 0);
        }
    }
}
