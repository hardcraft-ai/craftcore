// SPDX-License-Identifier: Apache-2.0
// What lwIP asks of the compiler and the program: craftcore runs it from the main loop, with no operating system.
#pragma once
#include <stdint.h>

uint32_t craft_random(void);            // the platform's, from the chip's random number generator
#define LWIP_RAND() craft_random()

// An assertion that fails is a fault: ++last tells where after the watchdog has restarted the chip (fault.h)
#define LWIP_PLATFORM_ASSERT(x) __builtin_trap()
#define LWIP_PLATFORM_DIAG(x)
