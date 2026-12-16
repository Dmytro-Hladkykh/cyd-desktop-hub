#include "ui_internal.h"

namespace cyd::ui {

namespace {

struct Gauge { lv_obj_t *card, *arc, *pct, *title, *big, *sub; uint32_t accent; };
Gauge g_cpu{}, g_gpu{}, g_ram{};
struct Widgets {
    lv_obj_t *down, *up, *link;
    lv_obj_t *overlay, *overlay_ip;
} S;

void arcAnimCb(void *obj, int32_t v) { lv_arc_set_value((lv_obj_t *)obj, v); }

void arcAnimateTo(lv_obj_t *arc, int target) {
    if (!arc) return;
    target = std::clamp(target, 0, 100);
    int cur = lv_arc_get_value(arc);
    if (cur == target) return;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, arc);
    lv_anim_set_exec_cb(&a, arcAnimCb);
    lv_anim_set_values(&a, cur, target);
    lv_anim_set_duration(&a, ARC_ANIM_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

void fmtSecAgo(char *buf, size_t n, int sec) {
    if (sec >= 60 && sec % 60 == 0) snprintf(buf, n, T(S_CHART_MIN_FMT), sec / 60);
    else snprintf(buf, n, T(S_CHART_SEC_FMT), sec);
}

void onShowTempChart(lv_event_t *) {
    TempHistory th;
    stateLock();
    th = g_state.tempHist;
    stateUnlock();

    const ThemePalette &thPal = g_ui.th;
    int n = th.count;
    int lastCpu = 0, lastGpu = 0, maxCpu = 0, maxGpu = 0;
    if (n > 0) {
        int lastIdx = (th.head + TEMP_HIST_LEN - 1) % TEMP_HIST_LEN;
        lastCpu = th.cpu[lastIdx];
        lastGpu = th.gpu[lastIdx];
    }
    char cStr[12], gStr[12], cLeg[20], gLeg[20];
    if (lastCpu > 0) snprintf(cStr, sizeof(cStr), "%d\xC2\xB0", lastCpu);
    else strlcpy(cStr, "--", sizeof(cStr));
    if (lastGpu > 0) snprintf(gStr, sizeof(gStr), "%d\xC2\xB0", lastGpu);
    else strlcpy(gStr, "--", sizeof(gStr));
    const char *tempTitle = g_ui.portrait ? T(S_TEMP) : T(S_CHART_TEMP_TITLE);
    lv_obj_t *box = openChartModal(thPal.sky, tempTitle, "", thPal.sky);
    if (n > 0) {
        lv_obj_t *row = mkBox(box);
        lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(row, 8, 0);
        lv_obj_align(row, LV_ALIGN_TOP_RIGHT, 0, -2);
        snprintf(cLeg, sizeof(cLeg), "CPU %s", cStr);
        snprintf(gLeg, sizeof(gLeg), "GPU %s", gStr);
        mkLabel(row, g_ui.portrait ? F12 : F14, thPal.sky, cLeg);
        mkLabel(row, g_ui.portrait ? F12 : F14, thPal.mauve, gLeg);
    }

    if (n < 2) {
        mkChartNote(box, T(S_CHART_TEMP_EMPTY));
        return;
    }

    int lo = 100, hi = 40;
    for (int i = 0; i < n; ++i) {
        int idx = (th.head + TEMP_HIST_LEN - n + i) % TEMP_HIST_LEN;
        if (th.cpu[idx] > 0) {
            lo = std::min(lo, (int)th.cpu[idx]);
            hi = std::max(hi, (int)th.cpu[idx]);
            maxCpu = std::max(maxCpu, (int)th.cpu[idx]);
        }
        if (th.gpu[idx] > 0) {
            lo = std::min(lo, (int)th.gpu[idx]);
            hi = std::max(hi, (int)th.gpu[idx]);
            maxGpu = std::max(maxGpu, (int)th.gpu[idx]);
        }
    }
    if (lo > hi) { lo = 30; hi = 90; }
    int yMin = std::max(20, (lo / 10) * 10 - 10);
    int yMax = std::min(120, ((hi + 9) / 10) * 10 + 10);
    if (yMax - yMin < 20) yMax = std::min(120, yMin + 20);
    if (((yMax - yMin) / 10) % 2 != 0 && yMax <= 110) yMax += 10;
    int yMid = (yMin + yMax) / 2;

    int inW = g_ui.scrW - 38;
    int inH = g_ui.scrH - 46;
    int chX = 36, chY = 22, chW = inW - chX, chH = inH - 54;

    lv_obj_t *ch = createStyledChart(box, chX, chY, chW, chH, n, yMin, yMax, 0);
    lv_chart_series_t *sCpu = lv_chart_add_series(ch, COL(thPal.sky), LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_series_t *sGpu = lv_chart_add_series(ch, COL(thPal.mauve), LV_CHART_AXIS_PRIMARY_Y);
    for (int i = 0; i < n; ++i) {
        int idx = (th.head + TEMP_HIST_LEN - n + i) % TEMP_HIST_LEN;
        lv_chart_set_value_by_id(ch, sCpu, (uint32_t)i,
                                 th.cpu[idx] > 0 ? (int32_t)th.cpu[idx] : LV_CHART_POINT_NONE);
        lv_chart_set_value_by_id(ch, sGpu, (uint32_t)i,
                                 th.gpu[idx] > 0 ? (int32_t)th.gpu[idx] : LV_CHART_POINT_NONE);
    }
    lv_chart_refresh(ch);

    char yt[16], ym[16], yb[16], xl[16], xm[16];
    snprintf(yt, sizeof(yt), "%d\xC2\xB0", yMax);
    snprintf(ym, sizeof(ym), "%d\xC2\xB0", yMid);
    snprintf(yb, sizeof(yb), "%d\xC2\xB0", yMin);
    int spanSec = std::max(3, (n - 1) * (int)(TEMP_HIST_INTERVAL_MS / 1000));
    fmtSecAgo(xl, sizeof(xl), spanSec);
    fmtSecAgo(xm, sizeof(xm), spanSec / 2);
    addChartAxes(box, chX, chY, chW, chH, yt, ym, yb, xl, xm, T(S_CHART_NOW));

    char sub[40], mcStr[16], mgStr[16];
    if (maxCpu > 0) snprintf(mcStr, sizeof(mcStr), "%d\xC2\xB0", maxCpu);
    else strlcpy(mcStr, "--", sizeof(mcStr));
    if (maxGpu > 0) snprintf(mgStr, sizeof(mgStr), "%d\xC2\xB0", maxGpu);
    else strlcpy(mgStr, "--", sizeof(mgStr));
    snprintf(sub, sizeof(sub), T(S_CHART_MAX_FMT), mcStr, mgStr);
    lv_obj_t *sl = mkLabel(box, F12, thPal.subtext0, sub);
    lv_obj_align(sl, LV_ALIGN_BOTTOM_LEFT, 0, 2);
}

void buildGauge(lv_obj_t *tile, int x, int y, int w, int h, uint32_t accent, const char *title, Gauge &g) {
    const ThemePalette &th = g_ui.th;
    lv_obj_t *c = mkCard(tile, x, y, w, h);
    g.card = c;
    g.accent = accent;
    g.arc = lv_arc_create(c);
    int arcSz = g_ui.portrait ? 56 : 64;
    int arcW = g_ui.portrait ? 6 : 7;
    lv_obj_set_size(g.arc, arcSz, arcSz);
    lv_arc_set_rotation(g.arc, 135);
    lv_arc_set_bg_angles(g.arc, 0, 270);
    lv_arc_set_range(g.arc, 0, 100);
    lv_arc_set_value(g.arc, 0);
    lv_obj_remove_style(g.arc, nullptr, LV_PART_KNOB);
    lv_obj_remove_flag(g.arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(g.arc, arcW, LV_PART_MAIN);
    lv_obj_set_style_arc_color(g.arc, COL(th.surface0), LV_PART_MAIN);
    lv_obj_set_style_arc_width(g.arc, arcW, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(g.arc, COL(accent), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(g.arc, true, LV_PART_INDICATOR);
    lv_obj_set_style_pad_all(g.arc, 0, 0);

    g.pct = mkLabel(g.arc, F14, th.text, "--");
    lv_obj_center(g.pct);

    if (g_ui.portrait) {
        g.title = mkLabel(c, F14, accent, title);
        lv_obj_align(g.title, LV_ALIGN_TOP_MID, 0, -2);
        lv_obj_align(g.arc, LV_ALIGN_TOP_MID, 0, 17);
        g.big = mkLabel(c, F16, th.text, "--");
        lv_obj_align(g.big, LV_ALIGN_TOP_MID, 0, 76);
        g.sub = mkLabel(c, F12, th.subtext0, "");
        lv_obj_align(g.sub, LV_ALIGN_BOTTOM_MID, 0, 2);
    } else {
        lv_obj_align(g.arc, LV_ALIGN_LEFT_MID, -2, 0);
        g.title = mkLabel(c, F14, accent, title);
        lv_obj_align(g.title, LV_ALIGN_TOP_LEFT, 70, -2);
        g.big = mkLabel(c, F20, th.text, "--");
        lv_obj_align(g.big, LV_ALIGN_LEFT_MID, 70, 4);
        g.sub = mkLabel(c, F12, th.subtext0, "");
        lv_obj_align(g.sub, LV_ALIGN_BOTTOM_LEFT, 70, 2);
    }
}

void setGaugeTemp(Gauge &g, float load, float temp, bool approx = false) {
    const ThemePalette &th = g_ui.th;
    char buf[16];
    if (load < 0) {
        lv_label_set_text(g.pct, "N/A");
        arcAnimateTo(g.arc, 0);
        lv_obj_set_style_arc_color(g.arc, COL(g.accent), LV_PART_INDICATOR);
    } else {
        snprintf(buf, sizeof(buf), "%d%%", (int)std::lroundf(load));
        lv_label_set_text(g.pct, buf);
        arcAnimateTo(g.arc, (int)std::lroundf(load));
        lv_obj_set_style_arc_color(g.arc, COL(load >= 90.0f ? th.red : g.accent), LV_PART_INDICATOR);
    }
    if (temp > 0) {
        snprintf(buf, sizeof(buf), approx ? "~%d\xC2\xB0" "C" : "%d\xC2\xB0" "C", (int)std::lroundf(temp));
        if (!g_ui.portrait) {
            lv_obj_set_style_text_font(g.big, strlen(buf) >= 5 ? F16 : F20, 0);
        }
        lv_label_set_text(g.big, buf);
        uint32_t c = temp >= TEMP_HOT_C ? th.red : temp >= TEMP_WARN_C ? th.peach : th.text;
        lv_obj_set_style_text_color(g.big, COL(c), 0);
    } else {
        if (!g_ui.portrait) {
            lv_obj_set_style_text_font(g.big, F20, 0);
        }
        lv_label_set_text(g.big, "--\xC2\xB0" "C");
        lv_obj_set_style_text_color(g.big, COL(th.overlay0), 0);
    }
}

void fmtRate(char *buf, size_t n, const char *sym, float kbs) {
    if (kbs < 0) snprintf(buf, n, "%s  --", sym);
    else if (kbs >= 1024.0f) snprintf(buf, n, "%s  %.1f %s", sym, kbs / 1024.0f, T(S_MBS));
    else snprintf(buf, n, "%s  %.0f %s", sym, kbs, T(S_KBS));
}

}  // namespace

void uiPcReset() {
    g_cpu = g_gpu = g_ram = Gauge{};
    S = Widgets{};
}

void uiPcBuild(lv_obj_t *tile) {
    const ThemePalette &th = g_ui.th;
    if (g_ui.portrait) {
        buildGauge(tile, 5, 5, 112, 124, th.sky, "CPU", g_cpu);
        buildGauge(tile, 123, 5, 112, 124, th.mauve, "GPU", g_gpu);
        buildGauge(tile, 5, 135, 112, 124, th.peach, "RAM", g_ram);
    } else {
        buildGauge(tile, 5, 5, 152, 84, th.sky, "CPU", g_cpu);
        buildGauge(tile, 163, 5, 152, 84, th.mauve, "GPU", g_gpu);
        buildGauge(tile, 5, 95, 152, 84, th.peach, "RAM", g_ram);
    }
    for (lv_obj_t *gc : {g_cpu.card, g_gpu.card}) onTap(gc, onShowTempChart);
    lv_label_set_text(g_cpu.sub, T(S_TEMP));
    lv_label_set_text(g_gpu.sub, T(S_TEMP));
    lv_label_set_text(g_ram.sub, T(S_GB_USED));

    lv_obj_t *n = mkCard(tile, g_ui.portrait ? 123 : 163, g_ui.portrait ? 135 : 95,
                         g_ui.portrait ? 112 : 152, g_ui.portrait ? 124 : 84);
    lv_obj_t *t = mkLabel(n, F14, th.green, T(S_NETWORK));
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, -2);
    S.down = mkLabel(n, F14, th.sky, LV_SYMBOL_DOWNLOAD "  --");
    lv_obj_align(S.down, LV_ALIGN_TOP_LEFT, 0, g_ui.portrait ? 26 : 20);
    S.up = mkLabel(n, F14, th.mauve, LV_SYMBOL_UPLOAD "  --");
    lv_obj_align(S.up, LV_ALIGN_TOP_LEFT, 0, g_ui.portrait ? 50 : 38);
    S.link = mkLabel(n, F12, th.green, "");
    lv_obj_set_width(S.link, g_ui.portrait ? 96 : 136);
    lv_label_set_long_mode(S.link, LV_LABEL_LONG_DOT);
    lv_obj_align(S.link, LV_ALIGN_BOTTOM_LEFT, 0, 2);

    S.overlay = mkOverlay(tile, th.mauve, LV_SYMBOL_WIFI, T(S_PC_OFFLINE), &S.overlay_ip, T(S_PC_OFFLINE_HINT));
    if (g_ui.pcOnline) {
        lv_obj_add_flag(S.overlay, LV_OBJ_FLAG_HIDDEN);
    } else if (g_ui.offlineUrl[0]) {
        lv_label_set_text(S.overlay_ip, g_ui.offlineUrl);
    }
}

}  // namespace cyd::ui

using namespace cyd::ui;

void uiSetPc(const PcData &p, bool online, const char *ip) {
    char buf[48];
    g_ui.pcOnline = online;
    if (!online) {
        snprintf(buf, sizeof(buf), T(S_OPEN_URL_FMT), ip);
        strlcpy(g_ui.offlineUrl, buf, sizeof(g_ui.offlineUrl));
        uiMediaSetOverlayIp(buf);
        uiDeckSetOverlay(true, buf);
        if (!tileBuilt(SCR_PC)) return;
        lv_label_set_text(S.overlay_ip, buf);
        lv_obj_remove_flag(S.overlay, LV_OBJ_FLAG_HIDDEN);
        arcAnimateTo(g_cpu.arc, 0);
        arcAnimateTo(g_gpu.arc, 0);
        arcAnimateTo(g_ram.arc, 0);
        return;
    }
    uiDeckSetOverlay(false, "");
    if (!tileBuilt(SCR_PC)) return;
    lv_obj_add_flag(S.overlay, LV_OBJ_FLAG_HIDDEN);

    setGaugeTemp(g_cpu, p.cpu, p.cpuT, p.cpuTApprox);
    setGaugeTemp(g_gpu, p.gpu, p.gpuT);

    snprintf(buf, sizeof(buf), "%d%%", (int)std::lroundf(p.ram));
    lv_label_set_text(g_ram.pct, buf);
    arcAnimateTo(g_ram.arc, (int)std::lroundf(p.ram));
    lv_obj_set_style_arc_color(g_ram.arc, COL(p.ram >= 90.0f ? g_ui.th.red : g_ram.accent), LV_PART_INDICATOR);

    const char *slash = strchr(p.ramGb, '/');
    if (slash) {
        int n = std::min((int)(slash - p.ramGb), 10);
        char used[12];
        memcpy(used, p.ramGb, (size_t)n);
        used[n] = '\0';
        lv_label_set_text(g_ram.big, used);
        snprintf(buf, sizeof(buf), T(S_GB_OF_FMT), slash + 1);
        lv_label_set_text(g_ram.sub, buf);
    } else {
        lv_label_set_text(g_ram.big, p.ramGb[0] ? p.ramGb : "--");
        lv_label_set_text(g_ram.sub, T(S_GB_USED));
    }

    fmtRate(buf, sizeof(buf), LV_SYMBOL_DOWNLOAD, p.netDown);
    lv_label_set_text(S.down, buf);
    fmtRate(buf, sizeof(buf), LV_SYMBOL_UPLOAD, p.netUp);
    lv_label_set_text(S.up, buf);
    lv_label_set_text(S.link, T(S_LIVE_WIFI));
}
