// SPDX-License-Identifier: Apache-2.0
// Start of an STM32WL3 program: the vector table, .data copied and .bss cleared, then main()
#include "stm32wl3.h"

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _estack;
extern int main(void);
typedef void (*vector_t)(void);
extern const vector_t craft_vectors[];

void __attribute__((noreturn)) Reset_Handler(void) {
    SCB->VTOR = (uint32_t)craft_vectors;
    __DSB(); __ISB();
    for (uint32_t *s = &_sidata, *d = &_sdata; d < &_edata;) *d++ = *s++;
    for (uint32_t *d = &_sbss; d < &_ebss;) *d++ = 0;
    __enable_irq();                                                 // the ROM starts the program with interrupts masked
    main();
    for (;;) {}
}

// A fault or an interrupt nobody asked for: wait for the watchdog, which restarts the chip
void Default_Handler(void) { for (;;) {} }
#define WEAK(name) void name##Handler(void) __attribute__((weak, alias("Default_Handler")));
WEAK(NMI_) WEAK(HardFault_) WEAK(SVC_) WEAK(PendSV_) WEAK(SysTick_)
#define IRQS(X) X(GPIOA) X(GPIOB) X(USART1) X(TIM16) X(SPI1) X(SPI3)
#define WEAK_IRQ(name) WEAK(name##_IRQ)
IRQS(WEAK_IRQ)

#define LAST_IRQ LCSC_LC_ACTIVITY_IRQn
#pragma GCC diagnostic ignored "-Woverride-init"
#define ENTRY(name) [16 + name##_IRQn] = name##_IRQHandler,
__attribute__((section(".vectors"), used)) const vector_t craft_vectors[16 + LAST_IRQ + 1] = {
    [0] = (vector_t)&_estack, [1 ... 16 + LAST_IRQ] = Default_Handler,
    [1] = Reset_Handler, [2] = NMI_Handler, [3] = HardFault_Handler, [11] = SVC_Handler, [14] = PendSV_Handler,
    [15] = SysTick_Handler, IRQS(ENTRY)
};
