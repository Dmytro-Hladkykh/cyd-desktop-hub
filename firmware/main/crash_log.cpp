#include "crash_log.h"
#include "config.h"
#include <cJSON.h>
#include <cstdio>
#include <cstring>
#include <esp_attr.h>
#include <esp_debug_helpers.h>
#include <esp_log.h>
#include <esp_private/panic_internal.h>
#include <esp_rom_sys.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <nvs.h>
#include <xtensa/xtensa_context.h>

namespace {

const char *TAG = "crash";
const uint32_t PANIC_MAGIC = 0x43524831;  // "CRH1"
const int BT_DEPTH = 10;
const char *const NVS_NS = "crash";

struct PanicRecord {
    uint32_t magic;
    uint32_t pc;
    uint32_t excvaddr;
    uint32_t exccause;
    int64_t uptimeUs;
    uint8_t exception;
    uint8_t depth;
    uint32_t bt[BT_DEPTH];
    char task[2][12];
};
RTC_NOINIT_ATTR PanicRecord s_panic;

struct CrashInfo {
    uint8_t version;
    char reason[12];
    char exc[24];
    char fw[16];
    uint32_t pc;
    uint32_t addr;
    uint32_t uptimeS;
    uint8_t depth;
    uint32_t bt[BT_DEPTH];
    char task[2][12];
};
const uint8_t CRASH_INFO_VERSION = 2;

const uint8_t EXC_RESTART_BASE = 0xF0;
const char *const RESTART_NAMES[] = {"wifi_offline"};
const uint8_t RESTART_COUNT = sizeof(RESTART_NAMES) / sizeof(RESTART_NAMES[0]);

char s_reset[12] = "";
uint32_t s_count = 0;
CrashInfo s_last;
bool s_hasLast = false;

inline uint32_t IRAM_ATTR stackPc(uint32_t pc) {
    if (pc & 0x80000000) pc = (pc & 0x3fffffff) | 0x40000000;
    return pc - 3;
}

const char *resetName(esp_reset_reason_t r) {
    switch (r) {
        case ESP_RST_POWERON:   return "poweron";
        case ESP_RST_EXT:       return "external";
        case ESP_RST_SW:        return "software";
        case ESP_RST_PANIC:     return "panic";
        case ESP_RST_INT_WDT:   return "int_wdt";
        case ESP_RST_TASK_WDT:  return "task_wdt";
        case ESP_RST_WDT:       return "wdt";
        case ESP_RST_DEEPSLEEP: return "deepsleep";
        case ESP_RST_BROWNOUT:  return "brownout";
        case ESP_RST_SDIO:      return "sdio";
        default:                return "unknown";
    }
}

const char *excName(uint32_t cause) {
    switch (cause) {
        case 0:  return "IllegalInstruction";
        case 2:  return "InstructionFetchError";
        case 3:  return "LoadStoreError";
        case 6:  return "IntegerDivideByZero";
        case 9:  return "LoadStoreAlignment";
        case 20: return "InstFetchProhibited";
        case 28: return "LoadProhibited";
        case 29: return "StoreProhibited";
        default: return nullptr;
    }
}

void describeException(const PanicRecord &p, char *out, size_t cap) {
    switch (p.exception) {
        case PANIC_EXCEPTION_IWDT:  strlcpy(out, "int_wdt", cap); return;
        case PANIC_EXCEPTION_TWDT:  strlcpy(out, "task_wdt", cap); return;
        case PANIC_EXCEPTION_ABORT: strlcpy(out, "abort", cap); return;
        case PANIC_EXCEPTION_DEBUG: strlcpy(out, "debug", cap); return;
        default: break;
    }
    const char *n = excName(p.exccause);
    if (n) strlcpy(out, n, cap);
    else snprintf(out, cap, "exccause %lu", (unsigned long)p.exccause);
}

void printLast() {
    ESP_LOGW(TAG, "%lu abnormal restart(s); last: %s %s, fw %s, uptime %lus",
             (unsigned long)s_count, s_last.reason, s_last.exc, s_last.fw, (unsigned long)s_last.uptimeS);
    if (s_last.depth) {
        ESP_LOGW(TAG, "PC 0x%08lx, addr 0x%08lx", (unsigned long)s_last.pc, (unsigned long)s_last.addr);
        char bt[BT_DEPTH * 11 + 1] = "";
        size_t pos = 0;
        for (uint8_t i = 0; i < s_last.depth && i < BT_DEPTH; ++i) {
            pos += (size_t)snprintf(bt + pos, sizeof(bt) - pos, "%s0x%08lx", i ? " " : "",
                                    (unsigned long)s_last.bt[i]);
        }
        ESP_LOGW(TAG, "backtrace: %s", bt);
    }
}

}  // namespace

extern "C" void __real_esp_panic_handler(panic_info_t *info);

extern "C" void IRAM_ATTR __wrap_esp_panic_handler(panic_info_t *info) {
    static bool inWrap = false;
    if (inWrap) {
        __real_esp_panic_handler(info);
        return;
    }
    inWrap = true;
    s_panic.magic = 0;
    s_panic.exception = g_panic_abort ? (uint8_t)PANIC_EXCEPTION_ABORT : (uint8_t)info->exception;
    s_panic.uptimeUs = esp_timer_get_time();
    s_panic.pc = 0;
    s_panic.excvaddr = 0;
    s_panic.exccause = 0xffffffff;
    s_panic.depth = 0;
    for (int core = 0; core < 2; ++core) s_panic.task[core][0] = '\0';
    const XtExcFrame *f = (const XtExcFrame *)info->frame;
    if (f) {
        s_panic.pc = (uint32_t)f->pc;
        s_panic.excvaddr = (uint32_t)f->excvaddr;
        s_panic.exccause = (uint32_t)f->exccause;
        esp_backtrace_frame_t fr = {};
        fr.pc = (uint32_t)f->pc;
        fr.sp = (uint32_t)f->a1;
        fr.next_pc = (uint32_t)f->a0;
        s_panic.bt[s_panic.depth++] = fr.pc;
        while (s_panic.depth < BT_DEPTH && fr.next_pc != 0 && esp_backtrace_get_next_frame(&fr)) {
            s_panic.bt[s_panic.depth++] = stackPc(fr.pc);
        }
    }
    s_panic.magic = PANIC_MAGIC;
    __real_esp_panic_handler(info);
}

void crashLogBegin() {
    esp_reset_reason_t r = esp_reset_reason();
    strlcpy(s_reset, resetName(r), sizeof(s_reset));
    bool panicKind = r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT;
    bool forced = r == ESP_RST_SW && s_panic.magic == PANIC_MAGIC && s_panic.exception >= EXC_RESTART_BASE &&
                  s_panic.exception < EXC_RESTART_BASE + RESTART_COUNT;
    bool abnormal = panicKind || forced || r == ESP_RST_BROWNOUT;

    nvs_handle_t h = 0;
    if (abnormal && nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        memset(&s_last, 0, sizeof(s_last));
        s_last.version = CRASH_INFO_VERSION;
        strlcpy(s_last.reason, s_reset, sizeof(s_last.reason));
        strlcpy(s_last.fw, FW_VERSION, sizeof(s_last.fw));
        strlcpy(s_last.exc, r == ESP_RST_BROWNOUT ? "brownout" : "unknown", sizeof(s_last.exc));
        if (forced) {
            strlcpy(s_last.reason, "watchdog", sizeof(s_last.reason));
            strlcpy(s_last.exc, RESTART_NAMES[s_panic.exception - EXC_RESTART_BASE], sizeof(s_last.exc));
            s_last.uptimeS = s_panic.uptimeUs > 0 ? (uint32_t)(s_panic.uptimeUs / 1000000LL) : 0;
        } else if (panicKind && s_panic.magic == PANIC_MAGIC && s_panic.depth <= BT_DEPTH) {
            describeException(s_panic, s_last.exc, sizeof(s_last.exc));
            s_last.pc = s_panic.pc;
            s_last.addr = s_panic.excvaddr;
            s_last.uptimeS = s_panic.uptimeUs > 0 ? (uint32_t)(s_panic.uptimeUs / 1000000LL) : 0;
            s_last.depth = s_panic.depth;
            memcpy(s_last.bt, s_panic.bt, sizeof(uint32_t) * s_panic.depth);
            for (int core = 0; core < 2; ++core) {
                memcpy(s_last.task[core], s_panic.task[core], sizeof(s_last.task[core]));
                s_last.task[core][sizeof(s_last.task[core]) - 1] = '\0';
            }
        }
        uint32_t prev = 0;
        nvs_get_u32(h, "count", &prev);
        s_count = prev + 1;
        nvs_set_u32(h, "count", s_count);
        nvs_set_blob(h, "last", &s_last, sizeof(s_last));
        nvs_commit(h);
        nvs_close(h);
        s_hasLast = true;
    } else if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u32(h, "count", &s_count);
        size_t len = sizeof(s_last);
        s_hasLast = nvs_get_blob(h, "last", &s_last, &len) == ESP_OK && len == sizeof(s_last) &&
                    s_last.version == CRASH_INFO_VERSION;
        nvs_close(h);
    }
    s_panic.magic = 0;

    ESP_LOGI(TAG, "reset reason: %s", s_reset);
    if (s_hasLast) printLast();
}

void crashLogRestart(CrashRestart why) {
    uint8_t idx = (uint8_t)why;
    if (idx >= RESTART_COUNT) idx = 0;
    memset(&s_panic, 0, sizeof(s_panic));
    s_panic.exception = (uint8_t)(EXC_RESTART_BASE + idx);
    s_panic.uptimeUs = esp_timer_get_time();
    s_panic.magic = PANIC_MAGIC;
    esp_rom_printf("[crash] restarting: %s\n", RESTART_NAMES[idx]);
    esp_restart();
}

void crashLogClear() {
    nvs_handle_t h = 0;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
    s_count = 0;
    s_hasLast = false;
}

void crashLogToJson(cJSON *o) {
    if (!o) return;
    cJSON_AddStringToObject(o, "reset", s_reset);
    cJSON_AddNumberToObject(o, "crashes", s_count);
    if (!s_hasLast) return;
    cJSON *l = cJSON_AddObjectToObject(o, "last");
    if (!l) return;
    cJSON_AddStringToObject(l, "reason", s_last.reason);
    cJSON_AddStringToObject(l, "exc", s_last.exc);
    cJSON_AddStringToObject(l, "fw", s_last.fw);
    cJSON_AddNumberToObject(l, "uptime", s_last.uptimeS);
    if (!s_last.depth) return;

    char hex[12];
    snprintf(hex, sizeof(hex), "0x%08lx", (unsigned long)s_last.pc);
    cJSON_AddStringToObject(l, "pc", hex);
    snprintf(hex, sizeof(hex), "0x%08lx", (unsigned long)s_last.addr);
    cJSON_AddStringToObject(l, "addr", hex);

    char bt[BT_DEPTH * 11 + 1] = "";
    size_t pos = 0;
    for (uint8_t i = 0; i < s_last.depth && i < BT_DEPTH; ++i) {
        pos += (size_t)snprintf(bt + pos, sizeof(bt) - pos, "%s0x%08lx", i ? " " : "",
                                (unsigned long)s_last.bt[i]);
    }
    cJSON_AddStringToObject(l, "bt", bt);
    cJSON *tasks = cJSON_AddArrayToObject(l, "tasks");
    if (tasks) {
        cJSON_AddItemToArray(tasks, cJSON_CreateString(s_last.task[0]));
        cJSON_AddItemToArray(tasks, cJSON_CreateString(s_last.task[1]));
    }
}
