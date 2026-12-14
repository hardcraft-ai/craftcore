// SPDX-License-Identifier: Apache-2.0
// Start of a program on the application core of an nRF5340, from address 0 with no bootloader: the vector table,
// and what comes before main(). Nordic's SystemInit() applies the chip's errata fixes, keeps the debug port open as
// the UICR says (APPROTECT), and turns the FPU on. The network core stays held in reset: nothing here starts it.
#include <stdint.h>

#include "nrf52.h"

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _estack;
extern int main(void);
extern const void *const craft_vectors[];

void __attribute__((noreturn)) Reset_Handler(void) {
    SCB->VTOR = (uint32_t)craft_vectors;
    for (uint32_t *s = &_sidata, *d = &_sdata; d < &_edata;) *d++ = *s++;
    for (uint32_t *d = &_sbss; d < &_ebss;) *d++ = 0;
    SystemInit();
    main();
    for (;;) {}
}

// A fault or an interrupt nobody asked for: wait for the watchdog, which restarts the chip
void Default_Handler(void) { for (;;) {} }
#define WEAK __attribute__((weak, alias("Default_Handler")))
void NMI_Handler(void) WEAK;
void HardFault_Handler(void) WEAK;
void MemoryManagement_Handler(void) WEAK;
void BusFault_Handler(void) WEAK;
void UsageFault_Handler(void) WEAK;
void SecureFault_Handler(void) WEAK;
void SVC_Handler(void) WEAK;
void DebugMon_Handler(void) WEAK;
void PendSV_Handler(void) WEAK;
void SysTick_Handler(void) WEAK;
// The application core's interrupts by Nordic's names: a device defines the handler it needs
void FPU_IRQHandler(void) WEAK;
void CACHE_IRQHandler(void) WEAK;
void SPU_IRQHandler(void) WEAK;
void CLOCK_POWER_IRQHandler(void) WEAK;
void SERIAL0_IRQHandler(void) WEAK;
void SERIAL1_IRQHandler(void) WEAK;
void SPIM4_IRQHandler(void) WEAK;
void SERIAL2_IRQHandler(void) WEAK;
void SERIAL3_IRQHandler(void) WEAK;
void GPIOTE0_IRQHandler(void) WEAK;
void SAADC_IRQHandler(void) WEAK;
void TIMER0_IRQHandler(void) WEAK;
void TIMER1_IRQHandler(void) WEAK;
void TIMER2_IRQHandler(void) WEAK;
void RTC0_IRQHandler(void) WEAK;
void RTC1_IRQHandler(void) WEAK;
void WDT0_IRQHandler(void) WEAK;
void WDT1_IRQHandler(void) WEAK;
void COMP_LPCOMP_IRQHandler(void) WEAK;
void EGU0_IRQHandler(void) WEAK;
void EGU1_IRQHandler(void) WEAK;
void EGU2_IRQHandler(void) WEAK;
void EGU3_IRQHandler(void) WEAK;
void EGU4_IRQHandler(void) WEAK;
void EGU5_IRQHandler(void) WEAK;
void PWM0_IRQHandler(void) WEAK;
void PWM1_IRQHandler(void) WEAK;
void PWM2_IRQHandler(void) WEAK;
void PWM3_IRQHandler(void) WEAK;
void PDM0_IRQHandler(void) WEAK;
void I2S0_IRQHandler(void) WEAK;
void IPC_IRQHandler(void) WEAK;
void QSPI_IRQHandler(void) WEAK;
void NFCT_IRQHandler(void) WEAK;
void GPIOTE1_IRQHandler(void) WEAK;
void QDEC0_IRQHandler(void) WEAK;
void QDEC1_IRQHandler(void) WEAK;
void USBD_IRQHandler(void) WEAK;
void USBREGULATOR_IRQHandler(void) WEAK;
void KMU_IRQHandler(void) WEAK;
void CRYPTOCELL_IRQHandler(void) WEAK;

// Sixteen entries of the core, then the chip's 69 interrupt numbers in their order (0: none at that number)
__attribute__((section(".vectors"), used)) const void *const craft_vectors[16 + 69] = {
    &_estack, Reset_Handler, NMI_Handler, HardFault_Handler,
    MemoryManagement_Handler, BusFault_Handler, UsageFault_Handler, SecureFault_Handler,
    0, 0, 0, SVC_Handler, DebugMon_Handler, 0, PendSV_Handler, SysTick_Handler,
    FPU_IRQHandler, CACHE_IRQHandler, 0, SPU_IRQHandler, 0, CLOCK_POWER_IRQHandler, 0, 0, SERIAL0_IRQHandler,
    SERIAL1_IRQHandler, SPIM4_IRQHandler, SERIAL2_IRQHandler, SERIAL3_IRQHandler, GPIOTE0_IRQHandler,
    SAADC_IRQHandler, TIMER0_IRQHandler, TIMER1_IRQHandler, TIMER2_IRQHandler, 0, 0, RTC0_IRQHandler, RTC1_IRQHandler,
    0, 0, WDT0_IRQHandler, WDT1_IRQHandler, COMP_LPCOMP_IRQHandler, EGU0_IRQHandler, EGU1_IRQHandler, EGU2_IRQHandler,
    EGU3_IRQHandler, EGU4_IRQHandler, EGU5_IRQHandler, PWM0_IRQHandler, PWM1_IRQHandler, PWM2_IRQHandler,
    PWM3_IRQHandler, 0, PDM0_IRQHandler, 0, I2S0_IRQHandler, 0, IPC_IRQHandler, QSPI_IRQHandler, 0, NFCT_IRQHandler,
    0, GPIOTE1_IRQHandler, 0, 0, 0, QDEC0_IRQHandler, QDEC1_IRQHandler, 0, USBD_IRQHandler, USBREGULATOR_IRQHandler,
    0, KMU_IRQHandler, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, CRYPTOCELL_IRQHandler,
};
