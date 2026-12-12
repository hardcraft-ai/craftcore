// SPDX-License-Identifier: Apache-2.0
// Start of an EFR32 program: the vector table, .data copied and .bss cleared, then main().
#include <stdint.h>

#include "efr32.h"

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _estack;
extern int main(void);

void __attribute__((noreturn)) Reset_Handler(void) {
    for (uint32_t *s = &_sidata, *d = &_sdata; d < &_edata;) *d++ = *s++;
    for (uint32_t *d = &_sbss; d < &_ebss;) *d++ = 0;
    main();
    for (;;) {}
}

// A fault or an interrupt nobody asked for: wait for the watchdog, which restarts the chip
void Default_Handler(void) { for (;;) {} }
void NMI_Handler(void) __attribute__((weak, alias("Default_Handler")));
void HardFault_Handler(void) __attribute__((weak, alias("Default_Handler")));
void SVC_Handler(void) __attribute__((weak, alias("Default_Handler")));
void PendSV_Handler(void) __attribute__((weak, alias("Default_Handler")));
void SysTick_Handler(void) __attribute__((weak, alias("Default_Handler")));
void EUART0_RX_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));

// Sixteen entries of the core, then the chip's interrupts; those craftcore uses by name, the rest to the default
typedef void (*vector_t)(void);
__attribute__((section(".vectors"), used)) static const vector_t vectors[16 + EXT_IRQ_COUNT] = {
    [0] = (vector_t)&_estack, [1] = Reset_Handler, [2] = NMI_Handler, [3] = HardFault_Handler,
    [4 ... 15] = Default_Handler,
    [11] = SVC_Handler, [14] = PendSV_Handler, [15] = SysTick_Handler,
    [16 ... 16 + EXT_IRQ_COUNT - 1] = Default_Handler,
    [16 + EUART0_RX_IRQn] = EUART0_RX_IRQHandler,
};
