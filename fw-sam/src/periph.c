// SPDX-License-Identifier: Apache-2.0
// The parts of a SAM or PIC32CM for common/hal.h: TC0 with TC1 as the alarm, PWM on the TCCs, the ADCs, and UARTs and SPI
// on the SERCOMs the line protocol does not use. Which pins reach what is in pins_*.h. A pin a SERCOM has is pulled low
// whatever was asked: RX or MISO that must rest high needs a resistor of its own.
#include "hal.h"
#include "sam.h"

// ---- the alarm: TC0 and TC1 as one counter of 32 bits

void craft_hal_alarm(uint32_t us) {
    tc_count32_registers_t *const t = &TC0_REGS->COUNT32;
    static bool ready;
    if (!ready) {
#if SAM_E5X
        MCLK_REGS->MCLK_APBAMASK |= MCLK_APBAMASK_TC0_Msk | MCLK_APBAMASK_TC1_Msk;
#else
        MCLK_REGS->MCLK_APBCMASK |= MCLK_APBCMASK_TC0_Msk | MCLK_APBCMASK_TC1_Msk;
#endif
        sam_gclk(TC0_GCLK_ID);
        t->TC_CTRLA = TC_CTRLA_SWRST_Msk;
        while (t->TC_SYNCBUSY & TC_SYNCBUSY_SWRST_Msk) {}
        t->TC_CTRLA = TC_CTRLA_MODE_COUNT32;
        t->TC_WAVE = TC_WAVE_WAVEGEN_MFRQ;                          // counts to CC0
        t->TC_CTRLBSET = TC_CTRLBSET_ONESHOT_Msk;
        while (t->TC_SYNCBUSY) {}
        t->TC_INTENSET = TC_INTENSET_OVF_Msk;
        NVIC_EnableIRQ(TC0_IRQn);
        ready = true;
    }
    t->TC_CTRLA &= ~TC_CTRLA_ENABLE_Msk;
    while (t->TC_SYNCBUSY) {}
    t->TC_CC[0] = us * (SAM_PER_HZ / 1000000);
    t->TC_COUNT = 0;
    while (t->TC_SYNCBUSY) {}
    t->TC_INTFLAG = TC_INTFLAG_Msk;
    t->TC_CTRLA |= TC_CTRLA_ENABLE_Msk;                             // starts it
    while (t->TC_SYNCBUSY) {}
}
void TC0_Handler(void) {
    TC0_REGS->COUNT32.TC_INTFLAG = TC_INTFLAG_Msk;
    craft_hal_alarmed();
}

// ---- PWM

static tcc_registers_t *const tcc[] = {
    TCC0_REGS, TCC1_REGS, TCC2_REGS,
#if SAM_E5X
    TCC3_REGS, TCC4_REGS,
#endif
};
#define TCCS ((int)(sizeof tcc / sizeof *tcc))
static struct { int8_t pin[6]; uint32_t hz, top; } pwm[TCCS];       // pin + 1; 0: the output is free

static void tcc_on(int n) {
#if SAM_E5X
    static const uint8_t gclk[TCCS] = { TCC0_GCLK_ID, TCC1_GCLK_ID, TCC2_GCLK_ID, TCC3_GCLK_ID, TCC4_GCLK_ID };
    if (n < 2) MCLK_REGS->MCLK_APBBMASK |= MCLK_APBBMASK_TCC0_Msk << n;
    else if (n < 4) MCLK_REGS->MCLK_APBCMASK |= MCLK_APBCMASK_TCC2_Msk << (n - 2);
    else MCLK_REGS->MCLK_APBDMASK |= MCLK_APBDMASK_TCC4_Msk;
#else
    static const uint8_t gclk[TCCS] = { TCC0_GCLK_ID, TCC1_GCLK_ID, TCC2_GCLK_ID };
    MCLK_REGS->MCLK_APBCMASK |= MCLK_APBCMASK_TCC0_Msk << n;
#endif
    sam_gclk(gclk[n]);
}

bool craft_hal_pwm(int pin, uint32_t hz, uint32_t duty) {
#if SAM_E5X
    static const uint8_t outputs[TCCS] = { TCC0_CC_NUM, TCC1_CC_NUM, TCC2_CC_NUM, TCC3_CC_NUM, TCC4_CC_NUM };
#else
    static const uint8_t outputs[TCCS] = { TCC0_CC_NUM, TCC1_CC_NUM, TCC2_CC_NUM };
#endif
    static const uint8_t shift[8] = { 0, 1, 2, 3, 4, 6, 8, 10 };
    int at = -1, out = 0, fn = 0, best = 0;
    for (int k = 0; k < 2; k++) {                                   // the one it has, one at this frequency, or a free one
        int f, n, wo, how = 0;
        if (!sam_pin_tcc(pin, k, &f, &n, &wo)) continue;
        wo %= outputs[n];
        if (pwm[n].pin[wo] == pin + 1) how = 4;
        else if (pwm[n].pin[wo] || !hz) continue;
        else if (pwm[n].hz == hz) how = 3;
        else how = pwm[n].hz ? 1 : 2;
        if (how > best) { best = how; at = n; out = wo; fn = f; }
    }
    if (at < 0) return false;
    tcc_registers_t *const t = tcc[at];
    if (!hz) {
        bool others = false;
        SAM_PORT(pin)->PORT_PINCFG[pin & 31] &= (uint8_t)~PORT_PINCFG_PMUXEN_Msk;
        pwm[at].pin[out] = 0;
        for (int i = 0; i < 6; i++) others |= pwm[at].pin[i] != 0;
        if (!others) {
            t->TCC_CTRLA = 0;
            while (t->TCC_SYNCBUSY & TCC_SYNCBUSY_ENABLE_Msk) {}
            pwm[at].hz = 0;
        }
        return true;
    }
    if (hz > SAM_PER_HZ / 2) return false;
    if (pwm[at].hz != hz) {                                         // for all the pins of this TCC
        int d = 0;
        uint32_t was = pwm[at].top, top;
        while (d < 7 && (SAM_PER_HZ >> shift[d]) / hz > 65536) d++;
        top = (SAM_PER_HZ >> shift[d]) / hz;
        if (top > 65536) return false;
        if (!pwm[at].hz) tcc_on(at);
        t->TCC_CTRLA = 0;
        while (t->TCC_SYNCBUSY & TCC_SYNCBUSY_ENABLE_Msk) {}
        t->TCC_CTRLA = TCC_CTRLA_PRESCALER((uint32_t)d);
        t->TCC_WAVE = TCC_WAVE_WAVEGEN_NPWM;
        t->TCC_PER = top - 1;
        for (int i = 0; i < outputs[at]; i++) t->TCC_CC[i] = was ? (uint32_t)((uint64_t)t->TCC_CC[i] * top / was) : 0;
        while (t->TCC_SYNCBUSY) {}
        t->TCC_CTRLA |= TCC_CTRLA_ENABLE_Msk;
        pwm[at].hz = hz;
        pwm[at].top = top;
    }
    t->TCC_CC[out] = duty >= 65535 ? pwm[at].top : (uint32_t)((uint64_t)pwm[at].top * duty / 65535);       // above PER: high all along
    while (t->TCC_SYNCBUSY) {}
    pwm[at].pin[out] = (int8_t)(pin + 1);
    sam_pin_mux(pin, fn);
    return true;
}

// ---- the ADCs: against the supply, which is measured first: a quarter of it against the chip's own reference

static uint32_t sample(adc_registers_t *a, uint32_t ref, uint32_t mux) {        // the sum of 16, of 12 bits each
    a->ADC_CTRLA &= (uint16_t)~ADC_CTRLA_ENABLE_Msk;
    while (a->ADC_SYNCBUSY) {}
    a->ADC_REFCTRL = (uint8_t)ref;
    a->ADC_INPUTCTRL = (uint16_t)(ADC_INPUTCTRL_MUXPOS(mux) | ADC_INPUTCTRL_MUXNEG_GND);
    while (a->ADC_SYNCBUSY) {}
    a->ADC_CTRLA |= ADC_CTRLA_ENABLE_Msk;
    while (a->ADC_SYNCBUSY) {}
    uint32_t v = 0;
    for (int i = 0; i < 2; i++) {                                   // the first after a change of reference does not count
        a->ADC_INTFLAG = ADC_INTFLAG_RESRDY_Msk;
        a->ADC_SWTRIG = ADC_SWTRIG_START_Msk;
        while (!(a->ADC_INTFLAG & ADC_INTFLAG_RESRDY_Msk)) {}
        v = a->ADC_RESULT;
    }
    return v;
}

int craft_hal_adc(int pin) {
    static bool ready[2];
    static uint32_t supply;                                         // millivolts
    const int in = sam_pin_adc(pin);
    if (in < 0) return -1;
    const int n = in >> 5;
    adc_registers_t *const a = n ? ADC1_REGS : ADC0_REGS;
    for (int i = 0; i <= n; i++) {
        if (ready[i]) continue;                                     // ADC0 in any case: it measures the supply
        adc_registers_t *const x = i ? ADC1_REGS : ADC0_REGS;
#if SAM_E5X
        const uint32_t cal = *(const volatile uint32_t *)0x00800080u >> (i ? 16 : 2);       // the factory's
        MCLK_REGS->MCLK_APBDMASK |= MCLK_APBDMASK_ADC0_Msk << i;
        sam_gclk(ADC0_GCLK_ID + (uint32_t)i);
        x->ADC_CTRLA = ADC_CTRLA_SWRST_Msk;
        while (x->ADC_SYNCBUSY) {}
        x->ADC_CALIB = (uint16_t)(ADC_CALIB_BIASCOMP(cal) | ADC_CALIB_BIASREFBUF(cal >> 3) | ADC_CALIB_BIASR2R(cal >> 6));
        x->ADC_CTRLA = ADC_CTRLA_PRESCALER_DIV8;                    // 6 MHz
        x->ADC_CTRLB = ADC_CTRLB_RESSEL_16BIT;                      // a sum, not one of 16 bits
#else
        const uint32_t cal = *(const volatile uint32_t *)0x00806020u >> (i ? 6 : 0);
        MCLK_REGS->MCLK_APBCMASK |= MCLK_APBCMASK_ADC0_Msk << i;
        sam_gclk(ADC0_GCLK_ID + (uint32_t)i);
        x->ADC_CTRLA = ADC_CTRLA_SWRST_Msk;
        while (x->ADC_SYNCBUSY) {}
        x->ADC_CALIB = (uint16_t)(ADC_CALIB_BIASREFBUF(cal) | ADC_CALIB_BIASCOMP(cal >> 3));
        x->ADC_CTRLB = ADC_CTRLB_PRESCALER_DIV8;
        x->ADC_CTRLC = ADC_CTRLC_RESSEL_16BIT;
#endif
        x->ADC_AVGCTRL = ADC_AVGCTRL_SAMPLENUM_16;
        x->ADC_SAMPCTRL = ADC_SAMPCTRL_SAMPLEN(31);                 // 5 us, for sources of some kilohms
        while (x->ADC_SYNCBUSY) {}
        ready[i] = true;
    }
#if SAM_E5X
    const uint32_t vdd = ADC_REFCTRL_REFSEL_INTVCC1, quarter = ADC_INPUTCTRL_MUXPOS_SCALEDIOVCC_Val, intref = 1000;
#else
    const uint32_t vdd = ADC_REFCTRL_REFSEL_INTVCC2, quarter = ADC_INPUTCTRL_MUXPOS_SCALEDVDDANA_Val, intref = 1024;
#endif
    if (!supply) {
        SUPC_REGS->SUPC_VREF |= SUPC_VREF_VREFOE_Msk;
        craft_wait_us(100);
        supply = sample(ADC0_REGS, ADC_REFCTRL_REFSEL_INTREF, quarter) * intref / 16 * 4 / 4095;
    }
    const uint8_t cfg = SAM_PORT(pin)->PORT_PINCFG[pin & 31];
    sam_pin_mux(pin, 1);
    SAM_PORT(pin)->PORT_PINCFG[pin & 31] = PORT_PINCFG_PMUXEN_Msk;          // the pin's pull does nothing meanwhile
    uint32_t mv = sample(a, vdd, (uint32_t)in & 31) * (supply / 4) / 16 * 4 / 4095;
    SAM_PORT(pin)->PORT_PINCFG[pin & 31] = cfg;
    return (int)mv;
}

// ---- UARTs

static int8_t uart_sercom[CRAFT_UARTS] = { [0 ... CRAFT_UARTS - 1] = -1 };

static void uart_irq(int n) {
    sercom_usart_int_registers_t *const u = &sam_sercom(n)->USART_INT;
    while (u->SERCOM_INTFLAG & SERCOM_USART_INT_INTFLAG_RXC_Msk) {
        const uint16_t status = u->SERCOM_STATUS;
        uint8_t c = (uint8_t)u->SERCOM_DATA;
        u->SERCOM_STATUS = status;
        if (status & SERCOM_USART_INT_STATUS_FERR_Msk) continue;
        for (int i = 0; i < CRAFT_UARTS; i++) if (uart_sercom[i] == n) craft_hal_uart_in(i, c);
    }
}

int craft_hal_uart_open(int tx, int rx, uint32_t baud) {
    // TX on pad 0 (a PIC32CM also has it on pad 2), RX on any
    const int pin[3] = { tx, rx, -1 };
    const uint8_t pads[3] = { SAM_E5X ? 1 : 5, 15, 0 };
    int pad[3], fn[3], i = 0;
    while (i < CRAFT_UARTS && uart_sercom[i] >= 0) i++;
    const int n = i < CRAFT_UARTS && (tx >= 0 || rx >= 0) ? sam_sercom_find(pin, pads, pad, fn) : -1;
    if (n < 0 || (tx >= 0 && pad[0] == pad[1])) return -1;
    sam_sercom_take(n);
    if (!sam_usart(n, pad[0], pad[1], baud)) { sam_sercom_give(n); return -1; }
    uart_sercom[i] = (int8_t)n;
    for (int k = 0; k < 2; k++) if (pin[k] >= 0) sam_pin_mux(pin[k], fn[k]);
    sam_sercom_irq(n, uart_irq);
    return i;
}
void craft_hal_uart_close(int i) {
    sam_sercom_give(uart_sercom[i]);
    uart_sercom[i] = -1;
}
void craft_hal_uart_out(int i, uint8_t c) {
    sercom_usart_int_registers_t *const u = &sam_sercom(uart_sercom[i])->USART_INT;
    while (!(u->SERCOM_INTFLAG & SERCOM_USART_INT_INTFLAG_DRE_Msk)) {}
    u->SERCOM_DATA = c;
}

// ---- SPI

static uint32_t spi_ctrla[SAM_SERCOMS];

int craft_hal_spi_open(int sck, int mosi, int miso) {
    static const struct { uint8_t dopo, out, clock; } ways[] = {
        { 0, 0, 1 }, { 2, 3, 1 },
#if !SAM_E5X
        { 1, 2, 3 }, { 3, 0, 3 },
#endif
    };
    const int pin[3] = { sck, mosi, miso };
    int pad[3], fn[3];
    for (size_t i = 0; i < sizeof ways / sizeof *ways; i++) {
        const uint8_t pads[3] = { (uint8_t)(1 << ways[i].clock), (uint8_t)(1 << ways[i].out),
                                  (uint8_t)(15 & ~(1 << ways[i].clock | 1 << ways[i].out)) };
        const int n = sam_sercom_find(pin, pads, pad, fn);
        if (n < 0) continue;
        sam_sercom_take(n);
        spi_ctrla[n] = SERCOM_SPIM_CTRLA_MODE_SPI_MASTER | SERCOM_SPIM_CTRLA_DOPO(ways[i].dopo)
                     | SERCOM_SPIM_CTRLA_DIPO(pad[2] < 0 ? 2 : pad[2]);
        sam_sercom(n)->SPIM.SERCOM_CTRLB = SERCOM_SPIM_CTRLB_RXEN_Msk;
        craft_hal_spi_set(n, 0, 1000000);
        for (int k = 0; k < 3; k++) if (pin[k] >= 0) sam_pin_mux(pin[k], fn[k]);
        return n;
    }
    return -1;
}
void craft_hal_spi_close(int n) { sam_sercom_give(n); }
void craft_hal_spi_set(int n, int mode, uint32_t hz) {
    sercom_spim_registers_t *const s = &sam_sercom(n)->SPIM;
    uint32_t div = (SAM_PER_HZ / 2 + hz - 1) / (hz ? hz : 1);
    if (div < 2) div = 2;                                           // 12 MHz: above it the answer comes too late to be read
    if (div > 256) div = 256;
    s->SERCOM_CTRLA = spi_ctrla[n];
    while (s->SERCOM_SYNCBUSY) {}
    s->SERCOM_BAUD = (uint8_t)(div - 1);
    s->SERCOM_CTRLA = spi_ctrla[n] | ((uint32_t)mode & 1) << SERCOM_SPIM_CTRLA_CPHA_Pos
                    | ((uint32_t)mode >> 1 & 1) << SERCOM_SPIM_CTRLA_CPOL_Pos | SERCOM_SPIM_CTRLA_ENABLE_Msk;
    while (s->SERCOM_SYNCBUSY) {}
}
void craft_hal_spi(int n, const uint8_t *tx, uint8_t *rx, size_t len) {
    sercom_spim_registers_t *const s = &sam_sercom(n)->SPIM;
    size_t out = 0, in = 0;
    while (s->SERCOM_INTFLAG & SERCOM_SPIM_INTFLAG_RXC_Msk) (void)s->SERCOM_DATA;
    while (in < len) {
        if (out < len && out - in < 2 && (s->SERCOM_INTFLAG & SERCOM_SPIM_INTFLAG_DRE_Msk)) { s->SERCOM_DATA = tx ? tx[out] : 0; out++; }
        if (s->SERCOM_INTFLAG & SERCOM_SPIM_INTFLAG_RXC_Msk) {
            uint8_t c = (uint8_t)s->SERCOM_DATA;
            if (rx) rx[in] = c;
            in++;
        }
    }
}
