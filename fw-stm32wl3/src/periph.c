// SPDX-License-Identifier: Apache-2.0
// The parts of an STM32WL3 for common/hal.h: TIM16 as the alarm, PWM on TIM2, SPI1 and SPI3, the ADC.
#include "hal.h"
#include "stm32wl3.h"

// ---- the alarm: microseconds, once

void craft_hal_alarm(uint32_t us) {
    static bool ready;
    if (!ready) {
        RCC->APB0ENR |= RCC_APB0ENR_TIM16EN;
        (void)RCC->APB0ENR;
        TIM16->PSC = WL3_CORE_HZ / 1000000 - 1;
        TIM16->CR1 = TIM_CR1_OPM | TIM_CR1_URS;                     // only the end of the count interrupts
        TIM16->DIER = TIM_DIER_UIE;
        NVIC_EnableIRQ(TIM16_IRQn);
        ready = true;
    }
    TIM16->CR1 &= ~TIM_CR1_CEN;
    TIM16->ARR = us - 1;
    TIM16->EGR = TIM_EGR_UG;                                        // from 0, the prescaler too
    TIM16->SR = 0;
    NVIC_ClearPendingIRQ(TIM16_IRQn);
    TIM16->CR1 |= TIM_CR1_CEN;
}
void TIM16_IRQHandler(void) {
    TIM16->SR = 0;
    craft_hal_alarmed();
}

// ---- PWM

static struct { uint8_t pin[4]; uint32_t hz, top; } pwm[3];         // TIM2's; pin + 1; 0: the channel is free

bool craft_hal_pwm(int pin, uint32_t hz, uint32_t duty) {
    const struct route *r, *at = NULL;
    int best = 0;
    for (int k = 0; (r = wl3_route_tim(pin, k)); k++) {              // the one it has, one at this frequency, or a free one
        if (r->part != 2) continue;                                 // TIM16 is the alarm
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
    TIM_TypeDef *const t = TIM2;
    const uint32_t on = (at->line & 4 ? TIM_CCER_CC1NE : TIM_CCER_CC1E) << 4 * ch;
    if (!hz) {
        t->CCER &= ~on;
        craft_pin_mode(pin, CRAFT_PIN_IN);
        pwm[p].pin[ch] = 0;
        if (!(pwm[p].pin[0] | pwm[p].pin[1] | pwm[p].pin[2] | pwm[p].pin[3])) {
            t->CR1 = 0;
            RCC->APB0ENR &= ~RCC_APB0ENR_TIM2EN;
            pwm[p].hz = 0;
        }
        return true;
    }
    if (hz > WL3_CORE_HZ / 2) return false;
    volatile uint32_t *const ccr = &t->CCR1;
    if (pwm[p].hz != hz) {                                          // for all the pins of this timer
        const uint32_t was = pwm[p].hz ? pwm[p].top : 0, psc = WL3_CORE_HZ / hz / 65535;
        const uint32_t top = WL3_CORE_HZ / (psc + 1) / hz;
        if (psc > 65535) return false;
        if (!was) {
            RCC->APB0ENR |= RCC_APB0ENR_TIM2EN;
            (void)RCC->APB0ENR;
            t->CCER = 0;
        }
        t->PSC = psc;
        t->ARR = top - 1;
        for (int i = 0; i < 4; i++) if (pwm[p].pin[i]) ccr[i] = (uint32_t)((uint64_t)ccr[i] * top / was);
        pwm[p].hz = hz;
        pwm[p].top = top;
        if (!was) {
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
        wl3_pin_function(pin, at->af);
    }
    return true;
}

// ---- the ADC: millivolts on the 0 to 3.6 V range, ST's gain and offset for the chip, 16 samples averaged

// The pins the ADC reaches, and their input: VINM0..3 are 0..3, VINP0..3 are 4..7 (the datasheet's pin table).
static const uint8_t adc_pins[][2] = {
    { PB(2), 0 }, { PB(0), 1 }, { PA(2), 2 }, { PB(4), 3 },
    { PB(3), 4 }, { PB(1), 5 }, { PA(3), 6 }, { PB(5), 7 },
};

static uint32_t adc_comp(uint32_t at, uint32_t gain) {               // a calibration word, or the plain gain
    const uint32_t w = *(const volatile uint32_t *)at;
    return w == 0xffffffffu ? gain : (w & 0xfff) | (w >> 12 & 0xff) << 12;
}

static uint32_t adc_sample(uint32_t input) {                        // 16 bits: 65536 is 3.6 V
    ADC1->SEQ_1 = input;
    ADC1->IRQ_STATUS = 0x3f;
    ADC1->CTRL |= ADC_CTRL_START_CONV;
    uint32_t n = 0;
    while (!(ADC1->IRQ_STATUS & ADC_IRQ_STATUS_EODS_IRQ) && ++n < 100000) {}
    const uint32_t v = ADC1->DS_DATAOUT & 0xffff;
    ADC1->CTRL |= ADC_CTRL_STOP_OP_MODE;
    craft_wait_us(10);                                              // before the next start, the manual says
    return n < 100000 ? v : 0;
}

uint32_t wl3_adc(int input) {
    static bool ready;
    if (!ready) {
        RCC->APB1ENR |= RCC_APB1ENR_ADCDIGEN | RCC_APB1ENR_ADCANAEN;
        (void)RCC->APB1ENR;
        ADC1->CONF = ADC_CONF_ADC_CONT_1V2 | ADC_CONF_BIT_INVERT_SN | ADC_CONF_OVR_DS_CFG
                   | 7u << ADC_CONF_SAMPLE_RATE_MSB_Pos | 3u << ADC_CONF_SAMPLE_RATE_Pos   // 16 MHz / 140: 114 kHz
                   | ADC_CONF_SEQUENCE | ADC_CONF_CONT;               // runs until stopped: the averager needs 16
        ADC1->DS_CONF = 4u << 3 | 4u;                                // 16 samples to 16 bits
        ADC1->SWITCH = 0xffff;                                       // every input on the 3.6 V range
        ADC1->COMP_1 = adc_comp(0x10001e20, 0x555);                  // ST's values for single positive, 3.6 V: gain 1/3
        ADC1->COMP_2 = adc_comp(0x10001e1c, 0x555);                  // single negative, 3.6 V, VBAT too
        ADC1->COMP_3 = adc_comp(0x10001e08, 0xfff);                  // single positive, 1.2 V: the temperature sensor
        ADC1->COMP_SEL = 0u << ADC_COMP_SEL_OFFSET_GAIN7_Pos | 1u << ADC_COMP_SEL_OFFSET_GAIN6_Pos
                       | 2u << ADC_COMP_SEL_OFFSET_GAIN1_Pos;
        ADC1->IRQ_ENABLE = 0;
        ADC1->CTRL = ADC_CTRL_ADC_ON_OFF;
        craft_wait_us(20);
        ready = true;
    }
    return adc_sample((uint32_t)input);
}

int wl3_temperature(void) {                                        // tenths of a degree, from ST's point at 30 C
    const int32_t c30 = *(const volatile int32_t *)0x10001e60, tck = *(const volatile int32_t *)0x10001e5c;
    return (int)((int32_t)(wl3_adc(13) >> 4) - c30 + tck);
}

bool craft_temperature(int *tenths) { *tenths = wl3_temperature(); return true; }

int craft_hal_adc(int pin) {
    int input = -1;
    for (size_t k = 0; k < sizeof adc_pins / sizeof *adc_pins; k++) if (adc_pins[k][0] == pin) input = adc_pins[k][1];
    if (input < 0) return -1;
    const uint32_t was = wl3_pin_function(pin, 16);                 // the pin's pull does nothing meanwhile
    const uint32_t mv = wl3_adc(input) * 3600 / 65536;
    wl3_pin_restore(pin, was);
    return (int)mv;
}

// ---- SPI

static SPI_TypeDef *const spi[2] = { SPI1, SPI3 };
static uint8_t spi_taken;

static void spi_clock(int n, bool on) {
    const uint32_t bit = n ? RCC_APB1ENR_SPI3EN : RCC_APB1ENR_SPI1EN;
    if (on) RCC->APB1ENR |= bit; else RCC->APB1ENR &= ~bit;
    (void)RCC->APB1ENR;
}

int craft_hal_spi_open(int sck, int mosi, int miso) {
    const int pin[3] = { sck, mosi, miso };
    for (int n = 0; n < 2; n++) {
        int af[3], found = 0;
        if (spi_taken >> n & 1) continue;
        for (int k = 0; k < 3; k++) {
            af[k] = wl3_route_spi(pin[k], n ? 3 : 1, k);
            found += pin[k] < 0 || af[k] >= 0;
        }
        if (found < 3) continue;
        spi_taken |= (uint8_t)(1 << n);
        spi_clock(n, true);
        const uint32_t bit = n ? RCC_APB1RSTR_SPI3RST : RCC_APB1RSTR_SPI1RST;
        RCC->APB1RSTR |= bit;                                       // nothing left of an earlier use in its FIFOs
        RCC->APB1RSTR &= ~bit;
        spi[n]->CR2 = 7u << SPI_CR2_DS_Pos | SPI_CR2_FRXTH;         // 8 bits, and each byte told of
        craft_hal_spi_set(n, 0, 1000000);
        for (int k = 0; k < 3; k++) if (pin[k] >= 0) wl3_pin_function(pin[k], af[k]);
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
    while (div < 7 && (WL3_CORE_HZ >> (div + 1)) > hz) div++;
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
