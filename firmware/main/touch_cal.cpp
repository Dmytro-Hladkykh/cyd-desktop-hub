#include "touch_cal.h"
#include "config.h"
#include "i18n.h"
#include "storage.h"
#include "theme.h"
#include <cmath>
#include <cstring>
#include <esp_log.h>
#include <lvgl.h>

LV_FONT_DECLARE(lv_font_montserrat_12_ua);
LV_FONT_DECLARE(lv_font_montserrat_14_ua);
LV_FONT_DECLARE(lv_font_montserrat_20_ua);

namespace {

const char *TAG = "touch";
const int TARGETS[4][2] = {{30, 30}, {290, 30}, {30, 210}, {290, 210}};
const int VERIFY_TOLERANCE = 18;
const int MIN_SAMPLES = 6;
const int MAX_SAMPLES = 64;
const int MIN_PRESSURE_Z = 400;
const uint32_t FIRST_BOOT_TIMEOUT_MS = 60000;
const uint32_t RETRY_DELAY_MS = 1500;
const uint32_t DONE_DELAY_MS = 1200;

ThemePalette s_th;
TouchRawFn s_readRaw = nullptr;
TouchCal s_cal = {};
bool s_valid = false;

volatile bool s_active = false;
bool s_firstBoot = false;
bool s_pressed = false;
int s_step = 0;
int s_samples = 0;
long s_sumX = 0;
long s_sumY = 0;
int s_raw[4][2];
float s_candK[6];
uint32_t s_startedMs = 0;
uint32_t s_doneAtMs = 0;
uint32_t s_retryUntilMs = 0;

lv_obj_t *s_root = nullptr;
lv_obj_t *s_target = nullptr;
lv_obj_t *s_hint = nullptr;

bool touchCalSolve(const int raw[3][2], const int scr[3][2], float out[6]) {
    double x0 = raw[0][0], y0 = raw[0][1], x1 = raw[1][0], y1 = raw[1][1], x2 = raw[2][0], y2 = raw[2][1];
    double det = x0 * (y1 - y2) - y0 * (x1 - x2) + (x1 * y2 - x2 * y1);
    if (std::fabs(det) < 1000.0) return false;
    for (int axis = 0; axis < 2; ++axis) {
        double s0 = scr[0][axis], s1 = scr[1][axis], s2 = scr[2][axis];
        double a = (s0 * (y1 - y2) - y0 * (s1 - s2) + (s1 * y2 - s2 * y1)) / det;
        double b = (x0 * (s1 - s2) - s0 * (x1 - x2) + (x1 * s2 - x2 * s1)) / det;
        double c = (x0 * (y1 * s2 - y2 * s1) - y0 * (x1 * s2 - x2 * s1) + s0 * (x1 * y2 - x2 * y1)) / det;
        out[axis * 3 + 0] = (float)a;
        out[axis * 3 + 1] = (float)b;
        out[axis * 3 + 2] = (float)c;
    }
    return true;
}

void applyCal(const float k[6], int rx, int ry, int &x, int &y) {
    x = (int)std::lroundf(k[0] * rx + k[1] * ry + k[2]);
    y = (int)std::lroundf(k[3] * rx + k[4] * ry + k[5]);
}

lv_obj_t *bar(lv_obj_t *parent, int w, int h) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(s_th.text), 0);
    lv_obj_center(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

void setTargetColor(uint32_t color) {
    lv_obj_set_style_border_color(s_target, lv_color_hex(color), 0);
    uint32_t cnt = lv_obj_get_child_count(s_target);
    for (uint32_t i = 0; i < cnt; ++i) {
        lv_obj_set_style_bg_color(lv_obj_get_child(s_target, (int32_t)i), lv_color_hex(color), 0);
    }
}

void showStep() {
    int i = s_step < 4 ? s_step : 3;
    lv_obj_set_pos(s_target, TARGETS[i][0] - 18, TARGETS[i][1] - 18);
    lv_obj_remove_flag(s_target, LV_OBJ_FLAG_HIDDEN);
    setTargetColor(s_th.mauve);
    lv_label_set_text_fmt(s_hint, T(S_CAL_HINT_FMT), s_step + 1);
    lv_obj_set_style_text_color(s_hint, lv_color_hex(s_th.subtext0), 0);
}

void buildUi() {
    s_root = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_root);
    lv_obj_set_size(s_root, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(s_root, lv_color_hex(s_th.crust), 0);
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);
    lv_obj_remove_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_root, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *title = lv_label_create(s_root);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_20_ua, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(s_th.text), 0);
    lv_label_set_text(title, T(S_CAL_TITLE));
    lv_obj_set_width(title, SCREEN_W);
    lv_obj_set_y(title, 84);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);

    s_hint = lv_label_create(s_root);
    lv_obj_set_style_text_font(s_hint, &lv_font_montserrat_14_ua, 0);
    lv_obj_set_width(s_hint, SCREEN_W - 40);
    lv_obj_set_pos(s_hint, 20, 114);
    lv_obj_set_style_text_align(s_hint, LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_t *foot = lv_label_create(s_root);
    lv_obj_set_style_text_font(foot, &lv_font_montserrat_12_ua, 0);
    lv_obj_set_style_text_color(foot, lv_color_hex(s_th.overlay0), 0);
    lv_label_set_text(foot, T(S_CAL_FOOTER));
    lv_obj_set_width(foot, 210);
    lv_label_set_long_mode(foot, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(foot, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(foot, LV_ALIGN_BOTTOM_MID, 0, -8);

    s_target = lv_obj_create(s_root);
    lv_obj_remove_style_all(s_target);
    lv_obj_set_size(s_target, 36, 36);
    lv_obj_set_style_radius(s_target, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(s_target, 2, 0);
    lv_obj_remove_flag(s_target, LV_OBJ_FLAG_CLICKABLE);
    bar(s_target, 2, 36);
    bar(s_target, 36, 2);
    lv_obj_t *dot = bar(s_target, 6, 6);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
}

void finish(bool saved) {
    if (s_root) lv_obj_delete(s_root);
    s_root = s_target = s_hint = nullptr;
    s_active = false;
    ESP_LOGI(TAG, "calibration %s", saved ? "saved" : "skipped");
}

void restart() {
    s_step = 0;
    lv_label_set_text(s_hint, T(S_CAL_RETRY));
    lv_obj_set_style_text_color(s_hint, lv_color_hex(s_th.red), 0);
    lv_obj_add_flag(s_target, LV_OBJ_FLAG_HIDDEN);
    s_retryUntilMs = millisNow() + RETRY_DELAY_MS;
    if (s_retryUntilMs == 0) s_retryUntilMs = 1;
}

void accept(int rx, int ry) {
    s_raw[s_step][0] = rx;
    s_raw[s_step][1] = ry;
    ESP_LOGI(TAG, "point %d raw %d,%d", s_step + 1, rx, ry);
    if (++s_step < 3) {
        showStep();
        return;
    }
    if (s_step == 3) {
        if (!touchCalSolve((const int (*)[2])s_raw, TARGETS, s_candK)) {
            restart();
            return;
        }
        showStep();
        return;
    }
    int x = 0, y = 0;
    applyCal(s_candK, rx, ry, x, y);
    int dx = x - TARGETS[3][0];
    int dy = y - TARGETS[3][1];
    if (std::abs(dx) > VERIFY_TOLERANCE || std::abs(dy) > VERIFY_TOLERANCE ||
        dx * dx + dy * dy > VERIFY_TOLERANCE * VERIFY_TOLERANCE) {
        ESP_LOGW(TAG, "verify miss %d px", (int)std::sqrt((double)(dx * dx + dy * dy)));
        restart();
        return;
    }
    memcpy(s_cal.k, s_candK, sizeof(s_cal.k));
    s_cal.magic = TOUCH_CAL_MAGIC;
    storageSaveTouchCal(s_cal);
    s_valid = true;
    lv_obj_add_flag(s_target, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s_hint, T(S_CAL_DONE));
    lv_obj_set_style_text_color(s_hint, lv_color_hex(s_th.green), 0);
    s_doneAtMs = millisNow() + DONE_DELAY_MS;
    if (s_doneAtMs == 0) s_doneAtMs = 1;
}

}  // namespace

void touchCalInit(TouchRawFn readRaw) {
    s_readRaw = readRaw;
    s_valid = storageLoadTouchCal(s_cal);
    for (int i = 0; s_valid && i < 6; ++i) {
        if (!std::isfinite(s_cal.k[i])) s_valid = false;
    }
}

bool touchCalNeeded() { return !s_valid; }
bool touchCalActive() { return s_active; }

bool touchCalMap(int rx, int ry, int &x, int &y) {
    if (!s_valid) return false;
    applyCal(s_cal.k, rx, ry, x, y);
    if (x < 0) x = 0;
    if (x >= SCREEN_W) x = SCREEN_W - 1;
    if (y < 0) y = 0;
    if (y >= SCREEN_H) y = SCREEN_H - 1;
    return true;
}

void touchCalStart(bool firstBoot) {
    if (s_active) return;
    stateLock();
    s_th = themeResolve(g_state.settings.theme, g_state.settings.customColors);
    stateUnlock();
    s_active = true;
    s_firstBoot = firstBoot;
    s_step = 0;
    s_pressed = false;
    s_doneAtMs = s_retryUntilMs = 0;
    s_startedMs = millisNow();
    buildUi();
    showStep();
}

void touchCalTick() {
    if (!s_active) return;
    uint32_t now = millisNow();
    if (s_doneAtMs) {
        if ((int32_t)(now - s_doneAtMs) >= 0) finish(true);
        return;
    }
    if (s_retryUntilMs) {
        if ((int32_t)(now - s_retryUntilMs) < 0) return;
        s_retryUntilMs = 0;
        showStep();
    }
    if (s_firstBoot && s_step == 0 && !s_pressed && now - s_startedMs > FIRST_BOOT_TIMEOUT_MS) {
        finish(false);
        return;
    }
    int rx = 0, ry = 0, rz = 0;
    if (s_readRaw) s_readRaw(rx, ry, rz);
    if (rz >= MIN_PRESSURE_Z) {
        if (!s_pressed) {
            s_pressed = true;
            s_samples = 0;
            s_sumX = s_sumY = 0;
            setTargetColor(s_th.green);
        } else if (s_samples < MAX_SAMPLES) {
            s_sumX += rx;
            s_sumY += ry;
            ++s_samples;
        }
    } else if (s_pressed) {
        s_pressed = false;
        setTargetColor(s_th.mauve);
        if (s_samples >= MIN_SAMPLES) accept(s_sumX / s_samples, s_sumY / s_samples);
    }
}
