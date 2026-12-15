// SPDX-License-Identifier: Apache-2.0
// Between radio154.c and rail_glue.c
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct chip_revision { uint8_t minor, major; uint16_t part, family; };
bool rail_glue_crystal(uint32_t ctune);         // starts the 38.4 MHz crystal with its load capacitors at ctune
