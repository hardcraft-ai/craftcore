// SPDX-License-Identifier: Apache-2.0
// The hardware as drivers see it, the same on every chip craftcore runs on: pins and their edges, timers, I2C, SPI, a
// UART, analog voltages and PWM. A driver written to this runs on all of them, compiled in or as a module (mod.h).
//
// Pins, timers, I2C and SPI work on every chip and any pins. A UART, analog inputs and PWM need a part of the chip, and
// often certain pins: what is not there says so. Which pins do what on each chip: fw-*/NOTES.md.
//
// A platform gives small functions (src/hal.c and src/periph.c of each fw-*); the rest is here (hal.c).
//
// Who takes a pin has it alone, until he gives it back. What a module took comes back by itself when it is taken out.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// ---- pins

#ifndef CRAFT_PINS
#define CRAFT_PINS 64               // a chip with more says so in its build, 128 at most
#endif
enum { CRAFT_PIN_IN, CRAFT_PIN_UP, CRAFT_PIN_DOWN, CRAFT_PIN_OUT };     // an input, with a pull-up, a pull-down; an output

// The number of a pin by the chip's own name for it: "P0.13", "PA5", "DIO7", "GP4". -1 for none of that name, and for
// those craftcore uses itself (its serial port, USB, the LED, the debug port).
int craft_pin(const char *name);
bool craft_pin_take(int pin);               // false if somebody has it, or pin is -1
void craft_pin_give(int pin);               // and it is an input again
void craft_pin_mode(int pin, int mode);
void craft_pin_write(int pin, bool high);   // before the mode, for an output that starts high
bool craft_pin_read(int pin);

enum { CRAFT_RISING = 1, CRAFT_FALLING = 2 };
// Calls fn at each edge, in the interrupt: it does little, and uses none of craft.h but craft_ms(). edges 0 ends it.
// False where the chip has no interrupt left for that pin (an STM32 has one for PA3 and PB3 together). A watched pin is an
// input: an nRF does not drive one while it watches it.
bool craft_pin_watch(int pin, int edges, void (*fn)(void *arg), void *arg);

void craft_wait_us(uint32_t us);            // at least that long

// ---- I2C, as the controller. Drivers that name the same two pins share the bus.

int craft_i2c_open(int sda, int scl, uint32_t hz);      // the bus, or -1. The pins' pull-ups are on; wires of some
                                                        // length want resistors of their own (4.7 kΩ)
void craft_i2c_close(int bus);
// Writes nw bytes, then reads nr with a repeated start; either may be 0. False if the device did not answer.
bool craft_i2c(int bus, uint8_t addr, const void *w, size_t nw, void *r, size_t nr);

// ---- SPI, as the controller. One device each; those that name the same clock and data pins share them.

int craft_spi_open(int sck, int mosi, int miso, int cs, int mode, uint32_t hz);     // mosi or miso -1: not there
void craft_spi_close(int dev);
// Sends and receives n bytes, most significant bit first, with cs low; tx NULL sends zeros, rx NULL forgets
void craft_spi(int dev, const void *tx, void *rx, size_t n);

// ---- time

uint32_t craft_us(void);                    // microseconds, all 32 bits used: compare by subtraction
// Calls fn after us microseconds (50 or more), again and again if every, in the interrupt. A number for stop, or -1.
// For steady work, not for exact pulses: another interrupt may hold it up.
int craft_timer(uint32_t us, bool every, void (*fn)(void *arg), void *arg);
void craft_timer_stop(int timer);

// ---- a UART: 8 data bits, no parity, one stop bit. What comes in waits for craft_uart_read(), up to 127 bytes.

int craft_uart_open(int tx, int rx, uint32_t baud);     // -1: no UART left, or not on these pins; either may be -1
void craft_uart_close(int uart);
void craft_uart_write(int uart, const void *data, size_t n);    // returns when the last byte is on its way
size_t craft_uart_read(int uart, void *to, size_t max);         // how many there were, 0 to max; does not wait

// ---- analog, on a pin the caller has

int craft_adc(int pin);                     // millivolts, or -1: the pin has no analog input
// PWM, duty 0 (low) to 65535 (high). False: not on this pin, or none left. Pins that share a timer share its frequency: the
// latest asked counts for all. craft_pin_give(), or hz 0, ends it.
bool craft_pwm(int pin, uint32_t hz, uint32_t duty);

// ---- what the board has of its own, with nothing wired to it. Not every chip and board has each: the answer says so.

bool craft_temperature(int *tenths);        // the chip's, in tenths of a degree Celsius: some degrees above the room's
int craft_supply(void);                     // the supply the chip measures, in millivolts, or -1
int craft_button(void);                     // the board's button (CRAFT_BUTTON in the build): 1 while pressed, 0, or -1: none

// ---- between hal.c, the module loader and the platforms

extern uint8_t craft_hal_owner;             // on whose behalf things are taken now: 0 the program, n module slot n - 1
void craft_hal_release(uint8_t owner);      // gives back all it has
// What a platform gives, besides craft_pin(), _mode(), _write() and _read():
bool craft_hal_edges(int pin, int edges);   // the pin's interrupt; its handler calls craft_hal_edge(pin)
void craft_hal_edge(int pin);
void craft_hal_alarm(uint32_t us);          // once, 2 to 50000 us from now; its interrupt calls craft_hal_alarmed()
void craft_hal_alarmed(void);
// Those below only where the chip has the part; hal.c has others that say no
int craft_hal_adc(int pin);
bool craft_hal_pwm(int pin, uint32_t hz, uint32_t duty);        // hz 0: ends it
int craft_hal_uart_open(int tx, int rx, uint32_t baud);         // 0 to CRAFT_UARTS - 1, or -1
void craft_hal_uart_close(int uart);
void craft_hal_uart_out(int uart, uint8_t c);
void craft_hal_uart_in(int uart, uint8_t c);                    // from the interrupt
// SPI by the chip's own part: a port for these pins, or -1, and then hal.c turns the pins itself. The select pin is hal.c's.
int craft_hal_spi_open(int sck, int mosi, int miso);
void craft_hal_spi_close(int port);
void craft_hal_spi_set(int port, int mode, uint32_t hz);         // before the device is selected
void craft_hal_spi(int port, const uint8_t *tx, uint8_t *rx, size_t n);
