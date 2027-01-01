// SPDX-License-Identifier: Apache-2.0
// As much of the Pico SDK as fw-pico/src/fw.c uses, on a flash in memory: for tests/fw_pico.c
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
extern uint8_t board_flash[0x200000];
extern unsigned board_erased;           // sectors since the last reply
#define XIP_BASE ((uintptr_t)board_flash)
#define FLASH_PAGE_SIZE 256u
#define PICO_OK 0
typedef uint64_t absolute_time_t;
static inline absolute_time_t get_absolute_time(void) { return 0; }
static inline uint32_t to_ms_since_boot(absolute_time_t t) { return (uint32_t)t; }
static inline void watchdog_update(void) {}
void flash_range_erase(uint32_t at, size_t n);
void flash_range_program(uint32_t at, const uint8_t *data, size_t n);
static inline int flash_safe_execute(void (*f)(void *), void *p, uint32_t ms) { (void)ms; f(p); return PICO_OK; }
