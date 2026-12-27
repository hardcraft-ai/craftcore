// SPDX-License-Identifier: Apache-2.0
// The SAM and PIC32CM part of craftcore (common/platform.h): the clocks, time, the watchdog, the serial number, the
// LED, ++fw, why it started (++last), and a SERCOM as the link of the line protocol.
//
// A SAM E51's core runs at 120 MHz from a PLL on the chip's own 48 MHz oscillator, its parts at 48 MHz; a PIC32CM MC
// runs at 48 MHz altogether. The UART (115200 baud, 8N1) takes received bytes into a ring in its interrupt, so that a
// long reply sent meanwhile loses none. The watchdog runs from the start and is fed in craft_poll(): a device that
// stops calling it restarts in four seconds.
#include <string.h>

#include "craft.h"
#include "fault.h"
#include "line.h"
#include "log.h"
#include "platform.h"
#include "sam.h"

#define BAUD 115200u

uint32_t SystemCoreClock = SAM_CORE_HZ;

static volatile uint32_t ms;
void SysTick_Handler(void) { ms++; }
uint32_t craft_ms(void) { return ms; }

static void clock_init(void) {
#if SAM_E5X
    // The oscillator (DFLL48M) runs from the start: undivided for the parts, 2 MHz for the PLL to multiply by 60
    CMCC_REGS->CMCC_CTRL = CMCC_CTRL_CEN_Msk;
    GCLK_REGS->GCLK_GENCTRL[SAM_PER_GEN] = GCLK_GENCTRL_SRC_DFLL | GCLK_GENCTRL_DIV(1) | GCLK_GENCTRL_GENEN_Msk;
    GCLK_REGS->GCLK_GENCTRL[2] = GCLK_GENCTRL_SRC_DFLL | GCLK_GENCTRL_DIV(24) | GCLK_GENCTRL_GENEN_Msk;
    while (GCLK_REGS->GCLK_SYNCBUSY) {}
    GCLK_REGS->GCLK_PCHCTRL[OSCCTRL_GCLK_ID_FDPLL0] = GCLK_PCHCTRL_GEN(2) | GCLK_PCHCTRL_CHEN_Msk;
    while (!(GCLK_REGS->GCLK_PCHCTRL[OSCCTRL_GCLK_ID_FDPLL0] & GCLK_PCHCTRL_CHEN_Msk)) {}
    OSCCTRL_REGS->DPLL[0].OSCCTRL_DPLLRATIO = OSCCTRL_DPLLRATIO_LDR(59);
    while (OSCCTRL_REGS->DPLL[0].OSCCTRL_DPLLSYNCBUSY) {}
    OSCCTRL_REGS->DPLL[0].OSCCTRL_DPLLCTRLB = OSCCTRL_DPLLCTRLB_REFCLK_GCLK | OSCCTRL_DPLLCTRLB_LBYPASS_Msk;       // its lock signal drops out now and then
    OSCCTRL_REGS->DPLL[0].OSCCTRL_DPLLCTRLA = OSCCTRL_DPLLCTRLA_ENABLE_Msk;
    while (OSCCTRL_REGS->DPLL[0].OSCCTRL_DPLLSYNCBUSY) {}
    while (!(OSCCTRL_REGS->DPLL[0].OSCCTRL_DPLLSTATUS & OSCCTRL_DPLLSTATUS_CLKRDY_Msk)) {}
    GCLK_REGS->GCLK_GENCTRL[0] = GCLK_GENCTRL_SRC_DPLL0 | GCLK_GENCTRL_DIV(1) | GCLK_GENCTRL_GENEN_Msk;
    while (GCLK_REGS->GCLK_SYNCBUSY) {}
#else
    NVMCTRL_REGS->NVMCTRL_CTRLB = (NVMCTRL_REGS->NVMCTRL_CTRLB & ~NVMCTRL_CTRLB_RWS_Msk) | NVMCTRL_CTRLB_RWS(2);
    OSCCTRL_REGS->OSCCTRL_OSC48MDIV = OSCCTRL_OSC48MDIV_DIV(0);     // starts at a twelfth
    while (OSCCTRL_REGS->OSCCTRL_OSC48MSYNCBUSY) {}
#endif
    SysTick->LOAD = SAM_CORE_HZ / 1000 - 1;
    SysTick->VAL = 0;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_TICKINT_Msk | SysTick_CTRL_ENABLE_Msk;
}

// ---- the watchdog, on the chip's own 1 kHz

static inline void watchdog_feed(void) {
    if (!(WDT_REGS->WDT_SYNCBUSY & WDT_SYNCBUSY_CLEAR_Msk)) WDT_REGS->WDT_CLEAR = WDT_CLEAR_CLEAR_KEY;
}
static void watchdog_init(void) {
    if (WDT_REGS->WDT_CTRLA & WDT_CTRLA_ENABLE_Msk) return;         // the chip's fuses have it on already
    WDT_REGS->WDT_CONFIG = WDT_CONFIG_PER_CYC4096;
    WDT_REGS->WDT_CTRLA = WDT_CTRLA_ENABLE_Msk;
    while (WDT_REGS->WDT_SYNCBUSY) {}
}

// ---- why the chip started (++last): one bit of the reset controller for the last reset, there until the next

static uint8_t start_flags;

static const char *start_cause(void) {
    if (start_flags & RSTC_RCAUSE_WDT_Msk) return "the watchdog (the program stopped calling craft_poll)";
    if (start_flags & RSTC_RCAUSE_SYST_Msk) return "a software reset (++rst, or a debugger)";
    if (start_flags & RSTC_RCAUSE_EXT_Msk) return "the reset pin (the button, or a debugger)";
    if (start_flags & (RSTC_RCAUSE_BODCORE_Msk | RSTC_RCAUSE_BODVDD_Msk)) return "the supply dipped";
    if (start_flags & RSTC_RCAUSE_POR_Msk) return "power on";
#ifdef RSTC_RCAUSE_NVM_Msk
    if (start_flags & RSTC_RCAUSE_NVM_Msk) return "the flash controller (banks swapped)";
#endif
#ifdef RSTC_RCAUSE_BACKUP_Msk
    if (start_flags & RSTC_RCAUSE_BACKUP_Msk) return "woken from its deepest sleep";
#endif
    return "nothing it knows";
}

#if CRAFT_LOG
static void start_log(void) {
    const uint8_t f = start_flags;
    const bool power = f & (RSTC_RCAUSE_POR_Msk | RSTC_RCAUSE_BODCORE_Msk | RSTC_RCAUSE_BODVDD_Msk);
    if (power) craft_log_start(CRAFT_START_POWER, 0, 0, true);
    else if ((f & RSTC_RCAUSE_WDT_Msk) && fault_last.was) craft_log_start(CRAFT_START_FAULT, fault_last.pc, fault_last.lr, false);
    else if (f & RSTC_RCAUSE_WDT_Msk) craft_log_start(CRAFT_START_WATCHDOG, 0, 0, false);
    else if (f & RSTC_RCAUSE_SYST_Msk) craft_log_start(CRAFT_START_ASKED, 0, 0, false);
    else if (f & RSTC_RCAUSE_EXT_Msk) craft_log_start(CRAFT_START_PIN, 0, 0, false);
    else craft_log_start(CRAFT_START_OTHER, f, 0, false);
}
#endif

size_t craft_platform_uid(uint8_t *out, size_t max) {
#if SAM_E5X
    static const uint32_t at[4] = { 0x008061fc, 0x00806010, 0x00806014, 0x00806018 };
#else
    static const uint32_t at[4] = { 0x0080a00c, 0x0080a040, 0x0080a044, 0x0080a048 };
#endif
    size_t n = max < 16 ? max : 16;
    for (size_t i = 0; i < n; i++) out[i] = (uint8_t)(*(const volatile uint32_t *)at[i / 4] >> (24 - 8 * (i % 4)));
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
    if (high) SAM_PORT(CRAFT_LED_PIN)->PORT_OUTSET = SAM_BIT(CRAFT_LED_PIN); else SAM_PORT(CRAFT_LED_PIN)->PORT_OUTCLR = SAM_BIT(CRAFT_LED_PIN);
    SAM_PORT(CRAFT_LED_PIN)->PORT_PINCFG[CRAFT_LED_PIN & 31] = 0;
    SAM_PORT(CRAFT_LED_PIN)->PORT_DIRSET = SAM_BIT(CRAFT_LED_PIN);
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
static sercom_usart_int_registers_t *uart;

static void uart_irq(int n) {
    (void)n;
    while (uart->SERCOM_INTFLAG & SERCOM_USART_INT_INTFLAG_RXC_Msk) {
        const uint16_t status = uart->SERCOM_STATUS;                // of the byte about to be read
        uint8_t c = (uint8_t)uart->SERCOM_DATA;
        uart->SERCOM_STATUS = status;
        if (status & SERCOM_USART_INT_STATUS_FERR_Msk) continue;    // not a byte: the debugger moves the line when its port is opened
        if (rx_head - rx_tail < sizeof rx) rx[rx_head++ % sizeof rx] = c;
    }
}

static void uart_init(void) {
    const int pin[3] = { CRAFT_TX_PIN, CRAFT_RX_PIN, -1 };
    const uint8_t pads[3] = { SAM_E5X ? 1 : 5, 15, 0 };
    int pad[3], fn[3], n = sam_sercom_find(pin, pads, pad, fn);
    if (n < 0) return;                                              // CRAFT_UART names pins no UART has
    sam_sercom_take(n);
    sam_usart(n, pad[0], pad[1], BAUD);
    uart = &sam_sercom(n)->USART_INT;
    for (int k = 0; k < 2; k++) sam_pin_mux(pin[k], fn[k]);
    sam_sercom_irq(n, uart_irq);
}

static void uart_write(const void *data, size_t n) {
    const uint8_t *p = data;
    while (uart && n--) {
        while (!(uart->SERCOM_INTFLAG & SERCOM_USART_INT_INTFLAG_DRE_Msk)) watchdog_feed();
        uart->SERCOM_DATA = *p++;
    }
}

void craft_platform_reboot(void) {
    uint32_t t = ms;
    while (ms - t < 5) {}                                           // the last bytes out
    NVIC_SystemReset();
}

const char craft_platform_help[] =
    "++last (why it started)  ++hang [fault] (stop, for the watchdog to restart it)  ";

bool craft_platform_command(const char *line, bool trusted) {
    const char *a;
    if (craft_is_cmd(line, "last", &a)) {
        craft_reply("last start: ");
        if (!(start_flags & RSTC_RCAUSE_WDT_Msk) || !craft_fault_say()) craft_reply(start_cause());
        craft_reply("\n");
        return true;
    }
    if (craft_is_cmd(line, "hang", &a)) {
        // for tests of the watchdog: the program stops as a hung one would, and the chip starts again in 4 s
        if (!trusted) { craft_reply("error: over the serial port only\n"); return true; }
        craft_reply("ok, hanging: the watchdog restarts the chip in 4 s\n");
        uint32_t t = ms;
        while (ms - t < 5) {}                                       // the last bytes out
        __disable_irq();
        if (a && !strcmp(a, "fault")) __asm volatile("udf #0");     // a fault instead: ++last says where
        for (;;) {}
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
    reply("fw-sam " CRAFT_VERSION " (" CRAFT_TARGET "), no update bootloader: install the .bin or .hex through the "
          "debug port (the console's Debug probe, with the board's own debugger)\n");
}

static void uart_sink(const void *data, size_t n) { uart_write(data, n); }

void craft_init(const craft_device_t *device) {
    craft_fault_read();
    start_flags = (uint8_t)RSTC_REGS->RSTC_RCAUSE;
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
