// SPDX-License-Identifier: Apache-2.0
// The STM32F0's pins for common/hal.h: ports A to D, as far as the chip has them. There are sixteen edge interrupts, one
// for each pin number: PA3 and PB3 cannot both have theirs.
#include "hal.h"

#include <stdlib.h>

#include "stm32.h"

#define PORT(pin) ((GPIO_TypeDef *)(GPIOA_BASE + 0x400u * ((uint32_t)(pin) >> 4)))

static int port_number(char c) {
    switch (c) {
    case 'A': return 0;
    case 'B': return 1;
#ifdef GPIOC
    case 'C': return 2;
#endif
#ifdef GPIOD
    case 'D': return 3;
#endif
    default: return -1;
    }
}

int craft_pin(const char *name) {
    char *end;
    if (!name || name[0] != 'P' || name[2] < '0' || name[2] > '9') return -1;
    int port = port_number(name[1]);
    long n = strtol(name + 2, &end, 10);
    if (port < 0 || *end || n > 15) return -1;
    if (!port && n >= 11 && n <= 14) return -1;                     // USB and the debug port
#ifdef CRAFT_LED_PIN
    if (n == CRAFT_LED_PIN && port == CRAFT_LED_PORT_N) return -1;
#endif
    return (int)(port * 16 + n);
}

void craft_pin_mode(int pin, int mode) {
    static const uint8_t pull[] = { 0, 1, 2, 0 };
    GPIO_TypeDef *g = PORT(pin);
    int sh = 2 * (pin & 15);
    RCC->AHBENR |= RCC_AHBENR_GPIOAEN << (pin >> 4);
    (void)RCC->AHBENR;
    g->PUPDR = (g->PUPDR & ~(3u << sh)) | ((uint32_t)pull[mode] << sh);
    g->MODER = (g->MODER & ~(3u << sh)) | ((mode == CRAFT_PIN_OUT ? 1u : 0u) << sh);
}

void craft_pin_write(int pin, bool high) {
    RCC->AHBENR |= RCC_AHBENR_GPIOAEN << (pin >> 4);
    (void)RCC->AHBENR;
    PORT(pin)->BSRR = 1u << ((pin & 15) + (high ? 0 : 16));
}

bool craft_pin_read(int pin) { return (PORT(pin)->IDR >> (pin & 15)) & 1; }

static uint8_t line[16];                // the pin of each, plus one

bool craft_hal_edges(int pin, int edges) {
    int n = pin & 15;
    uint32_t bit = 1u << n;
    if (line[n] && line[n] != pin + 1) return !edges;
    EXTI->IMR &= ~bit;
    line[n] = 0;
    if (!edges) return true;
    RCC->APB2ENR |= RCC_APB2ENR_SYSCFGEN;
    (void)RCC->APB2ENR;
    SYSCFG->EXTICR[n / 4] = (SYSCFG->EXTICR[n / 4] & ~(15u << 4 * (n % 4))) | ((uint32_t)(pin >> 4) << 4 * (n % 4));
    if (edges & CRAFT_RISING) EXTI->RTSR |= bit; else EXTI->RTSR &= ~bit;
    if (edges & CRAFT_FALLING) EXTI->FTSR |= bit; else EXTI->FTSR &= ~bit;
    line[n] = (uint8_t)(pin + 1);
    EXTI->PR = bit;
    EXTI->IMR |= bit;
    NVIC_EnableIRQ(n < 2 ? EXTI0_1_IRQn : n < 4 ? EXTI2_3_IRQn : EXTI4_15_IRQn);
    return true;
}

static void edges(uint32_t mask) {
    uint32_t f = EXTI->PR & EXTI->IMR & mask;
    EXTI->PR = f;
    for (int i = 0; f; i++, f >>= 1) if ((f & 1) && line[i]) craft_hal_edge(line[i] - 1);
}
void EXTI0_1_IRQHandler(void) { edges(0x0003); }
void EXTI2_3_IRQHandler(void) { edges(0x000c); }
void EXTI4_15_IRQHandler(void) { edges(0xfff0); }
