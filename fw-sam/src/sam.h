// SPDX-License-Identifier: Apache-2.0
// What the SAM and PIC32CM part of craftcore shares between its files and gives a program: the chip's registers by
// Microchip's names (PORT_REGS, SERCOM0_REGS …), the clock the parts run on, and their switches.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include CRAFT_CHIP_HEADER

#if defined __SAME51J20A__
#define SAM_E5X      1
#define SAM_CORE_HZ  120000000u
#define SAM_PER_GEN  1                  // the clock generator of the parts
#define SAM_SERCOMS  6
#else
#define SAM_E5X      0                  // PIC32CM MC
#define SAM_CORE_HZ  48000000u
#define SAM_PER_GEN  0
#define SAM_SERCOMS  4
#endif
#define SAM_PER_HZ   48000000u

#define SAM_PORT(pin)  (&PORT_REGS->GROUP[(pin) >> 5])
#define SAM_BIT(pin)   (1u << ((pin) & 31))

// The clock of a part, by its number in the chip's header (SERCOM0_GCLK_ID_CORE …)
static inline void sam_gclk(uint32_t id) {
    GCLK_REGS->GCLK_PCHCTRL[id] = GCLK_PCHCTRL_GEN(SAM_PER_GEN) | GCLK_PCHCTRL_CHEN_Msk;
    while (!(GCLK_REGS->GCLK_PCHCTRL[id] & GCLK_PCHCTRL_CHEN_Msk)) {}
}

// ---- pins.c: what each pin can do, and the parts' pins

void sam_pin_mux(int pin, int function);                // one of the pin's other functions, A is 0
int  sam_pin_extint(int pin);                           // its line of the EIC, or -1
int  sam_pin_adc(int pin);                              // the ADC << 5 | its input, or -1
bool sam_pin_tcc(int pin, int nth, int *function, int *tcc, int *wo);       // nth 0 or 1
// The SERCOM (a UART or SPI) that has these pins on pads the mask for each allows, and is free; or -1. A pin of -1 is
// not asked for. pad[] and function[] get what was found, pad -1 for none.
int  sam_sercom_find(const int pin[3], const uint8_t pads[3], int pad[3], int function[3]);
void sam_sercom_take(int n);                            // its clocks on, and it reset
void sam_sercom_give(int n);

sercom_registers_t *sam_sercom(int n);
void sam_sercom_irq(int n, void (*fn)(int n));          // NULL: none
bool sam_usart(int n, int txpad, int rxpad, uint32_t baud);     // as a UART, 8N1, its receive interrupt on
