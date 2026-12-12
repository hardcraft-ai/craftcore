// SPDX-License-Identifier: Apache-2.0
// Bluetooth LE on an nRF52840 (ble.c): the line service through Nordic's SoftDevice
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool ble_init(void);            // enables the SoftDevice and starts advertising; false if it could not
void ble_poll(void);            // the SoftDevice's events and the lines received, from the main loop
bool ble_enabled(void);
void ble_started(void);         // the program runs: the next start may try Bluetooth again
uint32_t ble_ram_needed(void);  // when ble_init() failed for want of RAM: where the program's RAM must start
void ble_status(char *out, size_t n);   // one line for ++ble
void ble_forget(void);          // forgets every paired peer: each pairs again
