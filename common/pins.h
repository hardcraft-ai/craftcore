// SPDX-License-Identifier: Apache-2.0
// Pins by number, the same on every platform that has them: what a driver module needs to work on any board.
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { CRAFT_PIN_IN, CRAFT_PIN_UP, CRAFT_PIN_DOWN, CRAFT_PIN_OUT };
int craft_pin(const char *name);            // the number of a pin by the chip's name for it ("P0.13"), -1 for none
                                            // and for one that craftcore itself uses
void craft_pin_mode(int pin, int mode);
void craft_pin_write(int pin, bool high);
bool craft_pin_read(int pin);
void craft_wait_us(uint32_t us);            // at least that long
