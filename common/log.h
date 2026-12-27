// SPDX-License-Identifier: Apache-2.0
// What happened to a device, kept over its restarts: each start with its cause, a fault with its address, a new
// version, and events of the device's own (a network lost, a setting changed). Events, not lines of text: an entry is
// 16 bytes, numbered from the first. ++log lists them.
//
// CRAFT_LOG in the build says where a platform keeps it:
//   CRAFT_LOG_FLASH   in two or more sectors of flash used in turn: over a power cut and an update
//   CRAFT_LOG_RAM     the newest CRAFT_LOG_ENTRIES in RAM that a start does not clear: over a restart, not a power cut.
//                     Only for a chip whose RAM has been seen to keep over every kind of restart: some clear it
//   0 (the default)   no log, no code and no memory for one: ++log says so
//
// Everything here is for the main loop, not for interrupts: writing waits for the flash.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CRAFT_LOG_RAM   1
#define CRAFT_LOG_FLASH 2
#ifndef CRAFT_LOG
#define CRAFT_LOG 0
#endif

typedef enum {
    CRAFT_START_POWER = 1,      // the numbers are in the flash of devices: add to the end only
    CRAFT_START_PIN,
    CRAFT_START_ASKED,          // ++rst, an update, a debugger
    CRAFT_START_WATCHDOG,
    CRAFT_START_FAULT,          // a: the address, b: lr
    CRAFT_START_OTHER,          // a: the chip's own flags
    CRAFT_LOG_AGAIN = 16,       // a: how many times more the start before it came
    CRAFT_LOG_VERSION,          // a: the program's version, major << 16 | minor << 8 | patch
    CRAFT_LOG_CLEARED,
    CRAFT_LOG_OWN = 128,        // from here on the device's own, up to 254: craft_log_names()
} craft_log_type_t;

#if CRAFT_LOG
// An event of the device's own: CRAFT_LOG_OWN + its place in the names, and up to two numbers
void craft_log(int type, uint32_t a, uint32_t b);
// The names of the device's own events, in the order of their numbers, NULL after the last. An old entry is read with
// the names of the program that lists it: add to the end only.
void craft_log_names(const char *const *names);

// ---- for the platform
// Once at its start. power_on: the RAM holds nothing of ours, so it is not read (a chip with parity or ECC may fault)
void craft_log_start(craft_log_type_t cause, uint32_t a, uint32_t b, bool power_on);
void craft_log_wake(void);                                          // instead, at the end of a deep sleep: no entry
void craft_log_poll(void);                                          // from craft_poll()
void craft_log_command(const char *args, bool trusted);             // ++log

// One word the platform keeps over a restart, for counting starts that repeat. log.c has it in .noinit, unless
// CRAFT_LOG_WORD_ELSEWHERE is defined
extern uint32_t craft_log_word_get(void);
extern void craft_log_word_set(uint32_t v);

#if CRAFT_LOG == CRAFT_LOG_FLASH
// The flash: sectors of equal size, offsets from the first. A write is one entry, 16 bytes into erased flash
extern const uint32_t craft_log_sector;
uint32_t craft_log_sectors(void);                                   // 2 or more; 0: no log now (a program run from RAM)
bool craft_log_erase(uint32_t at);
bool craft_log_write(uint32_t at, const void *entry);
bool craft_log_read(uint32_t at, void *entry);                      // false: it cannot be read (ECC, a write cut short)
#endif
#endif
