// SPDX-License-Identifier: Apache-2.0
// What the EFR32 part of craftcore shares between its files: the chip's own header, named by the build
#pragma once
#include <stdint.h>

#include CRAFT_CHIP_HEADER

#if defined(_SILICON_LABS_32B_SERIES_3)
#define CRAFT_SERIES3          1
#endif

// The UART of the line protocol: EUART0 on an EFR32MG22, EUSART0 (the same registers) on the others, which have a second
// for common/hal.h
#ifdef EUSART1
#define CRAFT_EUSART           1
#define CRAFT_UART             EUSART0
#define CRAFT_UART_ROUTE       GPIO->EUSARTROUTE[0]
#define CRAFT_UART_TXPEN       GPIO_EUSART_ROUTEEN_TXPEN
#define CRAFT_UART_IRQn        EUSART0_RX_IRQn
#define CRAFT_UART_IRQHandler  EUSART0_RX_IRQHandler
#else
#define CRAFT_UART             EUART0
#define CRAFT_UART_ROUTE       GPIO->EUARTROUTE[0]
#define CRAFT_UART_TXPEN       GPIO_EUART_ROUTEEN_TXPEN
#define CRAFT_UART_IRQn        EUART0_RX_IRQn
#define CRAFT_UART_IRQHandler  EUART0_RX_IRQHandler
#endif

void craft_watchdog(void);      // feeds it, for what keeps the main loop waiting
