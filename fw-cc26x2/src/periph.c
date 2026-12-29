// SPDX-License-Identifier: Apache-2.0
// The CC26x2's parts for common/hal.h: GPT0A as the alarm, PWM on the other general timers (six pins, each its own
// frequency), UART1, SSI0 as the SPI, and the ADC. All but the ADC take any pins.
#include <driverlib/adi.h>
#include <inc/hw_adi_4_aux.h>
#include <inc/hw_aux_sysif.h>

#include "cc26x2.h"
#include "hal.h"

#define HZ 48000000u

// Registers of parts whose own headers the build does not fetch (TI's technical reference manual SWCU185)
enum { GPT_CFG = 0x00, GPT_TAMR = 0x04, GPT_CTL = 0x0c, GPT_IMR = 0x18, GPT_ICLR = 0x24, GPT_TAILR = 0x28,
       GPT_TAMATCHR = 0x30, GPT_TAPR = 0x38, GPT_TAPMR = 0x40 };        // timer B's follow A's, four bytes on
enum { SSI_CR0 = 0x00, SSI_CR1 = 0x04, SSI_DR = 0x08, SSI_SR = 0x0c, SSI_CPSR = 0x10 };
enum { ANAIF_ADCCTL = 0x10, ANAIF_ADCFIFOSTAT = 0x14, ANAIF_ADCFIFO = 0x18, ANAIF_ADCTRIG = 0x1c };

static void clock_on(uint32_t reg, uint32_t bits) {
    HWREG(PRCM_BASE + reg) |= bits;
    HWREG(PRCM_BASE + PRCM_O_CLKLOADCTL) = PRCM_CLKLOADCTL_LOAD;
    while (!(HWREG(PRCM_BASE + PRCM_O_CLKLOADCTL) & PRCM_CLKLOADCTL_LOAD_DONE)) {}
}
static void route(int pin, uint32_t port, uint32_t more) { IOCFG(pin) = port | more; }

// ---- the battery monitor: the temperature in whole degrees, and the supply in 256ths of a volt

bool craft_temperature(int *tenths) {
    *tenths = (int)((int32_t)(HWREG(AON_BATMON_BASE + AON_BATMON_O_TEMP) << 15) >> 23) * 10;
    return true;
}
int craft_supply(void) { return (int)((HWREG(AON_BATMON_BASE + AON_BATMON_O_BAT) & 0x7ff) * 1000 / 256); }

// ---- the alarm: a timer of 16 bits behind a prescaler of 8

void craft_hal_alarm(uint32_t us) {
#define T(reg) HWREG(GPT0_BASE + GPT_##reg)
    static bool ready;
    if (!ready) { clock_on(PRCM_O_GPTCLKGR, PRCM_GPTCLKGR_CLK_EN_GPT0); ready = true; }
    T(CTL) = 0;
    T(CFG) = 4;                                         // two timers of 16 bits
    T(TAMR) = 1;                                        // once, downwards
    T(TAPR) = HZ / 1000000 - 1;
    T(TAILR) = us - 1;
    T(ICLR) = 1;
    T(IMR) = 1;
    NVIC_EnableIRQ((IRQn_Type)(INT_GPT0A - 16));
    T(CTL) = 1;
#undef T
}
void GPT0A_IRQHandler(void) { HWREG(GPT0_BASE + GPT_ICLR) = 1; craft_hal_alarmed(); }

// ---- PWM: timers 1A to 3B come out as port events 2 to 7; 24 bits, so from 3 Hz up

bool craft_hal_pwm(int pin, uint32_t hz, uint32_t duty) {
    static int8_t on[6] = { -1, -1, -1, -1, -1, -1 };
    int c = -1;
    for (int i = 5; i >= 0; i--) if (on[i] < 0) c = i;
    for (int i = 0; i < 6; i++) if (on[i] == pin) c = i;
    if (c < 0) return false;
    const uint32_t base = GPT1_BASE + 0x1000u * ((uint32_t)c / 2), b = (uint32_t)c % 2;
#define T(reg) HWREG(base + GPT_##reg + 4 * b)
    const uint32_t enable = b ? 1u << 8 : 1u;
    if (!hz) {
        HWREG(base + GPT_CTL) &= ~enable;
        on[c] = -1;
        return true;
    }
    uint32_t top = HZ / hz;
    if (top > 0xffffff || top < 2) return false;
    clock_on(PRCM_O_GPTCLKGR, PRCM_GPTCLKGR_CLK_EN_GPT1 << c / 2);
    // It counts down from the top, high until the match: a match at the top is never high, one past the end always
    uint32_t match = top - (uint32_t)((uint64_t)top * duty / 65535);
    const bool fresh = on[c] < 0;
    if (fresh) {
        HWREG(base + GPT_CTL) &= ~enable;
        HWREG(base + GPT_CFG) = 4;
        T(TAMR) = 0x0a | 1u << 8 | 1u << 10;            // PWM, round and round; new values at the period's end
    }
    if (duty == 0 || duty >= 65535) {                   // no edges at all: the pin itself
        craft_pin_write(pin, duty != 0);
        craft_pin_mode(pin, CRAFT_PIN_OUT);
    }
    T(TAPR) = (top - 1) >> 16;
    T(TAILR) = (top - 1) & 0xffff;
    T(TAPMR) = match >> 16;
    T(TAMATCHR) = match & 0xffff;
    HWREG(base + GPT_CTL) |= enable;
    if (duty && duty < 65535) route(pin, IOC_IOCFG0_PORT_ID_PORT_EVENT2 + (uint32_t)c, IOC_IOCFG0_IE | IOC_IOCFG0_PULL_CTL_DIS);
    on[c] = (int8_t)pin;
#undef T
    return true;
}

// ---- the ADC: DIO23 to DIO30, against the chip's own reference of 4.3 V (so the supply, at most 3.8 V, fits), with the
// factory's corrections

int craft_hal_adc(int pin) {
    if (pin < 23 || pin > 30) return -1;
    int32_t sum = 0;
    const int32_t gain = (int32_t)(HWREG(FCFG1_BASE + FCFG1_O_SOC_ADC_ABS_GAIN) & 0xffff);
    const int32_t offset = (int8_t)HWREG(FCFG1_BASE + FCFG1_O_SOC_ADC_OFFSET_INT);
    ADI8BitsSet(AUX_ADI4_BASE, ADI_4_AUX_O_MUX3, (uint8_t)(1u << (pin - 23)));
    ADI8BitsSet(AUX_ADI4_BASE, ADI_4_AUX_O_ADCREF0, ADI_4_AUX_ADCREF0_EN_M);
    HWREG(AUX_SYSIF_BASE + AUX_SYSIF_O_ADCCLKCTL) = AUX_SYSIF_ADCCLKCTL_REQ_M;
    while (!(HWREG(AUX_SYSIF_BASE + AUX_SYSIF_O_ADCCLKCTL) & AUX_SYSIF_ADCCLKCTL_ACK_M)) {}
    HWREG(AUX_ANAIF_BASE + ANAIF_ADCCTL) = 0x3f00 | 1;  // started by ANAIF_ADCTRIG alone; on
    ADI8BitsSet(AUX_ADI4_BASE, ADI_4_AUX_O_ADC0, 9u << ADI_4_AUX_ADC0_SMPL_CYCLE_EXP_S);      // samples for 170 us
    for (int i = 0; i < 4; i++)                         // the chip may miss the first write: TI's library does the same
        ADI8BitsSet(AUX_ADI4_BASE, ADI_4_AUX_O_ADC0, ADI_4_AUX_ADC0_EN_M | ADI_4_AUX_ADC0_RESET_N_M);
    for (int i = 0; i < 5; i++) {
        HWREG(AUX_ANAIF_BASE + ANAIF_ADCTRIG) = 1;
        while (HWREG(AUX_ANAIF_BASE + ANAIF_ADCFIFOSTAT) & 1) {}
        int32_t v = (int32_t)(HWREG(AUX_ANAIF_BASE + ANAIF_ADCFIFO) & 0xfff);
        if (i) sum += v;
    }
    ADI8BitsClear(AUX_ADI4_BASE, ADI_4_AUX_O_ADC0, ADI_4_AUX_ADC0_EN_M | ADI_4_AUX_ADC0_RESET_N_M | ADI_4_AUX_ADC0_SMPL_CYCLE_EXP_M);
    ADI8BitsClear(AUX_ADI4_BASE, ADI_4_AUX_O_ADCREF0, ADI_4_AUX_ADCREF0_EN_M);
    HWREG(AUX_ANAIF_BASE + ANAIF_ADCCTL) = 0x3f00 | 3;  // what is left in its FIFO goes
    HWREG(AUX_ANAIF_BASE + ANAIF_ADCCTL) = 0;
    HWREG(AUX_SYSIF_BASE + AUX_SYSIF_O_ADCCLKCTL) = 0;
    ADI8BitsClear(AUX_ADI4_BASE, ADI_4_AUX_O_MUX3, 0xff);
    int32_t v = ((sum / 4 + offset) * gain + 16384) / 32768;
    return v < 0 ? 0 : v > 4095 ? 4300 : (int)(v * 4300 / 4095);
}

// ---- the UART: UART1

#define U(reg) HWREG(UART1_BASE + UART_O_##reg)
static bool uart_used;

void UART1_IRQHandler(void) {
    U(ICR) = UART_ICR_RXIC | UART_ICR_RTIC;
    while (!(U(FR) & UART_FR_RXFE)) craft_hal_uart_in(0, (uint8_t)U(DR));
}

int craft_hal_uart_open(int tx, int rx, uint32_t baud) {
    if (uart_used || baud > HZ / 16 || baud < HZ / 16 / 65535 + 1) return -1;
    uart_used = true;
    clock_on(PRCM_O_UARTCLKGR, PRCM_UARTCLKGR_CLK_EN_UART1);
    U(CTL) = 0;
    uint32_t div = (HZ * 4u + baud / 2) / baud;         // 64ths of clock / (16 x baud)
    U(IBRD) = div >> 6;
    U(FBRD) = div & 63;
    U(LCRH) = UART_LCRH_WLEN_8 | UART_LCRH_FEN_EN;
    U(IFLS) = UART_IFLS_RXSEL_4_8;
    U(ICR) = 0xfff;
    U(IMSC) = UART_IMSC_RXIM | UART_IMSC_RTIM;
    U(CTL) = UART_CTL_UARTEN | (tx >= 0 ? UART_CTL_TXE : 0) | (rx >= 0 ? UART_CTL_RXE : 0);
    if (tx >= 0) route(tx, IOC_IOCFG0_PORT_ID_UART1_TX, IOC_IOCFG0_PULL_CTL_DIS);
    if (rx >= 0) route(rx, IOC_IOCFG0_PORT_ID_UART1_RX, IOC_IOCFG0_PULL_CTL_UP | IOC_IOCFG0_IE);
    NVIC_EnableIRQ((IRQn_Type)(INT_UART1_COMB - 16));
    return 0;
}
void craft_hal_uart_close(int u) {
    (void)u;
    while (U(FR) & UART_FR_BUSY) {}
    NVIC_DisableIRQ((IRQn_Type)(INT_UART1_COMB - 16));
    U(CTL) = 0;
    uart_used = false;
}
void craft_hal_uart_out(int u, uint8_t c) {
    (void)u;
    while (U(FR) & UART_FR_TXFF) {}
    U(DR) = c;
}

// ---- the SPI: SSI0

#define SSI(reg) HWREG(SSI0_BASE + SSI_##reg)
static bool spi_used;

int craft_hal_spi_open(int sck, int mosi, int miso) {
    if (spi_used) return -1;
    spi_used = true;
    clock_on(PRCM_O_SSICLKGR, PRCM_SSICLKGR_CLK_EN_SSI0);
    craft_hal_spi_set(0, 0, 1000000);
    route(sck, IOC_IOCFG0_PORT_ID_SSI0_CLK, IOC_IOCFG0_PULL_CTL_DIS);
    if (mosi >= 0) route(mosi, IOC_IOCFG0_PORT_ID_SSI0_TX, IOC_IOCFG0_PULL_CTL_DIS);
    if (miso >= 0) route(miso, IOC_IOCFG0_PORT_ID_SSI0_RX, IOC_IOCFG0_PULL_CTL_UP | IOC_IOCFG0_IE);
    return 0;
}
void craft_hal_spi_close(int p) { (void)p; SSI(CR1) = 0; spi_used = false; }
void craft_hal_spi_set(int p, int mode, uint32_t hz) {
    (void)p;
    static uint32_t was_hz;
    static int was_mode;
    if (SSI(CR1) & 2 && hz == was_hz && mode == was_mode) return;
    was_hz = hz;
    was_mode = mode;
    uint32_t all = (HZ + hz - 1) / (hz ? hz : 1), pre = 2;      // clock / (pre x (1 + rate)), pre even
    while (pre < 254 && all > pre * 256) pre += 2;
    uint32_t rate = (all + pre - 1) / pre;
    rate = rate < 1 ? 1 : rate > 256 ? 256 : rate;
    SSI(CR1) = 0;
    SSI(CPSR) = pre;
    SSI(CR0) = (rate - 1) << 8 | ((uint32_t)mode & 1) << 7 | ((uint32_t)mode & 2) << 5 | 7;     // 8 bits
    SSI(CR1) = 2;
}
void craft_hal_spi(int p, const uint8_t *tx, uint8_t *rx, size_t n) {
    (void)p;
    while (n--) {
        SSI(DR) = tx ? *tx++ : 0;
        while (!(SSI(SR) & 4)) {}                       // something has come in
        uint8_t in = (uint8_t)SSI(DR);
        if (rx) *rx++ = in;
    }
}
