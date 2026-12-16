#include "ui_internal.h"
#include "macro_icons.h"
#include "net_portal.h"

namespace cyd::ui {

namespace {

struct Widgets {
    lv_obj_t *btns[MACRO_COUNT], *icoBg[MACRO_COUNT], *img[MACRO_COUNT];
    lv_obj_t *togDot[MACRO_COUNT], *togKnob[MACRO_COUNT];
    lv_obj_t *overlay, *overlay_ip;
} S;

MacroSlot s_macrosCache[MACRO_COUNT]{};
const uint8_t *s_macroIconPtrs[MACRO_COUNT]{};
uint8_t s_macroIconMask = 0;
uint8_t s_macroActiveMask = 0;
lv_image_dsc_t s_macroIconDsc[MACRO_COUNT]{};

uint32_t macroAccent(uint8_t c) {
    const ThemePalette &th = g_ui.th;
    const uint32_t pal[MACRO_COLOR_COUNT] = {th.blue, th.mauve, th.red, th.green, th.peach, th.teal};
    return pal[c < MACRO_COLOR_COUNT ? c : 0];
}

void applyMacroVisual(int i) {
    if (i < 0 || i >= MACRO_COUNT || !S.btns[i]) return;
    const ThemePalette &th = g_ui.th;
    const MacroSlot &m = s_macrosCache[i];
    const MacroPresetIcon &pi = MACRO_PRESET_ICONS[m.icon < MACRO_ICON_COUNT ? m.icon : 0];
    uint32_t col = pi.brand ? pi.brand : macroAccent(m.color);
    bool active = m.toggle && ((s_macroActiveMask & (1U << i)) != 0);
    bool custom = ((s_macroIconMask & (1U << i)) != 0) && (s_macroIconPtrs[i] != nullptr);

    lv_image_dsc_t &d = s_macroIconDsc[i];
    d.header.magic = LV_IMAGE_HEADER_MAGIC;
    d.header.flags = 0;
    d.header.reserved_2 = 0;
    d.reserved = nullptr;
    if (custom) {
        d.header.cf = LV_COLOR_FORMAT_RGB565;
        d.header.w = d.header.h = MACRO_ICON_SIZE;
        d.header.stride = MACRO_ICON_SIZE * 2;
        d.data_size = MACRO_ICON_BYTES;
        d.data = s_macroIconPtrs[i];
        lv_obj_set_style_image_recolor_opa(S.img[i], LV_OPA_TRANSP, 0);
    } else {
        d.header.cf = LV_COLOR_FORMAT_A8;
        d.header.w = d.header.h = MACRO_PRESET_SIZE;
        d.header.stride = MACRO_PRESET_SIZE;
        d.data_size = MACRO_PRESET_SIZE * MACRO_PRESET_SIZE;
        d.data = (active && pi.imgOn) ? pi.imgOn : pi.img;
        uint32_t ink = active ? (pi.brand ? 0xFFFFFF : th.base) : (pi.brand ? 0xFFFFFF : col);
        lv_obj_set_style_image_recolor(S.img[i], COL(ink), 0);
        lv_obj_set_style_image_recolor_opa(S.img[i], LV_OPA_COVER, 0);
    }
    lv_obj_set_size(S.img[i], d.header.w, d.header.h);
    lv_image_set_src(S.img[i], &d);
    lv_obj_center(S.img[i]);
    lv_obj_invalidate(S.img[i]);

    bool chip = !active && !custom;
    lv_obj_set_style_bg_color(S.icoBg[i], COL(col), 0);
    lv_obj_set_style_bg_opa(S.icoBg[i], chip ? (pi.brand ? LV_OPA_COVER : LV_OPA_20) : LV_OPA_TRANSP, 0);

    lv_obj_set_style_opa(S.btns[i], m.action[0] ? LV_OPA_COVER : LV_OPA_40, 0);
    lv_obj_set_style_bg_color(S.btns[i], COL(active ? col : th.base), 0);
    lv_obj_set_style_border_opa(S.btns[i], active ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(
        S.btns[i], active ? lv_color_mix(COL(th.base), COL(col), 40) : COL(th.surface0), LV_STATE_PRESSED);

    if (S.togDot[i]) {
        lv_obj_update_flag(S.togDot[i], LV_OBJ_FLAG_HIDDEN, !m.toggle);
        if (m.toggle) {
            uint32_t tc = active ? th.crust : col;
            lv_obj_set_style_border_color(S.togDot[i], COL(tc), 0);
            lv_obj_set_style_bg_color(S.togDot[i], COL(tc), 0);
            lv_obj_set_style_bg_opa(S.togDot[i], LV_OPA_30, 0);
            if (S.togKnob[i]) {
                lv_obj_set_style_bg_color(S.togKnob[i], COL(tc), 0);
                lv_obj_align(S.togKnob[i], active ? LV_ALIGN_RIGHT_MID : LV_ALIGN_LEFT_MID, active ? -1 : 1, 0);
            }
        }
    }
}

void onMacroClick(lv_event_t *e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= MACRO_COUNT) return;
    char cmd[16];
    snprintf(cmd, sizeof(cmd), "macro:%d", idx);
    uint8_t newMask = s_macroActiveMask;
    stateLock();
    pushPendingCmd(cmd);
    if (g_state.settings.macros[idx].toggle) {
        g_state.macroActiveMask ^= (uint8_t)(1U << idx);
        g_state.macroHoldUntil[idx] = nonZero(millisNow() + MACRO_SYNC_HOLD_MS);
        newMask = g_state.macroActiveMask;
    }
    stateUnlock();
    webNotifyCmd();
    if (newMask != s_macroActiveMask) {
        s_macroActiveMask = newMask;
        applyMacroVisual(idx);
    }
}

}  // namespace

void uiDeckSetOverlay(bool offline, const char *ipTxt) {
    if (S.overlay_ip && ipTxt && ipTxt[0]) lv_label_set_text(S.overlay_ip, ipTxt);
    if (!S.overlay) return;
    if (offline) lv_obj_remove_flag(S.overlay, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(S.overlay, LV_OBJ_FLAG_HIDDEN);
}

void uiDeckReset() {
    S = Widgets{};
}

void uiDeckBuild(lv_obj_t *tile) {
    const ThemePalette &th = g_ui.th;
    int cols = g_ui.portrait ? 2 : 3;
    int cw = g_ui.portrait ? 112 : 98;
    int ch = g_ui.portrait ? 80 : 84;
    int gapX = g_ui.portrait ? 6 : 7;
    int gapY = 6;
    int ox = (g_ui.scrW - (cols * cw + (cols - 1) * gapX)) / 2;
    int oy = g_ui.portrait ? 6 : 5;

    for (int i = 0; i < MACRO_COUNT; ++i) {
        int col = i % cols, row = i / cols;
        lv_obj_t *c = mkCard(tile, ox + col * (cw + gapX), oy + row * (ch + gapY), cw, ch);
        lv_obj_set_style_pad_all(c, 6, 0);
        onTap(c, onMacroClick, (void *)(intptr_t)i);

        lv_obj_t *ib = mkBox(c);
        lv_obj_set_size(ib, 40, 40);
        lv_obj_set_style_radius(ib, 10, 0);
        lv_obj_set_style_clip_corner(ib, true, 0);
        lv_obj_set_style_bg_opa(ib, LV_OPA_20, 0);
        lv_obj_center(ib);

        lv_obj_t *im = lv_image_create(ib);
        lv_obj_remove_flag(im, LV_OBJ_FLAG_CLICKABLE);

        lv_obj_t *tp = mkBox(c);
        lv_obj_set_size(tp, 12, 7);
        lv_obj_set_style_radius(tp, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(tp, 1, 0);
        lv_obj_align(tp, LV_ALIGN_TOP_RIGHT, 0, 0);
        lv_obj_add_flag(tp, LV_OBJ_FLAG_HIDDEN);
        lv_obj_t *tk = circle(tp, 0, 0, 3, th.text);
        lv_obj_align(tk, LV_ALIGN_LEFT_MID, 1, 0);

        S.btns[i] = c;
        S.icoBg[i] = ib;
        S.img[i] = im;
        S.togDot[i] = tp;
        S.togKnob[i] = tk;
    }
    S.overlay = mkOverlay(tile, th.yellow, LV_SYMBOL_KEYBOARD, T(S_PC_OFFLINE), &S.overlay_ip, T(S_PC_OFFLINE_HINT));
    uiDeckSetOverlay(!g_ui.pcOnline, g_ui.offlineUrl);
}

void uiDeckApplyAll() {
    for (int i = 0; i < MACRO_COUNT; ++i) applyMacroVisual(i);
}

}  // namespace cyd::ui

using namespace cyd::ui;

void uiSetDeckConfig(const MacroSlot macros[MACRO_COUNT]) {
    memcpy(s_macrosCache, macros, sizeof(s_macrosCache));
    if (tileBuilt(SCR_DECK)) uiDeckApplyAll();
}

void uiSetMacroIcons(uint8_t *const icons[MACRO_COUNT], uint8_t mask) {
    s_macroIconMask = mask;
    for (int i = 0; i < MACRO_COUNT; ++i) {
        s_macroIconPtrs[i] = (mask & (1U << i)) ? icons[i] : nullptr;
    }
    if (tileBuilt(SCR_DECK)) uiDeckApplyAll();
}

void uiSetMacroState(uint8_t activeMask) {
    s_macroActiveMask = activeMask;
    if (tileBuilt(SCR_DECK)) uiDeckApplyAll();
}
