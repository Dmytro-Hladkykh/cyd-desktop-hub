#include "ui_internal.h"

namespace cyd::ui {

namespace {

constexpr uint32_t STALE_MS = 3UL * 60UL * 1000UL;
constexpr int REMAIN_MAX_MIN = 99 * 60;  // the station reports a huge number when it cannot tell

struct Widgets {
    lv_obj_t *arc, *soc, *state, *time;
    lv_obj_t *in, *out, *ac, *dc, *pv, *temp;
    lv_obj_t *overlay;
} S;
EcoData s_eco{};
uint32_t s_nextTickMs = 0;

lv_obj_t *wattCard(lv_obj_t *tile, int x, int y, int w, int h, uint32_t col, const char *icon, const char *title) {
    lv_obj_t *c = mkCard(tile, x, y, w, h);
    char buf[40];
    snprintf(buf, sizeof(buf), "%s  %s", icon, title);
    lv_obj_align(mkLabel(c, F12, col, buf), pl(LV_ALIGN_TOP_LEFT, LV_ALIGN_LEFT_MID), 0, pl(-2, 0));
    lv_obj_t *v = mkLabel(c, F20, g_ui.th.text, "--");
    lv_obj_align(v, pl(LV_ALIGN_BOTTOM_LEFT, LV_ALIGN_RIGHT_MID), 0, pl(3, 0));
    return v;
}

lv_obj_t *centered(lv_obj_t *card, const lv_font_t *font, uint32_t col, int y) {
    lv_obj_t *l = mkLabel(card, font, col, "");
    lv_obj_set_width(l, pl(96, 122));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_align(l, pl(LV_ALIGN_RIGHT_MID, LV_ALIGN_TOP_MID), 0, y);
    return l;
}

void apply() {
    if (!S.arc) return;
    const ThemePalette &th = g_ui.th;
    const auto &d = s_eco.d;

    del(S.overlay);
    if (!s_eco.configured || !d.valid) {
        lv_obj_t *mid;
        const char *hint = !s_eco.configured ? T(S_ECO_NOT_SET_HINT) : d.error[0] ? i18nError(d.error) : "";
        S.overlay = mkOverlay(lv_obj_get_parent(lv_obj_get_parent(S.arc)), th.sky, LV_SYMBOL_CHARGE,
                              T(s_eco.configured ? S_ECO_WAITING : S_ECO_NOT_SET), &mid, hint);
        return;
    }

    const uint32_t ageMs = millisNow() - s_eco.updatedMs;
    const bool stale = !d.online || ageMs >= STALE_MS;
    // Running from the wall counts as charging: the battery is not being used.
    const bool charging = d.in_w && d.in_w >= d.out_w;
    const bool full = charging && d.soc >= 100;
    uint32_t level = d.soc <= 15 ? th.red : d.soc <= 35 ? th.yellow : th.green;
    if (stale) level = th.overlay0;

    char buf[48];
    lv_arc_set_value(S.arc, d.soc);
    lv_obj_set_style_arc_color(S.arc, COL(level), LV_PART_INDICATOR);
    snprintf(buf, sizeof(buf), "%u%%", d.soc);
    lv_label_set_text(S.soc, buf);
    lv_obj_set_style_text_color(S.soc, COL(stale ? th.subtext0 : th.text), 0);

    if (!d.online) {
        lv_label_set_text(S.state, T(S_ECO_OFFLINE));
        lv_obj_set_style_text_color(S.state, COL(th.red), 0);
    } else {
        lv_label_set_text(S.state, T(full ? S_ECO_FULL : charging ? S_ECO_CHARGING : d.out_w ? S_ECO_DISCHARGING : S_ECO_IDLE));
        lv_obj_set_style_text_color(S.state, COL(charging ? th.green : th.subtext0), 0);
    }

    // Old numbers say how old they are instead of promising a time left.
    int mins = std::abs((int)d.remain);
    buf[0] = '\0';
    if (stale && ageMs >= 60000UL) snprintf(buf, sizeof(buf), T(S_MIN_AGO_FMT), (unsigned long)(ageMs / 60000UL));
    else if (!stale && !full && (d.in_w || d.out_w) && mins > 0 && mins < REMAIN_MAX_MIN) {
        if (mins >= 60) snprintf(buf, sizeof(buf), T(S_ECO_HM_FMT), mins / 60, mins % 60);
        else snprintf(buf, sizeof(buf), T(S_ECO_M_FMT), mins);
    }
    lv_label_set_text(S.time, buf);
    lv_obj_set_style_text_font(S.time, stale ? F12 : F16, 0);
    lv_obj_set_style_text_color(S.time, COL(stale ? th.yellow : th.text), 0);

    auto watts = [&](lv_obj_t *l, const char *fmt, unsigned w) {
        snprintf(buf, sizeof(buf), fmt, w);
        lv_label_set_text(l, buf);
        lv_obj_set_style_text_color(l, COL(stale || !w ? th.subtext0 : th.text), 0);
    };
    watts(S.in, T(S_ECO_W_FMT), d.in_w);
    watts(S.out, T(S_ECO_W_FMT), d.out_w);
    watts(S.ac, "AC  %u", d.ac_w);
    watts(S.dc, "USB/DC  %u", d.dc_w);
    watts(S.pv, T(S_ECO_SOLAR_FMT), d.pv_w);
    snprintf(buf, sizeof(buf), "%d\xC2\xB0", d.temp);
    lv_label_set_text(S.temp, buf);
    lv_obj_set_style_text_color(S.temp, COL(stale ? th.subtext0 : d.temp >= 45 ? th.peach : th.text), 0);
}

}  // namespace

void uiEcoReset() { S = Widgets{}; }

void uiEcoBuild(lv_obj_t *tile) {
    const ThemePalette &th = g_ui.th;
    lv_obj_t *c = mkCard(tile, pl(5, 7), pl(5, 7), pl(230, 138), pl(126, 170));
    S.arc = lv_arc_create(c);
    lv_obj_remove_flag(S.arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_style(S.arc, nullptr, LV_PART_KNOB);
    lv_obj_set_size(S.arc, 108, 108);
    lv_arc_set_rotation(S.arc, 135);
    lv_arc_set_bg_angles(S.arc, 0, 270);
    lv_arc_set_range(S.arc, 0, 100);
    lv_obj_set_style_arc_width(S.arc, 10, LV_PART_MAIN);
    lv_obj_set_style_arc_width(S.arc, 10, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(S.arc, COL(th.surface0), LV_PART_MAIN);
    lv_obj_align(S.arc, pl(LV_ALIGN_LEFT_MID, LV_ALIGN_TOP_MID), 0, pl(4, 0));
    S.soc = mkLabel(S.arc, &lv_font_montserrat_28, th.text, "");
    lv_obj_center(S.soc);
    S.state = centered(c, pl(F12, F14), th.subtext0, pl(-14, 108));
    S.time = centered(c, F16, th.text, pl(10, 132));

    S.in = wattCard(tile, pl(5, 150), pl(136, 7), pl(112, 163), pl(58, 50), th.green, LV_SYMBOL_DOWN, T(S_ECO_IN));
    S.out = wattCard(tile, pl(123, 150), pl(136, 62), pl(112, 163), pl(58, 50), th.peach, LV_SYMBOL_UP, T(S_ECO_OUT));

    lv_obj_t *g = mkCard(tile, pl(5, 150), pl(199, 117), pl(230, 163), pl(60, 60));
    S.ac = mkLabel(g, F12, th.text, "");
    S.dc = mkLabel(g, F12, th.text, "");
    S.pv = mkLabel(g, F12, th.text, "");
    S.temp = mkLabel(g, F12, th.text, "");
    lv_obj_align(S.ac, LV_ALIGN_TOP_LEFT, 0, 1);
    lv_obj_align(S.dc, LV_ALIGN_TOP_RIGHT, 0, 1);
    lv_obj_align(S.pv, LV_ALIGN_BOTTOM_LEFT, 0, -1);
    lv_obj_align(S.temp, LV_ALIGN_BOTTOM_RIGHT, 0, -1);
}

void uiEcoApplyCache() { apply(); }

void uiEcoTick() {
    if (!tileBuilt(SCR_ECO) || !s_eco.d.valid || (int32_t)(millisNow() - s_nextTickMs) < 0) return;
    s_nextTickMs = millisNow() + 10000UL;
    apply();
}

}  // namespace cyd::ui

using namespace cyd::ui;

void uiSetEcoflow(const EcoData &e) {
    s_eco = e;
    if (tileBuilt(SCR_ECO)) apply();
}
