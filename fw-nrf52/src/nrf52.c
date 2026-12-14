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
#include "line.h"
#include "nrf52.h"
#include "platform.h"
#if CRAFT_BLE
#include "craft_ble.h"
#include "nrf_sdm.h"
#endif
#if CRAFT_ESB
#include "esb.h"
#endif
#if CRAFT_154
#include "radio154.h"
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
#if CRAFT_UF2
                                   "++uf2 (restart into the bootloader: its drive takes a .uf2)  "
#endif
#if CRAFT_BLE
                                   "++ble [forget] (Bluetooth's state; forget the paired peers)  "
#endif
#if CRAFT_154
                                   "++radio [help|ch|listen|scan|power|send] (IEEE 802.15.4: Thread, Zigbee)  "
#endif
#if CRAFT_ESB
                                   "++radio [help|set|listen|send] (packets as an nRF24L01+ sends them)  "
#endif
                                   "";

bool craft_platform_command(const char *line, bool trusted) {
    const char *a;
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
#if CRAFT_154
    if (craft_is_cmd(line, "radio", &a)) {
        radio154_command(a);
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

void craft_init(const craft_device_t *device) {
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
    craft_set_device(device);
    clock_init();
    watchdog_init();
#if CRAFT_BLE
    ble_init();                         // before USB: from here on the SoftDevice owns the clocks and POWER
#endif
#if CRAFT_154
    radio154_init();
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
#if CRAFT_154
    radio154_poll();
#endif
#if CRAFT_UF2
    if (usb_touch_1200) to_bootloader();   // a host's 1200 baud touch, as the Arduino tools and the console send it
#endif
    for (int n; (n = usb_read(b, sizeof b)) > 0;)
        for (int i = 0; i < n; i++) craft_feed(&usb_in, b[i]);
}
#endif
