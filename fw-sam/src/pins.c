// SPDX-License-Identifier: Apache-2.0
// What each pin can do, and the SERCOMs, which are a UART, an SPI or an I2C each, on the pins that reach them
#include "hal.h"
#include "sam.h"

#define NONE             0xffff
#define MUX(fn, part, n) ((fn) << 8 | (part) << 4 | (n))
#define AIN(adc, n)      ((adc) << 5 | (n))
struct pin { uint8_t there; int8_t ext; uint16_t adc, sercom[2], tcc[2]; };
#include CRAFT_CHIP_PINS

int craft_pin(const char *name) {               // "PA5", "PB17"
    if (!name || name[0] != 'P' || (name[1] != 'A' && name[1] != 'B') || name[2] < '0' || name[2] > '9') return -1;
    int n = name[2] - '0';
    if (name[3]) {
        if (name[3] < '0' || name[3] > '9' || name[4]) return -1;
        n = n * 10 + name[3] - '0';
    }
    if (n > 31) return -1;
    int pin = (name[1] - 'A') * 32 + n;
    if (!pins[pin].there || pin == 30 || pin == 31 || pin == CRAFT_TX_PIN || pin == CRAFT_RX_PIN) return -1;     // PA30, 31: the debug port
#ifdef CRAFT_LED_PIN
    if (pin == CRAFT_LED_PIN) return -1;
#endif
    return pin;
}

void sam_pin_mux(int pin, int function) {
    port_group_registers_t *p = SAM_PORT(pin);
    const int n = pin & 31, shift = (n & 1) * 4;
    p->PORT_PMUX[n >> 1] = (uint8_t)((p->PORT_PMUX[n >> 1] & ~(15 << shift)) | function << shift);
    p->PORT_PINCFG[n] |= PORT_PINCFG_PMUXEN_Msk | PORT_PINCFG_INEN_Msk;
}

int sam_pin_extint(int pin) { return pins[pin].ext; }
int sam_pin_adc(int pin) { return pins[pin].adc == NONE || !pins[pin].there ? -1 : pins[pin].adc; }
bool sam_pin_tcc(int pin, int nth, int *function, int *tcc, int *wo) {
    const uint16_t m = pins[pin].tcc[nth];
    if (!pins[pin].there || m == NONE) return false;
    *function = m >> 8; *tcc = m >> 4 & 15; *wo = m & 15;
    return true;
}

// ---- the SERCOMs

#define SERCOMS SAM_SERCOMS
static uint8_t used;
static void (*handler[SERCOMS])(int);
static sercom_registers_t *const regs[SERCOMS] = {
    SERCOM0_REGS, SERCOM1_REGS, SERCOM2_REGS, SERCOM3_REGS,
#if SERCOMS > 4
    SERCOM4_REGS, SERCOM5_REGS,
#endif
};
sercom_registers_t *sam_sercom(int n) { return regs[n]; }

int sam_sercom_find(const int pin[3], const uint8_t pads[3], int pad[3], int function[3]) {
    for (int n = 0; n < SERCOMS; n++) {
        int found = 0;
        if (used >> n & 1) continue;
        for (int i = 0; i < 3; i++) {
            pad[i] = -1;
            if (pin[i] < 0) { found++; continue; }
            for (int k = 0; k < 2 && pad[i] < 0; k++) {
                const uint16_t m = pins[pin[i]].sercom[k];
                if (m == NONE || (m >> 4 & 15) != n || !(pads[i] >> (m & 15) & 1)) continue;
                pad[i] = m & 15;
                function[i] = m >> 8;
                found++;
            }
        }
        if (found == 3) return n;
    }
    return -1;
}

void sam_sercom_take(int n) {
    static const uint8_t gclk[SERCOMS] = {
        SERCOM0_GCLK_ID_CORE, SERCOM1_GCLK_ID_CORE, SERCOM2_GCLK_ID_CORE, SERCOM3_GCLK_ID_CORE,
#if SERCOMS > 4
        SERCOM4_GCLK_ID_CORE, SERCOM5_GCLK_ID_CORE,
#endif
    };
    used |= (uint8_t)(1 << n);
#if SAM_E5X
    if (n < 2) MCLK_REGS->MCLK_APBAMASK |= MCLK_APBAMASK_SERCOM0_Msk << n;
    else if (n < 4) MCLK_REGS->MCLK_APBBMASK |= n == 2 ? MCLK_APBBMASK_SERCOM2_Msk : MCLK_APBBMASK_SERCOM3_Msk;
    else MCLK_REGS->MCLK_APBDMASK |= MCLK_APBDMASK_SERCOM4_Msk << (n - 4);
#else
    MCLK_REGS->MCLK_APBCMASK |= MCLK_APBCMASK_SERCOM0_Msk << n;
#endif
    sam_gclk(gclk[n]);
    regs[n]->USART_INT.SERCOM_CTRLA = SERCOM_USART_INT_CTRLA_SWRST_Msk;
    while (regs[n]->USART_INT.SERCOM_SYNCBUSY & SERCOM_USART_INT_SYNCBUSY_SWRST_Msk) {}
}

void sam_sercom_give(int n) {
    sam_sercom_irq(n, NULL);
    regs[n]->USART_INT.SERCOM_CTRLA = SERCOM_USART_INT_CTRLA_SWRST_Msk;
    while (regs[n]->USART_INT.SERCOM_SYNCBUSY & SERCOM_USART_INT_SYNCBUSY_SWRST_Msk) {}
    used &= (uint8_t)~(1 << n);
}

void sam_sercom_irq(int n, void (*fn)(int)) {
#if SAM_E5X                                     // four interrupts each; the third is the received byte
    const IRQn_Type irq = (IRQn_Type)(SERCOM0_2_IRQn + 4 * n);
#else
    const IRQn_Type irq = (IRQn_Type)(SERCOM0_IRQn + n);
#endif
    if (!fn) NVIC_DisableIRQ(irq);
    handler[n] = fn;
    if (fn) { NVIC_ClearPendingIRQ(irq); NVIC_EnableIRQ(irq); }
}
#if SAM_E5X
#define HANDLER(n) void SERCOM##n##_2_Handler(void) { if (handler[n]) handler[n](n); }
HANDLER(4) HANDLER(5)
#else
#define HANDLER(n) void SERCOM##n##_Handler(void) { if (handler[n]) handler[n](n); }
#endif
HANDLER(0) HANDLER(1) HANDLER(2) HANDLER(3)

bool sam_usart(int n, int txpad, int rxpad, uint32_t baud) {
    sercom_usart_int_registers_t *const u = &regs[n]->USART_INT;
    const uint32_t eighths = (SAM_PER_HZ / 2 + baud / 2) / (baud ? baud : 1);      // the divider of 16 samples a bit, times 8
    if (eighths < 8 || eighths > 8191 * 8) return false;
    u->SERCOM_BAUD = (uint16_t)(SERCOM_USART_INT_BAUD_FRAC_BAUD(eighths >> 3) | SERCOM_USART_INT_BAUD_FRAC_FP(eighths & 7));
    u->SERCOM_CTRLB = (txpad >= 0 ? SERCOM_USART_INT_CTRLB_TXEN_Msk : 0) | (rxpad >= 0 ? SERCOM_USART_INT_CTRLB_RXEN_Msk : 0);
    while (u->SERCOM_SYNCBUSY) {}
    u->SERCOM_INTENSET = SERCOM_USART_INT_INTENSET_RXC_Msk;
    u->SERCOM_CTRLA = SERCOM_USART_INT_CTRLA_MODE_USART_INT_CLK | SERCOM_USART_INT_CTRLA_DORD_Msk | SERCOM_USART_INT_CTRLA_SAMPR(1)
                    | SERCOM_USART_INT_CTRLA_TXPO(txpad == 2 ? 1 : 0) | SERCOM_USART_INT_CTRLA_RXPO(rxpad < 0 ? 3 : rxpad)
                    | SERCOM_USART_INT_CTRLA_ENABLE_Msk;
    while (u->SERCOM_SYNCBUSY) {}
    return true;
}
