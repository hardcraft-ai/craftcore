// SPDX-License-Identifier: Apache-2.0
// The STM32L4's pins for common/hal.h, their edges, and which parts they reach. There are sixteen edge lines, one
// for each pin number: PA3 and PB3 cannot both have theirs.
#include "hal.h"
#include "stm32l4.h"
#include CRAFT_CHIP_PINS

int craft_pin(const char *name) {               // "PA5", "PH3"
    if (!name || name[0] != 'P' || name[1] < 'A' || name[1] > 'H' || name[2] < '0' || name[2] > '9') return -1;
    int n = name[2] - '0';
    if (name[3]) {
        if (name[3] < '0' || name[3] > '9' || name[4]) return -1;
        n = n * 10 + name[3] - '0';
    }
    if (n > 15 || !(CRAFT_PORT_PINS(name[1] - 'A') >> n & 1)) return -1;       // none of the package's
    const int pin = (name[1] - 'A') * 16 + n;
    if (pin >= PA(11) && pin <= PA(14)) return -1;                              // the USB port, the debug port
#ifdef CRAFT_LED_PIN
    if (pin == CRAFT_LED_PIN) return -1;
#endif
    return pin;
}

static void port_on(int pin) {
    RCC->AHB2ENR |= RCC_AHB2ENR_GPIOAEN << (pin >> 4);
    (void)RCC->AHB2ENR;
}

void craft_pin_mode(int pin, int mode) {
    static const uint8_t pull[] = { 0, 1, 2, 0 };
    GPIO_TypeDef *g = L4_PORT(pin);
    const int sh = 2 * (pin & 15);
    port_on(pin);
    g->PUPDR = (g->PUPDR & ~(3u << sh)) | (uint32_t)pull[mode] << sh;
    g->MODER = (g->MODER & ~(3u << sh)) | (mode == CRAFT_PIN_OUT ? 1u : 0u) << sh;
}

void craft_pin_write(int pin, bool high) {
    port_on(pin);
    L4_PORT(pin)->BSRR = 1u << ((pin & 15) + (high ? 0 : 16));
}

bool craft_pin_read(int pin) { return (L4_PORT(pin)->IDR >> (pin & 15)) & 1; }

uint32_t l4_pin_function(int pin, int af) {
    GPIO_TypeDef *g = L4_PORT(pin);
    const int n = pin & 15, sh = 2 * n, at = 4 * (n & 7);
    port_on(pin);
    const uint32_t was = (g->MODER >> sh & 3) | (g->PUPDR >> sh & 3) << 2;
    if (af < 16) {
        g->OSPEEDR |= 3u << sh;
        g->AFR[n >> 3] = (g->AFR[n >> 3] & ~(15u << at)) | (uint32_t)af << at;
        g->MODER = (g->MODER & ~(3u << sh)) | 2u << sh;             // a pull asked for before stays
    } else {
        g->PUPDR &= ~(3u << sh);
        g->MODER |= 3u << sh;
    }
    return was;
}
void l4_pin_restore(int pin, uint32_t was) {
    GPIO_TypeDef *g = L4_PORT(pin);
    const int sh = 2 * (pin & 15);
    g->PUPDR = (g->PUPDR & ~(3u << sh)) | (was >> 2 & 3) << sh;
    g->MODER = (g->MODER & ~(3u << sh)) | (was & 3) << sh;
}

// ---- the ways

static const struct route *find(const struct route *r, size_t n, int pin, int part, int line) {
    for (; n--; r++) if (r->pin == pin && (part < 0 || r->part == part) && (line < 0 || r->line == line)) return r;
    return NULL;
}
#define FIND(table, pin, part, line) find(table, sizeof table / sizeof *table, pin, part, line)

int l4_route_uart(int pin, int part, int line) {
    const struct route *r = FIND(uart_pins, pin, part, line);
    return r ? r->af : -1;
}
int l4_route_spi(int pin, int part, int line) {
    const struct route *r = FIND(spi_pins, pin, part, line);
    return r ? r->af : -1;
}
const struct route *l4_route_tim(int pin, int nth) {
    const struct route *r = FIND(tim_pins, pin, -1, -1), *end = tim_pins + sizeof tim_pins / sizeof *tim_pins;
    return r && r + nth < end && r[nth].pin == pin ? r + nth : NULL;        // a pin's entries are side by side
}
const struct route *l4_route_adc(int pin) { return FIND(adc_pins, pin, -1, -1); }

// ---- edges

static uint8_t line[16];                // the pin of each, plus one

bool craft_hal_edges(int pin, int edges) {
    const int n = pin & 15, sh = 4 * (n & 3);
    const uint32_t bit = 1u << n;
    if (line[n] && line[n] != pin + 1) return !edges;
    EXTI->IMR1 &= ~bit;
    line[n] = 0;
    if (!edges) {
        return true;
    }
    RCC->APB2ENR |= RCC_APB2ENR_SYSCFGEN;
    (void)RCC->APB2ENR;
    SYSCFG->EXTICR[n >> 2] = (SYSCFG->EXTICR[n >> 2] & ~(15u << sh)) | (uint32_t)(pin >> 4) << sh;
    if (edges & CRAFT_RISING) EXTI->RTSR1 |= bit; else EXTI->RTSR1 &= ~bit;
    if (edges & CRAFT_FALLING) EXTI->FTSR1 |= bit; else EXTI->FTSR1 &= ~bit;
    line[n] = (uint8_t)(pin + 1);
    EXTI->PR1 = bit;
    EXTI->IMR1 |= bit;
    NVIC_EnableIRQ(n < 5 ? (IRQn_Type)(EXTI0_IRQn + n) : n < 10 ? EXTI9_5_IRQn : EXTI15_10_IRQn);
    return true;
}

volatile uint32_t l4_edges;             // counted, for craft_sleep()
static void edges(uint32_t lines) {
    const uint32_t now = EXTI->PR1 & EXTI->IMR1 & lines;
    EXTI->PR1 = now;
    l4_edges++;
    for (int n = 0; n < 16; n++) if (now >> n & 1 && line[n]) craft_hal_edge(line[n] - 1);
}
void EXTI0_IRQHandler(void) { edges(1u << 0); }
void EXTI1_IRQHandler(void) { edges(1u << 1); }
void EXTI2_IRQHandler(void) { edges(1u << 2); }
void EXTI3_IRQHandler(void) { edges(1u << 3); }
void EXTI4_IRQHandler(void) { edges(1u << 4); }
void EXTI9_5_IRQHandler(void) { edges(0x03e0); }
void EXTI15_10_IRQHandler(void) { edges(0xfc00); }
