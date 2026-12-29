// SPDX-License-Identifier: Apache-2.0
// The parts of an STM32L4 for common/hal.h: TIM6 as the alarm, PWM on the other timers, the ADC, and SPI1 and SPI3
#include "hal.h"
#include "stm32l4.h"

// ---- the alarm: microseconds, once

void craft_hal_alarm(uint32_t us) {
    static bool ready;
    if (!ready) {
        RCC->APB1ENR1 |= RCC_APB1ENR1_TIM6EN;
        (void)RCC->APB1ENR1;
        TIM6->PSC = L4_CORE_HZ / 1000000 - 1;
        TIM6->CR1 = TIM_CR1_OPM | TIM_CR1_URS;                      // only the end of the count interrupts
        TIM6->DIER = TIM_DIER_UIE;
        NVIC_EnableIRQ(TIM6_DAC_IRQn);
        ready = true;
    }
    TIM6->CR1 &= ~TIM_CR1_CEN;
    TIM6->ARR = us - 1;
    TIM6->EGR = TIM_EGR_UG;                                         // from 0, the prescaler too
    TIM6->SR = 0;
    NVIC_ClearPendingIRQ(TIM6_DAC_IRQn);
    TIM6->CR1 |= TIM_CR1_CEN;
}
void TIM6_DAC_IRQHandler(void) {
    TIM6->SR = 0;
    craft_hal_alarmed();
}

// ---- PWM

static const struct { TIM_TypeDef *t; uint8_t bus, bit; } tims[17] = {          // bus 0: APB1ENR1, 1: APB2ENR
    [1] = { TIM1, 1, RCC_APB2ENR_TIM1EN_Pos }, [2] = { TIM2, 0, RCC_APB1ENR1_TIM2EN_Pos },
    [15] = { TIM15, 1, RCC_APB2ENR_TIM15EN_Pos }, [16] = { TIM16, 1, RCC_APB2ENR_TIM16EN_Pos },
};
static struct { uint8_t pin[4]; uint32_t hz, top; } pwm[17];        // pin + 1; 0: the channel is free

bool craft_hal_pwm(int pin, uint32_t hz, uint32_t duty) {
    const struct route *r, *at = NULL;
    int best = 0;
    for (int k = 0; (r = l4_route_tim(pin, k)); k++) {              // the one it has, one at this frequency, or a free one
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
    if (hz > L4_CORE_HZ / 2) return false;
    volatile uint32_t *const ccr = &t->CCR1;
    if (pwm[p].hz != hz) {                                          // for all the pins of this timer
        const uint32_t was = pwm[p].hz ? pwm[p].top : 0, psc = L4_CORE_HZ / hz / 65535;
        const uint32_t top = L4_CORE_HZ / (psc + 1) / hz;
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
        l4_pin_function(pin, at->af);
    }
    return true;
}

// ---- the ADC: against the supply, which is measured first by the chip's own reference. It is off between readings,
// as it takes hundreds of microamps when it only stands ready

static uint32_t sample(uint32_t in) {                               // the sum of 16, of 12 bits each
    if (in < 10) ADC1->SMPR1 = 7u << 3 * in; else ADC1->SMPR2 = 7u << 3 * (in - 10);        // 32 us, for sources of tens of kilohms
    ADC1->SQR1 = in << ADC_SQR1_SQ1_Pos;
    ADC1->ISR = ADC_ISR_EOC;
    ADC1->CR |= ADC_CR_ADSTART;
    while (!(ADC1->ISR & ADC_ISR_EOC)) {}
    return ADC1->DR;
}

static void adc_on(void) {
    RCC->AHB2ENR |= RCC_AHB2ENR_ADCEN;
    (void)RCC->AHB2ENR;
    ADC1_COMMON->CCR = 3u << ADC_CCR_CKMODE_Pos | ADC_CCR_VREFEN;   // the bus's clock by 4, 20 MHz
    ADC1->CR = 0;                                                   // out of deep power-down
    ADC1->CR = ADC_CR_ADVREGEN;
    craft_wait_us(20);
    ADC1->CR |= ADC_CR_ADCAL;
    while (ADC1->CR & ADC_CR_ADCAL) {}
    craft_wait_us(1);
    ADC1->CFGR = ADC_CFGR_OVRMOD;
    ADC1->CFGR2 = ADC_CFGR2_ROVSE | 3u << ADC_CFGR2_OVSR_Pos;
    ADC1->ISR = ADC_ISR_ADRDY;
    ADC1->CR |= ADC_CR_ADEN;
    while (!(ADC1->ISR & ADC_ISR_ADRDY)) {}
}
static void adc_off(void) {
    ADC1->CR |= ADC_CR_ADDIS;
    while (ADC1->CR & ADC_CR_ADEN) {}
    ADC1->CR = 0;                                                   // the regulator, then the deep power-down
    ADC1->CR = ADC_CR_DEEPPWD;
    ADC1_COMMON->CCR = 0;
    RCC->AHB2ENR &= ~RCC_AHB2ENR_ADCEN;
}

static uint32_t supply(void) {                                      // millivolts, each time: on a battery it moves
    const uint32_t v = sample(0);
    return v ? 3000u * 16 * *(const volatile uint16_t *)L4_VREFINT_CAL / v : 0;
}

int l4_supply(void) {
    adc_on();
    const int mv = (int)supply();
    adc_off();
    return mv;
}

int l4_temperature(void) {
    const int low = *(const volatile uint16_t *)L4_TS_CAL1, high = *(const volatile uint16_t *)L4_TS_CAL2;
    adc_on();
    ADC1_COMMON->CCR |= ADC_CCR_TSEN;
    craft_wait_us(150);
    const int mv = (int)supply(), at = (int)(sample(17) * (uint32_t)mv / 3000);      // 16 times what the factory's readings are
    adc_off();
    return 300 + (at - 16 * low) * 1000 / (16 * (high - low));
}

int craft_supply(void) { return l4_supply(); }
bool craft_temperature(int *tenths) { *tenths = l4_temperature(); return true; }

int craft_hal_adc(int pin) {
    const struct route *const r = l4_route_adc(pin);
    if (!r) return -1;
    adc_on();
    const uint32_t vdd = supply();
    const uint32_t was = l4_pin_function(pin, 16);                  // the pin's pull does nothing meanwhile
    const uint32_t mv = sample(r->line) * vdd / (16 * 4095);
    l4_pin_restore(pin, was);
    adc_off();
    return (int)mv;
}

// ---- SPI

static SPI_TypeDef *const spi[2] = { SPI1, SPI3 };
static uint8_t spi_taken;

static void spi_clock(int n, bool on) {
    volatile uint32_t *const en = n ? &RCC->APB1ENR1 : &RCC->APB2ENR;
    const uint32_t bit = n ? RCC_APB1ENR1_SPI3EN : RCC_APB2ENR_SPI1EN;
    if (on) *en |= bit; else *en &= ~bit;
    (void)*en;
}

int craft_hal_spi_open(int sck, int mosi, int miso) {
    const int pin[3] = { sck, mosi, miso };
    for (int n = 0; n < 2; n++) {
        int af[3], found = 0;
        if (spi_taken >> n & 1) continue;
        for (int k = 0; k < 3; k++) {
            af[k] = l4_route_spi(pin[k], n ? 3 : 1, k);
            found += pin[k] < 0 || af[k] >= 0;
        }
        if (found < 3) continue;
        spi_taken |= (uint8_t)(1 << n);
        spi_clock(n, true);
        volatile uint32_t *const reset = n ? &RCC->APB1RSTR1 : &RCC->APB2RSTR;
        const uint32_t bit = n ? RCC_APB1RSTR1_SPI3RST : RCC_APB2RSTR_SPI1RST;
        *reset |= bit;                                              // nothing left of an earlier use in its FIFOs
        *reset &= ~bit;
        spi[n]->CR2 = 7u << SPI_CR2_DS_Pos | SPI_CR2_FRXTH;         // 8 bits, and each byte told of
        craft_hal_spi_set(n, 0, 1000000);
        for (int k = 0; k < 3; k++) if (pin[k] >= 0) l4_pin_function(pin[k], af[k]);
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
    while (div < 7 && (L4_CORE_HZ >> (div + 1)) > hz) div++;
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
