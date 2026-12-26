// SPDX-License-Identifier: Apache-2.0
// The flash of the log of events (common/log.h): the last two 2 kB pages, which the link script keeps from the program.
//
// The flash is written through its controller's registers, 16 bytes at a time, which is one entry. The command runs
// from RAM with the interrupts off, since nothing can be fetched from the flash meanwhile. This flash has no ECC that a
// program sees: an entry cut short by the power reads as something, and its checksum does not agree.
#include "log.h"

#if CRAFT_LOG == CRAFT_LOG_FLASH
#include <string.h>

#include "stm32wl3.h"

#define PAGE 2048u
#define PAGES 2u
#define AT (FLASH_BASE + CRAFT_LOG_AT)

#define ERASE 0x11u             // the page of ADDRESS
#define WRITE4 0xccu            // DATA0 to DATA3
#define DONE FLASH_IRQRAW_CMDDONE_RIS
#define ERRORS (FLASH_IRQRAW_CMDERR_RIS | FLASH_IRQRAW_ILLCMD_RIS)

const uint32_t craft_log_sector = PAGE;
// A program tried from RAM leaves the flash as it is
uint32_t craft_log_sectors(void) { return SCB->VTOR >= SRAM_BASE ? 0 : PAGES; }

// Nothing of the flash in here: no calls, no constants from it
__attribute__((section(".ramfunc"), noinline, long_call)) static uint32_t run(uint32_t command, uint32_t word) {
    const uint32_t irq = __get_PRIMASK();
    __disable_irq();
    FLASH->IRQRAW = 0x1f;                                           // written as 1 to clear
    FLASH->ADDRESS = word;
    FLASH->COMMAND = command;
    uint32_t r;
    do r = FLASH->IRQRAW; while (!(r & (DONE | ERRORS)));
    FLASH->IRQRAW = 0x1f;
    __set_PRIMASK(irq);
    return r;
}

bool craft_log_erase(uint32_t at) { return !(run(ERASE, (CRAFT_LOG_AT + at) / 4) & ERRORS); }

bool craft_log_write(uint32_t at, const void *entry) {
    uint32_t w[4], back[4];
    memcpy(w, entry, sizeof w);
    FLASH->DATA0 = w[0];
    FLASH->DATA1 = w[1];
    FLASH->DATA2 = w[2];
    FLASH->DATA3 = w[3];
    if (run(WRITE4, (CRAFT_LOG_AT + at) / 4) & ERRORS) return false;
    return craft_log_read(at, back) && !memcmp(w, back, sizeof w);
}

bool craft_log_read(uint32_t at, void *entry) {
    const volatile uint32_t *s = (const volatile uint32_t *)(AT + at);
    uint32_t w[4];
    for (int i = 0; i < 4; i++) w[i] = s[i];
    memcpy(entry, w, sizeof w);
    return true;
}
#endif
