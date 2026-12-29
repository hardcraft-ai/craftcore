// SPDX-License-Identifier: Apache-2.0
// Start of an STM32L4 program: the vector table, and what comes before main(): a request to start the ROM's DFU
// bootloader is honoured first, with the chip as a restart left it; then .data is copied and .bss cleared.
#include "stm32l4.h"

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _estack;
extern int main(void);
typedef void (*vector_t)(void);
extern const vector_t craft_vectors[];

// Kept across a restart: ++dfu sets it, the next start reads and clears it
__attribute__((section(".noinit"))) volatile uint32_t craft_dfu_request;

static void __attribute__((noreturn)) start_rom(void) {
    // The ROM's bootloader where it expects to be: system memory mapped at address 0, its own stack and entry
    RCC->APB2ENR |= RCC_APB2ENR_SYSCFGEN;
    (void)RCC->APB2ENR;
    SYSCFG->MEMRMP = (SYSCFG->MEMRMP & ~SYSCFG_MEMRMP_MEM_MODE) | SYSCFG_MEMRMP_MEM_MODE_0;
    __DSB(); __ISB();
    const uint32_t *rom = (const uint32_t *)0x1fff0000u;
    __asm volatile("msr msp, %0\n bx %1\n" : : "r"(rom[0]), "r"(rom[1]));
    __builtin_unreachable();
}

void __attribute__((noreturn)) Reset_Handler(void) {
    l4_deep_start();                                                // may go back to sleep at once
    if (craft_dfu_request == CRAFT_DFU_MAGIC) {
        craft_dfu_request = 0;
        start_rom();
    }
    SCB->VTOR = (uint32_t)craft_vectors;
    SCB->CPACR |= 0xfu << 20;                                       // the FPU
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
#define IRQS(X) X(EXTI0) X(EXTI1) X(EXTI2) X(EXTI3) X(EXTI4) X(EXTI9_5) X(EXTI15_10) X(TIM6_DAC) X(USART1) X(USART2) X(USB) \
    X(RTC_WKUP) X(LPTIM1) X(LPUART1)
#define WEAK_IRQ(name) WEAK(name##_IRQ)
IRQS(WEAK_IRQ)

#define LAST_IRQ CRS_IRQn
#pragma GCC diagnostic ignored "-Woverride-init"
#define ENTRY(name) [16 + name##_IRQn] = name##_IRQHandler,
// MemManage, BusFault and UsageFault are not enabled: each comes as a HardFault
__attribute__((section(".vectors"), used)) const vector_t craft_vectors[16 + LAST_IRQ + 1] = {
    [0] = (vector_t)&_estack, [1 ... 16 + LAST_IRQ] = Default_Handler,
    [1] = Reset_Handler, [2] = NMI_Handler, [3] = HardFault_Handler, [11] = SVC_Handler, [14] = PendSV_Handler,
    [15] = SysTick_Handler, IRQS(ENTRY)
};
