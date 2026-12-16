// SPDX-License-Identifier: Apache-2.0
// Start of a SAM or PIC32CM program: the vector table, .data copied and .bss cleared, then main()
#include "sam.h"

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _estack;
extern int main(void);
typedef void (*vector_t)(void);
extern const vector_t craft_vectors[];

void __attribute__((noreturn)) Reset_Handler(void) {
    SCB->VTOR = (uint32_t)craft_vectors;
#if SAM_E5X
    SCB->CPACR |= 0xfu << 20;               // the FPU on, before any code that uses it
#endif
    __DSB(); __ISB();
    for (uint32_t *s = &_sidata, *d = &_sdata; d < &_edata;) *d++ = *s++;
    for (uint32_t *d = &_sbss; d < &_ebss;) *d++ = 0;
    main();
    for (;;) {}
}

// A fault or an interrupt nobody asked for: wait for the watchdog, which restarts the chip
void Default_Handler(void) { for (;;) {} }
#define WEAK(name) void name##_Handler(void) __attribute__((weak, alias("Default_Handler")));
WEAK(NMI) WEAK(HardFault) WEAK(SVC) WEAK(PendSV) WEAK(SysTick) WEAK(TC0)
#define IRQ(name) [16 + name##_IRQn] = name##_Handler
#if SAM_E5X
WEAK(SERCOM0_2) WEAK(SERCOM1_2) WEAK(SERCOM2_2) WEAK(SERCOM3_2) WEAK(SERCOM4_2) WEAK(SERCOM5_2)
WEAK(EIC_EXTINT_0) WEAK(EIC_EXTINT_1) WEAK(EIC_EXTINT_2) WEAK(EIC_EXTINT_3) WEAK(EIC_EXTINT_4) WEAK(EIC_EXTINT_5)
WEAK(EIC_EXTINT_6) WEAK(EIC_EXTINT_7) WEAK(EIC_EXTINT_8) WEAK(EIC_EXTINT_9) WEAK(EIC_EXTINT_10) WEAK(EIC_EXTINT_11)
WEAK(EIC_EXTINT_12) WEAK(EIC_EXTINT_13) WEAK(EIC_EXTINT_14) WEAK(EIC_EXTINT_15)
#else
WEAK(SERCOM0) WEAK(SERCOM1) WEAK(SERCOM2) WEAK(SERCOM3) WEAK(EIC)
#endif

#pragma GCC diagnostic ignored "-Woverride-init"
__attribute__((section(".vectors"), used)) const vector_t craft_vectors[16 + PERIPH_MAX_IRQn + 1] = {
    [0] = (vector_t)&_estack, [1 ... 16 + PERIPH_MAX_IRQn] = Default_Handler,
    [1] = Reset_Handler, [2] = NMI_Handler, IRQ(HardFault), [11] = SVC_Handler, IRQ(PendSV), IRQ(SysTick), IRQ(TC0),
#if SAM_E5X
    IRQ(SERCOM0_2), IRQ(SERCOM1_2), IRQ(SERCOM2_2), IRQ(SERCOM3_2), IRQ(SERCOM4_2), IRQ(SERCOM5_2),
    IRQ(EIC_EXTINT_0), IRQ(EIC_EXTINT_1), IRQ(EIC_EXTINT_2), IRQ(EIC_EXTINT_3), IRQ(EIC_EXTINT_4), IRQ(EIC_EXTINT_5),
    IRQ(EIC_EXTINT_6), IRQ(EIC_EXTINT_7), IRQ(EIC_EXTINT_8), IRQ(EIC_EXTINT_9), IRQ(EIC_EXTINT_10), IRQ(EIC_EXTINT_11),
    IRQ(EIC_EXTINT_12), IRQ(EIC_EXTINT_13), IRQ(EIC_EXTINT_14), IRQ(EIC_EXTINT_15),
#else
    IRQ(SERCOM0), IRQ(SERCOM1), IRQ(SERCOM2), IRQ(SERCOM3), IRQ(EIC),
#endif
};
