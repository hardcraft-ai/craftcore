// SPDX-License-Identifier: Apache-2.0
// The pins of a SAM or PIC32CM for common/hal.h, and their edges
#include "hal.h"
#include "sam.h"

// The register for an output's level also chooses a pull's direction, so the level asked for is kept here: a pin that
// turns between a pull-up and a low output, as I2C does, stays right.
static uint32_t level[2], watched[2];

void craft_pin_mode(int pin, int mode) {
    port_group_registers_t *p = SAM_PORT(pin);
    const uint32_t bit = SAM_BIT(pin);
    uint8_t cfg = PORT_PINCFG_INEN_Msk;                             // the input on in every mode, to read the pin itself
    if (mode == CRAFT_PIN_OUT) {
        if (level[pin >> 5] & bit) p->PORT_OUTSET = bit; else p->PORT_OUTCLR = bit;
        p->PORT_DIRSET = bit;
    } else {
        p->PORT_DIRCLR = bit;
        if (mode != CRAFT_PIN_IN) cfg |= PORT_PINCFG_PULLEN_Msk;
        if (mode == CRAFT_PIN_UP) p->PORT_OUTSET = bit; else p->PORT_OUTCLR = bit;
    }
    if (watched[pin >> 5] & bit) cfg |= PORT_PINCFG_PMUXEN_Msk;
    p->PORT_PINCFG[pin & 31] = cfg;
}

void craft_pin_write(int pin, bool high) {
    port_group_registers_t *p = SAM_PORT(pin);
    const uint32_t bit = SAM_BIT(pin);
    if (high) level[pin >> 5] |= bit; else level[pin >> 5] &= ~bit;
    if (!(p->PORT_DIR & bit)) return;                               // it counts when the pin becomes an output
    if (high) p->PORT_OUTSET = bit; else p->PORT_OUTCLR = bit;
}

bool craft_pin_read(int pin) { return (SAM_PORT(pin)->PORT_IN >> (pin & 31)) & 1; }

// ---- edges: sixteen lines of the EIC, each shared by some pins. A watched pin is the EIC's, an input.

#if SAM_E5X
#define EIC_CONFIGS EIC_REGS->EIC_CONFIG
#else
#define EIC_CONFIGS (&EIC_REGS->EIC_CONFIG0)
#endif
static int8_t line_pin[16] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };

bool craft_hal_edges(int pin, int edges) {
    static bool ready;
    const int line = sam_pin_extint(pin);
    if (line < 0) return !edges;
    if (edges ? line_pin[line] >= 0 && line_pin[line] != pin : line_pin[line] != pin) return !edges;
    if (!ready) {
        MCLK_REGS->MCLK_APBAMASK |= MCLK_APBAMASK_EIC_Msk;
        sam_gclk(EIC_GCLK_ID);
#if !SAM_E5X
        NVIC_EnableIRQ(EIC_IRQn);
#endif
        ready = true;
    }
    EIC_REGS->EIC_INTENCLR = 1u << line;
    EIC_REGS->EIC_CTRLA = 0;                                        // the lines' settings are writable only when it is off
    while (EIC_REGS->EIC_SYNCBUSY & EIC_SYNCBUSY_ENABLE_Msk) {}
    const int shift = (line & 7) * 4;
    volatile uint32_t *const config = &EIC_CONFIGS[line >> 3];
    *config = (*config & ~(15u << shift)) | (uint32_t)(edges & 3) << shift;      // 1 rising, 2 falling, 3 both, as hal.h has them
    EIC_REGS->EIC_CTRLA = EIC_CTRLA_ENABLE_Msk;
    while (EIC_REGS->EIC_SYNCBUSY & EIC_SYNCBUSY_ENABLE_Msk) {}
#if SAM_E5X
    const IRQn_Type irq = (IRQn_Type)(EIC_EXTINT_0_IRQn + line);
#endif
    if (!edges) {
        line_pin[line] = -1;
        watched[pin >> 5] &= ~SAM_BIT(pin);
        SAM_PORT(pin)->PORT_PINCFG[pin & 31] &= (uint8_t)~PORT_PINCFG_PMUXEN_Msk;
#if SAM_E5X
        NVIC_DisableIRQ(irq);
#endif
        return true;
    }
    line_pin[line] = (int8_t)pin;
    watched[pin >> 5] |= SAM_BIT(pin);
    sam_pin_mux(pin, 0);
    craft_wait_us(1);                                               // three of its clocks, so that this is no edge
    EIC_REGS->EIC_INTFLAG = 1u << line;
    EIC_REGS->EIC_INTENSET = 1u << line;
#if SAM_E5X
    NVIC_ClearPendingIRQ(irq);
    NVIC_EnableIRQ(irq);
#endif
    return true;
}

static void edges_seen(void) {
    uint32_t f = EIC_REGS->EIC_INTFLAG & EIC_REGS->EIC_INTENSET;
    EIC_REGS->EIC_INTFLAG = f;
    for (int i = 0; f; i++, f >>= 1) if ((f & 1) && line_pin[i] >= 0) craft_hal_edge(line_pin[i]);
}
#if SAM_E5X
#define E(n) void EIC_EXTINT_##n##_Handler(void) { edges_seen(); }
E(0) E(1) E(2) E(3) E(4) E(5) E(6) E(7) E(8) E(9) E(10) E(11) E(12) E(13) E(14) E(15)
#else
void EIC_Handler(void) { edges_seen(); }
#endif
