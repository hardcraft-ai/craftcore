// SPDX-License-Identifier: Apache-2.0
// What the STM32G0 part of craftcore shares between its files and gives a program: the chip's registers by ST's names
// and the pins' functions.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "stm32g0xx.h"

#define G0_CORE_HZ  64000000u           // the buses and the parts' timers too

// Pins are numbered 16 to a port: PA0 is 0, PB0 is 16 ...
#define G0_PORT(pin)  ((GPIO_TypeDef *)(GPIOA_BASE + 0x400u * ((uint32_t)(pin) >> 4)))
#define PA(n) (n)
#define PB(n) (16 + (n))
#define PC(n) (32 + (n))
#define PD(n) (48 + (n))
#define PE(n) (64 + (n))
#define PF(n) (80 + (n))

#define VREFINT_CAL 0x1fff75aau          // the factory's reading of the reference at 3.0 V

// ---- pins.c: a pin's functions, and the way from a pin to a part, from pins_*.h

uint32_t g0_pin_function(int pin, int af);              // gives the pin to a part; 16 is the ADC. Returns what it was
void g0_pin_restore(int pin, uint32_t was);

struct route { uint8_t pin, af, part, line; };
int g0_route_uart(int pin, int part, int line);         // the alternate function, or -1
int g0_route_spi(int pin, int part, int line);
const struct route *g0_route_tim(int pin, int nth);     // the nth timer channel of the pin, or NULL
const struct route *g0_route_adc(int pin);

// ---- uart.c: the UARTs, for the line protocol and for hal.h

int  g0_uart_open(int tx, int rx, uint32_t baud, void (*in)(int part, uint8_t c));      // the UART's number, or -1
void g0_uart_close(int part);
void g0_uart_out(int part, uint8_t c);
bool g0_uart_ready(int part);                           // there is room for a byte
