// SPDX-License-Identifier: Apache-2.0
// The STM32F0's parts for common/hal.h: TIM14 as the alarm, the ADC, PWM on TIM1, 2, 3, 16 and 17, USART1 and 2, SPI1
// and 2. All clocks are 48 MHz.
#include "hal.h"
#include "stm32.h"

#define HZ        48000000u
#define PORT(pin) ((GPIO_TypeDef *)(GPIOA_BASE + 0x400u * ((uint32_t)(pin) >> 4)))
#define PA(n)     (n)
#define PB(n)     (16 + (n))
#define PC(n)     (32 + (n))

// The pin to a part of the chip, by the number of its alternate function
static void alternate(int pin, uint32_t af) {
    GPIO_TypeDef *g = PORT(pin);
    int n = pin & 15;
    g->AFR[n >> 3] = (g->AFR[n >> 3] & ~(0xfu << 4 * (n & 7))) | af << 4 * (n & 7);
    g->OSPEEDR |= 3u << 2 * n;
    g->MODER = (g->MODER & ~(3u << 2 * n)) | 2u << 2 * n;
}

// ---- the alarm

void craft_hal_alarm(uint32_t us) {
    RCC->APB1ENR |= RCC_APB1ENR_TIM14EN;
    TIM14->CR1 = TIM_CR1_URS;
    TIM14->PSC = HZ / 1000000 - 1;
    TIM14->ARR = us;
    TIM14->EGR = TIM_EGR_UG;
    TIM14->SR = 0;
    TIM14->DIER = TIM_DIER_UIE;
    NVIC_EnableIRQ(TIM14_IRQn);
    TIM14->CR1 = TIM_CR1_URS | TIM_CR1_OPM | TIM_CR1_CEN;
}
void TIM14_IRQHandler(void) { TIM14->SR = 0; craft_hal_alarmed(); }

// ---- the ADC: PA0 to PA7, PB0, PB1, PC0 to PC5, measured against the chip's own reference, whose reading at 3.3 V the
// factory wrote down

static uint32_t sample(uint32_t channel) {
    ADC1->CHSELR = 1u << channel;
    ADC1->CR |= ADC_CR_ADSTART;
    while (!(ADC1->ISR & ADC_ISR_EOC)) {}
    return ADC1->DR;
}

static void adc_on(void) {
    static bool ready;
    if (ready) return;
    RCC->APB2ENR |= RCC_APB2ENR_ADCEN;
    RCC->CR2 |= RCC_CR2_HSI14ON;
    while (!(RCC->CR2 & RCC_CR2_HSI14RDY)) {}
    ADC1->CR = ADC_CR_ADCAL;
    while (ADC1->CR & ADC_CR_ADCAL) {}
    craft_wait_us(5);
    do ADC1->CR |= ADC_CR_ADEN; while (!(ADC1->ISR & ADC_ISR_ADRDY));
    ADC1->SMPR = 7;                                     // 239.5 clocks: the reference and the sensor want 4 us
    ADC->CCR = ADC_CCR_VREFEN | ADC_CCR_TSEN;
    craft_wait_us(20);
    ready = true;
}

// A channel's millivolts, times max / 4095: the sum of eight, each beside the reference
static int against_reference(uint32_t channel, uint32_t max) {
    uint32_t ref = 0, v = 0;
    for (int i = 0; i < 8; i++) { v += sample(channel); ref += sample(17); }
    return ref ? (int)((uint64_t)v * max * *(const uint16_t *)0x1ffff7bau / ((uint64_t)ref * 4095)) : -1;
}

int craft_hal_adc(int pin) {
    int ch = pin <= PA(7) ? pin : pin == PB(0) || pin == PB(1) ? pin - PB(0) + 8 : pin >= PC(0) && pin <= PC(5) ? pin - PC(0) + 10 : -1;
    if (ch < 0) return -1;
    adc_on();
    GPIO_TypeDef *g = PORT(pin);
    const uint32_t was = g->MODER;
    g->MODER = was | 3u << 2 * (pin & 15);
    const int mv = against_reference((uint32_t)ch, 3300);
    g->MODER = was;
    return mv;
}

int craft_supply(void) {
    uint32_t ref = 0;
    adc_on();
    for (int i = 0; i < 8; i++) ref += sample(17);
    return ref ? (int)(8u * 3300 * *(const uint16_t *)0x1ffff7bau / ref) : -1;
}

bool craft_temperature(int *tenths) {                   // between the factory's readings at 30 and 110 C, at 3.3 V too
    const int low = *(const uint16_t *)0x1ffff7b8u, high = *(const uint16_t *)0x1ffff7c2u;
    adc_on();
    const int v = against_reference(16, 4095);
    if (v < 0 || high == low) return false;
    *tenths = 300 + (v - low) * 800 / (high - low);
    return true;
}

// ---- PWM

static const struct { uint8_t pin, timer, channel, af; } pwm[] = {
    { PA(0), 2, 1, 2 }, { PA(1), 2, 2, 2 }, { PA(2), 2, 3, 2 }, { PA(3), 2, 4, 2 }, { PA(5), 2, 1, 2 }, { PA(15), 2, 1, 2 },
    { PB(3), 2, 2, 2 }, { PB(10), 2, 3, 2 }, { PB(11), 2, 4, 2 },
    { PA(6), 3, 1, 1 }, { PA(7), 3, 2, 1 }, { PB(0), 3, 3, 1 }, { PB(1), 3, 4, 1 }, { PB(4), 3, 1, 1 }, { PB(5), 3, 2, 1 },
    { PC(6), 3, 1, 0 }, { PC(7), 3, 2, 0 }, { PC(8), 3, 3, 0 }, { PC(9), 3, 4, 0 },
    { PA(8), 1, 1, 2 }, { PA(9), 1, 2, 2 }, { PA(10), 1, 3, 2 },
    { PB(8), 16, 1, 2 }, { PB(9), 17, 1, 2 },
};

static TIM_TypeDef *pwm_timer(int n) {
    switch (n) {
    case 1:  RCC->APB2ENR |= RCC_APB2ENR_TIM1EN;  return TIM1;
    case 2:  RCC->APB1ENR |= RCC_APB1ENR_TIM2EN;  return TIM2;
    case 3:  RCC->APB1ENR |= RCC_APB1ENR_TIM3EN;  return TIM3;
    case 16: RCC->APB2ENR |= RCC_APB2ENR_TIM16EN; return TIM16;
    default: RCC->APB2ENR |= RCC_APB2ENR_TIM17EN; return TIM17;
    }
}

bool craft_hal_pwm(int pin, uint32_t hz, uint32_t duty) {
    static uint16_t share[18][4];                       // the duties, for when another pin changes the frequency
    unsigned i = 0;
    while (i < sizeof pwm / sizeof pwm[0] && pwm[i].pin != pin) i++;
    if (i == sizeof pwm / sizeof pwm[0] || hz > HZ / 2) return false;
    TIM_TypeDef *t = pwm_timer(pwm[i].timer);
    const int c = pwm[i].channel - 1, many = pwm[i].timer < 16 ? 4 : 1;
    volatile uint32_t *const ccr = &t->CCR1;
    if (!hz) {
        t->CCER &= ~(1u << 4 * c);
        return true;
    }
    uint32_t all = HZ / hz, div = all / 65535 + 1, top = all / div;
    if (div > 65536) return false;
    share[pwm[i].timer][c] = (uint16_t)duty;
    t->PSC = div - 1;
    t->ARR = top - 1;
    for (int k = 0; k < many; k++) ccr[k] = (uint32_t)((uint64_t)top * share[pwm[i].timer][k] / 65535);
    volatile uint32_t *const m = c < 2 ? &t->CCMR1 : &t->CCMR2;
    *m = (*m & ~(0xffu << 8 * (c & 1))) | 0x68u << 8 * (c & 1);     // PWM mode 1, a new duty at the period's end
    t->CCER |= 1u << 4 * c;
    if (pwm[i].timer == 1 || pwm[i].timer > 15) t->BDTR |= TIM_BDTR_MOE;
    if (!(t->CR1 & TIM_CR1_CEN)) t->EGR = TIM_EGR_UG;
    t->CR1 |= TIM_CR1_ARPE | TIM_CR1_CEN;
    alternate(pin, pwm[i].af);
    return true;
}

// ---- the UARTs: USART1 on PA9 (TX), PA10 (RX) or PB6, PB7; USART2 on PA2, PA3 or RX PA15

static USART_TypeDef *const uarts[2] = { USART1, USART2 };

static void uart_in(int u) {
    while (uarts[u]->ISR & USART_ISR_RXNE) craft_hal_uart_in(u, (uint8_t)uarts[u]->RDR);
    uarts[u]->ICR = USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NCF;
}
void USART1_IRQHandler(void) { uart_in(0); }
void USART2_IRQHandler(void) { uart_in(1); }

int craft_hal_uart_open(int tx, int rx, uint32_t baud) {
    int any = tx >= 0 ? tx : rx, u = any == PA(2) || any == PA(3) || any == PA(15) ? 1 : 0;
    if (u ? (tx >= 0 && tx != PA(2)) || (rx >= 0 && rx != PA(3) && rx != PA(15))
          : (tx >= 0 && tx != PA(9) && tx != PB(6)) || (rx >= 0 && rx != PA(10) && rx != PB(7))) return -1;
    if (u) RCC->APB1ENR |= RCC_APB1ENR_USART2EN; else RCC->APB2ENR |= RCC_APB2ENR_USART1EN;
    if (uarts[u]->CR1 & USART_CR1_UE || baud > HZ / 16 || baud < HZ / 65535) return -1;
    uarts[u]->BRR = (HZ + baud / 2) / baud;
    uarts[u]->CR1 = USART_CR1_UE | (tx >= 0 ? USART_CR1_TE : 0) | (rx >= 0 ? USART_CR1_RE | USART_CR1_RXNEIE : 0);
    NVIC_EnableIRQ(u ? USART2_IRQn : USART1_IRQn);
    if (tx >= 0) alternate(tx, tx == PB(6) ? 0 : 1);
    if (rx >= 0) alternate(rx, rx == PB(7) ? 0 : 1);
    return u;
}
void craft_hal_uart_close(int u) {
    if (uarts[u]->CR1 & USART_CR1_TE) while (!(uarts[u]->ISR & USART_ISR_TC)) {}
    uarts[u]->CR1 = 0;
}
void craft_hal_uart_out(int u, uint8_t c) {
    while (!(uarts[u]->ISR & USART_ISR_TXE)) {}
    uarts[u]->TDR = c;
}

// ---- the SPIs: SPI1 on PA5 or PB3 (clock), PA7 or PB5 (MOSI), PA6 or PB4 (MISO); SPI2 on PB13, PB15, PB14

static bool spi_used[2];
#ifdef SPI2
#define SPI(p) ((p) ? SPI2 : SPI1)
#else
#define SPI(p) SPI1
#endif

int craft_hal_spi_open(int sck, int mosi, int miso) {
    int p = sck == PB(13);
#ifndef SPI2
    if (p) return -1;
#endif
    if (p ? (mosi >= 0 && mosi != PB(15)) || (miso >= 0 && miso != PB(14))
          : (sck != PA(5) && sck != PB(3)) || (mosi >= 0 && mosi != PA(7) && mosi != PB(5))
            || (miso >= 0 && miso != PA(6) && miso != PB(4))) return -1;
    if (spi_used[p]) return -1;
    spi_used[p] = true;
#ifdef SPI2
    if (p) RCC->APB1ENR |= RCC_APB1ENR_SPI2EN;
#endif
    if (!p) RCC->APB2ENR |= RCC_APB2ENR_SPI1EN;
    SPI(p)->CR1 = 0;
    SPI(p)->CR2 = 7u << SPI_CR2_DS_Pos | SPI_CR2_FRXTH;         // 8 bits, and each byte told of
    craft_hal_spi_set(p, 0, 1000000);
    alternate(sck, 0);
    if (mosi >= 0) alternate(mosi, 0);
    if (miso >= 0) alternate(miso, 0);
    return p;
}
void craft_hal_spi_close(int p) { SPI(p)->CR1 = 0; spi_used[p] = false; }
void craft_hal_spi_set(int p, int mode, uint32_t hz) {
    uint32_t br = 0;
    while (br < 7 && HZ / 2 >> br > hz) br++;                   // 24 MHz, halved up to seven times
    uint32_t c = SPI_CR1_MSTR | SPI_CR1_SSM | SPI_CR1_SSI | br << SPI_CR1_BR_Pos | ((uint32_t)mode & 3);
    if (SPI(p)->CR1 == (c | SPI_CR1_SPE)) return;
    SPI(p)->CR1 = c;
    SPI(p)->CR1 = c | SPI_CR1_SPE;
}
void craft_hal_spi(int p, const uint8_t *tx, uint8_t *rx, size_t n) {
    volatile uint8_t *const dr = (volatile uint8_t *)&SPI(p)->DR;       // a byte at a time: 16 bits would be two
    while (n--) {
        *dr = tx ? *tx++ : 0;
        while (!(SPI(p)->SR & SPI_SR_RXNE)) {}
        uint8_t in = *dr;
        if (rx) *rx++ = in;
    }
}
