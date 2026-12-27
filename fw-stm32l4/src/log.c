// SPDX-License-Identifier: Apache-2.0
// The flash of the log of events (common/log.h): the last two 2 kB pages, which the link script keeps from the program.
//
// The core waits while its flash erases (22 ms, once in 127 entries) or writes (0.1 ms). A power cut in the middle of
// a write leaves 8 bytes whose ECC does not agree: reading them raises the NMI, which here means "not an entry".
#include "log.h"

#if CRAFT_LOG == CRAFT_LOG_FLASH
#include <string.h>

#include "stm32l4.h"

#define PAGE 2048u
#define PAGES 2u
#define AT (FLASH_BASE + CRAFT_LOG_AT)

const uint32_t craft_log_sector = PAGE;
// A program tried from RAM leaves the flash as it is
uint32_t craft_log_sectors(void) { return SCB->VTOR >= SRAM1_BASE ? 0 : PAGES; }

#define ERRORS (FLASH_SR_PROGERR | FLASH_SR_WRPERR | FLASH_SR_PGAERR | FLASH_SR_SIZERR | FLASH_SR_PGSERR | \
                FLASH_SR_MISERR | FLASH_SR_FASTERR | FLASH_SR_OPERR)

static void wait(void) { while (FLASH->SR & (FLASH_SR_BSY)) {} }
static void open_flash(void) {
    wait();
    if (FLASH->CR & FLASH_CR_LOCK) {
        FLASH->KEYR = 0x45670123u;
        FLASH->KEYR = 0xcdef89abu;
    }
    FLASH->SR = ERRORS | FLASH_SR_EOP;
}
static bool close_flash(void) {
    wait();
    bool ok = !(FLASH->SR & ERRORS);
    FLASH->CR = FLASH_CR_LOCK;
    // The data cache may hold what was there before
    FLASH->ACR &= ~FLASH_ACR_DCEN;
    FLASH->ACR |= FLASH_ACR_DCRST;
    FLASH->ACR &= ~FLASH_ACR_DCRST;
    FLASH->ACR |= FLASH_ACR_DCEN;
    return ok;
}

bool craft_log_erase(uint32_t at) {
    open_flash();
    FLASH->CR = FLASH_CR_PER | (CRAFT_LOG_AT + at) / PAGE << FLASH_CR_PNB_Pos;
    FLASH->CR |= FLASH_CR_STRT;
    return close_flash();
}

bool craft_log_write(uint32_t at, const void *entry) {
    uint32_t w[4], back[4];
    memcpy(w, entry, sizeof w);
    open_flash();
    FLASH->CR = FLASH_CR_PG;
    for (int i = 0; i < 4; i += 2) {                                // 8 bytes at a time, as two words
        volatile uint32_t *d = (volatile uint32_t *)(AT + at) + i;
        uint32_t irq = __get_PRIMASK();
        __disable_irq();
        d[0] = w[i];
        __ISB();
        d[1] = w[i + 1];
        __set_PRIMASK(irq);
        wait();
    }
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
    for (int i = 0; i < 4; i++) w[i] = s[i];
    __DSB();
    __ISB();
    reading = false;
    memcpy(entry, w, sizeof w);
    return !unreadable;
}
#endif
