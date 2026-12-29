// SPDX-License-Identifier: Apache-2.0
// The flash where modules are kept (common/store.h): in the settings area, which an update leaves alone, below the log
// of events, the Wi-Fi settings and the Bluetooth bonds; on a board with more than 2 MB, the 256 kB after the first 2 MB.
#include "store.h"

#include <string.h>

#include "hardware/flash.h"
#include "layout.h"
#include "pico/flash.h"

#if PICO_FLASH_SIZE_BYTES > 2 * 1024 * 1024
#define AT   0x200000u
#define SIZE 0x40000u
#else
#define AT   SETTINGS
#define SIZE LOG_AT_IN_SETTINGS     // 44 kB: the log of events follows (layout.h)
#endif

const uint8_t *const craft_flash = (const uint8_t *)(XIP_BASE + AT);
const uint32_t craft_flash_size = SIZE, craft_flash_sector = FLASH_SECTOR_SIZE;

typedef struct { uint32_t at; const uint8_t *page; } job_t;

static void job(void *param) {
    const job_t *j = param;
    if (j->page) flash_range_program(AT + j->at, j->page, CRAFT_STORE_PAGE);
    else flash_range_erase(AT + j->at, FLASH_SECTOR_SIZE);
}

bool craft_flash_erase(uint32_t at) {
    job_t j = { at, NULL };
    return flash_safe_execute(job, &j, 1000) == PICO_OK;
}

bool craft_flash_write(uint32_t at, const uint8_t *page) {
    job_t j = { at, page };
    return flash_safe_execute(job, &j, 1000) == PICO_OK && !memcmp(craft_flash + at, page, CRAFT_STORE_PAGE);
}
