// SPDX-License-Identifier: Apache-2.0
// What the STM32WBA part of craftcore shares between its files and gives a program: the chip's registers by ST's names
// and the pins' functions.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "stm32wbaxx.h"

#define WBA_CORE_HZ  96000000u           // PLL1 from the chip's own 16 MHz oscillator: the buses and timers too
#define WBA_SPI_HZ   96000000u

// Pins are numbered 16 to a port: PA0 is 0, PB0 is 16 ...
#define WBA_PORT(pin)  ((GPIO_TypeDef *)(GPIOA_BASE + 0x400u * ((uint32_t)(pin) >> 4)))
#define PA(n) (n)
#define PB(n) (16 + (n))
#define PC(n) (32 + (n))
#define PH(n) (112 + (n))


// ---- pins.c: a pin's functions, and the way from a pin to a part, from pins_*.h

uint32_t wba_pin_function(int pin, int af);              // gives the pin to a part; 16 is the ADC. Returns what it was
void wba_pin_restore(int pin, uint32_t was);

struct route { uint8_t pin, af, part, line; };
int wba_route_uart(int pin, int part, int line);         // the alternate function, or -1
int wba_route_spi(int pin, int part, int line);
const struct route *wba_route_tim(int pin, int nth);     // the nth timer channel of the pin, or NULL
const struct route *wba_route_adc(int pin);

// ---- uart.c: the UARTs, for the line protocol and for hal.h

int  wba_uart_open(int tx, int rx, uint32_t baud, void (*in)(int part, uint8_t c));      // the UART's number, or -1
void craft_watchdog(void);              // feeds it, for what keeps the main loop waiting
void wba_uart_close(int part);
void wba_uart_out(int part, uint8_t c);
bool wba_uart_ready(int part);                           // there is room for a byte
