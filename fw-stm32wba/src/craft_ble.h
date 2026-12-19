// SPDX-License-Identifier: Apache-2.0
// Bluetooth LE on the STM32WBA (ble.c): the line service through ST's host stack
#pragma once
#include <stdbool.h>
#include <stddef.h>

bool ble_init(void);            // starts the stack and advertising; false if it could not (++ble says why)
void ble_poll(void);            // the stack's work and events and the lines received, from craft_poll()
void ble_status(char *out, size_t n);   // one line for ++ble
void ble_forget(void);          // forgets every paired peer: each pairs again
