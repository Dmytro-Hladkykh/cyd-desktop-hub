#include "crash_log.h"
#include "config.h"
#include <Arduino.h>
#include <Preferences.h>
#include <esp_attr.h>
#include <esp_debug_helpers.h>
#include <esp_private/panic_internal.h>
#include <esp_rom_sys.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <xtensa/xtensa_context.h>

namespace {

const uint32_t PANIC_MAGIC = 0x43524831;  // "CRH1"
const int BT_DEPTH = 10;
const char *const NVS_NS = "crash";

// Written by the panic handler, read on the next boot. RTC_NOINIT memory keeps its
// contents across a software or watchdog restart; after power-on it is garbage,
// which the magic and the reset reason filter out.
struct PanicRecord {
    uint32_t magic;
    uint32_t pc;
    uint32_t excvaddr;
    uint32_t exccause;
    int64_t uptimeUs;
    uint8_t exception;  // panic_exception_t
    uint8_t depth;
    uint32_t bt[BT_DEPTH];
    char task[2][12];  // task running on each core
};
RTC_NOINIT_ATTR PanicRecord s_panic;

// What NVS keeps about the last abnormal restart.
struct CrashInfo {
    uint8_t version;
    char reason[12];  // panic, task_wdt, int_wdt, wdt, brownout
    char exc[24];     // LoadProhibited, abort, ...
    char fw[16];
    uint32_t pc;
    uint32_t addr;
    uint32_t uptimeS;  // 0 when unknown
    uint8_t depth;
    uint32_t bt[BT_DEPTH];
    char task[2][12];
};
const uint8_t CRASH_INFO_VERSION = 2;

// Deliberate restarts recorded by crashLogRestart(); stored in PanicRecord::exception
// above the panic_exception_t range.
const uint8_t EXC_RESTART_BASE = 0xF0;
const char *const RESTART_NAMES[] = {"web_hang", "wifi_offline"};
const uint8_t RESTART_COUNT = sizeof(RESTART_NAMES) / sizeof(RESTART_NAMES[0]);

char s_reset[12] = "";
uint32_t s_count = 0;
CrashInfo s_last;
bool s_hasLast = false;

// Same adjustment as esp_cpu_process_stack_pc(): return addresses carry the window
// size in the top bits and point after the call instruction.
inline uint32_t IRAM_ATTR stackPc(uint32_t pc) {
    if (pc & 0x80000000) pc = (pc & 0x3fffffff) | 0x40000000;
    return pc - 3;
}

const char *resetName(esp_reset_reason_t r) {
    switch (r) {
        case ESP_RST_POWERON: return "poweron";
        case ESP_RST_EXT: return "external";
        case ESP_RST_SW: return "software";
        case ESP_RST_PANIC: return "panic";
        case ESP_RST_INT_WDT: return "int_wdt";
        case ESP_RST_TASK_WDT: return "task_wdt";
        case ESP_RST_WDT: return "wdt";
        case ESP_RST_DEEPSLEEP: return "deepsleep";
        case ESP_RST_BROWNOUT: return "brownout";
        case ESP_RST_SDIO: return "sdio";
        default: return "unknown";
    }
}

const char *excName(uint32_t cause) {
    switch (cause) {
        case 0: return "IllegalInstruction";
        case 2: return "InstructionFetchError";
        case 3: return "LoadStoreError";
        case 6: return "IntegerDivideByZero";
        case 9: return "LoadStoreAlignment";
        case 20: return "InstFetchProhibited";
        case 28: return "LoadProhibited";
        case 29: return "StoreProhibited";
        default: return nullptr;
    }
}

void describeException(const PanicRecord &p, char *out, size_t cap) {
    switch (p.exception) {
        case PANIC_EXCEPTION_IWDT: strlcpy(out, "int_wdt", cap); return;
        case PANIC_EXCEPTION_TWDT: strlcpy(out, "task_wdt", cap); return;
        case PANIC_EXCEPTION_ABORT: strlcpy(out, "abort", cap); return;
        case PANIC_EXCEPTION_DEBUG: strlcpy(out, "debug", cap); return;
        default: break;
    }
    const char *n = excName(p.exccause);
    if (n) strlcpy(out, n, cap);
    else snprintf(out, cap, "exccause %lu", (unsigned long)p.exccause);
}

void printLast() {
    Serial.printf("[crash] %lu abnormal restart(s); last: %s %s, fw %s, uptime %lus\n", (unsigned long)s_count,
                  s_last.reason, s_last.exc, s_last.fw, (unsigned long)s_last.uptimeS);
    if (s_last.depth)
        Serial.printf("[crash] PC 0x%08lx, addr 0x%08lx\n", (unsigned long)s_last.pc, (unsigned long)s_last.addr);
    if (s_last.task[0][0] || s_last.task[1][0])
        Serial.printf("[crash] tasks: core0 %s, core1 %s\n", s_last.task[0], s_last.task[1]);
    if (s_last.depth) {
        Serial.print("[crash] backtrace:");
        for (uint8_t i = 0; i < s_last.depth; ++i) Serial.printf(" 0x%08lx", (unsigned long)s_last.bt[i]);
        Serial.println();
    }
}

}  // namespace

extern "C" void __real_esp_panic_handler(panic_info_t *info);

// Runs with interrupts off and possibly with the flash cache disabled: IRAM code,
// RTC memory and IRAM-safe helpers only. Avoid 64-bit division (__divdi3 lives in Flash).
extern "C" void IRAM_ATTR __wrap_esp_panic_handler(panic_info_t *info) {
    static bool inWrap = false;
    if (inWrap) {
        __real_esp_panic_handler(info);
        return;
    }
    inWrap = true;
    s_panic.magic = 0;
    // abort() (task watchdog, failed assert) reaches here as a StoreProhibited fault
    // from a deliberate write to address 0; IDF marks it with g_panic_abort.
    s_panic.exception = g_panic_abort ? (uint8_t)PANIC_EXCEPTION_ABORT : (uint8_t)info->exception;
    s_panic.uptimeUs = esp_timer_get_time();
    s_panic.pc = 0;
    s_panic.excvaddr = 0;
    s_panic.exccause = 0xffffffff;
    s_panic.depth = 0;
    for (int core = 0; core < 2; ++core) {
        TaskHandle_t h = xTaskGetCurrentTaskHandleForCPU(core);
        const char *n = h ? pcTaskGetName(h) : nullptr;
        size_t i = 0;
        for (; n && n[i] && i + 1 < sizeof(s_panic.task[core]); ++i) s_panic.task[core][i] = n[i];
        s_panic.task[core][i] = '\0';
    }
    const XtExcFrame *f = (const XtExcFrame *)info->frame;
    if (f) {
        s_panic.pc = (uint32_t)f->pc;
        s_panic.excvaddr = (uint32_t)f->excvaddr;
        s_panic.exccause = (uint32_t)f->exccause;
        esp_backtrace_frame_t fr = {};
        fr.pc = (uint32_t)f->pc;
        fr.sp = (uint32_t)f->a1;
        fr.next_pc = (uint32_t)f->a0;
        // Frame 0 is EPC1 (exact faulting instruction, not a call return address)
        s_panic.bt[s_panic.depth++] = fr.pc;
        while (s_panic.depth < BT_DEPTH && fr.next_pc != 0 && esp_backtrace_get_next_frame(&fr))
            s_panic.bt[s_panic.depth++] = stackPc(fr.pc);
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

    Preferences p;
    if (abnormal && p.begin(NVS_NS, false)) {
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
            s_last.pc = s_panic.pc;  // as the serial dump prints it ("PC : ...")
            s_last.addr = s_panic.excvaddr;
            s_last.uptimeS = s_panic.uptimeUs > 0 ? (uint32_t)(s_panic.uptimeUs / 1000000LL) : 0;
            s_last.depth = s_panic.depth;
            memcpy(s_last.bt, s_panic.bt, sizeof(uint32_t) * s_panic.depth);
            for (int core = 0; core < 2; ++core) {
                memcpy(s_last.task[core], s_panic.task[core], sizeof(s_last.task[core]));
                s_last.task[core][sizeof(s_last.task[core]) - 1] = '\0';
            }
        }
        s_count = p.getUInt("count", 0) + 1;
        p.putUInt("count", s_count);
        p.putBytes("last", &s_last, sizeof(s_last));
        p.end();
        s_hasLast = true;
    } else if (p.begin(NVS_NS, true)) {
        s_count = p.getUInt("count", 0);
        s_hasLast = p.getBytes("last", &s_last, sizeof(s_last)) == sizeof(s_last) &&
                    s_last.version == CRASH_INFO_VERSION;
        p.end();
    }
    s_panic.magic = 0;

    Serial.printf("[boot] reset reason: %s\n", s_reset);
    if (s_hasLast) printLast();
}

void crashLogRestart(CrashRestart why) {
    uint8_t idx = (uint8_t)why;
    if (idx >= RESTART_COUNT) idx = 0;
    memset(&s_panic, 0, sizeof(s_panic));
    s_panic.exception = (uint8_t)(EXC_RESTART_BASE + idx);
    s_panic.uptimeUs = esp_timer_get_time();
    s_panic.magic = PANIC_MAGIC;
    // Use lock-free ROM printf (never Serial.flush, which can deadlock if loopTask hung in UART)
    esp_rom_printf("[crash] restarting: %s\n", RESTART_NAMES[idx]);
    esp_restart();
}

void crashLogClear() {
    Preferences p;
    if (p.begin(NVS_NS, false)) {
        p.clear();
        p.end();
    }
    s_count = 0;
    s_hasLast = false;
}

void crashLogToJson(JsonObject o) {
    char hex[12];
    o["reset"] = s_reset;
    o["crashes"] = s_count;
    if (!s_hasLast) return;
    JsonObject l = o["last"].to<JsonObject>();
    l["reason"] = s_last.reason;
    l["exc"] = s_last.exc;
    l["fw"] = s_last.fw;
    l["uptime"] = s_last.uptimeS;
    if (!s_last.depth) return;  // brownout or a deliberate restart: no CPU state
    snprintf(hex, sizeof(hex), "0x%08lx", (unsigned long)s_last.pc);
    l["pc"] = hex;
    snprintf(hex, sizeof(hex), "0x%08lx", (unsigned long)s_last.addr);
    l["addr"] = hex;
    char bt[BT_DEPTH * 11 + 1];
    size_t pos = 0;
    bt[0] = '\0';
    for (uint8_t i = 0; i < s_last.depth && i < BT_DEPTH; ++i) {
        pos += (size_t)snprintf(bt + pos, sizeof(bt) - pos, "%s0x%08lx", i ? " " : "", (unsigned long)s_last.bt[i]);
    }
    l["bt"] = bt;
    JsonArray tasks = l["tasks"].to<JsonArray>();
    tasks.add(s_last.task[0]);
    tasks.add(s_last.task[1]);
}
