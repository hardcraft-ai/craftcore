// SPDX-License-Identifier: Apache-2.0
// What the MAX32657 part of craftcore shares between its files and gives a program: the chip's registers by their
// secure addresses (MXC_GPIO0, MXC_GCR …), and the flash read with its error correction in mind.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __clang__             // the chip's header names CMSIS's file for GCC, after CMSIS has taken its own for clang
#define __CMSIS_GCC_H
#define __CMSIS_GCC_M_H
#endif
#include <max32657.h>
#include <flc_regs.h>
#include <gcr_regs.h>
#include <gpio_regs.h>
#include <icc_regs.h>
#include <spi_regs.h>
#include <tmr_regs.h>
#include <trng_regs.h>
#include <uart_regs.h>
#include <wdt_regs.h>

#define MAX32_FLASH       0x11000000u
#define MAX32_FLASH_SIZE  0x00100000u
#define MAX32_FLASH_PAGE  0x00002000u

// Reads the flash as it was written. The flash keeps error correction bits beside each 16 bytes, written with them:
// an erased 16 has none that fit, and reads as ones but for one bit (0xFD in its last byte). Here it reads as 0xFF.
// Returns how many of the 16-byte units the range touches are blank, so that a program can find where its data ends;
// -1 for a range outside the flash, or data damaged beyond correction. A unit is written once between erases.
int max32_flash_read(uint32_t addr, void *to, size_t n);
