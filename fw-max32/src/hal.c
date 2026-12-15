// SPDX-License-Identifier: Apache-2.0
// The MAX32657's pins for common/hal.h: P0.0 to P0.13
#include "hal.h"

#include <stdlib.h>
#include <string.h>

#include "max32.h"

int craft_pin(const char *name) {
    char *end;
    if (!name || strncmp(name, "P0.", 3) || name[3] < '0' || name[3] > '9') return -1;
    long n = strtol(name + 3, &end, 10);
    if (*end || n > 13 || n == CRAFT_TX_PIN || n == CRAFT_RX_PIN) return -1;
#ifdef CRAFT_LED_PIN
    if (n == CRAFT_LED_PIN) return -1;
#endif
    return (int)n;
}

void craft_pin_mode(int pin, int mode) {
    uint32_t bit = 1u << pin;
    if (mode == CRAFT_PIN_OUT) {
        MXC_GPIO0->outen_set = bit;
    } else {
        MXC_GPIO0->outen_clr = bit;
        if (mode == CRAFT_PIN_IN) MXC_GPIO0->padctrl &= ~bit; else MXC_GPIO0->padctrl |= bit;
        if (mode == CRAFT_PIN_UP) MXC_GPIO0->pssel |= bit; else MXC_GPIO0->pssel &= ~bit;
    }
    MXC_GPIO0->inen |= bit;             // the input on in every mode, to read the pin itself
    MXC_GPIO0->en0_set = bit;
}

void craft_pin_write(int pin, bool high) {
    if (high) MXC_GPIO0->out_set = 1u << pin; else MXC_GPIO0->out_clr = 1u << pin;
}

bool craft_pin_read(int pin) { return (MXC_GPIO0->in >> pin) & 1; }

bool craft_hal_edges(int pin, int edges) {
    uint32_t bit = 1u << pin;
    MXC_GPIO0->inten_clr = bit;
    if (!edges) return true;
    MXC_GPIO0->intmode |= bit;          // an edge, not a level
    if (edges == (CRAFT_RISING | CRAFT_FALLING)) MXC_GPIO0->dualedge |= bit; else MXC_GPIO0->dualedge &= ~bit;
    if (edges == CRAFT_RISING) MXC_GPIO0->intpol |= bit; else MXC_GPIO0->intpol &= ~bit;
    MXC_GPIO0->intfl_clr = bit;
    MXC_GPIO0->inten_set = bit;
    NVIC_EnableIRQ(GPIO0_IRQn);
    return true;
}

void GPIO0_IRQHandler(void) {
    uint32_t f = MXC_GPIO0->intfl & MXC_GPIO0->inten;
    MXC_GPIO0->intfl_clr = f;
    for (int i = 0; f; i++, f >>= 1) if (f & 1) craft_hal_edge(i);
}
