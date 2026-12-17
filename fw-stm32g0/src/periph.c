// SPDX-License-Identifier: Apache-2.0
// The parts of an STM32G0 for common/hal.h: TIM6 as the alarm, PWM on the other timers, the ADC, and SPI1 and SPI2
#include "hal.h"
#include "stm32g0.h"

// ---- the alarm: microseconds, once

void craft_hal_alarm(uint32_t us) {
    static bool ready;
    if (!ready) {
        RCC->APBENR1 |= RCC_APBENR1_TIM6EN;
        (void)RCC->APBENR1;
        TIM6->PSC = G0_CORE_HZ / 1000000 - 1;
        TIM6->CR1 = TIM_CR1_OPM | TIM_CR1_URS;                      // only the end of the count interrupts
        TIM6->DIER = TIM_DIER_UIE;
        NVIC_EnableIRQ(TIM6_DAC_LPTIM1_IRQn);
        ready = true;
    }
    TIM6->CR1 &= ~TIM_CR1_CEN;
    TIM6->ARR = us - 1;
    TIM6->EGR = TIM_EGR_UG;                                         // from 0, the prescaler too
    TIM6->SR = 0;
    NVIC_ClearPendingIRQ(TIM6_DAC_LPTIM1_IRQn);
    TIM6->CR1 |= TIM_CR1_CEN;
}
void TIM6_DAC_LPTIM1_IRQHandler(void) {
    TIM6->SR = 0;
    craft_hal_alarmed();
}

// ---- PWM

static const struct { TIM_TypeDef *t; uint8_t bus, bit; } tims[18] = {          // bus 0: APBENR1, 1: APBENR2
    [1] = { TIM1, 1, RCC_APBENR2_TIM1EN_Pos }, [2] = { TIM2, 0, RCC_APBENR1_TIM2EN_Pos }, [3] = { TIM3, 0, RCC_APBENR1_TIM3EN_Pos },
    [14] = { TIM14, 1, RCC_APBENR2_TIM14EN_Pos }, [15] = { TIM15, 1, RCC_APBENR2_TIM15EN_Pos },
    [16] = { TIM16, 1, RCC_APBENR2_TIM16EN_Pos }, [17] = { TIM17, 1, RCC_APBENR2_TIM17EN_Pos },
};
static struct { uint8_t pin[4]; uint32_t hz, top; } pwm[18];        // pin + 1; 0: the channel is free

bool craft_hal_pwm(int pin, uint32_t hz, uint32_t duty) {
    const struct route *r, *at = NULL;
    int best = 0;
    for (int k = 0; (r = g0_route_tim(pin, k)); k++) {              // the one it has, one at this frequency, or a free one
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
    volatile uint32_t *const en = tims[p].bus ? &RCC->APBENR2 : &RCC->APBENR1;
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
    if (hz > G0_CORE_HZ / 2) return false;
    volatile uint32_t *const ccr = &t->CCR1;
    if (pwm[p].hz != hz) {                                          // for all the pins of this timer
        const uint32_t was = pwm[p].hz ? pwm[p].top : 0, psc = G0_CORE_HZ / hz / 65535;
        const uint32_t top = G0_CORE_HZ / (psc + 1) / hz;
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
            if (p == 1 || p > 14) t->BDTR = TIM_BDTR_MOE;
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
        g0_pin_function(pin, at->af);
    }
    return true;
}

// ---- the ADC: against the supply, which is measured first by the chip's own reference

static uint32_t sample(uint32_t in) {                               // the sum of 16, of 12 bits each
    ADC1->ISR = ADC_ISR_CCRDY | ADC_ISR_EOC;
    ADC1->CHSELR = 1u << in;
    while (!(ADC1->ISR & ADC_ISR_CCRDY)) {}
    ADC1->CR |= ADC_CR_ADSTART;
    while (!(ADC1->ISR & ADC_ISR_EOC)) {}
    return ADC1->DR;
}

int craft_hal_adc(int pin) {
    static uint32_t supply;                                         // millivolts
    const struct route *const r = g0_route_adc(pin);
    if (!r) return -1;
    if (!supply) {
        RCC->APBENR2 |= RCC_APBENR2_ADCEN;
        (void)RCC->APBENR2;
        ADC1->CR = ADC_CR_ADVREGEN;
        craft_wait_us(20);
        ADC1->CFGR1 = ADC_CFGR1_OVRMOD;
        ADC1->CFGR2 = 1u << ADC_CFGR2_CKMODE_Pos | ADC_CFGR2_OVSE | 3u << ADC_CFGR2_OVSR_Pos;     // the bus's clock halved, 32 MHz
        ADC1->SMPR = 7;                                             // 5 us, for sources of some kilohms
        ADC1_COMMON->CCR = ADC_CCR_VREFEN;
        ADC1->CR |= ADC_CR_ADCAL;
        while (ADC1->CR & ADC_CR_ADCAL) {}
        craft_wait_us(20);
        ADC1->ISR = ADC_ISR_ADRDY;
        ADC1->CR |= ADC_CR_ADEN;
        while (!(ADC1->ISR & ADC_ISR_ADRDY)) {}
        const uint32_t v = sample(13);
        supply = v ? 3000u * 16 * *(const volatile uint16_t *)VREFINT_CAL / v : 0;
    }
    const uint32_t was = g0_pin_function(pin, 16);                  // the pin's pull does nothing meanwhile
    const uint32_t mv = sample(r->line) * supply / (16 * 4095);
    g0_pin_restore(pin, was);
    return (int)mv;
}

// ---- SPI

static SPI_TypeDef *const spi[2] = { SPI1, SPI2 };
static uint8_t spi_taken;

static void spi_clock(int n, bool on) {
    volatile uint32_t *const en = n ? &RCC->APBENR1 : &RCC->APBENR2;
    const uint32_t bit = n ? RCC_APBENR1_SPI2EN : RCC_APBENR2_SPI1EN;
    if (on) *en |= bit; else *en &= ~bit;
    (void)*en;
}

int craft_hal_spi_open(int sck, int mosi, int miso) {
    const int pin[3] = { sck, mosi, miso };
    for (int n = 0; n < 2; n++) {
        int af[3], found = 0;
        if (spi_taken >> n & 1) continue;
        for (int k = 0; k < 3; k++) {
            af[k] = g0_route_spi(pin[k], n + 1, k);
            found += pin[k] < 0 || af[k] >= 0;
        }
        if (found < 3) continue;
        spi_taken |= (uint8_t)(1 << n);
        spi_clock(n, true);
        volatile uint32_t *const reset = n ? &RCC->APBRSTR1 : &RCC->APBRSTR2;
        const uint32_t bit = n ? RCC_APBRSTR1_SPI2RST : RCC_APBRSTR2_SPI1RST;
        *reset |= bit;                                              // nothing left of an earlier use in its FIFOs
        *reset &= ~bit;
        spi[n]->CR2 = 7u << SPI_CR2_DS_Pos | SPI_CR2_FRXTH;         // 8 bits, and each byte told of
        craft_hal_spi_set(n, 0, 1000000);
        for (int k = 0; k < 3; k++) if (pin[k] >= 0) g0_pin_function(pin[k], af[k]);
        return n;
    }
    return -1;
}
void craft_hal_spi_close(int n) {
    spi[n]->CR1 = 0;
    spi_clock(n, false);
    spi_taken &= (uint8_t)~(1 << n);
}
void craft_hal_spi_set(int n, int mode, uint32_t hz) {
    uint32_t div = 0;
    while (div < 7 && (G0_CORE_HZ >> (div + 1)) > hz) div++;
    const uint32_t c = SPI_CR1_MSTR | SPI_CR1_SSM | SPI_CR1_SSI | div << SPI_CR1_BR_Pos | ((uint32_t)mode & 3);
    spi[n]->CR1 &= ~SPI_CR1_SPE;                                    // off first: a new idle level of the clock would count as an edge
    spi[n]->CR1 = c;
    spi[n]->CR1 = c | SPI_CR1_SPE;
}
void craft_hal_spi(int n, const uint8_t *tx, uint8_t *rx, size_t len) {
    SPI_TypeDef *const s = spi[n];
    volatile uint8_t *const dr = (volatile uint8_t *)&s->DR;        // a byte at a time: 16 bits would be two
    size_t out = 0, in = 0;
    while (in < len) {
        if (out < len && out - in < 4 && (s->SR & SPI_SR_TXE)) {
            *dr = tx ? tx[out] : 0;
            out++;
        }
        if (s->SR & SPI_SR_RXNE) {
            const uint8_t c = *dr;
            if (rx) rx[in] = c;
            in++;
        }
    }
}
