// SPDX-License-Identifier: Apache-2.0
// The flash of the log of events (common/log.h): two sectors that an update leaves alone, 510 entries. In the settings
// area after the modules, on a board with more than 2 MB after its 256 kB of modules.
//
// The word that counts repeated starts is in a scratch register of the watchdog: the bootloader uses the RAM. A test
// build's bootloader has [3] for itself, and its counts are then only of the log.
#include "log.h"

#if CRAFT_LOG == CRAFT_LOG_FLASH
#include <string.h>

#include "hardware/flash.h"
#include "hardware/structs/watchdog.h"
#include "layout.h"
#include "pico/flash.h"

#if PICO_FLASH_SIZE_BYTES > 2 * 1024 * 1024
#define AT 0x240000u
#else
#define AT (SETTINGS + LOG_AT_IN_SETTINGS)
#endif

const uint32_t craft_log_sector = FLASH_SECTOR_SIZE;
uint32_t craft_log_sectors(void) { return 2; }

typedef struct { uint32_t at; const uint8_t *page; } job_t;
static void job(void *param) {
    const job_t *j = param;
    if (j->page) flash_range_program(j->at, j->page, FLASH_PAGE_SIZE);
    else flash_range_erase(j->at, FLASH_SECTOR_SIZE);
}

bool craft_log_erase(uint32_t at) {
    job_t j = { AT + at, NULL };
    return flash_safe_execute(job, &j, 1000) == PICO_OK;
}

bool craft_log_write(uint32_t at, const void *entry) {
    static uint8_t page[FLASH_PAGE_SIZE];                           // ones leave what is there as it is
    memset(page, 0xff, sizeof page);
    memcpy(page + at % FLASH_PAGE_SIZE, entry, 16);
    job_t j = { AT + at - at % FLASH_PAGE_SIZE, page };
    uint8_t back[16];
    return flash_safe_execute(job, &j, 1000) == PICO_OK && craft_log_read(at, back) && !memcmp(back, entry, sizeof back);
}

bool craft_log_read(uint32_t at, void *entry) {
    memcpy(entry, (const uint8_t *)(XIP_BASE + AT + at), 16);
    return true;
}

#if CRAFT_BOOT_TEST
uint32_t craft_log_word_get(void) { return 0; }
void craft_log_word_set(uint32_t v) { (void)v; }
#else
uint32_t craft_log_word_get(void) { return watchdog_hw->scratch[3]; }
void craft_log_word_set(uint32_t v) { watchdog_hw->scratch[3] = v; }
#endif
#endif
