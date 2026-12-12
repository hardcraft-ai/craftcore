// SPDX-License-Identifier: Apache-2.0
// The EFR32's part of craftcore (common/platform.h): the clock, time, the watchdog, the unique id, the LED, ++fw,
// and a UART as the link of the line protocol.
//
// The chip runs from its own oscillators as a restart leaves them: the core on the 20 MHz FSRCO, the peripherals on
// the 19 MHz HFRCO. No crystal is needed. The UART (EUART0, 115200 baud, 8N1) takes received bytes into a ring in
// its interrupt, so that a long reply sent meanwhile loses none. The watchdog (WDOG0, from the 1 kHz ULFRCO) runs
// from the start and is fed in craft_poll(), so a device that stops calling it restarts within four seconds; it
// stops while a debugger holds the core.
#include <string.h>

#include "craft.h"
#include "efr32.h"
#include "line.h"
#include "platform.h"

#define CORE_HZ   20000000u     // FSRCO
#define UART_HZ   19000000u     // HFRCODPLL as a restart leaves it, the EM01 group A clock
#define BAUD      115200u

static volatile uint32_t ms;
void SysTick_Handler(void) { ms++; }
uint32_t craft_ms(void) { return ms; }
uint32_t SystemCoreClock = CORE_HZ;

static void wait_ms(uint32_t n) {
    uint32_t t = ms;
    while (ms - t < n) {}
}

static void clock_init(void) {
    CMU->CLKEN0_SET = CMU_CLKEN0_GPIO | CMU_CLKEN0_EUART0 | CMU_CLKEN0_WDOG0 | CMU_CLKEN0_ULFRCO;
    SysTick->LOAD = CORE_HZ / 1000 - 1;
    SysTick->VAL = 0;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_TICKINT_Msk | SysTick_CTRL_ENABLE_Msk;
}

static void watchdog_init(void) {
    CMU->WDOG0CLKCTRL = CMU_WDOG0CLKCTRL_CLKSEL_ULFRCO;
    WDOG0->EN = 0;
    WDOG0->CFG = WDOG_CFG_PERSEL_SEL9;  // 2^12 + 1 cycles of 1 kHz: about four seconds
    WDOG0->EN = WDOG_EN_EN;
}
static inline void watchdog_feed(void) {
    if (!(WDOG0->SYNCBUSY & WDOG_SYNCBUSY_CMD)) WDOG0->CMD = WDOG_CMD_CLEAR;
}

size_t craft_platform_uid(uint8_t *out, size_t max) {
    uint32_t id[2] = { DEVINFO->EUI64H, DEVINFO->EUI64L };
    size_t n = max < 8 ? max : 8;
    for (size_t i = 0; i < n; i++) out[i] = (uint8_t)(id[i / 4] >> (24 - 8 * (i % 4)));
    return n;
}

// ---- pins: a port's mode is four bits a pin, in MODEL (0..7) and MODEH (8..15)

static void pin_mode(int port, int pin, uint32_t mode) {
    volatile uint32_t *r = pin < 8 ? &GPIO->P[port].MODEL : &GPIO->P[port].MODEH;
    int sh = (pin % 8) * 4;
    *r = (*r & ~(0xfu << sh)) | (mode << sh);
}
static void pin_set(int port, int pin, bool high) {
    if (high) GPIO->P_SET[port].DOUT = 1u << pin; else GPIO->P_CLR[port].DOUT = 1u << pin;
}

// ---- LED: CRAFT_LED in the build gives its port, pin and whether it lights low

#ifdef CRAFT_LED_PIN
static bool led_on, led_ready;
void craft_led(bool on) {
    if (!led_ready) {
        pin_mode(CRAFT_LED_PORT, CRAFT_LED_PIN, _GPIO_P_MODEL_MODE0_PUSHPULL);
        led_ready = true;
    }
#ifdef CRAFT_LED_LOW
    pin_set(CRAFT_LED_PORT, CRAFT_LED_PIN, !on);
#else
    pin_set(CRAFT_LED_PORT, CRAFT_LED_PIN, on);
#endif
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

void EUART0_RX_IRQHandler(void) {
    while (EUART0->STATUS & EUSART_STATUS_RXFL) {
        uint8_t c = (uint8_t)EUART0->RXDATA;
        if (rx_head - rx_tail < sizeof rx) rx[rx_head++ % sizeof rx] = c;
    }
    EUART0->IF_CLR = EUSART_IF_RXFL;
}

static void uart_init(void) {
    pin_set(CRAFT_TX_PORT, CRAFT_TX_PIN, true);                     // idle high
    pin_mode(CRAFT_TX_PORT, CRAFT_TX_PIN, _GPIO_P_MODEL_MODE0_PUSHPULL);
    pin_set(CRAFT_RX_PORT, CRAFT_RX_PIN, true);                     // with a pull-up, for a line nobody drives
    pin_mode(CRAFT_RX_PORT, CRAFT_RX_PIN, _GPIO_P_MODEL_MODE0_INPUTPULL);
    GPIO->EUARTROUTE[0].TXROUTE = (CRAFT_TX_PORT << _GPIO_EUART_TXROUTE_PORT_SHIFT) | (CRAFT_TX_PIN << _GPIO_EUART_TXROUTE_PIN_SHIFT);
    GPIO->EUARTROUTE[0].RXROUTE = (CRAFT_RX_PORT << _GPIO_EUART_RXROUTE_PORT_SHIFT) | (CRAFT_RX_PIN << _GPIO_EUART_RXROUTE_PIN_SHIFT);
    GPIO->EUARTROUTE[0].ROUTEEN = GPIO_EUART_ROUTEEN_TXPEN;

    CMU->EUART0CLKCTRL = CMU_EUART0CLKCTRL_CLKSEL_EM01GRPACLK;
    EUART0->EN = 0;
    EUART0->CFG0 = EUSART_CFG0_OVS_X16;
    EUART0->FRAMECFG = EUSART_FRAMECFG_DATABITS_EIGHT | EUSART_FRAMECFG_STOPBITS_ONE;
    EUART0->EN = EUSART_EN_EN;
    // The divider: clock / (16 x baud) - 1, with eight fractional bits (the field's lowest three always zero)
    EUART0->CLKDIV = (uint32_t)((256ull * UART_HZ / (16ull * BAUD)) - 256) & _EUSART_CLKDIV_DIV_MASK;
    while (EUART0->SYNCBUSY) {}
    EUART0->CMD = EUSART_CMD_RXEN | EUSART_CMD_TXEN;
    while (EUART0->SYNCBUSY) {}
    EUART0->IEN = EUSART_IEN_RXFL;
    NVIC_EnableIRQ(EUART0_RX_IRQn);
}

static void uart_write(const void *data, size_t n) {
    const uint8_t *p = data;
    while (n--) {
        while (!(EUART0->STATUS & EUSART_STATUS_TXFL)) watchdog_feed();
        EUART0->TXDATA = *p++;
    }
}

static void uart_flush(void) {
    while (!(EUART0->STATUS & EUSART_STATUS_TXC)) {}
}

void craft_platform_reboot(void) {
    uart_flush();
    wait_ms(5);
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
    reply("fw-efr32 " CRAFT_VERSION " (" CRAFT_TARGET "), no update bootloader: install the .bin or .hex through the "
          "debug port (the console's Debug probe, with the kit's own J-Link)\n");
}

// ---- the UART as a link

static void uart_sink(const void *data, size_t n) { uart_write(data, n); }

void craft_init(const craft_device_t *device) {
    craft_set_device(device);
    clock_init();
    watchdog_init();
    uart_init();
}

void craft_poll(void) {
    // The serial port of a debug probe is as trusted as USB: whoever holds it holds the debug port too
    static craft_input_t uart_in = { .sink = uart_sink, .trusted = true };
    watchdog_feed();
    while (rx_tail != rx_head) craft_feed(&uart_in, rx[rx_tail++ % sizeof rx]);
}
