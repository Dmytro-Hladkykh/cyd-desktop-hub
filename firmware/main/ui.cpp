#include "ui_internal.h"
#include "macro_icons.h"
#include "net_portal.h"
#include <cstdlib>

namespace cyd::ui {

UiShared g_ui;

namespace {

constexpr int TILE_KEEP = 1;

lv_style_t st_card, st_tab, st_tab_checked, st_bar_bg, st_bar_ind;
lv_obj_t *scr_main = nullptr, *scr_setup = nullptr, *scr_night = nullptr;
lv_obj_t *n_clock = nullptr, *n_date = nullptr, *n_temp = nullptr;
bool s_nightActive = false;
bool s_nightAwake = false;

lv_obj_t *sb_wifi = nullptr, *sb_ip = nullptr, *sb_time = nullptr, *sb_pc = nullptr;
char s_ipText[20] = "";

lv_obj_t *tv = nullptr, *tabs[SCREEN_TOTAL]{}, *tabImg[SCREEN_TOTAL]{};
lv_image_dsc_t s_tabIconDsc[SCREEN_TOTAL]{};
uint32_t s_tabAccent[SCREEN_TOTAL]{};

lv_obj_t *s_pairBox = nullptr;
lv_obj_t *s_otaBox = nullptr, *s_otaBar = nullptr, *s_otaPctLbl = nullptr;
lv_timer_t *s_ipTimer = nullptr;

int s_tickLastSec = -1, s_tickLastMin = -1;
int s_returnScreen = -1;

void initStyles() {
    static bool inited = false;
    if (!inited) {
        lv_style_init(&st_card);
        lv_style_init(&st_tab);
        lv_style_init(&st_tab_checked);
        lv_style_init(&st_bar_bg);
        lv_style_init(&st_bar_ind);
        inited = true;
    } else {
        lv_style_reset(&st_card);
        lv_style_reset(&st_tab);
        lv_style_reset(&st_tab_checked);
        lv_style_reset(&st_bar_bg);
        lv_style_reset(&st_bar_ind);
    }
    g_ui.th = themeResolve(g_ui.curTheme, g_ui.curCustom);
    const ThemePalette &th = g_ui.th;

    lv_style_set_bg_color(&st_card, COL(th.base));
    lv_style_set_bg_opa(&st_card, LV_OPA_COVER);
    lv_style_set_radius(&st_card, 10);
    lv_style_set_border_color(&st_card, COL(th.surface0));
    lv_style_set_border_width(&st_card, 1);
    lv_style_set_pad_all(&st_card, 8);

    lv_style_set_bg_opa(&st_tab, LV_OPA_TRANSP);
    lv_style_set_radius(&st_tab, 9);

    lv_style_set_bg_opa(&st_tab_checked, LV_OPA_20);
    lv_style_set_border_width(&st_tab_checked, 1);
    lv_style_set_border_opa(&st_tab_checked, LV_OPA_50);

    lv_style_set_bg_color(&st_bar_bg, COL(th.surface0));
    lv_style_set_bg_opa(&st_bar_bg, LV_OPA_COVER);
    lv_style_set_radius(&st_bar_bg, LV_RADIUS_CIRCLE);
    lv_style_set_anim_duration(&st_bar_bg, 700);

    lv_style_set_bg_opa(&st_bar_ind, LV_OPA_COVER);
    lv_style_set_radius(&st_bar_ind, LV_RADIUS_CIRCLE);
}

void tabsSync(int idx) {
    for (int i = 0; i < g_ui.visCount; ++i) {
        if (!tabs[i]) continue;
        if (tabImg[i]) {
            lv_obj_set_style_image_recolor(tabImg[i], COL(i == idx ? s_tabAccent[i] : g_ui.th.overlay0), 0);
        }
        if (i == idx) {
            lv_obj_add_state(tabs[i], LV_STATE_CHECKED);
            lv_obj_scroll_to_view(tabs[i], LV_ANIM_ON);
        } else {
            lv_obj_remove_state(tabs[i], LV_STATE_CHECKED);
        }
    }
}

void clearPtrsFor(uint8_t id) {
    switch (id) {
        case SCR_WEATHER:  uiWeatherReset(); break;
        case SCR_PC:       uiPcReset();      break;
        case SCR_VALORANT: uiValReset();     break;
        case SCR_LIVE:     uiLiveReset();    break;
        case SCR_MEDIA:    uiMediaReset();   break;
        case SCR_DECK:     uiDeckReset();    break;
        case SCR_TICKER:   uiTickerReset();  break;
        case SCR_MASCOT:   uiMascotReset();  break;
        case SCR_ECO:      uiEcoReset();     break;
        default: break;
    }
}

void clearScreenPtrs() {
    for (int i = 0; i < SCREEN_TOTAL; ++i) {
        tabs[i] = tabImg[i] = nullptr;
        g_ui.tiles[i] = nullptr;
        g_ui.tileBuilt[i] = false;
        clearPtrsFor((uint8_t)i);
    }
    g_ui.tabLiveDot = nullptr;
}

void afterTileBuilt(uint8_t id) {
    switch (id) {
        case SCR_WEATHER:
            s_tickLastSec = s_tickLastMin = -1;
            break;
        case SCR_MEDIA:  uiMediaSyncArtVis();  break;
        case SCR_DECK:   uiDeckApplyAll();     break;
        case SCR_TICKER: uiTickerApplyCache(); break;
        case SCR_MASCOT: uiMascotApplySub();   break;
        case SCR_ECO:    uiEcoApplyCache();    break;
        default: break;
    }
    g_ui.refreshMask |= (uint8_t)(1U << id);
}

void buildTile(int idx) {
    if (idx < 0 || idx >= g_ui.visCount || !g_ui.tiles[idx]) return;
    uint8_t id = g_ui.visScreens[idx];
    if (g_ui.tileBuilt[id]) return;
    lv_obj_t *t = g_ui.tiles[idx];
    switch (id) {
        case SCR_WEATHER:  uiWeatherBuild(t); break;
        case SCR_PC:       uiPcBuild(t);      break;
        case SCR_VALORANT: uiValBuild(t);     break;
        case SCR_LIVE:     uiLiveBuild(t);    break;
        case SCR_MEDIA:    uiMediaBuild(t);   break;
        case SCR_DECK:     uiDeckBuild(t);    break;
        case SCR_TICKER:   uiTickerBuild(t);  break;
        case SCR_MASCOT:   uiMascotBuild(t);  break;
        case SCR_ECO:      uiEcoBuild(t);     break;
        default: return;
    }
    g_ui.tileBuilt[id] = true;
    afterTileBuilt(id);
}

void destroyTile(int idx) {
    if (idx < 0 || idx >= g_ui.visCount || !g_ui.tiles[idx]) return;
    uint8_t id = g_ui.visScreens[idx];
    if (!g_ui.tileBuilt[id]) return;
    lv_obj_clean(g_ui.tiles[idx]);
    clearPtrsFor(id);
    g_ui.tileBuilt[id] = false;
}

void ensureTiles(int cur) {
    if (g_ui.visCount == 0) return;
    cur = std::clamp(cur, 0, (int)g_ui.visCount - 1);
    for (int i = 0; i < g_ui.visCount; ++i) {
        if (std::abs(i - cur) > TILE_KEEP) destroyTile(i);
    }
    buildTile(cur);
    for (int d = 1; d <= TILE_KEEP; ++d) {
        buildTile(cur - d);
        buildTile(cur + d);
    }
}

void goTile(int idx) {
    if (idx < 0 || idx >= g_ui.visCount || idx == activeTile()) return;
    ensureTiles(idx);
    lv_tileview_set_tile_by_index(tv, (uint32_t)idx, 0, LV_ANIM_OFF);
    tabsSync(idx);
}

void onTabClick(lv_event_t *e) {
    goTile((int)(intptr_t)lv_event_get_user_data(e));
}

void onTileChanged(lv_event_t *) {
    int cur = activeTile();
    tabsSync(cur);
    ensureTiles(cur);
}

void hideIpCb(lv_timer_t *) {
    if (sb_ip) lv_obj_add_flag(sb_ip, LV_OBJ_FLAG_HIDDEN);
    if (sb_time) lv_obj_remove_flag(sb_time, LV_OBJ_FLAG_HIDDEN);
    s_ipTimer = nullptr;
}

void onWifiTap(lv_event_t *) {
    lv_label_set_text(sb_ip, s_ipText[0] ? s_ipText : T(S_NO_WIFI));
    lv_obj_remove_flag(sb_ip, LV_OBJ_FLAG_HIDDEN);
    if (sb_time) lv_obj_add_flag(sb_time, LV_OBJ_FLAG_HIDDEN);
    if (s_ipTimer) {
        lv_timer_reset(s_ipTimer);
    } else {
        s_ipTimer = lv_timer_create(hideIpCb, IP_POPUP_MS, nullptr);
        lv_timer_set_repeat_count(s_ipTimer, 1);
    }
}

void closeChartCb(lv_event_t *) { del(g_ui.chartBox); }

void onNightTap(lv_event_t *) {
    s_nightAwake = true;
    s_nightActive = false;
    if (lv_screen_active() == scr_night) {
        lv_screen_load_anim(scr_main, LV_SCR_LOAD_ANIM_FADE_IN, 220, 0, false);
    }
}

void buildStatusBar(lv_obj_t *scr) {
    const ThemePalette &th = g_ui.th;
    lv_obj_t *bar = mkBox(scr);
    lv_obj_set_size(bar, g_ui.scrW, STATUS_H);
    lv_obj_set_style_bg_color(bar, COL(th.mantle), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(bar, COL(th.surface0), 0);
    lv_obj_set_style_border_width(bar, 1, 0);

    lv_obj_t *hit = mkBox(bar);
    lv_obj_set_size(hit, g_ui.portrait ? 150 : 165, STATUS_H);
    lv_obj_set_ext_click_area(hit, 8);
    lv_obj_add_flag(hit, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(hit, onWifiTap, LV_EVENT_CLICKED, nullptr);

    sb_wifi = mkLabel(hit, F14, th.yellow, LV_SYMBOL_WIFI);
    lv_obj_align(sb_wifi, LV_ALIGN_LEFT_MID, 8, 0);

    sb_ip = mkLabel(hit, F12, th.subtext0, "");
    lv_obj_align(sb_ip, LV_ALIGN_LEFT_MID, 30, 0);
    lv_obj_add_flag(sb_ip, LV_OBJ_FLAG_HIDDEN);

    sb_time = mkLabel(bar, F14, th.text, "--:--");
    lv_obj_align(sb_time, LV_ALIGN_CENTER, 0, 0);

    sb_pc = mkLabel(bar, F12, th.subtext0, T(S_PC_OFF));
    lv_obj_set_style_bg_color(sb_pc, COL(th.surface0), 0);
    lv_obj_set_style_bg_opa(sb_pc, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(sb_pc, 6, 0);
    lv_obj_set_style_pad_hor(sb_pc, 6, 0);
    lv_obj_set_style_pad_ver(sb_pc, 1, 0);
    lv_obj_align(sb_pc, LV_ALIGN_RIGHT_MID, -5, 0);
}

void buildTabs(lv_obj_t *scr, int startTile = 0) {
    const ThemePalette &th = g_ui.th;
    const int tabGap = 2, tabMin = 37, tabMax = 56;
    const int tabFit = (g_ui.scrW - 6) / g_ui.visCount - tabGap;
    bool scrollTabs = tabFit < tabMin;
    const int tabW = std::clamp(tabFit, tabMin, tabMax);

    lv_obj_t *bar = mkBox(scr);
    lv_obj_set_size(bar, g_ui.scrW, TABS_H);
    lv_obj_set_pos(bar, 0, g_ui.scrH - TABS_H);
    lv_obj_set_style_bg_color(bar, COL(th.mantle), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_color(bar, COL(th.surface0), 0);
    lv_obj_set_style_border_width(bar, 1, 0);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_hor(bar, 3, 0);
    lv_obj_set_style_pad_column(bar, tabGap, 0);
    if (scrollTabs) {
        lv_obj_add_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scroll_dir(bar, LV_DIR_HOR);
        lv_obj_set_scrollbar_mode(bar, LV_SCROLLBAR_MODE_OFF);
        lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    } else {
        lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    }

    const uint32_t accents[SCREEN_TOTAL] = {
        th.blue, th.mauve, th.red, th.peach,
        th.teal, th.yellow, th.green, th.lavender, th.sky,
    };
    for (int i = 0; i < g_ui.visCount; ++i) {
        uint8_t sid = g_ui.visScreens[i];
        s_tabAccent[i] = accents[sid];
        lv_obj_t *b = lv_button_create(bar);
        lv_obj_remove_style_all(b);
        lv_obj_add_style(b, &st_tab, 0);
        lv_obj_add_style(b, &st_tab_checked, LV_STATE_CHECKED);
        lv_obj_set_style_bg_color(b, COL(accents[sid]), LV_STATE_CHECKED);
        lv_obj_set_style_border_color(b, COL(accents[sid]), LV_STATE_CHECKED);
        lv_obj_set_style_bg_opa(b, LV_OPA_10, LV_STATE_PRESSED);
        lv_obj_set_style_bg_color(b, COL(th.text), LV_STATE_PRESSED);
        lv_obj_set_size(b, tabW, TABS_H - 4);
        lv_obj_set_ext_click_area(b, 4);
        lv_obj_set_style_pad_all(b, 0, 0);

        lv_image_dsc_t &d = s_tabIconDsc[i];
        d.header.magic = LV_IMAGE_HEADER_MAGIC;
        d.header.cf = LV_COLOR_FORMAT_A8;
        d.header.flags = 0;
        d.header.w = TAB_ICON_SIZE;
        d.header.h = TAB_ICON_SIZE;
        d.header.stride = TAB_ICON_SIZE;
        d.header.reserved_2 = 0;
        d.data_size = sizeof(TAB_ICONS[0]);
        d.data = TAB_ICONS[sid];
        d.reserved = nullptr;

        lv_obj_t *im = lv_image_create(b);
        lv_image_set_src(im, &d);
        lv_obj_set_style_image_recolor_opa(im, LV_OPA_COVER, 0);
        lv_obj_set_style_image_recolor(im, COL(th.overlay0), 0);
        lv_obj_center(im);
        tabImg[i] = im;

        if (sid == SCR_LIVE) {
            g_ui.tabLiveDot = circle(b, 0, 0, 6, th.red);
            lv_obj_align(g_ui.tabLiveDot, LV_ALIGN_TOP_RIGHT, -3, 3);
            lv_obj_add_flag(g_ui.tabLiveDot, LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_add_event_cb(b, onTabClick, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        tabs[i] = b;
    }
    tabsSync(startTile);
}

void buildNight() {
    scr_night = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr_night, COL(NIGHT_BG_COL), 0);
    lv_obj_set_style_bg_opa(scr_night, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr_night, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(scr_night, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(scr_night, onNightTap, LV_EVENT_CLICKED, nullptr);

    n_clock = mkLabel(scr_night, F_NIGHT, NIGHT_CLOCK_COL, "--:--");
    lv_obj_set_style_text_letter_space(n_clock, 2, 0);
    lv_obj_align(n_clock, LV_ALIGN_CENTER, 0, g_ui.portrait ? -42 : -30);

    lv_obj_t *div = pill(scr_night, 0, 0, 56, 2, NIGHT_DIV_COL);
    lv_obj_align(div, LV_ALIGN_CENTER, 0, g_ui.portrait ? 8 : 12);

    n_date = mkLabel(scr_night, F16, NIGHT_DATE_COL, "");
    lv_obj_align(n_date, LV_ALIGN_CENTER, 0, 34);

    n_temp = mkLabel(scr_night, F20, NIGHT_TEMP_COL, "");
    lv_obj_align(n_temp, LV_ALIGN_CENTER, 0, g_ui.portrait ? 66 : 62);

    lv_obj_t *h = mkLabel(scr_night, F12, NIGHT_HINT_COL, T(S_NIGHT_TAP));
    lv_obj_align(h, LV_ALIGN_BOTTOM_MID, 0, g_ui.portrait ? -12 : -8);
}

void buildSetup() {
    const ThemePalette &th = g_ui.th;
    scr_setup = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr_setup, COL(th.crust), 0);
    lv_obj_remove_flag(scr_setup, LV_OBJ_FLAG_SCROLLABLE);

    int cw = g_ui.scrW - 40, ch = g_ui.scrH - 40, tw = cw - 24;
    lv_obj_t *c = mkCard(scr_setup, 20, 20, cw, ch);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(c, 6, 0);
    mkLabel(c, &lv_font_montserrat_28, th.blue, LV_SYMBOL_WIFI);

    mkText(c, g_ui.portrait ? F16 : F20, th.text, T(S_WIFI_SETUP), tw);

    auto styleSetupPill = [&](lv_obj_t *l) {
        lv_obj_set_style_bg_color(l, COL(th.surface0), 0);
        lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(l, 8, 0);
        lv_obj_set_style_pad_hor(l, 10, 0);
        lv_obj_set_style_pad_ver(l, 3, 0);
        lv_obj_set_style_border_width(l, 1, 0);
        lv_obj_set_style_border_color(l, COL(th.surface1), 0);
    };
    mkText(c, F12, th.subtext0, T(S_SETUP_STEP1), tw);
    styleSetupPill(mkLabel(c, F16, th.yellow, AP_NAME));

    mkText(c, F12, th.subtext0, T(S_SETUP_STEP2), tw);
    styleSetupPill(mkLabel(c, F16, th.green, AP_IP));
}

void rebuildScreenList(const uint8_t order[SCREEN_COUNT], uint8_t mask, bool ecoOn) {
    memcpy(g_ui.screenOrder, order, SCREEN_COUNT);
    g_ui.screenMask = mask & SCREEN_MASK_ALL;
    if (!g_ui.screenMask) g_ui.screenMask = (uint8_t)(1U << SCR_WEATHER);
    g_ui.ecoOn = ecoOn;
    g_ui.visCount = 0;
    for (int i = 0; i < SCREEN_TOTAL; ++i) g_ui.tileForScreen[i] = -1;
    for (int i = 0; i < SCREEN_COUNT; ++i) {
        uint8_t id = g_ui.screenOrder[i];
        if (id < SCREEN_COUNT && (g_ui.screenMask & (1U << id))) {
            g_ui.tileForScreen[id] = (int8_t)g_ui.visCount;
            g_ui.visScreens[g_ui.visCount++] = id;
        }
    }
    if (g_ui.visCount == 0) {
        g_ui.tileForScreen[SCR_WEATHER] = 0;
        g_ui.visScreens[0] = SCR_WEATHER;
        g_ui.visCount = 1;
    }
    if (ecoOn) {
        g_ui.tileForScreen[SCR_ECO] = (int8_t)g_ui.visCount;
        g_ui.visScreens[g_ui.visCount++] = SCR_ECO;
    }
}

void setLayoutMode(bool portrait) {
    g_ui.portrait = portrait;
    g_ui.scrW = portrait ? SCREEN_H : SCREEN_W;
    g_ui.scrH = portrait ? SCREEN_W : SCREEN_H;
    g_ui.workH = g_ui.scrH - STATUS_H - TABS_H;
}

void buildAll(int startTile = 0) {
    clearScreenPtrs();
    scr_main = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr_main, COL(g_ui.th.crust), 0);
    lv_obj_set_style_bg_opa(scr_main, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr_main, LV_OBJ_FLAG_SCROLLABLE);

    tv = lv_tileview_create(scr_main);
    lv_obj_set_pos(tv, 0, STATUS_H);
    lv_obj_set_size(tv, g_ui.scrW, g_ui.workH);
    lv_obj_set_style_bg_opa(tv, LV_OPA_TRANSP, 0);
    lv_obj_set_scrollbar_mode(tv, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(tv, onTileChanged, LV_EVENT_VALUE_CHANGED, nullptr);

    for (int i = 0; i < g_ui.visCount; ++i) {
        lv_dir_t dir = (g_ui.visCount == 1) ? LV_DIR_NONE :
                       (i == 0) ? LV_DIR_RIGHT :
                       (i == g_ui.visCount - 1) ? LV_DIR_LEFT : LV_DIR_HOR;
        lv_obj_t *t = lv_tileview_add_tile(tv, (uint8_t)i, 0, dir);
        lv_obj_set_scrollbar_mode(t, LV_SCROLLBAR_MODE_OFF);
        g_ui.tiles[i] = t;
    }

    startTile = std::clamp(startTile, 0, std::max((int)g_ui.visCount - 1, 0));
    buildStatusBar(scr_main);
    buildTabs(scr_main, startTile);
    buildSetup();
    buildNight();
    lv_tileview_set_tile_by_index(tv, (uint32_t)startTile, 0, LV_ANIM_OFF);
    ensureTiles(startTile);
}

}  // namespace

int activeTile() {
    if (g_ui.visCount <= 1) return 0;
    lv_obj_t *t = lv_tileview_get_tile_active(tv);
    int idx = t ? (int)(lv_obj_get_x(t) / g_ui.scrW) : (int)((lv_obj_get_scroll_x(tv) + g_ui.scrW / 2) / g_ui.scrW);
    return std::clamp(idx, 0, (int)g_ui.visCount - 1);
}

uint8_t activeScreen() { return g_ui.visScreens[activeTile()]; }

void queueBoardCmd(const char *cmd) {
    stateLock();
    pushPendingCmd(cmd);
    stateUnlock();
    webNotifyCmd();
}

lv_obj_t *mkBox(lv_obj_t *parent) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

lv_obj_t *mkCard(lv_obj_t *parent, int x, int y, int w, int h) {
    lv_obj_t *o = mkBox(parent);
    lv_obj_add_style(o, &st_card, 0);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    return o;
}

void onTap(lv_obj_t *card, lv_event_cb_t cb, void *user) {
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(card, COL(g_ui.th.surface0), LV_STATE_PRESSED);
    lv_obj_add_event_cb(card, cb, LV_EVENT_CLICKED, user);
}

lv_obj_t *mkModalCard(lv_obj_t *parent, int w, int h, uint32_t border) {
    lv_obj_t *c = mkCard(parent, 0, 0, w, h);
    lv_obj_center(c);
    lv_obj_set_style_radius(c, 12, 0);
    lv_obj_set_style_border_color(c, COL(border), 0);
    lv_obj_set_style_border_width(c, 2, 0);
    lv_obj_set_style_shadow_color(c, COL(0x000000), 0);
    lv_obj_set_style_shadow_width(c, 28, 0);
    lv_obj_set_style_shadow_opa(c, LV_OPA_80, 0);
    return c;
}

lv_obj_t *mkLabel(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *text) {
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, COL(color), 0);
    lv_label_set_text(l, text);
    return l;
}

lv_obj_t *mkText(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *text, int w) {
    lv_obj_t *l = mkLabel(parent, font, color, text);
    lv_obj_set_width(l, w);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    return l;
}

void del(lv_obj_t *&obj) {
    if (obj) lv_obj_delete(obj);
    obj = nullptr;
}

lv_obj_t *mkBar(lv_obj_t *parent, int w, int h, uint32_t c1, uint32_t c2) {
    lv_obj_t *b = lv_bar_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_add_style(b, &st_bar_bg, LV_PART_MAIN);
    lv_obj_add_style(b, &st_bar_ind, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(b, COL(c1), LV_PART_INDICATOR);
    if (c2 != c1) {
        lv_obj_set_style_bg_grad_color(b, COL(c2), LV_PART_INDICATOR);
        lv_obj_set_style_bg_grad_dir(b, LV_GRAD_DIR_HOR, LV_PART_INDICATOR);
    }
    lv_obj_set_size(b, w, h);
    lv_bar_set_range(b, 0, 100);
    return b;
}

lv_obj_t *circle(lv_obj_t *p, int x, int y, int d, uint32_t color, lv_opa_t opa) {
    lv_obj_t *o = mkBox(p);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, d, d);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(o, COL(color), 0);
    lv_obj_set_style_bg_opa(o, opa, 0);
    return o;
}

lv_obj_t *pill(lv_obj_t *p, int x, int y, int w, int h, uint32_t color) {
    lv_obj_t *o = mkBox(p);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(o, COL(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    return o;
}

lv_obj_t *metricCard(lv_obj_t *tile, int x, int y, int w, int h, const char *title, lv_obj_t **value) {
    lv_obj_t *c = mkCard(tile, x, y, w, h);
    lv_obj_set_style_pad_all(c, 5, 0);
    lv_obj_set_style_pad_left(c, g_ui.portrait ? 7 : 10, 0);
    lv_obj_t *t = mkLabel(c, F12, g_ui.th.subtext0, title);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, -1);
    *value = mkLabel(c, g_ui.portrait ? F16 : F20, g_ui.th.text, "--");
    lv_obj_align(*value, LV_ALIGN_BOTTOM_LEFT, 0, 2);
    return c;
}

lv_obj_t *mkOverlay(lv_obj_t *tile, uint32_t accent, const char *icon, const char *title,
                    lv_obj_t **ipLabel, const char *hint) {
    int ow = g_ui.scrW - 10, oh = g_ui.workH - 10, tw = ow - 20;
    lv_obj_t *o = mkCard(tile, 5, 5, ow, oh);
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(o, 6, 0);

    lv_obj_t *ic = mkLabel(o, &lv_font_montserrat_28, accent, icon);
    lv_obj_set_style_pad_bottom(ic, 2, 0);
    mkText(o, g_ui.portrait ? F16 : F20, g_ui.th.text, title, tw);
    *ipLabel = mkText(o, F14, g_ui.th.blue, "", tw);
    mkText(o, F12, g_ui.th.subtext0, hint, tw);
    return o;
}

lv_obj_t *openChartModal(uint32_t borderCol, const char *title, const char *rightTxt, uint32_t rightCol) {
    del(g_ui.chartBox);
    g_ui.chartBox = mkBox(lv_layer_top());
    lv_obj_set_size(g_ui.chartBox, g_ui.scrW, g_ui.scrH);
    lv_obj_set_pos(g_ui.chartBox, 0, 0);
    lv_obj_set_style_bg_color(g_ui.chartBox, COL(0x000000), 0);
    lv_obj_set_style_bg_opa(g_ui.chartBox, LV_OPA_60, 0);
    lv_obj_add_flag(g_ui.chartBox, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_ui.chartBox, closeChartCb, LV_EVENT_CLICKED, nullptr);

    lv_obj_t *card = mkModalCard(g_ui.chartBox, g_ui.scrW - 14, g_ui.scrH - 22, borderCol);
    lv_obj_set_style_pad_all(card, 10, 0);

    lv_obj_t *t = mkLabel(card, g_ui.portrait ? F12 : F14, g_ui.th.text, title);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, -2);
    if (rightTxt && rightTxt[0]) {
        lv_obj_t *r = mkLabel(card, g_ui.portrait ? F12 : F14, rightCol, rightTxt);
        lv_obj_align(r, LV_ALIGN_TOP_RIGHT, 0, -2);
    }
    lv_obj_t *hint = mkLabel(card, F12, g_ui.th.overlay0, T(S_TAP_CLOSE));
    lv_obj_align(hint, LV_ALIGN_BOTTOM_RIGHT, 0, 2);
    return card;
}

void mkChartNote(lv_obj_t *box, const char *text) {
    lv_obj_center(mkText(box, F14, g_ui.th.subtext0, text, g_ui.scrW - 38));
}

void addChartAxes(lv_obj_t *box, int chX, int chY, int chW, int chH,
                  const char *yTop, const char *yMid, const char *yBot,
                  const char *xLeft, const char *xMid, const char *xRight) {
    const char *yLbls[3] = {yTop, yMid, yBot};
    int yPos[3] = {chY - 2, chY + chH / 2 - 7, chY + chH - 13};
    for (int i = 0; i < 3; ++i) {
        lv_obj_t *yl = mkLabel(box, F12, g_ui.th.overlay0, yLbls[i]);
        lv_obj_set_width(yl, chX - 5);
        lv_obj_set_style_text_align(yl, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_pos(yl, 0, yPos[i]);
    }
    int xy = chY + chH + 2;
    lv_obj_t *xl = mkLabel(box, F12, g_ui.th.overlay0, xLeft);
    lv_obj_set_pos(xl, chX, xy);
    if (xMid && xMid[0]) {
        lv_obj_t *xm = mkLabel(box, F12, g_ui.th.overlay0, xMid);
        lv_obj_set_width(xm, 44);
        lv_obj_set_style_text_align(xm, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(xm, chX + chW / 2 - 22, xy);
    }
    lv_obj_t *xr = mkLabel(box, F12, g_ui.th.overlay0, xRight);
    lv_obj_set_width(xr, 44);
    lv_obj_set_style_text_align(xr, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_pos(xr, chX + chW - 44, xy);
}

lv_obj_t *createStyledChart(lv_obj_t *parent, int x, int y, int w, int h,
                            int pointCount, int yMin, int yMax, int dotSize) {
    lv_obj_t *ch = lv_chart_create(parent);
    lv_obj_set_size(ch, w, h);
    lv_obj_set_pos(ch, x, y);
    lv_obj_remove_flag(ch, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(ch, COL(g_ui.th.mantle), 0);
    lv_obj_set_style_border_color(ch, COL(g_ui.th.surface0), 0);
    lv_obj_set_style_border_width(ch, 1, 0);
    lv_obj_set_style_radius(ch, 8, 0);
    lv_obj_set_style_line_color(ch, COL(g_ui.th.surface0), LV_PART_MAIN);
    lv_obj_set_style_size(ch, dotSize, dotSize, LV_PART_INDICATOR);
    lv_obj_set_style_line_width(ch, 2, LV_PART_ITEMS);
    lv_chart_set_type(ch, LV_CHART_TYPE_LINE);
    lv_chart_set_div_line_count(ch, 3, 4);
    lv_chart_set_point_count(ch, (uint32_t)pointCount);
    lv_chart_set_range(ch, LV_CHART_AXIS_PRIMARY_Y, yMin, yMax);
    return ch;
}

void fmtTemp(char *buf, size_t n, float t, bool withSign) {
    long v = std::lroundf(t);
    if (v == 0) snprintf(buf, n, "0\xC2\xB0");
    else if (withSign) snprintf(buf, n, "%+ld\xC2\xB0", v);
    else snprintf(buf, n, "%ld\xC2\xB0", v);
}

void fmtSigned(char *buf, size_t n, int v) {
    if (v > 0) snprintf(buf, n, "+%d", v);
    else snprintf(buf, n, "%d", v);
}

void fmtMmSs(char *buf, size_t n, uint16_t sec) {
    snprintf(buf, n, "%u:%02u", (unsigned)(sec / 60), (unsigned)(sec % 60));
}

int roundDownStep(int v, int step) {
    return (v >= 0) ? (v / step) * step : ((v - step + 1) / step) * step;
}

int roundUpStep(int v, int step) {
    return (v <= 0) ? (v / step) * step : ((v + step - 1) / step) * step;
}

void setNightTempText(const char *txt) {
    if (n_temp) lv_label_set_text(n_temp, txt);
}

}  // namespace cyd::ui

using namespace cyd::ui;

void uiInit(const UserSettings &s, bool portrait) {
    i18nSet(s.lang);
    g_ui.curTheme = s.theme < THEME_COUNT ? s.theme : 0;
    memcpy(g_ui.curCustom, s.customColors, sizeof(g_ui.curCustom));
    rebuildScreenList(s.screenOrder, s.screenMask, s.ecoOn);
    setLayoutMode(portrait);
    initStyles();
    buildAll();
    lv_screen_load(scr_main);
}

bool uiSetAppearance(const UserSettings &s, bool portrait) {
    uint8_t theme = s.theme < THEME_COUNT ? s.theme : 0;
    bool customDiff = (theme == THEME_CUSTOM) &&
                      memcmp(g_ui.curCustom, s.customColors, sizeof(g_ui.curCustom)) != 0;
    bool screensDiff = (s.screenMask != g_ui.screenMask) || (s.ecoOn != g_ui.ecoOn) ||
                       memcmp(g_ui.screenOrder, s.screenOrder, SCREEN_COUNT) != 0;
    if (s.lang == i18nLang() && theme == g_ui.curTheme && !customDiff && !screensDiff && portrait == g_ui.portrait) {
        return false;
    }
    uint8_t prevScreen = activeScreen();
    bool onSetup = lv_screen_active() == scr_setup;
    bool onNight = lv_screen_active() == scr_night;

    i18nSet(s.lang);
    g_ui.curTheme = theme;
    memcpy(g_ui.curCustom, s.customColors, sizeof(g_ui.curCustom));
    rebuildScreenList(s.screenOrder, s.screenMask, s.ecoOn);
    setLayoutMode(portrait);

    if (s_ipTimer) {
        lv_timer_delete(s_ipTimer);
        s_ipTimer = nullptr;
    }
    del(g_ui.chartBox);
    del(s_pairBox);
    del(s_otaBox);

    initStyles();
    lv_anim_delete(scr_main, nullptr);
    lv_anim_delete(scr_setup, nullptr);
    lv_anim_delete(scr_night, nullptr);
    lv_obj_t *blank = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(blank, COL(g_ui.th.crust), 0);
    lv_screen_load(blank);
    lv_obj_delete(scr_main);
    lv_obj_delete(scr_setup);
    lv_obj_delete(scr_night);

    int tile = g_ui.tileForScreen[prevScreen] >= 0 ? g_ui.tileForScreen[prevScreen] : 0;
    buildAll(tile);
    lv_screen_load(onSetup ? scr_setup : onNight ? scr_night : scr_main);
    lv_obj_delete(blank);

    s_tickLastSec = s_tickLastMin = -1;
    return true;
}

void uiShowSetupScreen() {
    lv_screen_load_anim(scr_setup, LV_SCR_LOAD_ANIM_FADE_IN, 250, 0, false);
}

void uiShowMainScreen() {
    s_nightActive = false;
    if (lv_screen_active() != scr_main) {
        lv_screen_load_anim(scr_main, LV_SCR_LOAD_ANIM_FADE_IN, 250, 0, false);
    }
}

void uiTick() {
    time_t now = time(nullptr);
    if (now > TIME_VALID_EPOCH) {
        struct tm t;
        stateLock();
        localtime_r(&now, &t);
        stateUnlock();
        bool secChg = (t.tm_sec != s_tickLastSec);
        int minKey = t.tm_yday * 1440 + t.tm_hour * 60 + t.tm_min;
        bool minChg = (minKey != s_tickLastMin);
        if (minChg) {
            char buf[32];
            strftime(buf, sizeof(buf), "%H:%M", &t);
            if (sb_time) lv_label_set_text(sb_time, buf);
            if (n_clock) lv_label_set_text(n_clock, buf);
            snprintf(buf, sizeof(buf), "%s, %d %s", i18nWeekdayShort(t.tm_wday), t.tm_mday, i18nMonthDate(t.tm_mon));
            if (n_date) lv_label_set_text(n_date, buf);
        }
        uiWeatherClockTick(t, secChg, minChg);
        if (secChg) s_tickLastSec = t.tm_sec;
        if (minChg) s_tickLastMin = minKey;
    }

    uiValTick();
    uiEcoTick();
    uiMascotTick();
    uiMediaTick();
}

void uiSetStatus(bool wifi, int rssi, const char *ip, bool pcOnline) {
    const ThemePalette &th = g_ui.th;
    uint32_t wc = !wifi ? th.red : rssi >= RSSI_GOOD ? th.green : rssi >= RSSI_FAIR ? th.yellow : th.peach;
    if (sb_wifi) {
        lv_obj_set_style_text_color(sb_wifi, COL(wc), 0);
        lv_obj_set_style_text_opa(sb_wifi, wifi ? LV_OPA_COVER : LV_OPA_60, 0);
    }
    strlcpy(s_ipText, wifi ? ip : "", sizeof(s_ipText));

    if (!sb_pc) return;
    if (pcOnline) {
        lv_label_set_text(sb_pc, T(S_PC_ON));
        lv_obj_set_style_text_color(sb_pc, COL(th.green), 0);
        lv_obj_set_style_bg_color(sb_pc, lv_color_mix(COL(th.green), COL(th.mantle), 50), 0);
    } else {
        lv_label_set_text(sb_pc, T(S_PC_OFF));
        lv_obj_set_style_text_color(sb_pc, COL(th.subtext0), 0);
        lv_obj_set_style_bg_color(sb_pc, COL(th.surface0), 0);
    }
}

void uiShowScreen(int screen) {
    if (screen < 0 || screen >= SCREEN_TOTAL) return;
    int tile = g_ui.tileForScreen[screen];
    if (tile >= 0) goTile(tile);
}

void uiAutoScreen(int screen, bool enabled) {
    static int state = -1;
    if (!enabled) {
        state = -1;
        s_returnScreen = -1;
        return;
    }
    if (screen == state) return;
    int prev = state;
    state = screen;
    if (screen >= 0 && screen < SCREEN_COUNT) {
        int tile = g_ui.tileForScreen[screen];
        if (tile < 0) return;
        uint8_t cur = activeScreen();
        if (prev < 0) s_returnScreen = (cur == SCR_VALORANT || cur == SCR_LIVE) ? -1 : (int)cur;
        goTile(tile);
    } else {
        uint8_t cur = activeScreen();
        if (s_returnScreen >= 0 && s_returnScreen < SCREEN_TOTAL &&
            (cur == SCR_VALORANT || cur == SCR_LIVE)) {
            int retTile = g_ui.tileForScreen[s_returnScreen];
            if (retTile >= 0) goTile(retTile);
        }
        s_returnScreen = -1;
    }
}

void uiSlideshowTick(bool run, uint16_t secs, bool live) {
    static int shown = -1;
    static uint32_t since = 0;
    if (!run || g_ui.visCount < 2 || g_ui.chartBox || s_pairBox || s_otaBox || lv_screen_active() != scr_main) {
        shown = -1;
        return;
    }
    // A screen opened by hand gets its full time too.
    int cur = activeTile();
    if (cur != shown) {
        shown = cur;
        since = millisNow();
        return;
    }
    if (millisNow() - since < secs * 1000UL) return;
    if (lv_display_get_inactive_time(nullptr) < SLIDESHOW_TOUCH_HOLD_MS) return;
    int next = (cur + 1) % g_ui.visCount;
    if (g_ui.visScreens[next] == SCR_LIVE && !live) next = (next + 1) % g_ui.visCount;
    goTile(next);
}

void uiShowPairCode(const char *code) {
    del(s_pairBox);
    if (!code || strlen(code) < 4) return;
    const ThemePalette &th = g_ui.th;
    s_pairBox = mkBox(lv_layer_top());
    lv_obj_set_size(s_pairBox, g_ui.scrW, g_ui.scrH);
    lv_obj_set_pos(s_pairBox, 0, 0);
    lv_obj_set_style_bg_color(s_pairBox, COL(0x000000), 0);
    lv_obj_set_style_bg_opa(s_pairBox, LV_OPA_60, 0);
    lv_obj_add_flag(s_pairBox, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *card = mkModalCard(s_pairBox, g_ui.portrait ? 222 : 270, 160, th.mauve);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(card, 4, 0);
    mkLabel(card, g_ui.portrait ? F16 : F20, th.text, T(S_PAIR_TITLE));
    char spaced[12];
    snprintf(spaced, sizeof(spaced), "%c %c %c %c", code[0], code[1], code[2], code[3]);
    lv_obj_t *c = mkLabel(card, &lv_font_montserrat_44, th.yellow, spaced);
    lv_obj_set_style_text_letter_space(c, g_ui.portrait ? 0 : 2, 0);
    mkText(card, F12, th.subtext0, T(S_PAIR_HINT), g_ui.portrait ? 196 : 230);
}

uint8_t uiTakeRefreshMask() {
    uint8_t m = g_ui.refreshMask;
    g_ui.refreshMask = 0;
    return m;
}

void uiSetOtaProgress(bool active, uint8_t pct) {
    if (!active) {
        del(s_otaBox);
        return;
    }
    const ThemePalette &th = g_ui.th;
    if (!s_otaBox) {
        s_otaBox = mkBox(lv_layer_top());
        lv_obj_set_size(s_otaBox, g_ui.scrW, g_ui.scrH);
        lv_obj_set_pos(s_otaBox, 0, 0);
        lv_obj_set_style_bg_color(s_otaBox, COL(0x000000), 0);
        lv_obj_set_style_bg_opa(s_otaBox, LV_OPA_70, 0);
        lv_obj_add_flag(s_otaBox, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t *card = mkModalCard(s_otaBox, g_ui.portrait ? 222 : 270, 146, th.blue);
        lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(card, 10, 0);
        mkLabel(card, F16, th.text, T(S_OTA_TITLE));
        s_otaBar = mkBar(card, g_ui.portrait ? 186 : 228, 10, th.blue, th.mauve);
        s_otaPctLbl = mkLabel(card, F16, th.blue, "0%");
        mkLabel(card, F12, th.subtext0, T(S_OTA_HINT));
    }
    lv_bar_set_value(s_otaBar, std::clamp<int>(pct, 0, 100), LV_ANIM_OFF);
    char buf[8];
    snprintf(buf, sizeof(buf), "%u%%", (unsigned)pct);
    lv_label_set_text(s_otaPctLbl, buf);
}

void uiSetNight(bool on, uint32_t wakeMs) {
    if (!on) {
        s_nightAwake = false;
        if (s_nightActive) {
            s_nightActive = false;
            if (lv_screen_active() == scr_night) {
                lv_screen_load_anim(scr_main, LV_SCR_LOAD_ANIM_FADE_IN, 250, 0, false);
            }
        }
        return;
    }
    if (s_nightAwake && lv_display_get_inactive_time(nullptr) < wakeMs) return;
    s_nightAwake = false;
    if (!s_nightActive) {
        s_nightActive = true;
        del(g_ui.chartBox);
        if (lv_screen_active() == scr_main) {
            lv_screen_load_anim(scr_night, LV_SCR_LOAD_ANIM_FADE_IN, 350, 0, false);
        }
    }
}

bool uiIsNightActive() { return s_nightActive; }
