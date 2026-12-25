// SPDX-License-Identifier: Apache-2.0
// The STM32H5 part of craftcore (common/platform.h): the clocks, time, the watchdog, the serial number, the LED, ++fw,
// and a UART as the link of the line protocol.
//
// Everything runs at 250 MHz from a PLL on the chip's own oscillator. The UART (115200 baud, 8N1) takes received bytes
// into a ring in its interrupt, so that a long reply sent meanwhile loses none. The watchdog runs from the start and is
// fed in craft_poll(): a device that stops calling it restarts in four seconds.
#include <string.h>

#include "craft.h"
#include "fault.h"
#include "hal.h"
#include "line.h"
#include "platform.h"
#include "stm32h5.h"
#ifdef CRAFT_NET
#include "eth.h"
#endif

#define BAUD 115200u

uint32_t SystemCoreClock = H5_CORE_HZ;
uint16_t h5_vrefint_cal;
static uint32_t uid[3];

static volatile uint32_t ms;
void SysTick_Handler(void) { ms++; }
uint32_t craft_ms(void) { return ms; }

static void clock_init(void) {
    // To the oscillator first, whatever ran before this program (the ROM bootloader leaves its own clocks on)
    RCC->CR |= RCC_CR_HSION;
    while (!(RCC->CR & RCC_CR_HSIRDY)) {}
    RCC->CFGR1 &= ~RCC_CFGR1_SW;
    while (RCC->CFGR1 & RCC_CFGR1_SWS) {}
    RCC->CR &= ~RCC_CR_PLL1ON;
    while (RCC->CR & RCC_CR_PLL1RDY) {}
    RCC->CR = (RCC->CR & ~RCC_CR_HSIDIV) | RCC_CR_HSIDIV_0;         // 32 MHz
    while (!(RCC->CR & RCC_CR_HSIDIVF)) {}

    // These lie beside the flash and cannot be read once the cache is on
    ICACHE->CR &= ~ICACHE_CR_EN;
    while (ICACHE->SR & ICACHE_SR_BUSYF) {}
    for (int i = 0; i < 3; i++) uid[i] = ((const volatile uint32_t *)UID_BASE)[i];
    h5_vrefint_cal = *(const volatile uint16_t *)0x08fff810u;

    PWR->VOSCR = PWR_VOSCR_VOS_Msk;                                 // the highest core voltage, which 250 MHz takes
    while (!(PWR->VOSSR & PWR_VOSSR_VOSRDY)) {}
    FLASH->ACR = (FLASH->ACR & ~(FLASH_ACR_LATENCY | FLASH_ACR_WRHIGHFREQ)) | 5u | FLASH_ACR_WRHIGHFREQ_1 | FLASH_ACR_PRFTEN;
    while ((FLASH->ACR & FLASH_ACR_LATENCY) != 5u) {}
    // 32 MHz / 8 * 125 = 500 MHz; P: 250 MHz for all, Q: 100 MHz for SPI
    RCC->PLL1CFGR = 1u << RCC_PLL1CFGR_PLL1SRC_Pos | 2u << RCC_PLL1CFGR_PLL1RGE_Pos | 8u << RCC_PLL1CFGR_PLL1M_Pos
                  | RCC_PLL1CFGR_PLL1PEN | RCC_PLL1CFGR_PLL1QEN;
    RCC->PLL1DIVR = 124u << RCC_PLL1DIVR_PLL1N_Pos | 1u << RCC_PLL1DIVR_PLL1P_Pos | 4u << RCC_PLL1DIVR_PLL1Q_Pos
                  | 1u << RCC_PLL1DIVR_PLL1R_Pos;
    RCC->CR |= RCC_CR_PLL1ON;
    while (!(RCC->CR & RCC_CR_PLL1RDY)) {}
    RCC->CFGR2 = 0;
    RCC->CFGR1 |= RCC_CFGR1_SW;
    while ((RCC->CFGR1 & RCC_CFGR1_SWS) != RCC_CFGR1_SWS) {}
    ICACHE->CR |= ICACHE_CR_EN;

    SysTick->LOAD = H5_CORE_HZ / 1000 - 1;
    SysTick->VAL = 0;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_TICKINT_Msk | SysTick_CTRL_ENABLE_Msk;
}

// ---- why the chip started (++last): the reset flags, read once and cleared for the next start

static uint32_t start_flags;

static void start_cause_read(void) {
    start_flags = RCC->RSR;
    RCC->RSR |= RCC_RSR_RMVF;
}

static const char *start_cause(void) {
    // The order matters: a watchdog's or a software reset also pulls the reset pin, so the pin's flag comes last
    if (start_flags & RCC_RSR_IWDGRSTF) return "the watchdog (the program stopped calling craft_poll)";
    if (start_flags & RCC_RSR_WWDGRSTF) return "the window watchdog";
    if (start_flags & RCC_RSR_LPWRRSTF) return "a low-power reset";
    if (start_flags & RCC_RSR_SFTRSTF) return "a software reset (++rst, or a debugger)";
    if (start_flags & RCC_RSR_BORRSTF) return "power on (or the supply dipped)";
    if (start_flags & RCC_RSR_PINRSTF) return "the reset pin (the button, or the ST-LINK)";
    return "nothing it knows";
}

// ---- the watchdog, on the chip's own 32 kHz

static inline void watchdog_feed(void) { IWDG->KR = 0xaaaa; }
static void watchdog_init(void) {
    DBGMCU->APB1FZR1 |= DBGMCU_APB1FZR1_DBG_IWDG_STOP;              // it waits while a debugger has stopped the core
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
        while (!h5_uart_ready(uart)) watchdog_feed();
        h5_uart_out(uart, *p++);
    }
}

void craft_platform_reboot(void) {
    uint32_t t = ms;
    while (ms - t < 5) {}                                           // the last bytes out
    NVIC_SystemReset();
}

const char craft_platform_help[] =
#ifdef CRAFT_NET
    "++net [phy] (the network's state)  "
#endif
    "++last (why it started)  ++hang [fault] (stop, for the watchdog to restart it)  ";

bool craft_platform_command(const char *line, bool trusted) {
    const char *a;
    if (craft_is_cmd(line, "last", &a)) {
        craft_reply("last start: ");
        if (!(start_flags & RCC_RSR_IWDGRSTF) || !craft_fault_say()) craft_reply(start_cause());
        craft_reply("\n");
        return true;
    }
    if (craft_is_cmd(line, "hang", &a)) {
        // for tests of the watchdog: the program stops as a hung one would, and the chip starts again in 4 s
        if (!trusted) {
            craft_reply("error: only over the serial port\n");
            return true;
        }
        craft_reply("ok, hanging: the watchdog restarts the chip in 4 s\n");
        uint32_t t = ms;
        while (ms - t < 10) {}                                      // the reply out
        __disable_irq();
        if (a && !strcmp(a, "fault")) __asm volatile("udf #0");     // a fault instead: ++last says where
        for (;;) {}
    }
#ifdef CRAFT_NET
    if (craft_is_cmd(line, "net", &a)) {
        char b[256];
        if (a && !strcmp(a, "phy")) eth_phy(b, sizeof b); else eth_status(b, sizeof b);
        craft_reply(b);
        return true;
    }
#endif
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
    reply("fw-stm32h5 " CRAFT_VERSION " (" CRAFT_TARGET "), no update bootloader: install the .bin or .hex through the "
          "debug port (the board's own ST-LINK)\n");
}

static void uart_sink(const void *data, size_t n) { uart_write(data, n); }

void craft_init(const craft_device_t *device) {
    craft_fault_read();
    craft_set_device(device);
    start_cause_read();
    clock_init();
    watchdog_init();
    uart = h5_uart_open(CRAFT_TX_PIN, CRAFT_RX_PIN, BAUD, uart_in);
#ifdef CRAFT_NET
    eth_init();
#endif
}

void craft_poll(void) {
    // The serial port of a debug probe is as trusted as USB: whoever holds it holds the debug port too
    static craft_input_t link = { .sink = uart_sink, .trusted = true };
    watchdog_feed();
    while (rx_tail != rx_head) craft_feed(&link, rx[rx_tail++ % sizeof rx]);
#ifdef CRAFT_NET
    eth_poll();
#endif
}
