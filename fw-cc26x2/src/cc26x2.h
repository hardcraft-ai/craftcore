// SPDX-License-Identifier: Apache-2.0
// What the CC26x2 part of craftcore shares between its files, and a program may use: TI's register names (HWREG() on
// a base and an offset) and Arm's core functions (NVIC, SysTick, SCB).
#pragma once
#include <stdint.h>

#include <inc/hw_types.h>
#include <inc/hw_memmap.h>
#include <inc/hw_ints.h>
#include <inc/hw_aon_batmon.h>
#include <inc/hw_aon_pmctl.h>
#include <inc/hw_fcfg1.h>
#include <inc/hw_gpio.h>
#include <inc/hw_ioc.h>
#include <inc/hw_prcm.h>
#include <inc/hw_uart.h>
#include <inc/hw_wdt.h>

typedef enum {
    NonMaskableInt_IRQn = -14, HardFault_IRQn = -13, MemoryManagement_IRQn = -12, BusFault_IRQn = -11,
    UsageFault_IRQn = -10, SVCall_IRQn = -5, DebugMonitor_IRQn = -4, PendSV_IRQn = -2, SysTick_IRQn = -1,
    GPIO_IRQn = INT_AON_GPIO_EDGE - 16,
    UART0_IRQn = INT_UART0_COMB - 16,
    IRQ_LAST = NUM_INTERRUPTS - 17
} IRQn_Type;
#define __CM4_REV               0x0001
#define __MPU_PRESENT           1
#define __FPU_PRESENT           1
#define __NVIC_PRIO_BITS        3
#define __Vendor_SysTickConfig  0
#include <core_cm4.h>

// A pin's configuration register; a pin is DIO0..DIO30
#define IOCFG(pin)  HWREG(IOC_BASE + IOC_O_IOCFG0 + 4u * (uint32_t)(pin))

void craft_watchdog(void);  // feeds the watchdog: craft_poll() does it, and a wait longer than a second should
