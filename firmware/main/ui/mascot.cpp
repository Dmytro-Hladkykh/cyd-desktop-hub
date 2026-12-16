#include "ui_internal.h"

namespace cyd::ui {

namespace {

struct MascotSkin { uint32_t ear, face, paw, cheek; };
const MascotSkin MC_SKINS[] = {
    {0xF5EFE6, 0xF5EFE6, 0xF5EFE6, 0xF38BA8},
    {0xF5B971, 0xFAD4A5, 0xF5B971, 0xF38BA8},
    {0x313244, 0xE6EAF5, 0x313244, 0xF38BA8},
    {0xF5C2E7, 0xFCE4F5, 0xF5C2E7, 0xF38BA8},
    {0x94E2D5, 0xD2F5EE, 0x94E2D5, 0xF38BA8},
};
constexpr uint8_t MC_SKIN_COUNT = sizeof(MC_SKINS) / sizeof(MC_SKINS[0]);

lv_obj_t *mc_head = nullptr, *mc_ear_l = nullptr, *mc_ear_r = nullptr, *mc_face = nullptr;
lv_obj_t *mc_ck_l = nullptr, *mc_ck_r = nullptr, *mc_eyes = nullptr, *mc_hp = nullptr;
lv_obj_t *mc_paw_l = nullptr, *mc_paw_r = nullptr, *mc_keys[8]{}, *mc_kbGlow = nullptr;
lv_obj_t *mc_steam = nullptr, *mc_treat = nullptr, *mc_fx = nullptr, *mc_lvl = nullptr;
lv_obj_t *mc_xpbar = nullptr, *mc_mood = nullptr, *mc_sub = nullptr;

bool s_mcOnline = false, s_mcMusic = false;
float s_mcLoad = 0.0f, s_mcCpu = 0.0f, s_mcGpu = -1.0f;
char s_mcTrack[36] = "";
uint32_t s_mcPetUntil = 0, s_mcFeedUntil = 0, s_mcBongoUntil = 0;
uint32_t s_mcPetCount = 0;
uint16_t s_mcXp = 4;
uint8_t s_mcSkin = 0;
uint8_t s_mcFrame = 0;

void updateMascotXp() {
    if (!mc_lvl || !mc_xpbar) return;
    unsigned lvl = 1U + (s_mcXp / 10U);
    int pct = (int)((s_mcXp % 10U) * 10U);
    char buf[16];
    snprintf(buf, sizeof(buf), T(S_MASCOT_LVL), lvl);
    lv_label_set_text(mc_lvl, buf);
    lv_bar_set_value(mc_xpbar, pct, LV_ANIM_ON);
}

void applyMascotSkin() {
    const MascotSkin &sk = MC_SKINS[s_mcSkin % MC_SKIN_COUNT];
    if (mc_ear_l) lv_obj_set_style_bg_color(mc_ear_l, COL(sk.ear), 0);
    if (mc_ear_r) lv_obj_set_style_bg_color(mc_ear_r, COL(sk.ear), 0);
    if (mc_face)  lv_obj_set_style_bg_color(mc_face, COL(sk.face), 0);
    if (mc_paw_l) lv_obj_set_style_bg_color(mc_paw_l, COL(sk.paw), 0);
    if (mc_paw_r) lv_obj_set_style_bg_color(mc_paw_r, COL(sk.paw), 0);
    if (mc_ck_l)  lv_obj_set_style_bg_color(mc_ck_l, COL(sk.cheek), 0);
    if (mc_ck_r)  lv_obj_set_style_bg_color(mc_ck_r, COL(sk.cheek), 0);
}

void addMascotXp(uint8_t pts) {
    if (s_mcXp < 9990) s_mcXp += pts;
    updateMascotXp();
}

void onPetMascot(lv_event_t *) {
    s_mcPetCount++;
    uint32_t until = millisNow() + 2600UL;
    s_mcPetUntil = until ? until : 1;
    addMascotXp(2);
}

void onFeedMascot(lv_event_t *) {
    uint32_t until = millisNow() + 3000UL;
    s_mcFeedUntil = until ? until : 1;
    addMascotXp(3);
}

void onBongoMascot(lv_event_t *) {
    uint32_t until = millisNow() + 2200UL;
    s_mcBongoUntil = until ? until : 1;
    addMascotXp(1);
}

void onSkinMascot(lv_event_t *) {
    s_mcSkin = (uint8_t)((s_mcSkin + 1) % MC_SKIN_COUNT);
    applyMascotSkin();
    uint32_t until = millisNow() + 1400UL;
    s_mcPetUntil = until ? until : 1;
}

lv_obj_t *mkCatPillBtn(lv_obj_t *parent, const char *txt, uint32_t col, lv_event_cb_t cb) {
    lv_obj_t *b = mkBox(parent);
    lv_obj_set_size(b, LV_SIZE_CONTENT, 22);
    lv_obj_set_ext_click_area(b, 12);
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

}  // namespace

void uiMascotReset() {
    mc_head = mc_ear_l = mc_ear_r = mc_face = mc_ck_l = mc_ck_r = mc_eyes = nullptr;
    mc_hp = mc_paw_l = mc_paw_r = mc_kbGlow = mc_steam = mc_treat = nullptr;
    mc_fx = mc_lvl = mc_xpbar = mc_mood = mc_sub = nullptr;
    for (int i = 0; i < 8; ++i) mc_keys[i] = nullptr;
}

void uiMascotBuild(lv_obj_t *tile) {
    const ThemePalette &th = g_ui.th;
    int cw = g_ui.scrW - 10;
    int stageH = g_ui.portrait ? 202 : 140;
    lv_obj_t *stage = mkCard(tile, 5, 5, cw, stageH);
    lv_obj_set_style_pad_all(stage, 0, 0);
    lv_obj_add_flag(stage, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(stage, onPetMascot, LV_EVENT_CLICKED, nullptr);

    int cx = cw / 2;
    int deskY = stageH - 36;

    circle(stage, 18, 42, 3, th.surface2);
    circle(stage, cw - 24, 38, 4, th.surface2);
    circle(stage, 40, 62, 2, th.surface1);
    circle(stage, cw - 38, 66, 2, th.surface1);

    lv_obj_t *btnFeed = mkCatPillBtn(stage, T(S_MASCOT_FEED), th.peach, onFeedMascot);
    lv_obj_align(btnFeed, LV_ALIGN_TOP_LEFT, 7, 6);

    lv_obj_t *btnCoat = mkCatPillBtn(stage, T(S_MASCOT_COAT), th.mauve, onSkinMascot);
    lv_obj_align(btnCoat, LV_ALIGN_TOP_RIGHT, -7, 6);

    mc_lvl = mkLabel(stage, F12, th.yellow, "");
    lv_obj_align(mc_lvl, LV_ALIGN_TOP_MID, -26, 9);
    mc_xpbar = mkBar(stage, 44, 5, th.yellow, th.peach);
    lv_obj_align(mc_xpbar, LV_ALIGN_TOP_MID, 18, 14);
    updateMascotXp();

    mc_head = mkBox(stage);
    lv_obj_set_size(mc_head, 92, 74);
    lv_obj_set_pos(mc_head, cx - 46, deskY - 54);
    lv_obj_add_flag(mc_head, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(mc_head, onPetMascot, LV_EVENT_CLICKED, nullptr);

    mc_ear_l = mkBox(mc_head);
    lv_obj_set_size(mc_ear_l, 22, 22);
    lv_obj_set_pos(mc_ear_l, 12, 8);
    lv_obj_set_style_radius(mc_ear_l, 5, 0);
    lv_obj_set_style_bg_opa(mc_ear_l, LV_OPA_COVER, 0);
    lv_obj_t *eLi = mkBox(mc_ear_l);
    lv_obj_set_size(eLi, 10, 10);
    lv_obj_center(eLi);
    lv_obj_set_style_radius(eLi, 3, 0);
    lv_obj_set_style_bg_color(eLi, COL(th.red), 0);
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
    lv_obj_set_style_bg_color(eRi, COL(th.red), 0);
    lv_obj_set_style_bg_opa(eRi, LV_OPA_60, 0);

    mc_face = mkBox(mc_head);
    lv_obj_set_size(mc_face, 78, 56);
    lv_obj_set_pos(mc_face, 7, 18);
    lv_obj_set_style_radius(mc_face, 26, 0);
    lv_obj_set_style_bg_opa(mc_face, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(mc_face, 2, 0);
    lv_obj_set_style_border_color(mc_face, COL(th.surface2), 0);

    mc_ck_l = circle(mc_face, 9, 27, 8, th.red);
    lv_obj_set_style_bg_opa(mc_ck_l, LV_OPA_40, 0);
    mc_ck_r = circle(mc_face, 57, 27, 8, th.red);
    lv_obj_set_style_bg_opa(mc_ck_r, LV_OPA_40, 0);
    pill(mc_head, 1, 41, 10, 2, th.surface2);
    pill(mc_head, 2, 46, 9, 2, th.surface2);
    pill(mc_head, 81, 41, 10, 2, th.surface2);
    pill(mc_head, 81, 46, 9, 2, th.surface2);

    mc_eyes = mkLabel(mc_face, F16, 0x1E1E2E, "-  w  -");
    lv_obj_align(mc_eyes, LV_ALIGN_CENTER, 0, -1);

    mc_hp = mkBox(mc_head);
    lv_obj_set_size(mc_hp, 92, 52);
    lv_obj_set_pos(mc_hp, 0, 2);
    lv_obj_remove_flag(mc_hp, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *band = mkBox(mc_hp);
    lv_obj_set_size(band, 82, 36);
    lv_obj_set_pos(band, 5, 0);
    lv_obj_set_style_radius(band, 28, 0);
    lv_obj_set_style_border_width(band, 3, 0);
    lv_obj_set_style_border_color(band, COL(th.teal), 0);
    lv_obj_set_style_border_side(
        band, (lv_border_side_t)(LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_LEFT | LV_BORDER_SIDE_RIGHT), 0);
    lv_obj_t *cupL = pill(mc_hp, 1, 24, 9, 20, th.teal);
    lv_obj_set_style_border_width(cupL, 1, 0);
    lv_obj_set_style_border_color(cupL, COL(th.sky), 0);
    lv_obj_t *cupR = pill(mc_hp, 82, 24, 9, 20, th.teal);
    lv_obj_set_style_border_width(cupR, 1, 0);
    lv_obj_set_style_border_color(cupR, COL(th.sky), 0);
    lv_obj_add_flag(mc_hp, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *desk = mkBox(stage);
    lv_obj_set_size(desk, cw - 2, stageH - deskY - 1);
    lv_obj_set_pos(desk, 1, deskY);
    lv_obj_set_style_bg_color(desk, lv_color_mix(COL(th.surface0), COL(th.mantle), 95), 0);
    lv_obj_set_style_bg_opa(desk, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(desk, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(desk, 2, 0);
    lv_obj_set_style_border_color(desk, COL(th.surface1), 0);
    lv_obj_add_flag(desk, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(desk, onBongoMascot, LV_EVENT_CLICKED, nullptr);

    lv_obj_t *edge = mkBox(desk);
    lv_obj_set_size(edge, cw - 2, 6);
    lv_obj_align(edge, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(edge, COL(th.crust), 0);
    lv_obj_set_style_bg_opa(edge, LV_OPA_COVER, 0);

    int matW = g_ui.portrait ? 132 : 164;
    lv_obj_t *mat = mkBox(desk);
    lv_obj_set_size(mat, matW, 25);
    lv_obj_set_pos(mat, (cw - 2 - matW) / 2, 3);
    lv_obj_set_style_radius(mat, 6, 0);
    lv_obj_set_style_bg_color(mat, COL(th.crust), 0);
    lv_obj_set_style_bg_opa(mat, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(mat, 1, 0);
    lv_obj_set_style_border_color(mat, COL(th.surface1), 0);
    lv_obj_set_style_border_opa(mat, LV_OPA_50, 0);

    const int kbW = 96, kbH = 21;
    int kbX = (matW - kbW) / 2;
    mc_kbGlow = pill(mat, kbX + 4, 21, kbW - 8, 2, th.surface1);
    lv_obj_set_style_bg_opa(mc_kbGlow, LV_OPA_70, 0);

    lv_obj_t *kb = mkBox(mat);
    lv_obj_set_size(kb, kbW, kbH);
    lv_obj_set_pos(kb, kbX, 2);
    lv_obj_set_style_radius(kb, 5, 0);
    lv_obj_set_style_bg_color(kb, COL(th.surface0), 0);
    lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(kb, 1, 0);
    lv_obj_set_style_border_color(kb, COL(th.surface2), 0);

    lv_obj_t *esc = mkBox(kb);
    lv_obj_set_size(esc, 8, 6);
    lv_obj_set_pos(esc, 4, 3);
    lv_obj_set_style_radius(esc, 2, 0);
    lv_obj_set_style_bg_color(esc, COL(th.red), 0);
    lv_obj_set_style_bg_opa(esc, LV_OPA_80, 0);
    for (int k = 0; k < 7; ++k) {
        mc_keys[k] = mkBox(kb);
        lv_obj_set_size(mc_keys[k], 8, 6);
        lv_obj_set_pos(mc_keys[k], 15 + k * 11, 3);
        lv_obj_set_style_radius(mc_keys[k], 2, 0);
        lv_obj_set_style_bg_color(mc_keys[k], COL(th.surface2), 0);
        lv_obj_set_style_bg_opa(mc_keys[k], LV_OPA_COVER, 0);
    }

    const int r2[4][2] = {{4, 13}, {19, 9}, {68, 9}, {79, 13}};
    for (int j = 0; j < 4; ++j) {
        lv_obj_t *mk = mkBox(kb);
        lv_obj_set_size(mk, r2[j][1], 6);
        lv_obj_set_pos(mk, r2[j][0], 11);
        lv_obj_set_style_radius(mk, 2, 0);
        lv_obj_set_style_bg_color(mk, COL(th.surface1), 0);
        lv_obj_set_style_bg_opa(mk, LV_OPA_COVER, 0);
    }
    mc_keys[7] = mkBox(kb);
    lv_obj_set_size(mc_keys[7], 36, 6);
    lv_obj_set_pos(mc_keys[7], 30, 11);
    lv_obj_set_style_radius(mc_keys[7], 2, 0);
    lv_obj_set_style_bg_color(mc_keys[7], COL(th.surface2), 0);
    lv_obj_set_style_bg_opa(mc_keys[7], LV_OPA_COVER, 0);

    int mugX = g_ui.portrait ? 14 : 26;
    pill(stage, mugX - 3, deskY + 4, 22, 3, th.surface2);
    lv_obj_t *mug = mkBox(stage);
    lv_obj_set_size(mug, 16, 15);
    lv_obj_set_pos(mug, mugX, deskY - 9);
    lv_obj_set_style_radius(mug, 4, 0);
    lv_obj_set_style_bg_color(mug, COL(th.blue), 0);
    lv_obj_set_style_bg_opa(mug, LV_OPA_COVER, 0);
    pill(mug, 2, 2, 12, 3, th.crust);
    lv_obj_t *hdl = mkBox(stage);
    lv_obj_set_size(hdl, 6, 8);
    lv_obj_set_pos(hdl, mugX + 14, deskY - 6);
    lv_obj_set_style_radius(hdl, 3, 0);
    lv_obj_set_style_border_width(hdl, 2, 0);
    lv_obj_set_style_border_color(hdl, COL(th.blue), 0);
    mc_steam = mkLabel(stage, F12, th.overlay0, "~");
    lv_obj_set_pos(mc_steam, mugX + 4, deskY - 23);

    int dishX = cw - (g_ui.portrait ? 38 : 50);
    pill(stage, dishX + 2, deskY + 5, 22, 3, th.crust);
    lv_obj_t *dish = mkBox(stage);
    lv_obj_set_size(dish, 26, 9);
    lv_obj_set_pos(dish, dishX, deskY - 2);
    lv_obj_set_style_radius(dish, 4, 0);
    lv_obj_set_style_bg_color(dish, COL(th.surface1), 0);
    lv_obj_set_style_bg_opa(dish, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(dish, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(dish, 2, 0);
    lv_obj_set_style_border_color(dish, COL(th.surface2), 0);
    mc_treat = pill(stage, dishX + 6, deskY - 7, 14, 7, th.peach);
    lv_obj_add_flag(mc_treat, LV_OBJ_FLAG_HIDDEN);

    mc_paw_l = mkBox(stage);
    lv_obj_set_size(mc_paw_l, 22, 15);
    lv_obj_set_pos(mc_paw_l, cx - 42, deskY - 3);
    lv_obj_set_style_radius(mc_paw_l, 8, 0);
    lv_obj_set_style_bg_opa(mc_paw_l, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(mc_paw_l, 2, 0);
    lv_obj_set_style_border_color(mc_paw_l, COL(th.surface2), 0);

    mc_paw_r = mkBox(stage);
    lv_obj_set_size(mc_paw_r, 22, 15);
    lv_obj_set_pos(mc_paw_r, cx + 20, deskY - 3);
    lv_obj_set_style_radius(mc_paw_r, 8, 0);
    lv_obj_set_style_bg_opa(mc_paw_r, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(mc_paw_r, 2, 0);
    lv_obj_set_style_border_color(mc_paw_r, COL(th.surface2), 0);

    applyMascotSkin();

    mc_fx = mkLabel(stage, F16, th.blue, "z Z");
    lv_obj_set_pos(mc_fx, cx + 48, deskY - 56);

    int barY = 5 + stageH + 6;
    int barH = g_ui.workH - barY - 5;
    lv_obj_t *bar = mkCard(tile, 5, barY, cw, barH);
    lv_obj_set_style_pad_hor(bar, 10, 0);
    lv_obj_set_style_pad_ver(bar, g_ui.portrait ? 6 : 4, 0);
    mc_mood = mkLabel(bar, F14, th.text, T(S_MASCOT_SLEEP));
    lv_obj_align(mc_mood, g_ui.portrait ? LV_ALIGN_TOP_LEFT : LV_ALIGN_LEFT_MID, 0, 0);
    mc_sub = mkLabel(bar, F12, th.subtext0, T(S_MASCOT_TAP));
    lv_obj_set_width(mc_sub, g_ui.portrait ? cw - 20 : 148);
    lv_label_set_long_mode(mc_sub, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(mc_sub, g_ui.portrait ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(mc_sub, g_ui.portrait ? LV_ALIGN_BOTTOM_LEFT : LV_ALIGN_RIGHT_MID, 0, 0);
}

void uiMascotApplySub() {
    if (!mc_sub) return;
    if (s_mcOnline && s_mcMusic && s_mcTrack[0]) {
        lv_label_set_text(mc_sub, s_mcTrack);
    } else if (s_mcOnline) {
        char buf[32];
        if (s_mcGpu >= 0.0f) {
            snprintf(buf, sizeof(buf), "CPU %d%%  GPU %d%%", (int)std::lroundf(s_mcCpu), (int)std::lroundf(s_mcGpu));
        } else {
            snprintf(buf, sizeof(buf), "CPU %d%%", (int)std::lroundf(s_mcCpu));
        }
        lv_label_set_text(mc_sub, buf);
    } else {
        lv_label_set_text(mc_sub, T(S_MASCOT_TAP));
    }
}

void uiMascotTick() {
    if (!mc_head || activeScreen() != SCR_MASCOT) return;
    const ThemePalette &th = g_ui.th;
    uint32_t now = millisNow();
    bool feeding = s_mcFeedUntil && (int32_t)(s_mcFeedUntil - now) > 0;
    if (!feeding) s_mcFeedUntil = 0;
    bool bongo = s_mcBongoUntil && (int32_t)(s_mcBongoUntil - now) > 0;
    if (!bongo) s_mcBongoUntil = 0;
    bool petted = s_mcPetUntil && (int32_t)(s_mcPetUntil - now) > 0;
    if (!petted) s_mcPetUntil = 0;

    int cw = g_ui.scrW - 10;
    int stageH = g_ui.portrait ? 202 : 140;
    int cx = cw / 2;
    int deskY = stageH - 36;
    s_mcFrame++;

    bool turbo = s_mcOnline && s_mcLoad >= 75.0f;
    bool work = s_mcOnline && s_mcLoad >= 12.0f;
    bool vibe = s_mcOnline && s_mcMusic;
    bool blink = (s_mcFrame % 24) == 0;

    if (mc_hp) {
        if (vibe) lv_obj_remove_flag(mc_hp, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(mc_hp, LV_OBJ_FLAG_HIDDEN);
    }
    if (mc_treat) {
        if (feeding) lv_obj_remove_flag(mc_treat, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(mc_treat, LV_OBJ_FLAG_HIDDEN);
    }
    if (mc_steam) {
        int mugX = g_ui.portrait ? 14 : 26;
        int stOff = (s_mcFrame / 2) % 3;
        lv_obj_set_pos(mc_steam, mugX + 4 + ((stOff == 1) ? 2 : 0), deskY - 22 - stOff * 2);
        lv_obj_set_style_text_opa(mc_steam, stOff == 2 ? LV_OPA_30 : LV_OPA_70, 0);
    }

    int headBob = 0;
    int pawLY = deskY - 3, pawRY = deskY - 3;
    bool drumming = false;
    lv_opa_t cheekOpa = LV_OPA_40;

    if (feeding) {
        lv_label_set_text(mc_eyes, (s_mcFrame & 1) ? "o  3  o" : "^  w  ^");
        lv_label_set_text(mc_fx, "*");
        lv_obj_set_style_text_color(mc_fx, COL(th.peach), 0);
        headBob = (s_mcFrame & 1) ? 2 : -1;
        pawRY = deskY - ((s_mcFrame & 1) ? 14 : 6);
        cheekOpa = LV_OPA_70;
        lv_label_set_text(mc_mood, T(S_MASCOT_NOM));
        lv_obj_set_style_text_color(mc_mood, COL(th.peach), 0);
    } else if (bongo) {
        lv_label_set_text(mc_eyes, ">  w  <");
        lv_label_set_text(mc_fx, (s_mcFrame & 1) ? LV_SYMBOL_AUDIO : "!");
        lv_obj_set_style_text_color(mc_fx, COL(th.yellow), 0);
        headBob = (s_mcFrame & 1) ? -3 : 1;
        pawLY = deskY - ((s_mcFrame & 1) ? 16 : 3);
        pawRY = deskY - ((s_mcFrame & 1) ? 3 : 16);
        drumming = true;
        cheekOpa = LV_OPA_60;
        lv_label_set_text(mc_mood, T(S_MASCOT_BONGO));
        lv_obj_set_style_text_color(mc_mood, COL(th.yellow), 0);
    } else if (petted) {
        lv_label_set_text(mc_eyes, "^  w  ^");
        lv_label_set_text(mc_fx, "<3");
        lv_obj_set_style_text_color(mc_fx, COL(th.red), 0);
        headBob = (s_mcFrame & 1) ? -3 : 0;
        pawLY = deskY - ((s_mcFrame & 1) ? 14 : 6);
        pawRY = deskY - ((s_mcFrame & 1) ? 6 : 14);
        cheekOpa = LV_OPA_80;
        char buf[32];
        snprintf(buf, sizeof(buf), T(S_MASCOT_PURR), (unsigned long)s_mcPetCount);
        lv_label_set_text(mc_mood, buf);
        lv_obj_set_style_text_color(mc_mood, COL(th.red), 0);
    } else if (turbo) {
        lv_label_set_text(mc_eyes, ">  w  <");
        lv_label_set_text(mc_fx, (s_mcFrame & 1) ? "!!" : "!");
        lv_obj_set_style_text_color(mc_fx, COL(th.peach), 0);
        headBob = (s_mcFrame & 1) ? -2 : 1;
        pawLY = deskY - ((s_mcFrame & 1) ? 16 : 4);
        pawRY = deskY - ((s_mcFrame & 1) ? 4 : 16);
        drumming = true;
        lv_label_set_text(mc_mood, T(S_MASCOT_TURBO));
        lv_obj_set_style_text_color(mc_mood, COL(th.peach), 0);
    } else if (vibe) {
        lv_label_set_text(mc_eyes, blink ? "-  w  -" : "^  w  ^");
        lv_label_set_text(mc_fx, LV_SYMBOL_AUDIO);
        lv_obj_set_style_text_color(mc_fx, COL(th.teal), 0);
        bool beat = (s_mcFrame % 2) == 0;
        headBob = beat ? -3 : 0;
        pawLY = deskY - (beat ? 15 : 5);
        pawRY = deskY - (beat ? 5 : 15);
        drumming = true;
        lv_label_set_text(mc_mood, T(S_MASCOT_VIBE));
        lv_obj_set_style_text_color(mc_mood, COL(th.teal), 0);
    } else if (work) {
        lv_label_set_text(mc_eyes, blink ? "-  w  -" : "o  w  o");
        lv_label_set_text(mc_fx, (s_mcFrame & 2) ? "*" : "");
        lv_obj_set_style_text_color(mc_fx, COL(th.blue), 0);
        bool step = (s_mcFrame % 2) == 0;
        pawLY = deskY - (step ? 14 : 5);
        pawRY = deskY - (step ? 5 : 14);
        drumming = true;
        lv_label_set_text(mc_mood, T(S_MASCOT_WORK));
        lv_obj_set_style_text_color(mc_mood, COL(th.blue), 0);
    } else {
        lv_label_set_text(mc_eyes, "-  w  -");
        static const char *const ZZZ[3] = {"z", "z Z", "z Z z"};
        lv_label_set_text(mc_fx, ZZZ[(s_mcFrame / 3) % 3]);
        lv_obj_set_style_text_color(mc_fx, COL(th.lavender), 0);
        headBob = ((s_mcFrame / 4) & 1) ? -2 : 0;
        lv_label_set_text(mc_mood, T(S_MASCOT_SLEEP));
        lv_obj_set_style_text_color(mc_mood, COL(th.lavender), 0);
    }

    if (mc_ck_l) lv_obj_set_style_bg_opa(mc_ck_l, cheekOpa, 0);
    if (mc_ck_r) lv_obj_set_style_bg_opa(mc_ck_r, cheekOpa, 0);

    const uint32_t rgb[8] = {th.sky, th.blue, th.mauve, th.teal, th.green, th.yellow, th.peach, th.teal};
    for (int k = 0; k < 8; ++k) {
        if (!mc_keys[k]) continue;
        bool lit = drumming && (((s_mcFrame + k) % 3) == 0);
        lv_obj_set_style_bg_color(mc_keys[k], COL(lit ? rgb[k] : th.surface2), 0);
    }
    if (mc_kbGlow) {
        uint32_t gcol = drumming ? rgb[s_mcFrame % 7] : th.surface1;
        lv_obj_set_style_bg_color(mc_kbGlow, COL(gcol), 0);
        lv_obj_set_style_bg_opa(mc_kbGlow, drumming ? LV_OPA_80 : LV_OPA_40, 0);
    }

    lv_obj_set_pos(mc_head, cx - 46, deskY - 54 + headBob);
    lv_obj_set_pos(mc_paw_l, cx - 42, pawLY);
    lv_obj_set_pos(mc_paw_r, cx + 20, pawRY);
    lv_obj_set_pos(mc_fx, cx + 48, deskY - 56 + headBob);
}

}  // namespace cyd::ui

using namespace cyd::ui;

void uiSetMascotState(bool pcOnline, float cpu, float gpu, bool musicPlaying, const char *track) {
    s_mcOnline = pcOnline;
    s_mcCpu = cpu;
    s_mcGpu = gpu;
    s_mcLoad = std::max(cpu, gpu > 0.0f ? gpu : 0.0f);
    s_mcMusic = musicPlaying;
    strlcpy(s_mcTrack, track ? track : "", sizeof(s_mcTrack));
    uiMascotApplySub();
}
