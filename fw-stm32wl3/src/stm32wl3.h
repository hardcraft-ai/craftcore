// SPDX-License-Identifier: Apache-2.0
// What the STM32WL3 part of craftcore shares between its files and gives a program: the chip's registers by ST's names
// and the pins' functions.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "stm32wl3xx.h"

#define WL3_CORE_HZ  64000000u          // the core, the buses and the timers
#define WL3_ROOT_DIV_HZ 16000000u       // the fixed clock the UARTs count their baud rate from

// Pins are numbered 16 to a port: PA0 is 0, PB0 is 16. The ports are 1 MB apart.
#define WL3_PORT(pin)  ((GPIO_TypeDef *)(GPIOA_BASE + 0x100000u * ((uint32_t)(pin) >> 4)))
#define PA(n) (n)
#define PB(n) (16 + (n))

#define WL3_UID 0x10001ef0u             // the 64-bit unique number

// ---- pins.c: a pin's functions, and the way from a pin to a part, from pins_*.h

uint32_t wl3_pin_function(int pin, int af);             // gives the pin to a part; 16 is analog. Returns what it was
void wl3_pin_restore(int pin, uint32_t was);

struct route { uint8_t pin, af, part, line; };
int wl3_route_uart(int pin, int part, int line);        // the alternate function, or -1
int wl3_route_spi(int pin, int part, int line);
const struct route *wl3_route_tim(int pin, int nth);    // the nth timer channel of the pin, or NULL

// ---- uart.c: the UART, for the line protocol and for hal.h

int  wl3_uart_open(int tx, int rx, uint32_t baud, void (*in)(int part, uint8_t c));     // the UART's number, or -1
void wl3_uart_close(int part);
void wl3_uart_out(int part, uint8_t c);
bool wl3_uart_ready(int part);                          // there is room for a byte

// ---- periph.c: the ADC by its input: 0..3 VINM0..3, 4..7 VINP0..3 (all on the 3.6 V range), 12 VBAT, 13 the
// temperature sensor (1.2 V). 16 bits, 65536 is the top of the range; 0 when no result came.
uint32_t wl3_adc(int input);
int wl3_temperature(void);                              // the chip's, in tenths of a degree

// ---- radio.c: the sub-GHz radio behind ++radio; received packets go out from craft_poll()
void wl3_radio_command(const char *args);
void wl3_radio_poll(void);
