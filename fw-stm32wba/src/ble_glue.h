// SPDX-License-Identifier: Apache-2.0
// ST's Bluetooth LE stack on the STM32WBA (ble_glue.c), for ble.c
#pragma once
#include <stdbool.h>
#include <stdint.h>

uint8_t ble_glue_start(void);           // the radio's clocks and the stack; 0 when it started
void ble_glue_poll(bool connected);     // its background work, timers, the PKA; the bonds kept while unconnected
bool ble_glue_event(uint8_t **event);   // the next event of the stack: its code, its length, its parameters
void ble_glue_event_done(void);
void ble_glue_host_due(void);           // the stack has work: from its link layer, which may be in an interrupt
const uint8_t *ble_glue_root_keys(void);   // the identity root key, then the encryption one: 16 bytes each, in flash
