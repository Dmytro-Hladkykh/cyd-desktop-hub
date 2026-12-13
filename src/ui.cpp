#include "ui.h"
#include "icons.h"
#include "theme.h"
#include <lvgl.h>
#include <time.h>
#include <math.h>

#define COL(hex) lv_color_hex(hex)

#include "i18n.h"

LV_FONT_DECLARE(lv_font_montserrat_12_ua);
LV_FONT_DECLARE(lv_font_montserrat_14_ua);
LV_FONT_DECLARE(lv_font_montserrat_16_ua);
LV_FONT_DECLARE(lv_font_montserrat_20_ua);
LV_FONT_DECLARE(lv_font_clock_72);
#define F12 (&lv_font_montserrat_12_ua)
#define F14 (&lv_font_montserrat_14_ua)
#define F16 (&lv_font_montserrat_16_ua)
#define F20 (&lv_font_montserrat_20_ua)
#define F_NIGHT (&lv_font_clock_72)

static const int STATUS_H = 24;
static const int TABS_H = 32;
static const uint32_t IP_POPUP_MS = 5000;
static const uint32_t ARC_ANIM_MS = 600;
static const uint32_t VAL_AGO_REFRESH_MS = 15000;
static const int RSSI_GOOD = -67;
static const int RSSI_FAIR = -78;
static const float TEMP_WARN_C = 70.0f;
static const float TEMP_HOT_C = 85.0f;
static const float LIVE_KD_GOOD = 1.1f;
static const float LIVE_KD_LOW = 0.9f;
static const uint32_t NIGHT_BG_COL = 0x000000;
static const uint32_t NIGHT_CLOCK_COL = 0x9AA2BA;
static const uint32_t NIGHT_DIV_COL = 0x262A38;
static const uint32_t NIGHT_DATE_COL = 0x58607A;
static const uint32_t NIGHT_TEMP_COL = 0x7680A0;
static const uint32_t NIGHT_HINT_COL = 0x363B4C;

static bool s_portrait = false;
static int s_scrW = SCREEN_W;
static int s_scrH = SCREEN_H;
static int s_workH = SCREEN_H - STATUS_H - TABS_H;

static ThemePalette s_th = THEMES[0];
static uint8_t s_curTheme = 0;
static uint32_t s_curCustom[CUSTOM_COLOR_COUNT] = {0x11111B, 0x1E1E2E, 0xCDD6F4, 0x89B4FA, 0xF38BA8};
static uint8_t s_screenOrder[SCREEN_COUNT] = {0, 1, 2, 3, 4};
static uint8_t s_screenMask = SCREEN_MASK_DEFAULT;
static uint8_t s_visCount = 0;
static uint8_t s_visScreens[SCREEN_COUNT];
static int8_t s_tileForScreen[SCREEN_COUNT] = {-1, -1, -1, -1, -1};

// Lazy tiles: only the current tile and its neighbours (so a swipe always has
// something to show) hold widgets; the others are empty containers. A tile that
// gets built is reported through uiTakeRefreshMask() so the caller re-sends its
// data. Keeps the LVGL pool at roughly three tiles instead of all of them.
static const int TILE_KEEP = 1;
static lv_obj_t *s_tiles[SCREEN_COUNT];
static bool s_tileBuilt[SCREEN_COUNT];
static uint8_t s_refreshMask = 0;
static bool built(uint8_t scr) { return scr < SCREEN_COUNT && s_tileBuilt[scr]; }

static lv_style_t st_card, st_tab, st_tab_checked, st_bar_bg, st_bar_ind;

static lv_obj_t *scr_main, *scr_setup, *scr_night;
static lv_obj_t *lbl_setup_ap, *lbl_setup_ip;
static lv_obj_t *n_clock, *n_date, *n_temp;
static bool s_nightActive = false;
static uint32_t s_nightWakeUntil = 0;

static lv_obj_t *sb_wifi, *sb_ip, *sb_time, *sb_pc;
static char s_ipText[20] = "";

static lv_obj_t *tv, *tabs[SCREEN_COUNT], *tab_live_lbl;

static lv_obj_t *w_city, *w_clock, *w_secbar, *w_wday, *w_date;
static lv_obj_t *w_temp, *w_feels, *w_icon, *w_meta;
static lv_obj_t *f_day[3], *f_icon[3], *f_temp[3];

static lv_obj_t *v_rank, *v_status, *v_rr, *v_delta, *v_bar, *v_spin;
static lv_obj_t *v_badge, *v_badge_txt, *v_pips[3], *v_badge_img;
static lv_obj_t *v_kd, *v_hs, *v_wr, *v_sess, *v_sess_rr, *v_caps[5], *v_overlay, *v_overlay_ip;

struct Gauge { lv_obj_t *card, *arc, *pct, *title, *big, *sub; };
static Gauge g_cpu, g_gpu, g_ram;

struct LiveRow { lv_obj_t *row, *agent, *rank[2], *code[2], *kd; };
static lv_obj_t *l_map, *l_mode, *l_score_ally, *l_score_colon, *l_score_enemy, *l_state, *l_overlay, *l_team_title[2];
static LiveRow l_rows[2][5];
static lv_obj_t *l_hdr[2][2];

static lv_obj_t *m_disc, *m_disc_in, *m_art_img, *m_title, *m_artist, *m_bar, *m_pos, *m_dur, *m_play_lbl, *m_overlay, *m_overlay_ip;
static bool s_mediaValid = false, s_mediaPlaying = false, s_mediaHoldTarget = false;
static uint16_t s_mediaPosBase = 0, s_mediaDur = 0, s_mediaShownPos = 0;
static uint32_t s_mediaSyncMs = 0, s_mediaPlayHoldUntil = 0;
static void fmtMmSs(char *buf, size_t n, uint16_t sec);
static bool s_artValid = false;
static lv_img_dsc_t s_artDsc = {
    .header = {.cf = LV_IMG_CF_TRUE_COLOR, .always_zero = 0, .reserved = 0, .w = MEDIA_ART_SIZE, .h = MEDIA_ART_SIZE},
    .data_size = MEDIA_ART_BYTES,
    .data = nullptr,
};

static lv_obj_t *s_pairBox;
static lv_obj_t *s_chartBox;
static lv_obj_t *s_otaBox, *s_otaBar, *s_otaPctLbl;
static lv_obj_t *n_down, *n_up, *n_link, *pc_overlay, *pc_overlay_ip;

// Macro Pad (SCR_DECK)
static lv_obj_t *d_btns[MACRO_COUNT], *d_icoBg[MACRO_COUNT], *d_ico[MACRO_COUNT];
static lv_obj_t *d_img[MACRO_COUNT], *d_slash[MACRO_COUNT], *d_dot[MACRO_COUNT], *d_lbl[MACRO_COUNT];
static lv_obj_t *d_overlay, *d_overlay_ip;
static MacroSlot s_macrosCache[MACRO_COUNT];
static const uint8_t *s_macroIconPtrs[MACRO_COUNT] = {nullptr};
static uint8_t s_macroIconMask = 0;
static uint8_t s_macroActiveMask = 0;
static lv_img_dsc_t s_macroIconDsc[MACRO_COUNT];
static const lv_point_t s_slashPts[2] = {{5, 5}, {31, 31}};

// Crypto & FX Tickers (SCR_TICKER)
static lv_obj_t *tk_cards[TICKER_COUNT], *tk_dot[TICKER_COUNT], *tk_sym[TICKER_COUNT];
static lv_obj_t *tk_price[TICKER_COUNT], *tk_chgBg[TICKER_COUNT], *tk_chg[TICKER_COUNT];
static TickerData s_tickersCache;

// Bongo Cat Mascot (SCR_MASCOT)
struct MascotSkin { uint32_t ear, face, paw, cheek; };
static const MascotSkin MC_SKINS[] = {
    {0xF5EFE6, 0xF5EFE6, 0xF5EFE6, 0xF38BA8}, // Classic Cream
    {0xF5B971, 0xFAD4A5, 0xF5B971, 0xF38BA8}, // Ginger
    {0x313244, 0xE6EAF5, 0x313244, 0xF38BA8}, // Tuxedo
    {0xF5C2E7, 0xFCE4F5, 0xF5C2E7, 0xF38BA8}, // Sakura
    {0x94E2D5, 0xD2F5EE, 0x94E2D5, 0xF38BA8}, // Cyber Mint
};
static const uint8_t MC_SKIN_COUNT = sizeof(MC_SKINS) / sizeof(MC_SKINS[0]);

static lv_obj_t *mc_head, *mc_ear_l, *mc_ear_r, *mc_face, *mc_ck_l, *mc_ck_r, *mc_eyes;
static lv_obj_t *mc_hp, *mc_paw_l, *mc_paw_r, *mc_keys[8], *mc_kbGlow, *mc_steam, *mc_treat;
static lv_obj_t *mc_fx, *mc_lvl, *mc_xpbar, *mc_mood, *mc_sub;
static bool s_mcOnline = false, s_mcMusic = false;
static float s_mcLoad = 0.0f, s_mcCpu = 0.0f, s_mcGpu = -1.0f;
static char s_mcTrack[36] = "";
static uint32_t s_mcPetUntil = 0, s_mcFeedUntil = 0, s_mcBongoUntil = 0;
static uint32_t s_mcPetCount = 0;
static uint16_t s_mcXp = 4;
static uint8_t s_mcSkin = 0;
static uint8_t s_mcFrame = 0;

static int s_wxLastCode = -1, s_wxLastDay = -1;
static int s_tickLastSec = -1, s_tickLastMin = -1;

static int s_returnScreen = -1;
static uint32_t rankColor(int tier);

static uint32_t s_valUpdatedMs = 0;
static bool s_valHasUpdate = false;
static bool s_valBusy = false;
static char s_valError[48] = "";

static void initStyles() {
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
    s_th = themeResolve(s_curTheme, s_curCustom);

    lv_style_set_bg_color(&st_card, COL(s_th.base));
    lv_style_set_bg_opa(&st_card, LV_OPA_COVER);
    lv_style_set_border_color(&st_card, COL(s_th.surface0));
    lv_style_set_border_width(&st_card, 0);  // flat cards: rounded, bordered ones cost 20-35% of a redraw
    lv_style_set_radius(&st_card, 0);
    lv_style_set_pad_all(&st_card, 8);

    lv_style_set_bg_opa(&st_tab, LV_OPA_TRANSP);
    lv_style_set_radius(&st_tab, 9);
    lv_style_set_text_color(&st_tab, COL(s_th.overlay0));
    lv_style_set_text_font(&st_tab, F12);
    lv_style_set_text_letter_space(&st_tab, 0);

    lv_style_set_bg_opa(&st_tab_checked, LV_OPA_20);
    lv_style_set_border_width(&st_tab_checked, 1);
    lv_style_set_border_opa(&st_tab_checked, LV_OPA_50);

    lv_style_set_bg_color(&st_bar_bg, COL(s_th.surface0));
    lv_style_set_bg_opa(&st_bar_bg, LV_OPA_COVER);
    lv_style_set_radius(&st_bar_bg, LV_RADIUS_CIRCLE);
    lv_style_set_anim_time(&st_bar_bg, 700);

    lv_style_set_bg_opa(&st_bar_ind, LV_OPA_COVER);
    lv_style_set_radius(&st_bar_ind, LV_RADIUS_CIRCLE);
}

static lv_obj_t *mkBox(lv_obj_t *parent) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static lv_obj_t *mkCard(lv_obj_t *parent, int x, int y, int w, int h) {
    lv_obj_t *o = mkBox(parent);
    lv_obj_add_style(o, &st_card, 0);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    return o;
}

static lv_obj_t *mkLabel(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *text) {
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, COL(color), 0);
    lv_label_set_text(l, text);
    return l;
}

static lv_obj_t *mkBar(lv_obj_t *parent, int w, int h, uint32_t c1, uint32_t c2) {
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

static void fmtTemp(char *buf, size_t n, float t, bool withSign = true) {
    long v = lroundf(t);
    if (v == 0) snprintf(buf, n, "0\xC2\xB0");
    else if (withSign) snprintf(buf, n, "%+ld\xC2\xB0", v);
    else snprintf(buf, n, "%ld\xC2\xB0", v);
}

enum WxKind { WX_CLEAR, WX_PARTLY, WX_CLOUDY, WX_FOG, WX_DRIZZLE, WX_RAIN, WX_SNOW, WX_THUNDER };

static WxKind wxKind(int code) {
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

static lv_obj_t *circle(lv_obj_t *p, int x, int y, int d, uint32_t color, lv_opa_t opa = LV_OPA_COVER) {
    lv_obj_t *o = mkBox(p);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, d, d);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(o, COL(color), 0);
    lv_obj_set_style_bg_opa(o, opa, 0);
    return o;
}

static lv_obj_t *pill(lv_obj_t *p, int x, int y, int w, int h, uint32_t color) {
    lv_obj_t *o = mkBox(p);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(o, COL(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    return o;
}

static void drawSun(lv_obj_t *box, int x, int y, int d) {
    lv_obj_t *s = circle(box, x, y, d, s_th.yellow);
    int halo = d >= 20 ? 3 : 1;
    lv_obj_set_style_outline_color(s, COL(s_th.yellow), 0);
    lv_obj_set_style_outline_width(s, halo, 0);
    lv_obj_set_style_outline_pad(s, halo, 0);
    lv_obj_set_style_outline_opa(s, LV_OPA_30, 0);
}

static void drawMoon(lv_obj_t *box, int x, int y, int d) {
    circle(box, x, y, d, s_th.lavender);
    circle(box, x + d / 3, y - d / 6, d, s_th.base);
}

static void drawCloud(lv_obj_t *box, int x, int y, int w, uint32_t color) {
    int h = w * 38 / 100;
    circle(box, x + w * 12 / 100, y - h * 55 / 100, w * 45 / 100, color);
    circle(box, x + w * 34 / 100, y - h * 95 / 100, w * 58 / 100, color);
    pill(box, x, y, w, h, color);
}

static lv_point_t s_bolt[2][4];

static void drawBolt(lv_obj_t *box, int x, int y, int s, int slot) {
    lv_point_t *pt = s_bolt[slot];
    pt[0] = {(lv_coord_t)(s * 6 / 10), 0};
    pt[1] = {(lv_coord_t)(s * 2 / 10), (lv_coord_t)(s * 5 / 10)};
    pt[2] = {(lv_coord_t)(s * 5 / 10), (lv_coord_t)(s * 5 / 10)};
    pt[3] = {(lv_coord_t)(s * 3 / 10), (lv_coord_t)(s)};
    lv_obj_t *l = lv_line_create(box);
    lv_line_set_points(l, pt, 4);
    lv_obj_set_style_line_width(l, s >= 16 ? 3 : 2, 0);
    lv_obj_set_style_line_color(l, COL(s_th.yellow), 0);
    lv_obj_set_style_line_rounded(l, true, 0);
    lv_obj_set_pos(l, x, y);
}

static void drawWeatherIcon(lv_obj_t *box, int code, bool day, int sz) {
    lv_obj_clean(box);
    WxKind k = wxKind(code);
    int cw = sz * 82 / 100;
    int cx = (sz - cw) / 2;
    int cy = sz * 50 / 100;
    uint32_t cloudCol = (k == WX_CLOUDY || k == WX_FOG) ? s_th.subtext0 : s_th.text;
    if (k == WX_RAIN || k == WX_THUNDER) cloudCol = s_th.surface2;

    switch (k) {
        case WX_CLEAR:
            if (day) drawSun(box, sz * 18 / 100, sz * 18 / 100, sz * 64 / 100);
            else drawMoon(box, sz * 18 / 100, sz * 18 / 100, sz * 64 / 100);
            break;
        case WX_PARTLY:
            if (day) drawSun(box, sz * 42 / 100, sz * 6 / 100, sz * 46 / 100);
            else drawMoon(box, sz * 42 / 100, sz * 6 / 100, sz * 46 / 100);
            drawCloud(box, cx - sz / 20, cy + sz / 10, cw * 85 / 100, s_th.text);
            break;
        case WX_CLOUDY:
            drawCloud(box, cx + sz / 8, cy - sz / 10, cw * 70 / 100, s_th.surface2);
            drawCloud(box, cx, cy + sz / 12, cw * 85 / 100, cloudCol);
            break;
        case WX_FOG: {
            int lh = sz >= 30 ? 4 : 2;
            for (int i = 0; i < 3; ++i) {
                int w = sz * (i == 1 ? 80 : 62) / 100;
                pill(box, (sz - w) / 2 + (i == 2 ? sz / 10 : 0), sz * 28 / 100 + i * (lh + sz / 8), w, lh,
                     s_th.subtext0);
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
                        circle(box, x, baseY + (i % 2) * sz / 10, d, s_th.text);
                    } else {
                        int dw = sz >= 30 ? 3 : 2;
                        pill(box, x, baseY + (i % 2) * sz / 12, dw, sz * 18 / 100, s_th.blue);
                    }
                }
            }
            break;
        }
    }
}

static void tabsSync(int idx) {
    for (int i = 0; i < s_visCount; ++i) {
        if (!tabs[i]) continue;
        if (i == idx) {
            lv_obj_add_state(tabs[i], LV_STATE_CHECKED);
            lv_obj_scroll_to_view(tabs[i], LV_ANIM_ON);
        } else {
            lv_obj_clear_state(tabs[i], LV_STATE_CHECKED);
        }
    }
}

static int activeTile() {
    if (s_visCount <= 1) return 0;
    lv_obj_t *t = lv_tileview_get_tile_act(tv);
    int idx = t ? lv_obj_get_x(t) / s_scrW : (lv_obj_get_scroll_x(tv) + s_scrW / 2) / s_scrW;
    return constrain(idx, 0, s_visCount - 1);
}

static uint8_t activeScreen() {
    return s_visScreens[activeTile()];
}

static void ensureTiles(int cur);

static void goTile(int idx) {
    if (idx < 0 || idx >= s_visCount || idx == activeTile()) return;
    ensureTiles(idx);  // build the target before the jump, so it never shows empty
    lv_obj_set_tile_id(tv, idx, 0, LV_ANIM_OFF);
    tabsSync(idx);
    ensureTiles(idx);
}

static void onTabClick(lv_event_t *e) {
    goTile((int)(intptr_t)lv_event_get_user_data(e));
}

static void onTileChanged(lv_event_t *) {
    int cur = activeTile();
    tabsSync(cur);
    ensureTiles(cur);
}

static lv_timer_t *s_ipTimer = nullptr;

static void hideIpCb(lv_timer_t *) {
    lv_obj_add_flag(sb_ip, LV_OBJ_FLAG_HIDDEN);
    s_ipTimer = nullptr;
}

static void onWifiTap(lv_event_t *) {
    lv_label_set_text(sb_ip, s_ipText[0] ? s_ipText : T(S_NO_WIFI));
    lv_obj_clear_flag(sb_ip, LV_OBJ_FLAG_HIDDEN);
    if (s_ipTimer) {
        lv_timer_reset(s_ipTimer);
    } else {
        s_ipTimer = lv_timer_create(hideIpCb, IP_POPUP_MS, nullptr);
        lv_timer_set_repeat_count(s_ipTimer, 1);
    }
}

static void buildStatusBar(lv_obj_t *scr) {
    lv_obj_t *bar = mkBox(scr);
    lv_obj_set_size(bar, s_scrW, STATUS_H);
    lv_obj_set_style_bg_color(bar, COL(s_th.mantle), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(bar, COL(s_th.surface0), 0);
    lv_obj_set_style_border_width(bar, 1, 0);

    lv_obj_t *hit = mkBox(bar);
    lv_obj_set_size(hit, s_portrait ? 96 : 110, STATUS_H);
    lv_obj_add_flag(hit, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(hit, onWifiTap, LV_EVENT_CLICKED, nullptr);

    sb_wifi = mkLabel(hit, F14, s_th.yellow, LV_SYMBOL_WIFI);
    lv_obj_align(sb_wifi, LV_ALIGN_LEFT_MID, 8, 0);

    sb_ip = mkLabel(hit, F12, s_th.subtext0, "");
    lv_obj_align(sb_ip, LV_ALIGN_LEFT_MID, 30, 0);
    lv_obj_add_flag(sb_ip, LV_OBJ_FLAG_HIDDEN);

    sb_time = mkLabel(bar, F14, s_th.text, "--:--");
    lv_obj_align(sb_time, LV_ALIGN_CENTER, 0, 0);

    sb_pc = mkLabel(bar, F12, s_th.overlay0, T(S_PC_OFF));
    lv_obj_set_style_bg_color(sb_pc, COL(s_th.surface0), 0);
    lv_obj_set_style_bg_opa(sb_pc, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(sb_pc, 6, 0);
    lv_obj_set_style_pad_hor(sb_pc, 6, 0);
    lv_obj_set_style_pad_ver(sb_pc, 1, 0);
    lv_obj_align(sb_pc, LV_ALIGN_RIGHT_MID, -5, 0);
}

static void buildTabs(lv_obj_t *scr) {
    bool scrollTabs = s_visCount > (s_portrait ? 4 : 5);
    lv_obj_t *bar = mkBox(scr);
    lv_obj_set_size(bar, s_scrW, TABS_H);
    lv_obj_set_pos(bar, 0, s_scrH - TABS_H);
    lv_obj_set_style_bg_color(bar, COL(s_th.mantle), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_color(bar, COL(s_th.surface0), 0);
    lv_obj_set_style_border_width(bar, 1, 0);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    if (scrollTabs) {
        lv_obj_add_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scroll_dir(bar, LV_DIR_HOR);
        lv_obj_set_scrollbar_mode(bar, LV_SCROLLBAR_MODE_OFF);
        lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_hor(bar, 5, 0);
        lv_obj_set_style_pad_column(bar, 4, 0);
    } else {
        lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    }

    const char *namesLand[SCREEN_COUNT] = {
        T(S_TAB_WEATHER), T(S_TAB_PC), T(S_TAB_VALORANT), T(S_TAB_LIVE),
        T(S_TAB_MEDIA), T(S_TAB_DECK), T(S_TAB_TICKER), T(S_TAB_MASCOT),
    };
    const char *namesPort[SCREEN_COUNT] = {
        LV_SYMBOL_HOME, T(S_TAB_PC), "VAL", "LIVE",
        LV_SYMBOL_AUDIO, T(S_TAB_DECK), "$", T(S_TAB_MASCOT),
    };
    const char **names = s_portrait ? namesPort : namesLand;
    const uint32_t accents[SCREEN_COUNT] = {
        s_th.blue, s_th.mauve, s_th.red, s_th.peach,
        s_th.teal, s_th.yellow, s_th.green, s_th.lavender,
    };
    int padH = scrollTabs ? 8 : (s_portrait ? (s_visCount <= 4 ? 9 : 7) : (s_visCount <= 4 ? 8 : 5));
    for (int i = 0; i < s_visCount; ++i) {
        uint8_t sid = s_visScreens[i];
        lv_obj_t *b = lv_btn_create(bar);
        lv_obj_remove_style_all(b);
        lv_obj_add_style(b, &st_tab, 0);
        lv_obj_add_style(b, &st_tab_checked, LV_STATE_CHECKED);
        lv_obj_set_style_bg_color(b, COL(accents[sid]), LV_STATE_CHECKED);
        lv_obj_set_style_border_color(b, COL(accents[sid]), LV_STATE_CHECKED);
        lv_obj_set_style_text_color(b, COL(accents[sid]), LV_STATE_CHECKED);
        lv_obj_set_style_bg_opa(b, LV_OPA_10, LV_STATE_PRESSED);
        lv_obj_set_style_bg_color(b, COL(s_th.text), LV_STATE_PRESSED);
        lv_obj_set_size(b, LV_SIZE_CONTENT, 24);
        lv_obj_set_style_pad_hor(b, padH, 0);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, names[sid]);
        lv_label_set_recolor(l, true);
        lv_obj_center(l);
        if (sid == SCR_LIVE) tab_live_lbl = l;
        lv_obj_add_event_cb(b, onTabClick, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        tabs[i] = b;
    }
    tabsSync(0);
}

static void buildWeather(lv_obj_t *tile) {
    if (s_portrait) {
        lv_obj_t *c = mkCard(tile, 5, 5, 230, 108);
        w_city = mkLabel(c, F12, s_th.subtext0, LV_SYMBOL_GPS " ---");
        lv_obj_set_width(w_city, 212);
        lv_label_set_long_mode(w_city, LV_LABEL_LONG_DOT);
        lv_obj_align(w_city, LV_ALIGN_TOP_LEFT, 0, -2);

        w_clock = mkLabel(c, &lv_font_montserrat_44, s_th.text, "--:--");
        lv_obj_set_style_text_letter_space(w_clock, -1, 0);
        lv_obj_align(w_clock, LV_ALIGN_TOP_MID, 0, 14);

        w_secbar = mkBar(c, 150, 4, s_th.blue, s_th.sky);
        lv_bar_set_range(w_secbar, 0, 59);
        lv_obj_align(w_secbar, LV_ALIGN_TOP_MID, 0, 64);

        w_wday = mkLabel(c, F14, s_th.yellow, "---");
        lv_obj_align(w_wday, LV_ALIGN_BOTTOM_LEFT, 2, 2);

        w_date = mkLabel(c, F12, s_th.subtext0, "--");
        lv_obj_align(w_date, LV_ALIGN_BOTTOM_RIGHT, -2, 1);

        lv_obj_t *n = mkCard(tile, 5, 118, 230, 68);
        w_temp = mkLabel(n, &lv_font_montserrat_28, s_th.text, "--\xC2\xB0");
        lv_obj_align(w_temp, LV_ALIGN_TOP_LEFT, 0, -4);
        w_feels = mkLabel(n, F12, s_th.subtext0, "");
        lv_obj_set_width(w_feels, 102);
        lv_label_set_long_mode(w_feels, LV_LABEL_LONG_DOT);
        lv_obj_align(w_feels, LV_ALIGN_TOP_LEFT, 74, 4);
        w_meta = mkLabel(n, F12, s_th.subtext0, "");
        lv_obj_set_width(w_meta, 210);
        lv_label_set_long_mode(w_meta, LV_LABEL_LONG_DOT);
        lv_label_set_recolor(w_meta, true);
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
                lv_obj_set_style_border_color(col, COL(s_th.surface0), 0);
                lv_obj_set_style_border_width(col, 1, 0);
            }
            f_day[i] = mkLabel(col, F12, s_th.subtext0, "---");
            lv_obj_align(f_day[i], LV_ALIGN_TOP_MID, 0, 0);
            f_icon[i] = mkBox(col);
            lv_obj_set_size(f_icon[i], 20, 20);
            lv_obj_align(f_icon[i], LV_ALIGN_TOP_MID, 0, 15);
            f_temp[i] = mkLabel(col, F12, s_th.text, "--");
            lv_label_set_recolor(f_temp[i], true);
            lv_obj_align(f_temp[i], LV_ALIGN_BOTTOM_MID, 0, 2);
        }
        return;
    }

    lv_obj_t *c = mkCard(tile, 7, 7, 150, 170);
    w_city = mkLabel(c, F12, s_th.subtext0, LV_SYMBOL_GPS " ---");
    lv_obj_set_width(w_city, 134);
    lv_label_set_long_mode(w_city, LV_LABEL_LONG_DOT);
    lv_obj_align(w_city, LV_ALIGN_TOP_LEFT, 0, 0);

    w_clock = mkLabel(c, &lv_font_montserrat_44, s_th.text, "--:--");
    lv_obj_set_style_text_letter_space(w_clock, -1, 0);
    lv_obj_align(w_clock, LV_ALIGN_TOP_MID, 0, 22);

    w_secbar = mkBar(c, 112, 4, s_th.blue, s_th.sky);
    lv_bar_set_range(w_secbar, 0, 59);
    lv_obj_align(w_secbar, LV_ALIGN_TOP_MID, 0, 76);

    w_wday = mkLabel(c, F16, s_th.yellow, "---");
    lv_obj_align(w_wday, LV_ALIGN_TOP_MID, 0, 94);

    w_date = mkLabel(c, F12, s_th.subtext0, "--");
    lv_obj_align(w_date, LV_ALIGN_TOP_MID, 0, 118);

    lv_obj_t *n = mkCard(tile, 163, 7, 150, 82);
    w_temp = mkLabel(n, &lv_font_montserrat_28, s_th.text, "--\xC2\xB0");
    lv_obj_align(w_temp, LV_ALIGN_TOP_LEFT, 0, -4);
    w_feels = mkLabel(n, F12, s_th.subtext0, "");
    lv_obj_set_width(w_feels, 96);
    lv_label_set_long_mode(w_feels, LV_LABEL_LONG_DOT);
    lv_obj_align(w_feels, LV_ALIGN_TOP_LEFT, 0, 28);
    w_meta = mkLabel(n, F12, s_th.subtext0, "");
    lv_obj_set_width(w_meta, 132);
    lv_label_set_long_mode(w_meta, LV_LABEL_LONG_DOT);
    lv_label_set_recolor(w_meta, true);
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
            lv_obj_set_style_border_color(col, COL(s_th.surface0), 0);
            lv_obj_set_style_border_width(col, 1, 0);
        }
        f_day[i] = mkLabel(col, F12, s_th.subtext0, "---");
        lv_obj_align(f_day[i], LV_ALIGN_TOP_MID, 0, 0);
        f_icon[i] = mkBox(col);
        lv_obj_set_size(f_icon[i], 20, 20);
        lv_obj_align(f_icon[i], LV_ALIGN_TOP_MID, 0, 19);
        f_temp[i] = mkLabel(col, F12, s_th.text, "--");
        lv_label_set_recolor(f_temp[i], true);
        lv_obj_align(f_temp[i], LV_ALIGN_TOP_MID, 0, 46);
    }
}

static void onRefresh(lv_event_t *) {
    stateLock();
    g_state.forceValorant = true;
    stateUnlock();
    s_valBusy = true;
    lv_obj_clear_flag(v_spin, LV_OBJ_FLAG_HIDDEN);
}

static void buildBadge(lv_obj_t *card) {
    lv_obj_t *wrap = mkBox(card);
    lv_obj_set_size(wrap, 54, 54);
    lv_obj_align(wrap, s_portrait ? LV_ALIGN_TOP_LEFT : LV_ALIGN_LEFT_MID, -4, s_portrait ? -2 : 0);

    v_badge = mkBox(wrap);
    lv_obj_set_size(v_badge, 44, 44);
    lv_obj_center(v_badge);
    lv_obj_set_style_radius(v_badge, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(v_badge, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(v_badge, COL(s_th.surface0), 0);
    lv_obj_set_style_bg_grad_color(v_badge, COL(s_th.mantle), 0);
    lv_obj_set_style_bg_grad_dir(v_badge, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_border_width(v_badge, 2, 0);
    lv_obj_set_style_border_color(v_badge, COL(s_th.surface1), 0);
    lv_obj_set_style_outline_width(v_badge, 2, 0);
    lv_obj_set_style_outline_pad(v_badge, 2, 0);
    lv_obj_set_style_outline_opa(v_badge, LV_OPA_30, 0);
    lv_obj_set_style_outline_color(v_badge, COL(s_th.surface1), 0);

    v_badge_txt = mkLabel(v_badge, F14, s_th.subtext0, "--");
    lv_obj_align(v_badge_txt, LV_ALIGN_CENTER, 0, -5);
    for (int i = 0; i < 3; ++i) {
        v_pips[i] = circle(v_badge, 0, 0, 5, s_th.surface1);
        lv_obj_align(v_pips[i], LV_ALIGN_CENTER, (i - 1) * 8, 10);
    }

    v_badge_img = lv_img_create(wrap);
    lv_obj_set_size(v_badge_img, ICON_BIG, ICON_BIG);
    lv_obj_center(v_badge_img);
    lv_obj_add_flag(v_badge_img, LV_OBJ_FLAG_HIDDEN);

    v_spin = lv_spinner_create(wrap, 900, 70);
    lv_obj_set_size(v_spin, 54, 54);
    lv_obj_center(v_spin);
    lv_obj_set_style_arc_width(v_spin, 3, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(v_spin, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_width(v_spin, 3, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(v_spin, COL(s_th.red), LV_PART_INDICATOR);
    lv_obj_clear_flag(v_spin, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(v_spin, LV_OBJ_FLAG_HIDDEN);
}

static void setBadge(int tier) {
    if (const lv_img_dsc_t *img = iconGet(tier, ICON_BIG)) {
        lv_img_set_src(v_badge_img, img);
        lv_obj_clear_flag(v_badge_img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(v_badge, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_add_flag(v_badge_img, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(v_badge, LV_OBJ_FLAG_HIDDEN);
    static const char *codes[] = {"IRN", "BRZ", "SLV", "GLD", "PLT", "DIA", "ASC", "IMM"};
    uint32_t c = rankColor(tier);
    const char *code = "--";
    int division = 0;
    if (tier >= 3 && tier <= 26) {
        code = codes[(tier - 3) / 3];
        division = (tier - 3) % 3 + 1;
    } else if (tier >= MAX_VAL_TIER) {
        code = "RAD";
    }
    lv_label_set_text(v_badge_txt, code);
    lv_obj_set_style_text_color(v_badge_txt, COL(c), 0);
    lv_obj_set_style_border_color(v_badge, COL(c), 0);
    lv_obj_set_style_outline_color(v_badge, COL(c), 0);
    lv_obj_set_style_bg_color(v_badge, lv_color_mix(COL(c), COL(s_th.base), 70), 0);
    for (int i = 0; i < 3; ++i) {
        if (division == 0) lv_obj_add_flag(v_pips[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_clear_flag(v_pips[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_color(v_pips[i], COL(i < division ? c : s_th.surface1), 0);
    }

    lv_obj_align(v_badge_txt, LV_ALIGN_CENTER, 0, division ? -5 : 0);
}

static lv_obj_t *metricCard(lv_obj_t *tile, int x, int y, int w, int h, const char *title, lv_obj_t **value) {
    lv_obj_t *c = mkCard(tile, x, y, w, h);
    lv_obj_set_style_pad_all(c, 5, 0);
    lv_obj_set_style_pad_left(c, s_portrait ? 7 : 10, 0);
    lv_obj_t *t = mkLabel(c, F12, s_th.subtext0, title);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, -1);
    *value = mkLabel(c, s_portrait ? F16 : F20, s_th.text, "--");
    lv_obj_align(*value, LV_ALIGN_BOTTOM_LEFT, 0, 2);
    return c;
}

static lv_obj_t *mkOverlay(lv_obj_t *tile, uint32_t accent, const char *icon, const char *title,
                           lv_obj_t **ipLabel, const char *hint) {
    int ow = s_scrW - 10, oh = s_workH - 10, tw = ow - 20;
    lv_obj_t *o = mkCard(tile, 5, 5, ow, oh);
    lv_obj_set_style_border_color(o, COL(accent), 0);
    lv_obj_set_style_border_opa(o, LV_OPA_40, 0);
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(o, 6, 0);

    lv_obj_t *ic = mkLabel(o, &lv_font_montserrat_28, accent, icon);
    lv_obj_set_style_pad_bottom(ic, 2, 0);
    lv_obj_t *tl = mkLabel(o, s_portrait ? F16 : F20, s_th.text, title);
    lv_obj_set_width(tl, tw);
    lv_label_set_long_mode(tl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(tl, LV_TEXT_ALIGN_CENTER, 0);
    *ipLabel = mkLabel(o, F14, s_th.blue, "Open http://...");
    lv_obj_set_width(*ipLabel, tw);
    lv_label_set_long_mode(*ipLabel, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(*ipLabel, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *h = mkLabel(o, F12, s_th.subtext0, hint);
    lv_obj_set_width(h, tw);
    lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_CENTER, 0);
    return o;
}

static void closeChartCb(lv_event_t *) {
    if (s_chartBox) {
        lv_obj_del(s_chartBox);
        s_chartBox = nullptr;
    }
}

static lv_obj_t *openChartModal(uint32_t borderCol, const char *title, const char *rightTxt, uint32_t rightCol) {
    if (s_chartBox) {
        lv_obj_del(s_chartBox);
        s_chartBox = nullptr;
    }
    s_chartBox = mkCard(lv_layer_top(), 0, 0, s_scrW - 14, s_scrH - 22);
    lv_obj_center(s_chartBox);
    lv_obj_set_style_pad_all(s_chartBox, 10, 0);
    lv_obj_set_style_border_color(s_chartBox, COL(borderCol), 0);
    lv_obj_set_style_border_width(s_chartBox, 2, 0);
    lv_obj_set_style_shadow_color(s_chartBox, COL(0x000000), 0);
    lv_obj_set_style_shadow_width(s_chartBox, 28, 0);
    lv_obj_set_style_shadow_opa(s_chartBox, LV_OPA_80, 0);
    lv_obj_add_flag(s_chartBox, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_chartBox, closeChartCb, LV_EVENT_CLICKED, nullptr);

    lv_obj_t *t = mkLabel(s_chartBox, s_portrait ? F12 : F14, s_th.text, title);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, -2);
    if (rightTxt && rightTxt[0]) {
        lv_obj_t *r = mkLabel(s_chartBox, s_portrait ? F12 : F14, rightCol, rightTxt);
        lv_label_set_recolor(r, true);
        lv_obj_align(r, LV_ALIGN_TOP_RIGHT, 0, -2);
    }
    lv_obj_t *hint = mkLabel(s_chartBox, F12, s_th.overlay0, T(S_TAP_CLOSE));
    lv_obj_align(hint, LV_ALIGN_BOTTOM_RIGHT, 0, 2);
    return s_chartBox;
}

static void addChartAxes(lv_obj_t *box, int chX, int chY, int chW, int chH,
                         const char *yTop, const char *yMid, const char *yBot,
                         const char *xLeft, const char *xMid, const char *xRight) {
    const char *yLbls[3] = {yTop, yMid, yBot};
    int yPos[3] = {chY - 2, chY + chH / 2 - 7, chY + chH - 13};
    for (int i = 0; i < 3; ++i) {
        lv_obj_t *yl = mkLabel(box, F12, s_th.overlay0, yLbls[i]);
        lv_obj_set_width(yl, chX - 5);
        lv_obj_set_style_text_align(yl, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_pos(yl, 0, yPos[i]);
    }
    int xy = chY + chH + 2;
    lv_obj_t *xl = mkLabel(box, F12, s_th.overlay0, xLeft);
    lv_obj_set_pos(xl, chX, xy);
    if (xMid && xMid[0]) {
        lv_obj_t *xm = mkLabel(box, F12, s_th.overlay0, xMid);
        lv_obj_set_width(xm, 44);
        lv_obj_set_style_text_align(xm, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(xm, chX + chW / 2 - 22, xy);
    }
    lv_obj_t *xr = mkLabel(box, F12, s_th.overlay0, xRight);
    lv_obj_set_width(xr, 44);
    lv_obj_set_style_text_align(xr, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_pos(xr, chX + chW - 44, xy);
}

static void fmtSigned(char *buf, size_t n, int v) {
    if (v > 0) snprintf(buf, n, "+%d", v);
    else snprintf(buf, n, "%d", v);
}

static int roundDownStep(int v, int step) {
    return (v >= 0) ? (v / step) * step : ((v - step + 1) / step) * step;
}

static int roundUpStep(int v, int step) {
    return (v <= 0) ? (v / step) * step : ((v + step - 1) / step) * step;
}

static lv_obj_t *createStyledChart(lv_obj_t *parent, int x, int y, int w, int h,
                                   int pointCount, int yMin, int yMax, int dotSize) {
    lv_obj_t *ch = lv_chart_create(parent);
    lv_obj_set_size(ch, w, h);
    lv_obj_set_pos(ch, x, y);
    lv_obj_clear_flag(ch, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(ch, COL(s_th.mantle), 0);
    lv_obj_set_style_border_color(ch, COL(s_th.surface0), 0);
    lv_obj_set_style_border_width(ch, 1, 0);
    lv_obj_set_style_radius(ch, 8, 0);
    lv_obj_set_style_line_color(ch, COL(s_th.surface0), LV_PART_MAIN);
    lv_obj_set_style_size(ch, dotSize, LV_PART_INDICATOR);
    lv_obj_set_style_line_width(ch, 2, LV_PART_ITEMS);
    lv_chart_set_type(ch, LV_CHART_TYPE_LINE);
    lv_chart_set_div_line_count(ch, 3, 4);
    lv_chart_set_point_count(ch, pointCount);
    lv_chart_set_range(ch, LV_CHART_AXIS_PRIMARY_Y, yMin, yMax);
    return ch;
}

static void onShowRrChart(lv_event_t *) {
    ValorantData v;
    stateLock();
    v = g_state.val;
    stateUnlock();

    char deltaBuf[24] = "";
    uint32_t col = v.actDelta > 0 ? s_th.green : v.actDelta < 0 ? s_th.red : s_th.subtext0;
    if (v.rrHistN > 0) {
        if (v.actDelta == 0) snprintf(deltaBuf, sizeof(deltaBuf), "0 RR");
        else snprintf(deltaBuf, sizeof(deltaBuf), "%+d RR", (int)v.actDelta);
    }
    lv_obj_t *box = openChartModal(s_th.red, T(S_CHART_RR_TITLE), deltaBuf, col);

    if (v.rrHistN < 2) {
        lv_obj_t *em = mkLabel(box, F14, s_th.subtext0, T(S_CHART_RR_EMPTY));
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

    int inW = s_scrW - 38;
    int inH = s_scrH - 46;
    int chX = 38, chY = 22, chW = inW - chX, chH = inH - 54;

    lv_obj_t *ch = createStyledChart(box, chX, chY, chW, chH, v.rrHistN, yMin, yMax, 4);
    lv_chart_series_t *ser = lv_chart_add_series(ch, COL(col), LV_CHART_AXIS_PRIMARY_Y);
    for (int i = 0; i < v.rrHistN; ++i) ser->y_points[i] = rel[i];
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
    lv_obj_t *sl = mkLabel(box, F12, s_th.subtext0, sub);
    lv_obj_align(sl, LV_ALIGN_BOTTOM_LEFT, 0, 2);
}

static void fmtSecAgo(char *buf, size_t n, int sec) {
    if (sec >= 60 && sec % 60 == 0) snprintf(buf, n, "-%dm", sec / 60);
    else snprintf(buf, n, "-%ds", sec);
}

static void onShowTempChart(lv_event_t *) {
    TempHistory th;
    stateLock();
    th = g_state.tempHist;
    stateUnlock();

    int n = th.count;
    int lastCpu = 0, lastGpu = 0, maxCpu = 0, maxGpu = 0;
    if (n > 0) {
        int lastIdx = (th.head + TEMP_HIST_LEN - 1) % TEMP_HIST_LEN;
        lastCpu = th.cpu[lastIdx];
        lastGpu = th.gpu[lastIdx];
    }
    char leg[72], cStr[12], gStr[12];
    if (lastCpu > 0) snprintf(cStr, sizeof(cStr), "%d\xC2\xB0", lastCpu);
    else strlcpy(cStr, "--", sizeof(cStr));
    if (lastGpu > 0) snprintf(gStr, sizeof(gStr), "%d\xC2\xB0", lastGpu);
    else strlcpy(gStr, "--", sizeof(gStr));
    snprintf(leg, sizeof(leg), "#%06lx CPU %s#  #%06lx GPU %s#",
             (unsigned long)s_th.sky, cStr, (unsigned long)s_th.mauve, gStr);
    const char *tempTitle = s_portrait ? T(S_TEMP) : T(S_CHART_TEMP_TITLE);
    lv_obj_t *box = openChartModal(s_th.sky, tempTitle, n > 0 ? leg : "", s_th.text);

    if (n < 2) {
        lv_obj_t *em = mkLabel(box, F14, s_th.subtext0, T(S_CHART_TEMP_EMPTY));
        lv_obj_center(em);
        return;
    }

    int lo = 100, hi = 40;
    for (int i = 0; i < n; ++i) {
        int idx = (th.head + TEMP_HIST_LEN - n + i) % TEMP_HIST_LEN;
        if (th.cpu[idx] > 0) {
            lo = min(lo, (int)th.cpu[idx]);
            hi = max(hi, (int)th.cpu[idx]);
            maxCpu = max(maxCpu, (int)th.cpu[idx]);
        }
        if (th.gpu[idx] > 0) {
            lo = min(lo, (int)th.gpu[idx]);
            hi = max(hi, (int)th.gpu[idx]);
            maxGpu = max(maxGpu, (int)th.gpu[idx]);
        }
    }
    if (lo > hi) { lo = 30; hi = 90; }
    int yMin = max(20, (lo / 10) * 10 - 10);
    int yMax = min(120, ((hi + 9) / 10) * 10 + 10);
    if (yMax - yMin < 20) yMax = min(120, yMin + 20);
    if (((yMax - yMin) / 10) % 2 != 0 && yMax <= 110) yMax += 10;
    int yMid = (yMin + yMax) / 2;

    int inW = s_scrW - 38;
    int inH = s_scrH - 46;
    int chX = 36, chY = 22, chW = inW - chX, chH = inH - 54;

    lv_obj_t *ch = createStyledChart(box, chX, chY, chW, chH, n, yMin, yMax, 0);
    lv_chart_series_t *sCpu = lv_chart_add_series(ch, COL(s_th.sky), LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_series_t *sGpu = lv_chart_add_series(ch, COL(s_th.mauve), LV_CHART_AXIS_PRIMARY_Y);
    for (int i = 0; i < n; ++i) {
        int idx = (th.head + TEMP_HIST_LEN - n + i) % TEMP_HIST_LEN;
        sCpu->y_points[i] = th.cpu[idx] > 0 ? th.cpu[idx] : LV_CHART_POINT_NONE;
        sGpu->y_points[i] = th.gpu[idx] > 0 ? th.gpu[idx] : LV_CHART_POINT_NONE;
    }
    lv_chart_refresh(ch);

    char yt[12], ym[12], yb[12], xl[12], xm[12];
    snprintf(yt, sizeof(yt), "%d\xC2\xB0", yMax);
    snprintf(ym, sizeof(ym), "%d\xC2\xB0", yMid);
    snprintf(yb, sizeof(yb), "%d\xC2\xB0", yMin);
    int spanSec = max(3, (n - 1) * (int)(TEMP_HIST_INTERVAL_MS / 1000));
    fmtSecAgo(xl, sizeof(xl), spanSec);
    fmtSecAgo(xm, sizeof(xm), spanSec / 2);
    addChartAxes(box, chX, chY, chW, chH, yt, ym, yb, xl, xm, "0s");

    char sub[40], mcStr[12], mgStr[12];
    if (maxCpu > 0) snprintf(mcStr, sizeof(mcStr), "%d\xC2\xB0", maxCpu);
    else strlcpy(mcStr, "--", sizeof(mcStr));
    if (maxGpu > 0) snprintf(mgStr, sizeof(mgStr), "%d\xC2\xB0", maxGpu);
    else strlcpy(mgStr, "--", sizeof(mgStr));
    snprintf(sub, sizeof(sub), "max %s / %s", mcStr, mgStr);
    lv_obj_t *sl = mkLabel(box, F12, s_th.subtext0, sub);
    lv_obj_align(sl, LV_ALIGN_BOTTOM_LEFT, 0, 2);
}

static void buildValorant(lv_obj_t *tile) {
    if (s_portrait) {
        lv_obj_t *c = mkCard(tile, 5, 5, 230, 88);
        lv_obj_set_style_pad_hor(c, 10, 0);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(c, COL(s_th.surface0), LV_STATE_PRESSED);
        lv_obj_add_event_cb(c, onRefresh, LV_EVENT_CLICKED, nullptr);

        buildBadge(c);

        v_rank = mkLabel(c, F20, s_th.text, "---");
        lv_obj_set_width(v_rank, 154);
        lv_label_set_long_mode(v_rank, LV_LABEL_LONG_DOT);
        lv_obj_align(v_rank, LV_ALIGN_TOP_LEFT, 54, -2);

        v_rr = mkLabel(c, F14, s_th.text, "-- / 100");
        lv_label_set_recolor(v_rr, true);
        lv_obj_align(v_rr, LV_ALIGN_TOP_LEFT, 54, 22);

        v_delta = mkLabel(c, F12, s_th.overlay0, "");
        lv_obj_align(v_delta, LV_ALIGN_TOP_RIGHT, 0, 24);

        v_status = mkLabel(c, F12, s_th.overlay0, T(S_WAITING_DATA));
        lv_obj_set_width(v_status, 154);
        lv_label_set_long_mode(v_status, LV_LABEL_LONG_DOT);
        lv_obj_align(v_status, LV_ALIGN_TOP_LEFT, 54, 41);

        v_bar = mkBar(c, 210, 7, s_th.red, s_th.peach);
        lv_obj_align(v_bar, LV_ALIGN_BOTTOM_MID, 0, 0);

        lv_obj_t *mc1 = metricCard(tile, 5, 99, 72, 56, "K/D", &v_kd);
        lv_obj_t *mc2 = metricCard(tile, 84, 99, 72, 56, T(S_HS), &v_hs);
        lv_obj_t *mc3 = metricCard(tile, 163, 99, 72, 56, T(S_WINRATE), &v_wr);
        for (lv_obj_t *mc : {mc1, mc2, mc3}) {
            lv_obj_add_flag(mc, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_bg_color(mc, COL(s_th.surface0), LV_STATE_PRESSED);
            lv_obj_add_event_cb(mc, onShowRrChart, LV_EVENT_CLICKED, nullptr);
        }

        lv_obj_t *s = mkCard(tile, 5, 161, 230, 98);
        lv_obj_set_style_pad_hor(s, 10, 0);
        lv_obj_set_style_pad_ver(s, 8, 0);
        lv_obj_add_flag(s, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(s, COL(s_th.surface0), LV_STATE_PRESSED);
        lv_obj_add_event_cb(s, onShowRrChart, LV_EVENT_CLICKED, nullptr);

        char sessHdr[64];
        snprintf(sessHdr, sizeof(sessHdr), T(S_SESSION), (unsigned long)s_th.overlay0);
        lv_obj_t *st = mkLabel(s, F12, s_th.subtext0, sessHdr);
        lv_label_set_recolor(st, true);
        lv_obj_align(st, LV_ALIGN_TOP_LEFT, 0, -2);
        v_sess = mkLabel(s, F16, s_th.text, "--");
        lv_label_set_recolor(v_sess, true);
        lv_obj_align(v_sess, LV_ALIGN_TOP_LEFT, 0, 18);
        v_sess_rr = mkLabel(s, F16, s_th.overlay0, "");
        lv_obj_align(v_sess_rr, LV_ALIGN_TOP_RIGHT, 0, 18);

        for (int i = 0; i < 5; ++i) {
            v_caps[i] = pill(s, 0, 0, 38, 22, s_th.surface0);
            lv_obj_align(v_caps[i], LV_ALIGN_BOTTOM_LEFT, i * 43, 0);
        }
    } else {
        lv_obj_t *c = mkCard(tile, 5, 5, 310, 72);
        lv_obj_set_style_pad_hor(c, 10, 0);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(c, COL(s_th.surface0), LV_STATE_PRESSED);
        lv_obj_add_event_cb(c, onRefresh, LV_EVENT_CLICKED, nullptr);

        buildBadge(c);

        v_rank = mkLabel(c, F20, s_th.text, "---");
        lv_obj_set_width(v_rank, 162);
        lv_label_set_long_mode(v_rank, LV_LABEL_LONG_DOT);
        lv_obj_align(v_rank, LV_ALIGN_TOP_LEFT, 58, -2);
        v_status = mkLabel(c, F12, s_th.overlay0, T(S_WAITING_DATA));
        lv_obj_set_width(v_status, 140);
        lv_label_set_long_mode(v_status, LV_LABEL_LONG_DOT);
        lv_obj_align(v_status, LV_ALIGN_TOP_LEFT, 58, 22);

        v_rr = mkLabel(c, F16, s_th.text, "-- / 100");
        lv_label_set_recolor(v_rr, true);
        lv_obj_align(v_rr, LV_ALIGN_TOP_RIGHT, 0, 0);
        v_delta = mkLabel(c, F12, s_th.overlay0, "");
        lv_obj_align(v_delta, LV_ALIGN_TOP_RIGHT, 0, 22);

        v_bar = mkBar(c, 232, 7, s_th.red, s_th.peach);
        lv_obj_align(v_bar, LV_ALIGN_BOTTOM_RIGHT, 0, -1);

        lv_obj_t *mc1 = metricCard(tile, 5, 83, 100, 44, "K/D", &v_kd);
        lv_obj_t *mc2 = metricCard(tile, 110, 83, 100, 44, T(S_HS), &v_hs);
        lv_obj_t *mc3 = metricCard(tile, 215, 83, 100, 44, T(S_WINRATE), &v_wr);
        for (lv_obj_t *mc : {mc1, mc2, mc3}) {
            lv_obj_add_flag(mc, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_bg_color(mc, COL(s_th.surface0), LV_STATE_PRESSED);
            lv_obj_add_event_cb(mc, onShowRrChart, LV_EVENT_CLICKED, nullptr);
        }

        lv_obj_t *s = mkCard(tile, 5, 133, 310, 46);
        lv_obj_set_style_pad_hor(s, 10, 0);
        lv_obj_set_style_pad_ver(s, 5, 0);
        lv_obj_add_flag(s, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(s, COL(s_th.surface0), LV_STATE_PRESSED);
        lv_obj_add_event_cb(s, onShowRrChart, LV_EVENT_CLICKED, nullptr);
        char sessHdr[64];
        snprintf(sessHdr, sizeof(sessHdr), T(S_SESSION), (unsigned long)s_th.overlay0);
        lv_obj_t *st = mkLabel(s, F12, s_th.subtext0, sessHdr);
        lv_label_set_recolor(st, true);
        lv_obj_align(st, LV_ALIGN_TOP_LEFT, 0, -3);
        v_sess = mkLabel(s, F16, s_th.text, "--");
        lv_label_set_recolor(v_sess, true);
        lv_obj_align(v_sess, LV_ALIGN_BOTTOM_LEFT, 0, 3);

        for (int i = 0; i < 5; ++i) {
            v_caps[i] = pill(s, 0, 0, 13, 22, s_th.surface0);
            lv_obj_align(v_caps[i], LV_ALIGN_RIGHT_MID, -(4 - i) * 18, 0);
        }
        v_sess_rr = mkLabel(s, F16, s_th.overlay0, "");
        lv_obj_align(v_sess_rr, LV_ALIGN_RIGHT_MID, -98, 0);
    }

    v_overlay = mkOverlay(tile, s_th.red, LV_SYMBOL_SETTINGS, T(S_VAL_NOT_SET), &v_overlay_ip, T(S_VAL_NOT_SET_HINT));
    lv_obj_add_flag(v_overlay, LV_OBJ_FLAG_HIDDEN);
}

static void tierShort(int tier, char *buf, size_t n) {
    static const char *codes[] = {"IR", "BR", "SI", "GO", "PL", "DI", "AS", "IM"};
    if (tier >= 3 && tier <= 26) snprintf(buf, n, "%s%d", codes[(tier - 3) / 3], (tier - 3) % 3 + 1);
    else if (tier >= MAX_VAL_TIER) snprintf(buf, n, "RA");
    else snprintf(buf, n, "-");
}

static const int LIVE_COL_CUR = 68;
static const int LIVE_COL_PEAK = 91;
static const int LIVE_COL_CUR_P = 128;
static const int LIVE_COL_PEAK_P = 152;

static void buildLive(lv_obj_t *tile) {
    int colCur = s_portrait ? LIVE_COL_CUR_P : LIVE_COL_CUR;
    int colPeak = s_portrait ? LIVE_COL_PEAK_P : LIVE_COL_PEAK;

    lv_obj_t *h = mkCard(tile, 5, s_portrait ? 4 : 5, s_scrW - 10, s_portrait ? 38 : 42);
    lv_obj_set_style_pad_hor(h, s_portrait ? 8 : 10, 0);
    lv_obj_set_style_pad_ver(h, 4, 0);
    l_map = mkLabel(h, s_portrait ? F14 : F16, s_th.text, "---");
    lv_obj_set_size(l_map, s_portrait ? 68 : 88, 18);
    lv_label_set_long_mode(l_map, LV_LABEL_LONG_DOT);
    lv_obj_align(l_map, LV_ALIGN_TOP_LEFT, 0, -1);
    l_mode = mkLabel(h, F12, s_th.subtext0, "");
    lv_obj_set_size(l_mode, s_portrait ? 68 : 88, 14);
    lv_label_set_long_mode(l_mode, LV_LABEL_LONG_DOT);
    lv_obj_align(l_mode, LV_ALIGN_BOTTOM_LEFT, 0, 1);

    const lv_font_t *scoreFont = s_portrait ? F20 : &lv_font_montserrat_28;
    l_score_colon = mkLabel(h, scoreFont, s_th.overlay0, ":");
    lv_obj_align(l_score_colon, LV_ALIGN_CENTER, 0, -1);
    l_score_ally = mkLabel(h, scoreFont, s_th.green, "");
    l_score_enemy = mkLabel(h, scoreFont, s_th.red, "");
    lv_obj_add_flag(l_score_colon, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(l_score_ally, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(l_score_enemy, LV_OBJ_FLAG_HIDDEN);
    l_state = mkLabel(h, F12, s_th.red, "");
    lv_label_set_recolor(l_state, true);
    lv_obj_set_style_radius(l_state, 6, 0);
    lv_obj_set_style_bg_opa(l_state, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(l_state, s_portrait ? 5 : 6, 0);
    lv_obj_set_style_pad_ver(l_state, 2, 0);
    lv_obj_align(l_state, LV_ALIGN_RIGHT_MID, 0, 0);

    for (int t = 0; t < 2; ++t) {
        int cx = s_portrait ? 5 : (t == 0 ? 5 : 163);
        int cy = s_portrait ? (t == 0 ? 46 : 156) : 52;
        int cw = s_portrait ? 230 : 152;
        int ch = s_portrait ? (t == 0 ? 107 : 106) : 127;
        lv_obj_t *c = mkCard(tile, cx, cy, cw, ch);
        lv_obj_set_style_pad_hor(c, 6, 0);
        lv_obj_set_style_pad_ver(c, s_portrait ? 2 : 4, 0);
        l_team_title[t] = mkLabel(c, F12, t == 0 ? s_th.green : s_th.red, T(t == 0 ? S_ALLIES : S_ENEMIES));
        lv_obj_align(l_team_title[t], LV_ALIGN_TOP_LEFT, 2, 0);
        lv_label_set_recolor(l_team_title[t], true);
        lv_obj_t *kdh = mkLabel(c, F12, s_th.overlay0, "K/D");
        lv_obj_align(kdh, LV_ALIGN_TOP_RIGHT, -2, 0);
        l_hdr[t][0] = kdh;

        lv_obj_t *ph = mkLabel(c, F12, s_th.overlay0, LV_SYMBOL_UP);
        l_hdr[t][1] = ph;
        lv_obj_set_width(ph, 18);
        lv_obj_set_style_text_align(ph, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(ph, LV_ALIGN_TOP_LEFT, colPeak - 9, 0);

        int rw = s_portrait ? 216 : 138;
        int rh = s_portrait ? 18 : 19;
        int ry0 = s_portrait ? 13 : 16;
        int rstep = s_portrait ? 17 : 20;
        int agentW = s_portrait ? 110 : 52;
        int kdW = s_portrait ? 46 : 34;

        for (int i = 0; i < 5; ++i) {
            LiveRow &r = l_rows[t][i];
            r.row = mkBox(c);
            lv_obj_set_size(r.row, rw, rh);
            lv_obj_set_pos(r.row, 0, ry0 + i * rstep);
            lv_obj_set_style_radius(r.row, 5, 0);
            lv_obj_set_style_bg_color(r.row, COL(s_th.yellow), 0);
            lv_obj_set_style_bg_opa(r.row, LV_OPA_TRANSP, 0);

            r.agent = mkLabel(r.row, F12, s_th.text, "");
            lv_obj_set_size(r.agent, agentW, 15);
            lv_label_set_long_mode(r.agent, LV_LABEL_LONG_DOT);
            lv_obj_align(r.agent, LV_ALIGN_LEFT_MID, 3, 0);

            for (int k = 0; k < 2; ++k) {
                int rx = k == 0 ? colCur : colPeak;
                r.rank[k] = lv_img_create(r.row);
                lv_obj_set_size(r.rank[k], ICON_SMALL, ICON_SMALL);
                lv_obj_align(r.rank[k], LV_ALIGN_LEFT_MID, rx - ICON_SMALL / 2, 0);
                lv_obj_add_flag(r.rank[k], LV_OBJ_FLAG_HIDDEN);
                r.code[k] = mkLabel(r.row, F12, s_th.subtext0, "");
                lv_obj_set_size(r.code[k], 22, 15);
                lv_obj_set_style_text_align(r.code[k], LV_TEXT_ALIGN_CENTER, 0);
                lv_obj_align(r.code[k], LV_ALIGN_LEFT_MID, rx - 11, 0);
            }

            r.kd = mkLabel(r.row, F12, s_th.subtext0, "");
            lv_obj_set_size(r.kd, kdW, 15);
            lv_obj_set_style_text_align(r.kd, LV_TEXT_ALIGN_RIGHT, 0);
            lv_obj_align(r.kd, LV_ALIGN_RIGHT_MID, -2, 0);
            lv_obj_add_flag(r.row, LV_OBJ_FLAG_HIDDEN);
        }
    }

    lv_obj_t *dummy;
    l_overlay = mkOverlay(tile, s_th.peach, LV_SYMBOL_PLAY, T(S_NO_MATCH), &dummy, T(S_NO_MATCH_HINT));
    lv_label_set_text(dummy, T(S_WAITING_MATCH));
    lv_obj_set_style_text_color(dummy, COL(s_th.peach), 0);
}

static void arcAnimCb(void *obj, int32_t v) { lv_arc_set_value((lv_obj_t *)obj, v); }

static void arcAnimateTo(lv_obj_t *arc, int target) {
    target = constrain(target, 0, 100);
    int cur = lv_arc_get_value(arc);
    if (cur == target) return;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, arc);
    lv_anim_set_exec_cb(&a, arcAnimCb);
    lv_anim_set_values(&a, cur, target);
    lv_anim_set_time(&a, ARC_ANIM_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

static void buildGauge(lv_obj_t *tile, int x, int y, int w, int h, uint32_t accent, const char *title, Gauge &g) {
    lv_obj_t *c = mkCard(tile, x, y, w, h);
    g.card = c;
    g.arc = lv_arc_create(c);
    int arcSz = s_portrait ? 56 : 64;
    int arcW = s_portrait ? 6 : 7;
    lv_obj_set_size(g.arc, arcSz, arcSz);
    lv_arc_set_rotation(g.arc, 135);
    lv_arc_set_bg_angles(g.arc, 0, 270);
    lv_arc_set_range(g.arc, 0, 100);
    lv_arc_set_value(g.arc, 0);
    lv_obj_remove_style(g.arc, nullptr, LV_PART_KNOB);
    lv_obj_clear_flag(g.arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(g.arc, arcW, LV_PART_MAIN);
    lv_obj_set_style_arc_color(g.arc, COL(s_th.surface0), LV_PART_MAIN);
    lv_obj_set_style_arc_width(g.arc, arcW, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(g.arc, COL(accent), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(g.arc, true, LV_PART_INDICATOR);
    lv_obj_set_style_pad_all(g.arc, 0, 0);

    g.pct = mkLabel(g.arc, F14, s_th.text, "--");
    lv_obj_center(g.pct);

    if (s_portrait) {
        g.title = mkLabel(c, F14, accent, title);
        lv_obj_align(g.title, LV_ALIGN_TOP_MID, 0, -2);
        lv_obj_align(g.arc, LV_ALIGN_TOP_MID, 0, 17);
        g.big = mkLabel(c, F16, s_th.text, "--");
        lv_obj_align(g.big, LV_ALIGN_TOP_MID, 0, 76);
        g.sub = mkLabel(c, F12, s_th.subtext0, "");
        lv_obj_align(g.sub, LV_ALIGN_BOTTOM_MID, 0, 2);
    } else {
        lv_obj_align(g.arc, LV_ALIGN_LEFT_MID, -2, 0);
        g.title = mkLabel(c, F14, accent, title);
        lv_obj_align(g.title, LV_ALIGN_TOP_LEFT, 70, -2);
        g.big = mkLabel(c, F20, s_th.text, "--");
        lv_obj_align(g.big, LV_ALIGN_LEFT_MID, 70, 4);
        g.sub = mkLabel(c, F12, s_th.subtext0, "");
        lv_obj_align(g.sub, LV_ALIGN_BOTTOM_LEFT, 70, 2);
    }
}

static void buildPc(lv_obj_t *tile) {
    if (s_portrait) {
        buildGauge(tile, 5, 5, 112, 124, s_th.sky, "CPU", g_cpu);
        buildGauge(tile, 123, 5, 112, 124, s_th.mauve, "GPU", g_gpu);
        buildGauge(tile, 5, 135, 112, 124, s_th.peach, "RAM", g_ram);
    } else {
        buildGauge(tile, 5, 5, 152, 84, s_th.sky, "CPU", g_cpu);
        buildGauge(tile, 163, 5, 152, 84, s_th.mauve, "GPU", g_gpu);
        buildGauge(tile, 5, 95, 152, 84, s_th.peach, "RAM", g_ram);
    }
    for (lv_obj_t *gc : {g_cpu.card, g_gpu.card}) {
        lv_obj_add_flag(gc, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(gc, COL(s_th.surface0), LV_STATE_PRESSED);
        lv_obj_add_event_cb(gc, onShowTempChart, LV_EVENT_CLICKED, nullptr);
    }
    lv_label_set_text(g_cpu.sub, T(S_TEMP));
    lv_label_set_text(g_gpu.sub, T(S_TEMP));
    lv_label_set_text(g_ram.sub, T(S_GB_USED));

    lv_obj_t *n = mkCard(tile, s_portrait ? 123 : 163, s_portrait ? 135 : 95, s_portrait ? 112 : 152, s_portrait ? 124 : 84);
    lv_obj_t *t = mkLabel(n, F14, s_th.green, T(S_NETWORK));
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, -2);
    n_down = mkLabel(n, F14, s_th.text, LV_SYMBOL_DOWNLOAD "  --");
    lv_obj_align(n_down, LV_ALIGN_TOP_LEFT, 0, s_portrait ? 26 : 20);
    n_up = mkLabel(n, F14, s_th.text, LV_SYMBOL_UPLOAD "  --");
    lv_obj_align(n_up, LV_ALIGN_TOP_LEFT, 0, s_portrait ? 50 : 38);
    n_link = mkLabel(n, F12, s_th.green, "");
    lv_obj_set_width(n_link, s_portrait ? 96 : 136);
    lv_label_set_long_mode(n_link, LV_LABEL_LONG_DOT);
    lv_obj_align(n_link, LV_ALIGN_BOTTOM_LEFT, 0, 2);

    pc_overlay = mkOverlay(tile, s_th.mauve, LV_SYMBOL_USB, T(S_PC_OFFLINE), &pc_overlay_ip, T(S_PC_OFFLINE_HINT));
}

static void onMediaCmd(lv_event_t *e) {
    const char *cmd = (const char *)lv_event_get_user_data(e);
    if (!cmd) return;
    stateLock();
    strlcpy(g_state.pendingCmd, cmd, sizeof(g_state.pendingCmd));
    stateUnlock();
    if (strcmp(cmd, "play_pause") == 0 && m_play_lbl && s_mediaValid) {
        s_mediaPlaying = !s_mediaPlaying;
        s_mediaHoldTarget = s_mediaPlaying;
        uint32_t hold = millis() + MACRO_SYNC_HOLD_MS;
        s_mediaPlayHoldUntil = hold ? hold : 1;
        s_mediaPosBase = s_mediaShownPos;
        s_mediaSyncMs = millis();
        lv_label_set_text(m_play_lbl, s_mediaPlaying ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
        if (m_disc) lv_obj_set_style_bg_opa(m_disc, s_mediaPlaying ? LV_OPA_COVER : LV_OPA_60, 0);
    } else if (strcmp(cmd, "next") == 0 || strcmp(cmd, "prev") == 0) {
        s_mediaPlayHoldUntil = 0;
    }
}

static lv_obj_t *mkMediaBtn(lv_obj_t *parent, int w, int h, bool primary, const char *sym, const char *cmd, lv_obj_t **outLbl = nullptr) {
    lv_obj_t *b = lv_btn_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, primary ? LV_RADIUS_CIRCLE : 12, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    if (primary) {
        lv_obj_set_style_bg_color(b, COL(s_th.teal), 0);
        lv_obj_set_style_bg_color(b, COL(s_th.sky), LV_STATE_PRESSED);
        lv_obj_set_style_border_width(b, 0, 0);
    } else {
        lv_obj_set_style_bg_color(b, COL(s_th.mantle), 0);
        lv_obj_set_style_border_color(b, COL(s_th.surface0), 0);
        lv_obj_set_style_border_width(b, 1, 0);
        lv_obj_set_style_bg_color(b, COL(s_th.surface1), LV_STATE_PRESSED);
    }
    lv_obj_t *l = mkLabel(b, primary ? F20 : F16, primary ? s_th.crust : s_th.text, sym);
    lv_obj_center(l);
    if (outLbl) *outLbl = l;
    lv_obj_add_event_cb(b, onMediaCmd, LV_EVENT_CLICKED, (void *)cmd);
    return b;
}

static void syncMediaArtVis() {
    if (!m_art_img || !m_disc_in) return;
    if (s_artValid) {
        lv_img_set_src(m_art_img, &s_artDsc);
        lv_obj_clear_flag(m_art_img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(m_disc_in, LV_OBJ_FLAG_HIDDEN);
        lv_obj_invalidate(m_art_img);
    } else {
        lv_obj_add_flag(m_art_img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(m_disc_in, LV_OBJ_FLAG_HIDDEN);
    }
}

static void buildMedia(lv_obj_t *tile) {
    if (s_portrait) {
        lv_obj_t *top = mkCard(tile, 5, 5, 230, 172);
        lv_obj_set_style_pad_hor(top, 10, 0);
        lv_obj_set_style_pad_ver(top, 8, 0);

        m_disc = mkBox(top);
        lv_obj_set_size(m_disc, 60, 60);
        lv_obj_align(m_disc, LV_ALIGN_TOP_MID, 0, 4);
        lv_obj_set_style_radius(m_disc, 14, 0);
        lv_obj_set_style_clip_corner(m_disc, true, 0);
        lv_obj_set_style_border_width(m_disc, 2, 0);
        lv_obj_set_style_border_color(m_disc, COL(s_th.surface0), 0);
        lv_obj_set_style_bg_opa(m_disc, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(m_disc, COL(s_th.surface0), 0);
        lv_obj_set_style_border_width(m_disc, 1, 0);
        lv_obj_set_style_border_color(m_disc, COL(s_th.teal), 0);
        lv_obj_set_style_border_opa(m_disc, LV_OPA_40, 0);
        m_disc_in = mkBox(m_disc);
        lv_obj_set_size(m_disc_in, 40, 40);
        lv_obj_center(m_disc_in);
        lv_obj_set_style_radius(m_disc_in, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(m_disc_in, COL(s_th.crust), 0);
        lv_obj_set_style_bg_opa(m_disc_in, LV_OPA_80, 0);
        lv_obj_t *note = mkLabel(m_disc_in, F20, s_th.teal, LV_SYMBOL_AUDIO);
        lv_obj_center(note);
        m_art_img = lv_img_create(m_disc);
        lv_obj_set_size(m_art_img, MEDIA_ART_SIZE, MEDIA_ART_SIZE);
        lv_obj_center(m_art_img);
        lv_obj_add_flag(m_art_img, LV_OBJ_FLAG_HIDDEN);

        lv_obj_t *muteBtn = mkMediaBtn(top, 30, 24, false, LV_SYMBOL_MUTE, "mute");
        lv_obj_set_style_radius(muteBtn, 8, 0);
        lv_obj_align(muteBtn, LV_ALIGN_TOP_RIGHT, 0, 0);

        m_title = mkLabel(top, F16, s_th.text, T(S_MEDIA_IDLE));
        lv_obj_set_width(m_title, 208);
        lv_label_set_long_mode(m_title, LV_LABEL_LONG_SCROLL_CIRCULAR);
        lv_obj_set_style_text_align(m_title, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(m_title, LV_ALIGN_TOP_MID, 0, 76);

        m_artist = mkLabel(top, F12, s_th.subtext0, T(S_MEDIA_IDLE_HINT));
        lv_obj_set_width(m_artist, 208);
        lv_label_set_long_mode(m_artist, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(m_artist, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(m_artist, LV_ALIGN_TOP_MID, 0, 100);

        m_bar = mkBar(top, 208, 6, s_th.teal, s_th.blue);
        lv_obj_align(m_bar, LV_ALIGN_BOTTOM_MID, 0, -18);
        m_pos = mkLabel(top, F12, s_th.overlay0, "0:00");
        lv_obj_align(m_pos, LV_ALIGN_BOTTOM_LEFT, 0, 2);
        m_dur = mkLabel(top, F12, s_th.overlay0, "0:00");
        lv_obj_align(m_dur, LV_ALIGN_BOTTOM_RIGHT, 0, 2);

        lv_obj_t *ctrl = mkCard(tile, 5, 183, 230, 76);
        lv_obj_set_style_pad_hor(ctrl, 6, 0);
        lv_obj_set_style_pad_ver(ctrl, 6, 0);
        lv_obj_set_flex_flow(ctrl, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(ctrl, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        mkMediaBtn(ctrl, 36, 38, false, LV_SYMBOL_VOLUME_MID, "vol_down");
        mkMediaBtn(ctrl, 38, 38, false, LV_SYMBOL_PREV, "prev");
        mkMediaBtn(ctrl, 48, 48, true, LV_SYMBOL_PLAY, "play_pause", &m_play_lbl);
        mkMediaBtn(ctrl, 38, 38, false, LV_SYMBOL_NEXT, "next");
        mkMediaBtn(ctrl, 36, 38, false, LV_SYMBOL_VOLUME_MAX, "vol_up");
    } else {
        lv_obj_t *top = mkCard(tile, 5, 5, 310, 96);
        lv_obj_set_style_pad_hor(top, 10, 0);
        lv_obj_set_style_pad_ver(top, 8, 0);

        m_disc = mkBox(top);
        lv_obj_set_size(m_disc, MEDIA_ART_SIZE, MEDIA_ART_SIZE);
        lv_obj_align(m_disc, LV_ALIGN_TOP_LEFT, 0, -1);
        lv_obj_set_style_radius(m_disc, 12, 0);
        lv_obj_set_style_clip_corner(m_disc, true, 0);
        lv_obj_set_style_bg_opa(m_disc, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(m_disc, COL(s_th.surface0), 0);
        lv_obj_set_style_border_width(m_disc, 1, 0);
        lv_obj_set_style_border_color(m_disc, COL(s_th.teal), 0);
        lv_obj_set_style_border_opa(m_disc, LV_OPA_40, 0);
        m_disc_in = mkBox(m_disc);
        lv_obj_set_size(m_disc_in, 36, 36);
        lv_obj_center(m_disc_in);
        lv_obj_set_style_radius(m_disc_in, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(m_disc_in, COL(s_th.crust), 0);
        lv_obj_set_style_bg_opa(m_disc_in, LV_OPA_80, 0);
        lv_obj_t *note = mkLabel(m_disc_in, F16, s_th.teal, LV_SYMBOL_AUDIO);
        lv_obj_center(note);
        m_art_img = lv_img_create(m_disc);
        lv_obj_set_size(m_art_img, MEDIA_ART_SIZE, MEDIA_ART_SIZE);
        lv_obj_center(m_art_img);
        lv_obj_add_flag(m_art_img, LV_OBJ_FLAG_HIDDEN);

        m_title = mkLabel(top, F16, s_th.text, T(S_MEDIA_IDLE));
        lv_obj_set_width(m_title, 184);
        lv_label_set_long_mode(m_title, LV_LABEL_LONG_SCROLL_CIRCULAR);
        lv_obj_align(m_title, LV_ALIGN_TOP_LEFT, 66, 4);

        m_artist = mkLabel(top, F12, s_th.subtext0, T(S_MEDIA_IDLE_HINT));
        lv_obj_set_width(m_artist, 222);
        lv_label_set_long_mode(m_artist, LV_LABEL_LONG_DOT);
        lv_obj_align(m_artist, LV_ALIGN_TOP_LEFT, 66, 28);

        lv_obj_t *muteBtn = mkMediaBtn(top, 32, 24, false, LV_SYMBOL_MUTE, "mute");
        lv_obj_set_style_radius(muteBtn, 8, 0);
        lv_obj_align(muteBtn, LV_ALIGN_TOP_RIGHT, 0, 0);

        m_pos = mkLabel(top, F12, s_th.overlay0, "0:00");
        lv_obj_align(m_pos, LV_ALIGN_BOTTOM_LEFT, 0, 2);
        m_dur = mkLabel(top, F12, s_th.overlay0, "0:00");
        lv_obj_align(m_dur, LV_ALIGN_BOTTOM_RIGHT, 0, 2);
        m_bar = mkBar(top, 206, 5, s_th.teal, s_th.blue);
        lv_obj_align(m_bar, LV_ALIGN_BOTTOM_MID, 0, -2);

        lv_obj_t *ctrl = mkCard(tile, 5, 107, 310, 72);
        lv_obj_set_style_pad_hor(ctrl, 10, 0);
        lv_obj_set_style_pad_ver(ctrl, 6, 0);
        lv_obj_set_flex_flow(ctrl, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(ctrl, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

        mkMediaBtn(ctrl, 44, 42, false, LV_SYMBOL_VOLUME_MID, "vol_down");
        mkMediaBtn(ctrl, 48, 42, false, LV_SYMBOL_PREV, "prev");
        mkMediaBtn(ctrl, 54, 54, true, LV_SYMBOL_PLAY, "play_pause", &m_play_lbl);
        mkMediaBtn(ctrl, 48, 42, false, LV_SYMBOL_NEXT, "next");
        mkMediaBtn(ctrl, 44, 42, false, LV_SYMBOL_VOLUME_MAX, "vol_up");
    }

    syncMediaArtVis();
    m_overlay = mkOverlay(tile, s_th.teal, LV_SYMBOL_AUDIO, T(S_PC_OFFLINE), &m_overlay_ip, T(S_PC_OFFLINE_HINT));
}

static uint32_t macroAccent(uint8_t c) {
    const uint32_t pal[MACRO_COLOR_COUNT] = {s_th.blue, s_th.mauve, s_th.red, s_th.green, s_th.peach, s_th.teal};
    return pal[c < MACRO_COLOR_COUNT ? c : 0];
}

static const char *macroIconSym(uint8_t i) {
    static const char *const SYMS[MACRO_ICON_COUNT] = {
        LV_SYMBOL_AUDIO, LV_SYMBOL_IMAGE, LV_SYMBOL_VIDEO, LV_SYMBOL_POWER, LV_SYMBOL_PLAY,
        LV_SYMBOL_BELL, LV_SYMBOL_VOLUME_MID, LV_SYMBOL_SETTINGS, LV_SYMBOL_REFRESH, LV_SYMBOL_KEYBOARD,
        "DC", LV_SYMBOL_AUDIO, "OBS", LV_SYMBOL_PLAY, "STM", "WEB",
    };
    return SYMS[i < MACRO_ICON_COUNT ? i : 0];
}

static bool macroIsBrandIcon(uint8_t i, uint32_t &bgOut) {
    if (i < 10 || i >= MACRO_ICON_COUNT) return false;
    static const uint32_t BRANDS[6] = {0x5865F2, 0x1DB954, 0x3A3D4A, 0xE62117, 0x2A475E, 0x4285F4};
    bgOut = BRANDS[i - 10];
    return true;
}

static bool macroUsesSlash(const MacroSlot &m) {
    if (strstr(m.action, "mute") || strstr(m.action, "deaf")) return true;
    return m.icon == 0 || m.icon == 5 || m.icon == 6 || m.icon == 10;
}

static void applyMacroVisual(int i) {
    if (i < 0 || i >= MACRO_COUNT || !d_btns[i]) return;
    const MacroSlot &m = s_macrosCache[i];
    uint32_t col = macroAccent(m.color);
    bool active = m.toggle && ((s_macroActiveMask & (1U << i)) != 0);
    bool slash = active && macroUsesSlash(m);
    uint32_t hiCol = slash ? s_th.red : col;

    bool hasCustom = ((s_macroIconMask & (1U << i)) != 0) && (s_macroIconPtrs[i] != nullptr);
    if (hasCustom) {
        s_macroIconDsc[i].header.cf = LV_IMG_CF_TRUE_COLOR;
        s_macroIconDsc[i].header.always_zero = 0;
        s_macroIconDsc[i].header.reserved = 0;
        s_macroIconDsc[i].header.w = MACRO_ICON_SIZE;
        s_macroIconDsc[i].header.h = MACRO_ICON_SIZE;
        s_macroIconDsc[i].data_size = MACRO_ICON_BYTES;
        s_macroIconDsc[i].data = s_macroIconPtrs[i];
        lv_img_set_src(d_img[i], &s_macroIconDsc[i]);
        lv_obj_clear_flag(d_img[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(d_ico[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_opa(d_icoBg[i], LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(d_icoBg[i], 0, 0);
    } else {
        lv_obj_add_flag(d_img[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(d_ico[i], LV_OBJ_FLAG_HIDDEN);
        uint32_t brandBg = 0;
        if (macroIsBrandIcon(m.icon, brandBg)) {
            lv_obj_set_style_bg_color(d_icoBg[i], COL(brandBg), 0);
            lv_obj_set_style_bg_opa(d_icoBg[i], LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(d_icoBg[i], 0, 0);
            lv_obj_set_style_text_color(d_ico[i], COL(0xFFFFFF), 0);
            lv_obj_set_style_text_font(d_ico[i], (m.icon == 12 || m.icon == 14 || m.icon == 15) ? F12 : F14, 0);
        } else {
            lv_obj_set_style_bg_color(d_icoBg[i], COL(hiCol), 0);
            lv_obj_set_style_bg_opa(d_icoBg[i], active ? LV_OPA_30 : LV_OPA_20, 0);
            lv_obj_set_style_border_width(d_icoBg[i], 0, 0);
            lv_obj_set_style_border_color(d_icoBg[i], COL(hiCol), 0);
            lv_obj_set_style_border_opa(d_icoBg[i], active ? LV_OPA_60 : LV_OPA_30, 0);
            lv_obj_set_style_text_color(d_ico[i], COL(hiCol), 0);
            lv_obj_set_style_text_font(d_ico[i], F16, 0);
        }
        lv_label_set_text(d_ico[i], macroIconSym(m.icon));
    }

    lv_label_set_text(d_lbl[i], m.label[0] ? m.label : "---");
    lv_obj_set_style_text_color(d_lbl[i], COL(active ? hiCol : s_th.text), 0);
    lv_obj_set_style_border_color(d_btns[i], COL(active ? hiCol : s_th.surface0), 0);
    lv_obj_set_style_border_width(d_btns[i], active ? 2 : 0, 0);  // the frame marks an active toggle
    lv_obj_set_style_border_color(d_btns[i], COL(col), LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(d_btns[i], active ? lv_color_mix(COL(hiCol), COL(s_th.base), 42) : COL(s_th.base), 0);

    if (active) {
        lv_obj_set_style_bg_color(d_dot[i], COL(hiCol), 0);
        lv_obj_clear_flag(d_dot[i], LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(d_dot[i], LV_OBJ_FLAG_HIDDEN);
    }
    if (slash) lv_obj_clear_flag(d_slash[i], LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(d_slash[i], LV_OBJ_FLAG_HIDDEN);
}

static void onMacroClick(lv_event_t *e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= MACRO_COUNT) return;
    char cmd[16];
    snprintf(cmd, sizeof(cmd), "macro:%d", idx);
    uint8_t newMask = s_macroActiveMask;
    stateLock();
    strlcpy(g_state.pendingCmd, cmd, sizeof(g_state.pendingCmd));
    if (g_state.settings.macros[idx].toggle) {
        g_state.macroActiveMask ^= (uint8_t)(1U << idx);
        uint32_t hold = millis() + MACRO_SYNC_HOLD_MS;
        g_state.macroHoldUntil[idx] = hold ? hold : 1;
        newMask = g_state.macroActiveMask;
    }
    stateUnlock();
    if (newMask != s_macroActiveMask) {
        s_macroActiveMask = newMask;
        applyMacroVisual(idx);
    }
}

static void buildDeck(lv_obj_t *tile) {
    int cols = s_portrait ? 2 : 3;
    int cw = s_portrait ? 112 : 98;
    int ch = s_portrait ? 80 : 84;
    int gapX = s_portrait ? 6 : 7;
    int gapY = 6;
    int ox = (s_scrW - (cols * cw + (cols - 1) * gapX)) / 2;
    int oy = s_portrait ? 6 : 5;

    for (int i = 0; i < MACRO_COUNT; ++i) {
        int col = i % cols, row = i / cols;
        lv_obj_t *c = mkCard(tile, ox + col * (cw + gapX), oy + row * (ch + gapY), cw, ch);
        lv_obj_set_style_pad_all(c, 6, 0);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(c, COL(s_th.surface0), LV_STATE_PRESSED);
        lv_obj_add_event_cb(c, onMacroClick, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t *dot = circle(c, 0, 0, 6, s_th.green);
        lv_obj_align(dot, LV_ALIGN_TOP_RIGHT, -1, 1);
        lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);

        lv_obj_t *ib = mkBox(c);
        lv_obj_set_size(ib, 36, 36);
        lv_obj_set_style_radius(ib, 0, 0);
        lv_obj_set_style_bg_opa(ib, LV_OPA_20, 0);

        lv_obj_align(ib, LV_ALIGN_TOP_MID, 0, s_portrait ? 4 : 6);

        lv_obj_t *ic = mkLabel(ib, F16, s_th.blue, LV_SYMBOL_KEYBOARD);
        lv_obj_center(ic);

        lv_obj_t *im = lv_img_create(ib);
        lv_obj_set_size(im, MACRO_ICON_SIZE, MACRO_ICON_SIZE);
        lv_obj_center(im);
        lv_obj_clear_flag(im, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(im, LV_OBJ_FLAG_HIDDEN);

        lv_obj_t *sl = lv_line_create(ib);
        lv_line_set_points(sl, s_slashPts, 2);
        lv_obj_set_style_line_color(sl, COL(s_th.red), 0);
        lv_obj_set_style_line_width(sl, 3, 0);
        lv_obj_set_style_line_rounded(sl, true, 0);
        lv_obj_clear_flag(sl, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(sl, LV_OBJ_FLAG_HIDDEN);

        lv_obj_t *lb = mkLabel(c, F12, s_th.text, "---");
        lv_obj_set_width(lb, cw - 10);
        lv_label_set_long_mode(lb, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(lb, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(lb, LV_ALIGN_BOTTOM_MID, 0, -2);

        d_btns[i] = c;
        d_icoBg[i] = ib;
        d_ico[i] = ic;
        d_img[i] = im;
        d_slash[i] = sl;
        d_dot[i] = dot;
        d_lbl[i] = lb;
        applyMacroVisual(i);
    }
    d_overlay = mkOverlay(tile, s_th.yellow, LV_SYMBOL_KEYBOARD, T(S_PC_OFFLINE), &d_overlay_ip, T(S_PC_OFFLINE_HINT));
}

static void fmtTickerPrice(char *buf, size_t n, float price, bool isFiat) {
    const char *pfx = isFiat ? "" : "$";
    if (price >= 1000.0f) {
        long ip = lroundf(price);
        snprintf(buf, n, "%s%ld,%03ld", pfx, ip / 1000L, labs(ip % 1000L));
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

static uint32_t tickerAccent(int idx) {
    const uint32_t pal[TICKER_COUNT] = {s_th.peach, s_th.blue, s_th.green, s_th.sky};
    return pal[idx % TICKER_COUNT];
}

static void onShowTickerChart(lv_event_t *e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= TICKER_COUNT) return;
    const TickerItem &it = s_tickersCache.items[idx];
    if (!it.valid) return;

    char rightTxt[32] = "";
    uint32_t col = it.hasChange ? (it.change24h >= 0.0f ? s_th.green : s_th.red) : tickerAccent(idx);
    if (it.hasChange) snprintf(rightTxt, sizeof(rightTxt), "%+.1f%%", it.change24h);
    else fmtTickerPrice(rightTxt, sizeof(rightTxt), it.price, it.isFiat);

    lv_obj_t *box = openChartModal(col, it.id, rightTxt, col);
    if (it.histN < 2) {
        lv_obj_t *em = mkLabel(box, F14, s_th.subtext0, T(S_CHART_PRICE_NONE));
        lv_obj_center(em);
        return;
    }

    float lo = it.hist[0], hi = it.hist[0];
    for (int i = 1; i < it.histN; ++i) {
        if (it.hist[i] < lo) lo = it.hist[i];
        if (it.hist[i] > hi) hi = it.hist[i];
    }
    float span = hi - lo;
    if (span < lo * 0.002f) {
        float pad = max(lo * 0.01f, 0.0001f);
        lo -= pad;
        hi += pad;
        span = hi - lo;
    }
    float mid = (lo + hi) * 0.5f;

    int inW = s_scrW - 38;
    int inH = s_scrH - 46;
    int chX = 48, chY = 22, chW = inW - chX, chH = inH - 54;
    lv_obj_t *ch = createStyledChart(box, chX, chY, chW, chH, it.histN, 0, 1000, 0);
    lv_chart_series_t *ser = lv_chart_add_series(ch, COL(col), LV_CHART_AXIS_PRIMARY_Y);
    for (int i = 0; i < it.histN; ++i) {
        ser->y_points[i] = (lv_coord_t)constrain((int)lroundf((it.hist[i] - lo) * 1000.0f / span), 0, 1000);
    }
    lv_chart_refresh(ch);

    char yt[16], ym[16], yb[16];
    fmtTickerPrice(yt, sizeof(yt), hi, it.isFiat);
    fmtTickerPrice(ym, sizeof(ym), mid, it.isFiat);
    fmtTickerPrice(yb, sizeof(yb), lo, it.isFiat);
    addChartAxes(box, chX, chY, chW, chH, yt, ym, yb, "-7d", "-3d", "now");

    lv_obj_t *sl = mkLabel(box, F12, s_th.subtext0, T(S_CHART_PRICE_SUB));
    lv_obj_align(sl, LV_ALIGN_BOTTOM_LEFT, 0, 2);
}

static void buildTickers(lv_obj_t *tile) {
    for (int i = 0; i < TICKER_COUNT; ++i) {
        int x, y, cw, ch;
        if (s_portrait) {
            x = 5; y = 5 + i * 65; cw = 230; ch = 59;
        } else {
            int col = i % 2, row = i / 2;
            x = 5 + col * 158; y = 5 + row * 90; cw = 152; ch = 84;
        }
        lv_obj_t *c = mkCard(tile, x, y, cw, ch);
        lv_obj_set_style_pad_hor(c, s_portrait ? 10 : 9, 0);
        lv_obj_set_style_pad_ver(c, s_portrait ? 7 : 8, 0);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(c, COL(s_th.surface0), LV_STATE_PRESSED);
        lv_obj_add_event_cb(c, onShowTickerChart, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        // Sleek vertical accent pill
        lv_obj_t *dot = mkBox(c);
        lv_obj_set_size(dot, s_portrait ? 4 : 3, s_portrait ? 34 : 16);
        lv_obj_set_style_radius(dot, 2, 0);
        lv_obj_set_style_bg_color(dot, COL(tickerAccent(i)), 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_align(dot, s_portrait ? LV_ALIGN_LEFT_MID : LV_ALIGN_TOP_LEFT, 0, s_portrait ? 0 : 2);

        lv_obj_t *sym = mkLabel(c, F16, s_th.text, "---");
        lv_label_set_long_mode(sym, LV_LABEL_LONG_CLIP);
        lv_obj_set_width(sym, s_portrait ? 92 : 82);
        lv_obj_align(sym, LV_ALIGN_TOP_LEFT, s_portrait ? 10 : 8, s_portrait ? 1 : 0);

        lv_obj_t *pill = mkBox(c);
        lv_obj_set_size(pill, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_style_radius(pill, 6, 0);
        lv_obj_set_style_pad_hor(pill, 5, 0);
        lv_obj_set_style_pad_ver(pill, 1, 0);
        lv_obj_set_style_bg_color(pill, COL(s_th.surface0), 0);
        lv_obj_set_style_bg_opa(pill, LV_OPA_80, 0);
        lv_obj_align(pill, s_portrait ? LV_ALIGN_BOTTOM_LEFT : LV_ALIGN_TOP_RIGHT, s_portrait ? 10 : 0, 0);
        lv_obj_add_flag(pill, LV_OBJ_FLAG_HIDDEN);

        lv_obj_t *chg = mkLabel(pill, F12, s_th.subtext0, "");
        lv_obj_center(chg);

        lv_obj_t *pr = mkLabel(c, F14, s_th.overlay0, T(S_TICKER_LOADING));
        lv_obj_align(pr, s_portrait ? LV_ALIGN_RIGHT_MID : LV_ALIGN_BOTTOM_LEFT, 0, s_portrait ? 1 : 3);

        tk_cards[i] = c;
        tk_dot[i] = dot;
        tk_sym[i] = sym;
        tk_price[i] = pr;
        tk_chgBg[i] = pill;
        tk_chg[i] = chg;
    }
}

static void updateMascotXp() {
    if (!mc_lvl || !mc_xpbar) return;
    unsigned lvl = 1U + (s_mcXp / 10U);
    int pct = (int)((s_mcXp % 10U) * 10U);
    char buf[16];
    snprintf(buf, sizeof(buf), T(S_MASCOT_LVL), lvl);
    lv_label_set_text(mc_lvl, buf);
    lv_bar_set_value(mc_xpbar, pct, LV_ANIM_ON);
}

static void applyMascotSkin() {
    const MascotSkin &sk = MC_SKINS[s_mcSkin % MC_SKIN_COUNT];
    if (mc_ear_l) lv_obj_set_style_bg_color(mc_ear_l, COL(sk.ear), 0);
    if (mc_ear_r) lv_obj_set_style_bg_color(mc_ear_r, COL(sk.ear), 0);
    if (mc_face)  lv_obj_set_style_bg_color(mc_face, COL(sk.face), 0);
    if (mc_paw_l) lv_obj_set_style_bg_color(mc_paw_l, COL(sk.paw), 0);
    if (mc_paw_r) lv_obj_set_style_bg_color(mc_paw_r, COL(sk.paw), 0);
    if (mc_ck_l)  lv_obj_set_style_bg_color(mc_ck_l, COL(sk.cheek), 0);
    if (mc_ck_r)  lv_obj_set_style_bg_color(mc_ck_r, COL(sk.cheek), 0);
}

static void addMascotXp(uint8_t pts) {
    if (s_mcXp < 9990) s_mcXp += pts;
    updateMascotXp();
}

static void onPetMascot(lv_event_t *) {
    s_mcPetCount++;
    s_mcPetUntil = millis() + 2600UL;
    if (s_mcPetUntil == 0) s_mcPetUntil = 1;
    addMascotXp(2);
}

static void onFeedMascot(lv_event_t *) {
    s_mcFeedUntil = millis() + 3000UL;
    if (s_mcFeedUntil == 0) s_mcFeedUntil = 1;
    addMascotXp(3);
}

static void onBongoMascot(lv_event_t *) {
    s_mcBongoUntil = millis() + 2200UL;
    if (s_mcBongoUntil == 0) s_mcBongoUntil = 1;
    addMascotXp(1);
}

static void onSkinMascot(lv_event_t *) {
    s_mcSkin = (uint8_t)((s_mcSkin + 1) % MC_SKIN_COUNT);
    applyMascotSkin();
    s_mcPetUntil = millis() + 1400UL;
    if (s_mcPetUntil == 0) s_mcPetUntil = 1;
}

static lv_obj_t *mkCatPillBtn(lv_obj_t *parent, const char *txt, uint32_t col, lv_event_cb_t cb) {
    lv_obj_t *b = mkBox(parent);
    lv_obj_set_size(b, LV_SIZE_CONTENT, 22);
    lv_obj_set_style_radius(b, 8, 0);
    lv_obj_set_style_pad_hor(b, 8, 0);
    lv_obj_set_style_bg_color(b, COL(col), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_20, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, COL(col), 0);
    lv_obj_set_style_border_opa(b, LV_OPA_50, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_40, LV_STATE_PRESSED);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *l = mkLabel(b, F12, col, txt);
    lv_obj_center(l);
    return b;
}

static void buildMascot(lv_obj_t *tile) {
    int cw = s_scrW - 10;
    int stageH = s_portrait ? 202 : 140;
    lv_obj_t *stage = mkCard(tile, 5, 5, cw, stageH);
    lv_obj_set_style_pad_all(stage, 0, 0);
    lv_obj_add_flag(stage, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(stage, onPetMascot, LV_EVENT_CLICKED, nullptr);

    int cx = cw / 2;
    int deskY = stageH - 36;

    // Subtle ambient stars in the cozy desk background
    circle(stage, 18, 42, 3, s_th.surface2);
    circle(stage, cw - 24, 38, 4, s_th.surface2);
    circle(stage, 40, 62, 2, s_th.surface1);
    circle(stage, cw - 38, 66, 2, s_th.surface1);

    // Top interactive toolbar: Feed (left) | Level + XP bar (center) | Coat (right)
    lv_obj_t *btnFeed = mkCatPillBtn(stage, T(S_MASCOT_FEED), s_th.peach, onFeedMascot);
    lv_obj_align(btnFeed, LV_ALIGN_TOP_LEFT, 7, 6);

    lv_obj_t *btnCoat = mkCatPillBtn(stage, T(S_MASCOT_COAT), s_th.mauve, onSkinMascot);
    lv_obj_align(btnCoat, LV_ALIGN_TOP_RIGHT, -7, 6);

    mc_lvl = mkLabel(stage, F12, s_th.yellow, "LV.1");
    lv_obj_align(mc_lvl, LV_ALIGN_TOP_MID, -26, 9);
    mc_xpbar = mkBar(stage, 44, 5, s_th.yellow, s_th.peach);
    lv_obj_align(mc_xpbar, LV_ALIGN_TOP_MID, 18, 14);
    updateMascotXp();

    // Cat head & body
    mc_head = mkBox(stage);
    lv_obj_set_size(mc_head, 92, 74);
    lv_obj_set_pos(mc_head, cx - 46, deskY - 54);
    lv_obj_add_flag(mc_head, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(mc_head, onPetMascot, LV_EVENT_CLICKED, nullptr);

    // Left & right ears
    mc_ear_l = mkBox(mc_head);
    lv_obj_set_size(mc_ear_l, 22, 22);
    lv_obj_set_pos(mc_ear_l, 12, 8);
    lv_obj_set_style_radius(mc_ear_l, 5, 0);
    lv_obj_set_style_bg_opa(mc_ear_l, LV_OPA_COVER, 0);
    lv_obj_t *eLi = mkBox(mc_ear_l);
    lv_obj_set_size(eLi, 10, 10);
    lv_obj_center(eLi);
    lv_obj_set_style_radius(eLi, 3, 0);
    lv_obj_set_style_bg_color(eLi, COL(s_th.red), 0);
    lv_obj_set_style_bg_opa(eLi, LV_OPA_60, 0);

    mc_ear_r = mkBox(mc_head);
    lv_obj_set_size(mc_ear_r, 22, 22);
    lv_obj_set_pos(mc_ear_r, 58, 8);
    lv_obj_set_style_radius(mc_ear_r, 5, 0);
    lv_obj_set_style_bg_opa(mc_ear_r, LV_OPA_COVER, 0);
    lv_obj_t *eRi = mkBox(mc_ear_r);
    lv_obj_set_size(eRi, 10, 10);
    lv_obj_center(eRi);
    lv_obj_set_style_radius(eRi, 3, 0);
    lv_obj_set_style_bg_color(eRi, COL(s_th.red), 0);
    lv_obj_set_style_bg_opa(eRi, LV_OPA_60, 0);

    // Head dome
    mc_face = mkBox(mc_head);
    lv_obj_set_size(mc_face, 78, 56);
    lv_obj_set_pos(mc_face, 7, 18);
    lv_obj_set_style_radius(mc_face, 26, 0);
    lv_obj_set_style_bg_opa(mc_face, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(mc_face, 2, 0);
    lv_obj_set_style_border_color(mc_face, COL(s_th.surface2), 0);

    // Rosy cheeks + whiskers
    mc_ck_l = circle(mc_face, 9, 27, 8, s_th.red);
    lv_obj_set_style_bg_opa(mc_ck_l, LV_OPA_40, 0);
    mc_ck_r = circle(mc_face, 57, 27, 8, s_th.red);
    lv_obj_set_style_bg_opa(mc_ck_r, LV_OPA_40, 0);
    pill(mc_head, 1, 41, 10, 2, s_th.surface2);
    pill(mc_head, 2, 46, 9, 2, s_th.surface2);
    pill(mc_head, 81, 41, 10, 2, s_th.surface2);
    pill(mc_head, 81, 46, 9, 2, s_th.surface2);

    // Expressive eyes + tiny mouth
    mc_eyes = mkLabel(mc_face, F16, 0x1E1E2E, "-  w  -");
    lv_obj_align(mc_eyes, LV_ALIGN_CENTER, 0, -1);

    // Optional headphones overlay (shown when music is playing!)
    mc_hp = mkBox(mc_head);
    lv_obj_set_size(mc_hp, 92, 52);
    lv_obj_set_pos(mc_hp, 0, 2);
    lv_obj_clear_flag(mc_hp, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *band = mkBox(mc_hp);
    lv_obj_set_size(band, 82, 36);
    lv_obj_set_pos(band, 5, 0);
    lv_obj_set_style_radius(band, 28, 0);
    lv_obj_set_style_border_width(band, 3, 0);
    lv_obj_set_style_border_color(band, COL(s_th.teal), 0);
    lv_obj_set_style_border_side(band, (lv_border_side_t)(LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_LEFT | LV_BORDER_SIDE_RIGHT), 0);
    lv_obj_t *cupL = pill(mc_hp, 1, 24, 9, 20, s_th.teal);
    lv_obj_set_style_border_width(cupL, 1, 0);
    lv_obj_set_style_border_color(cupL, COL(s_th.sky), 0);
    lv_obj_t *cupR = pill(mc_hp, 82, 24, 9, 20, s_th.teal);
    lv_obj_set_style_border_width(cupR, 1, 0);
    lv_obj_set_style_border_color(cupR, COL(s_th.sky), 0);
    lv_obj_add_flag(mc_hp, LV_OBJ_FLAG_HIDDEN);

    // Flush 2.5D layered desk (tapping desk triggers Bongo Solo!)
    lv_obj_t *desk = mkBox(stage);
    lv_obj_set_size(desk, cw - 2, stageH - deskY - 1);
    lv_obj_set_pos(desk, 1, deskY);
    lv_obj_set_style_bg_color(desk, lv_color_mix(COL(s_th.surface0), COL(s_th.mantle), 95), 0);
    lv_obj_set_style_bg_opa(desk, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(desk, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(desk, 2, 0);
    lv_obj_set_style_border_color(desk, COL(s_th.surface1), 0);
    lv_obj_add_flag(desk, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(desk, onBongoMascot, LV_EVENT_CLICKED, nullptr);

    // Front tabletop thickness edge (gives 2.5D depth)
    lv_obj_t *edge = mkBox(desk);
    lv_obj_set_size(edge, cw - 2, 6);
    lv_obj_align(edge, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(edge, COL(s_th.crust), 0);
    lv_obj_set_style_bg_opa(edge, LV_OPA_COVER, 0);

    // Extended dark desk mat centered under keyboard
    int matW = s_portrait ? 132 : 164;
    lv_obj_t *mat = mkBox(desk);
    lv_obj_set_size(mat, matW, 25);
    lv_obj_set_pos(mat, (cw - 2 - matW) / 2, 3);
    lv_obj_set_style_radius(mat, 6, 0);
    lv_obj_set_style_bg_color(mat, COL(s_th.crust), 0);
    lv_obj_set_style_bg_opa(mat, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(mat, 1, 0);
    lv_obj_set_style_border_color(mat, COL(s_th.surface1), 0);
    lv_obj_set_style_border_opa(mat, LV_OPA_50, 0);

    // 65% Mechanical keyboard with 2 rows (ESC + keys + spacebar) & RGB underglow
    const int kbW = 96, kbH = 21;
    int kbX = (matW - kbW) / 2;
    mc_kbGlow = pill(mat, kbX + 4, 21, kbW - 8, 2, s_th.surface1);
    lv_obj_set_style_bg_opa(mc_kbGlow, LV_OPA_70, 0);

    lv_obj_t *kb = mkBox(mat);
    lv_obj_set_size(kb, kbW, kbH);
    lv_obj_set_pos(kb, kbX, 2);
    lv_obj_set_style_radius(kb, 5, 0);
    lv_obj_set_style_bg_color(kb, COL(s_th.surface0), 0);
    lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(kb, 1, 0);
    lv_obj_set_style_border_color(kb, COL(s_th.surface2), 0);

    // Row 1: ESC (coral) + 7 keycaps
    lv_obj_t *esc = mkBox(kb);
    lv_obj_set_size(esc, 8, 6);
    lv_obj_set_pos(esc, 4, 3);
    lv_obj_set_style_radius(esc, 2, 0);
    lv_obj_set_style_bg_color(esc, COL(s_th.red), 0);
    lv_obj_set_style_bg_opa(esc, LV_OPA_80, 0);
    for (int k = 0; k < 7; ++k) {
        mc_keys[k] = mkBox(kb);
        lv_obj_set_size(mc_keys[k], 8, 6);
        lv_obj_set_pos(mc_keys[k], 15 + k * 11, 3);
        lv_obj_set_style_radius(mc_keys[k], 2, 0);
        lv_obj_set_style_bg_color(mc_keys[k], COL(s_th.surface2), 0);
        lv_obj_set_style_bg_opa(mc_keys[k], LV_OPA_COVER, 0);
    }

    // Row 2: Modifiers + centered Spacebar (mc_keys[7]) + right modifiers
    const int r2[4][2] = {{4, 13}, {19, 9}, {68, 9}, {79, 13}};
    for (int j = 0; j < 4; ++j) {
        lv_obj_t *mk = mkBox(kb);
        lv_obj_set_size(mk, r2[j][1], 6);
        lv_obj_set_pos(mk, r2[j][0], 11);
        lv_obj_set_style_radius(mk, 2, 0);
        lv_obj_set_style_bg_color(mk, COL(s_th.surface1), 0);
        lv_obj_set_style_bg_opa(mk, LV_OPA_COVER, 0);
    }
    mc_keys[7] = mkBox(kb);
    lv_obj_set_size(mc_keys[7], 36, 6);
    lv_obj_set_pos(mc_keys[7], 30, 11);
    lv_obj_set_style_radius(mc_keys[7], 2, 0);
    lv_obj_set_style_bg_color(mc_keys[7], COL(s_th.surface2), 0);
    lv_obj_set_style_bg_opa(mc_keys[7], LV_OPA_COVER, 0);

    // Cozy ceramic coffee mug resting on saucer on left side of desk
    int mugX = s_portrait ? 14 : 26;
    pill(stage, mugX - 3, deskY + 4, 22, 3, s_th.surface2);
    lv_obj_t *mug = mkBox(stage);
    lv_obj_set_size(mug, 16, 15);
    lv_obj_set_pos(mug, mugX, deskY - 9);
    lv_obj_set_style_radius(mug, 4, 0);
    lv_obj_set_style_bg_color(mug, COL(s_th.blue), 0);
    lv_obj_set_style_bg_opa(mug, LV_OPA_COVER, 0);
    pill(mug, 2, 2, 12, 3, s_th.crust);
    lv_obj_t *hdl = mkBox(stage);
    lv_obj_set_size(hdl, 6, 8);
    lv_obj_set_pos(hdl, mugX + 14, deskY - 6);
    lv_obj_set_style_radius(hdl, 3, 0);
    lv_obj_set_style_border_width(hdl, 2, 0);
    lv_obj_set_style_border_color(hdl, COL(s_th.blue), 0);
    mc_steam = mkLabel(stage, F12, s_th.overlay0, "~");
    lv_obj_set_pos(mc_steam, mugX + 4, deskY - 23);

    // Ceramic treat bowl grounded on right side of desk
    int dishX = cw - (s_portrait ? 38 : 50);
    pill(stage, dishX + 2, deskY + 5, 22, 3, s_th.crust);
    lv_obj_t *dish = mkBox(stage);
    lv_obj_set_size(dish, 26, 9);
    lv_obj_set_pos(dish, dishX, deskY - 2);
    lv_obj_set_style_radius(dish, 4, 0);
    lv_obj_set_style_bg_color(dish, COL(s_th.surface1), 0);
    lv_obj_set_style_bg_opa(dish, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(dish, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(dish, 2, 0);
    lv_obj_set_style_border_color(dish, COL(s_th.surface2), 0);
    mc_treat = pill(stage, dishX + 6, deskY - 7, 14, 7, s_th.peach);
    lv_obj_add_flag(mc_treat, LV_OBJ_FLAG_HIDDEN);

    // Left & right bongo paws positioned naturally over the keyboard
    mc_paw_l = mkBox(stage);
    lv_obj_set_size(mc_paw_l, 22, 15);
    lv_obj_set_pos(mc_paw_l, cx - 42, deskY - 3);
    lv_obj_set_style_radius(mc_paw_l, 8, 0);
    lv_obj_set_style_bg_opa(mc_paw_l, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(mc_paw_l, 2, 0);
    lv_obj_set_style_border_color(mc_paw_l, COL(s_th.surface2), 0);

    mc_paw_r = mkBox(stage);
    lv_obj_set_size(mc_paw_r, 22, 15);
    lv_obj_set_pos(mc_paw_r, cx + 20, deskY - 3);
    lv_obj_set_style_radius(mc_paw_r, 8, 0);
    lv_obj_set_style_bg_opa(mc_paw_r, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(mc_paw_r, 2, 0);
    lv_obj_set_style_border_color(mc_paw_r, COL(s_th.surface2), 0);

    applyMascotSkin();

    // Floating mood badge (Zzz / music note / turbo / heart)
    mc_fx = mkLabel(stage, F16, s_th.blue, "z Z");
    lv_obj_set_pos(mc_fx, cx + 48, deskY - 56);

    // Bottom mood & activity pill card
    int barY = 5 + stageH + 6;
    int barH = s_workH - barY - 5;
    lv_obj_t *bar = mkCard(tile, 5, barY, cw, barH);
    lv_obj_set_style_pad_hor(bar, 10, 0);
    lv_obj_set_style_pad_ver(bar, s_portrait ? 6 : 4, 0);
    mc_mood = mkLabel(bar, F14, s_th.text, T(S_MASCOT_SLEEP));
    lv_obj_align(mc_mood, s_portrait ? LV_ALIGN_TOP_LEFT : LV_ALIGN_LEFT_MID, 0, 0);
    mc_sub = mkLabel(bar, F12, s_th.subtext0, T(S_MASCOT_TAP));
    lv_obj_set_width(mc_sub, s_portrait ? cw - 20 : 148);
    lv_label_set_long_mode(mc_sub, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(mc_sub, s_portrait ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(mc_sub, s_portrait ? LV_ALIGN_BOTTOM_LEFT : LV_ALIGN_RIGHT_MID, 0, 0);
}

static void onNightTap(lv_event_t *) {
    s_nightWakeUntil = millis() + NIGHT_WAKE_MS;
    if (s_nightWakeUntil == 0) s_nightWakeUntil = 1;
    s_nightActive = false;
    if (lv_scr_act() == scr_night) lv_scr_load_anim(scr_main, LV_SCR_LOAD_ANIM_FADE_ON, 220, 0, false);
}

static void buildNight() {
    scr_night = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr_night, COL(NIGHT_BG_COL), 0);
    lv_obj_set_style_bg_opa(scr_night, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr_night, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(scr_night, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(scr_night, onNightTap, LV_EVENT_CLICKED, nullptr);

    n_clock = mkLabel(scr_night, F_NIGHT, NIGHT_CLOCK_COL, "--:--");
    lv_obj_set_style_text_letter_space(n_clock, 2, 0);
    lv_obj_align(n_clock, LV_ALIGN_CENTER, 0, s_portrait ? -42 : -30);

    lv_obj_t *div = pill(scr_night, 0, 0, 56, 2, NIGHT_DIV_COL);
    lv_obj_align(div, LV_ALIGN_CENTER, 0, s_portrait ? 8 : 12);

    n_date = mkLabel(scr_night, F16, NIGHT_DATE_COL, "");
    lv_obj_align(n_date, LV_ALIGN_CENTER, 0, 34);

    n_temp = mkLabel(scr_night, F20, NIGHT_TEMP_COL, "");
    lv_obj_align(n_temp, LV_ALIGN_CENTER, 0, s_portrait ? 66 : 62);

    lv_obj_t *h = mkLabel(scr_night, F12, NIGHT_HINT_COL, T(S_NIGHT_TAP));
    lv_obj_align(h, LV_ALIGN_BOTTOM_MID, 0, s_portrait ? -12 : -8);
}

static void buildSetup() {
    scr_setup = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr_setup, COL(s_th.crust), 0);
    lv_obj_clear_flag(scr_setup, LV_OBJ_FLAG_SCROLLABLE);
    int cw = s_scrW - 40, ch = s_scrH - 40, tw = cw - 24;
    lv_obj_t *c = mkCard(scr_setup, 20, 20, cw, ch);
    lv_obj_set_style_border_color(c, COL(s_th.blue), 0);
    lv_obj_set_style_border_opa(c, LV_OPA_40, 0);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(c, 6, 0);
    mkLabel(c, &lv_font_montserrat_28, s_th.blue, LV_SYMBOL_WIFI);
    lv_obj_t *st = mkLabel(c, s_portrait ? F16 : F20, s_th.text, T(S_WIFI_SETUP));
    lv_obj_set_width(st, tw);
    lv_label_set_long_mode(st, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(st, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *s1 = mkLabel(c, F12, s_th.subtext0, T(S_SETUP_STEP1));
    lv_obj_set_width(s1, tw);
    lv_label_set_long_mode(s1, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s1, LV_TEXT_ALIGN_CENTER, 0);
    lbl_setup_ap = mkLabel(c, F16, s_th.yellow, AP_NAME);
    lv_obj_t *s2 = mkLabel(c, F12, s_th.subtext0, T(S_SETUP_STEP2));
    lv_obj_set_width(s2, tw);
    lv_label_set_long_mode(s2, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s2, LV_TEXT_ALIGN_CENTER, 0);
    lbl_setup_ip = mkLabel(c, F16, s_th.green, AP_IP);
}

static void rebuildScreenList(const uint8_t order[SCREEN_COUNT], uint8_t mask) {
    memcpy(s_screenOrder, order, SCREEN_COUNT);
    s_screenMask = mask & SCREEN_MASK_ALL;
    if (!s_screenMask) s_screenMask = (uint8_t)(1U << SCR_WEATHER);
    s_visCount = 0;
    for (int i = 0; i < SCREEN_COUNT; ++i) s_tileForScreen[i] = -1;
    for (int i = 0; i < SCREEN_COUNT; ++i) {
        uint8_t id = s_screenOrder[i];
        if (id < SCREEN_COUNT && (s_screenMask & (1U << id))) {
            s_tileForScreen[id] = (int8_t)s_visCount;
            s_visScreens[s_visCount++] = id;
        }
    }
    if (s_visCount == 0) {
        s_tileForScreen[SCR_WEATHER] = 0;
        s_visScreens[0] = SCR_WEATHER;
        s_visCount = 1;
    }
}

// Forgets the widgets of one screen after its tile content was deleted.
static void clearPtrsFor(uint8_t id) {
    switch (id) {
        case SCR_WEATHER:
            w_city = w_clock = w_secbar = w_wday = w_date = w_temp = w_feels = w_icon = w_meta = nullptr;
            for (int i = 0; i < 3; ++i) f_day[i] = f_icon[i] = f_temp[i] = nullptr;
            break;
        case SCR_VALORANT:
            v_rank = v_status = v_rr = v_delta = v_bar = v_spin = nullptr;
            v_badge = v_badge_txt = v_badge_img = nullptr;
            for (int i = 0; i < 3; ++i) v_pips[i] = nullptr;
            v_kd = v_hs = v_wr = v_sess = v_sess_rr = v_overlay = v_overlay_ip = nullptr;
            for (int i = 0; i < 5; ++i) v_caps[i] = nullptr;
            break;
        case SCR_PC:
            g_cpu = {};
            g_gpu = {};
            g_ram = {};
            n_down = n_up = n_link = pc_overlay = pc_overlay_ip = nullptr;
            break;
        case SCR_LIVE:
            l_map = l_mode = l_score_ally = l_score_colon = l_score_enemy = l_state = l_overlay = nullptr;
            l_team_title[0] = l_team_title[1] = nullptr;
            memset(l_rows, 0, sizeof(l_rows));
            memset(l_hdr, 0, sizeof(l_hdr));
            break;
        case SCR_MEDIA:
            m_disc = m_disc_in = m_art_img = m_title = m_artist = m_bar = m_pos = m_dur = m_play_lbl = nullptr;
            m_overlay = m_overlay_ip = nullptr;
            break;
        case SCR_DECK:
            for (int i = 0; i < MACRO_COUNT; ++i)
                d_btns[i] = d_icoBg[i] = d_ico[i] = d_img[i] = d_slash[i] = d_dot[i] = d_lbl[i] = nullptr;
            d_overlay = d_overlay_ip = nullptr;
            break;
        case SCR_TICKER:
            for (int i = 0; i < TICKER_COUNT; ++i)
                tk_cards[i] = tk_dot[i] = tk_sym[i] = tk_price[i] = tk_chgBg[i] = tk_chg[i] = nullptr;
            break;
        case SCR_MASCOT:
            mc_head = mc_ear_l = mc_ear_r = mc_face = mc_ck_l = mc_ck_r = mc_eyes = nullptr;
            mc_hp = mc_paw_l = mc_paw_r = mc_kbGlow = mc_steam = mc_treat = mc_fx = mc_lvl = mc_xpbar = mc_mood = mc_sub = nullptr;
            for (int i = 0; i < 8; ++i) mc_keys[i] = nullptr;
            break;
    }
}

static void clearScreenPtrs() {
    for (int i = 0; i < SCREEN_COUNT; ++i) {
        tabs[i] = nullptr;
        s_tiles[i] = nullptr;
        s_tileBuilt[i] = false;
        clearPtrsFor((uint8_t)i);
    }
    tab_live_lbl = nullptr;
}

static void mascotApplySub();

// Fills what the UI can restore on its own; the rest arrives via uiTakeRefreshMask().
static void afterTileBuilt(uint8_t id) {
    switch (id) {
        case SCR_WEATHER:
            s_wxLastCode = s_wxLastDay = -1;     // redraw the icon
            s_tickLastSec = s_tickLastMin = -1;  // clock and date on the next tick
            break;
        case SCR_MEDIA: syncMediaArtVis(); break;
        case SCR_DECK:
            for (int i = 0; i < MACRO_COUNT; ++i) applyMacroVisual(i);
            break;
        case SCR_TICKER: {
            TickerData td = s_tickersCache;
            uiSetTickers(td);
            break;
        }
        case SCR_MASCOT: mascotApplySub(); break;
    }
    s_refreshMask |= (uint8_t)(1U << id);
}

static void buildTile(int idx) {
    if (idx < 0 || idx >= s_visCount || !s_tiles[idx]) return;
    uint8_t id = s_visScreens[idx];
    if (s_tileBuilt[id]) return;
    lv_obj_t *t = s_tiles[idx];
    switch (id) {
        case SCR_WEATHER:  buildWeather(t);  break;
        case SCR_PC:       buildPc(t);       break;
        case SCR_VALORANT: buildValorant(t); break;
        case SCR_LIVE:     buildLive(t);     break;
        case SCR_MEDIA:    buildMedia(t);    break;
        case SCR_DECK:     buildDeck(t);     break;
        case SCR_TICKER:   buildTickers(t);  break;
        case SCR_MASCOT:   buildMascot(t);   break;
    }
    s_tileBuilt[id] = true;
    afterTileBuilt(id);
}

static void destroyTile(int idx) {
    if (idx < 0 || idx >= s_visCount || !s_tiles[idx]) return;
    uint8_t id = s_visScreens[idx];
    if (!s_tileBuilt[id]) return;
    lv_obj_clean(s_tiles[idx]);  // also drops animations bound to those widgets
    clearPtrsFor(id);
    s_tileBuilt[id] = false;
}

// Free far tiles first, then build, so the peak stays at TILE_KEEP*2+1 tiles.
static void ensureTiles(int cur) {
    if (s_visCount == 0) return;
    cur = constrain(cur, 0, s_visCount - 1);
    for (int i = 0; i < s_visCount; ++i)
        if (abs(i - cur) > TILE_KEEP) destroyTile(i);
    buildTile(cur);
    for (int d = 1; d <= TILE_KEEP; ++d) {
        buildTile(cur - d);
        buildTile(cur + d);
    }
}

static void buildAll(int startTile = 0) {
    clearScreenPtrs();
    scr_main = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr_main, COL(s_th.crust), 0);
    lv_obj_set_style_bg_opa(scr_main, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr_main, LV_OBJ_FLAG_SCROLLABLE);

    tv = lv_tileview_create(scr_main);
    lv_obj_set_pos(tv, 0, STATUS_H);
    lv_obj_set_size(tv, s_scrW, s_workH);
    lv_obj_set_style_bg_opa(tv, LV_OPA_TRANSP, 0);
    lv_obj_set_scrollbar_mode(tv, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(tv, onTileChanged, LV_EVENT_VALUE_CHANGED, nullptr);

    for (int i = 0; i < s_visCount; ++i) {
        lv_dir_t dir = (s_visCount == 1) ? LV_DIR_NONE :
                       (i == 0) ? LV_DIR_RIGHT :
                       (i == s_visCount - 1) ? LV_DIR_LEFT : LV_DIR_HOR;
        lv_obj_t *t = lv_tileview_add_tile(tv, i, 0, dir);
        lv_obj_set_scrollbar_mode(t, LV_SCROLLBAR_MODE_OFF);
        s_tiles[i] = t;  // content is built on demand by ensureTiles()
    }

    buildStatusBar(scr_main);
    buildTabs(scr_main);
    buildSetup();
    buildNight();
    startTile = constrain(startTile, 0, max((int)s_visCount - 1, 0));
    lv_obj_set_tile_id(tv, startTile, 0, LV_ANIM_OFF);
    ensureTiles(startTile);
}

static void setLayoutMode(bool portrait) {
    s_portrait = portrait;
    s_scrW = portrait ? SCREEN_H : SCREEN_W;
    s_scrH = portrait ? SCREEN_W : SCREEN_H;
    s_workH = s_scrH - STATUS_H - TABS_H;
}

void uiInit(const UserSettings &s, bool portrait) {
    i18nSet(s.lang);
    s_curTheme = s.theme < THEME_COUNT ? s.theme : 0;
    memcpy(s_curCustom, s.customColors, sizeof(s_curCustom));
    rebuildScreenList(s.screenOrder, s.screenMask);
    setLayoutMode(portrait);
    initStyles();
    buildAll();
    lv_scr_load(scr_main);
}

bool uiSetAppearance(const UserSettings &s, bool portrait) {
    uint8_t theme = s.theme < THEME_COUNT ? s.theme : 0;
    bool customDiff = (theme == THEME_CUSTOM) &&
                      memcmp(s_curCustom, s.customColors, sizeof(s_curCustom)) != 0;
    bool screensDiff = (s.screenMask != s_screenMask) ||
                       memcmp(s_screenOrder, s.screenOrder, SCREEN_COUNT) != 0;
    if (s.lang == i18nLang() && theme == s_curTheme && !customDiff && !screensDiff && portrait == s_portrait) {
        return false;
    }
    uint8_t prevScreen = activeScreen();
    bool onSetup = lv_scr_act() == scr_setup;
    bool onNight = lv_scr_act() == scr_night;

    i18nSet(s.lang);
    s_curTheme = theme;
    memcpy(s_curCustom, s.customColors, sizeof(s_curCustom));
    rebuildScreenList(s.screenOrder, s.screenMask);
    setLayoutMode(portrait);

    if (s_ipTimer) {
        lv_timer_del(s_ipTimer);
        s_ipTimer = nullptr;
    }
    if (s_chartBox) {
        lv_obj_del(s_chartBox);
        s_chartBox = nullptr;
    }

    initStyles();
    lv_obj_t *blank = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(blank, COL(s_th.crust), 0);
    lv_scr_load(blank);
    lv_obj_del(scr_main);
    lv_obj_del(scr_setup);
    lv_obj_del(scr_night);
    int tile = s_tileForScreen[prevScreen] >= 0 ? s_tileForScreen[prevScreen] : 0;
    buildAll(tile);
    tabsSync(tile);
    lv_scr_load(onSetup ? scr_setup : onNight ? scr_night : scr_main);
    lv_obj_del(blank);

    s_wxLastCode = s_wxLastDay = -1;
    s_tickLastSec = s_tickLastMin = -1;
    return true;
}

void uiShowSetupScreen(const char *apName, const char *apIp) {
    lv_label_set_text(lbl_setup_ap, apName);
    lv_label_set_text(lbl_setup_ip, apIp);
    lv_scr_load_anim(scr_setup, LV_SCR_LOAD_ANIM_FADE_ON, 250, 0, false);
}

void uiShowMainScreen() {
    s_nightActive = false;
    if (lv_scr_act() != scr_main) lv_scr_load_anim(scr_main, LV_SCR_LOAD_ANIM_FADE_ON, 250, 0, false);
}

static void tickMascot() {
    if (!mc_head || activeScreen() != SCR_MASCOT) return;
    uint32_t now = millis();
    bool feeding = s_mcFeedUntil && (int32_t)(s_mcFeedUntil - now) > 0;
    if (!feeding) s_mcFeedUntil = 0;
    bool bongo = s_mcBongoUntil && (int32_t)(s_mcBongoUntil - now) > 0;
    if (!bongo) s_mcBongoUntil = 0;
    bool petted = s_mcPetUntil && (int32_t)(s_mcPetUntil - now) > 0;
    if (!petted) s_mcPetUntil = 0;

    int cw = s_scrW - 10;
    int stageH = s_portrait ? 202 : 140;
    int cx = cw / 2;
    int deskY = stageH - 36;
    s_mcFrame++;

    bool turbo = s_mcOnline && s_mcLoad >= 75.0f;
    bool work = s_mcOnline && s_mcLoad >= 12.0f;
    bool vibe = s_mcOnline && s_mcMusic;
    bool blink = (s_mcFrame % 24) == 0;

    // Toggle headphones during music & treat during feeding
    if (mc_hp) {
        if (vibe) lv_obj_clear_flag(mc_hp, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(mc_hp, LV_OBJ_FLAG_HIDDEN);
    }
    if (mc_treat) {
        if (feeding) lv_obj_clear_flag(mc_treat, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(mc_treat, LV_OBJ_FLAG_HIDDEN);
    }
    if (mc_steam) {
        int mugX = s_portrait ? 14 : 26;
        int stOff = (s_mcFrame / 2) % 3;
        lv_obj_set_pos(mc_steam, mugX + 4 + ((stOff == 1) ? 2 : 0), deskY - 22 - stOff * 2);
        lv_obj_set_style_text_opa(mc_steam, stOff == 2 ? LV_OPA_30 : LV_OPA_70, 0);
    }

    int headBob = 0;
    int pawLY = deskY - 3, pawRY = deskY - 3;
    bool drumming = false;
    uint32_t cheekOpa = LV_OPA_40;

    if (feeding) {
        lv_label_set_text(mc_eyes, (s_mcFrame & 1) ? "o  3  o" : "^  w  ^");
        lv_label_set_text(mc_fx, "*");
        lv_obj_set_style_text_color(mc_fx, COL(s_th.peach), 0);
        headBob = (s_mcFrame & 1) ? 2 : -1;
        pawRY = deskY - ((s_mcFrame & 1) ? 14 : 6);
        cheekOpa = LV_OPA_70;
        lv_label_set_text(mc_mood, T(S_MASCOT_NOM));
        lv_obj_set_style_text_color(mc_mood, COL(s_th.peach), 0);
    } else if (bongo) {
        lv_label_set_text(mc_eyes, ">  w  <");
        lv_label_set_text(mc_fx, (s_mcFrame & 1) ? LV_SYMBOL_AUDIO : "!");
        lv_obj_set_style_text_color(mc_fx, COL(s_th.yellow), 0);
        headBob = (s_mcFrame & 1) ? -3 : 1;
        pawLY = deskY - ((s_mcFrame & 1) ? 16 : 3);
        pawRY = deskY - ((s_mcFrame & 1) ? 3 : 16);
        drumming = true;
        cheekOpa = LV_OPA_60;
        lv_label_set_text(mc_mood, T(S_MASCOT_BONGO));
        lv_obj_set_style_text_color(mc_mood, COL(s_th.yellow), 0);
    } else if (petted) {
        lv_label_set_text(mc_eyes, "^  w  ^");
        lv_label_set_text(mc_fx, "<3");
        lv_obj_set_style_text_color(mc_fx, COL(s_th.red), 0);
        headBob = (s_mcFrame & 1) ? -3 : 0;
        pawLY = deskY - ((s_mcFrame & 1) ? 14 : 6);
        pawRY = deskY - ((s_mcFrame & 1) ? 6 : 14);
        cheekOpa = LV_OPA_80;
        char buf[32];
        snprintf(buf, sizeof(buf), T(S_MASCOT_PURR), (unsigned long)s_mcPetCount);
        lv_label_set_text(mc_mood, buf);
        lv_obj_set_style_text_color(mc_mood, COL(s_th.red), 0);
    } else if (turbo) {
        lv_label_set_text(mc_eyes, ">  w  <");
        lv_label_set_text(mc_fx, (s_mcFrame & 1) ? "!!" : "!");
        lv_obj_set_style_text_color(mc_fx, COL(s_th.peach), 0);
        headBob = (s_mcFrame & 1) ? -2 : 1;
        pawLY = deskY - ((s_mcFrame & 1) ? 16 : 4);
        pawRY = deskY - ((s_mcFrame & 1) ? 4 : 16);
        drumming = true;
        lv_label_set_text(mc_mood, T(S_MASCOT_TURBO));
        lv_obj_set_style_text_color(mc_mood, COL(s_th.peach), 0);
    } else if (vibe) {
        lv_label_set_text(mc_eyes, blink ? "-  w  -" : "^  w  ^");
        lv_label_set_text(mc_fx, LV_SYMBOL_AUDIO);
        lv_obj_set_style_text_color(mc_fx, COL(s_th.teal), 0);
        bool beat = (s_mcFrame % 2) == 0;
        headBob = beat ? -3 : 0;
        pawLY = deskY - (beat ? 15 : 5);
        pawRY = deskY - (beat ? 5 : 15);
        drumming = true;
        lv_label_set_text(mc_mood, T(S_MASCOT_VIBE));
        lv_obj_set_style_text_color(mc_mood, COL(s_th.teal), 0);
    } else if (work) {
        lv_label_set_text(mc_eyes, blink ? "-  w  -" : "o  w  o");
        lv_label_set_text(mc_fx, (s_mcFrame & 2) ? "*" : "");
        lv_obj_set_style_text_color(mc_fx, COL(s_th.blue), 0);
        bool step = (s_mcFrame % 2) == 0;
        pawLY = deskY - (step ? 14 : 5);
        pawRY = deskY - (step ? 5 : 14);
        drumming = true;
        lv_label_set_text(mc_mood, T(S_MASCOT_WORK));
        lv_obj_set_style_text_color(mc_mood, COL(s_th.blue), 0);
    } else {
        lv_label_set_text(mc_eyes, "-  w  -");
        static const char *const ZZZ[3] = {"z", "z Z", "z Z z"};
        lv_label_set_text(mc_fx, ZZZ[(s_mcFrame / 3) % 3]);
        lv_obj_set_style_text_color(mc_fx, COL(s_th.lavender), 0);
        headBob = ((s_mcFrame / 4) & 1) ? -2 : 0;
        lv_label_set_text(mc_mood, T(S_MASCOT_SLEEP));
        lv_obj_set_style_text_color(mc_mood, COL(s_th.lavender), 0);
    }

    if (mc_ck_l) lv_obj_set_style_bg_opa(mc_ck_l, cheekOpa, 0);
    if (mc_ck_r) lv_obj_set_style_bg_opa(mc_ck_r, cheekOpa, 0);

    // Dynamic RGB keyboard key glow + underglow synchronized with drumming
    const uint32_t rgb[8] = {s_th.sky, s_th.blue, s_th.mauve, s_th.teal, s_th.green, s_th.yellow, s_th.peach, s_th.teal};
    for (int k = 0; k < 8; ++k) {
        if (!mc_keys[k]) continue;
        bool lit = drumming && (((s_mcFrame + k) % 3) == 0);
        lv_obj_set_style_bg_color(mc_keys[k], COL(lit ? rgb[k] : s_th.surface2), 0);
    }
    if (mc_kbGlow) {
        uint32_t gcol = drumming ? rgb[s_mcFrame % 7] : s_th.surface1;
        lv_obj_set_style_bg_color(mc_kbGlow, COL(gcol), 0);
        lv_obj_set_style_bg_opa(mc_kbGlow, drumming ? LV_OPA_80 : LV_OPA_40, 0);
    }

    lv_obj_set_pos(mc_head, cx - 46, deskY - 54 + headBob);
    lv_obj_set_pos(mc_paw_l, cx - 42, pawLY);
    lv_obj_set_pos(mc_paw_r, cx + 20, pawRY);
    lv_obj_set_pos(mc_fx, cx + 48, deskY - 56 + headBob);
}

void uiTick() {
    int &lastSec = s_tickLastSec, &lastMin = s_tickLastMin;
    static uint32_t lastAgo = 0;

    time_t now = time(nullptr);
    if (now > TIME_VALID_EPOCH) {
        struct tm t;
        stateLock();
        localtime_r(&now, &t);
        stateUnlock();
        if (t.tm_sec != lastSec) {
            if (w_secbar) lv_bar_set_value(w_secbar, t.tm_sec, t.tm_sec > lastSec ? LV_ANIM_ON : LV_ANIM_OFF);
            lastSec = t.tm_sec;
        }
        int minKey = t.tm_yday * 1440 + t.tm_hour * 60 + t.tm_min;
        if (minKey != lastMin) {
            lastMin = minKey;
            char buf[32];
            strftime(buf, sizeof(buf), "%H:%M", &t);
            if (w_clock) lv_label_set_text(w_clock, buf);
            lv_label_set_text(sb_time, buf);
            if (n_clock) lv_label_set_text(n_clock, buf);
            if (w_wday) lv_label_set_text(w_wday, i18nWeekdayLong(t.tm_wday));
            snprintf(buf, sizeof(buf), "%02d %s %d", t.tm_mday, i18nMonthDate(t.tm_mon), t.tm_year + 1900);
            if (w_date) lv_label_set_text(w_date, buf);
            if (n_date) lv_label_set_text(n_date, buf);
        }
    }

    if (v_status && !s_valBusy && s_valHasUpdate && millis() - lastAgo > VAL_AGO_REFRESH_MS) {
        lastAgo = millis();
        if (s_valError[0]) {
            lv_label_set_text(v_status, i18nError(s_valError));
            lv_obj_set_style_text_color(v_status, COL(s_th.red), 0);
        } else {
            uint32_t mins = (millis() - s_valUpdatedMs) / 60000;
            if (mins == 0) lv_label_set_text(v_status, T(S_JUST_NOW));
            else lv_label_set_text_fmt(v_status, T(S_MIN_AGO_FMT), (unsigned long)mins);
            lv_obj_set_style_text_color(v_status, COL(s_th.overlay0), 0);
        }
    }
    tickMascot();

    if (s_mediaValid && s_mediaPlaying && m_pos && m_bar) {
        uint32_t elapsed = (millis() - s_mediaSyncMs) / 1000UL;
        uint32_t cap = s_mediaDur > 0 ? (uint32_t)s_mediaDur : (uint32_t)MAX_MEDIA_SEC;
        uint16_t curPos = (uint16_t)min((uint32_t)s_mediaPosBase + elapsed, cap);
        if (curPos != s_mediaShownPos) {
            s_mediaShownPos = curPos;
            char b1[12];
            fmtMmSs(b1, sizeof(b1), curPos);
            lv_label_set_text(m_pos, b1);
            if (s_mediaDur > 0) {
                int pct = constrain((int)((uint32_t)curPos * 100UL / s_mediaDur), 0, 100);
                lv_bar_set_value(m_bar, pct, LV_ANIM_OFF);
            }
        }
    }
}

void uiSetStatus(bool wifi, int rssi, const char *ip, bool pcOnline, bool pcViaSerial) {
    uint32_t wc = !wifi ? s_th.red : rssi >= RSSI_GOOD ? s_th.green : rssi >= RSSI_FAIR ? s_th.yellow : s_th.peach;
    lv_obj_set_style_text_color(sb_wifi, COL(wc), 0);
    lv_obj_set_style_text_opa(sb_wifi, wifi ? LV_OPA_COVER : LV_OPA_60, 0);
    strlcpy(s_ipText, wifi ? ip : "", sizeof(s_ipText));

    if (pcOnline) {
        lv_label_set_text(sb_pc, T(pcViaSerial ? S_PC_USB : S_PC_ON));
        lv_obj_set_style_text_color(sb_pc, COL(s_th.green), 0);
        lv_obj_set_style_bg_color(sb_pc, lv_color_mix(COL(s_th.green), COL(s_th.mantle), 50), 0);
    } else {
        lv_label_set_text(sb_pc, T(S_PC_OFF));
        lv_obj_set_style_text_color(sb_pc, COL(s_th.overlay0), 0);
        lv_obj_set_style_bg_color(sb_pc, COL(s_th.surface0), 0);
    }
}

void uiSetWeather(const WeatherData &w, const char *city) {
    char buf[64];
    if (w.valid && n_temp) {
        fmtTemp(buf, sizeof(buf), w.temp);
        lv_label_set_text(n_temp, buf);
    }
    if (!built(SCR_WEATHER)) return;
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
    snprintf(buf, sizeof(buf), T(S_WEATHER_META_FMT),
             (unsigned long)s_th.sky, w.humidity, (unsigned long)s_th.teal, w.wind);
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
        const char *sep = (!s_portrait && (strlen(mx) + strlen(mn) >= 7)) ? "/" : " ";
        snprintf(buf, sizeof(buf), "%s%s#%06lx %s#", mx, sep, (unsigned long)s_th.overlay0, mn);
        lv_label_set_text(f_temp[i], buf);
        drawWeatherIcon(f_icon[i], d.code, true, 20);
    }
}

static uint32_t rankColor(int tier) {
    if (tier <= 2) return s_th.subtext0;
    if (tier <= 5) return s_th.overlay0;
    if (tier <= 8) return s_th.peach;
    if (tier <= 11) return s_th.lavender;
    if (tier <= 14) return s_th.yellow;
    if (tier <= 17) return s_th.teal;
    if (tier <= 20) return s_th.mauve;
    if (tier <= 23) return s_th.green;
    if (tier <= 26) return s_th.red;
    return s_th.rosewater;
}

static void setMetric(lv_obj_t *l, const char *txt, uint32_t col) {
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_color(l, COL(col), 0);
}

void uiSetValorant(const ValorantData &v, bool busy, bool configured, const char *ip) {
    if (!built(SCR_VALORANT)) return;
    char buf[64];

    if (!configured) {
        snprintf(buf, sizeof(buf), T(S_OPEN_URL_FMT), ip);
        lv_label_set_text(v_overlay_ip, buf);
        lv_obj_clear_flag(v_overlay, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(v_overlay, LV_OBJ_FLAG_HIDDEN);
    }

    s_valBusy = busy;
    if (busy) {
        lv_obj_clear_flag(v_spin, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(v_status, T(S_UPDATING));
        lv_obj_set_style_text_color(v_status, COL(s_th.overlay0), 0);
        return;
    }
    lv_obj_add_flag(v_spin, LV_OBJ_FLAG_HIDDEN);

    s_valHasUpdate = v.updatedMs != 0 || v.error[0];
    s_valUpdatedMs = v.updatedMs;
    strlcpy(s_valError, v.error, sizeof(s_valError));

    if (v.error[0]) {
        lv_label_set_text(v_status, i18nError(v.error));
        lv_obj_set_style_text_color(v_status, COL(s_th.red), 0);
    } else if (v.updatedMs) {
        lv_label_set_text(v_status, T(S_JUST_NOW));
        lv_obj_set_style_text_color(v_status, COL(s_th.overlay0), 0);
    }

    if (!v.valid) return;
    setBadge(v.tier);

    lv_label_set_text(v_rank, v.rank);
    lv_obj_set_style_text_color(v_rank, COL(rankColor(v.tier)), 0);
    if (v.tier < 3) {
        snprintf(buf, sizeof(buf), "#%06lx -- / 100#", (unsigned long)s_th.overlay0);
        lv_bar_set_value(v_bar, 0, LV_ANIM_OFF);
    } else if (v.tier >= 24) {
        snprintf(buf, sizeof(buf), "%d #%06lx RR#", v.rr, (unsigned long)s_th.overlay0);
        lv_bar_set_value(v_bar, constrain(v.rr, 0, 100), LV_ANIM_ON);
    } else {
        snprintf(buf, sizeof(buf), "%d #%06lx / 100#", v.rr, (unsigned long)s_th.overlay0);
        lv_bar_set_value(v_bar, constrain(v.rr, 0, 100), LV_ANIM_ON);
    }
    lv_label_set_text(v_rr, buf);

    if (v.tier < 3) {
        lv_label_set_text(v_delta, "");
    } else if (v.lastChange != 0) {
        snprintf(buf, sizeof(buf), T(S_RR_LAST_FMT), v.lastChange);
        lv_label_set_text(v_delta, buf);
        lv_obj_set_style_text_color(v_delta, COL(v.lastChange > 0 ? s_th.green : s_th.red), 0);
    } else {
        lv_label_set_text(v_delta, T(S_RR_LAST_ZERO));
        lv_obj_set_style_text_color(v_delta, COL(s_th.overlay0), 0);
    }
    if (s_portrait) {
        lv_obj_align(v_rr, LV_ALIGN_TOP_LEFT, 54, 22);
        lv_obj_align(v_delta, LV_ALIGN_TOP_RIGHT, 0, 24);
    } else {
        lv_obj_align(v_delta, LV_ALIGN_TOP_RIGHT, 0, 22);
        lv_obj_align(v_rr, LV_ALIGN_TOP_RIGHT, 0, 0);
    }

    if (v.hasMatches) {
        snprintf(buf, sizeof(buf), "%.2f", v.kd);
        setMetric(v_kd, buf, v.kd >= 1.0f ? s_th.green : s_th.red);
        snprintf(buf, sizeof(buf), "%.1f%%", v.hsPct);
        setMetric(v_hs, buf, v.hsPct >= 20.0f ? s_th.yellow : s_th.text);
        snprintf(buf, sizeof(buf), "%d%%", v.winrate);
        setMetric(v_wr, buf, v.winrate >= 50 ? s_th.green : s_th.red);
    } else {
        setMetric(v_kd, "--", s_th.overlay0);
        setMetric(v_hs, "--", s_th.overlay0);
        setMetric(v_wr, "--", s_th.overlay0);
    }

    if (!v.sessValid) {
        lv_obj_set_style_text_font(v_sess, F16, 0);
        lv_label_set_text(v_sess, "--");
    } else if (v.sessW + v.sessL == 0) {
        lv_obj_set_style_text_font(v_sess, F14, 0);
        snprintf(buf, sizeof(buf), T(S_NO_GAMES), (unsigned long)s_th.overlay0);
        lv_label_set_text(v_sess, buf);
    } else {
        bool bigCnt = (v.sessW >= 10 && v.sessL >= 10);
        lv_obj_set_style_text_font(v_sess, bigCnt ? F14 : F16, 0);
        snprintf(buf, sizeof(buf), T(S_SESSION_WL_FMT),
                 (unsigned long)s_th.green, v.sessW, (unsigned long)s_th.overlay0, (unsigned long)s_th.red, v.sessL);
        lv_label_set_text(v_sess, buf);
    }
    if (v.sessRRValid && (v.sessW + v.sessL) > 0) {
        bool bigRr = (v.sessRR >= 100 || v.sessRR <= -100);
        lv_obj_set_style_text_font(v_sess_rr, bigRr ? F14 : F16, 0);
        if (v.sessRR == 0) snprintf(buf, sizeof(buf), "0 RR");
        else snprintf(buf, sizeof(buf), "%+d RR", v.sessRR);
        lv_label_set_text(v_sess_rr, buf);
        uint32_t rc = v.sessRR > 0 ? s_th.green : v.sessRR < 0 ? s_th.red : s_th.subtext0;
        lv_obj_set_style_text_color(v_sess_rr, COL(rc), 0);
    } else {
        lv_label_set_text(v_sess_rr, "");
    }
    if (s_portrait) lv_obj_align(v_sess_rr, LV_ALIGN_TOP_RIGHT, 0, 18);
    else lv_obj_align(v_sess_rr, LV_ALIGN_RIGHT_MID, -98, 0);

    for (int i = 0; i < 5; ++i) {
        uint32_t col = s_th.surface0;
        if (v.last5[i] == 1) col = s_th.green;
        else if (v.last5[i] == 0) col = s_th.red;
        else if (v.last5[i] == 2) col = s_th.overlay0;
        lv_obj_set_style_bg_color(v_caps[i], COL(col), 0);
    }
}

static void setGaugeTemp(Gauge &g, float load, float temp, bool approx = false) {
    char buf[16];
    if (load < 0) {
        lv_label_set_text(g.pct, "N/A");
        arcAnimateTo(g.arc, 0);
    } else {
        snprintf(buf, sizeof(buf), "%d%%", (int)lroundf(load));
        lv_label_set_text(g.pct, buf);
        arcAnimateTo(g.arc, (int)lroundf(load));
    }
    if (temp > 0) {
        snprintf(buf, sizeof(buf), approx ? "~%d\xC2\xB0" "C" : "%d\xC2\xB0" "C", (int)lroundf(temp));
        lv_label_set_text(g.big, buf);
        uint32_t c = temp >= TEMP_HOT_C ? s_th.red : temp >= TEMP_WARN_C ? s_th.peach : s_th.text;
        lv_obj_set_style_text_color(g.big, COL(c), 0);
    } else {
        lv_label_set_text(g.big, "--\xC2\xB0" "C");
        lv_obj_set_style_text_color(g.big, COL(s_th.overlay0), 0);
    }
}

static void fmtRate(char *buf, size_t n, const char *sym, float kbs) {
    if (kbs < 0) snprintf(buf, n, "%s  --", sym);
    else if (kbs >= 1024.0f) snprintf(buf, n, "%s  %.1f %s", sym, kbs / 1024.0f, T(S_MBS));
    else snprintf(buf, n, "%s  %.0f %s", sym, kbs, T(S_KBS));
}

void uiSetPc(const PcData &p, bool online, const char *ip) {
    char buf[48];
    if (!online) {
        snprintf(buf, sizeof(buf), T(S_OPEN_URL_FMT), ip);
        if (m_overlay_ip) lv_label_set_text(m_overlay_ip, buf);
        if (d_overlay_ip) lv_label_set_text(d_overlay_ip, buf);
        if (d_overlay) lv_obj_clear_flag(d_overlay, LV_OBJ_FLAG_HIDDEN);
        if (!built(SCR_PC)) return;
        lv_label_set_text(pc_overlay_ip, buf);
        lv_obj_clear_flag(pc_overlay, LV_OBJ_FLAG_HIDDEN);
        arcAnimateTo(g_cpu.arc, 0);
        arcAnimateTo(g_gpu.arc, 0);
        arcAnimateTo(g_ram.arc, 0);
        return;
    }
    if (d_overlay) lv_obj_add_flag(d_overlay, LV_OBJ_FLAG_HIDDEN);
    if (!built(SCR_PC)) return;
    lv_obj_add_flag(pc_overlay, LV_OBJ_FLAG_HIDDEN);

    setGaugeTemp(g_cpu, p.cpu, p.cpuT, p.cpuTApprox);
    setGaugeTemp(g_gpu, p.gpu, p.gpuT);

    snprintf(buf, sizeof(buf), "%d%%", (int)lroundf(p.ram));
    lv_label_set_text(g_ram.pct, buf);
    arcAnimateTo(g_ram.arc, (int)lroundf(p.ram));

    const char *slash = strchr(p.ramGb, '/');
    if (slash) {
        int n = min((int)(slash - p.ramGb), 10);
        char used[12];
        memcpy(used, p.ramGb, n);
        used[n] = '\0';
        lv_label_set_text(g_ram.big, used);
        snprintf(buf, sizeof(buf), T(S_GB_OF_FMT), slash + 1);
        lv_label_set_text(g_ram.sub, buf);
    } else {
        lv_label_set_text(g_ram.big, p.ramGb[0] ? p.ramGb : "--");
        lv_label_set_text(g_ram.sub, T(S_GB_USED));
    }

    fmtRate(buf, sizeof(buf), LV_SYMBOL_DOWNLOAD, p.netDown);
    lv_label_set_text(n_down, buf);
    fmtRate(buf, sizeof(buf), LV_SYMBOL_UPLOAD, p.netUp);
    lv_label_set_text(n_up, buf);
    lv_label_set_text(n_link, T(p.viaSerial ? S_LIVE_USB : S_LIVE_WIFI));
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
        int tile = s_tileForScreen[screen];
        if (tile < 0) return;
        uint8_t cur = activeScreen();
        if (prev < 0) s_returnScreen = (cur == SCR_VALORANT || cur == SCR_LIVE) ? -1 : (int)cur;
        goTile(tile);
    } else {
        uint8_t cur = activeScreen();
        if (s_returnScreen >= 0 && s_returnScreen < SCREEN_COUNT &&
            (cur == SCR_VALORANT || cur == SCR_LIVE)) {
            int retTile = s_tileForScreen[s_returnScreen];
            if (retTile >= 0) goTile(retTile);
        }
        s_returnScreen = -1;
    }
}

void uiSetLive(const LiveData &l, bool showEnemyStats) {
    if (s_tileForScreen[SCR_LIVE] < 0) return;
    const char *liveTab = s_portrait ? "LIVE" : T(S_TAB_LIVE);
    if (tab_live_lbl) {
        if (l.active) {
            char tl[40];
            snprintf(tl, sizeof(tl), "#%06lx \xE2\x80\xA2# %s", (unsigned long)s_th.red, liveTab);
            lv_label_set_text(tab_live_lbl, tl);
        } else {
            lv_label_set_text(tab_live_lbl, liveTab);
        }
    }
    if (!built(SCR_LIVE)) return;
    for (int k = 0; k < 2; ++k) {
        if (showEnemyStats) lv_obj_clear_flag(l_hdr[1][k], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(l_hdr[1][k], LV_OBJ_FLAG_HIDDEN);
    }
    if (!l.active) {
        lv_obj_clear_flag(l_overlay, LV_OBJ_FLAG_HIDDEN);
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
        lv_obj_set_style_text_color(l_state, COL(s_th.yellow), 0);
        lv_obj_set_style_bg_color(l_state, lv_color_mix(COL(s_th.yellow), COL(s_th.base), 40), 0);
    } else {
        char aBuf[8], eBuf[8];
        snprintf(aBuf, sizeof(aBuf), "%d", l.ally);
        snprintf(eBuf, sizeof(eBuf), "%d", l.enemy);
        lv_label_set_text(l_score_ally, aBuf);
        lv_label_set_text(l_score_enemy, eBuf);
        lv_obj_clear_flag(l_score_colon, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(l_score_ally, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(l_score_enemy, LV_OBJ_FLAG_HIDDEN);
        int gap = s_portrait ? 4 : 6;
        lv_obj_update_layout(l_score_ally);
        lv_obj_update_layout(l_score_enemy);
        lv_obj_align_to(l_score_ally, l_score_colon, LV_ALIGN_OUT_LEFT_MID, -gap, 1);
        lv_obj_align_to(l_score_enemy, l_score_colon, LV_ALIGN_OUT_RIGHT_MID, gap, 1);
        snprintf(buf, sizeof(buf), T(S_ROUND_FMT), l.ally + l.enemy + 1);
        lv_label_set_text(l_state, buf);
        lv_obj_set_style_text_color(l_state, COL(s_th.red), 0);
        lv_obj_set_style_bg_color(l_state, lv_color_mix(COL(s_th.red), COL(s_th.base), 40), 0);
    }
    lv_obj_align(l_state, LV_ALIGN_RIGHT_MID, 0, 0);

    int idx[2] = {0, 0};
    for (int i = 0; i < l.n; ++i) {
        const LivePlayer &p = l.p[i];
        int t = p.ally ? 0 : 1;
        if (idx[t] >= 5) continue;
        LiveRow &r = l_rows[t][idx[t]++];
        lv_obj_clear_flag(r.row, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_opa(r.row, p.me ? LV_OPA_10 : LV_OPA_TRANSP, 0);

        lv_label_set_text(r.agent, p.agent[0] ? p.agent : (l.pregame ? T(S_PICKING) : "?"));
        lv_obj_set_style_text_color(r.agent, COL(p.me ? s_th.yellow : p.agent[0] ? s_th.text : s_th.overlay0), 0);

        if (!p.ally && !showEnemyStats) {
            lv_obj_set_width(r.agent, s_portrait ? 208 : 130);
            for (int k = 0; k < 2; ++k) {
                lv_obj_add_flag(r.rank[k], LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(r.code[k], LV_OBJ_FLAG_HIDDEN);
            }
            lv_obj_add_flag(r.kd, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_set_width(r.agent, s_portrait ? 110 : 52);
        lv_obj_clear_flag(r.kd, LV_OBJ_FLAG_HIDDEN);

        for (int k = 0; k < 2; ++k) {
            int tier = k == 0 ? p.tier : p.peak;
            if (const lv_img_dsc_t *img = iconGet(tier, ICON_SMALL)) {
                lv_img_set_src(r.rank[k], img);
                lv_obj_clear_flag(r.rank[k], LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(r.code[k], LV_OBJ_FLAG_HIDDEN);
            } else {
                tierShort(tier, buf, sizeof(buf));
                lv_label_set_text(r.code[k], buf);
                lv_obj_set_style_text_color(r.code[k], COL(rankColor(tier)), 0);
                lv_obj_clear_flag(r.code[k], LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(r.rank[k], LV_OBJ_FLAG_HIDDEN);
            }

            lv_obj_set_style_img_opa(r.rank[k], k == 1 ? LV_OPA_80 : LV_OPA_COVER, 0);
            lv_obj_set_style_text_opa(r.code[k], k == 1 ? LV_OPA_80 : LV_OPA_COVER, 0);
        }

        if (p.kd >= 0) {
            snprintf(buf, sizeof(buf), "%.2f", p.kd);
            lv_label_set_text(r.kd, buf);
            lv_obj_set_style_text_color(r.kd, COL(p.kd >= LIVE_KD_GOOD ? s_th.green : p.kd < LIVE_KD_LOW ? s_th.red : s_th.text), 0);
        } else {
            lv_label_set_text(r.kd, p.kd <= -1.5f ? "--" : "...");
            lv_obj_set_style_text_color(r.kd, COL(s_th.overlay0), 0);
        }
    }
    for (int t = 0; t < 2; ++t)
        for (int i = idx[t]; i < 5; ++i) lv_obj_add_flag(l_rows[t][i].row, LV_OBJ_FLAG_HIDDEN);

    if (l.pregame) {
        snprintf(buf, sizeof(buf), "%s  #%06lx ?#", T(S_ENEMIES), (unsigned long)s_th.overlay0);
        lv_label_set_text(l_team_title[1], buf);
    } else {
        lv_label_set_text(l_team_title[1], T(S_ENEMIES));
    }
}

void uiShowPairCode(const char *code) {
    if (s_pairBox) {
        lv_obj_del(s_pairBox);
        s_pairBox = nullptr;
    }
    if (!code || !code[0]) return;
    s_pairBox = mkCard(lv_layer_top(), 0, 0, s_portrait ? 222 : 270, 160);
    lv_obj_center(s_pairBox);
    lv_obj_set_style_border_color(s_pairBox, COL(s_th.mauve), 0);
    lv_obj_set_style_border_width(s_pairBox, 2, 0);
    lv_obj_set_style_shadow_color(s_pairBox, COL(s_th.crust), 0);
    lv_obj_set_style_shadow_width(s_pairBox, 30, 0);
    lv_obj_set_style_shadow_opa(s_pairBox, LV_OPA_80, 0);
    lv_obj_set_flex_flow(s_pairBox, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_pairBox, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_pairBox, 4, 0);
    mkLabel(s_pairBox, s_portrait ? F16 : F20, s_th.text, T(S_PAIR_TITLE));
    char spaced[12];
    snprintf(spaced, sizeof(spaced), "%c %c %c %c", code[0], code[1], code[2], code[3]);
    lv_obj_t *c = mkLabel(s_pairBox, &lv_font_montserrat_44, s_th.yellow, spaced);
    lv_obj_set_style_text_letter_space(c, s_portrait ? 0 : 2, 0);
    lv_obj_t *h = mkLabel(s_pairBox, F12, s_th.subtext0, T(S_PAIR_HINT));
    lv_obj_set_width(h, s_portrait ? 196 : 230);
    lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_CENTER, 0);
}

static void fmtMmSs(char *buf, size_t n, uint16_t sec) {
    snprintf(buf, n, "%u:%02u", (unsigned)(sec / 60), (unsigned)(sec % 60));
}

void uiSetMedia(const MediaData &m, bool pcOnline) {
    uint32_t nowMs = millis();
    bool effectivePlaying = m.valid && m.playing;
    if (!pcOnline || !m.valid) {
        s_mediaValid = false;
        s_mediaPlaying = false;
        s_mediaPlayHoldUntil = 0;
    } else {
        const char *prevTitle = m_title ? lv_label_get_text(m_title) : nullptr;
        if (s_mediaPlayHoldUntil && ((m.dur != s_mediaDur) || (prevTitle && strcmp(prevTitle, m.title) != 0))) {
            s_mediaPlayHoldUntil = 0;
        }
        bool holding = s_mediaPlayHoldUntil && (int32_t)(s_mediaPlayHoldUntil - nowMs) > 0;
        if (holding) {
            if (m.playing == s_mediaHoldTarget) {
                s_mediaPlayHoldUntil = 0;
            } else {
                effectivePlaying = s_mediaHoldTarget;
            }
        } else {
            s_mediaPlayHoldUntil = 0;
        }
        s_mediaValid = true;
        s_mediaPlaying = effectivePlaying;
        if (!holding || m.playing == s_mediaHoldTarget) {
            s_mediaPosBase = m.pos;
            s_mediaDur = m.dur;
            s_mediaSyncMs = nowMs;
            s_mediaShownPos = m.pos;
        }
    }
    if (!built(SCR_MEDIA)) return;
    if (!pcOnline) {
        lv_obj_clear_flag(m_overlay, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_add_flag(m_overlay, LV_OBJ_FLAG_HIDDEN);

    lv_label_set_text(m_play_lbl, s_mediaPlaying ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);

    if (!m.valid) {
        lv_label_set_text(m_title, T(S_MEDIA_IDLE));
        lv_obj_set_style_text_color(m_title, COL(s_th.subtext0), 0);
        lv_obj_align(m_title, s_portrait ? LV_ALIGN_TOP_MID : LV_ALIGN_TOP_LEFT, s_portrait ? 0 : 66, s_portrait ? 86 : 18);
        lv_label_set_text(m_artist, "");
        lv_label_set_text(m_pos, "--:--");
        lv_label_set_text(m_dur, "--:--");
        lv_bar_set_value(m_bar, 0, LV_ANIM_OFF);
        lv_obj_set_style_bg_opa(m_disc, LV_OPA_50, 0);
        if (s_artValid) {
            s_artValid = false;
            syncMediaArtVis();
        }
        return;
    }

    lv_obj_set_style_bg_opa(m_disc, effectivePlaying ? LV_OPA_COVER : LV_OPA_60, 0);
    lv_obj_set_style_text_color(m_title, COL(s_th.text), 0);
    lv_obj_align(m_title, s_portrait ? LV_ALIGN_TOP_MID : LV_ALIGN_TOP_LEFT, s_portrait ? 0 : 66, s_portrait ? 76 : 4);
    lv_label_set_text(m_title, m.title);
    lv_label_set_text(m_artist, m.artist[0] ? m.artist : T(effectivePlaying ? S_MEDIA_PLAYING : S_MEDIA_PAUSED));

    char b1[12], b2[12];
    if (m.dur > 0) {
        uint16_t dispPos = min(s_mediaShownPos, m.dur);
        fmtMmSs(b1, sizeof(b1), dispPos);
        fmtMmSs(b2, sizeof(b2), m.dur);
        lv_label_set_text(m_pos, b1);
        lv_label_set_text(m_dur, b2);
        int pct = constrain((int)((uint32_t)dispPos * 100UL / m.dur), 0, 100);
        lv_bar_set_value(m_bar, pct, LV_ANIM_ON);
    } else {
        if (s_mediaShownPos > 0) fmtMmSs(b1, sizeof(b1), s_mediaShownPos);
        else strlcpy(b1, "", sizeof(b1));
        lv_label_set_text(m_pos, b1);
        lv_label_set_text(m_dur, effectivePlaying ? "LIVE" : "--:--");
        lv_bar_set_value(m_bar, effectivePlaying ? 100 : 0, LV_ANIM_OFF);
    }
}

void uiSetMediaArt(const uint8_t *rgb565, bool valid) {
    if (valid && rgb565) {
        s_artDsc.data = rgb565;
        s_artValid = true;
    } else {
        s_artValid = false;
    }
    syncMediaArtVis();
}

void uiSetDeckConfig(const MacroSlot macros[MACRO_COUNT]) {
    memcpy(s_macrosCache, macros, sizeof(s_macrosCache));
    if (!built(SCR_DECK)) return;
    for (int i = 0; i < MACRO_COUNT; ++i) applyMacroVisual(i);
}

void uiSetMacroIcons(uint8_t *const icons[MACRO_COUNT], uint8_t mask) {
    s_macroIconMask = mask;
    for (int i = 0; i < MACRO_COUNT; ++i) {
        s_macroIconPtrs[i] = (mask & (1U << i)) ? icons[i] : nullptr;
    }
    if (!built(SCR_DECK)) return;
    for (int i = 0; i < MACRO_COUNT; ++i) applyMacroVisual(i);
}

void uiSetMacroState(uint8_t activeMask) {
    s_macroActiveMask = activeMask;
    if (!built(SCR_DECK)) return;
    for (int i = 0; i < MACRO_COUNT; ++i) applyMacroVisual(i);
}

void uiSetTickers(const TickerData &td) {
    s_tickersCache = td;
    if (!built(SCR_TICKER)) return;
    char buf[32];
    for (int i = 0; i < TICKER_COUNT; ++i) {
        if (!tk_cards[i]) continue;
        const TickerItem &it = td.items[i];
        lv_label_set_text(tk_sym[i], it.id[0] ? it.id : "---");
        if (!it.valid) {
            lv_obj_set_style_text_font(tk_price[i], F14, 0);
            lv_label_set_text(tk_price[i], td.error[0] ? "--" : T(S_TICKER_LOADING));
            lv_obj_set_style_text_color(tk_price[i], COL(s_th.overlay0), 0);
            if (tk_chgBg[i]) lv_obj_add_flag(tk_chgBg[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        fmtTickerPrice(buf, sizeof(buf), it.price, it.isFiat);
        const lv_font_t *pf = (strlen(buf) <= 8) ? &lv_font_montserrat_28 : F20;
        lv_obj_set_style_text_font(tk_price[i], pf, 0);
        lv_label_set_text(tk_price[i], buf);
        lv_obj_set_style_text_color(tk_price[i], COL(s_th.text), 0);
        if (tk_chgBg[i]) lv_obj_clear_flag(tk_chgBg[i], LV_OBJ_FLAG_HIDDEN);
        if (it.hasChange) {
            uint32_t col = it.change24h >= 0.0f ? s_th.green : s_th.red;
            if (fabsf(it.change24h) >= 100.0f) snprintf(buf, sizeof(buf), "%+d%%", (int)lroundf(it.change24h));
            else snprintf(buf, sizeof(buf), "%+.1f%%", it.change24h);
            lv_label_set_text(tk_chg[i], buf);
            lv_obj_set_style_text_color(tk_chg[i], COL(col), 0);
            if (tk_chgBg[i]) {
                lv_obj_set_style_bg_color(tk_chgBg[i], COL(col), 0);
                lv_obj_set_style_bg_opa(tk_chgBg[i], LV_OPA_20, 0);
            }
        } else {
            lv_label_set_text(tk_chg[i], "FX");
            lv_obj_set_style_text_color(tk_chg[i], COL(s_th.subtext0), 0);
            if (tk_chgBg[i]) {
                lv_obj_set_style_bg_color(tk_chgBg[i], COL(s_th.surface0), 0);
                lv_obj_set_style_bg_opa(tk_chgBg[i], LV_OPA_80, 0);
            }
        }
    }
}

static void mascotApplySub() {
    if (!mc_sub) return;
    if (s_mcOnline && s_mcMusic && s_mcTrack[0]) {
        lv_label_set_text(mc_sub, s_mcTrack);
    } else if (s_mcOnline) {
        char buf[32];
        if (s_mcGpu >= 0.0f) snprintf(buf, sizeof(buf), "CPU %d%%  GPU %d%%", (int)lroundf(s_mcCpu), (int)lroundf(s_mcGpu));
        else snprintf(buf, sizeof(buf), "CPU %d%%", (int)lroundf(s_mcCpu));
        lv_label_set_text(mc_sub, buf);
    } else {
        lv_label_set_text(mc_sub, T(S_MASCOT_TAP));
    }
}

void uiSetMascotState(bool pcOnline, float cpu, float gpu, bool musicPlaying, const char *track) {
    s_mcOnline = pcOnline;
    s_mcCpu = cpu;
    s_mcGpu = gpu;
    s_mcLoad = max(cpu, gpu > 0.0f ? gpu : 0.0f);
    s_mcMusic = musicPlaying;
    strlcpy(s_mcTrack, track ? track : "", sizeof(s_mcTrack));
    mascotApplySub();
}

uint8_t uiTakeRefreshMask() {
    uint8_t m = s_refreshMask;
    s_refreshMask = 0;
    return m;
}

void uiSetOtaProgress(bool active, uint8_t pct) {
    if (!active) {
        if (s_otaBox) {
            lv_obj_del(s_otaBox);
            s_otaBox = s_otaBar = s_otaPctLbl = nullptr;
        }
        return;
    }
    if (!s_otaBox) {
        s_otaBox = mkCard(lv_layer_top(), 0, 0, s_portrait ? 222 : 270, 146);
        lv_obj_center(s_otaBox);
        lv_obj_set_style_border_color(s_otaBox, COL(s_th.blue), 0);
        lv_obj_set_style_border_width(s_otaBox, 2, 0);
        lv_obj_set_style_shadow_color(s_otaBox, COL(s_th.crust), 0);
        lv_obj_set_style_shadow_width(s_otaBox, 30, 0);
        lv_obj_set_style_shadow_opa(s_otaBox, LV_OPA_80, 0);
        lv_obj_set_flex_flow(s_otaBox, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(s_otaBox, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(s_otaBox, 10, 0);
        mkLabel(s_otaBox, F16, s_th.text, T(S_OTA_TITLE));
        s_otaBar = mkBar(s_otaBox, s_portrait ? 186 : 228, 10, s_th.blue, s_th.mauve);
        s_otaPctLbl = mkLabel(s_otaBox, F16, s_th.blue, "0%");
        mkLabel(s_otaBox, F12, s_th.subtext0, T(S_OTA_HINT));
    }
    lv_bar_set_value(s_otaBar, constrain(pct, 0, 100), LV_ANIM_OFF);
    char buf[8];
    snprintf(buf, sizeof(buf), "%u%%", (unsigned)pct);
    lv_label_set_text(s_otaPctLbl, buf);
}

void uiSetNight(bool darkAndEnabled) {
    if (!darkAndEnabled) {
        s_nightWakeUntil = 0;
        if (s_nightActive) {
            s_nightActive = false;
            if (lv_scr_act() == scr_night) lv_scr_load_anim(scr_main, LV_SCR_LOAD_ANIM_FADE_ON, 250, 0, false);
        }
        return;
    }
    if (s_nightWakeUntil && (int32_t)(s_nightWakeUntil - millis()) > 0) return;
    s_nightWakeUntil = 0;
    if (!s_nightActive) {
        s_nightActive = true;
        if (s_chartBox) {
            lv_obj_del(s_chartBox);
            s_chartBox = nullptr;
        }
        if (lv_scr_act() == scr_main) lv_scr_load_anim(scr_night, LV_SCR_LOAD_ANIM_FADE_ON, 350, 0, false);
    }
}

bool uiIsNightActive() {
    return s_nightActive;
}
