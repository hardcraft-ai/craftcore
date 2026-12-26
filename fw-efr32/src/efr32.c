// SPDX-License-Identifier: Apache-2.0
// The EFR32's and SiMG301's part of craftcore (common/platform.h): the clock, time, the watchdog, the unique id, the
// LED, ++fw, and a UART as the link of the line protocol.
//
// The chip runs from its own oscillators as a restart leaves them: on an EFR32MG22 and MG24 the core on the 20 MHz FSRCO and the
// peripherals on the 19 MHz HFRCO, on a SiMG301 both on the 38 MHz HFRCO. No crystal is needed. The UART (EUART0 or
// EUSART0, by the chip: CRAFT_UART in efr32.h; 115200 baud, 8N1, see baud_check() for Series 3) takes received bytes into a ring in
// its interrupt, so that a long reply sent meanwhile loses none. The watchdog (WDOG0, from the 1 kHz ULFRCO) runs
// from the start and is fed in craft_poll(), so a device that stops calling it restarts within four seconds; it
// stops while a debugger holds the core.
#include <string.h>

#include "craft.h"
#include "efr32.h"
#include "fault.h"
#include "line.h"
#include "log.h"
#include "platform.h"
#ifdef CRAFT_RADIO154
#include "ieee154.h"
#include "radio154.h"
#endif

#ifdef CRAFT_SERIES3
#define CORE_HZ   38000000u     // HFRCODPLL as a restart leaves it
#define UART_HZ   38000000u     // the same, the EM01 group C clock
#else
#define CORE_HZ   20000000u     // FSRCO
#define UART_HZ   19000000u     // HFRCODPLL as a restart leaves it, the EM01 group A (EUART0) or C (EUSART0) clock
#endif
#ifdef EMU_RSTCAUSE_WDOG1
#define WDOG1_FLAG EMU_RSTCAUSE_WDOG1
#else
#define WDOG1_FLAG 0u
#endif
#define BAUD      115200u
#define BAUD_FAST 1000000u      // the other speed a Series 3 kit's J-Link may have its serial port at

static volatile uint32_t ms;
void SysTick_Handler(void) { ms++; }
uint32_t craft_ms(void) { return ms; }
uint32_t SystemCoreClock = CORE_HZ;

static void wait_ms(uint32_t n) {
    uint32_t t = ms;
    while (ms - t < n) {}
}

static void clock_init(void) {
#ifdef CRAFT_SERIES3
    CMU->CLKEN0_SET = CMU_CLKEN0_GPIO | CMU_CLKEN0_WDOG0 | CMU_CLKEN0_ULFRCO | CMU_CLKEN0_BURAM;
    CMU->CLKEN1_SET = CMU_CLKEN1_EUSART0;
#else
    // Said, not assumed: what ran before, a bootloader too, may have left the core on another oscillator
    CMU->SYSCLKCTRL = CMU_SYSCLKCTRL_CLKSEL_FSRCO;
#ifdef CRAFT_EUSART
    CMU->CLKEN0_SET = CMU_CLKEN0_GPIO | CMU_CLKEN0_WDOG0 | CMU_CLKEN0_ULFRCO;
    CMU->CLKEN1_SET = CMU_CLKEN1_EUSART0;
#else
    CMU->CLKEN0_SET = CMU_CLKEN0_GPIO | CMU_CLKEN0_EUART0 | CMU_CLKEN0_WDOG0 | CMU_CLKEN0_ULFRCO;
#endif
#if CRAFT_LOG
    CMU->CLKEN0_SET = CMU_CLKEN0_BURAM;                             // log.c counts in it
#endif
#endif
    SysTick->LOAD = CORE_HZ / 1000 - 1;
    SysTick->VAL = 0;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_TICKINT_Msk | SysTick_CTRL_ENABLE_Msk;
}

// ---- why the chip started (++last): EMU's flags, which add up until they are cleared

static uint32_t start_flags;
static void start_read(void) {
    craft_fault_read();
    start_flags = EMU->RSTCAUSE;
    EMU->CMD = EMU_CMD_RSTCAUSECLR;
}

static const char *start_cause(void) {
    // Power on first: whatever else is up came with it. The pin last: it is the cause only when no other flag is up
    if (start_flags & EMU_RSTCAUSE_POR) return "power on";
    if (start_flags & (EMU_RSTCAUSE_WDOG0 | WDOG1_FLAG)) return "the watchdog (the program stopped calling craft_poll)";
    if (start_flags & EMU_RSTCAUSE_LOCKUP) return "a lockup (a fault inside a fault)";
    if (start_flags & EMU_RSTCAUSE_SYSREQ) return "a software reset (++rst, or a debugger)";
    if (start_flags & EMU_RSTCAUSE_EM4) return "the end of a deep sleep (EM4)";
    if (start_flags & ~EMU_RSTCAUSE_PIN) return "the supply dipped, or another cause of the chip's own";
    if (start_flags & EMU_RSTCAUSE_PIN) return "the reset pin (the button, or the J-Link)";
    return "nothing it knows";
}
static bool start_watchdog(void) { return !(start_flags & EMU_RSTCAUSE_POR) && start_flags & (EMU_RSTCAUSE_WDOG0 | WDOG1_FLAG); }

#if CRAFT_LOG
static void start_log(void) {
    const uint32_t f = start_flags;
    if (f & EMU_RSTCAUSE_POR) craft_log_start(CRAFT_START_POWER, 0, 0, true);
    else if (start_watchdog()) {
        if (fault_last.was) craft_log_start(CRAFT_START_FAULT, fault_last.pc, fault_last.lr, false);
        else craft_log_start(CRAFT_START_WATCHDOG, 0, 0, false);
    } else if (f & EMU_RSTCAUSE_LOCKUP) craft_log_start(CRAFT_START_OTHER, f, 0, false);
    else if (f & EMU_RSTCAUSE_SYSREQ) craft_log_start(CRAFT_START_ASKED, 0, 0, false);
    else if (f == EMU_RSTCAUSE_PIN) craft_log_start(CRAFT_START_PIN, 0, 0, false);
    else craft_log_start(CRAFT_START_OTHER, f, 0, false);
}
#endif

static void watchdog_init(void) {
    CMU->WDOG0CLKCTRL = CMU_WDOG0CLKCTRL_CLKSEL_ULFRCO;
    WDOG0->EN = 0;
    WDOG0->CFG = WDOG_CFG_PERSEL_SEL9;  // 2^12 + 1 cycles of 1 kHz: about four seconds
    WDOG0->EN = WDOG_EN_EN;
}
static inline void watchdog_feed(void) {
    if (!(WDOG0->SYNCBUSY & WDOG_SYNCBUSY_CMD)) WDOG0->CMD = WDOG_CMD_CLEAR;
}
void craft_watchdog(void) { watchdog_feed(); }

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
static volatile bool rx_bad;                                        // a frame without its stop bit

static void uart_baud(uint32_t baud) {
    // The divider: clock / (16 x baud) - 1, with eight fractional bits (the field's lowest three always zero)
    CRAFT_UART->CLKDIV = (uint32_t)((256ull * UART_HZ / (16ull * baud)) - 256) & _EUSART_CLKDIV_DIV_MASK;
    while (CRAFT_UART->SYNCBUSY) {}
}

void CRAFT_UART_IRQHandler(void) {
    while (CRAFT_UART->STATUS & EUSART_STATUS_RXFL) {
        uint8_t c = (uint8_t)CRAFT_UART->RXDATA;
        if (rx_head - rx_tail < sizeof rx) rx[rx_head++ % sizeof rx] = c;
    }
    if (CRAFT_UART->IF & EUSART_IF_FERR) rx_bad = true;
    CRAFT_UART->IF_CLR = EUSART_IF_RXFL | EUSART_IF_FERR;
}

#ifdef CRAFT_SERIES3
// A Series 3 kit's J-Link runs the chip's side of its serial port at a speed of the kit's own setting, whatever the
// computer asks for: 115200 baud on one kit, 1 Mbaud on another. So the speed is found from what comes in: a burst
// that ends without a line end and has bytes no text has, or broken frames, came at the other speed. The line that
// told it is lost. The speed found is kept in the chip's backup RAM (its last word), which outlives a
// restart and another program, so that this happens once after power-up.
#define baud_now (BURAM->RET[31].REG)

static bool baud_check(uint8_t c, bool got) {
    static uint32_t last, n;
    static uint8_t first;
    static bool odd, ended;
    if (got) {
        last = ms;
        if (!n++) first = c;
        ended = c == '\n' || c == '\r';
        if (c >= 0x7f || (c < 0x20 && !ended && c != '\t')) odd = true;
        return false;
    }
    if ((!n && !rx_bad) || ms - last < 20) return false;
    // a zero alone is a break or a glitch, as when the kit's port is opened, not a line
    bool wrong = n && !(n == 1 && !first) && (rx_bad || (odd && !ended));
    n = 0;
    odd = ended = rx_bad = false;
    if (!wrong) return false;
    baud_now = baud_now == BAUD ? BAUD_FAST : BAUD;
    uart_baud(baud_now);
    return true;
}
#endif

static void uart_init(void) {
#ifdef CRAFT_HIGH_PIN
    pin_set(CRAFT_HIGH_PORT, CRAFT_HIGH_PIN, true);
    pin_mode(CRAFT_HIGH_PORT, CRAFT_HIGH_PIN, _GPIO_P_MODEL_MODE0_PUSHPULL);
#endif
    pin_set(CRAFT_TX_PORT, CRAFT_TX_PIN, true);                     // idle high
    pin_mode(CRAFT_TX_PORT, CRAFT_TX_PIN, _GPIO_P_MODEL_MODE0_PUSHPULL);
    pin_set(CRAFT_RX_PORT, CRAFT_RX_PIN, true);                     // with a pull-up, for a line nobody drives
    pin_mode(CRAFT_RX_PORT, CRAFT_RX_PIN, _GPIO_P_MODEL_MODE0_INPUTPULL);
    // A route: the port in the low bits, the pin from bit 16
    CRAFT_UART_ROUTE.TXROUTE = CRAFT_TX_PORT | (CRAFT_TX_PIN << 16);
    CRAFT_UART_ROUTE.RXROUTE = CRAFT_RX_PORT | (CRAFT_RX_PIN << 16);
    CRAFT_UART_ROUTE.ROUTEEN = CRAFT_UART_TXPEN;

#ifdef CRAFT_EUSART
    CMU->EM01GRPCCLKCTRL = CMU_EM01GRPCCLKCTRL_CLKSEL_HFRCODPLL;
    CMU->EUSART0CLKCTRL = CMU_EUSART0CLKCTRL_CLKSEL_EM01GRPCCLK;
#else
    CMU->EUART0CLKCTRL = CMU_EUART0CLKCTRL_CLKSEL_EM01GRPACLK;
#endif
    CRAFT_UART->EN = 0;
    CRAFT_UART->CFG0 = EUSART_CFG0_OVS_X16;
    CRAFT_UART->FRAMECFG = EUSART_FRAMECFG_DATABITS_EIGHT | EUSART_FRAMECFG_STOPBITS_ONE;
    CRAFT_UART->EN = EUSART_EN_EN;
#ifdef CRAFT_SERIES3
    if (baud_now != BAUD_FAST) baud_now = BAUD;
    uart_baud(baud_now);
#else
    uart_baud(BAUD);
#endif
    CRAFT_UART->CMD = EUSART_CMD_RXEN | EUSART_CMD_TXEN;
    while (CRAFT_UART->SYNCBUSY) {}
    CRAFT_UART->IEN = EUSART_IEN_RXFL;
    NVIC_EnableIRQ(CRAFT_UART_IRQn);
}

static bool uart_sent;
static void uart_write(const void *data, size_t n) {
    const uint8_t *p = data;
    if (n) uart_sent = true;
    while (n--) {
        while (!(CRAFT_UART->STATUS & EUSART_STATUS_TXFL)) watchdog_feed();
        CRAFT_UART->TXDATA = *p++;
    }
}

// "Sent" is up only once something has been: with nothing sent since the start there is nothing to wait for
static void uart_flush(void) {
    while (uart_sent && !(CRAFT_UART->STATUS & EUSART_STATUS_TXC)) {}
}

void craft_platform_reboot(void) {
    uart_flush();
    wait_ms(5);
    NVIC_SystemReset();
}

#define LAST_HELP "++last (why it started)  ++hang [fault] (stop, for the watchdog to restart it)  "
#ifdef CRAFT_RADIO154
const char craft_platform_help[] = "++radio [help|ch|listen|scan|power|send] (IEEE 802.15.4: Thread, Zigbee)  " LAST_HELP;
#else
const char craft_platform_help[] = LAST_HELP;
#endif

bool craft_platform_command(const char *line, bool trusted) {
    const char *a;
    if (craft_is_cmd(line, "last", &a)) {
        craft_reply("last start: ");
        if (!start_watchdog() || !craft_fault_say()) craft_reply(start_cause());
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
        uart_flush();
        wait_ms(5);
        __disable_irq();
        if (a && !strcmp(a, "fault")) __asm volatile("udf #0");     // a fault instead: ++last says where
        for (;;) {}
    }
#ifdef CRAFT_RADIO154
    if (craft_is_cmd(line, "radio", &a)) {
        ieee154_command(a);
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
    reply("fw-efr32 " CRAFT_VERSION " (" CRAFT_TARGET "), no update bootloader: install the .bin or .hex through the "
          "debug port (the console's Debug probe, with the kit's own J-Link)\n");
}

// ---- the UART as a link

static void uart_sink(const void *data, size_t n) { uart_write(data, n); }

void craft_init(const craft_device_t *device) {
    start_read();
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
#ifdef CRAFT_SERIES3
    if (baud_check(0, false)) uart_in.len = 0;                      // what was read at the wrong speed is no line
#endif
    while (rx_tail != rx_head) {
        uint8_t c = rx[rx_tail++ % sizeof rx];
#ifdef CRAFT_SERIES3
        baud_check(c, true);
#endif
        craft_feed(&uart_in, c);
    }
#ifdef CRAFT_RADIO154
    radio154_poll();
#endif
}
