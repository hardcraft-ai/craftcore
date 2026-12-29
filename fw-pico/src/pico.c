// SPDX-License-Identifier: Apache-2.0
// The Pico's part of craftcore (common/platform.h): USB serial through the Pico SDK's stdio, the radio's links, the
// LED, the unique id, ++wifi, and the main loop's share of the housekeeping.
#include <stdio.h>
#include <string.h>

#include "craft.h"
#include "fw.h"
#include "hardware/sync.h"
#include "hardware/watchdog.h"
#if PICO_RP2040
#include "hardware/structs/vreg_and_chip_reset.h"
#else
#include "hardware/structs/powman.h"
#endif
#include "line.h"
#include "log.h"
#include "pico/bootrom.h"
#include "pico/stdlib.h"
#include "pico/unique_id.h"
#include "platform.h"
#if CRAFT_RADIO
#include "net.h"
#endif

// The board's LED: on a Pico W it sits on the radio chip, on a Pico at PICO_DEFAULT_LED_PIN.
// Some boards light it with a low pin (the green one of a Tiny 2040's three).
#if CRAFT_RADIO
void craft_led(bool on) { net_led(on); }
bool craft_led_state(void) { return net_led_state(); }
#elif defined(PICO_DEFAULT_LED_PIN)
#ifndef PICO_DEFAULT_LED_PIN_INVERTED
#define PICO_DEFAULT_LED_PIN_INVERTED 0
#endif
static bool led_on, led_ready;
void craft_led(bool on) {
    if (!led_ready) gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_put(PICO_DEFAULT_LED_PIN, on != PICO_DEFAULT_LED_PIN_INVERTED);
    if (!led_ready) { gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT); led_ready = true; }
    led_on = on;
}
bool craft_led_state(void) { return led_on; }
#else
void craft_led(bool on) { (void)on; }
bool craft_led_state(void) { return false; }
#endif

size_t craft_platform_uid(uint8_t *out, size_t max) {
    pico_unique_board_id_t id;
    pico_get_unique_board_id(&id);
    size_t n = PICO_UNIQUE_BOARD_ID_SIZE_BYTES < max ? PICO_UNIQUE_BOARD_ID_SIZE_BYTES : max;
    memcpy(out, id.id, n);
    return n;
}

// ---- why the chip started (++last)
// Every restart of the chip's own goes through the watchdog, the asked for ones too. Its scratch registers tell them
// apart: they keep over a restart what the RAM does not, as the bootloader runs in between, and power on or the RUN pin
// clears them. [7] says how the program ended, [5] and [6] have a fault's address and lr. The SDK has [4] (and all
// four for a restart to an address, which nothing here does), a test build's bootloader [0] to [3].
#define ENDED watchdog_hw->scratch[7]
#define ENDED_RUNNING 0xc7a5711eu   // it was running: so it hung
#define ENDED_ASKED   0xc7a5711fu   // ++rst, ++fw
#define ENDED_FAULT   0xc7a57120u

static uint32_t ended;
static bool start_by_watchdog, reboot_called;

#ifndef __riscv
#define CRAFT_FAULT_KEPT_ELSEWHERE
#define CRAFT_FAULT_HANDLER isr_hardfault
#define CRAFT_RAM_LOW ((const uint32_t *)SRAM_BASE)
#define CRAFT_RAM_HIGH ((const uint32_t *)SRAM_END)
static inline void fault_save(uint32_t pc, uint32_t lr) {
    watchdog_hw->scratch[5] = pc;
    watchdog_hw->scratch[6] = lr;
    ENDED = ENDED_FAULT;
}
static inline bool fault_load(uint32_t *pc, uint32_t *lr) {
    *pc = watchdog_hw->scratch[5];
    *lr = watchdog_hw->scratch[6];
    return start_by_watchdog && ended == ENDED_FAULT;
}
#include "fault.h"
#endif

static void start_cause_read(void) {
    ended = ENDED;
    start_by_watchdog = watchdog_hw->reason != 0;
    reboot_called = !watchdog_hw->scratch[4];                       // by the SDK's watchdog_reboot(); starting the watchdog sets it
#ifndef __riscv
    craft_fault_read();
#endif
    ENDED = ENDED_RUNNING;
}

static const char *start_cause(void) {
    if (start_by_watchdog) {
        if (ended == ENDED_RUNNING && !reboot_called) return "the watchdog (the program stopped calling craft_poll)";
        if (ended == ENDED_RUNNING || ended == ENDED_ASKED) return "a software reset (++rst, an update, or picotool)";
        return "a restart by another program (BOOTSEL, a debugger)";
    }
    if (ended) return "a debugger's reset";                         // power on and the RUN pin clear it
#if PICO_RP2040
    uint32_t r = vreg_and_chip_reset_hw->chip_reset;
    if (r & VREG_AND_CHIP_RESET_CHIP_RESET_HAD_PSM_RESTART_BITS) return "a debugger's reset";
    if (r & VREG_AND_CHIP_RESET_CHIP_RESET_HAD_RUN_BITS) return "the RUN pin";
    if (r & VREG_AND_CHIP_RESET_CHIP_RESET_HAD_POR_BITS) return "power on (or the supply dipped)";
#else
    uint32_t r = powman_hw->chip_reset;
    if (r & (POWMAN_CHIP_RESET_HAD_DP_RESET_REQ_BITS | POWMAN_CHIP_RESET_HAD_RESCUE_BITS)) return "a debugger's reset";
    if (r & POWMAN_CHIP_RESET_HAD_RUN_LOW_BITS) return "the RUN pin";
    if (r & (POWMAN_CHIP_RESET_HAD_POR_BITS | POWMAN_CHIP_RESET_HAD_BOR_BITS)) return "power on (or the supply dipped)";
#endif
    return "nothing it knows";
}

#if CRAFT_LOG
static void start_log(void) {
    const char *why = start_cause();
    craft_log_type_t t = CRAFT_START_OTHER;
    uint32_t a = 0, b = 0;
#ifndef __riscv
    if (fault_last.was) { t = CRAFT_START_FAULT; a = fault_last.pc; b = fault_last.lr; }
    else
#endif
    if (start_by_watchdog && ended == ENDED_RUNNING && !reboot_called) t = CRAFT_START_WATCHDOG;
    else if (start_by_watchdog || ended || strstr(why, "debugger")) t = CRAFT_START_ASKED;
    else if (strstr(why, "power on")) t = CRAFT_START_POWER;
    else if (strstr(why, "RUN pin")) t = CRAFT_START_PIN;
    // Power on and the RUN pin clear the word that counts starts
    craft_log_start(t, a, b, t == CRAFT_START_POWER);
}
#endif

// The program stops as a hung one would, for the watchdog to restart the chip
static void hang(const char *how, bool trusted) {
    if (!trusted) {
        craft_reply("error: only over USB or Bluetooth\n");
        return;
    }
    craft_reply("ok, hanging: the watchdog restarts the chip in 5 s\n");
    stdio_flush();
    sleep_ms(20);                                                   // the reply out
    save_and_disable_interrupts();
#ifndef __riscv
    if (how && !strcmp(how, "fault")) __asm volatile("udf #0");     // a fault instead: ++last says where
#else
    (void)how;
#endif
    for (;;) tight_loop_contents();
}

// The main loop would go on feeding the watchdog, so it does not go back there; the time lets USB send what is waiting
void craft_platform_reboot(void) {
    ENDED = ENDED_ASKED;
    watchdog_reboot(0, 0, 10);
    for (;;) tight_loop_contents();
}

uint32_t craft_ms(void) { return to_ms_since_boot(get_absolute_time()); }

const char craft_platform_help[] = 
    "++wifi [ssid password | off]  ++last (why it started)  ++hang [fault] (stop, for the watchdog to restart it)  "
    "++bootsel (restart into the Pico's own USB drive)  ";

#if CRAFT_RADIO
static void wifi(const char *a, bool trusted) {
    char b[192];
    if (a && !trusted) {
        craft_reply("error: Wi-Fi settings can only be changed over USB or Bluetooth\n");
        return;
    }
    if (a) {
        // "++wifi off" forgets the network; otherwise the first word is the name, the rest the password
        char ssid[33] = "", pass[64] = "";
        if (strcmp(a, "off") != 0) {
            // ssid is the first word, or a quoted name when it contains spaces: ++wifi "My Net" password
            const char *s = a, *e;
            if (*s == '"') { s++; e = strchr(s, '"'); if (!e) e = s + strlen(s); }
            else { e = strchr(s, ' '); if (!e) e = s + strlen(s); }
            size_t n = (size_t)(e - s);
            if (n >= sizeof ssid) n = sizeof ssid - 1;
            memcpy(ssid, s, n);
            const char *p = *e == '"' ? e + 1 : e;
            while (*p == ' ') p++;
            strncpy(pass, p, sizeof pass - 1);
        }
        bool ok = net_set_wifi(ssid, pass);
        memset(pass, 0, sizeof pass);
        if (!ok) { craft_reply("error: could not store the network settings\n"); return; }
    }
    net_status(b, sizeof b);
    craft_reply(b);
}
#endif

bool craft_platform_command(const char *line, bool trusted) {
    const char *a;
    if (craft_is_cmd(line, "last", &a)) {
        craft_reply("last start: ");
#ifndef __riscv
        if (!craft_fault_say())
#endif
            craft_reply(start_cause());
        craft_reply("\n");
        return true;
    }
    if (craft_is_cmd(line, "hang", &a)) {
        hang(a, trusted);
        return true;
    }
    if (craft_is_cmd(line, "bootsel", &a)) {
        if (!trusted) { craft_reply("error: over USB or Bluetooth only\n"); return true; }
        craft_reply("ok, the Pico's drive comes up in a moment\n");
        sleep_ms(100);
        reset_usb_boot(0, 0);
    }
    if (!craft_is_cmd(line, "wifi", &a)) return false;
#if CRAFT_RADIO
    wifi(a, trusted);
#else
    (void)trusted;
    craft_reply("no radio on this board\n");
#endif
    return true;
}

static void usb_sink(const void *data, size_t n) {
    const char *p = data;
    for (size_t i = 0; i < n; i++) putchar_raw(p[i]);
    stdio_flush();
}

void craft_init(const craft_device_t *device) {
    start_cause_read();
    craft_set_device(device);
    stdio_init_all();
#if CRAFT_LOG
    start_log();
#endif
#if CRAFT_RADIO
    net_init();
#endif
    watchdog_enable(5000, true);
}

void craft_poll(void) {
    static craft_input_t usb_in = { .sink = usb_sink, .trusted = true };
    // Not fed once the SDK's watchdog_reboot() was called (picotool reboot, a program's own): the restart is to come
    if (watchdog_hw->scratch[4]) watchdog_update();
#if CRAFT_LOG
    craft_log_poll();
#endif
#if CRAFT_RADIO
    net_poll();
#endif
    fw_poll();
    // Everything that has arrived is taken at once: a firmware update sends long lines
    for (int c = getchar_timeout_us(CRAFT_RADIO ? 1000 : 100); c != PICO_ERROR_TIMEOUT; c = getchar_timeout_us(0)) craft_feed(&usb_in, c);
}
