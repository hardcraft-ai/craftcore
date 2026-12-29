// SPDX-License-Identifier: Apache-2.0
// The nRF52's part of craftcore (common/platform.h): time, the watchdog, the unique id, the LED, ++uf2 and ++fw,
// and the USB serial port as a link of the line protocol. On a board without USB (CRAFT_UART: the nRF52832 of the
// nRF52 DK) the link is a UART instead, and the program goes in through the debug port, so there is no ++uf2. The
// application core of an nRF5340 (the nRF5340 DK) has USB but no bootloader (CRAFT_UF2 0), and no radio of its
// own: that is on the network core.
//
// The core runs at 64 MHz; USB takes its clock from the crystal, which TinyUSB starts; with a UART the crystal is
// started here, as the UART's baud rate wants it. The watchdog runs from the
// start and is fed in craft_poll(), so a device that stops calling it restarts within five seconds.
#include <string.h>

#include "craft.h"
#include "fault.h"
#include "line.h"
#include "log.h"
#include "nrf52.h"
#include "platform.h"
#if CRAFT_BLE
#include "craft_ble.h"
#include "nrf_sdm.h"
#endif
#if CRAFT_ESB
#include "esb.h"
#endif

static volatile uint32_t ms;
void SysTick_Handler(void) { ms++; }
uint32_t craft_ms(void) { return ms; }

static void wait_ms(uint32_t n) {
    uint32_t t = ms;
    while (ms - t < n) {}
}

static void clock_init(void) {
    SysTick->LOAD = SystemCoreClock / 1000 - 1;
    SysTick->VAL = 0;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_TICKINT_Msk | SysTick_CTRL_ENABLE_Msk;
    NVIC_SetPriority(SysTick_IRQn, 6);  // below the SoftDevice's own priorities
}

// ---- why the chip started (++last): the reset reasons, read once and cleared for the next start. No reason is power on.
// The UF2 bootloader leaves them as they are; Nordic's SystemInit() clears the pin's one on some chips (erratum 136).

#ifdef NRF5340_XXAA_APPLICATION
#define REASONS NRF_RESET->RESETREAS
#define PIN_CLEARS_RAM true             // measured: after the reset pin every part of the RAM reads as after power on
#define REASON_PIN RESET_RESETREAS_RESETPIN_Msk
#define REASON_WDT (RESET_RESETREAS_DOG0_Msk | RESET_RESETREAS_DOG1_Msk)
#define REASON_SOFT RESET_RESETREAS_SREQ_Msk
#define REASON_LOCKUP RESET_RESETREAS_LOCKUP_Msk
#else
#define REASONS NRF_POWER->RESETREAS
#define PIN_CLEARS_RAM CRAFT_UART        // an nRF52832's too, once the pin has been low for some milliseconds; an nRF52840's stays
#define REASON_PIN POWER_RESETREAS_RESETPIN_Msk
#define REASON_WDT POWER_RESETREAS_DOG_Msk
#define REASON_SOFT POWER_RESETREAS_SREQ_Msk
#define REASON_LOCKUP POWER_RESETREAS_LOCKUP_Msk
#endif

static uint32_t start_flags;

static void start_cause_read(void) {
    craft_fault_read();
    start_flags = REASONS;
    REASONS = start_flags;                                          // written as 1 to clear
#if CRAFT_LOG
    if (start_flags & REASON_WDT) {
        if (fault_last.was) craft_log_start(CRAFT_START_FAULT, fault_last.pc, fault_last.lr, false);
        else craft_log_start(CRAFT_START_WATCHDOG, 0, 0, false);
    } else if (start_flags & REASON_LOCKUP) craft_log_start(CRAFT_START_OTHER, start_flags, 0, false);
    else if (start_flags & REASON_SOFT) craft_log_start(CRAFT_START_ASKED, 0, 0, false);
    else if (start_flags & REASON_PIN) craft_log_start(CRAFT_START_PIN, 0, 0, PIN_CLEARS_RAM);
    else if (start_flags) craft_log_start(CRAFT_START_OTHER, start_flags, 0, false);
    else craft_log_start(CRAFT_START_POWER, 0, 0, true);
#endif
}

static const char *start_cause(void) {
    if (start_flags & REASON_WDT) return "the watchdog (the program stopped calling craft_poll)";
    if (start_flags & REASON_LOCKUP) return "a lockup (a fault inside a fault)";
    if (start_flags & REASON_SOFT) return "a software reset (++rst, the bootloader, or a debugger)";
    if (start_flags & REASON_PIN) return "the reset pin (the button)";
    if (start_flags) return "a wake from system off, or a debugger";
    return "power on (or the supply dipped)";
}

// The watchdog counts on the 32.768 kHz clock, which it starts by itself. It keeps running while the core sleeps and
// pauses while a debugger halts it. Once started only a reset stops it.
static void watchdog_init(void) {
    if (CRAFT_WDT->RUNSTATUS) return;   // still running from before a soft restart: it keeps its settings
    CRAFT_WDT->CONFIG = WDT_CONFIG_SLEEP_Run << WDT_CONFIG_SLEEP_Pos | WDT_CONFIG_HALT_Pause << WDT_CONFIG_HALT_Pos;
    CRAFT_WDT->CRV = 5 * 32768;         // 5 s
    CRAFT_WDT->RREN = WDT_RREN_RR0_Msk;
    CRAFT_WDT->TASKS_START = 1;
}
static inline void watchdog_feed(void) { CRAFT_WDT->RR[0] = WDT_RR_RR_Reload; }

size_t craft_platform_uid(uint8_t *out, size_t max) {
    uint32_t id[2] = { CRAFT_DEVICEID[1], CRAFT_DEVICEID[0] };
    uint8_t b[8];
    for (int i = 0; i < 8; i++) b[i] = (uint8_t)(id[i / 4] >> (24 - 8 * (i % 4)));
    size_t n = max < 8 ? max : 8;
    memcpy(out, b, n);
    return n;
}

static void __attribute__((noreturn)) restart(uint8_t boot) {
#if CRAFT_UART
    uart_flush();
#else
    usb_disconnect();                   // the host sees the port go before the next device comes
#endif
    wait_ms(50);
#if CRAFT_BLE
    if (ble_enabled()) sd_softdevice_disable();     // POWER is the program's again
#endif
#if CRAFT_UF2
    NRF_POWER->GPREGRET = boot;
#else
    (void)boot;
#endif
    NVIC_SystemReset();
}

void craft_platform_reboot(void) { restart(BOOT_SKIP); }

// ---- LED: CRAFT_LED in the build gives its port, pin and whether it lights low

#ifdef CRAFT_LED_PIN
static bool led_on, led_ready;
void craft_led(bool on) {
    if (!led_ready) {
        CRAFT_LED_PORT->PIN_CNF[CRAFT_LED_PIN] = GPIO_PIN_CNF_DIR_Output << GPIO_PIN_CNF_DIR_Pos |
                                                 GPIO_PIN_CNF_INPUT_Disconnect << GPIO_PIN_CNF_INPUT_Pos;
        led_ready = true;
    }
#ifdef CRAFT_LED_LOW
    bool level = !on;
#else
    bool level = on;
#endif
    if (level) CRAFT_LED_PORT->OUTSET = 1u << CRAFT_LED_PIN;
    else CRAFT_LED_PORT->OUTCLR = 1u << CRAFT_LED_PIN;
    led_on = on;
}
bool craft_led_state(void) { return led_on; }
#else
void craft_led(bool on) { (void)on; }
bool craft_led_state(void) { return false; }
#endif

// ---- ++uf2: into the bootloader, with its drive

#if CRAFT_UF2
static void __attribute__((noreturn)) to_bootloader(void) {
    uint32_t t = ms;
    while (ms - t < 100) usb_poll();    // the reply leaves first
    restart(BOOT_UF2);
}
#endif

const char craft_platform_help[] =
                                   "++last (why it started)  ++hang [fault] (stop, for the watchdog to restart it)  "
#if CRAFT_UF2
                                   "++uf2 (restart into the bootloader: its drive takes a .uf2)  "
#endif
#if CRAFT_BLE
                                   "++ble [forget] (Bluetooth's state; forget the paired peers)  "
#endif
#if CRAFT_ESB
                                   "++radio [help|set|listen|send] (packets as an nRF24L01+ sends them)  "
#endif
                                   "";

bool craft_platform_command(const char *line, bool trusted) {
    const char *a;
    if (craft_is_cmd(line, "last", &a)) {
        craft_reply("last start: ");
        if (!(start_flags & REASON_WDT) || !craft_fault_say()) craft_reply(start_cause());
        craft_reply("\n");
        return true;
    }
    if (craft_is_cmd(line, "hang", &a)) {
        // for tests of the watchdog: the program stops as a hung one would, and the chip starts again in 5 s
        if (!trusted) { craft_reply("error: only over USB or an encrypted link\n"); return true; }
        craft_reply("ok, hanging: the watchdog restarts the chip in 5 s\n");
        uint32_t t = ms;
#if !CRAFT_UART
        while (ms - t < 50) usb_poll();                             // the reply out
#else
        while (ms - t < 50) {}
#endif
        if (a && !strcmp(a, "fault")) __asm volatile("udf #0");     // a fault instead: ++last says where
        __disable_irq();
        for (;;) {}
    }
#if CRAFT_UF2
    if (craft_is_cmd(line, "uf2", &a)) {
        if (!trusted) { craft_reply("error: over USB only\n"); return true; }
        craft_reply("ok, the board's drive comes up in a moment\n");
        to_bootloader();
    }
#endif
#if CRAFT_BLE
    if (craft_is_cmd(line, "ble", &a)) {
        char s[160];
        if (a && strcmp(a, "forget") == 0) {
            if (!trusted) craft_reply("error: only over USB or an encrypted link\n");
            else { ble_forget(); craft_reply("ok, every paired peer is forgotten: each pairs again\n"); }
            return true;
        }
        ble_status(s, sizeof s);
        craft_reply(s);
        return true;
    }
#endif
#if CRAFT_ESB
    if (craft_is_cmd(line, "radio", &a)) {
        esb_command(a);
        return true;
    }
#endif
    if (craft_is_cmd(line, "wifi", &a)) {
        craft_reply("no Wi-Fi on this board\n");
        return true;
    }
    return false;
}

// ++fw: no update bootloader of craftcore's own here yet; the way in is the board's UF2 bootloader
void fw_command(const char *args, bool trusted, void (*reply)(const char *)) {
    (void)args;
    (void)trusted;
#if !CRAFT_UF2
    reply("fw-nrf52 " CRAFT_VERSION " (" CRAFT_TARGET "), no update bootloader on this board: a program goes in through the debug port\n");
#else
    reply("fw-nrf52 " CRAFT_VERSION " (" CRAFT_TARGET "), no update bootloader of craftcore's on this board: ++uf2, then the .uf2 onto its drive\n");
#endif
}

#if CRAFT_UART
// ---- the UART as a link

static void uart_sink(const void *data, size_t n) { uart_write(data, (uint32_t)n); }

// P0.21 is an ordinary pin of an nRF52832 until the UICR says that it is the reset pin, as the DK's button and debugger
// want it. Written once, into a UICR that says nothing yet, and in force from the next start: made at once. Not by a
// program run from RAM, which a start would end.
static void reset_pin_init(void) {
    if (((uint32_t)&reset_pin_init >> 28) || NRF_UICR->PSELRESET[0] != 0xffffffff || NRF_UICR->PSELRESET[1] != 0xffffffff) return;
    NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Wen;
    for (int i = 0; i < 2; i++) {
        NRF_UICR->PSELRESET[i] = 21;
        while (!NRF_NVMC->READY) {}
    }
    NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Ren;
    NVIC_SystemReset();
}

void craft_init(const craft_device_t *device) {
    reset_pin_init();
    start_cause_read();
    craft_set_device(device);
    NRF_CLOCK->EVENTS_HFCLKSTARTED = 0;  // the crystal: the UART's baud rate is only as good as its clock
    NRF_CLOCK->TASKS_HFCLKSTART = 1;
    for (uint32_t i = 0; i < 1000000 && !NRF_CLOCK->EVENTS_HFCLKSTARTED; i++) {}
    clock_init();
    watchdog_init();
    uart_init();
}

void craft_poll(void) {
    static craft_input_t uart_in = { .sink = uart_sink, .trusted = true };
    uint8_t b[64];
    watchdog_feed();
#if CRAFT_ESB
    esb_poll();
#endif
    for (int n; (n = uart_read(b, sizeof b)) > 0;)
        for (int i = 0; i < n; i++) craft_feed(&uart_in, b[i]);
}
#else
// ---- the USB serial port as a link

static void usb_sink(const void *data, size_t n) { usb_write(data, (uint32_t)n); }

void craft_init(const craft_device_t *device) {
    start_cause_read();
    craft_set_device(device);
    clock_init();
    watchdog_init();
#if CRAFT_BLE
    ble_init();                         // before USB: from here on the SoftDevice owns the clocks and POWER
#endif
    usb_init();
}

void craft_poll(void) {
    static craft_input_t usb_in = { .sink = usb_sink, .trusted = true };
    uint8_t b[64];
    watchdog_feed();
    usb_poll();
#if CRAFT_BLE
    ble_poll();
    static bool started;
    if (!started && craft_ms() > 3000) { started = true; ble_started(); }
#endif
#if CRAFT_ESB
    esb_poll();
#endif
#if CRAFT_UF2
    if (usb_touch_1200) to_bootloader();   // a host's 1200 baud touch, as the Arduino tools and the console send it
#endif
    for (int n; (n = usb_read(b, sizeof b)) > 0;)
        for (int i = 0; i < n; i++) craft_feed(&usb_in, b[i]);
}
#endif
