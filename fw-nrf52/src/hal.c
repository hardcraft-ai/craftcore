// SPDX-License-Identifier: Apache-2.0
// The nRF52's and nRF5340's pins for common/hal.h: P0.0 to P0.31, then P1.0 and up on the chips that have it. Edges
// take one of the eight GPIOTE channels each.
#include "hal.h"

#include <stdlib.h>
#include <string.h>

#include "nrf52.h"

#ifdef NRF5340_XXAA_APPLICATION
#define EDGE          NRF_GPIOTE0
#define EDGE_IRQn     GPIOTE0_IRQn
#define EDGE_IRQHandler GPIOTE0_IRQHandler
#else
#define EDGE          NRF_GPIOTE
#define EDGE_IRQn     GPIOTE_IRQn
#define EDGE_IRQHandler GPIOTE_IRQHandler
#endif
#ifdef NRF_P1
#define PORT(pin) ((pin) < 32 ? NRF_P0 : NRF_P1)
#define PORTS 2
#else
#define PORT(pin) NRF_P0
#define PORTS 1
#endif
#define BIT(pin) (1u << ((pin) & 31))

int craft_pin(const char *name) {
    char *end;
    if (!name || name[0] != 'P' || name[1] < '0' || name[1] >= '0' + PORTS || name[2] != '.' || name[3] < '0'
        || name[3] > '9') return -1;
    long n = strtol(name + 3, &end, 10), port = name[1] - '0';
    if (*end || n > (port ? 15 : 31)) return -1;
    if (!port && n < 2) return -1;                                  // the 32 kHz crystal's
#if CRAFT_UART
    if (!port && (n == CRAFT_UART_TX || n == CRAFT_UART_RX || n == 21)) return -1;      // 21: reset
#elif !defined(NRF5340_XXAA_APPLICATION)
    if (!port && n == 18) return -1;                                // reset
#endif
#ifdef CRAFT_LED_PIN
    if (n == CRAFT_LED_PIN && CRAFT_LED_PORT == PORT(port * 32)) return -1;
#endif
    return (int)(port * 32 + n);
}

void craft_pin_mode(int pin, int mode) {
    static const uint32_t pull[] = { GPIO_PIN_CNF_PULL_Disabled, GPIO_PIN_CNF_PULL_Pullup, GPIO_PIN_CNF_PULL_Pulldown,
                                     GPIO_PIN_CNF_PULL_Disabled };
    PORT(pin)->PIN_CNF[pin & 31] = (mode == CRAFT_PIN_OUT ? GPIO_PIN_CNF_DIR_Output : GPIO_PIN_CNF_DIR_Input)
                                       << GPIO_PIN_CNF_DIR_Pos
                                 | GPIO_PIN_CNF_INPUT_Connect << GPIO_PIN_CNF_INPUT_Pos
                                 | pull[mode] << GPIO_PIN_CNF_PULL_Pos;
}

void craft_pin_write(int pin, bool high) { if (high) PORT(pin)->OUTSET = BIT(pin); else PORT(pin)->OUTCLR = BIT(pin); }
bool craft_pin_read(int pin) { return (PORT(pin)->IN & BIT(pin)) != 0; }

static uint8_t channel[8];              // the pin of each, plus one

bool craft_hal_edges(int pin, int edges) {
    int c = -1;
    for (int i = 7; i >= 0; i--) if (!channel[i]) c = i;
    for (int i = 0; i < 8; i++) if (channel[i] == pin + 1) c = i;
    if (c < 0) return !edges;
    if (!edges && channel[c] != pin + 1) return true;
    EDGE->INTENCLR = 1u << c;
    EDGE->CONFIG[c] = 0;
    channel[c] = 0;
    if (!edges) return true;
    EDGE->CONFIG[c] = GPIOTE_CONFIG_MODE_Event << GPIOTE_CONFIG_MODE_Pos | (uint32_t)pin << GPIOTE_CONFIG_PSEL_Pos
                    | (uint32_t)edges << GPIOTE_CONFIG_POLARITY_Pos;        // 1 low to high, 2 high to low, 3 both
    channel[c] = (uint8_t)(pin + 1);
    EDGE->EVENTS_IN[c] = 0;
    EDGE->INTENSET = 1u << c;
    NVIC_SetPriority(EDGE_IRQn, 6);     // below the SoftDevice's own priorities
    NVIC_EnableIRQ(EDGE_IRQn);
    return true;
}

void EDGE_IRQHandler(void) {
    for (int c = 0; c < 8; c++) {
        if (!channel[c] || !EDGE->EVENTS_IN[c]) continue;
        EDGE->EVENTS_IN[c] = 0;
        (void)EDGE->EVENTS_IN[c];
        craft_hal_edge(channel[c] - 1);
    }
}
