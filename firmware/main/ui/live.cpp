#include "ui_internal.h"
#include "rank_icons.h"

namespace cyd::ui {

namespace {

constexpr int LIVE_COL_CUR = 68;
constexpr int LIVE_COL_PEAK = 91;
constexpr int LIVE_COL_CUR_P = 128;
constexpr int LIVE_COL_PEAK_P = 152;

struct LiveRow { lv_obj_t *row, *agent, *rank[2], *code[2], *kd; };

lv_obj_t *l_map = nullptr, *l_mode = nullptr;
lv_obj_t *l_score_ally = nullptr, *l_score_colon = nullptr, *l_score_enemy = nullptr;
lv_obj_t *l_state = nullptr, *l_overlay = nullptr, *l_team_title[2]{};
LiveRow l_rows[2][5]{};
lv_obj_t *l_hdr[2][2]{};

void tierShort(int tier, char *buf, size_t n) {
    static const char *const CODES[] = {"IR", "BR", "SI", "GO", "PL", "DI", "AS", "IM"};
    if (tier >= 3 && tier <= 26) snprintf(buf, n, "%s%d", CODES[(tier - 3) / 3], (tier - 3) % 3 + 1);
    else if (tier >= MAX_VAL_TIER) snprintf(buf, n, "RA");
    else snprintf(buf, n, "-");
}

}  // namespace

void uiLiveReset() {
    l_map = l_mode = l_score_ally = l_score_colon = l_score_enemy = l_state = l_overlay = nullptr;
    l_team_title[0] = l_team_title[1] = nullptr;
    memset(l_rows, 0, sizeof(l_rows));
    memset(l_hdr, 0, sizeof(l_hdr));
}

void uiLiveBuild(lv_obj_t *tile) {
    const ThemePalette &th = g_ui.th;
    int colCur = g_ui.portrait ? LIVE_COL_CUR_P : LIVE_COL_CUR;
    int colPeak = g_ui.portrait ? LIVE_COL_PEAK_P : LIVE_COL_PEAK;

    lv_obj_t *h = mkCard(tile, 5, g_ui.portrait ? 4 : 5, g_ui.scrW - 10, g_ui.portrait ? 38 : 42);
    lv_obj_set_style_pad_hor(h, g_ui.portrait ? 8 : 10, 0);
    lv_obj_set_style_pad_ver(h, 4, 0);
    l_map = mkLabel(h, g_ui.portrait ? F14 : F16, th.text, "---");
    lv_obj_set_size(l_map, g_ui.portrait ? 68 : 88, 18);
    lv_label_set_long_mode(l_map, LV_LABEL_LONG_DOT);
    lv_obj_align(l_map, LV_ALIGN_TOP_LEFT, 0, -1);
    l_mode = mkLabel(h, F12, th.subtext0, "");
    lv_obj_set_size(l_mode, g_ui.portrait ? 68 : 88, 14);
    lv_label_set_long_mode(l_mode, LV_LABEL_LONG_DOT);
    lv_obj_align(l_mode, LV_ALIGN_BOTTOM_LEFT, 0, 1);

    const lv_font_t *scoreFont = g_ui.portrait ? F20 : &lv_font_montserrat_28;
    l_score_colon = mkLabel(h, scoreFont, th.overlay0, ":");
    lv_obj_align(l_score_colon, LV_ALIGN_CENTER, 0, -1);
    l_score_ally = mkLabel(h, scoreFont, th.green, "");
    l_score_enemy = mkLabel(h, scoreFont, th.red, "");
    lv_obj_add_flag(l_score_colon, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(l_score_ally, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(l_score_enemy, LV_OBJ_FLAG_HIDDEN);
    l_state = mkLabel(h, F12, th.red, "");
    lv_obj_set_style_radius(l_state, 6, 0);
    lv_obj_set_style_bg_opa(l_state, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(l_state, g_ui.portrait ? 5 : 6, 0);
    lv_obj_set_style_pad_ver(l_state, 2, 0);
    lv_obj_align(l_state, LV_ALIGN_RIGHT_MID, 0, 0);

    for (int t = 0; t < 2; ++t) {
        int cx = g_ui.portrait ? 5 : (t == 0 ? 5 : 163);
        int cy = g_ui.portrait ? (t == 0 ? 46 : 156) : 52;
        int cw = g_ui.portrait ? 230 : 152;
        int ch = g_ui.portrait ? (t == 0 ? 107 : 106) : 127;
        lv_obj_t *c = mkCard(tile, cx, cy, cw, ch);
        lv_obj_set_style_pad_hor(c, 6, 0);
        lv_obj_set_style_pad_ver(c, g_ui.portrait ? 2 : 4, 0);
        l_team_title[t] = mkLabel(c, F12, t == 0 ? th.green : th.red, T(t == 0 ? S_ALLIES : S_ENEMIES));
        lv_obj_align(l_team_title[t], LV_ALIGN_TOP_LEFT, 2, 0);
        lv_obj_t *kdh = mkLabel(c, F12, th.overlay0, "K/D");
        lv_obj_align(kdh, LV_ALIGN_TOP_RIGHT, -2, 0);
        l_hdr[t][0] = kdh;

        lv_obj_t *ph = mkLabel(c, F12, th.overlay0, LV_SYMBOL_UP);
        l_hdr[t][1] = ph;
        lv_obj_set_width(ph, 18);
        lv_obj_set_style_text_align(ph, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(ph, LV_ALIGN_TOP_LEFT, colPeak - 9, 0);

        int rw = g_ui.portrait ? 216 : 138;
        int rh = g_ui.portrait ? 18 : 19;
        int ry0 = g_ui.portrait ? 13 : 16;
        int rstep = g_ui.portrait ? 17 : 20;
        int agentW = g_ui.portrait ? 110 : 52;
        int kdW = g_ui.portrait ? 46 : 34;

        for (int i = 0; i < 5; ++i) {
            LiveRow &r = l_rows[t][i];
            r.row = mkBox(c);
            lv_obj_set_size(r.row, rw, rh);
            lv_obj_set_pos(r.row, 0, ry0 + i * rstep);
            lv_obj_set_style_radius(r.row, 5, 0);
            lv_obj_set_style_bg_color(r.row, COL(th.yellow), 0);
            lv_obj_set_style_bg_opa(r.row, LV_OPA_TRANSP, 0);

            r.agent = mkLabel(r.row, F12, th.text, "");
            lv_obj_set_size(r.agent, agentW, 15);
            lv_label_set_long_mode(r.agent, LV_LABEL_LONG_DOT);
            lv_obj_align(r.agent, LV_ALIGN_LEFT_MID, 3, 0);

            for (int k = 0; k < 2; ++k) {
                int rx = k == 0 ? colCur : colPeak;
                r.rank[k] = lv_image_create(r.row);
                lv_obj_set_size(r.rank[k], ICON_SMALL, ICON_SMALL);
                lv_obj_align(r.rank[k], LV_ALIGN_LEFT_MID, rx - ICON_SMALL / 2, 0);
                lv_obj_add_flag(r.rank[k], LV_OBJ_FLAG_HIDDEN);
                r.code[k] = mkLabel(r.row, F12, th.subtext0, "");
                lv_obj_set_size(r.code[k], 22, 15);
                lv_obj_set_style_text_align(r.code[k], LV_TEXT_ALIGN_CENTER, 0);
                lv_obj_align(r.code[k], LV_ALIGN_LEFT_MID, rx - 11, 0);
            }

            r.kd = mkLabel(r.row, F12, th.subtext0, "");
            lv_obj_set_size(r.kd, kdW, 15);
            lv_obj_set_style_text_align(r.kd, LV_TEXT_ALIGN_RIGHT, 0);
            lv_obj_align(r.kd, LV_ALIGN_RIGHT_MID, -2, 0);
            lv_obj_add_flag(r.row, LV_OBJ_FLAG_HIDDEN);
        }
    }

    lv_obj_t *dummy = nullptr;
    l_overlay = mkOverlay(tile, th.peach, LV_SYMBOL_PLAY, T(S_NO_MATCH), &dummy, T(S_NO_MATCH_HINT));
    lv_label_set_text(dummy, T(S_WAITING_MATCH));
    lv_obj_set_style_text_color(dummy, COL(th.peach), 0);
}

}  // namespace cyd::ui

using namespace cyd::ui;

void uiSetLive(const LiveData &l, bool showEnemyStats) {
    if (g_ui.tileForScreen[SCR_LIVE] < 0) return;
    if (g_ui.tabLiveDot) {
        if (l.active) lv_obj_remove_flag(g_ui.tabLiveDot, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(g_ui.tabLiveDot, LV_OBJ_FLAG_HIDDEN);
    }
    if (!tileBuilt(SCR_LIVE)) return;
    const ThemePalette &th = g_ui.th;
    for (int k = 0; k < 2; ++k) {
        if (showEnemyStats) lv_obj_remove_flag(l_hdr[1][k], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(l_hdr[1][k], LV_OBJ_FLAG_HIDDEN);
    }
    if (!l.active) {
        lv_obj_remove_flag(l_overlay, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_add_flag(l_overlay, LV_OBJ_FLAG_HIDDEN);

    char buf[64];
    lv_label_set_text(l_map, l.map[0] ? l.map : "---");
    lv_label_set_text(l_mode, l.mode);
    if (l.pregame) {
        lv_obj_add_flag(l_score_colon, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(l_score_ally, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(l_score_enemy, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(l_state, T(S_AGENT_SELECT));
        lv_obj_set_style_text_color(l_state, COL(th.yellow), 0);
        lv_obj_set_style_bg_color(l_state, lv_color_mix(COL(th.yellow), COL(th.base), 40), 0);
    } else {
        char aBuf[8], eBuf[8];
        snprintf(aBuf, sizeof(aBuf), "%d", l.ally);
        snprintf(eBuf, sizeof(eBuf), "%d", l.enemy);
        lv_label_set_text(l_score_ally, aBuf);
        lv_label_set_text(l_score_enemy, eBuf);
        lv_obj_remove_flag(l_score_colon, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(l_score_ally, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(l_score_enemy, LV_OBJ_FLAG_HIDDEN);
        int gap = g_ui.portrait ? 4 : 6;
        lv_obj_update_layout(l_score_ally);
        lv_obj_update_layout(l_score_enemy);
        lv_obj_align_to(l_score_ally, l_score_colon, LV_ALIGN_OUT_LEFT_MID, -gap, 1);
        lv_obj_align_to(l_score_enemy, l_score_colon, LV_ALIGN_OUT_RIGHT_MID, gap, 1);
        snprintf(buf, sizeof(buf), T(S_ROUND_FMT), l.ally + l.enemy + 1);
        lv_label_set_text(l_state, buf);
        lv_obj_set_style_text_color(l_state, COL(th.red), 0);
        lv_obj_set_style_bg_color(l_state, lv_color_mix(COL(th.red), COL(th.base), 40), 0);
    }
    lv_obj_align(l_state, LV_ALIGN_RIGHT_MID, 0, 0);

    int idx[2] = {0, 0};
    int count = std::min<int>(l.n, MAX_LIVE_PLAYERS);
    for (int i = 0; i < count; ++i) {
        const LivePlayer &p = l.p[i];
        int t = p.ally ? 0 : 1;
        if (idx[t] >= 5) continue;
        LiveRow &r = l_rows[t][idx[t]++];
        lv_obj_remove_flag(r.row, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_opa(r.row, p.me ? LV_OPA_10 : LV_OPA_TRANSP, 0);

        lv_label_set_text(r.agent, p.agent[0] ? p.agent : (l.pregame ? T(S_PICKING) : "?"));
        lv_obj_set_style_text_color(r.agent, COL(p.me ? th.yellow : p.agent[0] ? th.text : th.overlay0), 0);

        if (!p.ally && !showEnemyStats) {
            lv_obj_set_width(r.agent, g_ui.portrait ? 208 : 130);
            for (int k = 0; k < 2; ++k) {
                lv_obj_add_flag(r.rank[k], LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(r.code[k], LV_OBJ_FLAG_HIDDEN);
            }
            lv_obj_add_flag(r.kd, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_set_width(r.agent, g_ui.portrait ? 110 : 52);
        lv_obj_remove_flag(r.kd, LV_OBJ_FLAG_HIDDEN);

        for (int k = 0; k < 2; ++k) {
            int tier = k == 0 ? p.tier : p.peak;
            if (const lv_image_dsc_t *img = builtinRankIcon(tier, ICON_SMALL)) {
                lv_image_set_src(r.rank[k], img);
                lv_obj_remove_flag(r.rank[k], LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(r.code[k], LV_OBJ_FLAG_HIDDEN);
            } else {
                tierShort(tier, buf, sizeof(buf));
                lv_label_set_text(r.code[k], buf);
                lv_obj_set_style_text_color(r.code[k], COL(rankColor(tier)), 0);
                lv_obj_remove_flag(r.code[k], LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(r.rank[k], LV_OBJ_FLAG_HIDDEN);
            }
            lv_obj_set_style_image_opa(r.rank[k], k == 1 ? LV_OPA_80 : LV_OPA_COVER, 0);
            lv_obj_set_style_text_opa(r.code[k], k == 1 ? LV_OPA_80 : LV_OPA_COVER, 0);
        }

        if (p.kd >= 0) {
            snprintf(buf, sizeof(buf), "%.2f", p.kd);
            lv_label_set_text(r.kd, buf);
            lv_obj_set_style_text_color(
                r.kd, COL(p.kd >= LIVE_KD_GOOD ? th.green : p.kd < LIVE_KD_LOW ? th.red : th.text), 0);
        } else {
            lv_label_set_text(r.kd, p.kd <= -1.5f ? "--" : "...");
            lv_obj_set_style_text_color(r.kd, COL(th.overlay0), 0);
        }
    }
    for (int t = 0; t < 2; ++t) {
        for (int i = idx[t]; i < 5; ++i) lv_obj_add_flag(l_rows[t][i].row, LV_OBJ_FLAG_HIDDEN);
    }

    if (l.pregame) {
        snprintf(buf, sizeof(buf), "%s  ?", T(S_ENEMIES));
        lv_label_set_text(l_team_title[1], buf);
    } else {
        lv_label_set_text(l_team_title[1], T(S_ENEMIES));
    }
}
