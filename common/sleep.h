// SPDX-License-Identifier: Apache-2.0
// Sleep, for a device on a battery. On the STM32L4 so far.
//
// Both are called from the main loop, not from a command's handler or an interrupt, and neither knows what else the board
// has: turn off what draws current (LEDs, a sensor, a divider) first.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// Sleeps with the RAM and the pins kept, and goes on from there: after ms milliseconds, or at an edge of a pin that
// craft_pin_watch() watches. An edge that came since the last call ends it at once, so none is slept over. Returns the
// milliseconds it took; craft_ms() has gone on by them. UARTs hear nothing meanwhile, PWM stands still.
// While a computer has the USB port open for use, the device stays awake for that time instead and answers.
uint32_t craft_sleep(uint32_t ms);

// Sleeps with everything off but a clock. The RAM is lost: after ms milliseconds the program starts from its beginning,
// and craft_woke() is true. The reset pin ends it early; craft_woke() is false then. The pins float meanwhile. At most
// 24 days.
void __attribute__((noreturn)) craft_sleep_deep(uint32_t ms);

// Whether this start is the end of a craft_sleep_deep()
bool craft_woke(void);
