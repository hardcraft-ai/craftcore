// SPDX-License-Identifier: Apache-2.0
// The nRF5340's IEEE 802.15.4 radio on its network core (radio154.c)
#pragma once
#include <stdbool.h>

void radio154_init(void);               // opens the shared block and lets the network core run
void radio154_poll(void);               // hands received frames on to the link that listens
void radio154_command(const char *args);   // ++radio
bool radio154_temp(int *quarters);      // the chip's temperature, which the network core reads
