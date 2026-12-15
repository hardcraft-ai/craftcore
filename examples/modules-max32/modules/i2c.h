// SPDX-License-Identifier: Apache-2.0
// The I2C bus as modules see it, whichever module gives it
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Writes nw bytes, then reads nr with a repeated start; either may be 0. False if the device did not answer.
bool i2c_transfer(uint8_t addr, const void *w, size_t nw, void *r, size_t nr);
