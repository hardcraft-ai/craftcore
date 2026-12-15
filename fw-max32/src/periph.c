// SPDX-License-Identifier: Apache-2.0
// The MAX32657's parts for common/hal.h: TMR0 as the alarm, PWM on the other timers, the SPI. The pins are fixed: PWM on
// P0.1, P0.2 or P0.7, P0.3 or P0.6, and P0.4 (one timer for each of the pairs); the SPI's clock is P0.6, its data out
// P0.2 and in P0.4. The chip has no ADC, and its one UART is the line protocol's.
#include "hal.h"
#include "max32.h"

#define HZ 25000000u                                    // the peripherals' clock, half the core's

static void timer_on(mxc_tmr_regs_t *t, uint32_t clock_bit) {
    MXC_GCR->pclkdis0 &= ~clock_bit;
    t->ctrl0 = 0;
    t->ctrl1 = MXC_F_TMR_CTRL1_CASCADE | MXC_F_TMR_CTRL1_CLKEN_A;       // one of 32 bits. OUTEN stays 0: 1 stops its pin
    t->ctrl0 = MXC_F_TMR_CTRL0_CLKEN_A;
    while (!(t->ctrl1 & MXC_F_TMR_CTRL1_CLKRDY_A)) {}
}
static void count_to(mxc_tmr_regs_t *t, volatile uint32_t *reg, uint32_t v) {    // the timer takes a write in its own time
    t->intfl = MXC_F_TMR_INTFL_WRDONE_A;
    *reg = v;
    for (int i = 0; i < 1000 && !(t->intfl & MXC_F_TMR_INTFL_WRDONE_A); i++) {}
}

// ---- the alarm

void craft_hal_alarm(uint32_t us) {
    static bool ready;
    if (!ready) {
        timer_on(MXC_TMR0, MXC_F_GCR_PCLKDIS0_TMR0);
        MXC_TMR0->ctrl1 |= MXC_F_TMR_CTRL1_IE_A;
        NVIC_EnableIRQ(TMR0_IRQn);
        ready = true;
    }
    MXC_TMR0->ctrl0 = MXC_F_TMR_CTRL0_CLKEN_A;          // one-shot, off for now
    count_to(MXC_TMR0, &MXC_TMR0->cnt, 1);
    MXC_TMR0->cmp = us * (HZ / 1000000);
    MXC_TMR0->intfl = MXC_F_TMR_INTFL_IRQ_A;
    MXC_TMR0->ctrl0 = MXC_F_TMR_CTRL0_CLKEN_A | MXC_F_TMR_CTRL0_EN_A;
}
void TMR0_IRQHandler(void) {
    MXC_TMR0->intfl = MXC_F_TMR_INTFL_IRQ_A;
    craft_hal_alarmed();
}

// ---- PWM

static void function(int pin, int n) {                  // 0: the pin itself, 1 or 2: one of its other functions
    uint32_t bit = 1u << pin;
    if (!n) { MXC_GPIO0->en0_set = bit; return; }
    MXC_GPIO0->en2_clr = bit;
    if (n == 2) MXC_GPIO0->en1_set = bit; else MXC_GPIO0->en1_clr = bit;
    MXC_GPIO0->en0_clr = bit;
}

bool craft_hal_pwm(int pin, uint32_t hz, uint32_t duty) {
    static const uint8_t timer[14] = { [1] = 1, [2] = 3, [3] = 4, [4] = 5, [6] = 4, [7] = 3 };
    static int8_t on[6] = { -1, -1, -1, -1, -1, -1 };
    const int n = timer[pin];
    if (!n || (on[n] >= 0 && on[n] != pin) || hz > HZ / 2) return false;
    mxc_tmr_regs_t *const t = (mxc_tmr_regs_t *)(MXC_BASE_TMR0_S + 0x1000u * (uint32_t)n);
    if (!hz) {
        function(pin, 0);
        t->ctrl0 = 0;
        on[n] = -1;
        return true;
    }
    if (duty == 0 || duty >= 65535) {                   // no edges: the pin itself
        craft_pin_write(pin, duty != 0);
        craft_pin_mode(pin, CRAFT_PIN_OUT);
        on[n] = (int8_t)pin;
        return true;
    }
    uint32_t top = HZ / hz, high = (uint32_t)((uint64_t)top * duty / 65535);
    timer_on(t, MXC_F_GCR_PCLKDIS0_TMR0 << n);
    count_to(t, &t->cnt, 1);
    count_to(t, &t->cmp, top);
    count_to(t, &t->pwm, high ? high : 1);
    t->ctrl0 = MXC_S_TMR_CTRL0_MODE_A_PWM | MXC_F_TMR_CTRL0_POL_A | MXC_F_TMR_CTRL0_CLKEN_A | MXC_F_TMR_CTRL0_EN_A;
    function(pin, 2);
    on[n] = (int8_t)pin;
    return true;
}

// ---- the SPI

enum { SCK = 6, MOSI = 2, MISO = 4, FIFO = 32 };
static bool spi_used;

int craft_hal_spi_open(int sck, int mosi, int miso) {
    if (spi_used || sck != SCK || (mosi >= 0 && mosi != MOSI) || (miso >= 0 && miso != MISO)) return -1;
    spi_used = true;
    MXC_GCR->pclkdis0 &= ~MXC_F_GCR_PCLKDIS0_SPI;
    craft_hal_spi_set(0, 0, 1000000);
    function(SCK, 1);
    if (mosi >= 0) function(MOSI, 1);
    if (miso >= 0) function(MISO, 1);
    return 0;
}
void craft_hal_spi_close(int p) {
    (void)p;
    function(SCK, 0);
    function(MOSI, 0);
    function(MISO, 0);
    MXC_SPI->ctrl0 = 0;
    spi_used = false;
}
void craft_hal_spi_set(int p, int mode, uint32_t hz) {
    (void)p;
    uint32_t all = (HZ / 2 + hz - 1) / (hz ? hz : 1), div = 0;  // half the clock (measured) / 2^div / (low + high)
    while (div < 8 && all > 510) { all = (all + 1) / 2; div++; }
    all = all > 510 ? 510 : all < 2 ? 2 : all;
    uint32_t high = all / 2, low = all - high;
    MXC_SPI->ctrl0 = 0;
    MXC_SPI->ctrl2 = ((uint32_t)mode & 1) << MXC_F_SPI_CTRL2_CLKPHA_POS | ((uint32_t)mode >> 1 & 1) << MXC_F_SPI_CTRL2_CLKPOL_POS
                   | 8u << MXC_F_SPI_CTRL2_NUMBITS_POS;
    MXC_SPI->clkctrl = low << MXC_F_SPI_CLKCTRL_LO_POS | high << MXC_F_SPI_CLKCTRL_HI_POS | div << MXC_F_SPI_CLKCTRL_CLKDIV_POS;
    MXC_SPI->ctrl0 = 3;                                 // on, as the controller
}
void craft_hal_spi(int p, const uint8_t *tx, uint8_t *rx, size_t n) {
    (void)p;
    while (n) {
        const size_t part = n < FIFO ? n : FIFO;
        MXC_SPI->dma = MXC_F_SPI_DMA_TX_FLUSH | MXC_F_SPI_DMA_RX_FLUSH;
        MXC_SPI->dma = MXC_F_SPI_DMA_TX_FIFO_EN | MXC_F_SPI_DMA_RX_FIFO_EN;
        MXC_SPI->ctrl1 = part | part << MXC_F_SPI_CTRL1_RX_NUM_CHAR_POS;
        MXC_SPI->intfl = MXC_SPI->intfl;
        for (size_t i = 0; i < part; i++) MXC_SPI->fifo8[0] = tx ? *tx++ : 0;
        MXC_SPI->ctrl0 |= MXC_F_SPI_CTRL0_START;
        for (size_t i = 0; i < part; i++) {
            while (!(MXC_SPI->dma >> MXC_F_SPI_DMA_RX_LVL_POS & 63)) {}
            uint8_t in = MXC_SPI->fifo8[0];
            if (rx) *rx++ = in;
        }
        while (MXC_SPI->status & 1) {}                    // the last clock is out
        n -= part;
    }
}
