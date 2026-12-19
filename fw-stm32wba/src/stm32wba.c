// SPDX-License-Identifier: Apache-2.0
// The STM32WBA part of craftcore (common/platform.h): the clocks, time, the watchdog, the serial number, the LED, ++fw,
// and a UART as the link of the line protocol.
//
// Everything runs at 16 MHz on the chip's own oscillator, as after a reset (voltage range 2: no PLL, the radio off).
// The UART (115200 baud, 8N1) takes received bytes into a ring in its interrupt, so that a long reply sent meanwhile
// loses none. The watchdog runs from the start and is fed in craft_poll(): a device that stops calling it restarts in
// four seconds.
#include <string.h>

#include "craft.h"
#include "hal.h"
#include "line.h"
#include "platform.h"
#include "stm32wba.h"

#define BAUD 115200u

uint32_t SystemCoreClock = WBA_CORE_HZ;
static uint32_t uid[3];

static volatile uint32_t ms;
void SysTick_Handler(void) { ms++; }
uint32_t craft_ms(void) { return ms; }

static void clock_init(void) {
    // The oscillator, 16 MHz, whatever ran before this program; the flash keeps the one wait state it has after a reset
    RCC->CR |= RCC_CR_HSION;
    while (!(RCC->CR & RCC_CR_HSIRDY)) {}
    RCC->CFGR1 &= ~RCC_CFGR1_SW;
    while (RCC->CFGR1 & RCC_CFGR1_SWS) {}
    FLASH->ACR = (FLASH->ACR & ~FLASH_ACR_LATENCY) | 1u | FLASH_ACR_PRFTEN;
    for (int i = 0; i < 3; i++) uid[i] = ((const volatile uint32_t *)UID_BASE)[i];

    SysTick->LOAD = WBA_CORE_HZ / 1000 - 1;
    SysTick->VAL = 0;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_TICKINT_Msk | SysTick_CTRL_ENABLE_Msk;
}

// ---- the watchdog, on the chip's own 32 kHz

static inline void watchdog_feed(void) { IWDG->KR = 0xaaaa; }
static void watchdog_init(void) {
    DBGMCU->APB1LFZR |= DBGMCU_APB1LFZR_DBG_IWDG_STOP;              // it waits while a debugger has stopped the core
    IWDG->KR = 0xcccc;
    IWDG->KR = 0x5555;
    IWDG->PR = 3;                                                   // a thousandth of a second a step
    IWDG->RLR = 4000 - 1;
    while (IWDG->SR & (IWDG_SR_PVU | IWDG_SR_RVU)) {}              // another bit says that it is on
    watchdog_feed();
}

size_t craft_platform_uid(uint8_t *out, size_t max) {
    size_t n = max < 12 ? max : 12;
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
        while (!wba_uart_ready(uart)) watchdog_feed();
        wba_uart_out(uart, *p++);
    }
}

void craft_platform_reboot(void) {
    uint32_t t = ms;
    while (ms - t < 5) {}                                           // the last bytes out
    NVIC_SystemReset();
}

const char craft_platform_help[] = "";

bool craft_platform_command(const char *line, bool trusted) {
    const char *a;
    (void)trusted;
    if (craft_is_cmd(line, "wifi", &a)) {
        craft_reply("no Wi-Fi on this board\n");
        return true;
    }
    return false;
}

// ++fw: no update bootloader; a program goes in through the debug port
void fw_command(const char *args, bool trusted, void (*reply)(const char *)) {
    (void)args;
    (void)trusted;
    reply("fw-stm32wba " CRAFT_VERSION " (" CRAFT_TARGET "), no update bootloader: install the .bin or .hex through the "
          "debug port (the board's own ST-LINK)\n");
}

static void uart_sink(const void *data, size_t n) { uart_write(data, n); }

void craft_init(const craft_device_t *device) {
    craft_set_device(device);
    clock_init();
    watchdog_init();
    uart = wba_uart_open(CRAFT_TX_PIN, CRAFT_RX_PIN, BAUD, uart_in);
}

void craft_poll(void) {
    // The serial port of a debug probe is as trusted as USB: whoever holds it holds the debug port too
    static craft_input_t link = { .sink = uart_sink, .trusted = true };
    watchdog_feed();
    while (rx_tail != rx_head) craft_feed(&link, rx[rx_tail++ % sizeof rx]);
}
