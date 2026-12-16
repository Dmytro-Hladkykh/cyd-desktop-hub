#include "display.h"
#include "storage.h"
#include "touch_cal.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <driver/gpio.h>
#include <driver/ledc.h>
#include <driver/spi_master.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_heap_caps.h>
#include <esp_lcd_ili9341.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/portmacro.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <sdkconfig.h>

namespace {

const char *TAG = "display";

const ledc_channel_t BL_CH = LEDC_CHANNEL_0;
const ledc_channel_t LED_R_CH = LEDC_CHANNEL_1;
const uint32_t LED_R_OFF_DUTY = 255;
const uint32_t LED_R_DIM_DUTY = 245;

const int TOUCH_Z_PRESS = 180;
const int TOUCH_Z_HOLD = 90;
const int TOUCH_Z_POS = 140;
const int TOUCH_RELEASE_MISSES = 3;

const struct {
    bool swap;
    bool mx;
    bool my;
    uint16_t w;
    uint16_t h;
} PANEL_ROT[ROTATION_COUNT] = {
    {true,  false, false, SCREEN_W, SCREEN_H},
    {false, false, true,  SCREEN_H, SCREEN_W},
    {true,  true,  true,  SCREEN_W, SCREEN_H},
    {false, true,  false, SCREEN_H, SCREEN_W},
};

// Power, VCOM and gamma for the CYD panel (TFT_eSPI ILI9341_2_DRIVER, used up to v2).
// The esp_lcd_ili9341 defaults set a higher VCOM and wash the picture out.
const uint8_t LCD_CF[] = {0x00, 0xC1, 0x30};
const uint8_t LCD_ED[] = {0x64, 0x03, 0x12, 0x81};
const uint8_t LCD_E8[] = {0x85, 0x00, 0x78};
const uint8_t LCD_CB[] = {0x39, 0x2C, 0x00, 0x34, 0x02};
const uint8_t LCD_F7[] = {0x20};
const uint8_t LCD_EA[] = {0x00, 0x00};
const uint8_t LCD_C0[] = {0x10};
const uint8_t LCD_C1[] = {0x00};
const uint8_t LCD_C5[] = {0x30, 0x30};
const uint8_t LCD_C7[] = {0xB7};
const uint8_t LCD_B1[] = {0x00, 0x1A};
const uint8_t LCD_B6[] = {0x08, 0x82, 0x27};
const uint8_t LCD_F2[] = {0x00};
const uint8_t LCD_26[] = {0x01};
const uint8_t LCD_E0[] = {0x0F, 0x2A, 0x28, 0x08, 0x0E, 0x08, 0x54, 0xA9, 0x43, 0x0A, 0x0F, 0x00, 0x00, 0x00, 0x00};
const uint8_t LCD_E1[] = {0x00, 0x15, 0x17, 0x07, 0x11, 0x06, 0x2B, 0x56, 0x3C, 0x05, 0x10, 0x0F, 0x3F, 0x3F, 0x0F};
const ili9341_lcd_init_cmd_t LCD_INIT[] = {
    {0xCF, LCD_CF, sizeof(LCD_CF), 0},
    {0xED, LCD_ED, sizeof(LCD_ED), 0},
    {0xE8, LCD_E8, sizeof(LCD_E8), 0},
    {0xCB, LCD_CB, sizeof(LCD_CB), 0},
    {0xF7, LCD_F7, sizeof(LCD_F7), 0},
    {0xEA, LCD_EA, sizeof(LCD_EA), 0},
    {0xC0, LCD_C0, sizeof(LCD_C0), 0},
    {0xC1, LCD_C1, sizeof(LCD_C1), 0},
    {0xC5, LCD_C5, sizeof(LCD_C5), 0},
    {0xC7, LCD_C7, sizeof(LCD_C7), 0},
    {0xB1, LCD_B1, sizeof(LCD_B1), 0},
    {0xB6, LCD_B6, sizeof(LCD_B6), 0},
    {0xF2, LCD_F2, sizeof(LCD_F2), 0},
    {0x26, LCD_26, sizeof(LCD_26), 0},
    {0xE0, LCD_E0, sizeof(LCD_E0), 0},
    {0xE1, LCD_E1, sizeof(LCD_E1), 0},
};

esp_lcd_panel_io_handle_t s_io = nullptr;
esp_lcd_panel_handle_t s_panel = nullptr;
lv_display_t *s_disp = nullptr;
spi_device_handle_t s_touchSpi = nullptr;
SemaphoreHandle_t s_tsMutex = nullptr;
adc_oneshot_unit_handle_t s_adc = nullptr;

std::atomic<uint8_t> s_rot{0};
uint8_t s_curBri = BRIGHTNESS_DEFAULT;
uint8_t s_tgtBri = BRIGHTNESS_DEFAULT;
uint32_t s_lastBlMs = 0;
uint32_t s_lastLdrMs = 0;

portMUX_TYPE s_touchMux = portMUX_INITIALIZER_UNLOCKED;
volatile bool s_tDown = false;
volatile int s_tX = 0;
volatile int s_tY = 0;

bool onLcdColorTransDone(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t *, void *ctx) {
    lv_display_t *disp = static_cast<lv_display_t *>(ctx);
    if (disp) lv_display_flush_ready(disp);
    return false;
}

void flushCb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
    uint32_t w = (uint32_t)(area->x2 - area->x1 + 1);
    uint32_t h = (uint32_t)(area->y2 - area->y1 + 1);
    // ILI9341 SPI expects big-endian RGB565 while LVGL 9 renders native little-endian RGB565.
    lv_draw_sw_rgb565_swap(px_map, w * h);
    esp_lcd_panel_draw_bitmap(s_panel, area->x1, area->y1, area->x2 + 1, area->y2 + 1, px_map);
    (void)disp;
}

int touchBest2(int a, int b, int c) {
    int ab = std::abs(a - b), ac = std::abs(a - c), bc = std::abs(b - c);
    if (ab <= ac && ab <= bc) return (a + b) >> 1;
    if (ac <= ab && ac <= bc) return (a + c) >> 1;
    return (b + c) >> 1;
}

void touchMapPoint(int rx, int ry, int &x, int &y) {
    int lx = 0, ly = 0;
    if (!touchCalMap(rx, ry, lx, ly)) {
        auto mapClamp = [](int v, int lo, int hi, int outMax) {
            long r = (long)(v - lo) * outMax / (hi - lo);
            return (int)std::clamp<long>(r, 0, outMax);
        };
        lx = mapClamp(rx, TOUCH_MIN_X, TOUCH_MAX_X, SCREEN_W - 1);
        ly = mapClamp(ry, TOUCH_MIN_Y, TOUCH_MAX_Y, SCREEN_H - 1);
    }
    uint8_t rot = s_rot.load(std::memory_order_acquire);
    int tx = lx, ty = ly;
    switch (rot) {
        default: break;
        case 1: tx = ly;                ty = SCREEN_W - 1 - lx; break;
        case 2: tx = SCREEN_W - 1 - lx; ty = SCREEN_H - 1 - ly; break;
        case 3: tx = SCREEN_H - 1 - ly; ty = lx;                break;
    }
    int maxX = PANEL_ROT[rot].w - 1;
    int maxY = PANEL_ROT[rot].h - 1;
    x = std::clamp(tx, 0, maxX);
    y = std::clamp(ty, 0, maxY);
}

void touchTask(void *) {
    bool down = false;
    int x = 0, y = 0;
    int hits = 0, misses = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(10));
        int rx = 0, ry = 0, rz = 0;
        bool cal = touchCalActive();
        if (!cal) touchReadRaw(rx, ry, rz);
        bool touched = !cal && rz >= (down ? TOUCH_Z_HOLD : TOUCH_Z_PRESS);
        if (touched) {
            misses = 0;
            if (++hits < 2 && !down) continue;
            if (rz >= TOUCH_Z_POS || !down) touchMapPoint(rx, ry, x, y);
            down = true;
        } else {
            hits = 0;
            if (down && (cal || ++misses >= TOUCH_RELEASE_MISSES)) {
                down = false;
                misses = 0;
            }
        }
        portENTER_CRITICAL(&s_touchMux);
        s_tDown = down;
        if (down) {
            s_tX = x;
            s_tY = y;
        }
        portEXIT_CRITICAL(&s_touchMux);
    }
}

void indevReadCb(lv_indev_t *, lv_indev_data_t *data) {
    if (touchCalActive()) {
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }
    portENTER_CRITICAL(&s_touchMux);
    bool down = s_tDown;
    int x = s_tX;
    int y = s_tY;
    portEXIT_CRITICAL(&s_touchMux);
    data->state = down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    if (down) {
        data->point.x = (int32_t)x;
        data->point.y = (int32_t)y;
    }
}

uint8_t pctToDuty(uint8_t pct) {
    if (pct == 0) return 0;
    if (pct > 100) pct = 100;
    return (uint8_t)std::max(1, (int)std::lroundf(255.0f * std::pow(pct / 100.0f, 1.6f)));
}

void applyBrightnessHardware(uint8_t pct) {
    ledc_set_duty(LEDC_LOW_SPEED_MODE, BL_CH, pctToDuty(pct));
    ledc_update_duty(LEDC_LOW_SPEED_MODE, BL_CH);
}

void initGpioAndPwm(uint8_t brightness) {
    gpio_config_t outCfg = {};
    outCfg.mode = GPIO_MODE_OUTPUT;
    outCfg.pin_bit_mask = (1ULL << PIN_LED_G) | (1ULL << PIN_LED_B);
    ESP_ERROR_CHECK(gpio_config(&outCfg));
    gpio_set_level((gpio_num_t)PIN_LED_G, 1);
    gpio_set_level((gpio_num_t)PIN_LED_B, 1);

    gpio_config_t btnCfg = {};
    btnCfg.mode = GPIO_MODE_INPUT;
    btnCfg.pull_up_en = GPIO_PULLUP_ENABLE;
    btnCfg.pin_bit_mask = (1ULL << PIN_BOOT_BTN);
    ESP_ERROR_CHECK(gpio_config(&btnCfg));

    ledc_timer_config_t tcfg = {};
    tcfg.speed_mode = LEDC_LOW_SPEED_MODE;
    tcfg.duty_resolution = LEDC_TIMER_8_BIT;
    tcfg.timer_num = LEDC_TIMER_0;
    tcfg.freq_hz = BL_LEDC_FREQ;
    tcfg.clk_cfg = LEDC_AUTO_CLK;
    ESP_ERROR_CHECK(ledc_timer_config(&tcfg));

    ledc_channel_config_t bl = {};
    bl.gpio_num = PIN_BL;
    bl.speed_mode = LEDC_LOW_SPEED_MODE;
    bl.channel = BL_CH;
    bl.timer_sel = LEDC_TIMER_0;
    bl.duty = pctToDuty(brightness);
    ESP_ERROR_CHECK(ledc_channel_config(&bl));

    ledc_channel_config_t red = {};
    red.gpio_num = PIN_LED_R;
    red.speed_mode = LEDC_LOW_SPEED_MODE;
    red.channel = LED_R_CH;
    red.timer_sel = LEDC_TIMER_0;
    red.duty = LED_R_OFF_DUTY;
    ESP_ERROR_CHECK(ledc_channel_config(&red));

    adc_oneshot_unit_init_cfg_t adcUnit = {};
    adcUnit.unit_id = ADC_UNIT_1;
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&adcUnit, &s_adc));
    adc_oneshot_chan_cfg_t adcChan = {};
    adcChan.bitwidth = ADC_BITWIDTH_12;
    adcChan.atten = ADC_ATTEN_DB_0;
    ESP_ERROR_CHECK(adc_oneshot_config_channel(s_adc, LDR_ADC_CHANNEL, &adcChan));
}

void initTouchSpi() {
    s_tsMutex = xSemaphoreCreateMutex();
    spi_bus_config_t bus = {};
    bus.sclk_io_num = TOUCH_CLK;
    bus.mosi_io_num = TOUCH_MOSI;
    bus.miso_io_num = TOUCH_MISO;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    ESP_ERROR_CHECK(spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_DISABLED));

    spi_device_interface_config_t dev = {};
    dev.clock_speed_hz = TOUCH_SPI_HZ;
    dev.mode = 0;
    dev.spics_io_num = TOUCH_CS;
    dev.queue_size = 1;
    ESP_ERROR_CHECK(spi_bus_add_device(SPI3_HOST, &dev, &s_touchSpi));
}

}  // namespace

void displayInit(uint8_t rotation, uint8_t brightness) {
    uint8_t rot = rotation < ROTATION_COUNT ? rotation : 0;
    s_rot.store(rot, std::memory_order_release);
    s_curBri = s_tgtBri = brightness;
    initGpioAndPwm(brightness);

    lv_init();
    lv_tick_set_cb([]() -> uint32_t { return millisNow(); });

    size_t bufBytes = SCREEN_W * LV_BUF_LINES * sizeof(uint16_t);
    spi_bus_config_t bus = {};
    bus.sclk_io_num = PIN_LCD_SCLK;
    bus.mosi_io_num = PIN_LCD_MOSI;
    bus.miso_io_num = PIN_LCD_MISO;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.max_transfer_sz = (int)(bufBytes + 8);
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));

    s_disp = lv_display_create(PANEL_ROT[rot].w, PANEL_ROT[rot].h);
    void *buf1 = heap_caps_malloc(bufBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    void *buf2 = heap_caps_malloc(bufBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!buf1 || !buf2) {
        ESP_LOGE(TAG, "DMA buffer alloc failed");
        abort();
    }
    lv_display_set_buffers(s_disp, buf1, buf2, bufBytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(s_disp, flushCb);

    esp_lcd_panel_io_spi_config_t ioCfg = {};
    ioCfg.dc_gpio_num = PIN_LCD_DC;
    ioCfg.cs_gpio_num = PIN_LCD_CS;
    ioCfg.pclk_hz = LCD_SPI_HZ;
    ioCfg.lcd_cmd_bits = 8;
    ioCfg.lcd_param_bits = 8;
    ioCfg.spi_mode = 0;
    ioCfg.trans_queue_depth = 10;
    ioCfg.on_color_trans_done = onLcdColorTransDone;
    ioCfg.user_ctx = s_disp;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &ioCfg, &s_io));

    esp_lcd_panel_dev_config_t panelCfg = {};
    panelCfg.reset_gpio_num = PIN_LCD_RST;
    panelCfg.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR;
    panelCfg.bits_per_pixel = 16;
    ili9341_vendor_config_t vendorCfg = {};
    vendorCfg.init_cmds = LCD_INIT;
    vendorCfg.init_cmds_size = sizeof(LCD_INIT) / sizeof(LCD_INIT[0]);
    panelCfg.vendor_config = &vendorCfg;
    ESP_ERROR_CHECK(esp_lcd_new_panel_ili9341(s_io, &panelCfg, &s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(s_panel));
    // After a warm restart the panel was awake: it needs 120 ms before "sleep out", the driver waits only 20.
    vTaskDelay(pdMS_TO_TICKS(130));
    ESP_ERROR_CHECK(esp_lcd_panel_init(s_panel));
#ifdef CONFIG_CYD_PANEL_INVERT
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(s_panel, true));
#else
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(s_panel, false));
#endif
    displaySetRotation(rot);
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(s_panel, true));

    initTouchSpi();
    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, indevReadCb);

    xTaskCreatePinnedToCore(touchTask, "touch", 3072, nullptr, 3, nullptr, 0);
}

void displaySetRotation(uint8_t rotation) {
    uint8_t rot = rotation < ROTATION_COUNT ? rotation : 0;
    s_rot.store(rot, std::memory_order_release);
    const auto &r = PANEL_ROT[rot];
    if (s_panel) {
        ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(s_panel, r.swap));
        ESP_ERROR_CHECK(esp_lcd_panel_mirror(s_panel, r.mx, r.my));
    }
    if (s_disp) lv_display_set_resolution(s_disp, r.w, r.h);
    lv_indev_reset(nullptr, nullptr);
}

void displaySetTargetBrightness(uint8_t pct) { s_tgtBri = pct; }

void displaySetWifiLed(bool ok) {
    static int last = -1;
    if (last == (int)ok) return;
    last = ok ? 1 : 0;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LED_R_CH, ok ? LED_R_OFF_DUTY : LED_R_DIM_DUTY);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LED_R_CH);
}

void displayTickBacklight() {
    uint32_t now = millisNow();
    if (s_curBri == s_tgtBri || now - s_lastBlMs < BL_STEP_MS) return;
    s_lastBlMs = now;
    int step = std::max(1, std::abs((int)s_tgtBri - (int)s_curBri) / 6);
    if (s_curBri < s_tgtBri) s_curBri = (uint8_t)std::min((int)s_tgtBri, (int)s_curBri + step);
    else s_curBri = (uint8_t)std::max((int)s_tgtBri, (int)s_curBri - step);
    applyBrightnessHardware(s_curBri);
}

void displayUpdateLdr() {
    uint32_t now = millisNow();
    if (now - s_lastLdrMs < LDR_POLL_MS || !s_adc) return;
    s_lastLdrMs = now;
    int raw = 0;
    if (adc_oneshot_read(s_adc, LDR_ADC_CHANNEL, &raw) != ESP_OK) return;
    static int ema = -1;
    ema = ema < 0 ? raw : (ema * 3 + raw) / 4;
    stateLock();
    g_state.ldrRaw = ema;
    bool dark = g_state.isDark;
    if (LDR_DARK_IS_HIGH) {
        if (!dark && ema >= LDR_DARK_THRESHOLD + LDR_HYSTERESIS) dark = true;
        else if (dark && ema <= LDR_DARK_THRESHOLD - LDR_HYSTERESIS) dark = false;
    } else {
        if (!dark && ema <= LDR_DARK_THRESHOLD - LDR_HYSTERESIS) dark = true;
        else if (dark && ema >= LDR_DARK_THRESHOLD + LDR_HYSTERESIS) dark = false;
    }
    g_state.isDark = dark;
    stateUnlock();
}

void touchReadRaw(int &x, int &y, int &z) {
    if (!s_touchSpi || !s_tsMutex) { x = y = z = 0; return; }
    static const uint8_t TX[19] = {
        0xB1, 0x00, 0xC1, 0x00, 0x91, 0x00, 0x91,
        0x00, 0xD1, 0x00, 0x91, 0x00, 0xD1, 0x00, 0x91, 0x00, 0xD0, 0x00, 0x00
    };
    uint8_t rx[19] = {};
    spi_transaction_t t = {};
    t.length = sizeof(TX) * 8;
    t.tx_buffer = TX;
    t.rx_buffer = rx;

    xSemaphoreTake(s_tsMutex, portMAX_DELAY);
    esp_err_t err = spi_device_polling_transmit(s_touchSpi, &t);
    xSemaphoreGive(s_tsMutex);
    if (err != ESP_OK) { x = y = z = 0; return; }

    auto word12 = [&](int idx) -> int {
        return (int)((((rx[idx] << 8) | rx[idx + 1]) >> 3) & 0x0FFF);
    };
    int z1 = word12(1);
    int z2 = word12(3);
    z = std::max(0, z1 + 4095 - z2);
    x = touchBest2(word12(7), word12(11), word12(15));
    y = touchBest2(word12(9), word12(13), word12(17));
}

bool displayBootPressed() { return gpio_get_level((gpio_num_t)PIN_BOOT_BTN) == 0; }
