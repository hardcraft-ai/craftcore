// SPDX-License-Identifier: Apache-2.0
// The STM32H5's Ethernet with a PHY on RMII, and lwIP on it (built with CRAFT_NET=ON).
#pragma once
#include <stdbool.h>
#include <stddef.h>

void eth_init(void);
void eth_poll(void);                    // from the main loop
void eth_status(char *buf, size_t n);   // one line, for ++net
void eth_phy(char *buf, size_t n);      // the PHY's registers, for ++net phy
bool eth_pin(int pin);                  // the pin belongs to the Ethernet
