// SPDX-License-Identifier: Apache-2.0
// The CMSIS-DAP commands (SWD only): one command in, one response out
#pragma once
#include <stdint.h>

#define DAP_PACKET_SIZE   64
#define DAP_PACKET_COUNT  4

void dap_init(void);
// Runs one command; returns the length of the response, or 0 for a command that has none
uint32_t dap_command(const uint8_t *req, uint8_t *res);
const char *dap_serial(void);
