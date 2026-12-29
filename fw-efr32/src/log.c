// SPDX-License-Identifier: Apache-2.0
// The flash of the log of events (common/log.h).
//
// On an EFR32MG22 and EFR32MG24, the last two 8 kB pages of the flash, which the link script keeps from the program. The
// chip's flash controller (MSC) writes them a word at a time; the core waits when it reads the flash meanwhile. A program
// tried from RAM leaves them as they are: what the flash holds then may not be a program of this folder.
//
// On a SiMG301, the last two 4 kB pages of the flash that is for data, away from the program's regions, whose erases are
// counted (README.md). A program tried from RAM writes the same log.
//
// The Secure Engine writes that flash too, asked through its mailbox: some 10 ms an entry, some 30 ms to erase a page.
// It is read through the caches, which are told to forget what they hold of a place that was written.
#include "log.h"

#if CRAFT_LOG == CRAFT_LOG_FLASH
#include <string.h>

#include "efr32.h"

#ifdef CRAFT_SERIES3
#include "engine.h"

#define PAGE 4096u
#define PAGES 2u

#define ERASE_DATA 0xff620000u          // params: the address, how many pages
#define WRITE_DATA 0xff630000u          // params: the address, how many bytes

uint32_t craft_log_sectors(void) { return PAGES; }
#else
#define PAGE 8192u
#define PAGES 2u

extern uint32_t _svectors[];            // in RAM when the program is linked to run from there (CRAFT_RAM_RUN)
uint32_t craft_log_sectors(void) { return (uint32_t)_svectors >= 0x20000000u ? 0 : PAGES; }
#endif
const uint32_t craft_log_sector = PAGE;

// The count of starts that repeat: in the backup RAM (its last word but one, efr32.c has the last), since a SiMG301's reset pin
// clears the chip's RAM
#define WORD (BURAM->RET[30].REG)
uint32_t craft_log_word_get(void) { return WORD; }
void craft_log_word_set(uint32_t v) { WORD = v; }

#ifdef CRAFT_SERIES3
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

#else
static void wait(void) { while (MSC->STATUS & (MSC_STATUS_BUSY | MSC_STATUS_PENDING)) {} }

static void open_flash(uint32_t at) {
    CMU->CLKEN1_SET = CMU_CLKEN1_MSC | CMU_CLKEN1_ICACHE0;
    MSC->LOCK = MSC_LOCK_LOCKKEY_UNLOCK;
    MSC->WRITECTRL_SET = MSC_WRITECTRL_WREN;
    wait();
    MSC->ADDRB = CRAFT_LOG_AT + at;
}

// What was written is read through the cache, which forgets what it held
static bool close_flash(void) {
    wait();
    const bool ok = !(MSC->STATUS & (MSC_STATUS_LOCKED | MSC_STATUS_INVADDR | MSC_STATUS_ERASEABORTED));
    MSC->WRITECTRL_CLR = MSC_WRITECTRL_WREN;
    MSC->LOCK = MSC_LOCK_LOCKKEY_LOCK;
    ICACHE0->CMD = ICACHE_CMD_FLUSH;
    __DSB();
    __ISB();
    return ok;
}

bool craft_log_erase(uint32_t at) {
    open_flash(at);
    MSC->WRITECMD = MSC_WRITECMD_ERASEPAGE;
    return close_flash();
}

bool craft_log_write(uint32_t at, const void *entry) {
    uint32_t w[4], back[4];
    memcpy(w, entry, sizeof w);
    open_flash(at);
    for (int i = 0; i < 4; i++) {       // the address goes on by itself
        while (!(MSC->STATUS & MSC_STATUS_WDATAREADY)) {}
        MSC->WDATA = w[i];
    }
    while (!(MSC->STATUS & MSC_STATUS_WDATAREADY)) {}
    MSC->WRITECMD = MSC_WRITECMD_WRITEEND;
    return close_flash() && craft_log_read(at, back) && !memcmp(w, back, sizeof w);
}
#endif

bool craft_log_read(uint32_t at, void *entry) {
    const volatile uint32_t *s = (const volatile uint32_t *)(CRAFT_LOG_AT + at);
    uint32_t w[4];
    for (int i = 0; i < 4; i++) w[i] = s[i];
    memcpy(entry, w, sizeof w);
    return true;
}
#endif
