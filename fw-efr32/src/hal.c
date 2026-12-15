// SPDX-License-Identifier: Apache-2.0
// The EFR32's and SiMG301's pins for common/hal.h: PA0 to PD15, as far as the chip has them. There are twelve edge
// interrupts: each group of four pin numbers (0 to 3, 4 to 7, 8 to 11) has four for the pins of all ports.
#include "hal.h"

#include <stdlib.h>

#include "efr32.h"

#define EDGES 12

int craft_pin(const char *name) {
    static const uint16_t there[4] = { GPIO_PA_MASK, GPIO_PB_MASK, GPIO_PC_MASK, GPIO_PD_MASK };
    char *end;
    if (!name || name[0] != 'P' || name[1] < 'A' || name[1] > 'D' || name[2] < '0' || name[2] > '9') return -1;
    int port = name[1] - 'A';
    long n = strtol(name + 2, &end, 10);
    if (*end || n > 15 || !(there[port] >> n & 1)) return -1;
    if (!port && (n == 1 || n == 2)) return -1;                     // the debug port
    if ((port == CRAFT_TX_PORT && n == CRAFT_TX_PIN) || (port == CRAFT_RX_PORT && n == CRAFT_RX_PIN)) return -1;
#ifdef CRAFT_LED_PIN
    if (port == CRAFT_LED_PORT && n == CRAFT_LED_PIN) return -1;
#endif
#ifdef CRAFT_HIGH_PIN
    if (port == CRAFT_HIGH_PORT && n == CRAFT_HIGH_PIN) return -1;
#endif
    return (int)(port * 16 + n);
}

void craft_pin_mode(int pin, int mode) {
    static const uint8_t modes[] = { _GPIO_P_MODEL_MODE0_INPUT, _GPIO_P_MODEL_MODE0_INPUTPULL,
                                     _GPIO_P_MODEL_MODE0_INPUTPULL, _GPIO_P_MODEL_MODE0_PUSHPULL };
    int n = pin & 15, sh = n % 8 * 4;
    volatile uint32_t *r = n < 8 ? &GPIO->P[pin >> 4].MODEL : &GPIO->P[pin >> 4].MODEH;
    if (mode == CRAFT_PIN_UP) craft_pin_write(pin, true);           // of an input, the output bit tells which way
    if (mode == CRAFT_PIN_DOWN) craft_pin_write(pin, false);
    *r = (*r & ~(0xfu << sh)) | ((uint32_t)modes[mode] << sh);
}

void craft_pin_write(int pin, bool high) {
    if (high) GPIO->P_SET[pin >> 4].DOUT = 1u << (pin & 15); else GPIO->P_CLR[pin >> 4].DOUT = 1u << (pin & 15);
}

bool craft_pin_read(int pin) { return (GPIO->P[pin >> 4].DIN >> (pin & 15)) & 1; }

static uint8_t line[EDGES];             // the pin of each, plus one

static void select(volatile uint32_t *lowhigh, int i, uint32_t v) {     // four bits for each, eight in a register
    volatile uint32_t *r = lowhigh + i / 8;
    *r = (*r & ~(0xfu << i % 8 * 4)) | v << i % 8 * 4;
}

bool craft_hal_edges(int pin, int edges) {
    int n = pin & 15, at = -1;
    if (n >= EDGES) return !edges;
    for (int i = n / 4 * 4 + 3; i >= n / 4 * 4; i--) if (!line[i]) at = i;
    for (int i = 0; i < EDGES; i++) if (line[i] == pin + 1) at = i;
    if (at < 0) return !edges;
    if (!edges && line[at] != pin + 1) return true;
    uint32_t bit = 1u << at;
    GPIO->IEN_CLR = bit;
    line[at] = 0;
    if (!edges) return true;
    select(&GPIO->EXTIPSELL, at, (uint32_t)pin >> 4);
    select(&GPIO->EXTIPINSELL, at, (uint32_t)n % 4);
    if (edges & CRAFT_RISING) GPIO->EXTIRISE_SET = bit; else GPIO->EXTIRISE_CLR = bit;
    if (edges & CRAFT_FALLING) GPIO->EXTIFALL_SET = bit; else GPIO->EXTIFALL_CLR = bit;
    line[at] = (uint8_t)(pin + 1);
    GPIO->IF_CLR = bit;
    GPIO->IEN_SET = bit;
    NVIC_EnableIRQ(GPIO_EVEN_IRQn);
    NVIC_EnableIRQ(GPIO_ODD_IRQn);
    return true;
}

static void edges(uint32_t mask) {
    uint32_t f = GPIO->IF & GPIO->IEN & mask & ((1u << EDGES) - 1);
    GPIO->IF_CLR = f;
    for (int i = 0; f; i++, f >>= 1) if ((f & 1) && line[i]) craft_hal_edge(line[i] - 1);
}
void GPIO_EVEN_IRQHandler(void) { edges(0x555); }
void GPIO_ODD_IRQHandler(void) { edges(0xaaa); }
