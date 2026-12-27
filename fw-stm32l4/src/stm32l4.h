// SPDX-License-Identifier: Apache-2.0
// What the STM32L4 part of craftcore shares between its files and gives a program: the chip's registers by ST's names
// and the pins' functions.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "stm32l4xx.h"

#define L4_CORE_HZ  80000000u           // the buses and the parts' timers too

// Pins are numbered 16 to a port: PA0 is 0, PB0 is 16 ... PH0 is 112
#define L4_PORT(pin)  ((GPIO_TypeDef *)(GPIOA_BASE + 0x400u * ((uint32_t)(pin) >> 4)))
#define PA(n) (n)
#define PB(n) (16 + (n))
#define PC(n) (32 + (n))
#define PH(n) (112 + (n))

#define L4_VREFINT_CAL 0x1fff75aau      // the factory's reading of the reference at 3.0 V
#define L4_TS_CAL1     0x1fff75a8u      // and of the temperature sensor, at 30 and at 130 degrees
#define L4_TS_CAL2     0x1fff75cau

#define CRAFT_DFU_MAGIC 0xdf0d1f00u     // in craft_dfu_request: start the ROM's DFU bootloader at the next start
extern volatile uint32_t craft_dfu_request;

// ---- usb.c: the USB serial port, for the line protocol

void usb_init(void);
void usb_poll(void);
void usb_write(const void *data, uint32_t n);
int usb_read(uint8_t *buf, uint32_t max);
void usb_disconnect(void);
bool usb_host(void);                    // a computer has set the port up, and is there
bool usb_down(void);                    // the port goes and its part draws nothing, until usb_init(); false: it was down

// ---- stm32l4.c, for sleep.c

void l4_clock_init(void);
void l4_watchdog_init(void);
void l4_ms_add(uint32_t n);
void l4_deep_start(void);               // sleep.c: from Reset_Handler, before anything else
extern volatile uint32_t l4_edges;      // pins.c: counts the edges handled

// ---- pins.c: a pin's functions, and the way from a pin to a part, from pins_*.h

uint32_t l4_pin_function(int pin, int af);              // gives the pin to a part; 16 is the ADC. Returns what it was
void l4_pin_restore(int pin, uint32_t was);

struct route { uint8_t pin, af, part, line; };
int l4_route_uart(int pin, int part, int line);         // the alternate function, or -1
int l4_route_spi(int pin, int part, int line);
const struct route *l4_route_tim(int pin, int nth);     // the nth timer channel of the pin, or NULL
const struct route *l4_route_adc(int pin);

// ---- periph.c: what the chip measures of itself

int l4_supply(void);                    // millivolts
int l4_temperature(void);               // tenths of a degree Celsius
