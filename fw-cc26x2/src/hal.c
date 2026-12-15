// SPDX-License-Identifier: Apache-2.0
// The CC26x2's pins for common/hal.h: DIO0 to DIO30
#include "hal.h"

#include <stdlib.h>
#include <string.h>

#include "cc26x2.h"

#define G(reg) HWREG(GPIO_BASE + GPIO_O_##reg)

int craft_pin(const char *name) {
    char *end;
    if (!name || strncmp(name, "DIO", 3) || name[3] < '0' || name[3] > '9') return -1;
    long n = strtol(name + 3, &end, 10);
    if (*end || n > 30 || n == CRAFT_TX_PIN || n == CRAFT_RX_PIN) return -1;
#ifdef CRAFT_LED_PIN
    if (n == CRAFT_LED_PIN) return -1;
#endif
    return (int)n;
}

void craft_pin_mode(int pin, int mode) {
    static const uint32_t pull[] = { IOC_IOCFG0_PULL_CTL_DIS, IOC_IOCFG0_PULL_CTL_UP, IOC_IOCFG0_PULL_CTL_DWN,
                                     IOC_IOCFG0_PULL_CTL_DIS };
    const uint32_t edge = IOC_IOCFG0_EDGE_IRQ_EN | IOC_IOCFG0_EDGE_DET_M;
    if (mode != CRAFT_PIN_OUT) G(DOE31_0) &= ~(1u << pin);
    IOCFG(pin) = (IOCFG(pin) & edge) | IOC_IOCFG0_PORT_ID_GPIO | IOC_IOCFG0_IE | pull[mode];
    if (mode == CRAFT_PIN_OUT) G(DOE31_0) |= 1u << pin;
}

void craft_pin_write(int pin, bool high) { if (high) G(DOUTSET31_0) = 1u << pin; else G(DOUTCLR31_0) = 1u << pin; }
bool craft_pin_read(int pin) { return (G(DIN31_0) >> pin) & 1; }

bool craft_hal_edges(int pin, int edges) {
    uint32_t c = IOCFG(pin) & ~(IOC_IOCFG0_EDGE_IRQ_EN | IOC_IOCFG0_EDGE_DET_M);
    IOCFG(pin) = c;
    G(EVFLAGS31_0) = 1u << pin;
    if (!edges) return true;
    c |= edges == CRAFT_RISING ? IOC_IOCFG0_EDGE_DET_POS : edges == CRAFT_FALLING ? IOC_IOCFG0_EDGE_DET_NEG
                                                                                  : IOC_IOCFG0_EDGE_DET_BOTH;
    IOCFG(pin) = c | IOC_IOCFG0_EDGE_IRQ_EN;
    NVIC_EnableIRQ(GPIO_IRQn);
    return true;
}

void GPIO_IRQHandler(void) {
    uint32_t f = G(EVFLAGS31_0);
    G(EVFLAGS31_0) = f;
    (void)G(EVFLAGS31_0);
    for (int i = 0; f; i++, f >>= 1) if (f & 1) craft_hal_edge(i);
}
