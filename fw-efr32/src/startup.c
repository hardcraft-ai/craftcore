// SPDX-License-Identifier: Apache-2.0
// Start of a program: the vector table, .data copied and .bss cleared, then main().
#include <stdint.h>

#include "efr32.h"

#ifdef CRAFT_CODE_IN_RAM
extern uint32_t _sitext, _stext, _etext;
#endif
extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _estack;
extern int main(void);

#ifdef CRAFT_CODE_IN_RAM
// The program's code and constants run from RAM: the flash, a chip of its own behind a cache and decryption, is only
// read here, once. The vector table goes along, so that no interrupt goes to the flash either. This function stays
// in the flash, and calls nothing until the code is in its place (the loops must not become a memcpy()).
static uint32_t ram_vectors[16 + EXT_IRQ_COUNT] __attribute__((aligned(512)));
extern const uint32_t _svectors[];
__attribute__((noreturn, section(".startup"), optimize("no-tree-loop-distribute-patterns")))
#else
__attribute__((noreturn))
#endif
void Reset_Handler(void) {
#ifdef __ARM_FP
    SCB->CPACR |= 0xfu << 20;           // the FPU on, before any code that may use it
    __DSB();
    __ISB();
#endif
#ifdef CRAFT_CODE_IN_RAM
    for (uint32_t *s = &_sitext, *d = &_stext; d < &_etext;) *d++ = *s++;
#endif
    for (uint32_t *s = &_sidata, *d = &_sdata; d < &_edata;) *d++ = *s++;
    for (uint32_t *d = &_sbss; d < &_ebss;) *d++ = 0;
#ifdef CRAFT_CODE_IN_RAM
    for (unsigned i = 0; i < 16 + EXT_IRQ_COUNT; i++) ram_vectors[i] = _svectors[i];
    SCB->VTOR = (uint32_t)ram_vectors;
    __DSB();
    __ISB();
#endif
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
void CRAFT_UART_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
#ifdef CRAFT_SERIES3
#define UART2_IRQn       EUSART1_RX_IRQn                // the one of common/hal.h
#define UART2_IRQHandler EUSART1_RX_IRQHandler
#else
#define UART2_IRQn       USART1_RX_IRQn
#define UART2_IRQHandler USART1_RX_IRQHandler
#endif
void UART2_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIMER1_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void GPIO_EVEN_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void GPIO_ODD_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));

#ifdef CRAFT_RADIO154
// The radio's interrupts go to its library
#define RADIO_IRQS(X) \
    X(SYSMBLPW0CPU) X(SYSRTC_SEQ) X(BUFC) X(FRC_PRI) X(FRC) X(PROTIMER) X(RAC_RSM) X(RAC_SEQ) X(SYNTH) X(RFECA0) \
    X(RFECA1) X(MODEM) X(AGC)
#define DECLARE(name) void name##_IRQHandler(void);
#define ENTRY(name)   [16 + name##_IRQn] = name##_IRQHandler,
RADIO_IRQS(DECLARE)
#endif

// Sixteen entries of the core, then the chip's interrupts; those craftcore uses by name, the rest to the default
typedef void (*vector_t)(void);
__attribute__((section(".vectors"), used)) static const vector_t vectors[16 + EXT_IRQ_COUNT] = {
    [0] = (vector_t)&_estack, [1] = Reset_Handler, [2] = NMI_Handler, [3] = HardFault_Handler,
    [4 ... 15] = Default_Handler,
    [11] = SVC_Handler, [14] = PendSV_Handler, [15] = SysTick_Handler,
    [16 ... 16 + EXT_IRQ_COUNT - 1] = Default_Handler,
    [16 + CRAFT_UART_IRQn] = CRAFT_UART_IRQHandler,
    [16 + UART2_IRQn] = UART2_IRQHandler, [16 + TIMER1_IRQn] = TIMER1_IRQHandler,
    [16 + GPIO_EVEN_IRQn] = GPIO_EVEN_IRQHandler, [16 + GPIO_ODD_IRQn] = GPIO_ODD_IRQHandler,
#ifdef CRAFT_RADIO154
    RADIO_IRQS(ENTRY)
#endif
};
