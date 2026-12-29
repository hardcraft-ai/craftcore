// SPDX-License-Identifier: Apache-2.0
// A fault's address over the restart it ends in, on a Cortex-M: the hard fault handler keeps where the program was in
// RAM that a restart does not clear (.noinit), then waits for the watchdog. The next start reads it for ++last.
//
// Included by one file of a platform, which calls craft_fault_read() at its start, before anything can fault, and
// craft_fault_say() when the watchdog started the chip. The address is the instruction that faulted, for
// `arm-none-eabi-addr2line -e hello.elf ADDRESS`; lr is what that register held then, often where the function was called from.
//
// A platform whose RAM another program uses before it (a bootloader) keeps the record elsewhere: it defines
// CRAFT_FAULT_KEPT_ELSEWHERE and has fault_save(pc, lr) and bool fault_load(&pc, &lr), which forgets what it gives.
// CRAFT_FAULT_HANDLER is the handler's name in its vector table, CRAFT_RAM_LOW and CRAFT_RAM_HIGH where a stack may be.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "craft.h"

#define CRAFT_FAULT_MAGIC 0xfa017ed5u

#ifndef CRAFT_FAULT_HANDLER
#define CRAFT_FAULT_HANDLER HardFault_Handler
#endif
#ifndef CRAFT_RAM_LOW
extern uint32_t _sdata, _estack;
#define CRAFT_RAM_LOW (&_sdata)
#define CRAFT_RAM_HIGH (&_estack)
#endif

static struct { bool was; uint32_t pc, lr; } fault_last;

#ifndef CRAFT_FAULT_KEPT_ELSEWHERE
static struct { uint32_t magic, pc, lr, check; } fault_kept __attribute__((section(".noinit")));

// What RAM holds after power on is anything: a record counts only with its check word
static uint32_t fault_check(void) { return ~(fault_kept.magic ^ fault_kept.pc ^ (fault_kept.lr << 1 | fault_kept.lr >> 31)); }

static inline void fault_save(uint32_t pc, uint32_t lr) {
    fault_kept.pc = pc;
    fault_kept.lr = lr;
    fault_kept.magic = CRAFT_FAULT_MAGIC;
    fault_kept.check = fault_check();
}
static inline bool fault_load(uint32_t *pc, uint32_t *lr) {
    bool was = fault_kept.magic == CRAFT_FAULT_MAGIC && fault_kept.check == fault_check();
    *pc = fault_kept.pc;
    *lr = fault_kept.lr;
    fault_kept.magic = 0;                                           // of this start alone
    return was;
}
#endif

__attribute__((used, noreturn)) static void craft_fault_keep(const uint32_t *frame) {
    // The core pushed r0-r3, r12, lr, pc and xpsr. A stack pointer outside the RAM has none, and reading there would
    // be a fault inside a fault
    bool there = frame >= CRAFT_RAM_LOW && frame + 8 <= CRAFT_RAM_HIGH;
    fault_save(there ? frame[6] : 0, there ? frame[5] : 0);
    __asm volatile("dsb");
    for (;;) {}                                                     // the watchdog restarts the chip
}

__attribute__((naked)) void CRAFT_FAULT_HANDLER(void) {
    __asm volatile(
        ".syntax unified\n"
        "movs r0, #4\n"
        "mov r1, lr\n"
        "tst r0, r1\n"                                              // which stack the frame is on
        "bne 1f\n"
        "mrs r0, msp\n"
        "b 2f\n"
        "1: mrs r0, psp\n"
        "2: bl craft_fault_keep\n");
}

static void craft_fault_read(void) {
    fault_last.was = fault_load(&fault_last.pc, &fault_last.lr);
}

static void fault_hex(uint32_t v) {
    char s[11] = "0x";
    for (int i = 0; i < 8; i++) s[2 + i] = "0123456789abcdef"[v >> (28 - 4 * i) & 15];
    s[10] = 0;
    craft_reply(s);
}

// Says the fault the last run ended in, or returns false when it did not end in one.
static bool craft_fault_say(void) {
    if (!fault_last.was) return false;
    craft_reply("the watchdog, after a fault at ");
    fault_hex(fault_last.pc);
    craft_reply(" (lr ");
    fault_hex(fault_last.lr);
    craft_reply(")");
    return true;
}
