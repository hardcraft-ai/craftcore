// SPDX-License-Identifier: Apache-2.0
// Start of a MAX32657 program: the vector table, .data copied and .bss cleared, then main(). The chip's boot ROM
// starts it in the secure state, and it stays there: the program has the whole chip.
#include "max32.h"

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _estack;
extern int main(void);
typedef void (*vector_t)(void);
extern const vector_t craft_vectors[];

void __attribute__((noreturn)) Reset_Handler(void) {
    SCB->VTOR = (uint32_t)craft_vectors;
    SCB->CPACR |= 0xfu << 20;               // the FPU on, before any code that uses it
    __DSB(); __ISB();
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
void UART_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void GPIO0_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void SPI_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void I3C_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TMR0_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TMR1_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TMR2_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TMR3_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TMR4_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TMR5_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));

#define IRQ(n) [16 + n##_IRQn] = n##_IRQHandler
#pragma GCC diagnostic ignored "-Woverride-init"
__attribute__((section(".vectors"), used)) const vector_t craft_vectors[MXC_IRQ_COUNT] = {
    [0] = (vector_t)&_estack, [1 ... MXC_IRQ_COUNT - 1] = Default_Handler,
    [1] = Reset_Handler, [2] = NMI_Handler, [3] = HardFault_Handler,
    [11] = SVC_Handler, [14] = PendSV_Handler, [15] = SysTick_Handler,
    IRQ(UART), IRQ(GPIO0), IRQ(SPI), IRQ(I3C),
    IRQ(TMR0), IRQ(TMR1), IRQ(TMR2), IRQ(TMR3), IRQ(TMR4), IRQ(TMR5),
};
