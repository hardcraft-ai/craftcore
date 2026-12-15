// SPDX-License-Identifier: Apache-2.0
// The CC26x2's part of craftcore (common/platform.h): the clock, time, the watchdog, the unique id, the LED, ++fw,
// and a UART as the link of the line protocol.
//
// The core runs at 48 MHz from the chip's own oscillator, as its boot leaves it. The UART (UART0, 115200 baud, 8N1)
// takes received bytes into a ring in its interrupt, so that a long reply sent meanwhile loses none. The watchdog
// runs from the start and is fed in craft_poll(): a device that stops calling it restarts within four seconds. It
// stops while a debugger holds the core.
#include "craft.h"
#include "cc26x2.h"
#include "ieee154.h"
#include "line.h"
#include "platform.h"
#include "radio154.h"

#define CORE_HZ   48000000u
#define BAUD      115200u
#define WDT_HZ    (CORE_HZ / 32)
#define WDT_KEY   0x1acce551u

static volatile uint32_t ms;
void SysTick_Handler(void) { ms++; }
uint32_t craft_ms(void) { return ms; }
uint32_t SystemCoreClock = CORE_HZ;

static void wait_ms(uint32_t n) {
    uint32_t t = ms;
    while (ms - t < n) {}
}

// The power domains of the pins and the UART on, then their clocks
static void clock_init(void) {
    HWREG(PRCM_BASE + PRCM_O_PDCTL0) |= PRCM_PDCTL0_PERIPH_ON | PRCM_PDCTL0_SERIAL_ON;
    const uint32_t on = PRCM_PDSTAT0_PERIPH_ON | PRCM_PDSTAT0_SERIAL_ON;
    while ((HWREG(PRCM_BASE + PRCM_O_PDSTAT0) & on) != on) {}
    HWREG(PRCM_BASE + PRCM_O_GPIOCLKGR) = PRCM_GPIOCLKGR_CLK_EN;
    HWREG(PRCM_BASE + PRCM_O_UARTCLKGR) = PRCM_UARTCLKGR_CLK_EN_UART0;
    HWREG(PRCM_BASE + PRCM_O_CLKLOADCTL) = PRCM_CLKLOADCTL_LOAD;
    while (!(HWREG(PRCM_BASE + PRCM_O_CLKLOADCTL) & PRCM_CLKLOADCTL_LOAD_DONE)) {}
    HWREG(AON_BATMON_BASE + AON_BATMON_O_CTL) = AON_BATMON_CTL_MEAS_EN | AON_BATMON_CTL_CALC_EN;
    SysTick->LOAD = CORE_HZ / 1000 - 1;
    SysTick->VAL = 0;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_TICKINT_Msk | SysTick_CTRL_ENABLE_Msk;
}

// The watchdog counts down twice: the first time it would give an interrupt (left off here), the second it restarts
void craft_watchdog(void) {
    HWREG(WDT_BASE + WDT_O_LOCK) = WDT_KEY;
    HWREG(WDT_BASE + WDT_O_ICR) = 1;
    HWREG(WDT_BASE + WDT_O_LOAD) = 2 * WDT_HZ;
    HWREG(WDT_BASE + WDT_O_LOCK) = 0;
}
static void watchdog_init(void) {
    HWREG(WDT_BASE + WDT_O_LOCK) = WDT_KEY;
    HWREG(WDT_BASE + WDT_O_LOAD) = 2 * WDT_HZ;
    HWREG(WDT_BASE + WDT_O_TEST) = WDT_TEST_STALL_EN;
    HWREG(WDT_BASE + WDT_O_CTL) = WDT_CTL_RESEN_EN | WDT_CTL_INTEN_EN;
    HWREG(WDT_BASE + WDT_O_LOCK) = 0;
}

// The IEEE 802.15.4 address the factory gave the chip
size_t craft_platform_uid(uint8_t *out, size_t max) {
    uint32_t id[2] = { HWREG(FCFG1_BASE + FCFG1_O_MAC_15_4_1), HWREG(FCFG1_BASE + FCFG1_O_MAC_15_4_0) };
    size_t n = max < 8 ? max : 8;
    for (size_t i = 0; i < n; i++) out[i] = (uint8_t)(id[i / 4] >> (24 - 8 * (i % 4)));
    return n;
}

// ---- LED: CRAFT_LED in the build gives its pin and whether it lights low

#ifdef CRAFT_LED_PIN
static bool led_on, led_ready;
void craft_led(bool on) {
#ifdef CRAFT_LED_LOW
    bool high = !on;
#else
    bool high = on;
#endif
    HWREG(GPIO_BASE + (high ? GPIO_O_DOUTSET31_0 : GPIO_O_DOUTCLR31_0)) = 1u << CRAFT_LED_PIN;
    if (!led_ready) {
        IOCFG(CRAFT_LED_PIN) = IOC_IOCFG0_PORT_ID_GPIO | IOC_IOCFG0_PULL_CTL_DIS;
        HWREG(GPIO_BASE + GPIO_O_DOE31_0) |= 1u << CRAFT_LED_PIN;
        led_ready = true;
    }
    led_on = on;
}
bool craft_led_state(void) { return led_on; }
#else
void craft_led(bool on) { (void)on; }
bool craft_led_state(void) { return false; }
#endif

// ---- the UART

#define UART(reg) HWREG(UART0_BASE + UART_O_##reg)

static uint8_t rx[512];
static volatile uint32_t rx_head, rx_tail;

void UART0_IRQHandler(void) {
    UART(ICR) = UART_ICR_RXIC | UART_ICR_RTIC;
    while (!(UART(FR) & UART_FR_RXFE)) {
        uint8_t c = (uint8_t)UART(DR);
        if (rx_head - rx_tail < sizeof rx) rx[rx_head++ % sizeof rx] = c;
    }
}

static void uart_init(void) {
    UART(CTL) = 0;
    uint32_t div = (CORE_HZ * 4u + BAUD / 2) / BAUD;                // 64ths of clock / (16 x baud)
    UART(IBRD) = div >> 6;
    UART(FBRD) = div & 63;
    UART(LCRH) = UART_LCRH_WLEN_8 | UART_LCRH_FEN_EN;
    UART(IFLS) = UART_IFLS_RXSEL_4_8;
    UART(ICR) = 0xfff;
    UART(IMSC) = UART_IMSC_RXIM | UART_IMSC_RTIM;                   // half full, or a pause after some bytes
    UART(CTL) = UART_CTL_UARTEN | UART_CTL_TXE | UART_CTL_RXE;
    IOCFG(CRAFT_TX_PIN) = IOC_IOCFG0_PORT_ID_UART0_TX | IOC_IOCFG0_PULL_CTL_DIS;
    IOCFG(CRAFT_RX_PIN) = IOC_IOCFG0_PORT_ID_UART0_RX | IOC_IOCFG0_PULL_CTL_UP | IOC_IOCFG0_IE;
    NVIC_EnableIRQ(UART0_IRQn);
}

static void uart_write(const void *data, size_t n) {
    const uint8_t *p = data;
    while (n--) {
        while (UART(FR) & UART_FR_TXFF) craft_watchdog();
        UART(DR) = *p++;
    }
}

// The program from its start again, without the boot ROM: the peripherals off, then as the ROM would start it
static void __attribute__((noreturn, naked)) start(uint32_t sp, uint32_t pc) {
    __asm volatile("msr msp, r0\n cpsie i\n bx r1");
    (void)sp; (void)pc;
}
static void __attribute__((noreturn)) restart_program(void) {
    radio154_off();
    SysTick->CTRL = 0;
    UART(CTL) = 0;
    for (unsigned i = 0; i < sizeof NVIC->ICER / sizeof NVIC->ICER[0]; i++) { NVIC->ICER[i] = 0xffffffff; NVIC->ICPR[i] = 0xffffffff; }
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk;
    HWREG(GPIO_BASE + GPIO_O_DOE31_0) = 0;
    for (int i = 0; i <= 30; i++) IOCFG(i) = IOC_IOCFG0_PULL_CTL_DIS;
    const uint32_t *v = (const uint32_t *)SCB->VTOR;
    start(v[0], v[1]);
}

// A restart of the whole chip, not of the core alone. After a debugger has been on it, its JTAG part stays powered
// until a reset by the pin, and the boot ROM would then wait for the debugger: the program starts itself again.
void craft_platform_reboot(void) {
    while (UART(FR) & UART_FR_BUSY) {}
    wait_ms(5);
    __disable_irq();
    if (HWREG(AON_PMCTL_BASE + AON_PMCTL_O_PWRSTAT) & AON_PMCTL_PWRSTAT_JTAG_PD_ON) restart_program();
    HWREG(AON_PMCTL_BASE + AON_PMCTL_O_RESETCTL) |= AON_PMCTL_RESETCTL_SYSRESET;
    for (;;) {}
}

const char craft_platform_help[] = "++radio [help|ch|listen|scan|power|send] (IEEE 802.15.4: Thread, Zigbee)  ";

bool craft_platform_command(const char *line, bool trusted) {
    const char *a;
    (void)trusted;
    if (craft_is_cmd(line, "radio", &a)) {
        ieee154_command(a);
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
    reply("fw-cc26x2 " CRAFT_VERSION " (" CRAFT_TARGET "), no update bootloader: install the .hex through the "
          "debug port (the console's Debug probe, with the LaunchPad's own XDS110)\n");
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
    craft_watchdog();
    while (rx_tail != rx_head) craft_feed(&uart_in, rx[rx_tail++ % sizeof rx]);
    radio154_poll();
}
