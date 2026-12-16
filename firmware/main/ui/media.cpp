#include "ui_internal.h"

namespace cyd::ui {

namespace {

struct Widgets {
    lv_obj_t *disc, *disc_in, *art_img;
    lv_obj_t *title, *artist, *bar;
    lv_obj_t *pos, *dur, *play_lbl;
    lv_obj_t *mute_btn, *mute_lbl;
    lv_obj_t *overlay, *overlay_ip;
} S;

bool s_mediaValid = false, s_mediaPlaying = false, s_mediaHoldTarget = false;
bool s_audioMuted = false, s_muteHoldTarget = false;
uint16_t s_mediaPosBase = 0, s_mediaDur = 0, s_mediaShownPos = 0;
uint32_t s_mediaSyncMs = 0, s_mediaPlayHoldUntil = 0, s_muteHoldUntil = 0;
bool s_artValid = false;
uint8_t s_artBuf[MEDIA_ART_BYTES]{};

lv_image_dsc_t s_artDsc = {
    .header = {
        .magic = LV_IMAGE_HEADER_MAGIC,
        .cf = LV_COLOR_FORMAT_RGB565,
        .flags = 0,
        .w = MEDIA_ART_SIZE,
        .h = MEDIA_ART_SIZE,
        .stride = MEDIA_ART_SIZE * 2,
        .reserved_2 = 0,
    },
    .data_size = MEDIA_ART_BYTES,
    .data = nullptr,
    .reserved = nullptr,
};

void applyMuteVisual() {
    if (!S.mute_btn || !S.mute_lbl) return;
    const ThemePalette &th = g_ui.th;
    lv_obj_set_style_bg_color(S.mute_btn, s_audioMuted ? lv_color_mix(COL(th.red), COL(th.mantle), 65) : COL(th.mantle), 0);
    lv_obj_set_style_border_color(S.mute_btn, COL(s_audioMuted ? th.red : th.surface0), 0);
    lv_obj_set_style_text_color(S.mute_lbl, COL(s_audioMuted ? th.red : th.text), 0);
}

void onMediaCmd(lv_event_t *e) {
    const char *cmd = (const char *)lv_event_get_user_data(e);
    if (!cmd) return;
    queueBoardCmd(cmd);
    if (strcmp(cmd, "mute") == 0) {
        s_audioMuted = !s_audioMuted;
        s_muteHoldTarget = s_audioMuted;
        s_muteHoldUntil = nonZero(millisNow() + MACRO_SYNC_HOLD_MS);
        applyMuteVisual();
    } else if (strcmp(cmd, "play_pause") == 0 && S.play_lbl && s_mediaValid) {
        s_mediaPlaying = !s_mediaPlaying;
        s_mediaHoldTarget = s_mediaPlaying;
        s_mediaPlayHoldUntil = nonZero(millisNow() + MACRO_SYNC_HOLD_MS);
        s_mediaPosBase = s_mediaShownPos;
        s_mediaSyncMs = millisNow();
        lv_label_set_text(S.play_lbl, s_mediaPlaying ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
        if (S.disc) lv_obj_set_style_bg_opa(S.disc, s_mediaPlaying ? LV_OPA_COVER : LV_OPA_60, 0);
    } else if (strcmp(cmd, "next") == 0 || strcmp(cmd, "prev") == 0) {
        s_mediaPlayHoldUntil = 0;
    }
}

lv_obj_t *mkMediaBtn(lv_obj_t *parent, int w, int h, bool primary, const char *sym, const char *cmd,
                     lv_obj_t **outLbl = nullptr) {
    const ThemePalette &th = g_ui.th;
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, primary ? LV_RADIUS_CIRCLE : 12, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    if (primary) {
        lv_obj_set_style_bg_color(b, COL(th.teal), 0);
        lv_obj_set_style_bg_color(b, COL(th.sky), LV_STATE_PRESSED);
        lv_obj_set_style_border_width(b, 0, 0);
    } else {
        lv_obj_set_style_bg_color(b, COL(th.mantle), 0);
        lv_obj_set_style_border_color(b, COL(th.surface0), 0);
        lv_obj_set_style_border_width(b, 1, 0);
        lv_obj_set_style_bg_color(b, COL(th.surface1), LV_STATE_PRESSED);
    }
    lv_obj_t *l = mkLabel(b, primary ? F20 : F16, primary ? th.crust : th.text, sym);
    lv_obj_center(l);
    if (outLbl) *outLbl = l;
    lv_obj_set_ext_click_area(b, 4);
    lv_obj_add_event_cb(b, onMediaCmd, LV_EVENT_CLICKED, (void *)cmd);
    return b;
}

}  // namespace

void uiMediaSyncArtVis() {
    if (!S.art_img || !S.disc_in) return;
    if (s_artValid && s_artDsc.data) {
        lv_image_set_src(S.art_img, &s_artDsc);
        lv_obj_remove_flag(S.art_img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(S.disc_in, LV_OBJ_FLAG_HIDDEN);
        lv_obj_invalidate(S.art_img);
    } else {
        lv_obj_add_flag(S.art_img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(S.disc_in, LV_OBJ_FLAG_HIDDEN);
    }
}

void uiMediaSetOverlayIp(const char *ipTxt) {
    if (S.overlay_ip) lv_label_set_text(S.overlay_ip, ipTxt);
}

void uiMediaReset() {
    S = Widgets{};
}

void uiMediaBuild(lv_obj_t *tile) {
    const ThemePalette &th = g_ui.th;
    lv_obj_t *top = mkCard(tile, 5, 5, pl(230, 310), pl(172, 96));
    lv_obj_set_style_pad_hor(top, 10, 0);

    S.disc = mkBox(top);
    lv_obj_set_size(S.disc, MEDIA_ART_SIZE, MEDIA_ART_SIZE);
    lv_obj_align(S.disc, pl(LV_ALIGN_TOP_MID, LV_ALIGN_TOP_LEFT), 0, pl(4, -1));
    lv_obj_set_style_radius(S.disc, pl(14, 12), 0);
    lv_obj_set_style_clip_corner(S.disc, true, 0);
    lv_obj_set_style_bg_opa(S.disc, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(S.disc, COL(th.surface0), 0);
    lv_obj_set_style_border_width(S.disc, 1, 0);
    lv_obj_set_style_border_color(S.disc, COL(th.teal), 0);
    lv_obj_set_style_border_opa(S.disc, LV_OPA_40, 0);
    S.disc_in = circle(S.disc, 0, 0, pl(38, 36), th.crust, LV_OPA_80);
    lv_obj_center(S.disc_in);
    lv_obj_center(mkLabel(S.disc_in, pl(F20, F16), th.teal, LV_SYMBOL_AUDIO));
    S.art_img = lv_image_create(S.disc);
    lv_obj_set_size(S.art_img, MEDIA_ART_SIZE, MEDIA_ART_SIZE);
    lv_obj_center(S.art_img);
    lv_obj_add_flag(S.art_img, LV_OBJ_FLAG_HIDDEN);

    S.mute_btn = mkMediaBtn(top, pl(30, 32), 24, false, LV_SYMBOL_MUTE, "mute", &S.mute_lbl);
    lv_obj_set_style_radius(S.mute_btn, 8, 0);
    lv_obj_set_ext_click_area(S.mute_btn, 12);
    lv_obj_align(S.mute_btn, LV_ALIGN_TOP_RIGHT, 0, 0);
    applyMuteVisual();

    const lv_align_t textAt = pl(LV_ALIGN_TOP_MID, LV_ALIGN_TOP_LEFT);
    const lv_text_align_t textAlign = pl(LV_TEXT_ALIGN_CENTER, LV_TEXT_ALIGN_LEFT);
    S.title = mkLabel(top, F16, th.text, T(S_MEDIA_IDLE));
    lv_obj_set_width(S.title, pl(208, 184));
    lv_label_set_long_mode(S.title, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_style_text_align(S.title, textAlign, 0);
    lv_obj_align(S.title, textAt, pl(0, 66), pl(76, 4));
    S.artist = mkLabel(top, F12, th.subtext0, "");
    lv_obj_set_width(S.artist, pl(208, 222));
    lv_label_set_long_mode(S.artist, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(S.artist, textAlign, 0);
    lv_obj_align(S.artist, textAt, pl(0, 66), pl(100, 28));

    S.bar = mkBar(top, pl(208, 206), pl(6, 5), th.teal, th.blue);
    lv_obj_align(S.bar, LV_ALIGN_BOTTOM_MID, 0, pl(-18, -2));
    S.pos = mkLabel(top, F12, th.overlay0, "0:00");
    lv_obj_align(S.pos, LV_ALIGN_BOTTOM_LEFT, 0, 2);
    S.dur = mkLabel(top, F12, th.overlay0, "0:00");
    lv_obj_align(S.dur, LV_ALIGN_BOTTOM_RIGHT, 0, 2);

    lv_obj_t *ctrl = mkCard(tile, 5, pl(183, 107), pl(230, 310), pl(76, 72));
    lv_obj_set_style_pad_hor(ctrl, pl(6, 10), 0);
    lv_obj_set_style_pad_ver(ctrl, 6, 0);
    lv_obj_set_flex_flow(ctrl, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(ctrl, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    const int volW = pl(36, 44), skipW = pl(38, 48), btnH = pl(38, 42), playD = pl(48, 54);
    mkMediaBtn(ctrl, volW, btnH, false, LV_SYMBOL_VOLUME_MID, "vol_down");
    mkMediaBtn(ctrl, skipW, btnH, false, LV_SYMBOL_PREV, "prev");
    mkMediaBtn(ctrl, playD, playD, true, LV_SYMBOL_PLAY, "play_pause", &S.play_lbl);
    mkMediaBtn(ctrl, skipW, btnH, false, LV_SYMBOL_NEXT, "next");
    mkMediaBtn(ctrl, volW, btnH, false, LV_SYMBOL_VOLUME_MAX, "vol_up");

    S.overlay = mkOverlay(tile, th.teal, LV_SYMBOL_AUDIO, T(S_PC_OFFLINE), &S.overlay_ip, T(S_PC_OFFLINE_HINT));
    if (g_ui.pcOnline) {
        lv_obj_add_flag(S.overlay, LV_OBJ_FLAG_HIDDEN);
    } else if (g_ui.offlineUrl[0]) {
        lv_label_set_text(S.overlay_ip, g_ui.offlineUrl);
    }
}

void uiMediaTick() {
    if (!s_mediaValid || !s_mediaPlaying || !S.pos || !S.bar) return;
    uint32_t elapsed = (millisNow() - s_mediaSyncMs) / 1000UL;
    uint32_t cap = s_mediaDur > 0 ? (uint32_t)s_mediaDur : (uint32_t)MAX_MEDIA_SEC;
    uint16_t curPos = (uint16_t)std::min((uint32_t)s_mediaPosBase + elapsed, cap);
    if (curPos != s_mediaShownPos) {
        s_mediaShownPos = curPos;
        char b1[12];
        fmtMmSs(b1, sizeof(b1), curPos);
        lv_label_set_text(S.pos, b1);
        if (s_mediaDur > 0) {
            int pct = std::clamp((int)((uint32_t)curPos * 100UL / s_mediaDur), 0, 100);
            lv_bar_set_value(S.bar, pct, LV_ANIM_OFF);
        }
    }
}

}  // namespace cyd::ui

using namespace cyd::ui;

void uiSetMedia(const MediaData &m, bool pcOnline, bool audioMuted) {
    uint32_t nowMs = millisNow();
    if (!pcOnline) {
        s_audioMuted = false;
        s_muteHoldUntil = 0;
    } else if (s_muteHoldUntil && (int32_t)(s_muteHoldUntil - nowMs) > 0) {
        if (audioMuted == s_muteHoldTarget) s_muteHoldUntil = 0;
        else s_audioMuted = s_muteHoldTarget;
    } else {
        s_muteHoldUntil = 0;
        s_audioMuted = audioMuted;
    }
    bool effectivePlaying = m.valid && m.playing;
    if (!pcOnline || !m.valid) {
        s_mediaValid = false;
        s_mediaPlaying = false;
        s_mediaPlayHoldUntil = 0;
    } else {
        const char *prevTitle = S.title ? lv_label_get_text(S.title) : nullptr;
        if (s_mediaPlayHoldUntil && ((m.dur != s_mediaDur) || (prevTitle && strcmp(prevTitle, m.title) != 0))) {
            s_mediaPlayHoldUntil = 0;
        }
        bool holding = s_mediaPlayHoldUntil && (int32_t)(s_mediaPlayHoldUntil - nowMs) > 0;
        if (holding) {
            if (m.playing == s_mediaHoldTarget) s_mediaPlayHoldUntil = 0;
            else effectivePlaying = s_mediaHoldTarget;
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
    if (!tileBuilt(SCR_MEDIA)) return;
    if (!pcOnline) {
        lv_obj_remove_flag(S.overlay, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_add_flag(S.overlay, LV_OBJ_FLAG_HIDDEN);
    const ThemePalette &th = g_ui.th;

    applyMuteVisual();
    lv_label_set_text(S.play_lbl, s_mediaPlaying ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);

    if (!m.valid) {
        lv_label_set_text(S.title, T(S_MEDIA_IDLE));
        lv_obj_set_style_text_color(S.title, COL(th.subtext0), 0);
        lv_obj_align(S.title, g_ui.portrait ? LV_ALIGN_TOP_MID : LV_ALIGN_TOP_LEFT,
                     g_ui.portrait ? 0 : 66, g_ui.portrait ? 86 : 18);
        lv_label_set_text(S.artist, "");
        lv_label_set_text(S.pos, "--:--");
        lv_label_set_text(S.dur, "--:--");
        lv_bar_set_value(S.bar, 0, LV_ANIM_OFF);
        lv_obj_set_style_bg_opa(S.disc, LV_OPA_50, 0);
        if (s_artValid) {
            s_artValid = false;
            uiMediaSyncArtVis();
        }
        return;
    }

    lv_obj_set_style_bg_opa(S.disc, effectivePlaying ? LV_OPA_COVER : LV_OPA_60, 0);
    lv_obj_set_style_text_color(S.title, COL(th.text), 0);
    lv_obj_align(S.title, g_ui.portrait ? LV_ALIGN_TOP_MID : LV_ALIGN_TOP_LEFT,
                 g_ui.portrait ? 0 : 66, g_ui.portrait ? 76 : 4);
    lv_label_set_text(S.title, m.title);
    lv_label_set_text(S.artist, m.artist[0] ? m.artist : T(effectivePlaying ? S_MEDIA_PLAYING : S_MEDIA_PAUSED));

    char b1[12], b2[12];
    if (m.dur > 0) {
        uint16_t dispPos = std::min(s_mediaShownPos, m.dur);
        fmtMmSs(b1, sizeof(b1), dispPos);
        fmtMmSs(b2, sizeof(b2), m.dur);
        lv_label_set_text(S.pos, b1);
        lv_label_set_text(S.dur, b2);
        int pct = std::clamp((int)((uint32_t)dispPos * 100UL / m.dur), 0, 100);
        lv_bar_set_value(S.bar, pct, LV_ANIM_ON);
    } else {
        if (s_mediaShownPos > 0) fmtMmSs(b1, sizeof(b1), s_mediaShownPos);
        else strlcpy(b1, "", sizeof(b1));
        lv_label_set_text(S.pos, b1);
        lv_label_set_text(S.dur, effectivePlaying ? T(S_MEDIA_STREAM) : "--:--");
        lv_bar_set_value(S.bar, effectivePlaying ? 100 : 0, LV_ANIM_OFF);
    }
}

void uiStageMediaArt(const uint8_t *rgb565, bool valid) {
    if (valid && rgb565) {
        memcpy(s_artBuf, rgb565, MEDIA_ART_BYTES);
        s_artDsc.data = s_artBuf;
        s_artValid = true;
    } else {
        s_artDsc.data = nullptr;
        s_artValid = false;
    }
}

void uiCommitMediaArt() {
    uiMediaSyncArtVis();
}
