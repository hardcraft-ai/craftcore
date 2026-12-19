// SPDX-License-Identifier: Apache-2.0
// The parts of an STM32WBA for common/hal.h: TIM16 as the alarm, PWM on TIM1, TIM2, TIM3 and TIM17, SPI1 and SPI3.
// ADC4 for craft_hal_adc(), in millivolts against the chip's own reference.
#include "hal.h"
#include "stm32wba.h"

// ---- the alarm: microseconds, once

void craft_hal_alarm(uint32_t us) {
    static bool ready;
    if (!ready) {
        RCC->APB2ENR |= RCC_APB2ENR_TIM16EN;
        (void)RCC->APB2ENR;
        TIM16->PSC = WBA_CORE_HZ / 1000000 - 1;
        TIM16->CR1 = TIM_CR1_OPM | TIM_CR1_URS;                      // only the end of the count interrupts
        TIM16->DIER = TIM_DIER_UIE;
        NVIC_EnableIRQ(TIM16_IRQn);
        ready = true;
    }
    TIM16->CR1 &= ~TIM_CR1_CEN;
    TIM16->ARR = us - 1;
    TIM16->EGR = TIM_EGR_UG;                                         // from 0, the prescaler too
    TIM16->SR = 0;
    NVIC_ClearPendingIRQ(TIM16_IRQn);
    TIM16->CR1 |= TIM_CR1_CEN;
}
void TIM16_IRQHandler(void) {
    TIM16->SR = 0;
    craft_hal_alarmed();
}

// ---- PWM

static const struct { TIM_TypeDef *t; uint8_t bus, bit; } tims[18] = {          // bus 0: APB1, 1: APB2; TIM16 is the alarm
    [1] = { TIM1, 1, RCC_APB2ENR_TIM1EN_Pos }, [2] = { TIM2, 0, RCC_APB1ENR1_TIM2EN_Pos }, [3] = { TIM3, 0, RCC_APB1ENR1_TIM3EN_Pos },
    [17] = { TIM17, 1, RCC_APB2ENR_TIM17EN_Pos },
};
static struct { uint8_t pin[4]; uint32_t hz, top; } pwm[18];        // pin + 1; 0: the channel is free

bool craft_hal_pwm(int pin, uint32_t hz, uint32_t duty) {
    const struct route *r, *at = NULL;
    int best = 0;
    for (int k = 0; (r = wba_route_tim(pin, k)); k++) {              // the one it has, one at this frequency, or a free one
        const int p = r->part, has = pwm[p].pin[r->line & 3];
        int how;
        if (!tims[p].t) continue;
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
    volatile uint32_t *const en = tims[p].bus ? &RCC->APB2ENR : &RCC->APB1ENR1;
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
    if (hz > WBA_CORE_HZ / 2) return false;
    volatile uint32_t *const ccr = &t->CCR1;
    if (pwm[p].hz != hz) {                                          // for all the pins of this timer
        const uint32_t was = pwm[p].hz ? pwm[p].top : 0, psc = WBA_CORE_HZ / hz / 65535;
        const uint32_t top = WBA_CORE_HZ / (psc + 1) / hz;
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
        wba_pin_function(pin, at->af);
    }
    return true;
}

// ---- the ADC: ADC4, 12 bits, on HSI16; 16 conversions summed, 5 us each

static uint32_t sample(uint32_t in) {                               // the sum of 16, of 12 bits each
    ADC4->ISR = ADC_ISR_EOC;
    ADC4->CHSELR = 1u << in;                                        // no channel-ready flag on this ADC
    ADC4->CR |= ADC_CR_ADSTART;
    while (!(ADC4->ISR & ADC_ISR_EOC)) {}
    return ADC4->DR;
}

int craft_hal_adc(int pin) {
    static uint32_t supply;                                         // millivolts
    const struct route *const r = wba_route_adc(pin);
    if (!r) return -1;
    if (!supply) {
        RCC->CCIPR3 = (RCC->CCIPR3 & ~RCC_CCIPR3_ADCSEL) | 4u << RCC_CCIPR3_ADCSEL_Pos;     // HSI16
        RCC->AHB4ENR |= RCC_AHB4ENR_ADC4EN;
        (void)RCC->AHB4ENR;
        ADC4->ISR = ADC_ISR_LDORDY;
        ADC4->CR = ADC_CR_ADVREGEN;
        while (!(ADC4->ISR & ADC_ISR_LDORDY)) {}
        ADC4->CFGR1 = ADC_CFGR1_OVRMOD;
        ADC4->CFGR2 = ADC_CFGR2_OVSE | 3u << ADC_CFGR2_OVSR_Pos;   // 16 summed, not shifted
        ADC4->SMPR = 6;                                             // 79.5 cycles, 5 us: sources of some kilohms
        ADC4_COMMON->CCR = ADC_CCR_VREFEN;
        ADC4->CR |= ADC_CR_ADCAL;
        while (ADC4->CR & ADC_CR_ADCAL) {}
        ADC4->ISR = ADC_ISR_ADRDY;
        ADC4->CR |= ADC_CR_ADEN;
        while (!(ADC4->ISR & ADC_ISR_ADRDY)) {}
        craft_wait_us(20);                                          // the reference settles
        const volatile uint8_t *const cal = (const volatile uint8_t *)0x0BF907A5;   // VREFINT_CAL, at 3.0 V, not aligned
        const uint32_t v = sample(0);
        supply = v ? 3000u * 16 * (cal[0] | (uint32_t)cal[1] << 8) / v : 0;
    }
    const uint32_t was = wba_pin_function(pin, 16);                 // the pin's pull does nothing meanwhile
    const uint32_t mv = sample(r->line) * supply / (16 * 4095);
    wba_pin_restore(pin, was);
    return (int)mv;
}

// ---- SPI

static SPI_TypeDef *const spi[3] = { SPI1, NULL, SPI3 };          // no SPI2 on this chip
static uint8_t spi_taken;

static void spi_clock(int n, bool on) {
    volatile uint32_t *const en = n ? &RCC->APB7ENR : &RCC->APB2ENR;
    const uint32_t bit = n ? RCC_APB7ENR_SPI3EN : RCC_APB2ENR_SPI1EN;
    if (on) *en |= bit; else *en &= ~bit;
    (void)*en;
}

int craft_hal_spi_open(int sck, int mosi, int miso) {
    const int pin[3] = { sck, mosi, miso };
    for (int n = 0; n < 3; n++) {
        int af[3], found = 0;
        if (!spi[n] || spi_taken >> n & 1) continue;
        for (int k = 0; k < 3; k++) {
            af[k] = wba_route_spi(pin[k], n + 1, k);
            found += pin[k] < 0 || af[k] >= 0;
        }
        if (found < 3) continue;
        spi_taken |= (uint8_t)(1 << n);
        spi_clock(n, true);                                         // its own clock is its bus's after a reset
        craft_hal_spi_set(n, 0, 1000000);
        for (int k = 0; k < 3; k++) if (pin[k] >= 0) wba_pin_function(pin[k], af[k]);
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
    while (div < 7 && (WBA_SPI_HZ >> (div + 1)) > hz) div++;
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
