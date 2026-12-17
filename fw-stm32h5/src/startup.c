// SPDX-License-Identifier: Apache-2.0
// Start of an STM32H5 program: the vector table, .data copied and .bss cleared, then main()
#include "stm32h5.h"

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
#define WEAK(name) void name##Handler(void) __attribute__((weak, alias("Default_Handler")));
WEAK(NMI_) WEAK(HardFault_) WEAK(SVC_) WEAK(PendSV_) WEAK(SysTick_)
#define IRQS(X) X(EXTI0) X(EXTI1) X(EXTI2) X(EXTI3) X(EXTI4) X(EXTI5) X(EXTI6) X(EXTI7) X(EXTI8) X(EXTI9) X(EXTI10) \
    X(EXTI11) X(EXTI12) X(EXTI13) X(EXTI14) X(EXTI15) X(TIM6) X(USART1) X(USART2) X(USART3) X(UART4) X(UART5) X(USART6) \
    X(UART7) X(UART8) X(UART9) X(USART10) X(USART11) X(UART12)
#define WEAK_IRQ(name) WEAK(name##_IRQ)
IRQS(WEAK_IRQ)

#define LAST_IRQ LPTIM6_IRQn
#pragma GCC diagnostic ignored "-Woverride-init"
#define ENTRY(name) [16 + name##_IRQn] = name##_IRQHandler,
__attribute__((section(".vectors"), used)) const vector_t craft_vectors[16 + LAST_IRQ + 1] = {
    [0] = (vector_t)&_estack, [1 ... 16 + LAST_IRQ] = Default_Handler,
    [1] = Reset_Handler, [2] = NMI_Handler, [3] = HardFault_Handler, [11] = SVC_Handler, [14] = PendSV_Handler,
    [15] = SysTick_Handler, IRQS(ENTRY)
};
