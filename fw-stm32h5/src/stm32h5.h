// SPDX-License-Identifier: Apache-2.0
// What the STM32H5 part of craftcore shares between its files and gives a program: the chip's registers by ST's names
// and the pins' functions.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "stm32h5xx.h"

#define H5_CORE_HZ  250000000u          // the buses and the parts' timers too
#define H5_SPI_HZ   100000000u

// Pins are numbered 16 to a port: PA0 is 0, PB0 is 16 ...
#define H5_PORT(pin)  ((GPIO_TypeDef *)(GPIOA_BASE + 0x400u * ((uint32_t)(pin) >> 4)))
#define PA(n) (n)
#define PB(n) (16 + (n))
#define PC(n) (32 + (n))
#define PD(n) (48 + (n))
#define PE(n) (64 + (n))
#define PF(n) (80 + (n))
#define PG(n) (96 + (n))
#define PH(n) (112 + (n))

extern uint16_t h5_vrefint_cal;         // the factory's reading of the reference at 3.3 V

// ---- pins.c: a pin's functions, and the way from a pin to a part, from pins_*.h

uint32_t h5_pin_function(int pin, int af);              // gives the pin to a part; 16 is the ADC. Returns what it was
void h5_pin_restore(int pin, uint32_t was);

struct route { uint8_t pin, af, part, line; };
int h5_route_uart(int pin, int part, int line);         // the alternate function, or -1
int h5_route_spi(int pin, int part, int line);
const struct route *h5_route_tim(int pin, int nth);     // the nth timer channel of the pin, or NULL
const struct route *h5_route_adc(int pin);

// ---- uart.c: the UARTs, for the line protocol and for hal.h

int  h5_uart_open(int tx, int rx, uint32_t baud, void (*in)(int part, uint8_t c));      // the UART's number, or -1
void h5_uart_close(int part);
void h5_uart_out(int part, uint8_t c);
bool h5_uart_ready(int part);                           // there is room for a byte
