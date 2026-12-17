// SPDX-License-Identifier: Apache-2.0
// The parts of an STM32H5 for common/hal.h: TIM6 as the alarm, PWM on the other timers, the ADCs, and SPI1 to SPI3
#include "hal.h"
#include "stm32h5.h"

// ---- the alarm: microseconds, once

void craft_hal_alarm(uint32_t us) {
    static bool ready;
    if (!ready) {
        RCC->APB1LENR |= RCC_APB1LENR_TIM6EN;
        (void)RCC->APB1LENR;
        TIM6->PSC = H5_CORE_HZ / 1000000 - 1;
        TIM6->CR1 = TIM_CR1_OPM | TIM_CR1_URS;                      // only the end of the count interrupts
        TIM6->DIER = TIM_DIER_UIE;
        NVIC_EnableIRQ(TIM6_IRQn);
        ready = true;
    }
    TIM6->CR1 &= ~TIM_CR1_CEN;
    TIM6->ARR = us - 1;
    TIM6->EGR = TIM_EGR_UG;                                         // from 0, the prescaler too
    TIM6->SR = 0;
    NVIC_ClearPendingIRQ(TIM6_IRQn);
    TIM6->CR1 |= TIM_CR1_CEN;
}
void TIM6_IRQHandler(void) {
    TIM6->SR = 0;
    craft_hal_alarmed();
}

// ---- PWM

static const struct { TIM_TypeDef *t; uint8_t bus, bit; } tims[18] = {          // bus 0: APB1L, 1: APB2
    [1] = { TIM1, 1, RCC_APB2ENR_TIM1EN_Pos }, [2] = { TIM2, 0, RCC_APB1LENR_TIM2EN_Pos }, [3] = { TIM3, 0, RCC_APB1LENR_TIM3EN_Pos },
    [4] = { TIM4, 0, RCC_APB1LENR_TIM4EN_Pos }, [5] = { TIM5, 0, RCC_APB1LENR_TIM5EN_Pos }, [8] = { TIM8, 1, RCC_APB2ENR_TIM8EN_Pos },
    [12] = { TIM12, 0, RCC_APB1LENR_TIM12EN_Pos }, [13] = { TIM13, 0, RCC_APB1LENR_TIM13EN_Pos },
    [14] = { TIM14, 0, RCC_APB1LENR_TIM14EN_Pos }, [15] = { TIM15, 1, RCC_APB2ENR_TIM15EN_Pos },
    [16] = { TIM16, 1, RCC_APB2ENR_TIM16EN_Pos }, [17] = { TIM17, 1, RCC_APB2ENR_TIM17EN_Pos },
};
static struct { uint8_t pin[4]; uint32_t hz, top; } pwm[18];        // pin + 1; 0: the channel is free

bool craft_hal_pwm(int pin, uint32_t hz, uint32_t duty) {
    const struct route *r, *at = NULL;
    int best = 0;
    for (int k = 0; (r = h5_route_tim(pin, k)); k++) {              // the one it has, one at this frequency, or a free one
        const int p = r->part, has = pwm[p].pin[r->line & 3];
        int how;
        if (has == pin + 1) how = 4;
        else if (has || !hz) continue;
        else if (pwm[p].hz == hz) how = 3;
        else how = pwm[p].hz ? 1 : 2;
        if (how > best) { best = how; at = r; }
    }
    if (!at) return false;
    const int p = at->part, ch = at->line & 3;
    TIM_TypeDef *const t = tims[p].t;
    const uint32_t on = (at->line & 4 ? TIM_CCER_CC1NE : TIM_CCER_CC1E) << 4 * ch;
    volatile uint32_t *const en = tims[p].bus ? &RCC->APB2ENR : &RCC->APB1LENR;
    if (!hz) {
        t->CCER &= ~on;
        craft_pin_mode(pin, CRAFT_PIN_IN);
        pwm[p].pin[ch] = 0;
        if (!(pwm[p].pin[0] | pwm[p].pin[1] | pwm[p].pin[2] | pwm[p].pin[3])) {
            t->CR1 = 0;
            *en &= ~(1u << tims[p].bit);
            pwm[p].hz = 0;
        }
        return true;
    }
    if (hz > H5_CORE_HZ / 2) return false;
    volatile uint32_t *const ccr = &t->CCR1;
    if (pwm[p].hz != hz) {                                          // for all the pins of this timer
        const uint32_t was = pwm[p].hz ? pwm[p].top : 0, psc = H5_CORE_HZ / hz / 65535;
        const uint32_t top = H5_CORE_HZ / (psc + 1) / hz;
        if (psc > 65535) return false;
        if (!was) {
            *en |= 1u << tims[p].bit;
            (void)*en;
            t->CCER = 0;
        }
        t->PSC = psc;
        t->ARR = top - 1;
        for (int i = 0; i < 4; i++) if (pwm[p].pin[i]) ccr[i] = (uint32_t)((uint64_t)ccr[i] * top / was);
        pwm[p].hz = hz;
        pwm[p].top = top;
        if (!was) {
            if (tims[p].bus) t->BDTR = TIM_BDTR_MOE;
            t->CR1 = TIM_CR1_ARPE | TIM_CR1_CEN;
        }
        t->EGR = TIM_EGR_UG;
    }
    ccr[ch] = duty >= 65535 ? pwm[p].top : (uint32_t)((uint64_t)pwm[p].top * duty / 65535);     // above ARR: high all along
    if (pwm[p].pin[ch] != pin + 1) {
        volatile uint32_t *const mode = ch < 2 ? &t->CCMR1 : &t->CCMR2;
        const int sh = 8 * (ch & 1);
        *mode = (*mode & ~(0x100ffu << sh)) | (6u << 4 | 1u << 3) << sh;        // PWM mode 1, a new duty at the next period
        t->EGR = TIM_EGR_UG;
        t->CCER |= on;
        pwm[p].pin[ch] = (uint8_t)(pin + 1);
        h5_pin_function(pin, at->af);
    }
    return true;
}

// ---- the ADCs: against the supply, which is measured first by the chip's own reference

static uint32_t sample(ADC_TypeDef *a, uint32_t in) {               // the sum of 16, of 12 bits each
    if (in < 10) a->SMPR1 = 6u << 3 * in; else a->SMPR2 = 6u << 3 * (in - 10);          // 8 us, for sources of some kilohms
    a->SQR1 = in << ADC_SQR1_SQ1_Pos;
    a->ISR = ADC_ISR_EOC;
    a->CR |= ADC_CR_ADSTART;
    while (!(a->ISR & ADC_ISR_EOC)) {}
    return a->DR;
}

int craft_hal_adc(int pin) {
    static bool ready[2];
    static uint32_t supply;                                         // millivolts
    const struct route *const r = h5_route_adc(pin);
    if (!r) return -1;
    ADC_TypeDef *const adc[2] = { ADC1, ADC2 };
    const int n = r->part - 1;
    for (int i = 0; i <= n; i++) {
        if (ready[i]) continue;                                     // ADC1 in any case: it measures the supply
        ADC_TypeDef *const a = adc[i];
        if (!i) {
            RCC->CCIPR5 = (RCC->CCIPR5 & ~RCC_CCIPR5_ADCDACSEL) | 4u << RCC_CCIPR5_ADCDACSEL_Pos;       // the oscillator, 32 MHz
            RCC->AHB2ENR |= RCC_AHB2ENR_ADCEN;
            (void)RCC->AHB2ENR;
            ADC12_COMMON->CCR = ADC_CCR_VREFEN;
        }
        a->CR = 0;                                                  // out of deep power-down
        a->CR = ADC_CR_ADVREGEN;
        craft_wait_us(20);
        a->CR |= ADC_CR_ADCAL;
        while (a->CR & ADC_CR_ADCAL) {}
        craft_wait_us(1);
        a->CFGR = ADC_CFGR_OVRMOD;
        a->CFGR2 = ADC_CFGR2_ROVSE | 3u << ADC_CFGR2_OVSR_Pos;
        a->ISR = ADC_ISR_ADRDY;
        a->CR |= ADC_CR_ADEN;
        while (!(a->ISR & ADC_ISR_ADRDY)) {}
        ready[i] = true;
    }
    if (!supply) {
        const uint32_t v = sample(ADC1, 17);
        supply = v ? 3300u * 16 * h5_vrefint_cal / v : 0;
    }
    if (!r->line) adc[n]->OR |= ADC_OR_OP0;                         // input 0 has a switch of its own
    const uint32_t was = h5_pin_function(pin, 16);                  // the pin's pull does nothing meanwhile
    const uint32_t mv = sample(adc[n], r->line) * supply / (16 * 4095);
    h5_pin_restore(pin, was);
    return (int)mv;
}

// ---- SPI

static SPI_TypeDef *const spi[3] = { SPI1, SPI2, SPI3 };
static uint8_t spi_taken;

static void spi_clock(int n, bool on) {
    volatile uint32_t *const en = n ? &RCC->APB1LENR : &RCC->APB2ENR;
    const uint32_t bit = n == 0 ? RCC_APB2ENR_SPI1EN : n == 1 ? RCC_APB1LENR_SPI2EN : RCC_APB1LENR_SPI3EN;
    if (on) *en |= bit; else *en &= ~bit;
    (void)*en;
}

int craft_hal_spi_open(int sck, int mosi, int miso) {
    const int pin[3] = { sck, mosi, miso };
    for (int n = 0; n < 3; n++) {
        int af[3], found = 0;
        if (spi_taken >> n & 1) continue;
        for (int k = 0; k < 3; k++) {
            af[k] = h5_route_spi(pin[k], n + 1, k);
            found += pin[k] < 0 || af[k] >= 0;
        }
        if (found < 3) continue;
        spi_taken |= (uint8_t)(1 << n);
        spi_clock(n, true);                                         // its own clock is PLL1 Q after a reset
        craft_hal_spi_set(n, 0, 1000000);
        for (int k = 0; k < 3; k++) if (pin[k] >= 0) h5_pin_function(pin[k], af[k]);
        return n;
    }
    return -1;
}
void craft_hal_spi_close(int n) {
    spi[n]->CR1 = SPI_CR1_SSI;                                      // off; without SSI it would take itself for a second controller
    spi_clock(n, false);
    spi_taken &= (uint8_t)~(1 << n);
}
void craft_hal_spi_set(int n, int mode, uint32_t hz) {
    SPI_TypeDef *const s = spi[n];
    uint32_t div = 0;
    while (div < 7 && (H5_SPI_HZ >> (div + 1)) > hz) div++;
    s->CR1 = SPI_CR1_SSI;                                           // off, to be set
    s->CFG1 = div << SPI_CFG1_MBR_Pos | 7u << SPI_CFG1_DSIZE_Pos;
    s->CFG2 = SPI_CFG2_MASTER | SPI_CFG2_SSM | SPI_CFG2_AFCNTR | ((uint32_t)mode & 1) << SPI_CFG2_CPHA_Pos
            | ((uint32_t)mode >> 1 & 1) << SPI_CFG2_CPOL_Pos;
    s->CR2 = 0;                                                     // no end: it runs while there are bytes to send
    s->CR1 |= SPI_CR1_SPE;
    s->CR1 |= SPI_CR1_CSTART;
}
void craft_hal_spi(int n, const uint8_t *tx, uint8_t *rx, size_t len) {
    SPI_TypeDef *const s = spi[n];
    size_t out = 0, in = 0;
    while (in < len) {
        if (out < len && out - in < 8 && (s->SR & SPI_SR_TXP)) {
            *(volatile uint8_t *)&s->TXDR = tx ? tx[out] : 0;
            out++;
        }
        if (s->SR & SPI_SR_RXP) {
            const uint8_t c = *(volatile uint8_t *)&s->RXDR;
            if (rx) rx[in] = c;
            in++;
        }
    }
}
