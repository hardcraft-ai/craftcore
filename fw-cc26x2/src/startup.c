// SPDX-License-Identifier: Apache-2.0
// Start of a CC26x2 program: the vector table, the chip's trims, .data copied and .bss cleared, then main(). And the
// chip's configuration (CCFG), which its boot ROM reads from the end of the flash.
#include <stdint.h>

#include "cc26x2.h"
#include <inc/hw_ccfg.h>
#include <driverlib/setup.h>

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _estack;
extern int main(void);

void __attribute__((noreturn)) Reset_Handler(void) {
    SCB->CPACR |= 0xfu << 20;               // the FPU on, before any code that uses it
    __DSB(); __ISB();
    SetupTrimDevice();                      // TI's: what the factory measured of this chip into its analog parts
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
void UART0_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void GPT0A_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void UART1_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void GPIO_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));

typedef void (*vector_t)(void);
__attribute__((section(".vectors"), used)) static const vector_t vectors[NUM_INTERRUPTS] = {
    [0] = (vector_t)&_estack, [1] = Reset_Handler, [2] = NMI_Handler, [3] = HardFault_Handler,
    [4 ... 10] = Default_Handler,
    [11] = SVC_Handler, [12 ... 13] = Default_Handler, [14] = PendSV_Handler, [15] = SysTick_Handler,
    [16 ... INT_UART0_COMB - 1] = Default_Handler,
    [INT_AON_GPIO_EDGE] = GPIO_IRQHandler,
    [INT_UART0_COMB] = UART0_IRQHandler,
    [INT_UART0_COMB + 1 ... NUM_INTERRUPTS - 1] = Default_Handler,
    [INT_GPT0A] = GPT0A_IRQHandler, [INT_UART1_COMB] = UART1_IRQHandler,
};

// The configuration, word by word in its order in the flash. A field not named keeps the bits of erased flash, which
// the chip reads as "the usual". FIELD puts a value in a field of such a word.
#define FIELD(name, v)  (~(uint32_t)name##_M | ((uint32_t)(v) << name##_S))
#define AT(reg)         [(reg - CCFG_O_EXT_LF_CLK) / 4]
#define UNLOCK          0xc5u
__attribute__((section(".ccfg"), used)) static const uint32_t ccfg[22] = {
    [0 ... 21] = 0xffffffff,
    AT(CCFG_O_SIZE_AND_DIS_FLAGS) = FIELD(CCFG_SIZE_AND_DIS_FLAGS_SIZE_OF_CCFG, 88),
    // the DC/DC converter in use, the crystals of a LaunchPad: 48 MHz and 32.768 kHz
    AT(CCFG_O_MODE_CONF_1) = FIELD(CCFG_MODE_CONF_1_DELTA_IBIAS_INIT, 0) & FIELD(CCFG_MODE_CONF_1_DELTA_IBIAS_OFFSET, 0)
                           & FIELD(CCFG_MODE_CONF_1_XOSC_MAX_START, 0x10),
    AT(CCFG_O_MODE_CONF) = FIELD(CCFG_MODE_CONF_DCDC_RECHARGE, 0) & FIELD(CCFG_MODE_CONF_DCDC_ACTIVE, 0)
                         & FIELD(CCFG_MODE_CONF_SCLK_LF_OPTION, 2) & FIELD(CCFG_MODE_CONF_XOSC_FREQ, 2)
                         & FIELD(CCFG_MODE_CONF_VDDR_CAP, 0x3a),
    // the ROM's serial boot loader stays off, also by a pin
    AT(CCFG_O_BL_CONFIG) = FIELD(CCFG_BL_CONFIG_BOOTLOADER_ENABLE, 0),
    AT(CCFG_O_CCFG_TI_OPTIONS) = FIELD(CCFG_CCFG_TI_OPTIONS_TI_FA_ENABLE, 0),
    // the debug port open: without this it closes at the next start, and only a full erase opens the chip again
    AT(CCFG_O_CCFG_TAP_DAP_0) = FIELD(CCFG_CCFG_TAP_DAP_0_CPU_DAP_ENABLE, UNLOCK)
                              & FIELD(CCFG_CCFG_TAP_DAP_0_PWRPROF_TAP_ENABLE, UNLOCK)
                              & FIELD(CCFG_CCFG_TAP_DAP_0_TEST_TAP_ENABLE, 0),
    AT(CCFG_O_CCFG_TAP_DAP_1) = FIELD(CCFG_CCFG_TAP_DAP_1_PBIST2_TAP_ENABLE, 0)
                              & FIELD(CCFG_CCFG_TAP_DAP_1_PBIST1_TAP_ENABLE, 0)
                              & FIELD(CCFG_CCFG_TAP_DAP_1_AON_TAP_ENABLE, 0),
    AT(CCFG_O_IMAGE_VALID_CONF) = 0,        // the vector table's address: the ROM starts the program there
};
