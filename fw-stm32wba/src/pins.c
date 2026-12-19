// SPDX-License-Identifier: Apache-2.0
// The STM32WBA55CG's pins for common/hal.h (31 of them, in ports A, B, C and H), their edges, and which parts they reach. There are sixteen edge interrupts, one
// for each pin number: PA3 and PB3 cannot both have theirs.
#include "hal.h"
#include "stm32wba.h"
#include CRAFT_CHIP_PINS

// The pins the 48-pin package has, a bit for each in its port
static const uint16_t has[8] = { [0] = 0xffe7, [1] = 0xd3ff, [2] = 0xe000, [7] = 0x0008 };

int craft_pin(const char *name) {               // "PA5", "PB12"
    if (!name || name[0] != 'P' || name[1] < 'A' || name[1] > 'H' || name[2] < '0' || name[2] > '9') return -1;
    int n = name[2] - '0';
    if (name[3]) {
        if (name[3] < '0' || name[3] > '9' || name[4]) return -1;
        n = n * 10 + name[3] - '0';
    }
    if (n > 15 || !(has[name[1] - 'A'] >> n & 1)) return -1;
    const int pin = (name[1] - 'A') * 16 + n;
    if (pin == PA(13) || pin == PA(14) || pin == CRAFT_TX_PIN || pin == CRAFT_RX_PIN) return -1;    // the debug port, the serial port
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
    GPIO_TypeDef *g = WBA_PORT(pin);
    const int sh = 2 * (pin & 15);
    port_on(pin);
    g->PUPDR = (g->PUPDR & ~(3u << sh)) | (uint32_t)pull[mode] << sh;
    g->MODER = (g->MODER & ~(3u << sh)) | (mode == CRAFT_PIN_OUT ? 1u : 0u) << sh;
}

void craft_pin_write(int pin, bool high) {
    port_on(pin);
    WBA_PORT(pin)->BSRR = 1u << ((pin & 15) + (high ? 0 : 16));
}

bool craft_pin_read(int pin) { return (WBA_PORT(pin)->IDR >> (pin & 15)) & 1; }

uint32_t wba_pin_function(int pin, int af) {
    GPIO_TypeDef *g = WBA_PORT(pin);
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
void wba_pin_restore(int pin, uint32_t was) {
    GPIO_TypeDef *g = WBA_PORT(pin);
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

int wba_route_uart(int pin, int part, int line) {
    const struct route *r = FIND(uart_pins, pin, part, line);
    return r ? r->af : -1;
}
int wba_route_spi(int pin, int part, int line) {
    const struct route *r = FIND(spi_pins, pin, part, line);
    return r ? r->af : -1;
}
const struct route *wba_route_tim(int pin, int nth) {
    const struct route *r = FIND(tim_pins, pin, -1, -1), *end = tim_pins + sizeof tim_pins / sizeof *tim_pins;
    return r && r + nth < end && r[nth].pin == pin ? r + nth : NULL;        // a pin's entries are side by side
}
const struct route *wba_route_adc(int pin) { return FIND(adc_pins, pin, -1, -1); }

// ---- edges

static uint8_t line[16];                // the pin of each, plus one

bool craft_hal_edges(int pin, int edges) {
    const int n = pin & 15, sh = 8 * (n & 3);
    const uint32_t bit = 1u << n;
    const IRQn_Type irq = (IRQn_Type)(EXTI0_IRQn + n);
    if (line[n] && line[n] != pin + 1) return !edges;
    EXTI->IMR1 &= ~bit;
    line[n] = 0;
    if (!edges) {
        NVIC_DisableIRQ(irq);
        return true;
    }
    EXTI->EXTICR[n >> 2] = (EXTI->EXTICR[n >> 2] & ~(255u << sh)) | (uint32_t)(pin >> 4) << sh;
    if (edges & CRAFT_RISING) EXTI->RTSR1 |= bit; else EXTI->RTSR1 &= ~bit;
    if (edges & CRAFT_FALLING) EXTI->FTSR1 |= bit; else EXTI->FTSR1 &= ~bit;
    line[n] = (uint8_t)(pin + 1);
    EXTI->RPR1 = bit;
    EXTI->FPR1 = bit;
    NVIC_ClearPendingIRQ(irq);
    EXTI->IMR1 |= bit;
    NVIC_EnableIRQ(irq);
    return true;
}

static void edge(int n) {
    EXTI->RPR1 = 1u << n;
    EXTI->FPR1 = 1u << n;
    if (line[n]) craft_hal_edge(line[n] - 1);
}
#define E(n) void EXTI##n##_IRQHandler(void) { edge(n); }
E(0) E(1) E(2) E(3) E(4) E(5) E(6) E(7) E(8) E(9) E(10) E(11) E(12) E(13) E(14) E(15)
