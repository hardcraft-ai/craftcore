// SPDX-License-Identifier: Apache-2.0
// The STM32WL3 part of craftcore (common/platform.h): the clocks, time, the watchdog, the serial number, the LED, ++fw,
// and a UART as the link of the line protocol.
//
// Everything runs at 64 MHz from the chip's own oscillator (the RC64MPLL block without its crystal), the UARTs' baud
// rate from a fixed 16 MHz beside it. The UART (115200 baud, 8N1) takes received bytes into a ring in its interrupt,
// so that a long reply sent meanwhile loses none. The watchdog runs from the start, on the chip's 32 kHz LSI, and is
// fed in craft_poll(): a device that stops calling it restarts in about four seconds.
#include <string.h>

#include "craft.h"
#include "fault.h"
#include "hal.h"
#include "line.h"
#include "log.h"
#include "platform.h"
#include "stm32wl3.h"

#define BAUD 115200u

uint32_t SystemCoreClock = WL3_CORE_HZ;

static volatile uint32_t ms;
void SysTick_Handler(void) { ms++; }
uint32_t craft_ms(void) { return ms; }

static void clock_init(void) {
    // After reset the system runs at a quarter of the 64 MHz: a wait state for the flash first, then the whole of it
    FLASH->CONFIG = (FLASH->CONFIG & ~FLASH_CONFIG_WAIT_STATES) | 1u << FLASH_CONFIG_WAIT_STATES_Pos;
    RCC->CFGR &= ~RCC_CFGR_CLKSYSDIV;
    while (RCC->CFGR & RCC_CFGR_CLKSYSDIV_STATUS) {}
    PWR->CR1 &= ~PWR_CR1_APC;                                       // pulls from GPIOx_PUPDR, not from PWR (on at start)

    SysTick->LOAD = WL3_CORE_HZ / 1000 - 1;
    SysTick->VAL = 0;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_TICKINT_Msk | SysTick_CTRL_ENABLE_Msk;
}

// ---- why the chip started (++last): the ROM runs first, copies RCC_CSR's reset flags to its RAM and clears them

#define ROM_RESET_FLAGS (*(const volatile uint32_t *)0x20000010u)

static const char *start_cause(void) {
    uint32_t start_flags = ROM_RESET_FLAGS;
    // The chip's own causes first, the reset pin last: it is the cause only when no other flag is up
    if (start_flags & RCC_CSR_WDGRSTF) return "the watchdog (the program stopped calling craft_poll)";
    if (start_flags & RCC_CSR_LOCKUPRSTF) return "a lockup (a fault inside a fault)";
    if (start_flags & RCC_CSR_SFTRSTF) return "a software reset (++rst, or a debugger)";
    if (start_flags & RCC_CSR_PORRSTF) return "power on (or the supply dipped)";
    if (start_flags & RCC_CSR_PADRSTF) return "the reset pin (the button, or the ST-LINK)";
    return "nothing it knows";
}

#if CRAFT_LOG
static void start_log(void) {
    const uint32_t f = ROM_RESET_FLAGS;
    const bool power = f & RCC_CSR_PORRSTF;
    if (f & RCC_CSR_WDGRSTF) {
        if (fault_last.was) craft_log_start(CRAFT_START_FAULT, fault_last.pc, fault_last.lr, power);
        else craft_log_start(CRAFT_START_WATCHDOG, 0, 0, power);
    } else if (f & RCC_CSR_LOCKUPRSTF) craft_log_start(CRAFT_START_OTHER, f, 0, power);
    else if (f & RCC_CSR_SFTRSTF) craft_log_start(CRAFT_START_ASKED, 0, 0, power);
    else if (power) craft_log_start(CRAFT_START_POWER, 0, 0, power);
    else if (f & RCC_CSR_PADRSTF) craft_log_start(CRAFT_START_PIN, 0, 0, power);
    else craft_log_start(CRAFT_START_OTHER, f, 0, power);
}
#endif

// ---- the watchdog, on the slow clock from the LSI (24 to 49 kHz, depending on the chip: about 32)

static inline void watchdog_feed(void) { IWDG->KR = 0xaaaa; }
static void watchdog_init(void) {
    RCC->CR |= RCC_CR_LSION;
    while (!(RCC->CR & RCC_CR_LSIRDY)) {}
    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_CLKSLOWSEL) | 2u << RCC_CFGR_CLKSLOWSEL_Pos;
    RCC->APB0ENR |= RCC_APB0ENR_WDGEN | RCC_APB0ENR_DBGMCUEN;
    (void)RCC->APB0ENR;
    RCC->CIFR = RCC_CIFR_WDGRSTF;                                   // a system reset leaves the watchdog as it was, even stuck
    RCC->APB0RSTR |= RCC_APB0RSTR_WDGRST;                           // from writes made before its clock ran: reset it, which
    RCC->APB0RSTR &= ~RCC_APB0RSTR_WDGRST;                          // takes two slow clock periods to end
    while (!(RCC->CIFR & RCC_CIFR_WDGRSTF)) {}
    RCC->CIFR = RCC_CIFR_WDGRSTF;
    DBGMCU->DBG_APB0_FZ |= DBGMCU_DBG_APB0_FZ_DBG_IWDG_STOP;         // it waits while a debugger has stopped the core
    IWDG->KR = 0xcccc;
    IWDG->KR = 0x5555;
    IWDG->PR = 3;                                                   // about a thousandth of a second a step
    IWDG->RLR = 4000 - 1;
    while (IWDG->SR & (IWDG_SR_PVU | IWDG_SR_RVU)) {}
    watchdog_feed();
}

size_t craft_platform_uid(uint8_t *out, size_t max) {
    const volatile uint32_t *const uid = (const volatile uint32_t *)WL3_UID;
    size_t n = max < 8 ? max : 8;
    for (size_t i = 0; i < n; i++) out[i] = (uint8_t)(uid[i / 4] >> (8 * (i % 4)));
    return n;
}

// ---- LED: CRAFT_LED in the build gives its pin and whether it lights low

#ifdef CRAFT_LED_PIN
static bool led_on;
void craft_led(bool on) {
    bool high = on;
#ifdef CRAFT_LED_LOW
    high = !on;
#endif
    craft_pin_write(CRAFT_LED_PIN, high);
    craft_pin_mode(CRAFT_LED_PIN, CRAFT_PIN_OUT);
    led_on = on;
}
bool craft_led_state(void) { return led_on; }
#else
void craft_led(bool on) { (void)on; }
bool craft_led_state(void) { return false; }
#endif

// ---- the UART

static uint8_t rx[512];
static volatile uint32_t rx_head, rx_tail;
static int uart = -1;

static void uart_in(int part, uint8_t c) {
    (void)part;
    if (rx_head - rx_tail < sizeof rx) rx[rx_head++ % sizeof rx] = c;
}

static void uart_write(const void *data, size_t n) {
    const uint8_t *p = data;
    while (uart >= 0 && n--) {
        while (!wl3_uart_ready(uart)) watchdog_feed();
        wl3_uart_out(uart, *p++);
    }
}

void craft_platform_reboot(void) {
    uint32_t t = ms;
    while (ms - t < 5) {}                                           // the last bytes out
    NVIC_SystemReset();
}

const char craft_platform_help[] = "++radio [help|freq|rate|dev|bw|power|send|listen|rssi|off] (sub-GHz, 2-GFSK packets)  "
    "++last (why it started)  ++hang [fault] (stop, for the watchdog to restart it)  ";

bool craft_platform_command(const char *line, bool trusted) {
    const char *a;
    if (craft_is_cmd(line, "last", &a)) {
        craft_reply("last start: ");
        if (!(ROM_RESET_FLAGS & RCC_CSR_WDGRSTF) || !craft_fault_say()) craft_reply(start_cause());
        craft_reply("\n");
        return true;
    }
    if (craft_is_cmd(line, "hang", &a)) {
        // for tests of the watchdog: the program stops as a hung one would, and the chip starts again in some 4 s
        if (!trusted) {
            craft_reply("error: only over the serial port\n");
            return true;
        }
        craft_reply("ok, hanging: the watchdog restarts the chip in some 4 s\n");
        uint32_t t = ms;
        while (ms - t < 10) {}                                      // the reply out
        __disable_irq();
        if (a && !strcmp(a, "fault")) __asm volatile("udf #0");     // a fault instead: ++last says where
        for (;;) {}
    }
    if (craft_is_cmd(line, "wifi", &a)) {
        craft_reply("no Wi-Fi on this board\n");
        return true;
    }
    if (craft_is_cmd(line, "radio", &a)) {
        wl3_radio_command(a);
        return true;
    }
    return false;
}

// ++fw: no update bootloader; a program goes in through the debug port
void fw_command(const char *args, bool trusted, void (*reply)(const char *)) {
    (void)args;
    (void)trusted;
    reply("fw-stm32wl3 " CRAFT_VERSION " (" CRAFT_TARGET "), no update bootloader: install the .bin or .hex through the "
          "debug port (the board's own ST-LINK)\n");
}

static void uart_sink(const void *data, size_t n) { uart_write(data, n); }

void craft_init(const craft_device_t *device) {
    craft_fault_read();
    craft_set_device(device);
    clock_init();
    watchdog_init();
    uart = wl3_uart_open(CRAFT_TX_PIN, CRAFT_RX_PIN, BAUD, uart_in);
#if CRAFT_LOG
    start_log();
#endif
}

void craft_poll(void) {
    // The serial port of a debug probe is as trusted as USB: whoever holds it holds the debug port too
    static craft_input_t link = { .sink = uart_sink, .trusted = true };
    watchdog_feed();
#if CRAFT_LOG
    craft_log_poll();
#endif
    while (rx_tail != rx_head) craft_feed(&link, rx[rx_tail++ % sizeof rx]);
    wl3_radio_poll();
}
