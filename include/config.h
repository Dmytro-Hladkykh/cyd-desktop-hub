#pragma once

#include <Arduino.h>

#ifndef FW_VERSION
#define FW_VERSION       "1.0.23"
#endif
#define AP_NAME          "CYD-Desktop-Setup"
#define AP_IP            "192.168.4.1"
#define HOSTNAME         "cyd-desktop-hub"
#define NVS_NAMESPACE    "cydhub"
#define HTTP_PORT        80
#define SERIAL_BAUD      115200
#define SERIAL_RX_BUF    1024
#define SERIAL_LINE_MAX  1536
#ifndef GITHUB_REPO
#define GITHUB_REPO "Dmytro-Hladkykh/cyd-desktop-hub"
#endif
#define APP_RELEASES_URL "https://github.com/" GITHUB_REPO "/releases/latest"
#define APP_INSTALL_CMD  "irm https://github.com/" GITHUB_REPO "/releases/latest/download/install.ps1 | iex"
#define DISCOVERY_PORT   47321
#define MAX_PAIRED       3
#define TOKEN_LEN        32
#define PAIR_CODE_LEN    4
#define PAIR_CODE_TTL_MS 120000UL
#define PAIR_COOLDOWN_MS 5000UL
#define PAIR_LOCKOUT_MS  60000UL
#define PAIR_MAX_TRIES   5

#define PIN_BL           21
#define BL_LEDC_CH       0
#define BL_LEDC_FREQ     5000
#define BL_LEDC_RES      8
#define LED_R_LEDC_CH    1
#define LED_R_OFF_DUTY   255
#define LED_R_DIM_DUTY   245

#define BRIGHTNESS_MIN           10
#define BRIGHTNESS_MAX           100
#define BRIGHTNESS_DEFAULT       80
#define NIGHT_BRIGHTNESS_MIN     1
#define NIGHT_BRIGHTNESS_MAX     50
#define NIGHT_BRIGHTNESS_DEFAULT 8
#define ROTATION_COUNT           4

#define SCREEN_W         320
#define SCREEN_H         240
#define LV_BUF_LINES     24

#define TOUCH_CLK       25
#define TOUCH_MISO      39
#define TOUCH_MOSI      32
#define TOUCH_CS        33
#define TOUCH_IRQ       36

#define TOUCH_MIN_X     200
#define TOUCH_MAX_X     3700
#define TOUCH_MIN_Y     240
#define TOUCH_MAX_Y     3800
#define TOUCH_SWAP_XY   0
#define TOUCH_INVERT_X  0
#define TOUCH_INVERT_Y  0
#define TOUCH_DEBUG     0

#define PIN_LED_R       4
#define PIN_LED_G       16
#define PIN_LED_B       17

#define PIN_LDR         34
#define PIN_BOOT_BTN    0

#define LDR_DARK_IS_HIGH    1
#define LDR_DARK_THRESHOLD  400
#define LDR_HYSTERESIS      80

#define WEATHER_INTERVAL_MS    (20UL * 60UL * 1000UL)
#define WEATHER_RETRY_MS       (60UL * 1000UL)
#define VALORANT_INTERVAL_MS   (3UL * 60UL * 1000UL)
#define VALORANT_RETRY_MS      (90UL * 1000UL)
#define VAL_REFRESH_COOLDOWN_MS 15000UL
#define TICKER_INTERVAL_MS     (5UL * 60UL * 1000UL)
#define TICKER_RETRY_MS        (60UL * 1000UL)
#define PC_TIMEOUT_MS          10000UL
#define PC_OFFLINE_HOME_MS     60000UL  // PC gone this long -> show weather once
#define TEMP_HIST_INTERVAL_MS  3000UL
#define NIGHT_WAKE_MS          30000UL
#define MACRO_SYNC_HOLD_MS     3500UL
#define BOOT_CAL_HOLD_MS       3000UL
#define LDR_POLL_MS            500UL
#define BL_STEP_MS             15UL
#define STATUS_REFRESH_MS      5000UL
#define UI_TICK_MS             200UL
#define WIFI_CONNECT_TIMEOUT_S 20
#define WIFI_PORTAL_TIMEOUT_S  180
// Station reconnect, after ESPHome/WLED/Tasmota: the driver's own auto-reconnect
// gets WIFI_REBEGIN_MS (plus a per-board stagger of up to 15 s) to bring the link
// back; then the station is torn down and started again every WIFI_REBEGIN_MS.
// Offline for WIFI_OFFLINE_REBOOT_MS restarts the board (ESPHome's reboot_timeout).
#define WIFI_REBEGIN_MS        20000UL
#define WIFI_OFFLINE_REBOOT_MS (15UL * 60 * 1000)
#define NET_HTTP_TIMEOUT_MS    15000
#define NET_CONNECT_TIMEOUT_MS 10000
#define NET_MIN_HEAP           44000U
#define NET_MIN_BLOCK          24000U
#define NET_HEAP_WAIT_MS       5000U   // wait this long for heap before skipping a fetch
#define NET_TASK_STACK         9216U
#define TIME_VALID_EPOCH       1700000000L

#define VAL_RECENT_MATCHES     10
#define MAX_LIVE_PLAYERS       10
#define MAX_VAL_TIER           27
#define MAX_MEDIA_SEC          36000
#define MEDIA_ART_SIZE         56
#define MEDIA_ART_BYTES        (MEDIA_ART_SIZE * MEDIA_ART_SIZE * 2)
#define MEDIA_ART_B64_LEN      (((MEDIA_ART_BYTES + 2) / 3) * 4)
#define RR_HIST_LEN            20
#define TEMP_HIST_LEN          40
#define TICKER_COUNT           4
#define TICKER_HIST_LEN        24
#define CMD_QUEUE_LEN          4
#define MACRO_COUNT            6
#define MACRO_ICON_COUNT       49
#define MACRO_COLOR_COUNT      6
#define MACRO_ICON_SIZE        32
#define MACRO_ICON_BYTES       (MACRO_ICON_SIZE * MACRO_ICON_SIZE * 2)
#define MACRO_ICON_B64_LEN     (((MACRO_ICON_BYTES + 2) / 3) * 4)
#define OTA_MAX_SIZE           0x1F0000U
#define THEME_PRESET_COUNT     4
#define THEME_CUSTOM           4
#define THEME_COUNT            5
#define CUSTOM_COLOR_COUNT     5

enum ScreenId : uint8_t {
    SCR_WEATHER  = 0,
    SCR_PC       = 1,
    SCR_VALORANT = 2,
    SCR_LIVE     = 3,
    SCR_MEDIA    = 4,
    SCR_DECK     = 5,
    SCR_TICKER   = 6,
    SCR_MASCOT   = 7,
    SCREEN_COUNT = 8,
};

#define SCREEN_MASK_ALL     ((uint8_t)((1U << SCREEN_COUNT) - 1U))
#define SCREEN_MASK_DEFAULT ((uint8_t)(SCREEN_MASK_ALL & ~(1U << SCR_LIVE)))

struct MacroSlot {
    char label[14];
    char action[48];   // "hotkey:...", "media:...", "sys:mic_mute", "url:https://..."
    uint8_t icon;      // 0..MACRO_ICON_COUNT-1
    uint8_t color;     // 0..MACRO_COLOR_COUNT-1
    uint8_t toggle;    // 0=momentary, 1=toggle with ON/OFF & slash indicator
};

struct TickerItem {
    bool valid;
    bool isFiat;
    char id[12];       // e.g. "BTC", "ETH", "USD/UAH"
    float price;
    float change24h;   // percentage, NAN/0 for fiat
    bool hasChange;
    float hist[TICKER_HIST_LEN];
    uint8_t histN;
};

struct TickerData {
    TickerItem items[TICKER_COUNT];
    bool error;
};

struct PairedPc {
    char token[TOKEN_LEN + 1];
    char name[24];
};

struct UserSettings {
    char  city[32];
    float lat;
    float lon;
    char  tz[48];
    char  region[8];
    char  riotName[32];
    char  riotTag[12];
    char  apiKey[80];
    uint8_t brightness;
    bool  autoDim;
    bool  autoSwitch;
    uint8_t lang;
    bool  showEnemyStats;
    uint8_t rotation;  // 0=0°(320x240), 1=90°(240x320), 2=180°(320x240), 3=270°(240x320)
    bool  nightClock;
    uint8_t nightBrightness;
    uint8_t theme;
    uint32_t customColors[CUSTOM_COLOR_COUNT];
    uint8_t screenOrder[SCREEN_COUNT];
    uint8_t screenMask;
    char    tickers[TICKER_COUNT][12];
    MacroSlot macros[MACRO_COUNT];
    PairedPc paired[MAX_PAIRED];
};

struct ForecastDay {
    int8_t  wday;
    int16_t code;
    float   tmin;
    float   tmax;
};

struct WeatherData {
    bool    valid;
    float   temp;
    float   feels;
    int     humidity;
    float   wind;
    int16_t code;
    bool    isDay;
    ForecastDay days[3];
    char    error[48];
};

struct ValorantData {
    bool    valid;
    char    rank[24];
    int     tier;
    int     rr;
    int     lastChange;
    bool    hasMatches;
    float   kd;
    float   hsPct;
    int     winrate;
    int     sessW;
    int     sessL;
    bool    sessValid;
    int     sessRR;
    bool    sessRRValid;
    int8_t  last5[5];
    int16_t rrHist[RR_HIST_LEN];
    uint8_t rrHistN;
    int16_t actDelta;
    uint32_t updatedMs;
    char    error[48];
};

struct MediaData {
    bool     valid;
    bool     playing;
    char     title[48];
    char     artist[36];
    uint16_t pos;
    uint16_t dur;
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
    bool    viaSerial;
    bool    gameValorant;
    bool    audioMuted;
    bool    micMuted;
    bool    hasAudioState;
    bool    hasMicState;
    bool    discordMute;
    bool    discordDeaf;
    bool    hasDiscordState;  // the app has a Discord RPC link
};

struct LivePlayer {
    char    agent[12];
    float   kd;
    uint8_t tier;
    uint8_t peak;
    bool    ally;
    bool    me;
};

struct LiveData {
    bool    active;
    bool    pregame;
    char    map[16];
    char    mode[16];
    int     ally;
    int     enemy;
    uint8_t n;
    LivePlayer p[MAX_LIVE_PLAYERS];
};

struct AppState {
    UserSettings settings;
    WeatherData  weather;
    ValorantData val;
    TickerData   tickers;
    PcData       pc;
    LiveData     live;
    MediaData    media;
    TempHistory  tempHist;
    volatile bool dirtyWeather;
    volatile bool dirtyValorant;
    volatile bool dirtyTickers;
    volatile bool dirtyPc;
    volatile bool dirtyLive;
    volatile bool dirtyMedia;
    volatile bool dirtyMediaArt;
    volatile bool dirtyMacroIcons;
    volatile bool dirtyMacroState;
    volatile bool dirtySettings;
    volatile bool agentConfigDirty;
    bool     mediaArtValid;
    uint8_t  mediaArt[MEDIA_ART_BYTES];
    uint8_t  macroIconMask;
    uint8_t *macroIcons[MACRO_COUNT];
    uint8_t  macroActiveMask;
    uint32_t macroHoldUntil[MACRO_COUNT];
    volatile bool forceWeather;
    volatile bool forceValorant;
    volatile bool forceTickers;
    volatile bool valorantBusy;
    volatile bool otaBusy;
    volatile uint8_t otaPct;
    volatile uint16_t wifiDrops;      // link losses since boot (not counting our own)
    volatile uint8_t wifiLastReason;  // wifi_err_reason_t of the last one
    volatile uint32_t valGen;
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

inline bool settingsValConfigured(const UserSettings &s) {
    return s.riotName[0] != '\0' && s.riotTag[0] != '\0' && s.apiKey[0] != '\0';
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

inline bool validRegion(const char *r) {
    if (!r) return false;
    static const char *const REGIONS[] = {"eu", "na", "ap", "kr", "latam", "br"};
    for (const char *ok : REGIONS)
        if (strcmp(r, ok) == 0) return true;
    return false;
}

inline bool validCryptoId(const char *id) {
    if (!id || !id[0]) return false;
    static const char *const IDS[] = {
        "BTC", "ETH", "SOL", "TON", "BNB", "XRP", "DOGE", "LTC",
        "ADA", "AVAX", "DOT", "LINK", "POL", "SUI", "ARB", "OP", "NEAR", "TRX"
    };
    for (const char *ok : IDS)
        if (strcmp(id, ok) == 0) return true;
    return false;
}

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
