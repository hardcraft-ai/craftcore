// SPDX-License-Identifier: Apache-2.0
// The STM32L4 part of craftcore (common/platform.h): the clocks, time, the watchdog, the serial number, the LED, ++dfu
// and ++fw, why it started (++last), and the chip's own USB serial port as the link of the line protocol.
//
// Everything runs at 80 MHz from a PLL on the chip's 16 MHz oscillator, and USB from its 48 MHz one, kept on the host's
// frames: no crystal is needed. The watchdog runs from the start and is fed in craft_poll(): a device that stops
// calling it restarts in four seconds.
#include <stdlib.h>
#include <string.h>

#include "craft.h"
#include "fault.h"
#include "hal.h"
#include "line.h"
#include "log.h"
#include "platform.h"
#include "sleep.h"
#include "stm32l4.h"

uint32_t SystemCoreClock = L4_CORE_HZ;

static volatile uint32_t ms;
void SysTick_Handler(void) { ms++; }
uint32_t craft_ms(void) { return ms; }
void l4_ms_add(uint32_t n) { ms += n; }

static void wait_ms(uint32_t n) {
    uint32_t t = ms;
    while (ms - t < n) {}
}

void l4_clock_init(void) {
    // To the 16 MHz oscillator first, whatever ran before this program, or as Stop 2 leaves it
    RCC->CR |= RCC_CR_HSION;
    while (!(RCC->CR & RCC_CR_HSIRDY)) {}
    RCC->CFGR = RCC_CFGR_SW_HSI;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_HSI) {}
    RCC->CR &= ~RCC_CR_PLLON;
    while (RCC->CR & RCC_CR_PLLRDY) {}

    FLASH->ACR = (FLASH->ACR & ~FLASH_ACR_LATENCY) | 4u | FLASH_ACR_PRFTEN | FLASH_ACR_ICEN | FLASH_ACR_DCEN;
    while ((FLASH->ACR & FLASH_ACR_LATENCY) != 4u) {}
    // 16 MHz * 10 / 2 = 80 MHz for all
    RCC->PLLCFGR = RCC_PLLCFGR_PLLSRC_HSI | 10u << RCC_PLLCFGR_PLLN_Pos | RCC_PLLCFGR_PLLREN;
    RCC->CR |= RCC_CR_PLLON;
    while (!(RCC->CR & RCC_CR_PLLRDY)) {}
    RCC->CFGR = RCC_CFGR_SW_PLL;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL) {}

    SysTick->LOAD = L4_CORE_HZ / 1000 - 1;
    SysTick->VAL = 0;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_TICKINT_Msk | SysTick_CTRL_ENABLE_Msk;
}

// ---- why the chip started (++last): the reset flags, read once and cleared for the next start

static uint32_t start_flags;

static void start_cause_read(void) {
    start_flags = RCC->CSR;
    RCC->CSR |= RCC_CSR_RMVF;
}

static const char *start_cause(void) {
    if (craft_woke()) return "the end of a deep sleep";
    // The order matters: a watchdog's or a software reset also pulls the reset pin, so the pin's flag comes last
    if (start_flags & RCC_CSR_IWDGRSTF) return "the watchdog (the program stopped calling craft_poll)";
    if (start_flags & RCC_CSR_WWDGRSTF) return "the window watchdog";
    if (start_flags & RCC_CSR_LPWRRSTF) return "a low-power reset";
    if (start_flags & RCC_CSR_OBLRSTF) return "option bytes loaded";
    if (start_flags & RCC_CSR_SFTRSTF) return "a software reset (++rst, or a debugger)";
    if (start_flags & RCC_CSR_BORRSTF) return "power on (or the supply dipped)";
    if (start_flags & RCC_CSR_PINRSTF) return "the reset pin (a button, or a debugger)";
    return "nothing it knows";
}

#if CRAFT_LOG
static void start_log(void) {
    const uint32_t f = start_flags;
    const bool power = f & RCC_CSR_BORRSTF;
    if (craft_woke()) { craft_log_wake(); return; }                 // it is what the device does all day: no entry
    if (f & RCC_CSR_IWDGRSTF) {
        if (fault_last.was) craft_log_start(CRAFT_START_FAULT, fault_last.pc, fault_last.lr, power);
        else craft_log_start(CRAFT_START_WATCHDOG, 0, 0, power);
    } else if (f & (RCC_CSR_WWDGRSTF | RCC_CSR_LPWRRSTF | RCC_CSR_OBLRSTF)) craft_log_start(CRAFT_START_OTHER, f, 0, power);
    else if (f & RCC_CSR_SFTRSTF) craft_log_start(CRAFT_START_ASKED, 0, 0, power);
    else if (power) craft_log_start(CRAFT_START_POWER, 0, 0, power);
    else if (f & RCC_CSR_PINRSTF) craft_log_start(CRAFT_START_PIN, 0, 0, power);
    else craft_log_start(CRAFT_START_OTHER, f, 0, power);
}
#endif

// ---- the watchdog, on the chip's own 32 kHz

static inline void watchdog_feed(void) { IWDG->KR = 0xaaaa; }
void l4_watchdog_init(void) {
    DBGMCU->APB1FZR1 |= DBGMCU_APB1FZR1_DBG_IWDG_STOP;              // it waits while a debugger has stopped the core
    IWDG->KR = 0xcccc;
    IWDG->KR = 0x5555;
    IWDG->PR = 3;                                                   // a thousandth of a second a step
    IWDG->RLR = 4000 - 1;
    while (IWDG->SR & (IWDG_SR_PVU | IWDG_SR_RVU)) {}
    watchdog_feed();
}

size_t craft_platform_uid(uint8_t *out, size_t max) {
    const volatile uint32_t *const uid = (const volatile uint32_t *)UID_BASE;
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

void craft_platform_reboot(void) {
    usb_disconnect();                                               // the host sees the port go, and come again
    wait_ms(50);
    NVIC_SystemReset();
}

static void __attribute__((noreturn)) dfu(void) {
    usb_disconnect();                                               // the serial port goes before the DFU device comes
    wait_ms(100);
    __disable_irq();
    craft_dfu_request = CRAFT_DFU_MAGIC;                            // startup.c starts the ROM before anything else
    __DSB();
    NVIC_SystemReset();
}

static void reply_out(void) {                                       // the reply leaves before the program stops
    uint32_t t = ms;
    while (ms - t < 100) usb_poll();
}

const char craft_platform_help[] =
    "++dfu (restart into the chip's USB DFU bootloader)  "
    "++last (why it started)  ++hang [fault] (stop, for the watchdog to restart it)  "
    "++sleep MS [deep] (common/sleep.h, tried)  ";

// ++sleep: asked for here, done in craft_poll(), as a program sleeps from its main loop
static uint32_t sleep_for;
static bool sleep_deep;

bool craft_platform_command(const char *line, bool trusted) {
    const char *a;
    if (craft_is_cmd(line, "dfu", &a)) {
        if (!trusted) {
            craft_reply("error: only over the serial port\n");
            return true;
        }
        craft_reply("ok, the DFU device (STM32 BOOTLOADER) comes up in a moment\n");
        reply_out();
        dfu();
    }
    if (craft_is_cmd(line, "last", &a)) {
        craft_reply("last start: ");
        if (craft_woke() || !(start_flags & RCC_CSR_IWDGRSTF) || !craft_fault_say()) craft_reply(start_cause());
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
        reply_out();
        __disable_irq();
        if (a && !strcmp(a, "fault")) __asm volatile("udf #0");     // a fault instead: ++last says where
        for (;;) {}
    }
    if (craft_is_cmd(line, "sleep", &a)) {
        // for tests of the sleep: with the USB port gone, as a computer on it would keep the device awake
        char *end = NULL;
        const uint32_t n = a ? (uint32_t)strtoul(a, &end, 10) : 0;
        if (!trusted) {
            craft_reply("error: only over the serial port\n");
            return true;
        }
        if (!n || (*end && strcmp(end, " deep"))) { craft_reply("error: ++sleep MS [deep]\n"); return true; }
        sleep_for = n;
        sleep_deep = *end;
        craft_reply_int((int)n);
        return true;
    }
    if (craft_is_cmd(line, "wifi", &a)) {
        craft_reply("no Wi-Fi on this board\n");
        return true;
    }
    return false;
}

// ++fw: no update bootloader of its own; the ROM's DFU or the debug port
void fw_command(const char *args, bool trusted, void (*reply)(const char *)) {
    (void)args;
    (void)trusted;
    reply("fw-stm32l4 " CRAFT_VERSION " (" CRAFT_TARGET "), no update bootloader: ++dfu, then install the .bin over DFU, or "
          "through the debug port\n");
}

static void usb_sink(const void *data, size_t n) { usb_write(data, (uint32_t)n); }

void craft_init(const craft_device_t *device) {
    craft_fault_read();
    craft_set_device(device);
    start_cause_read();
    l4_clock_init();
    l4_watchdog_init();
    usb_init();
#if CRAFT_LOG
    start_log();
#endif
}

void craft_poll(void) {
    static craft_input_t link = { .sink = usb_sink, .trusted = true };
    uint8_t b[64];
    watchdog_feed();
#if CRAFT_LOG
    craft_log_poll();
#endif
    usb_poll();
    for (int n; (n = usb_read(b, sizeof b)) > 0;)
        for (int i = 0; i < n; i++) craft_feed(&link, b[i]);
    if (sleep_for) {
        const uint32_t n = sleep_for;
        sleep_for = 0;
        reply_out();
        const bool usb = usb_down();
        if (sleep_deep) craft_sleep_deep(n);
        craft_sleep(n);
        if (usb) usb_init();
    }
}
