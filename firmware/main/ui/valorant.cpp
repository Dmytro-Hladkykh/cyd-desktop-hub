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

struct Widgets {
    lv_obj_t *rank, *status, *rr, *delta;
    lv_obj_t *bar, *spin;
    lv_obj_t *badge, *badge_img;
    lv_obj_t *kd, *hs, *wr, *sess, *sess_rr;
    lv_obj_t *caps[5], *cap_lbl[5], *overlay, *overlay_ip;
} S;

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
    if (!S.status) return;
    const ThemePalette &th = g_ui.th;
    if (s_valError[0]) {
        lv_label_set_text(S.status, i18nError(s_valError));
        lv_obj_set_style_text_color(S.status, COL(th.red), 0);
    } else if (s_valUpdatedMs) {
        uint32_t mins = (millisNow() - s_valUpdatedMs) / 60000;
        if (mins == 0) lv_label_set_text(S.status, T(S_JUST_NOW));
        else lv_label_set_text_fmt(S.status, T(S_MIN_AGO_FMT), (unsigned long)mins);
        lv_obj_set_style_text_color(S.status, COL(th.overlay0), 0);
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
        s_lastManualValRefresh = nonZero(now);
        started = true;
    }
    stateUnlock();
    if (started) {
        webNotifyCmd();
        s_valBusy = true;
        if (S.spin) lv_obj_remove_flag(S.spin, LV_OBJ_FLAG_HIDDEN);
    }
}

void onShowRrChart(lv_event_t *) {
    ValorantData v;
    stateLock();
    v = g_state.val;
    stateUnlock();

    const ThemePalette &th = g_ui.th;
    char deltaBuf[24] = "";
    uint32_t col = v.act_delta > 0 ? th.green : v.act_delta < 0 ? th.red : th.subtext0;
    if (v.rr_hist_count > 0) {
        if (v.act_delta == 0) snprintf(deltaBuf, sizeof(deltaBuf), "0 RR");
        else snprintf(deltaBuf, sizeof(deltaBuf), "%+d RR", (int)v.act_delta);
    }
    lv_obj_t *box = openChartModal(th.red, T(S_CHART_RR_TITLE), deltaBuf, col);

    if (v.rr_hist_count < 2) {
        mkChartNote(box, T(S_CHART_RR_EMPTY));
        return;
    }

    int base = v.rr_hist[0];
    int rel[RR_HIST_LEN];
    int lo = 0, hi = 0;
    for (int i = 0; i < v.rr_hist_count; ++i) {
        rel[i] = v.rr_hist[i] - base;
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
    lv_obj_t *ch = createStyledChart(box, chX, chY, chW, chH, v.rr_hist_count, yMin, yMax, 4);
    lv_chart_series_t *ser = lv_chart_add_series(ch, COL(col), LV_CHART_AXIS_PRIMARY_Y);
    for (int i = 0; i < v.rr_hist_count; ++i) {
        lv_chart_set_value_by_id(ch, ser, (uint32_t)i, (int32_t)rel[i]);
    }
    lv_chart_refresh(ch);

    char yt[12], ym[12], yb[12], xm[12], xr[12];
    fmtSigned(yt, sizeof(yt), yMax);
    fmtSigned(ym, sizeof(ym), yMid);
    fmtSigned(yb, sizeof(yb), yMin);
    snprintf(xm, sizeof(xm), "#%d", (v.rr_hist_count + 1) / 2);
    snprintf(xr, sizeof(xr), "#%d", (int)v.rr_hist_count);
    addChartAxes(box, chX, chY, chW, chH, yt, ym, yb, "#1", v.rr_hist_count >= 4 ? xm : "", xr);

    char sub[32];
    snprintf(sub, sizeof(sub), T(S_CHART_RR_SUB_FMT), (int)v.rr_hist_count);
    lv_obj_t *sl = mkLabel(box, F12, th.subtext0, sub);
    lv_obj_align(sl, LV_ALIGN_BOTTOM_LEFT, 0, 2);
}

/// Rank icon with the refresh spinner around it. Unranked has no icon and gets an empty ring.
void buildBadge(lv_obj_t *card) {
    const ThemePalette &th = g_ui.th;
    lv_obj_t *wrap = mkBox(card);
    lv_obj_set_size(wrap, 54, 54);
    lv_obj_align(wrap, pl(LV_ALIGN_TOP_LEFT, LV_ALIGN_LEFT_MID), -4, pl(-2, 0));

    S.badge = circle(wrap, 0, 0, 44, th.surface0);
    lv_obj_center(S.badge);
    lv_obj_set_style_bg_color(S.badge, lv_color_mix(COL(th.subtext0), COL(th.base), 70), 0);
    lv_obj_set_style_bg_grad_color(S.badge, COL(th.mantle), 0);
    lv_obj_set_style_bg_grad_dir(S.badge, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_border_width(S.badge, 2, 0);
    lv_obj_set_style_border_color(S.badge, COL(th.subtext0), 0);
    lv_obj_set_style_outline_width(S.badge, 2, 0);
    lv_obj_set_style_outline_pad(S.badge, 2, 0);
    lv_obj_set_style_outline_opa(S.badge, LV_OPA_30, 0);
    lv_obj_set_style_outline_color(S.badge, COL(th.subtext0), 0);
    lv_obj_center(mkLabel(S.badge, F14, th.subtext0, "--"));

    S.badge_img = lv_image_create(wrap);
    lv_obj_set_size(S.badge_img, ICON_BIG, ICON_BIG);
    lv_obj_center(S.badge_img);
    lv_obj_add_flag(S.badge_img, LV_OBJ_FLAG_HIDDEN);

    S.spin = lv_spinner_create(wrap);
    lv_spinner_set_anim_params(S.spin, 900, 70);
    lv_obj_set_size(S.spin, 54, 54);
    lv_obj_center(S.spin);
    lv_obj_set_style_arc_width(S.spin, 3, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(S.spin, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_width(S.spin, 3, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(S.spin, COL(th.red), LV_PART_INDICATOR);
    lv_obj_remove_flag(S.spin, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(S.spin, LV_OBJ_FLAG_HIDDEN);
}

void setBadge(int tier) {
    const lv_image_dsc_t *img = builtinRankIcon(tier, ICON_BIG);
    if (img) lv_image_set_src(S.badge_img, img);
    lv_obj_update_flag(S.badge_img, LV_OBJ_FLAG_HIDDEN, !img);
    lv_obj_update_flag(S.badge, LV_OBJ_FLAG_HIDDEN, img);
}

/// The RR line moves with its text width, so it is placed again after every update.
void alignRr() {
    lv_obj_align(S.rr, pl(LV_ALIGN_TOP_LEFT, LV_ALIGN_TOP_RIGHT), pl(54, 0), pl(22, 0));
    lv_obj_align(S.delta, LV_ALIGN_TOP_RIGHT, 0, pl(24, 22));
}

void alignSessRr() { lv_obj_align(S.sess_rr, pl(LV_ALIGN_TOP_RIGHT, LV_ALIGN_RIGHT_MID), pl(0, -98), pl(18, 0)); }

}  // namespace

void uiValReset() {
    S = Widgets{};
}

void uiValBuild(lv_obj_t *tile) {
    const ThemePalette &th = g_ui.th;
    lv_obj_t *c = mkCard(tile, 5, 5, pl(230, 310), pl(88, 72));
    lv_obj_set_style_pad_hor(c, 10, 0);
    onTap(c, onRefresh);
    buildBadge(c);

    const int textX = pl(54, 58);
    S.rank = mkLabel(c, F20, th.text, "---");
    lv_obj_set_width(S.rank, pl(154, 162));
    lv_label_set_long_mode(S.rank, LV_LABEL_LONG_DOT);
    lv_obj_align(S.rank, LV_ALIGN_TOP_LEFT, textX, -2);
    S.status = mkLabel(c, F12, th.overlay0, T(S_WAITING_DATA));
    lv_obj_set_width(S.status, pl(154, 140));
    lv_label_set_long_mode(S.status, LV_LABEL_LONG_DOT);
    lv_obj_align(S.status, LV_ALIGN_TOP_LEFT, textX, pl(41, 22));
    S.rr = mkLabel(c, pl(F14, F16), th.text, "-- / 100");
    S.delta = mkLabel(c, F12, th.overlay0, "");
    alignRr();
    S.bar = mkBar(c, pl(208, 230), 7, th.red, th.peach);
    lv_obj_align(S.bar, pl(LV_ALIGN_BOTTOM_MID, LV_ALIGN_BOTTOM_RIGHT), 0, pl(0, -1));

    const struct { const char *title; lv_obj_t **value; } metrics[3] = {{"K/D", &S.kd}, {T(S_HS), &S.hs}, {T(S_WINRATE), &S.wr}};
    for (int i = 0; i < 3; ++i) {
        onTap(metricCard(tile, 5 + i * pl(79, 105), pl(99, 83), pl(72, 100), pl(56, 44), metrics[i].title, metrics[i].value),
              onShowRrChart);
    }

    lv_obj_t *s = mkCard(tile, 5, pl(161, 133), pl(230, 310), pl(98, 46));
    lv_obj_set_style_pad_hor(s, 10, 0);
    lv_obj_set_style_pad_ver(s, pl(8, 5), 0);
    onTap(s, onShowRrChart);
    lv_obj_align(mkLabel(s, F12, th.subtext0, T(S_SESSION)), LV_ALIGN_TOP_LEFT, 0, pl(-2, -3));
    S.sess = mkLabel(s, F16, th.text, "--");
    lv_obj_align(S.sess, pl(LV_ALIGN_TOP_LEFT, LV_ALIGN_BOTTOM_LEFT), 0, pl(18, 3));
    S.sess_rr = mkLabel(s, F16, th.overlay0, "");
    alignSessRr();
    for (int i = 0; i < 5; ++i) {
        S.caps[i] = pill(s, 0, 0, pl(37, 13), 22, th.surface0);
        lv_obj_align(S.caps[i], pl(LV_ALIGN_BOTTOM_LEFT, LV_ALIGN_RIGHT_MID), pl(i * 42 + 1, (i - 4) * 18), 0);
        if (g_ui.portrait) {
            S.cap_lbl[i] = mkLabel(S.caps[i], F12, th.crust, "");
            lv_obj_center(S.cap_lbl[i]);
        }
    }

    S.overlay = mkOverlay(tile, th.red, LV_SYMBOL_SETTINGS, T(S_VAL_NOT_SET), &S.overlay_ip, T(S_VAL_NOT_SET_HINT));
    lv_obj_add_flag(S.overlay, LV_OBJ_FLAG_HIDDEN);
}

void uiValTick() {
    static uint32_t lastAgo = 0;
    if (S.status && !s_valBusy && s_valHasUpdate && millisNow() - lastAgo > VAL_AGO_REFRESH_MS) {
        lastAgo = millisNow();
        updateValStatus();
    }
}

}  // namespace cyd::ui

using namespace cyd::ui;

void uiSetValorant(const ValorantData &v, bool busy, bool configured) {
    if (!tileBuilt(SCR_VALORANT)) return;
    const ThemePalette &th = g_ui.th;
    char buf[64];

    if (!configured) {
        lv_label_set_text(S.overlay_ip, "CYD Desktop Hub");
        lv_obj_remove_flag(S.overlay, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(S.overlay, LV_OBJ_FLAG_HIDDEN);
    }

    s_valBusy = busy;
    if (busy) {
        lv_obj_remove_flag(S.spin, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(S.status, T(S_UPDATING));
        lv_obj_set_style_text_color(S.status, COL(th.overlay0), 0);
        return;
    }
    lv_obj_add_flag(S.spin, LV_OBJ_FLAG_HIDDEN);

    s_valHasUpdate = v.updatedMs != 0 || v.error[0];
    s_valUpdatedMs = v.updatedMs;
    strlcpy(s_valError, v.error, sizeof(s_valError));
    updateValStatus();

    if (!v.valid) return;
    setBadge(v.tier);

    uint32_t rCol = (v.tier >= 3) ? rankColor(v.tier) : th.red;
    lv_obj_set_style_bg_color(S.bar, COL(rCol), LV_PART_INDICATOR);
    lv_obj_set_style_bg_grad_color(S.bar, lv_color_mix(COL(0xFFFFFF), COL(rCol), 45), LV_PART_INDICATOR);
    lv_label_set_text(S.rank, v.rank);
    lv_obj_set_style_text_color(S.rank, COL(rankColor(v.tier)), 0);
    if (v.tier < 3) {
        strlcpy(buf, "-- / 100", sizeof(buf));
        lv_obj_set_style_text_color(S.rr, COL(th.overlay0), 0);
        lv_bar_set_value(S.bar, 0, LV_ANIM_OFF);
    } else if (v.tier >= 24) {
        snprintf(buf, sizeof(buf), "%d RR", v.rr);
        lv_obj_set_style_text_color(S.rr, COL(th.text), 0);
        lv_bar_set_value(S.bar, std::min<int>(v.rr, 100), LV_ANIM_ON);
    } else {
        snprintf(buf, sizeof(buf), "%d / 100", v.rr);
        lv_obj_set_style_text_color(S.rr, COL(th.text), 0);
        lv_bar_set_value(S.bar, std::min<int>(v.rr, 100), LV_ANIM_ON);
    }
    lv_label_set_text(S.rr, buf);

    if (v.tier < 3) {
        lv_label_set_text(S.delta, "");
    } else if (v.last_change != 0) {
        snprintf(buf, sizeof(buf), T(S_RR_LAST_FMT), v.last_change);
        lv_label_set_text(S.delta, buf);
        lv_obj_set_style_text_color(S.delta, COL(v.last_change > 0 ? th.green : th.red), 0);
    } else {
        lv_label_set_text(S.delta, T(S_RR_LAST_ZERO));
        lv_obj_set_style_text_color(S.delta, COL(th.overlay0), 0);
    }
    alignRr();

    if (v.has_matches) {
        snprintf(buf, sizeof(buf), "%.2f", v.kd);
        setMetric(S.kd, buf, v.kd >= 1.0f ? th.green : th.red);
        snprintf(buf, sizeof(buf), "%.1f%%", v.hs);
        setMetric(S.hs, buf, v.hs >= 20.0f ? th.yellow : th.text);
        snprintf(buf, sizeof(buf), "%d%%", v.winrate);
        setMetric(S.wr, buf, v.winrate >= 50 ? th.green : th.red);
    } else {
        setMetric(S.kd, "--", th.overlay0);
        setMetric(S.hs, "--", th.overlay0);
        setMetric(S.wr, "--", th.overlay0);
    }

    if (!v.sess_valid) {
        lv_obj_set_style_text_font(S.sess, F16, 0);
        lv_obj_set_style_text_color(S.sess, COL(th.text), 0);
        lv_label_set_text(S.sess, "--");
    } else if (v.sess_w + v.sess_l == 0) {
        lv_obj_set_style_text_font(S.sess, F14, 0);
        lv_obj_set_style_text_color(S.sess, COL(th.overlay0), 0);
        lv_label_set_text(S.sess, T(S_NO_GAMES));
    } else {
        bool bigCnt = (v.sess_w >= 10 && v.sess_l >= 10);
        lv_obj_set_style_text_font(S.sess, bigCnt ? F14 : F16, 0);
        lv_obj_set_style_text_color(S.sess, COL(v.sess_w >= v.sess_l ? th.green : th.red), 0);
        snprintf(buf, sizeof(buf), T(S_SESSION_WL_FMT), v.sess_w, v.sess_l);
        lv_label_set_text(S.sess, buf);
    }
    if (v.sess_rr_valid && (v.sess_w + v.sess_l) > 0) {
        bool bigRr = (v.sess_rr >= 100 || v.sess_rr <= -100);
        lv_obj_set_style_text_font(S.sess_rr, bigRr ? F14 : F16, 0);
        if (v.sess_rr == 0) snprintf(buf, sizeof(buf), "0 RR");
        else snprintf(buf, sizeof(buf), "%+d RR", v.sess_rr);
        lv_label_set_text(S.sess_rr, buf);
        uint32_t rc = v.sess_rr > 0 ? th.green : v.sess_rr < 0 ? th.red : th.subtext0;
        lv_obj_set_style_text_color(S.sess_rr, COL(rc), 0);
    } else {
        lv_label_set_text(S.sess_rr, "");
    }
    alignSessRr();

    for (int i = 0; i < 5; ++i) {
        uint32_t col = th.surface0;
        const char *sym = "";
        if (v.last5[i] == 1) { col = th.green; sym = T(S_WIN_SHORT); }
        else if (v.last5[i] == 0) { col = th.red; sym = T(S_LOSS_SHORT); }
        else if (v.last5[i] == 2) { col = th.overlay0; sym = "-"; }
        lv_obj_set_style_bg_color(S.caps[i], COL(col), 0);
        if (S.cap_lbl[i]) lv_label_set_text(S.cap_lbl[i], sym);
    }
}
