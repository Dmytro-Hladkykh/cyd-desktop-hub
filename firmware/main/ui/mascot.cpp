#include "ui_internal.h"

namespace cyd::ui {

namespace {

struct MascotSkin { uint32_t fur, face; };  // fur = ears and paws
const MascotSkin MC_SKINS[] = {
    {0xF5EFE6, 0xF5EFE6},
    {0xF5B971, 0xFAD4A5},
    {0x313244, 0xE6EAF5},
    {0xF5C2E7, 0xFCE4F5},
    {0x94E2D5, 0xD2F5EE},
};
constexpr uint32_t CHEEK = 0xF38BA8;
constexpr uint8_t MC_SKIN_COUNT = sizeof(MC_SKINS) / sizeof(MC_SKINS[0]);

struct Widgets {
    lv_obj_t *head, *ear_l, *ear_r, *face;
    lv_obj_t *ck_l, *ck_r, *eyes, *hp;
    lv_obj_t *paw_l, *paw_r, *keys[8], *kbGlow;
    lv_obj_t *steam, *treat, *fx, *lvl;
    lv_obj_t *xpbar, *mood, *sub;
} S;

bool s_mcOnline = false, s_mcMusic = false;
float s_mcLoad = 0.0f, s_mcCpu = 0.0f, s_mcGpu = -1.0f;
char s_mcTrack[36] = "";
uint32_t s_mcPetUntil = 0, s_mcFeedUntil = 0, s_mcBongoUntil = 0;
uint32_t s_mcPetCount = 0;
uint16_t s_mcXp = 4;
uint8_t s_mcSkin = 0;
uint8_t s_mcFrame = 0;

void updateMascotXp() {
    if (!S.lvl || !S.xpbar) return;
    unsigned lvl = 1U + (s_mcXp / 10U);
    int pct = (int)((s_mcXp % 10U) * 10U);
    char buf[16];
    snprintf(buf, sizeof(buf), T(S_MASCOT_LVL), lvl);
    lv_label_set_text(S.lvl, buf);
    lv_bar_set_value(S.xpbar, pct, LV_ANIM_ON);
}

void applyMascotSkin() {
    const MascotSkin &sk = MC_SKINS[s_mcSkin % MC_SKIN_COUNT];
    for (lv_obj_t *o : {S.ear_l, S.ear_r, S.paw_l, S.paw_r}) lv_obj_set_style_bg_color(o, COL(sk.fur), 0);
    lv_obj_set_style_bg_color(S.face, COL(sk.face), 0);
}

void addMascotXp(uint8_t pts) {
    if (s_mcXp < 9990) s_mcXp += pts;
    updateMascotXp();
}

void onPetMascot(lv_event_t *) {
    s_mcPetCount++;
    s_mcPetUntil = nonZero(millisNow() + 2600UL);
    addMascotXp(2);
}

void onFeedMascot(lv_event_t *) {
    s_mcFeedUntil = nonZero(millisNow() + 3000UL);
    addMascotXp(3);
}

void onBongoMascot(lv_event_t *) {
    s_mcBongoUntil = nonZero(millisNow() + 2200UL);
    addMascotXp(1);
}

void onSkinMascot(lv_event_t *) {
    s_mcSkin = (uint8_t)((s_mcSkin + 1) % MC_SKIN_COUNT);
    applyMascotSkin();
    s_mcPetUntil = nonZero(millisNow() + 1400UL);
}

/// Rounded box: position, size, radius, fill. The whole scene is made of these.
lv_obj_t *rbox(lv_obj_t *p, int x, int y, int w, int h, int r, uint32_t color, lv_opa_t opa = LV_OPA_COVER) {
    lv_obj_t *o = pill(p, x, y, w, h, color);
    lv_obj_set_style_radius(o, r, 0);
    lv_obj_set_style_bg_opa(o, opa, 0);
    return o;
}

void outline(lv_obj_t *o, int w, uint32_t color) {
    lv_obj_set_style_border_width(o, w, 0);
    lv_obj_set_style_border_color(o, COL(color), 0);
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
    S = Widgets{};
}

void uiMascotBuild(lv_obj_t *tile) {
    const ThemePalette &th = g_ui.th;
    int cw = g_ui.scrW - 10;
    int stageH = g_ui.portrait ? 202 : 140;
    lv_obj_t *stage = mkCard(tile, 5, 5, cw, stageH);
    lv_obj_set_style_pad_all(stage, 0, 0);
    lv_obj_set_style_clip_corner(stage, true, 0);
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

    lv_obj_t *lvlRow = mkBox(stage);
    lv_obj_set_size(lvlRow, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(lvlRow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(lvlRow, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(lvlRow, 5, 0);
    lv_obj_align(lvlRow, LV_ALIGN_TOP_MID, 0, 9);
    S.lvl = mkLabel(lvlRow, F12, th.yellow, "");
    S.xpbar = mkBar(lvlRow, 42, 5, th.yellow, th.peach);
    updateMascotXp();

    S.head = mkBox(stage);
    lv_obj_set_size(S.head, 92, 74);
    lv_obj_set_pos(S.head, cx - 46, deskY - 54);
    lv_obj_add_flag(S.head, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(S.head, onPetMascot, LV_EVENT_CLICKED, nullptr);

    for (lv_obj_t **ear : {&S.ear_l, &S.ear_r}) {
        *ear = rbox(S.head, ear == &S.ear_l ? 12 : 58, 8, 22, 22, 5, 0);
        lv_obj_center(rbox(*ear, 0, 0, 10, 10, 3, th.red, LV_OPA_60));
    }
    S.face = rbox(S.head, 7, 18, 78, 56, 26, 0);
    outline(S.face, 2, th.surface2);
    S.ck_l = circle(S.face, 9, 27, 8, CHEEK, LV_OPA_40);
    S.ck_r = circle(S.face, 57, 27, 8, CHEEK, LV_OPA_40);
    pill(S.head, 1, 41, 10, 2, th.surface2);
    pill(S.head, 2, 46, 9, 2, th.surface2);
    pill(S.head, 81, 41, 10, 2, th.surface2);
    pill(S.head, 81, 46, 9, 2, th.surface2);

    S.eyes = mkLabel(S.face, F16, 0x1E1E2E, "-  w  -");
    lv_obj_align(S.eyes, LV_ALIGN_CENTER, 0, -1);

    S.hp = mkBox(S.head);
    lv_obj_set_size(S.hp, 92, 52);
    lv_obj_set_pos(S.hp, 0, 2);
    lv_obj_remove_flag(S.hp, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *band = rbox(S.hp, 5, 0, 82, 36, 28, 0, LV_OPA_TRANSP);
    outline(band, 3, th.teal);
    lv_obj_set_style_border_side(
        band, (lv_border_side_t)(LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_LEFT | LV_BORDER_SIDE_RIGHT), 0);
    for (int x : {1, 82}) outline(pill(S.hp, x, 24, 9, 20, th.teal), 1, th.sky);
    lv_obj_add_flag(S.hp, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *desk = rbox(stage, 1, deskY, cw - 2, stageH - deskY - 1, 0, 0);
    lv_obj_set_style_bg_color(desk, lv_color_mix(COL(th.surface0), COL(th.mantle), 95), 0);
    lv_obj_set_style_border_side(desk, LV_BORDER_SIDE_TOP, 0);
    outline(desk, 2, th.surface1);
    lv_obj_add_flag(desk, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(desk, onBongoMascot, LV_EVENT_CLICKED, nullptr);

    lv_obj_align(rbox(desk, 0, 0, cw - 2, 6, 0, th.crust), LV_ALIGN_BOTTOM_MID, 0, 0);

    int matW = pl(132, 164);
    lv_obj_t *mat = rbox(desk, (cw - 2 - matW) / 2, 3, matW, 25, 6, th.crust);
    outline(mat, 1, th.surface1);
    lv_obj_set_style_border_opa(mat, LV_OPA_50, 0);

    const int kbW = 96, kbH = 21;
    int kbX = (matW - kbW) / 2;
    S.kbGlow = pill(mat, kbX + 4, 21, kbW - 8, 2, th.surface1);
    lv_obj_set_style_bg_opa(S.kbGlow, LV_OPA_70, 0);

    lv_obj_t *kb = rbox(mat, kbX, 2, kbW, kbH, 5, th.surface0);
    outline(kb, 1, th.surface2);
    rbox(kb, 4, 3, 8, 6, 2, th.red, LV_OPA_80);
    for (int k = 0; k < 7; ++k) S.keys[k] = rbox(kb, 15 + k * 11, 3, 8, 6, 2, th.surface2);
    const int r2[4][2] = {{4, 13}, {19, 9}, {68, 9}, {79, 13}};
    for (const auto &k : r2) rbox(kb, k[0], 11, k[1], 6, 2, th.surface1);
    S.keys[7] = rbox(kb, 30, 11, 36, 6, 2, th.surface2);

    int mugX = g_ui.portrait ? 14 : 26;
    pill(stage, mugX - 3, deskY + 4, 22, 3, th.surface2);
    lv_obj_t *mug = rbox(stage, mugX, deskY - 9, 16, 15, 4, th.blue);
    pill(mug, 2, 2, 12, 3, th.crust);
    outline(rbox(stage, mugX + 14, deskY - 6, 6, 8, 3, 0, LV_OPA_TRANSP), 2, th.blue);
    S.steam = mkLabel(stage, F12, th.overlay0, "~");
    lv_obj_set_pos(S.steam, mugX + 4, deskY - 23);

    int dishX = cw - (g_ui.portrait ? 38 : 50);
    pill(stage, dishX + 2, deskY + 5, 22, 3, th.crust);
    lv_obj_t *dish = rbox(stage, dishX, deskY - 2, 26, 9, 4, th.surface1);
    lv_obj_set_style_border_side(dish, LV_BORDER_SIDE_TOP, 0);
    outline(dish, 2, th.surface2);
    S.treat = pill(stage, dishX + 6, deskY - 7, 14, 7, th.peach);
    lv_obj_add_flag(S.treat, LV_OBJ_FLAG_HIDDEN);

    S.paw_l = rbox(stage, cx - 42, deskY - 3, 22, 15, 8, 0);
    S.paw_r = rbox(stage, cx + 20, deskY - 3, 22, 15, 8, 0);
    for (lv_obj_t *paw : {S.paw_l, S.paw_r}) outline(paw, 2, th.surface2);

    applyMascotSkin();

    S.fx = mkLabel(stage, F16, th.blue, "z Z");
    lv_obj_set_pos(S.fx, cx + 48, deskY - 56);

    int barY = 5 + stageH + 6;
    int barH = g_ui.workH - barY - 5;
    lv_obj_t *bar = mkCard(tile, 5, barY, cw, barH);
    lv_obj_set_style_pad_hor(bar, 10, 0);
    lv_obj_set_style_pad_ver(bar, g_ui.portrait ? 6 : 4, 0);
    S.mood = mkLabel(bar, F14, th.text, T(S_MASCOT_SLEEP));
    if (!g_ui.portrait) {
        lv_obj_set_width(S.mood, 134);
        lv_label_set_long_mode(S.mood, LV_LABEL_LONG_DOT);
    }
    lv_obj_align(S.mood, g_ui.portrait ? LV_ALIGN_TOP_LEFT : LV_ALIGN_LEFT_MID, 0, 0);
    S.sub = mkLabel(bar, F12, th.subtext0, T(S_MASCOT_TAP));
    lv_obj_set_width(S.sub, g_ui.portrait ? cw - 20 : 148);
    lv_label_set_long_mode(S.sub, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(S.sub, g_ui.portrait ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(S.sub, g_ui.portrait ? LV_ALIGN_BOTTOM_LEFT : LV_ALIGN_RIGHT_MID, 0, 0);
}

void uiMascotApplySub() {
    if (!S.sub) return;
    if (s_mcOnline && s_mcMusic && s_mcTrack[0]) {
        lv_label_set_text(S.sub, s_mcTrack);
    } else if (s_mcOnline) {
        char buf[32];
        if (s_mcGpu >= 0.0f) {
            snprintf(buf, sizeof(buf), "CPU %d%%  GPU %d%%", (int)std::lroundf(s_mcCpu), (int)std::lroundf(s_mcGpu));
        } else {
            snprintf(buf, sizeof(buf), "CPU %d%%", (int)std::lroundf(s_mcCpu));
        }
        lv_label_set_text(S.sub, buf);
    } else {
        lv_label_set_text(S.sub, T(S_MASCOT_TAP));
    }
}

void uiMascotTick() {
    if (!S.head || activeScreen() != SCR_MASCOT) return;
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

    lv_obj_update_flag(S.hp, LV_OBJ_FLAG_HIDDEN, !vibe);
    lv_obj_update_flag(S.treat, LV_OBJ_FLAG_HIDDEN, !feeding);
    int stOff = (s_mcFrame / 2) % 3;
    lv_obj_set_pos(S.steam, pl(14, 26) + 4 + ((stOff == 1) ? 2 : 0), deskY - 22 - stOff * 2);
    lv_obj_set_style_text_opa(S.steam, stOff == 2 ? LV_OPA_30 : LV_OPA_70, 0);

    int headBob = 0;
    int pawLY = deskY - 3, pawRY = deskY - 3;
    bool drumming = false;
    lv_opa_t cheekOpa = LV_OPA_40;

    if (feeding) {
        lv_label_set_text(S.eyes, (s_mcFrame & 1) ? "o  3  o" : "^  w  ^");
        lv_label_set_text(S.fx, "*");
        lv_obj_set_style_text_color(S.fx, COL(th.peach), 0);
        headBob = (s_mcFrame & 1) ? 2 : -1;
        pawRY = deskY - ((s_mcFrame & 1) ? 14 : 6);
        cheekOpa = LV_OPA_70;
        lv_label_set_text(S.mood, T(S_MASCOT_NOM));
        lv_obj_set_style_text_color(S.mood, COL(th.peach), 0);
    } else if (bongo) {
        lv_label_set_text(S.eyes, ">  w  <");
        lv_label_set_text(S.fx, (s_mcFrame & 1) ? LV_SYMBOL_AUDIO : "!");
        lv_obj_set_style_text_color(S.fx, COL(th.yellow), 0);
        headBob = (s_mcFrame & 1) ? -3 : 1;
        pawLY = deskY - ((s_mcFrame & 1) ? 16 : 3);
        pawRY = deskY - ((s_mcFrame & 1) ? 3 : 16);
        drumming = true;
        cheekOpa = LV_OPA_60;
        lv_label_set_text(S.mood, T(S_MASCOT_BONGO));
        lv_obj_set_style_text_color(S.mood, COL(th.yellow), 0);
    } else if (petted) {
        lv_label_set_text(S.eyes, "^  w  ^");
        lv_label_set_text(S.fx, "<3");
        lv_obj_set_style_text_color(S.fx, COL(th.red), 0);
        headBob = (s_mcFrame & 1) ? -3 : 0;
        pawLY = deskY - ((s_mcFrame & 1) ? 14 : 6);
        pawRY = deskY - ((s_mcFrame & 1) ? 6 : 14);
        cheekOpa = LV_OPA_80;
        char buf[32];
        snprintf(buf, sizeof(buf), T(S_MASCOT_PURR), (unsigned long)s_mcPetCount);
        lv_label_set_text(S.mood, buf);
        lv_obj_set_style_text_color(S.mood, COL(th.red), 0);
    } else if (turbo) {
        lv_label_set_text(S.eyes, ">  w  <");
        lv_label_set_text(S.fx, (s_mcFrame & 1) ? "!!" : "!");
        lv_obj_set_style_text_color(S.fx, COL(th.peach), 0);
        headBob = (s_mcFrame & 1) ? -2 : 1;
        pawLY = deskY - ((s_mcFrame & 1) ? 16 : 4);
        pawRY = deskY - ((s_mcFrame & 1) ? 4 : 16);
        drumming = true;
        lv_label_set_text(S.mood, T(S_MASCOT_TURBO));
        lv_obj_set_style_text_color(S.mood, COL(th.peach), 0);
    } else if (vibe) {
        lv_label_set_text(S.eyes, blink ? "-  w  -" : "^  w  ^");
        lv_label_set_text(S.fx, LV_SYMBOL_AUDIO);
        lv_obj_set_style_text_color(S.fx, COL(th.teal), 0);
        bool beat = (s_mcFrame % 2) == 0;
        headBob = beat ? -3 : 0;
        pawLY = deskY - (beat ? 15 : 5);
        pawRY = deskY - (beat ? 5 : 15);
        drumming = true;
        lv_label_set_text(S.mood, T(S_MASCOT_VIBE));
        lv_obj_set_style_text_color(S.mood, COL(th.teal), 0);
    } else if (work) {
        lv_label_set_text(S.eyes, blink ? "-  w  -" : "o  w  o");
        lv_label_set_text(S.fx, (s_mcFrame & 2) ? "*" : "");
        lv_obj_set_style_text_color(S.fx, COL(th.blue), 0);
        bool step = (s_mcFrame % 2) == 0;
        pawLY = deskY - (step ? 14 : 5);
        pawRY = deskY - (step ? 5 : 14);
        drumming = true;
        lv_label_set_text(S.mood, T(S_MASCOT_WORK));
        lv_obj_set_style_text_color(S.mood, COL(th.blue), 0);
    } else {
        lv_label_set_text(S.eyes, "-  w  -");
        static const char *const ZZZ[3] = {"z", "z Z", "z Z z"};
        lv_label_set_text(S.fx, ZZZ[(s_mcFrame / 3) % 3]);
        lv_obj_set_style_text_color(S.fx, COL(th.lavender), 0);
        headBob = ((s_mcFrame / 4) & 1) ? -2 : 0;
        lv_label_set_text(S.mood, T(S_MASCOT_SLEEP));
        lv_obj_set_style_text_color(S.mood, COL(th.lavender), 0);
    }

    lv_obj_set_style_bg_opa(S.ck_l, cheekOpa, 0);
    lv_obj_set_style_bg_opa(S.ck_r, cheekOpa, 0);

    const uint32_t rgb[8] = {th.sky, th.blue, th.mauve, th.teal, th.green, th.yellow, th.peach, th.teal};
    for (int k = 0; k < 8; ++k) {
        bool lit = drumming && (((s_mcFrame + k) % 3) == 0);
        lv_obj_set_style_bg_color(S.keys[k], COL(lit ? rgb[k] : th.surface2), 0);
    }
    lv_obj_set_style_bg_color(S.kbGlow, COL(drumming ? rgb[s_mcFrame % 7] : th.surface1), 0);
    lv_obj_set_style_bg_opa(S.kbGlow, drumming ? LV_OPA_80 : LV_OPA_40, 0);

    lv_obj_set_pos(S.head, cx - 46, deskY - 54 + headBob);
    lv_obj_set_pos(S.paw_l, cx - 42, pawLY);
    lv_obj_set_pos(S.paw_r, cx + 20, pawRY);
    lv_obj_set_pos(S.fx, cx + 48, deskY - 56 + headBob);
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
