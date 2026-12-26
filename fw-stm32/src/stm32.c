// SPDX-License-Identifier: Apache-2.0
// The STM32F0's part of craftcore (common/platform.h): the clock, time, the watchdog, the unique id, the LED, ++dfu
// and ++fw, why it started (++last), and the USB serial port as a link of the line protocol.
//
// The clock is the internal 48 MHz oscillator, kept on the host's USB frames by the clock recovery system (CRS): no
// crystal is needed for USB. The independent watchdog runs from the start and is fed in craft_poll(), so a device
// that stops calling it restarts within five seconds.
#include <string.h>

#include "craft.h"
#include "fault.h"
#include "line.h"
#include "log.h"
#include "platform.h"
#include "stm32.h"

static volatile uint32_t ms;
void SysTick_Handler(void) { ms++; }
uint32_t craft_ms(void) { return ms; }

static void wait_ms(uint32_t n) {
    uint32_t t = ms;
    while (ms - t < n) {}
}

static void clock_init(void) {
    RCC->CR2 |= RCC_CR2_HSI48ON;
    while (!(RCC->CR2 & RCC_CR2_HSI48RDY)) {}
    FLASH->ACR = FLASH_ACR_PRFTBE | FLASH_ACR_LATENCY;              // one wait state above 24 MHz
    RCC->CFGR = (RCC->CFGR & ~(RCC_CFGR_SW | RCC_CFGR_HPRE | RCC_CFGR_PPRE)) | RCC_CFGR_SW_HSI48;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_HSI48) {}
    SystemCoreClock = 48000000u;
    // The CRS trims HSI48 to the USB start-of-frame (its reset settings: SOF as the sync, 1 kHz at 48 MHz)
    RCC->APB1ENR |= RCC_APB1ENR_CRSEN;
    CRS->CR |= CRS_CR_AUTOTRIMEN | CRS_CR_CEN;
    SysTick->LOAD = 48000u - 1;
    SysTick->VAL = 0;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_TICKINT_Msk | SysTick_CTRL_ENABLE_Msk;
}
uint32_t SystemCoreClock = 8000000u;

static void watchdog_init(void) {
    IWDG->KR = 0xCCCC;                  // start: from here on only a restart stops it
    IWDG->KR = 0x5555;                  // the prescaler and reload may be written
    IWDG->PR = 4;                       // 40 kHz / 64
    IWDG->RLR = 3125;                   // 5 s
    while (IWDG->SR) {}
    IWDG->KR = 0xAAAA;
}
static inline void watchdog_feed(void) { IWDG->KR = 0xAAAA; }

// ---- why the chip started (++last): the reset flags, read once and cleared for the next start

static uint32_t start_flags;

static void start_cause_read(void) {
    start_flags = RCC->CSR;
    RCC->CSR |= RCC_CSR_RMVF;
}

static const char *start_cause(void) {
    // The order matters: every reset pulls the reset pin too, so the pin's flag comes last
    if (start_flags & RCC_CSR_IWDGRSTF) return "the watchdog (the program stopped calling craft_poll)";
    if (start_flags & RCC_CSR_WWDGRSTF) return "the window watchdog";
    if (start_flags & RCC_CSR_LPWRRSTF) return "a low-power reset";
    if (start_flags & RCC_CSR_OBLRSTF) return "option bytes loaded";
    if (start_flags & RCC_CSR_SFTRSTF) return "a software reset (++rst, or a debugger)";
    if (start_flags & RCC_CSR_PORRSTF) return "power on (or the supply dipped)";
    if (start_flags & RCC_CSR_PINRSTF) return "the reset pin (the button, or a debugger)";
    return "nothing it knows";
}

#if CRAFT_LOG
static void start_log(void) {
    const uint32_t f = start_flags;
    const bool power = f & RCC_CSR_PORRSTF;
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

size_t craft_platform_uid(uint8_t *out, size_t max) {
    size_t n = max < 12 ? max : 12;
    memcpy(out, (const void *)UID_BASE, n);
    return n;
}

void craft_platform_reboot(void) {
    usb_disconnect();
    wait_ms(50);
    NVIC_SystemReset();
}

// ---- LED: CRAFT_LED in the build gives its port, pin and whether it lights low

#ifdef CRAFT_LED_PIN
static bool led_on, led_ready;
void craft_led(bool on) {
    if (!led_ready) {
        RCC->AHBENR |= RCC_AHBENR_GPIOAEN << CRAFT_LED_PORT_N;
        CRAFT_LED_PORT->MODER = (CRAFT_LED_PORT->MODER & ~(3u << 2 * CRAFT_LED_PIN)) | (1u << 2 * CRAFT_LED_PIN);
        led_ready = true;
    }
#ifdef CRAFT_LED_LOW
    bool level = !on;
#else
    bool level = on;
#endif
    CRAFT_LED_PORT->BSRR = level ? 1u << CRAFT_LED_PIN : 1u << (CRAFT_LED_PIN + 16);
    led_on = on;
}
bool craft_led_state(void) { return led_on; }
#else
void craft_led(bool on) { (void)on; }
bool craft_led_state(void) { return false; }
#endif

// ---- ++dfu: into the ROM's USB DFU bootloader

#if CRAFT_DFU_EMPTY
// Erases the first page of flash and reloads the option bytes, which restarts the chip: the ROM's check then finds
// the flash empty and stays in its bootloader. Runs from RAM, as the page it erases is the one the program starts
// in; installing a program writes the page again. Should power go in between, the flash is just as empty.
__attribute__((section(".ramfunc"), noinline, long_call)) static void erase_first_page_and_reload(void) {
    FLASH->KEYR = 0x45670123u;
    FLASH->KEYR = 0xCDEF89ABu;
    while (FLASH->SR & FLASH_SR_BSY) {}
    FLASH->CR |= FLASH_CR_PER;
    FLASH->AR = FLASH_BASE;
    FLASH->CR |= FLASH_CR_STRT;
    while (FLASH->SR & FLASH_SR_BSY) {}
    FLASH->CR &= ~FLASH_CR_PER;
    FLASH->OPTKEYR = 0x45670123u;
    FLASH->OPTKEYR = 0xCDEF89ABu;
    FLASH->CR |= FLASH_CR_OBL_LAUNCH;
    for (;;) {}
}
#endif

static void __attribute__((noreturn)) dfu(void) {
    usb_disconnect();                   // the host sees the serial port go before the DFU device comes
    wait_ms(100);
    __disable_irq();
#if CRAFT_DFU_EMPTY
    erase_first_page_and_reload();
#else
    craft_dfu_request = CRAFT_DFU_MAGIC;    // startup.c starts the ROM before anything else
    NVIC_SystemReset();
#endif
    for (;;) {}
}

const char craft_platform_help[] =
    "++dfu (restart into the chip's USB DFU bootloader)  "
    "++last (why it started)  ++hang [fault] (stop, for the watchdog to restart it)  ";

bool craft_platform_command(const char *line, bool trusted) {
    const char *a;
    if (craft_is_cmd(line, "dfu", &a)) {
        if (!trusted) { craft_reply("error: over USB only\n"); return true; }
        craft_reply("ok, the DFU device (STM32 BOOTLOADER) comes up in a moment\n");
        uint32_t t = ms;
        while (ms - t < 100) usb_poll();    // the reply leaves first
        dfu();
    }
    if (craft_is_cmd(line, "last", &a)) {
        craft_reply("last start: ");
        if (!(start_flags & RCC_CSR_IWDGRSTF) || !craft_fault_say()) craft_reply(start_cause());
        craft_reply("\n");
        return true;
    }
    if (craft_is_cmd(line, "hang", &a)) {
        // for tests of the watchdog: the program stops as a hung one would, and the chip starts again in 5 s
        if (!trusted) { craft_reply("error: over USB only\n"); return true; }
        craft_reply("ok, hanging: the watchdog restarts the chip in 5 s\n");
        uint32_t t = ms;
        while (ms - t < 100) usb_poll();    // the reply leaves first
        __disable_irq();
        if (a && !strcmp(a, "fault")) __asm volatile("udf #0");     // a fault instead: ++last says where
        for (;;) {}
    }
    if (craft_is_cmd(line, "wifi", &a)) {
        craft_reply("no radio on this board\n");
        return true;
    }
    return false;
}

// ++fw: no update bootloader on an STM32 yet; the way in is DFU
void fw_command(const char *args, bool trusted, void (*reply)(const char *)) {
    (void)args;
    (void)trusted;
    reply("fw-stm32 " CRAFT_VERSION " (" CRAFT_TARGET "), no update bootloader on this board: ++dfu, then install the .bin over DFU\n");
}

// ---- the USB serial port as a link

static void usb_sink(const void *data, size_t n) { usb_write(data, (uint32_t)n); }

void craft_init(const craft_device_t *device) {
    craft_fault_read();
    craft_set_device(device);
    start_cause_read();
    clock_init();
    watchdog_init();
    usb_init();
#if CRAFT_LOG
    start_log();
#endif
}

void craft_poll(void) {
    static craft_input_t usb_in = { .sink = usb_sink, .trusted = true };
    uint8_t b[64];
    watchdog_feed();
#if CRAFT_LOG
    craft_log_poll();
#endif
    usb_poll();
    for (int n; (n = usb_read(b, sizeof b)) > 0;)
        for (int i = 0; i < n; i++) craft_feed(&usb_in, b[i]);
}
