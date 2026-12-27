#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string.h>

#include "protocol_gen.h"

#ifdef ESP_PLATFORM
#include <esp_timer.h>
inline uint32_t millisNow() { return (uint32_t)(esp_timer_get_time() / 1000LL); }
#endif

// Timestamps use 0 as "not set".
inline uint32_t nonZero(uint32_t ms) { return ms ? ms : 1; }

#ifndef FW_VERSION
#define FW_VERSION       "3.3.0"
#endif
#ifdef CONFIG_CYD_PANEL_INVERT
#define BOARD_VARIANT    "cyd2usb"
#else
#define BOARD_VARIANT    "cyd"
#endif
#define AP_NAME          "CYD-Desktop-Setup"
#define AP_IP            "192.168.4.1"
#define HOSTNAME         "cyd-desktop-hub"
#define NVS_NAMESPACE    "cydhub"
#define HTTP_PORT        80
#ifndef GITHUB_REPO
#define GITHUB_REPO      "Dmytro-Hladkykh/cyd-desktop-hub"
#endif
#define APP_INSTALL_CMD  "irm https://github.com/" GITHUB_REPO "/releases/latest/download/install.ps1 | iex"
#define DISCOVERY_PORT   47321
#define MAX_PAIRED       3
#define TOKEN_LEN        32
#define PAIR_CODE_LEN    4
#define PAIR_CODE_TTL_MS 120000UL
#define PAIR_COOLDOWN_MS 5000UL
#define PAIR_LOCKOUT_MS  60000UL
#define PAIR_MAX_TRIES   5

#define PIN_LCD_MISO     12
#define PIN_LCD_MOSI     13
#define PIN_LCD_SCLK     14
#define PIN_LCD_CS       15
#define PIN_LCD_DC       2
#define PIN_LCD_RST      (-1)
#define LCD_SPI_HZ       40000000

#define PIN_BL           21
#define BL_LEDC_FREQ     5000

#define BRIGHTNESS_MIN           10
#define BRIGHTNESS_MAX           100
#define BRIGHTNESS_DEFAULT       80
#define NIGHT_BRIGHTNESS_MIN     1
#define NIGHT_BRIGHTNESS_MAX     50
#define NIGHT_BRIGHTNESS_DEFAULT 8
#define ROTATION_COUNT           4

#define SCREEN_W         320
#define SCREEN_H         240
#define LV_BUF_LINES     20

#define TOUCH_CLK        25
#define TOUCH_MISO       39
#define TOUCH_MOSI       32
#define TOUCH_CS         33
#define TOUCH_SPI_HZ     2000000

#define TOUCH_MIN_X      200
#define TOUCH_MAX_X      3700
#define TOUCH_MIN_Y      240
#define TOUCH_MAX_Y      3800

#define PIN_LED_R        4
#define PIN_LED_G        16
#define PIN_LED_B        17

#define LDR_ADC_CHANNEL  ADC_CHANNEL_6  // GPIO 34
#define PIN_BOOT_BTN     0

#define LDR_DARK_IS_HIGH   1
#define LDR_DARK_THRESHOLD 400
#define LDR_HYSTERESIS     80

#define WEATHER_INTERVAL_MS     (20UL * 60UL * 1000UL)
#define WEATHER_RETRY_MS        (60UL * 1000UL)
#define VAL_REFRESH_COOLDOWN_MS 10000UL
#define TICKER_INTERVAL_MS      (5UL * 60UL * 1000UL)
#define TICKER_RETRY_MS         (60UL * 1000UL)
#define ECO_INTERVAL_MS         (60UL * 1000UL)
#define ECO_PC_SILENT_MS        (150UL * 1000UL)
#define PC_TIMEOUT_MS           5000UL
#define PC_OFFLINE_HOME_MS      5000UL
#define TEMP_HIST_INTERVAL_MS   3000UL
#define NIGHT_WAKE_MS           30000UL
#define PC_OFF_WAKE_MS          300000UL
#define MACRO_SYNC_HOLD_MS      3500UL
#define BOOT_CAL_HOLD_MS        3000UL
#define SLIDESHOW_MIN_S         3
#define SLIDESHOW_MAX_S         3600
#define SLIDESHOW_TOUCH_HOLD_MS 15000UL
#define LDR_POLL_MS             500UL
#define BL_STEP_MS              15UL
#define STATUS_REFRESH_MS       5000UL
#define UI_TICK_MS              200UL
#define WIFI_CONNECT_TIMEOUT_S  20
#define WIFI_PORTAL_TIMEOUT_S   180
#define WIFI_REBEGIN_MS         20000UL
#define WIFI_OFFLINE_REBOOT_MS  (15UL * 60UL * 1000UL)
#define NET_HTTP_TIMEOUT_MS     15000
#define NET_MIN_HEAP            44000U
#define NET_MIN_BLOCK           24000U
#define NET_HEAP_WAIT_MS        5000U
#define NET_TASK_STACK          10240U
#define TIME_VALID_EPOCH        1700000000L

#define MAX_VAL_TIER      27
#define MAX_MEDIA_SEC     36000
#define MEDIA_ART_SIZE    56
#define MEDIA_ART_BYTES   (MEDIA_ART_SIZE * MEDIA_ART_SIZE * 2)
#define RR_HIST_LEN       20
#define TEMP_HIST_LEN     40
#define TICKER_COUNT      4
#define TICKER_HIST_LEN   24
#define CMD_QUEUE_LEN     8
#define MACRO_COUNT       6
#define MACRO_ICON_COUNT  49
#define MACRO_COLOR_COUNT 6
#define MACRO_ICON_SIZE   32
#define MACRO_ICON_BYTES  (MACRO_ICON_SIZE * MACRO_ICON_SIZE * 2)
#define THEME_PRESET_COUNT 4
#define THEME_CUSTOM       4
#define THEME_COUNT        5
#define CUSTOM_COLOR_COUNT 5

enum ScreenId : uint8_t {
    SCR_WEATHER  = 0,
    SCR_PC       = 1,
    SCR_VALORANT = 2,
    SCR_LIVE     = 3,
    SCR_MEDIA    = 4,
    SCR_DECK     = 5,
    SCR_TICKER   = 6,
    SCR_MASCOT   = 7,
    SCREEN_COUNT = 8,  // screens the user can reorder: the size is part of the wire and NVS formats
    SCR_ECO      = 8,  // optional, always the last tab
    SCREEN_TOTAL = 9,
};

#define SCREEN_MASK_ALL     ((uint8_t)((1U << SCREEN_COUNT) - 1U))
#define SCREEN_MASK_DEFAULT ((uint8_t)(SCREEN_MASK_ALL & ~(1U << SCR_LIVE)))

struct MacroSlot {
    char action[48];
    uint8_t icon;
    uint8_t color;
    uint8_t toggle;
};

using cyd::proto::TickerItem;

struct TickerData {
    TickerItem items[TICKER_COUNT];
    bool error;
};

struct PairedPc {
    char token[TOKEN_LEN + 1];
    char name[24];
};

struct UserSettings {
    char  city[48];
    float lat;
    float lon;
    char  tz[48];
    uint8_t brightness;
    bool  autoDim;
    bool  autoSwitch;
    uint8_t lang;
    bool  showEnemyStats;
    uint8_t rotation;
    bool  nightClock;
    bool  pcOffClock;
    uint8_t nightBrightness;
    uint8_t theme;
    uint32_t customColors[CUSTOM_COLOR_COUNT];
    uint8_t screenOrder[SCREEN_COUNT];
    uint8_t screenMask;
    bool    ecoOn;
    char    tickers[TICKER_COUNT][12];
    MacroSlot macros[MACRO_COUNT];
    PairedPc paired[MAX_PAIRED];
};

struct EcoKeys {
    char    access[64];
    char    secret[64];
    char    sn[32];
    uint8_t host;
    bool configured() const { return access[0] && secret[0] && sn[0]; }
};

struct EcoData {
    cyd::proto::EcoflowUpdate d;
    bool     configured = false;
    uint32_t updatedMs = 0;
};

using WeatherData = cyd::proto::WeatherUpdate;

struct ValorantData : cyd::proto::ValorantUpdate {
    uint32_t updatedMs = 0;
};

struct MediaData : cyd::proto::MediaData {
    bool valid = false;
    bool operator==(const MediaData &) const = default;
};

struct TempHistory {
    uint8_t cpu[TEMP_HIST_LEN];
    uint8_t gpu[TEMP_HIST_LEN];
    uint8_t count;
    uint8_t head;
};

struct PcData {
    float   cpu;
    float   cpuT;
    bool    cpuTApprox;
    float   gpu;
    float   gpuT;
    float   ram;
    char    ramGb[16];
    float   netUp;
    float   netDown;
    uint32_t lastRxMs;
    bool    gameValorant;
    bool    audioMuted;
    bool    micMuted;
    bool    hasAudioState;
    bool    hasMicState;
    bool    discordMute;
    bool    discordDeaf;
    bool    hasDiscordState;
};

struct LiveData : cyd::proto::LiveData {
    bool active = false;
    bool operator==(const LiveData &) const = default;
};

struct AppState {
    UserSettings settings;
    WeatherData  weather;
    ValorantData val;
    TickerData   tickers;
    EcoKeys      ecoKeys;
    EcoData      eco;
    PcData       pc;
    LiveData     live;
    MediaData    media;
    TempHistory  tempHist;
    volatile bool dirtyWeather;
    volatile bool dirtyValorant;
    volatile bool dirtyTickers;
    volatile bool dirtyEco;
    volatile bool dirtyPc;
    volatile bool dirtyLive;
    volatile bool dirtyMedia;
    volatile bool dirtyMediaArt;
    volatile bool dirtyMacroIcons;
    volatile bool dirtyMacroState;
    volatile bool dirtySettings;
    volatile bool wsConnected;
    volatile uint32_t weatherPcMs;
    volatile uint32_t tickersPcMs;
    volatile uint32_t ecoPcMs;
    cyd::proto::Slideshow slideshow;  // sent by the PC app after every connect
    bool     mediaArtValid;
    uint8_t  mediaArt[MEDIA_ART_BYTES];
    uint8_t  macroIconMask;
    uint8_t *macroIcons[MACRO_COUNT];
    uint8_t *macroIconsFree[MACRO_COUNT];
    uint8_t  macroActiveMask;
    uint32_t macroHoldUntil[MACRO_COUNT];
    volatile bool valorantBusy;
    volatile bool otaBusy;
    volatile uint8_t otaPct;
    std::atomic<uint16_t> wifiDrops;
    std::atomic<uint8_t> wifiLastReason;
    volatile int  ldrRaw;
    volatile bool isDark;
    volatile bool dirtyPair;
    volatile bool startTouchCal;
    char     pendingCmds[CMD_QUEUE_LEN][16];
    uint8_t  pendingHead;
    uint8_t  pendingTail;
    char     pairCode[PAIR_CODE_LEN + 1];
    uint32_t pairUntil;
    uint32_t pairCooldownUntil;
    uint8_t  pairTries;
};

extern AppState g_state;
void stateLock();
void stateUnlock();

/// Takes a fresh reading or an error. Old numbers stay on the screen after an error. Callers must hold stateLock().
inline void ecoApplyUpdate(const cyd::proto::EcoflowUpdate &u) {
    EcoData &e = g_state.eco;
    if (u.valid || !e.d.valid) e.d = u;
    if (u.valid) e.updatedMs = nonZero(millisNow());
    g_state.dirtyEco = true;
}

// Callers must hold stateLock().
inline void pushPendingCmd(const char *cmd) {
    if (!cmd || !cmd[0]) return;
    uint8_t next = (uint8_t)((g_state.pendingHead + 1) % CMD_QUEUE_LEN);
    if (next == g_state.pendingTail) g_state.pendingTail = (uint8_t)((g_state.pendingTail + 1) % CMD_QUEUE_LEN);
    strlcpy(g_state.pendingCmds[g_state.pendingHead], cmd, sizeof(g_state.pendingCmds[0]));
    g_state.pendingHead = next;
}

inline bool popPendingCmd(char *out, size_t cap) {
    if (g_state.pendingTail == g_state.pendingHead) return false;
    strlcpy(out, g_state.pendingCmds[g_state.pendingTail], cap);
    g_state.pendingTail = (uint8_t)((g_state.pendingTail + 1) % CMD_QUEUE_LEN);
    return true;
}

inline bool screenEnabled(const UserSettings &s, uint8_t id) {
    return id < SCREEN_COUNT && (s.screenMask & (1U << id)) != 0;
}

inline const char *cryptoGeckoId(const char *sym) {
    if (!sym || !sym[0]) return nullptr;
    struct CryptoMap { const char *sym; const char *cgId; };
    static constexpr CryptoMap MAP[] = {
        {"BTC", "bitcoin"}, {"ETH", "ethereum"}, {"SOL", "solana"}, {"TON", "the-open-network"},
        {"BNB", "binancecoin"}, {"XRP", "ripple"}, {"DOGE", "dogecoin"}, {"LTC", "litecoin"},
        {"ADA", "cardano"}, {"AVAX", "avalanche-2"}, {"DOT", "polkadot"}, {"LINK", "chainlink"},
        {"POL", "polygon-ecosystem-token"}, {"SUI", "sui"}, {"ARB", "arbitrum"},
        {"OP", "optimism"}, {"NEAR", "near"}, {"TRX", "tron"},
    };
    for (const auto &m : MAP)
        if (strcmp(sym, m.sym) == 0) return m.cgId;
    return nullptr;
}

inline bool validCryptoId(const char *id) { return cryptoGeckoId(id) != nullptr; }

inline bool validFiatPair(const char *id) {
    if (!id || strlen(id) != 7 || id[3] != '/') return false;
    for (int i = 0; i < 7; ++i) {
        if (i == 3) continue;
        if (id[i] < 'A' || id[i] > 'Z') return false;
    }
    return strncmp(id, id + 4, 3) != 0;
}

inline bool validTickerId(const char *id) {
    return validCryptoId(id) || validFiatPair(id);
}

inline bool screenOrderValid(const uint8_t order[SCREEN_COUNT]) {
    uint8_t seen = 0;
    for (int i = 0; i < SCREEN_COUNT; ++i) {
        if (order[i] >= SCREEN_COUNT) return false;
        uint8_t bit = (uint8_t)(1U << order[i]);
        if (seen & bit) return false;
        seen |= bit;
    }
    return seen == SCREEN_MASK_ALL;
}

inline uint8_t clampU8(int v, uint8_t lo, uint8_t hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return (uint8_t)v;
}
