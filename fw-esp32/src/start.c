// SPDX-License-Identifier: Apache-2.0
// Why the chip started (++last, and the log of events), and ++hang to try it. ESP-IDF tells the cause; a fault's address is
// taken on the way into its panic handler (the link has --wrap=esp_panic_handler, see CMakeLists.txt) into RTC memory,
// which a restart leaves alone.
#include "start.h"

#include <stdio.h>
#include <string.h>

#include "craft.h"
#include "esp_attr.h"
#include "esp_private/panic_internal.h"
#include "esp_system.h"
#include "log.h"
#if __XTENSA__
#include "xtensa_context.h"
#else
#include "riscv/rvruntime-frames.h"
#endif

#define MAGIC 0xfa017ed5u

static RTC_NOINIT_ATTR struct { uint32_t magic, pc, lr, check; } kept;
static struct { bool was; uint32_t pc, lr; } fault;
static esp_reset_reason_t reason;

// What RTC memory holds after power on is anything: a record counts only with its check word
static inline __attribute__((always_inline)) uint32_t check(void) { return ~(kept.magic ^ kept.pc ^ (kept.lr << 1 | kept.lr >> 31)); }

void __real_esp_panic_handler(panic_info_t *info);
void __wrap_esp_panic_handler(panic_info_t *info);
void IRAM_ATTR __wrap_esp_panic_handler(panic_info_t *info) {
    if (info->exception == PANIC_EXCEPTION_FAULT && info->frame && !(kept.magic == MAGIC && kept.check == check())) {
#if __XTENSA__
        const XtExcFrame *f = info->frame;
        kept.pc = (uint32_t)f->pc;
        kept.lr = ((uint32_t)f->a0 & 0x3fffffffu) | 0x40000000u;    // its top bits are the caller's register window
#else
        const RvExcFrame *f = info->frame;
        kept.pc = (uint32_t)f->mepc;
        kept.lr = (uint32_t)f->ra;
#endif
        kept.magic = MAGIC;
        kept.check = check();
    }
    __real_esp_panic_handler(info);
}

void start_read(void) {
    reason = esp_reset_reason();
    fault.was = reason == ESP_RST_PANIC && kept.magic == MAGIC && kept.check == check();
    fault.pc = kept.pc;
    fault.lr = kept.lr;
    kept.magic = 0;                                                 // of this start alone
#if CRAFT_LOG
    craft_log_type_t t = CRAFT_START_OTHER;
    uint32_t a = (uint32_t)reason, b = 0;
    if (fault.was) {
        t = CRAFT_START_FAULT;
        a = fault.pc;
        b = fault.lr;
    } else if (reason == ESP_RST_POWERON) t = CRAFT_START_POWER;
    else if (reason == ESP_RST_EXT) t = CRAFT_START_PIN;
    else if (reason == ESP_RST_SW || reason == ESP_RST_USB || reason == ESP_RST_JTAG) t = CRAFT_START_ASKED;
    else if (reason == ESP_RST_TASK_WDT || reason == ESP_RST_INT_WDT || reason == ESP_RST_WDT) t = CRAFT_START_WATCHDOG;
    if (t != CRAFT_START_OTHER && t != CRAFT_START_FAULT) a = 0;
    craft_log_start(t, a, b, t == CRAFT_START_POWER);
#endif
}

void start_say(void) {
    char b[120];
    const char *s = b;
    switch (reason) {
    case ESP_RST_POWERON: s = "power on, or the reset button (this chip does not tell them apart)"; break;
    case ESP_RST_EXT: s = "the reset pin"; break;
    case ESP_RST_SW: s = "a software reset (++rst or an update)"; break;
    case ESP_RST_PANIC:
        if (fault.was) snprintf(b, sizeof b, "a fault at 0x%08lx (lr 0x%08lx)", (unsigned long)fault.pc, (unsigned long)fault.lr);
        else s = "the program gave up (abort, or a failed check)";
        break;
    case ESP_RST_TASK_WDT: s = "the watchdog (the program stopped calling craft_poll)"; break;
    case ESP_RST_INT_WDT: s = "the watchdog of interrupts (they were held off too long)"; break;
    case ESP_RST_WDT: s = "a watchdog of the chip's own"; break;
    case ESP_RST_DEEPSLEEP: s = "waking from deep sleep"; break;
    case ESP_RST_BROWNOUT: s = "the supply dipped too low"; break;
    case ESP_RST_USB: s = "the computer's reset over USB"; break;
    case ESP_RST_JTAG: s = "a debugger's reset"; break;
    default: snprintf(b, sizeof b, "nothing it knows (ESP-IDF's cause %d)", (int)reason);
    }
    craft_reply("last start: ");
    craft_reply(s);
    craft_reply("\n");
}

void start_hang(const char *how) {
    static volatile uintptr_t nowhere;
    if (how && !strcmp(how, "fault")) *(volatile uint32_t *)nowhere = 0;    // a fault instead: ++last says where
    for (;;) {}                                                     // the task watchdog restarts the chip
}
