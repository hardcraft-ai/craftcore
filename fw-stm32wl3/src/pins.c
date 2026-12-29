// SPDX-License-Identifier: Apache-2.0
// The STM32WL3's pins for common/hal.h, their edges, and which parts they reach. Each pin has an edge of its own, in
// SYSCFG; port A's come with one interrupt, port B's with another.
#include "hal.h"
#include "stm32wl3.h"
#include CRAFT_CHIP_PINS

int craft_pin(const char *name) {               // "PA5", "PC13"
    if (!name || name[0] != 'P' || name[1] < 'A' || name[1] > 'B' || name[2] < '0' || name[2] > '9') return -1;
    int n = name[2] - '0';
    if (name[3]) {
        if (name[3] < '0' || name[3] > '9' || name[4]) return -1;
        n = n * 10 + name[3] - '0';
    }
    if (n > 15) return -1;
    const int pin = (name[1] - 'A') * 16 + n;
    if (pin == PA(2) || pin == PA(3) || pin == CRAFT_TX_PIN || pin == CRAFT_RX_PIN) return -1;      // the debug port, the serial port
#ifdef CRAFT_LED_PIN
    if (pin == CRAFT_LED_PIN) return -1;
#endif
    return pin;
}

static void port_on(int pin) {
    RCC->AHBENR |= RCC_AHBENR_GPIOAEN << (pin >> 4);
    (void)RCC->AHBENR;
}

void craft_pin_mode(int pin, int mode) {
    static const uint8_t pull[] = { 0, 1, 2, 0 };
    GPIO_TypeDef *g = WL3_PORT(pin);
    const int sh = 2 * (pin & 15);
    port_on(pin);
    g->PUPDR = (g->PUPDR & ~(3u << sh)) | (uint32_t)pull[mode] << sh;
    g->MODER = (g->MODER & ~(3u << sh)) | (mode == CRAFT_PIN_OUT ? 1u : 0u) << sh;
}

void craft_pin_write(int pin, bool high) {
    port_on(pin);
    WL3_PORT(pin)->BSRR = 1u << ((pin & 15) + (high ? 0 : 16));
}

bool craft_pin_read(int pin) { return (WL3_PORT(pin)->IDR >> (pin & 15)) & 1; }

uint32_t wl3_pin_function(int pin, int af) {
    GPIO_TypeDef *g = WL3_PORT(pin);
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
void wl3_pin_restore(int pin, uint32_t was) {
    GPIO_TypeDef *g = WL3_PORT(pin);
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

int wl3_route_uart(int pin, int part, int line) {
    const struct route *r = FIND(uart_pins, pin, part, line);
    return r ? r->af : -1;
}
int wl3_route_spi(int pin, int part, int line) {
    const struct route *r = FIND(spi_pins, pin, part, line);
    return r ? r->af : -1;
}
const struct route *wl3_route_tim(int pin, int nth) {
    const struct route *r = FIND(tim_pins, pin, -1, -1), *end = tim_pins + sizeof tim_pins / sizeof *tim_pins;
    return r && r + nth < end && r[nth].pin == pin ? r + nth : NULL;        // a pin's entries are side by side
}

// ---- edges

bool craft_hal_edges(int pin, int edges) {
    const uint32_t bit = 1u << pin;
    RCC->APB0ENR |= RCC_APB0ENR_SYSCFGEN;
    (void)RCC->APB0ENR;
    SYSCFG->IO_IER &= ~bit;
    if (!edges) return true;
    SYSCFG->IO_DTR &= ~bit;                                         // edges, not levels
    if (edges == (CRAFT_RISING | CRAFT_FALLING)) SYSCFG->IO_IBER |= bit;
    else {
        SYSCFG->IO_IBER &= ~bit;
        if (edges & CRAFT_RISING) SYSCFG->IO_IEVR |= bit; else SYSCFG->IO_IEVR &= ~bit;
    }
    SYSCFG->IO_ISCR = bit;
    SYSCFG->IO_IER |= bit;
    NVIC_EnableIRQ(pin < 16 ? GPIOA_IRQn : GPIOB_IRQn);
    return true;
}

static void edges(uint32_t pins) {
    const uint32_t now = SYSCFG->IO_ISCR & SYSCFG->IO_IER & pins;
    SYSCFG->IO_ISCR = now;
    for (int n = 0; n < 32; n++) if (now >> n & 1) craft_hal_edge(n);
}
void GPIOA_IRQHandler(void) { edges(0x0000ffffu); }
void GPIOB_IRQHandler(void) { edges(0xffff0000u); }
