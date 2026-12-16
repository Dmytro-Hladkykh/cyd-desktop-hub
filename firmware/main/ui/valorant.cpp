#include "ui_internal.h"
#include "net_portal.h"
#include "rank_icons.h"

namespace cyd::ui {

uint32_t rankColor(int tier) {
    const ThemePalette &th = g_ui.th;
    if (tier <= 2) return th.subtext0;
    if (tier <= 5) return th.overlay0;
    if (tier <= 8) return th.peach;
    if (tier <= 11) return th.lavender;
    if (tier <= 14) return th.yellow;
    if (tier <= 17) return th.teal;
    if (tier <= 20) return th.mauve;
    if (tier <= 23) return th.green;
    if (tier <= 26) return th.red;
    return th.rosewater;
}

namespace {

lv_obj_t *v_rank = nullptr, *v_status = nullptr, *v_rr = nullptr, *v_delta = nullptr;
lv_obj_t *v_bar = nullptr, *v_spin = nullptr;
lv_obj_t *v_badge = nullptr, *v_badge_txt = nullptr, *v_pips[3]{}, *v_badge_img = nullptr;
lv_obj_t *v_kd = nullptr, *v_hs = nullptr, *v_wr = nullptr, *v_sess = nullptr, *v_sess_rr = nullptr;
lv_obj_t *v_caps[5]{}, *v_overlay = nullptr, *v_overlay_ip = nullptr;

uint32_t s_lastManualValRefresh = 0;
uint32_t s_valUpdatedMs = 0;
bool s_valHasUpdate = false;
bool s_valBusy = false;
char s_valError[48] = "";

void setMetric(lv_obj_t *l, const char *txt, uint32_t col) {
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_color(l, COL(col), 0);
}

void updateValStatus() {
    if (!v_status) return;
    const ThemePalette &th = g_ui.th;
    if (s_valError[0]) {
        lv_label_set_text(v_status, i18nError(s_valError));
        lv_obj_set_style_text_color(v_status, COL(th.red), 0);
    } else if (s_valUpdatedMs) {
        uint32_t mins = (millisNow() - s_valUpdatedMs) / 60000;
        if (mins == 0) lv_label_set_text(v_status, T(S_JUST_NOW));
        else lv_label_set_text_fmt(v_status, T(S_MIN_AGO_FMT), (unsigned long)mins);
        lv_obj_set_style_text_color(v_status, COL(th.overlay0), 0);
    }
}

void onRefresh(lv_event_t *) {
    if (!webWsConnected()) return;
    uint32_t now = millisNow();
    bool started = false;
    stateLock();
    if (!g_state.valorantBusy && g_state.val.configured &&
        (!s_lastManualValRefresh || now - s_lastManualValRefresh >= VAL_REFRESH_COOLDOWN_MS)) {
        pushPendingCmd("refresh:val");
        g_state.valorantBusy = true;
        s_lastManualValRefresh = now ? now : 1;
        started = true;
    }
    stateUnlock();
    if (started) {
        webNotifyCmd();
        s_valBusy = true;
        if (v_spin) lv_obj_remove_flag(v_spin, LV_OBJ_FLAG_HIDDEN);
    }
}

void onShowRrChart(lv_event_t *) {
    ValorantData v;
    stateLock();
    v = g_state.val;
    stateUnlock();

    const ThemePalette &th = g_ui.th;
    char deltaBuf[24] = "";
    uint32_t col = v.actDelta > 0 ? th.green : v.actDelta < 0 ? th.red : th.subtext0;
    if (v.rrHistN > 0) {
        if (v.actDelta == 0) snprintf(deltaBuf, sizeof(deltaBuf), "0 RR");
        else snprintf(deltaBuf, sizeof(deltaBuf), "%+d RR", (int)v.actDelta);
    }
    lv_obj_t *box = openChartModal(th.red, T(S_CHART_RR_TITLE), deltaBuf, col);

    if (v.rrHistN < 2) {
        lv_obj_t *em = mkLabel(box, F14, th.subtext0, T(S_CHART_RR_EMPTY));
        lv_obj_center(em);
        return;
    }

    int base = v.rrHist[0];
    int rel[RR_HIST_LEN];
    int lo = 0, hi = 0;
    for (int i = 0; i < v.rrHistN; ++i) {
        rel[i] = v.rrHist[i] - base;
        if (rel[i] < lo) lo = rel[i];
        if (rel[i] > hi) hi = rel[i];
    }
    int span = hi - lo;
    int step = span <= 50 ? 10 : span <= 140 ? 20 : span <= 350 ? 50 : 100;
    int yMin = roundDownStep(lo, step);
    int yMax = roundUpStep(hi, step);
    if (yMax - yMin < step * 2) {
        yMax += step;
        if (yMax - yMin < step * 2) yMin -= step;
    }
    if (((yMax - yMin) / step) % 2 != 0) yMax += step;
    int yMid = (yMin + yMax) / 2;

    int inW = g_ui.scrW - 38;
    int inH = g_ui.scrH - 46;
    int chX = 42, chY = 22, chW = inW - chX, chH = inH - 54;
    lv_obj_t *ch = createStyledChart(box, chX, chY, chW, chH, v.rrHistN, yMin, yMax, 4);
    lv_chart_series_t *ser = lv_chart_add_series(ch, COL(col), LV_CHART_AXIS_PRIMARY_Y);
    for (int i = 0; i < v.rrHistN; ++i) {
        lv_chart_set_value_by_id(ch, ser, (uint32_t)i, (int32_t)rel[i]);
    }
    lv_chart_refresh(ch);

    char yt[12], ym[12], yb[12], xm[12], xr[12];
    fmtSigned(yt, sizeof(yt), yMax);
    fmtSigned(ym, sizeof(ym), yMid);
    fmtSigned(yb, sizeof(yb), yMin);
    snprintf(xm, sizeof(xm), "#%d", (v.rrHistN + 1) / 2);
    snprintf(xr, sizeof(xr), "#%d", (int)v.rrHistN);
    addChartAxes(box, chX, chY, chW, chH, yt, ym, yb, "#1", v.rrHistN >= 4 ? xm : "", xr);

    char sub[32];
    snprintf(sub, sizeof(sub), T(S_CHART_RR_SUB_FMT), (int)v.rrHistN);
    lv_obj_t *sl = mkLabel(box, F12, th.subtext0, sub);
    lv_obj_align(sl, LV_ALIGN_BOTTOM_LEFT, 0, 2);
}

void buildBadge(lv_obj_t *card) {
    const ThemePalette &th = g_ui.th;
    lv_obj_t *wrap = mkBox(card);
    lv_obj_set_size(wrap, 54, 54);
    lv_obj_align(wrap, g_ui.portrait ? LV_ALIGN_TOP_LEFT : LV_ALIGN_LEFT_MID, -4, g_ui.portrait ? -2 : 0);

    v_badge = mkBox(wrap);
    lv_obj_set_size(v_badge, 44, 44);
    lv_obj_center(v_badge);
    lv_obj_set_style_radius(v_badge, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(v_badge, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(v_badge, COL(th.surface0), 0);
    lv_obj_set_style_bg_grad_color(v_badge, COL(th.mantle), 0);
    lv_obj_set_style_bg_grad_dir(v_badge, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_border_width(v_badge, 2, 0);
    lv_obj_set_style_border_color(v_badge, COL(th.surface1), 0);
    lv_obj_set_style_outline_width(v_badge, 2, 0);
    lv_obj_set_style_outline_pad(v_badge, 2, 0);
    lv_obj_set_style_outline_opa(v_badge, LV_OPA_30, 0);
    lv_obj_set_style_outline_color(v_badge, COL(th.surface1), 0);

    v_badge_txt = mkLabel(v_badge, F14, th.subtext0, "--");
    lv_obj_align(v_badge_txt, LV_ALIGN_CENTER, 0, -5);
    for (int i = 0; i < 3; ++i) {
        v_pips[i] = circle(v_badge, 0, 0, 5, th.surface1);
        lv_obj_align(v_pips[i], LV_ALIGN_CENTER, (i - 1) * 8, 10);
    }

    v_badge_img = lv_image_create(wrap);
    lv_obj_set_size(v_badge_img, ICON_BIG, ICON_BIG);
    lv_obj_center(v_badge_img);
    lv_obj_add_flag(v_badge_img, LV_OBJ_FLAG_HIDDEN);

    v_spin = lv_spinner_create(wrap);
    lv_spinner_set_anim_params(v_spin, 900, 70);
    lv_obj_set_size(v_spin, 54, 54);
    lv_obj_center(v_spin);
    lv_obj_set_style_arc_width(v_spin, 3, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(v_spin, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_width(v_spin, 3, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(v_spin, COL(th.red), LV_PART_INDICATOR);
    lv_obj_remove_flag(v_spin, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(v_spin, LV_OBJ_FLAG_HIDDEN);
}

void setBadge(int tier) {
    if (const lv_image_dsc_t *img = builtinRankIcon(tier, ICON_BIG)) {
        lv_image_set_src(v_badge_img, img);
        lv_obj_remove_flag(v_badge_img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(v_badge, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_add_flag(v_badge_img, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(v_badge, LV_OBJ_FLAG_HIDDEN);
    static const char *const CODES[] = {"IRN", "BRZ", "SLV", "GLD", "PLT", "DIA", "ASC", "IMM"};
    const ThemePalette &th = g_ui.th;
    uint32_t c = rankColor(tier);
    const char *code = "--";
    int division = 0;
    if (tier >= 3 && tier <= 26) {
        code = CODES[(tier - 3) / 3];
        division = (tier - 3) % 3 + 1;
    } else if (tier >= MAX_VAL_TIER) {
        code = "RAD";
    }
    lv_label_set_text(v_badge_txt, code);
    lv_obj_set_style_text_color(v_badge_txt, COL(c), 0);
    lv_obj_set_style_border_color(v_badge, COL(c), 0);
    lv_obj_set_style_outline_color(v_badge, COL(c), 0);
    lv_obj_set_style_bg_color(v_badge, lv_color_mix(COL(c), COL(th.base), 70), 0);
    for (int i = 0; i < 3; ++i) {
        if (division == 0) lv_obj_add_flag(v_pips[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_remove_flag(v_pips[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_color(v_pips[i], COL(i < division ? c : th.surface1), 0);
    }
    lv_obj_align(v_badge_txt, LV_ALIGN_CENTER, 0, division ? -5 : 0);
}

}  // namespace

void uiValReset() {
    v_rank = v_status = v_rr = v_delta = v_bar = v_spin = nullptr;
    v_badge = v_badge_txt = v_badge_img = nullptr;
    for (int i = 0; i < 3; ++i) v_pips[i] = nullptr;
    v_kd = v_hs = v_wr = v_sess = v_sess_rr = v_overlay = v_overlay_ip = nullptr;
    for (int i = 0; i < 5; ++i) v_caps[i] = nullptr;
}

void uiValBuild(lv_obj_t *tile) {
    const ThemePalette &th = g_ui.th;
    if (g_ui.portrait) {
        lv_obj_t *c = mkCard(tile, 5, 5, 230, 88);
        lv_obj_set_style_pad_hor(c, 10, 0);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(c, COL(th.surface0), LV_STATE_PRESSED);
        lv_obj_add_event_cb(c, onRefresh, LV_EVENT_CLICKED, nullptr);

        buildBadge(c);

        v_rank = mkLabel(c, F20, th.text, "---");
        lv_obj_set_width(v_rank, 154);
        lv_label_set_long_mode(v_rank, LV_LABEL_LONG_DOT);
        lv_obj_align(v_rank, LV_ALIGN_TOP_LEFT, 54, -2);

        v_rr = mkLabel(c, F14, th.text, "-- / 100");
        lv_obj_align(v_rr, LV_ALIGN_TOP_LEFT, 54, 22);

        v_delta = mkLabel(c, F12, th.overlay0, "");
        lv_obj_align(v_delta, LV_ALIGN_TOP_RIGHT, 0, 24);

        v_status = mkLabel(c, F12, th.overlay0, T(S_WAITING_DATA));
        lv_obj_set_width(v_status, 154);
        lv_label_set_long_mode(v_status, LV_LABEL_LONG_DOT);
        lv_obj_align(v_status, LV_ALIGN_TOP_LEFT, 54, 41);

        v_bar = mkBar(c, 210, 7, th.red, th.peach);
        lv_obj_align(v_bar, LV_ALIGN_BOTTOM_MID, 0, 0);

        lv_obj_t *mc1 = metricCard(tile, 5, 99, 72, 56, "K/D", &v_kd);
        lv_obj_t *mc2 = metricCard(tile, 84, 99, 72, 56, T(S_HS), &v_hs);
        lv_obj_t *mc3 = metricCard(tile, 163, 99, 72, 56, T(S_WINRATE), &v_wr);
        for (lv_obj_t *mc : {mc1, mc2, mc3}) {
            lv_obj_add_flag(mc, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_bg_color(mc, COL(th.surface0), LV_STATE_PRESSED);
            lv_obj_add_event_cb(mc, onShowRrChart, LV_EVENT_CLICKED, nullptr);
        }

        lv_obj_t *s = mkCard(tile, 5, 161, 230, 98);
        lv_obj_set_style_pad_hor(s, 10, 0);
        lv_obj_set_style_pad_ver(s, 8, 0);
        lv_obj_add_flag(s, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(s, COL(th.surface0), LV_STATE_PRESSED);
        lv_obj_add_event_cb(s, onShowRrChart, LV_EVENT_CLICKED, nullptr);

        lv_obj_t *st = mkLabel(s, F12, th.subtext0, T(S_SESSION));
        lv_obj_align(st, LV_ALIGN_TOP_LEFT, 0, -2);
        v_sess = mkLabel(s, F16, th.text, "--");
        lv_obj_align(v_sess, LV_ALIGN_TOP_LEFT, 0, 18);
        v_sess_rr = mkLabel(s, F16, th.overlay0, "");
        lv_obj_align(v_sess_rr, LV_ALIGN_TOP_RIGHT, 0, 18);

        for (int i = 0; i < 5; ++i) {
            v_caps[i] = pill(s, 0, 0, 38, 22, th.surface0);
            lv_obj_align(v_caps[i], LV_ALIGN_BOTTOM_LEFT, i * 43, 0);
        }
    } else {
        lv_obj_t *c = mkCard(tile, 5, 5, 310, 72);
        lv_obj_set_style_pad_hor(c, 10, 0);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(c, COL(th.surface0), LV_STATE_PRESSED);
        lv_obj_add_event_cb(c, onRefresh, LV_EVENT_CLICKED, nullptr);

        buildBadge(c);

        v_rank = mkLabel(c, F20, th.text, "---");
        lv_obj_set_width(v_rank, 162);
        lv_label_set_long_mode(v_rank, LV_LABEL_LONG_DOT);
        lv_obj_align(v_rank, LV_ALIGN_TOP_LEFT, 58, -2);
        v_status = mkLabel(c, F12, th.overlay0, T(S_WAITING_DATA));
        lv_obj_set_width(v_status, 140);
        lv_label_set_long_mode(v_status, LV_LABEL_LONG_DOT);
        lv_obj_align(v_status, LV_ALIGN_TOP_LEFT, 58, 22);

        v_rr = mkLabel(c, F16, th.text, "-- / 100");
        lv_obj_align(v_rr, LV_ALIGN_TOP_RIGHT, 0, 0);
        v_delta = mkLabel(c, F12, th.overlay0, "");
        lv_obj_align(v_delta, LV_ALIGN_TOP_RIGHT, 0, 22);

        v_bar = mkBar(c, 232, 7, th.red, th.peach);
        lv_obj_align(v_bar, LV_ALIGN_BOTTOM_RIGHT, 0, -1);

        lv_obj_t *mc1 = metricCard(tile, 5, 83, 100, 44, "K/D", &v_kd);
        lv_obj_t *mc2 = metricCard(tile, 110, 83, 100, 44, T(S_HS), &v_hs);
        lv_obj_t *mc3 = metricCard(tile, 215, 83, 100, 44, T(S_WINRATE), &v_wr);
        for (lv_obj_t *mc : {mc1, mc2, mc3}) {
            lv_obj_add_flag(mc, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_bg_color(mc, COL(th.surface0), LV_STATE_PRESSED);
            lv_obj_add_event_cb(mc, onShowRrChart, LV_EVENT_CLICKED, nullptr);
        }

        lv_obj_t *s = mkCard(tile, 5, 133, 310, 46);
        lv_obj_set_style_pad_hor(s, 10, 0);
        lv_obj_set_style_pad_ver(s, 5, 0);
        lv_obj_add_flag(s, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(s, COL(th.surface0), LV_STATE_PRESSED);
        lv_obj_add_event_cb(s, onShowRrChart, LV_EVENT_CLICKED, nullptr);

        lv_obj_t *st = mkLabel(s, F12, th.subtext0, T(S_SESSION));
        lv_obj_align(st, LV_ALIGN_TOP_LEFT, 0, -3);
        v_sess = mkLabel(s, F16, th.text, "--");
        lv_obj_align(v_sess, LV_ALIGN_BOTTOM_LEFT, 0, 3);

        for (int i = 0; i < 5; ++i) {
            v_caps[i] = pill(s, 0, 0, 13, 22, th.surface0);
            lv_obj_align(v_caps[i], LV_ALIGN_RIGHT_MID, -(4 - i) * 18, 0);
        }
        v_sess_rr = mkLabel(s, F16, th.overlay0, "");
        lv_obj_align(v_sess_rr, LV_ALIGN_RIGHT_MID, -98, 0);
    }

    v_overlay = mkOverlay(tile, th.red, LV_SYMBOL_SETTINGS, T(S_VAL_NOT_SET), &v_overlay_ip, T(S_VAL_NOT_SET_HINT));
    lv_obj_add_flag(v_overlay, LV_OBJ_FLAG_HIDDEN);
}

void uiValTick() {
    static uint32_t lastAgo = 0;
    if (v_status && !s_valBusy && s_valHasUpdate && millisNow() - lastAgo > VAL_AGO_REFRESH_MS) {
        lastAgo = millisNow();
        updateValStatus();
    }
}

}  // namespace cyd::ui

using namespace cyd::ui;

void uiSetValorant(const ValorantData &v, bool busy, bool configured, const char *ip) {
    if (!tileBuilt(SCR_VALORANT)) return;
    const ThemePalette &th = g_ui.th;
    char buf[64];

    if (!configured) {
        (void)ip;
        lv_label_set_text(v_overlay_ip, "CYD Desktop Hub");
        lv_obj_remove_flag(v_overlay, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(v_overlay, LV_OBJ_FLAG_HIDDEN);
    }

    s_valBusy = busy;
    if (busy) {
        lv_obj_remove_flag(v_spin, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(v_status, T(S_UPDATING));
        lv_obj_set_style_text_color(v_status, COL(th.overlay0), 0);
        return;
    }
    lv_obj_add_flag(v_spin, LV_OBJ_FLAG_HIDDEN);

    s_valHasUpdate = v.updatedMs != 0 || v.error[0];
    s_valUpdatedMs = v.updatedMs;
    strlcpy(s_valError, v.error, sizeof(s_valError));
    updateValStatus();

    if (!v.valid) return;
    setBadge(v.tier);

    lv_label_set_text(v_rank, v.rank);
    lv_obj_set_style_text_color(v_rank, COL(rankColor(v.tier)), 0);
    if (v.tier < 3) {
        strlcpy(buf, "-- / 100", sizeof(buf));
        lv_obj_set_style_text_color(v_rr, COL(th.overlay0), 0);
        lv_bar_set_value(v_bar, 0, LV_ANIM_OFF);
    } else if (v.tier >= 24) {
        snprintf(buf, sizeof(buf), "%d RR", v.rr);
        lv_obj_set_style_text_color(v_rr, COL(th.text), 0);
        lv_bar_set_value(v_bar, std::clamp(v.rr, 0, 100), LV_ANIM_ON);
    } else {
        snprintf(buf, sizeof(buf), "%d / 100", v.rr);
        lv_obj_set_style_text_color(v_rr, COL(th.text), 0);
        lv_bar_set_value(v_bar, std::clamp(v.rr, 0, 100), LV_ANIM_ON);
    }
    lv_label_set_text(v_rr, buf);

    if (v.tier < 3) {
        lv_label_set_text(v_delta, "");
    } else if (v.lastChange != 0) {
        snprintf(buf, sizeof(buf), T(S_RR_LAST_FMT), v.lastChange);
        lv_label_set_text(v_delta, buf);
        lv_obj_set_style_text_color(v_delta, COL(v.lastChange > 0 ? th.green : th.red), 0);
    } else {
        lv_label_set_text(v_delta, T(S_RR_LAST_ZERO));
        lv_obj_set_style_text_color(v_delta, COL(th.overlay0), 0);
    }
    if (g_ui.portrait) {
        lv_obj_align(v_rr, LV_ALIGN_TOP_LEFT, 54, 22);
        lv_obj_align(v_delta, LV_ALIGN_TOP_RIGHT, 0, 24);
    } else {
        lv_obj_align(v_delta, LV_ALIGN_TOP_RIGHT, 0, 22);
        lv_obj_align(v_rr, LV_ALIGN_TOP_RIGHT, 0, 0);
    }

    if (v.hasMatches) {
        snprintf(buf, sizeof(buf), "%.2f", v.kd);
        setMetric(v_kd, buf, v.kd >= 1.0f ? th.green : th.red);
        snprintf(buf, sizeof(buf), "%.1f%%", v.hsPct);
        setMetric(v_hs, buf, v.hsPct >= 20.0f ? th.yellow : th.text);
        snprintf(buf, sizeof(buf), "%d%%", v.winrate);
        setMetric(v_wr, buf, v.winrate >= 50 ? th.green : th.red);
    } else {
        setMetric(v_kd, "--", th.overlay0);
        setMetric(v_hs, "--", th.overlay0);
        setMetric(v_wr, "--", th.overlay0);
    }

    if (!v.sessValid) {
        lv_obj_set_style_text_font(v_sess, F16, 0);
        lv_obj_set_style_text_color(v_sess, COL(th.text), 0);
        lv_label_set_text(v_sess, "--");
    } else if (v.sessW + v.sessL == 0) {
        lv_obj_set_style_text_font(v_sess, F14, 0);
        lv_obj_set_style_text_color(v_sess, COL(th.overlay0), 0);
        lv_label_set_text(v_sess, T(S_NO_GAMES));
    } else {
        bool bigCnt = (v.sessW >= 10 && v.sessL >= 10);
        lv_obj_set_style_text_font(v_sess, bigCnt ? F14 : F16, 0);
        lv_obj_set_style_text_color(v_sess, COL(v.sessW >= v.sessL ? th.green : th.red), 0);
        snprintf(buf, sizeof(buf), T(S_SESSION_WL_FMT), v.sessW, v.sessL);
        lv_label_set_text(v_sess, buf);
    }
    if (v.sessRRValid && (v.sessW + v.sessL) > 0) {
        bool bigRr = (v.sessRR >= 100 || v.sessRR <= -100);
        lv_obj_set_style_text_font(v_sess_rr, bigRr ? F14 : F16, 0);
        if (v.sessRR == 0) snprintf(buf, sizeof(buf), "0 RR");
        else snprintf(buf, sizeof(buf), "%+d RR", v.sessRR);
        lv_label_set_text(v_sess_rr, buf);
        uint32_t rc = v.sessRR > 0 ? th.green : v.sessRR < 0 ? th.red : th.subtext0;
        lv_obj_set_style_text_color(v_sess_rr, COL(rc), 0);
    } else {
        lv_label_set_text(v_sess_rr, "");
    }
    if (g_ui.portrait) lv_obj_align(v_sess_rr, LV_ALIGN_TOP_RIGHT, 0, 18);
    else lv_obj_align(v_sess_rr, LV_ALIGN_RIGHT_MID, -98, 0);

    for (int i = 0; i < 5; ++i) {
        uint32_t col = th.surface0;
        if (v.last5[i] == 1) col = th.green;
        else if (v.last5[i] == 0) col = th.red;
        else if (v.last5[i] == 2) col = th.overlay0;
        lv_obj_set_style_bg_color(v_caps[i], COL(col), 0);
    }
}
