// SPDX-License-Identifier: Apache-2.0
// The flash of the log of events (common/log.h) on a SiMG301: the last two 4 kB pages of the flash that is for data, away
// from the program's regions, whose erases are counted (README.md). A program tried from RAM writes the same log.
//
// The Secure Engine writes this flash too, asked through its mailbox: some 10 ms an entry, some 30 ms to erase a page.
// It is read through the caches, which are told to forget what they hold of a place that was written.
#include "log.h"

#if CRAFT_LOG == CRAFT_LOG_FLASH
#include <string.h>

#include "efr32.h"
#include "engine.h"

#define PAGE 4096u
#define PAGES 2u

#define ERASE_DATA 0xff620000u          // params: the address, how many pages
#define WRITE_DATA 0xff630000u          // params: the address, how many bytes

const uint32_t craft_log_sector = PAGE;
uint32_t craft_log_sectors(void) { return PAGES; }

// The count of starts that repeat: in the backup RAM (its last word but one, efr32.c has the last), since the reset pin
// clears the chip's RAM
#define WORD (BURAM->RET[30].REG)
uint32_t craft_log_word_get(void) { return WORD; }
void craft_log_word_set(uint32_t v) { WORD = v; }

static void forget(uint32_t at, uint32_t bytes) {
    CMU->CLKEN1_SET = CMU_CLKEN1_L2ICACHE0 | CMU_CLKEN1_ICACHE0;
    __DSB();
    L2ICACHE0->FLUSHADDRBOT = at;
    L2ICACHE0->FLUSHADDRTOP = at + bytes - 1;
    L2ICACHE0->FLUSHCMD = L2CACHE_FLUSHCMD_FLUSHRANGE;
    while (L2ICACHE0->STATUS & L2CACHE_STATUS_FLUSHRUNNING) {}
    L1ICACHE0->CMD = ICACHE_CMD_INVALIDATE;
    __DSB();
    __ISB();
}

bool craft_log_erase(uint32_t at) {
    const engine_t c = { .command = ERASE_DATA, .params = { CRAFT_LOG_AT + at, 1 }, .count = 2, .ms = 2000 };
    const bool ok = engine_do(&c);
    forget(CRAFT_LOG_AT + at, PAGE);
    return ok;
}

bool craft_log_write(uint32_t at, const void *entry) {
    uint32_t w[4], back[4];
    memcpy(w, entry, sizeof w);
    const engine_t c = { .command = WRITE_DATA, .params = { CRAFT_LOG_AT + at, sizeof w }, .count = 2, .in = w, .bytes = sizeof w, .ms = 2000 };
    const bool ok = engine_do(&c);
    forget(CRAFT_LOG_AT + at, sizeof w);
    return ok && craft_log_read(at, back) && !memcmp(w, back, sizeof w);
}

bool craft_log_read(uint32_t at, void *entry) {
    const volatile uint32_t *s = (const volatile uint32_t *)(CRAFT_LOG_AT + at);
    uint32_t w[4];
    for (int i = 0; i < 4; i++) w[i] = s[i];
    memcpy(entry, w, sizeof w);
    return true;
}
#endif
