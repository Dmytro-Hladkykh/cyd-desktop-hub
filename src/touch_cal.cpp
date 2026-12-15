#include "touch_cal.h"
#include "config.h"
#include "i18n.h"
#include "theme.h"
#include <Preferences.h>
#include <lvgl.h>

LV_FONT_DECLARE(lv_font_montserrat_12_ua);
LV_FONT_DECLARE(lv_font_montserrat_14_ua);
LV_FONT_DECLARE(lv_font_montserrat_20_ua);

struct StoredCal {
    float k[6];
    uint32_t magic;
};

static const uint32_t CAL_MAGIC = 0x43414C31;
static const int TARGETS[4][2] = {{30, 30}, {290, 30}, {30, 210}, {290, 210}};
static const int VERIFY_TOLERANCE = 18;
static const int MIN_SAMPLES = 6;
static const int MAX_SAMPLES = 64;
static const int MIN_PRESSURE_Z = 400;
static const uint32_t FIRST_BOOT_TIMEOUT_MS = 60000;
static const uint32_t RETRY_DELAY_MS = 1500;
static const uint32_t DONE_DELAY_MS = 1200;

static ThemePalette s_th;

static TouchRawFn s_readRaw = nullptr;
static StoredCal s_cal;
static bool s_valid = false;

static volatile bool s_active = false;
static bool s_firstBoot = false, s_pressed = false;
static int s_step = 0, s_samples = 0;
static long s_sumX = 0, s_sumY = 0;
static int s_raw[4][2];
static float s_candK[6];
static uint32_t s_startedMs = 0, s_doneAtMs = 0, s_retryUntilMs = 0;

static lv_obj_t *s_root, *s_target, *s_hint;

static bool touchCalSolve(const int raw[3][2], const int scr[3][2], float out[6]) {
    double x0 = raw[0][0], y0 = raw[0][1], x1 = raw[1][0], y1 = raw[1][1], x2 = raw[2][0], y2 = raw[2][1];
    double det = x0 * (y1 - y2) - y0 * (x1 - x2) + (x1 * y2 - x2 * y1);
    if (fabs(det) < 1000.0) return false;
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

static void applyCal(const float k[6], int rx, int ry, int &x, int &y) {
    x = (int)lroundf(k[0] * rx + k[1] * ry + k[2]);
    y = (int)lroundf(k[3] * rx + k[4] * ry + k[5]);
}

void touchCalInit(TouchRawFn readRaw) {
    s_readRaw = readRaw;
    Preferences p;
    if (p.begin(NVS_NAMESPACE, true)) {
        if (p.getBytesLength("tcal") == sizeof(s_cal)) p.getBytes("tcal", &s_cal, sizeof(s_cal));
        p.end();
    }
    s_valid = s_cal.magic == CAL_MAGIC;
    for (int i = 0; s_valid && i < 6; ++i) {
        if (!isfinite(s_cal.k[i])) s_valid = false;
    }
}

bool touchCalNeeded() { return !s_valid; }
bool touchCalActive() { return s_active; }

bool touchCalMap(int rx, int ry, int &x, int &y) {
    if (!s_valid) return false;
    applyCal(s_cal.k, rx, ry, x, y);
    x = constrain(x, 0, SCREEN_W - 1);
    y = constrain(y, 0, SCREEN_H - 1);
    return true;
}

static lv_obj_t *bar(lv_obj_t *parent, int w, int h) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(s_th.text), 0);
    lv_obj_center(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static void setTargetColor(uint32_t color) {
    lv_obj_set_style_border_color(s_target, lv_color_hex(color), 0);
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(s_target); ++i)
        lv_obj_set_style_bg_color(lv_obj_get_child(s_target, i), lv_color_hex(color), 0);
}

static void showStep() {
    int i = s_step < 4 ? s_step : 3;
    lv_obj_set_pos(s_target, TARGETS[i][0] - 18, TARGETS[i][1] - 18);
    lv_obj_clear_flag(s_target, LV_OBJ_FLAG_HIDDEN);
    setTargetColor(s_th.mauve);
    lv_label_set_text_fmt(s_hint, T(S_CAL_HINT_FMT), s_step + 1);
    lv_obj_set_style_text_color(s_hint, lv_color_hex(s_th.subtext0), 0);
}

static void buildUi() {
    s_root = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_root);
    lv_obj_set_size(s_root, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(s_root, lv_color_hex(s_th.crust), 0);
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);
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
    lv_obj_clear_flag(s_target, LV_OBJ_FLAG_CLICKABLE);
    bar(s_target, 2, 36);
    bar(s_target, 36, 2);
    lv_obj_t *dot = bar(s_target, 6, 6);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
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
    s_startedMs = millis();
    buildUi();
    showStep();
}

static void finish(bool saved) {
    if (s_root) lv_obj_del(s_root);
    s_root = s_target = s_hint = nullptr;
    s_active = false;
    Serial.printf("[touch] calibration %s\n", saved ? "saved" : "skipped");
}

static void restart() {
    s_step = 0;
    lv_label_set_text(s_hint, T(S_CAL_RETRY));
    lv_obj_set_style_text_color(s_hint, lv_color_hex(s_th.red), 0);
    lv_obj_add_flag(s_target, LV_OBJ_FLAG_HIDDEN);
    s_retryUntilMs = millis() + RETRY_DELAY_MS;
    if (s_retryUntilMs == 0) s_retryUntilMs = 1;
}

static void accept(int rx, int ry) {
    s_raw[s_step][0] = rx;
    s_raw[s_step][1] = ry;
    Serial.printf("[touch] point %d raw %d,%d\n", s_step + 1, rx, ry);
    if (++s_step < 3) {
        showStep();
        return;
    }
    if (s_step == 3) {
        if (!touchCalSolve((const int(*)[2])s_raw, TARGETS, s_candK)) {
            restart();
            return;
        }
        showStep();
        return;
    }
    int x, y;
    applyCal(s_candK, rx, ry, x, y);
    int dx = x - TARGETS[3][0], dy = y - TARGETS[3][1];
    if (dx * dx + dy * dy > VERIFY_TOLERANCE * VERIFY_TOLERANCE) {
        Serial.printf("[touch] verify miss %d px\n", (int)sqrtf(dx * dx + dy * dy));
        restart();
        return;
    }
    memcpy(s_cal.k, s_candK, sizeof(s_cal.k));
    s_cal.magic = CAL_MAGIC;
    Preferences p;
    if (p.begin(NVS_NAMESPACE, false)) {
        p.putBytes("tcal", &s_cal, sizeof(s_cal));
        p.end();
    }
    s_valid = true;
    lv_obj_add_flag(s_target, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s_hint, T(S_CAL_DONE));
    lv_obj_set_style_text_color(s_hint, lv_color_hex(s_th.green), 0);
    s_doneAtMs = millis() + DONE_DELAY_MS;
    if (s_doneAtMs == 0) s_doneAtMs = 1;
}

void touchCalTick() {
    if (!s_active) return;
    uint32_t now = millis();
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
            // Skip the noisy first settling sample on initial contact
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
