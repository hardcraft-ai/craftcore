// SPDX-License-Identifier: Apache-2.0
// The flash of the log of events (common/log.h): two 8 kB pages before the flash's last one, which is Bluetooth's
// (ble_glue.c). The link script keeps all three from the program.
//
// The flash is written 16 bytes at a time, which is one entry, with its ECC: a power cut in the middle leaves 16 bytes
// whose ECC does not agree. Reading them raises the NMI, which here means "not an entry". The core waits while its
// flash erases, once in 511 entries, or writes.
#include "log.h"

#if CRAFT_LOG == CRAFT_LOG_FLASH
#include <string.h>

#include "stm32wba.h"

#define PAGE 8192u
#define PAGES 2u
#define AT (0x08000000u + CRAFT_LOG_AT)

const uint32_t craft_log_sector = PAGE;
// A program tried from RAM leaves the flash as it is
uint32_t craft_log_sectors(void) { return SCB->VTOR >= 0x20000000u ? 0 : PAGES; }

#define ERRORS (FLASH_NSSR_OPERR | FLASH_NSSR_PROGERR | FLASH_NSSR_WRPERR | FLASH_NSSR_PGAERR | FLASH_NSSR_SIZERR | \
                FLASH_NSSR_PGSERR | FLASH_NSSR_OPTWERR)

static void wait(void) { while (FLASH->NSSR & (FLASH_NSSR_BSY | FLASH_NSSR_WDW)) {} }
static void open_flash(void) {
    wait();
    if (FLASH->NSCR1 & FLASH_NSCR1_LOCK) {
        FLASH->NSKEYR = 0x45670123u;
        FLASH->NSKEYR = 0xcdef89abu;
    }
    FLASH->NSSR = ERRORS | FLASH_NSSR_EOP;
}
static bool close_flash(void) {
    wait();
    const bool ok = !(FLASH->NSSR & ERRORS);
    FLASH->NSCR1 = FLASH_NSCR1_LOCK;
    return ok;
}

bool craft_log_erase(uint32_t at) {
    open_flash();
    FLASH->NSCR1 = FLASH_NSCR1_PER | (CRAFT_LOG_AT + at) / PAGE << FLASH_NSCR1_PNB_Pos;
    FLASH->NSCR1 |= FLASH_NSCR1_STRT;
    return close_flash();
}

bool craft_log_write(uint32_t at, const void *entry) {
    uint32_t w[4], back[4];
    memcpy(w, entry, sizeof w);
    open_flash();
    FLASH->NSCR1 = FLASH_NSCR1_PG;
    volatile uint32_t *d = (volatile uint32_t *)(AT + at);
    const uint32_t irq = __get_PRIMASK();
    __disable_irq();                                                // the four words belong together
    for (int i = 0; i < 4; i++) d[i] = w[i];
    __DSB();
    __set_PRIMASK(irq);
    return close_flash() && craft_log_read(at, back) && !memcmp(w, back, sizeof w);
}

static volatile bool reading, unreadable;
void NMI_Handler(void) {
    if (reading && (FLASH->ECCR & FLASH_ECCR_ECCD)) {
        FLASH->ECCR |= FLASH_ECCR_ECCD;                             // written as 1 to clear
        unreadable = true;
        return;
    }
    for (;;) {}                                                     // anywhere else: the watchdog restarts the chip
}

bool craft_log_read(uint32_t at, void *entry) {
    const volatile uint32_t *s = (const volatile uint32_t *)(AT + at);
    uint32_t w[4];
    unreadable = false;
    reading = true;
    __DSB();
    for (int i = 0; i < 4; i++) w[i] = s[i];
    __DSB();
    __ISB();
    reading = false;
    memcpy(entry, w, sizeof w);
    return !unreadable;
}
#endif
