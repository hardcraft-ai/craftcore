// SPDX-License-Identifier: Apache-2.0
// The hardware as drivers see it, the same on every chip craftcore runs on: pins, their edges, I2C and SPI. A driver
// written to this runs on all of them, compiled in or as a module (mod.h).
//
// A platform gives the pins (src/hal.c of each fw-*); I2C and SPI are made of pins here (hal.c), on any of them.
//
// Who takes a pin has it alone, until he gives it back. What a module took comes back by itself when it is taken out.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// ---- pins

#define CRAFT_PINS 64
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

// ---- between hal.c, the module loader and the platforms

extern uint8_t craft_hal_owner;             // on whose behalf things are taken now: 0 the program, n module slot n - 1
void craft_hal_release(uint8_t owner);      // gives back all it has
// What a platform gives, besides craft_pin(), _mode(), _write() and _read():
bool craft_hal_edges(int pin, int edges);   // the pin's interrupt; its handler calls craft_hal_edge(pin)
void craft_hal_edge(int pin);
