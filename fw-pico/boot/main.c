// SPDX-License-Identifier: Apache-2.0
// Update bootloader for RP2040 and RP2350 (Arm) boards: installs a staged image by exchanging the two slots, starts the new image on
// trial, and exchanges them back if the image restarts without confirming. See layout.h for the flash map.
//
// The exchange survives a power cut at any point. Each sector pair changes places in three copies (A to scratch,
// B to A, scratch to B), a copy can always be repeated because its source is still intact, and a journal byte is
// cleared after each one. The bootloader has no USB or radio: if no image can be started it enters the ROM's USB
// bootloader (BOOTSEL), which is also the way to replace the bootloader itself.
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "hardware/flash.h"
#include "hardware/structs/nvic.h"
#include "hardware/structs/scb.h"
#include "hardware/structs/watchdog.h"
#include "hardware/watchdog.h"
#include "layout.h"
#include "pico/bootrom.h"
#include "sha256.h"

static uint8_t sector[SECTOR];

static inline const uint8_t *flash(uint32_t offset) { return (const uint8_t *)(XIP_BASE + offset); }
static inline bool flag(unsigned f) { return flash(JOURNAL + J_FLAGS)[f] != 0xff; }

#if BOOT_TEST
static uint32_t fail_at, fail_count;
static void fail_point(void) {
    if (fail_at && ++fail_count == fail_at) {
        scb_hw->aircr = 0x05fa0004;     // system reset, as abrupt as software can make it
        for (;;) {}
    }
}
#else
static inline void fail_point(void) {}
#endif

// Clears one journal byte
static void mark(uint32_t offset) {
    static uint8_t page[FLASH_PAGE_SIZE];
    memset(page, 0xff, sizeof page);
    page[offset % FLASH_PAGE_SIZE] = 0;
    flash_range_program(JOURNAL + offset - offset % FLASH_PAGE_SIZE, page, sizeof page);
    fail_point();
}
static inline bool marked(uint32_t offset) { return flash(JOURNAL)[offset] != 0xff; }
static void set(unsigned f) { mark(J_FLAGS + f); }

static void copy_sector(uint32_t to, uint32_t from) {
    memcpy(sector, flash(from), SECTOR);
    if (memcmp(sector, flash(to), SECTOR) == 0) return;
    fail_point();
    flash_range_erase(to, SECTOR);
    fail_point();
    flash_range_program(to, sector, SECTOR);
    fail_point();
}

// Exchanges the first pairs-1 sectors of the slots and their manifest sectors. `steps` is where this pass keeps
// its progress in the journal; calling again after an interruption continues from there.
static void exchange(uint32_t steps, uint32_t pairs) {
    for (uint32_t i = 0; i < pairs; i++) {
        uint32_t at = i == pairs - 1 ? MANIFEST_OFFSET : i * SECTOR;
        uint32_t a = SLOT_A + at, b = SLOT_B + at, s = SCRATCH + (i % SCRATCH_SECTORS) * SECTOR, m = steps + 3 * i;
        if (!marked(m)) {
            if (memcmp(flash(a), flash(b), SECTOR) == 0) {
                // Same content on both sides. Marked last step first: if this is interrupted the first mark is
                // still clear and the comparison is made again, instead of copying a stale scratch sector.
                mark(m + 2);
                mark(m + 1);
                mark(m);
                continue;
            }
            copy_sector(s, a);
            mark(m);
        }
        if (!marked(m + 1)) { copy_sector(a, b); mark(m + 1); }
        if (!marked(m + 2)) { copy_sector(b, s); mark(m + 2); }
    }
}

static const manifest_t *manifest(uint32_t slot) {
    const manifest_t *m = (const manifest_t *)flash(slot + MANIFEST_OFFSET);
    if (m->magic != MANIFEST_MAGIC || m->size == 0 || m->size > IMAGE_MAX) return NULL;
    if (crc32((const uint8_t *)m, offsetof(manifest_t, crc)) != m->crc) return NULL;
    return m;
}

static bool image_matches(uint32_t slot, const manifest_t *m) {
    sha256_t s;
    uint8_t digest[32];
    sha256_init(&s);
    sha256_update(&s, flash(slot), m->size);
    sha256_final(&s, digest);
    return memcmp(digest, m->sha256, sizeof digest) == 0;
}

// Sector pairs of the exchange this journal describes, or 0 when no exchange has been started. The header is written
// before anything is moved, and the application spoils it before it erases the journal, so flags without a valid
// header (an erase cut short) never set the slots in motion.
static uint32_t journal_pairs(void) {
    const journal_header_t *h = (const journal_header_t *)flash(JOURNAL + J_HEADER);
    if (h->magic == JOURNAL_MAGIC && h->crc == crc32((const uint8_t *)h, offsetof(journal_header_t, crc)) &&
        h->pairs >= 2 && h->pairs <= SLOT_SIZE / SECTOR) return h->pairs;
    return 0;
}

static bool start_swap(const manifest_t *staged) {
    // Enough sectors for the larger image. An application slot without a manifest (flashed by other means) is
    // exchanged whole, so that the old image survives intact in slot B.
    const manifest_t *running = manifest(SLOT_A);
    uint32_t size = running && running->size > staged->size ? running->size : staged->size;
    static uint8_t page[FLASH_PAGE_SIZE];
    journal_header_t h = { .magic = JOURNAL_MAGIC, .pairs = running ? (size + SECTOR - 1) / SECTOR + 1 : SLOT_SIZE / SECTOR };
    h.crc = crc32((const uint8_t *)&h, offsetof(journal_header_t, crc));
    memset(page, 0xff, sizeof page);
    if (!journal_pairs()) {
        // A header page that is neither valid nor blank was left by a write that was cut short: give this request up
        if (memcmp(page, flash(JOURNAL + J_HEADER), sizeof page) != 0) return false;
        memcpy(page, &h, sizeof h);
        flash_range_program(JOURNAL + J_HEADER, page, sizeof page);
        fail_point();
        if (!journal_pairs()) return false;
    }
    set(F_SWAP_START);
    return true;
}

static void __attribute__((noreturn)) start_application(bool trial) {
    const uint32_t *vectors = (const uint32_t *)flash(SLOT_A);
    uint32_t sp = vectors[0], pc = vectors[1];
    bool ok = sp > SRAM_BASE && sp <= SRAM_END && (pc & 1) &&
              pc >= XIP_BASE + SLOT_A && pc < XIP_BASE + SLOT_A + IMAGE_MAX;
    if (!ok) reset_usb_boot(0, 0);      // nothing to run: wait for an image over USB (BOOTSEL)
#if BOOT_TEST
    watchdog_hw->scratch[3] = fail_count;       // points passed in this start, shown by ++fw: where the end of an exchange is
#endif
    // An image on trial gets eight seconds to take over the watchdog. One that hangs before it gets that far is
    // restarted, and being unconfirmed, exchanged back, without anyone having to cycle the power.
    if (trial) watchdog_enable(8000, true);
    // The application expects the state after reset: no interrupt enabled or pending
#if PICO_RP2040
    nvic_hw->icer = 0xffffffffu;
    nvic_hw->icpr = 0xffffffffu;
#else
    for (unsigned i = 0; i < count_of(nvic_hw->icer); i++) nvic_hw->icer[i] = nvic_hw->icpr[i] = 0xffffffffu;
    __asm volatile("msr msplim, %0" : : "r"(0u));       // and no stack limit (the M33's), until its own start sets one
#endif
    scb_hw->vtor = (uint32_t)vectors;
    __asm volatile("msr msp, %0\n bx %1\n" : : "r"(sp), "r"(pc));
    __builtin_unreachable();
}

int main(void) {
#if BOOT_TEST
    watchdog_hw->scratch[2]++;          // bootloader starts since power-on, shown by ++fw: proof that a fault was injected
    if (watchdog_hw->scratch[0] == TEST_MAGIC) {
        watchdog_hw->scratch[0] = 0;
        fail_at = watchdog_hw->scratch[1];
    }
#endif
    uint32_t pairs = journal_pairs();
    if (pairs) {
        // An exchange that was interrupted is finished first, whatever else is pending.
        if (flag(F_SWAP_START) && !flag(F_SWAP_DONE)) {
            exchange(J_STEPS_SWAP, pairs);
            set(F_SWAP_DONE);
        }
        if (flag(F_REVERT_START) && !flag(F_REVERT_DONE)) {
            exchange(J_STEPS_REVERT, pairs);
            set(F_REVERT_DONE);
        }
    }

    if (flag(F_REQUEST) && !flag(F_SWAP_START) && !flag(F_REJECTED)) {
        const manifest_t *staged = manifest(SLOT_B);
        if (staged && image_matches(SLOT_B, staged) && start_swap(staged)) {
            pairs = journal_pairs();
            exchange(J_STEPS_SWAP, pairs);
            set(F_SWAP_DONE);
        } else {
            set(F_REJECTED);
        }
    }

    bool trial = false;
    if (pairs && flag(F_SWAP_DONE) && !flag(F_CONFIRM) && !flag(F_REVERT_START)) {
        if (!flag(F_TRIAL)) {
            set(F_TRIAL);               // first start of the new image
            trial = true;
        } else {                        // it was started and came back without confirming: previous image back
            set(F_REVERT_START);
            exchange(J_STEPS_REVERT, pairs);
            set(F_REVERT_DONE);
        }
    }
    start_application(trial);
}
