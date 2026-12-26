// SPDX-License-Identifier: Apache-2.0
// A command to the Secure Engine of a Series 3 chip (SiMG301) through its mailbox: the calibration data of the radio
// comes from it, and it alone writes the flash.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t command;
    uint32_t params[2];
    unsigned count;             // of params
    const void *in;             // words in RAM the engine reads, or NULL
    void *out;                  // words in RAM it writes, or NULL
    uint32_t bytes;             // of in or out
    uint32_t ms;                // how long to wait for the answer
} engine_t;

bool engine_do(const engine_t *c);      // from the main loop; feeds the watchdog while it waits
