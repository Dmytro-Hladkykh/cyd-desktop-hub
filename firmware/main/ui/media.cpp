#include "ui_internal.h"

namespace cyd::ui {

namespace {

lv_obj_t *m_disc = nullptr, *m_disc_in = nullptr, *m_art_img = nullptr;
lv_obj_t *m_title = nullptr, *m_artist = nullptr, *m_bar = nullptr;
lv_obj_t *m_pos = nullptr, *m_dur = nullptr, *m_play_lbl = nullptr;
lv_obj_t *m_overlay = nullptr, *m_overlay_ip = nullptr;

bool s_mediaValid = false, s_mediaPlaying = false, s_mediaHoldTarget = false;
uint16_t s_mediaPosBase = 0, s_mediaDur = 0, s_mediaShownPos = 0;
uint32_t s_mediaSyncMs = 0, s_mediaPlayHoldUntil = 0;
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

void onMediaCmd(lv_event_t *e) {
    const char *cmd = (const char *)lv_event_get_user_data(e);
    if (!cmd) return;
    queueBoardCmd(cmd);
    if (strcmp(cmd, "play_pause") == 0 && m_play_lbl && s_mediaValid) {
        s_mediaPlaying = !s_mediaPlaying;
        s_mediaHoldTarget = s_mediaPlaying;
        uint32_t hold = millisNow() + MACRO_SYNC_HOLD_MS;
        s_mediaPlayHoldUntil = hold ? hold : 1;
        s_mediaPosBase = s_mediaShownPos;
        s_mediaSyncMs = millisNow();
        lv_label_set_text(m_play_lbl, s_mediaPlaying ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
        if (m_disc) lv_obj_set_style_bg_opa(m_disc, s_mediaPlaying ? LV_OPA_COVER : LV_OPA_60, 0);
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
    lv_obj_add_event_cb(b, onMediaCmd, LV_EVENT_CLICKED, (void *)cmd);
    return b;
}

}  // namespace

void uiMediaSyncArtVis() {
    if (!m_art_img || !m_disc_in) return;
    if (s_artValid && s_artDsc.data) {
        lv_image_set_src(m_art_img, &s_artDsc);
        lv_obj_remove_flag(m_art_img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(m_disc_in, LV_OBJ_FLAG_HIDDEN);
        lv_obj_invalidate(m_art_img);
    } else {
        lv_obj_add_flag(m_art_img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(m_disc_in, LV_OBJ_FLAG_HIDDEN);
    }
}

void uiMediaSetOverlayIp(const char *ipTxt) {
    if (m_overlay_ip) lv_label_set_text(m_overlay_ip, ipTxt);
}

void uiMediaReset() {
    m_disc = m_disc_in = m_art_img = m_title = m_artist = m_bar = m_pos = m_dur = m_play_lbl = nullptr;
    m_overlay = m_overlay_ip = nullptr;
}

void uiMediaBuild(lv_obj_t *tile) {
    const ThemePalette &th = g_ui.th;
    if (g_ui.portrait) {
        lv_obj_t *top = mkCard(tile, 5, 5, 230, 172);
        lv_obj_set_style_pad_hor(top, 10, 0);
        lv_obj_set_style_pad_ver(top, 8, 0);

        m_disc = mkBox(top);
        lv_obj_set_size(m_disc, 60, 60);
        lv_obj_align(m_disc, LV_ALIGN_TOP_MID, 0, 4);
        lv_obj_set_style_radius(m_disc, 14, 0);
        lv_obj_set_style_clip_corner(m_disc, true, 0);
        lv_obj_set_style_bg_opa(m_disc, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(m_disc, COL(th.surface0), 0);
        lv_obj_set_style_border_width(m_disc, 1, 0);
        lv_obj_set_style_border_color(m_disc, COL(th.teal), 0);
        lv_obj_set_style_border_opa(m_disc, LV_OPA_40, 0);
        m_disc_in = mkBox(m_disc);
        lv_obj_set_size(m_disc_in, 40, 40);
        lv_obj_center(m_disc_in);
        lv_obj_set_style_radius(m_disc_in, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(m_disc_in, COL(th.crust), 0);
        lv_obj_set_style_bg_opa(m_disc_in, LV_OPA_80, 0);
        lv_obj_t *note = mkLabel(m_disc_in, F20, th.teal, LV_SYMBOL_AUDIO);
        lv_obj_center(note);
        m_art_img = lv_image_create(m_disc);
        lv_obj_set_size(m_art_img, MEDIA_ART_SIZE, MEDIA_ART_SIZE);
        lv_obj_center(m_art_img);
        lv_obj_add_flag(m_art_img, LV_OBJ_FLAG_HIDDEN);

        lv_obj_t *muteBtn = mkMediaBtn(top, 30, 24, false, LV_SYMBOL_MUTE, "mute");
        lv_obj_set_style_radius(muteBtn, 8, 0);
        lv_obj_set_ext_click_area(muteBtn, 12);
        lv_obj_align(muteBtn, LV_ALIGN_TOP_RIGHT, 0, 0);

        m_title = mkLabel(top, F16, th.text, T(S_MEDIA_IDLE));
        lv_obj_set_width(m_title, 208);
        lv_label_set_long_mode(m_title, LV_LABEL_LONG_SCROLL_CIRCULAR);
        lv_obj_set_style_text_align(m_title, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(m_title, LV_ALIGN_TOP_MID, 0, 76);

        m_artist = mkLabel(top, F12, th.subtext0, "");
        lv_obj_set_width(m_artist, 208);
        lv_label_set_long_mode(m_artist, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(m_artist, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(m_artist, LV_ALIGN_TOP_MID, 0, 100);

        m_bar = mkBar(top, 208, 6, th.teal, th.blue);
        lv_obj_align(m_bar, LV_ALIGN_BOTTOM_MID, 0, -18);
        m_pos = mkLabel(top, F12, th.overlay0, "0:00");
        lv_obj_align(m_pos, LV_ALIGN_BOTTOM_LEFT, 0, 2);
        m_dur = mkLabel(top, F12, th.overlay0, "0:00");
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
        lv_obj_set_style_bg_color(m_disc, COL(th.surface0), 0);
        lv_obj_set_style_border_width(m_disc, 1, 0);
        lv_obj_set_style_border_color(m_disc, COL(th.teal), 0);
        lv_obj_set_style_border_opa(m_disc, LV_OPA_40, 0);
        m_disc_in = mkBox(m_disc);
        lv_obj_set_size(m_disc_in, 36, 36);
        lv_obj_center(m_disc_in);
        lv_obj_set_style_radius(m_disc_in, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(m_disc_in, COL(th.crust), 0);
        lv_obj_set_style_bg_opa(m_disc_in, LV_OPA_80, 0);
        lv_obj_t *note = mkLabel(m_disc_in, F16, th.teal, LV_SYMBOL_AUDIO);
        lv_obj_center(note);
        m_art_img = lv_image_create(m_disc);
        lv_obj_set_size(m_art_img, MEDIA_ART_SIZE, MEDIA_ART_SIZE);
        lv_obj_center(m_art_img);
        lv_obj_add_flag(m_art_img, LV_OBJ_FLAG_HIDDEN);

        m_title = mkLabel(top, F16, th.text, T(S_MEDIA_IDLE));
        lv_obj_set_width(m_title, 184);
        lv_label_set_long_mode(m_title, LV_LABEL_LONG_SCROLL_CIRCULAR);
        lv_obj_align(m_title, LV_ALIGN_TOP_LEFT, 66, 4);

        m_artist = mkLabel(top, F12, th.subtext0, "");
        lv_obj_set_width(m_artist, 222);
        lv_label_set_long_mode(m_artist, LV_LABEL_LONG_DOT);
        lv_obj_align(m_artist, LV_ALIGN_TOP_LEFT, 66, 28);

        lv_obj_t *muteBtn = mkMediaBtn(top, 32, 24, false, LV_SYMBOL_MUTE, "mute");
        lv_obj_set_style_radius(muteBtn, 8, 0);
        lv_obj_set_ext_click_area(muteBtn, 12);
        lv_obj_align(muteBtn, LV_ALIGN_TOP_RIGHT, 0, 0);

        m_pos = mkLabel(top, F12, th.overlay0, "0:00");
        lv_obj_align(m_pos, LV_ALIGN_BOTTOM_LEFT, 0, 2);
        m_dur = mkLabel(top, F12, th.overlay0, "0:00");
        lv_obj_align(m_dur, LV_ALIGN_BOTTOM_RIGHT, 0, 2);
        m_bar = mkBar(top, 206, 5, th.teal, th.blue);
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

    m_overlay = mkOverlay(tile, th.teal, LV_SYMBOL_AUDIO, T(S_PC_OFFLINE), &m_overlay_ip, T(S_PC_OFFLINE_HINT));
    if (g_ui.pcOnline) {
        lv_obj_add_flag(m_overlay, LV_OBJ_FLAG_HIDDEN);
    } else if (g_ui.offlineUrl[0]) {
        lv_label_set_text(m_overlay_ip, g_ui.offlineUrl);
    }
}

void uiMediaTick() {
    if (!s_mediaValid || !s_mediaPlaying || !m_pos || !m_bar) return;
    uint32_t elapsed = (millisNow() - s_mediaSyncMs) / 1000UL;
    uint32_t cap = s_mediaDur > 0 ? (uint32_t)s_mediaDur : (uint32_t)MAX_MEDIA_SEC;
    uint16_t curPos = (uint16_t)std::min((uint32_t)s_mediaPosBase + elapsed, cap);
    if (curPos != s_mediaShownPos) {
        s_mediaShownPos = curPos;
        char b1[12];
        fmtMmSs(b1, sizeof(b1), curPos);
        lv_label_set_text(m_pos, b1);
        if (s_mediaDur > 0) {
            int pct = std::clamp((int)((uint32_t)curPos * 100UL / s_mediaDur), 0, 100);
            lv_bar_set_value(m_bar, pct, LV_ANIM_OFF);
        }
    }
}

}  // namespace cyd::ui

using namespace cyd::ui;

void uiSetMedia(const MediaData &m, bool pcOnline) {
    uint32_t nowMs = millisNow();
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
        lv_obj_remove_flag(m_overlay, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_add_flag(m_overlay, LV_OBJ_FLAG_HIDDEN);
    const ThemePalette &th = g_ui.th;

    lv_label_set_text(m_play_lbl, s_mediaPlaying ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);

    if (!m.valid) {
        lv_label_set_text(m_title, T(S_MEDIA_IDLE));
        lv_obj_set_style_text_color(m_title, COL(th.subtext0), 0);
        lv_obj_align(m_title, g_ui.portrait ? LV_ALIGN_TOP_MID : LV_ALIGN_TOP_LEFT,
                     g_ui.portrait ? 0 : 66, g_ui.portrait ? 86 : 18);
        lv_label_set_text(m_artist, "");
        lv_label_set_text(m_pos, "--:--");
        lv_label_set_text(m_dur, "--:--");
        lv_bar_set_value(m_bar, 0, LV_ANIM_OFF);
        lv_obj_set_style_bg_opa(m_disc, LV_OPA_50, 0);
        if (s_artValid) {
            s_artValid = false;
            uiMediaSyncArtVis();
        }
        return;
    }

    lv_obj_set_style_bg_opa(m_disc, effectivePlaying ? LV_OPA_COVER : LV_OPA_60, 0);
    lv_obj_set_style_text_color(m_title, COL(th.text), 0);
    lv_obj_align(m_title, g_ui.portrait ? LV_ALIGN_TOP_MID : LV_ALIGN_TOP_LEFT,
                 g_ui.portrait ? 0 : 66, g_ui.portrait ? 76 : 4);
    lv_label_set_text(m_title, m.title);
    lv_label_set_text(m_artist, m.artist[0] ? m.artist : T(effectivePlaying ? S_MEDIA_PLAYING : S_MEDIA_PAUSED));

    char b1[12], b2[12];
    if (m.dur > 0) {
        uint16_t dispPos = std::min(s_mediaShownPos, m.dur);
        fmtMmSs(b1, sizeof(b1), dispPos);
        fmtMmSs(b2, sizeof(b2), m.dur);
        lv_label_set_text(m_pos, b1);
        lv_label_set_text(m_dur, b2);
        int pct = std::clamp((int)((uint32_t)dispPos * 100UL / m.dur), 0, 100);
        lv_bar_set_value(m_bar, pct, LV_ANIM_ON);
    } else {
        if (s_mediaShownPos > 0) fmtMmSs(b1, sizeof(b1), s_mediaShownPos);
        else strlcpy(b1, "", sizeof(b1));
        lv_label_set_text(m_pos, b1);
        lv_label_set_text(m_dur, effectivePlaying ? T(S_MEDIA_STREAM) : "--:--");
        lv_bar_set_value(m_bar, effectivePlaying ? 100 : 0, LV_ANIM_OFF);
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
