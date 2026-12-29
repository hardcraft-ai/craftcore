// SPDX-License-Identifier: Apache-2.0
// The MAX32657's part of craftcore (common/platform.h): the clock, time, the watchdog, the serial number, the LED,
// ++fw, why it started (++last), and the UART as the link of the line protocol.
//
// The core runs at 50 MHz from the chip's own oscillator (IPO), the peripherals at half of it. The UART (115200 baud,
// 8N1) takes received bytes into a ring in its interrupt, so that a long reply sent meanwhile loses none. The
// watchdog runs from the start and is fed in craft_poll(): a device that stops calling it restarts in some five
// seconds.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "craft.h"
#include "fault.h"
#include "line.h"
#include "log.h"
#include "max32.h"
#include "platform.h"

#define CORE_HZ   50000000u
#define PCLK_HZ   (CORE_HZ / 2)
#define BAUD      115200u

uint32_t SystemCoreClock = CORE_HZ;

static volatile uint32_t ms;
void SysTick_Handler(void) { ms++; }
uint32_t craft_ms(void) { return ms; }

static void wait_ms(uint32_t n) {
    uint32_t t = ms;
    while (ms - t < n) {}
}

static void clock_init(void) {
    MXC_GCR->clkctrl |= MXC_F_GCR_CLKCTRL_IPO_EN;
    while (!(MXC_GCR->clkctrl & MXC_F_GCR_CLKCTRL_IPO_RDY)) {}
    MXC_GCR->clkctrl &= ~(MXC_F_GCR_CLKCTRL_SYSCLK_SEL | MXC_F_GCR_CLKCTRL_SYSCLK_DIV);     // IPO, undivided
    while (!(MXC_GCR->clkctrl & MXC_F_GCR_CLKCTRL_SYSCLK_RDY)) {}
    MXC_ICC->ctrl |= MXC_F_ICC_CTRL_EN;                             // the cache before the flash
    MXC_GCR->pclkdis0 &= ~(MXC_F_GCR_PCLKDIS0_GPIO0 | MXC_F_GCR_PCLKDIS0_UART);
    MXC_GCR->pclkdis1 &= ~MXC_F_GCR_PCLKDIS1_WDT;
    SysTick->LOAD = CORE_HZ / 1000 - 1;
    SysTick->VAL = 0;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_TICKINT_Msk | SysTick_CTRL_ENABLE_Msk;
}

// ---- the watchdog: each of its commands is two writes that belong together

static void wdt_pair(uint32_t a, uint32_t b) {
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    MXC_WDT->rst = a;
    MXC_WDT->rst = b;
    __set_PRIMASK(primask);
}
static inline void watchdog_feed(void) { wdt_pair(0xa5, 0x5a); }

static void watchdog_init(void) {
    wdt_pair(0xde, 0xad);                                           // off
    MXC_WDT->ctrl &= ~MXC_F_WDT_CTRL_EN;
    MXC_WDT->clksel = 0;                                            // the peripheral clock
    // Restarts the chip 2^27 clocks (5.4 s) after the last feeding; the interrupt that could come first stays off
    MXC_WDT->ctrl = (MXC_V_WDT_CTRL_RST_LATE_VAL_WDT2POW27 << MXC_F_WDT_CTRL_RST_LATE_VAL_POS)
                  | (MXC_V_WDT_CTRL_INT_LATE_VAL_WDT2POW26 << MXC_F_WDT_CTRL_INT_LATE_VAL_POS)
                  | MXC_F_WDT_CTRL_WDT_RST_EN;
    watchdog_feed();
    wdt_pair(0xfe, 0xed);                                           // on
    MXC_WDT->ctrl |= MXC_F_WDT_CTRL_EN;
}

// ---- why the chip started (++last). The chip has no register that says it, only the watchdog's flag for a restart of
// its own. The rest is told by RAM, which every restart leaves and a loss of the supply does not: a word that says
// this program ran here, and another that it asked for the restart itself.

#define RAN   0x5afe57a7u
#define ASKED 0xa5cedf02u
static struct { uint32_t ran, asked; } kept __attribute__((section(".noinit")));
static enum { BY_POWER, BY_WATCHDOG, BY_ASKING, BY_PIN } start_by;

static void start_cause_read(void) {
    const bool late = MXC_WDT->ctrl & MXC_F_WDT_CTRL_RST_LATE;       // (RST_EARLY reads as one always)
    start_by = kept.ran != RAN ? BY_POWER : late ? BY_WATCHDOG : kept.asked == ASKED ? BY_ASKING : BY_PIN;
    MXC_WDT->ctrl &= ~MXC_F_WDT_CTRL_RST_LATE;
    kept.ran = RAN;
    kept.asked = 0;
    craft_fault_read();
}

static const char *start_cause(void) {
    switch (start_by) {
    case BY_POWER:    return "power on";
    case BY_WATCHDOG: return "the watchdog (the program stopped calling craft_poll)";
    case BY_ASKING:   return "a software reset (++rst)";
    default:          return "the reset pin (the button, or a debugger)";
    }
}

#if CRAFT_LOG
static void start_log(void) {
    if (start_by == BY_POWER) craft_log_start(CRAFT_START_POWER, 0, 0, true);
    else if (start_by == BY_WATCHDOG && fault_last.was) craft_log_start(CRAFT_START_FAULT, fault_last.pc, fault_last.lr, false);
    else if (start_by == BY_WATCHDOG) craft_log_start(CRAFT_START_WATCHDOG, 0, 0, false);
    else craft_log_start(start_by == BY_ASKING ? CRAFT_START_ASKED : CRAFT_START_PIN, 0, 0, false);
}
#endif

// ---- the flash. Read from RAM, with the cache off and interrupts held: the flash controller keeps the correction bits
// of what was read last, and code fetched from the flash in between would change them.

__attribute__((section(".ramfunc"), noinline, long_call))
static int flash_line(uint32_t addr, uint32_t w[8]) {
    uint32_t primask = __get_PRIMASK(), cache = MXC_ICC->ctrl;
    int blank = 0;
    __disable_irq();
    MXC_ICC->ctrl = cache & ~MXC_F_ICC_CTRL_EN;
    // another line first, so that this one is read from the flash and not from its line buffer
    (void)*(volatile uint32_t *)(MAX32_FLASH + ((addr + 64 - MAX32_FLASH) & (MAX32_FLASH_SIZE - 1)));
    MXC_GCR->eccerr = MXC_F_GCR_ECCERR_FLASH;                       // both flags clear by writing a one
    MXC_GCR->eccced = MXC_F_GCR_ECCCED_FLASH;
    for (int i = 0; i < 8; i++) w[i] = ((volatile uint32_t *)addr)[i];
    if (MXC_GCR->eccerr & MXC_F_GCR_ECCERR_FLASH) {
        uint32_t ecc = MXC_FLC->eccdata;                            // nine bits for each 16 bytes, all ones when erased
        for (int half = 0; half < 2; half++) {
            uint32_t *h = w + half * 4;
            if (((ecc >> (half * 16)) & 0x1ff) == 0x1ff && (h[0] & h[1] & h[2]) == 0xffffffffu && h[3] == 0xfdffffffu) {
                h[3] = 0xffffffffu;
                blank |= 1 << half;
            }
        }
        if (!blank && !(MXC_GCR->eccced & MXC_F_GCR_ECCCED_FLASH)) blank = -1;     // more than could be corrected
        MXC_GCR->eccerr = MXC_F_GCR_ECCERR_FLASH;
        MXC_GCR->eccced = MXC_F_GCR_ECCCED_FLASH;
    }
    MXC_ICC->ctrl = cache;
    __set_PRIMASK(primask);
    return blank;
}

int max32_flash_read(uint32_t addr, void *to, size_t n) {
    uint8_t *out = to;
    int blank = 0;
    if (addr < MAX32_FLASH || addr - MAX32_FLASH > MAX32_FLASH_SIZE || n > MAX32_FLASH_SIZE - (addr - MAX32_FLASH)) return -1;
    while (n) {
        uint32_t w[8], at = addr & 31;
        size_t k = 32 - at < n ? 32 - at : n;
        int b = flash_line(addr - at, w);
        if (b < 0) return -1;
        if ((b & 1) && at < 16) blank++;
        if ((b & 2) && at + k > 16) blank++;
        memcpy(out, (uint8_t *)w + at, k);
        out += k; addr += k; n -= k;
    }
    return blank;
}

// The serial number, from the flash's information block: two pairs of words hold 48 bits each, the last eight of them
// its checksum, which is left out. The block is opened for reading and closed again; nothing here writes it.
size_t craft_platform_uid(uint8_t *out, size_t max) {
    const volatile uint32_t *info = (const volatile uint32_t *)0x12000000u;
    uint8_t id[12];
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    MXC_FLC->actrl = 0x1234;
    MXC_FLC->actrl = 0x55bcbe69;
    MXC_FLC->actrl = 0x7688c189;
    MXC_FLC->actrl = 0x82306612;
    for (int i = 0; i < 2; i++) {
        uint64_t v = (info[2 * i] >> 15) | ((uint64_t)(info[2 * i + 1] & 0x7fffffff) << 17);
        memcpy(id + 6 * i, &v, 6);
    }
    MXC_FLC->actrl = 0xdeadbeef;
    __set_PRIMASK(primask);
    size_t n = max < 11 ? max : 11;
    memcpy(out, id, n);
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
    if (high) MXC_GPIO0->out_set = 1u << CRAFT_LED_PIN; else MXC_GPIO0->out_clr = 1u << CRAFT_LED_PIN;
    MXC_GPIO0->en0_set = 1u << CRAFT_LED_PIN;                       // each time: a module may have had the pin meanwhile
    MXC_GPIO0->outen_set = 1u << CRAFT_LED_PIN;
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

// The J-Link holds the line low for a moment when its port is first opened. The UART takes that for a zero byte, says
// only after it that its stop bit was missing (RX_FERR), and then gives one or two of all ones as the line rises: none is taken.
void UART_IRQHandler(void) {
    static uint32_t broken_at;
    static bool broken;
    MXC_UART->intfl = MXC_UART->intfl;
    while (!(MXC_UART->status & MXC_F_UART_STATUS_RX_EM)) {
        uint8_t c = (uint8_t)MXC_UART->fifo;
        if (!c) {                                                   // two bits' time for the flag: no text has a zero
            const uint32_t from = SysTick->VAL, wait = 2 * CORE_HZ / BAUD;
            while (!(MXC_UART->intfl & MXC_F_UART_INTFL_RX_FERR) && (from - SysTick->VAL + (from < SysTick->VAL ? SysTick->LOAD + 1 : 0)) < wait) {}
            if (MXC_UART->intfl & MXC_F_UART_INTFL_RX_FERR) {
                MXC_UART->intfl = MXC_F_UART_INTFL_RX_FERR;
                broken_at = ms;
                broken = true;
                continue;
            }
        }
        if (ms - broken_at >= 100) broken = false;
        if (c == 0xff && broken) continue;
        if (rx_head - rx_tail < sizeof rx) rx[rx_head++ % sizeof rx] = c;
    }
}

static void uart_init(void) {
    const uint32_t pins = 1u << CRAFT_TX_PIN | 1u << CRAFT_RX_PIN;
    MXC_GCR->rst0 = MXC_F_GCR_RST0_UART;
    while (MXC_GCR->rst0 & MXC_F_GCR_RST0_UART) {}
    MXC_UART->osr = 5;
    MXC_UART->clkdiv = (PCLK_HZ + BAUD / 2) / BAUD;
    MXC_UART->ctrl = (1u << MXC_F_UART_CTRL_RX_THD_VAL_POS)
                   | (MXC_V_UART_CTRL_CHAR_SIZE_8BITS << MXC_F_UART_CTRL_CHAR_SIZE_POS) | MXC_F_UART_CTRL_CLK_EN;
    while (!(MXC_UART->ctrl & MXC_F_UART_CTRL_CLK_RDY)) {}
    // The pins to their first function, the UART's, with a pull-up for a line nobody drives
    MXC_GPIO0->padctrl |= pins;
    MXC_GPIO0->pssel |= pins;
    MXC_GPIO0->inen |= 1u << CRAFT_RX_PIN;                          // a pin hears nothing before its input is on
    MXC_GPIO0->en2_clr = pins;
    MXC_GPIO0->en1_clr = pins;
    MXC_GPIO0->en0_clr = pins;
    MXC_UART->inten = MXC_F_UART_INTEN_RX_THD;
    NVIC_EnableIRQ(UART_IRQn);
}

static void uart_write(const void *data, size_t n) {
    const uint8_t *p = data;
    while (n--) {
        while (MXC_UART->status & MXC_F_UART_STATUS_TX_FULL) watchdog_feed();
        MXC_UART->fifo = *p++;
    }
}

void craft_platform_reboot(void) {
    while (MXC_UART->status & MXC_F_UART_STATUS_TX_BUSY) {}
    wait_ms(5);
    kept.asked = ASKED;
    NVIC_SystemReset();
}

const char craft_platform_help[] =
    "++last (why it started)  ++hang [fault] (stop, for the watchdog to restart it)  "
    "++flash [ADDR] (32 bytes of it)  ";

static void flash_say(const char *a) {
    const uint32_t at = a ? (uint32_t)strtoul(a, NULL, 16) : MAX32_FLASH;
    uint8_t d[32];
    char b[16 + 2 * sizeof d + 24];
    const int blank = max32_flash_read(at, d, sizeof d);
    if (blank < 0) { craft_reply("error: not readable flash (it is 11000000..110fffff)\n"); return; }
    int n = snprintf(b, sizeof b, "%08lx ", (unsigned long)at);
    for (size_t i = 0; i < sizeof d; i++) n += snprintf(b + n, sizeof b - (size_t)n, "%02x", d[i]);
    snprintf(b + n, sizeof b - (size_t)n, " blank %d\n", blank);
    craft_reply(b);
}

bool craft_platform_command(const char *line, bool trusted) {
    const char *a;
    if (craft_is_cmd(line, "last", &a)) {
        craft_reply("last start: ");
        if (start_by != BY_WATCHDOG || !craft_fault_say()) craft_reply(start_cause());
        craft_reply("\n");
        return true;
    }
    if (craft_is_cmd(line, "hang", &a)) {
        // for tests of the watchdog: the program stops as a hung one would, and the chip starts again within 6 s
        if (!trusted) { craft_reply("error: over the serial port only\n"); return true; }
        craft_reply("ok, hanging: the watchdog restarts the chip within 6 s\n");
        while (MXC_UART->status & MXC_F_UART_STATUS_TX_BUSY) {}
        __disable_irq();
        if (a && !strcmp(a, "fault")) __asm volatile("udf #0");     // a fault instead: ++last says where
        for (;;) {}
    }
    if (craft_is_cmd(line, "flash", &a)) {
        if (!trusted) { craft_reply("error: over the serial port only\n"); return true; }
        flash_say(a);
        return true;
    }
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
    reply("fw-max32 " CRAFT_VERSION " (" CRAFT_TARGET "), no update bootloader: install the .bin or .hex through the "
          "debug port (the console's Debug probe, with the kit's own J-Link)\n");
}

static void uart_sink(const void *data, size_t n) { uart_write(data, n); }

void craft_init(const craft_device_t *device) {
    MXC_GCR->pclkdis1 &= ~MXC_F_GCR_PCLKDIS1_WDT;                   // its flag is read before it is set up again
    start_cause_read();
    craft_set_device(device);
    clock_init();
    watchdog_init();
    uart_init();
#if CRAFT_LOG
    start_log();
#endif
}

void craft_poll(void) {
    // The serial port of a debug probe is as trusted as USB: whoever holds it holds the debug port too
    static craft_input_t uart_in = { .sink = uart_sink, .trusted = true };
    watchdog_feed();
#if CRAFT_LOG
    craft_log_poll();
#endif
    while (rx_tail != rx_head) craft_feed(&uart_in, rx[rx_tail++ % sizeof rx]);
}
