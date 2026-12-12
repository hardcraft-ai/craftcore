// SPDX-License-Identifier: Apache-2.0
// Bonds in the first page of the flash kept for data (CRAFT_DATA). The Adafruit bootloader leaves that room as it
// is when it installs a program, so pairings outlive updates. While the SoftDevice runs, the program may not write
// flash itself: it asks the SoftDevice to erase and to write, and each step ends in a SoC event.
#include <string.h>

#include "bonds.h"
#include "nrf.h"
#include "nrf_soc.h"

#define PAGE CRAFT_DATA
#define MAGIC 0x42443031u               // "BD01"

typedef struct {
    uint32_t magic, count;
    bond_t b[BONDS_MAX];
} page_t;

#define WORDS ((sizeof(page_t) + 3) / 4)
static union { page_t p; uint32_t w[WORDS]; } page;
#define ram page.p
static enum { IDLE, ERASING, WRITING } step;
static bool dirty;

void bonds_load(void) {
    const page_t *f = (const page_t *)PAGE;
    if (f->magic == MAGIC && f->count <= BONDS_MAX) memcpy(&ram, f, sizeof ram);
    else { memset(&ram, 0, sizeof ram); ram.magic = MAGIC; }
}

int bonds_count(void) { return (int)ram.count; }

static bool same(const ble_gap_addr_t *a, const ble_gap_addr_t *b) {
    return a->addr_type == b->addr_type && memcmp(a->addr, b->addr, BLE_GAP_ADDR_LEN) == 0;
}

const bond_t *bonds_find(const ble_gap_addr_t *peer) {
    for (uint32_t i = 0; i < ram.count; i++)
        if (same(&ram.b[i].id.id_addr_info, peer)) return &ram.b[i];
    return NULL;
}

void bonds_add(const bond_t *b) {
    for (uint32_t i = 0; i < ram.count; i++)
        if (same(&ram.b[i].id.id_addr_info, &b->id.id_addr_info)) {
            memmove(&ram.b[i], &ram.b[i + 1], (ram.count - i - 1) * sizeof(bond_t));
            ram.count--;
            break;
        }
    if (ram.count == BONDS_MAX) {
        memmove(&ram.b[0], &ram.b[1], (BONDS_MAX - 1) * sizeof(bond_t));
        ram.count--;
    }
    ram.b[ram.count++] = *b;
    dirty = true;
}

void bonds_forget(void) {
    ram.count = 0;
    memset(ram.b, 0, sizeof ram.b);
    dirty = true;
}

int bonds_identities(const ble_gap_id_key_t **out) {
    static const uint8_t zero[BLE_GAP_SEC_KEY_LEN];
    int n = 0;
    for (uint32_t i = 0; i < ram.count; i++)
        if (memcmp(ram.b[i].id.id_info.irk, zero, sizeof zero) != 0) out[n++] = &ram.b[i].id;   // only peers with an IRK
    return n;
}

void bonds_poll(void) {
    if (step != IDLE || !dirty) return;
    if (sd_flash_page_erase(PAGE / NRF_FICR->CODEPAGESIZE) == NRF_SUCCESS) { step = ERASING; dirty = false; }
}

void bonds_flash_event(uint32_t id) {
    if (id == NRF_EVT_FLASH_OPERATION_ERROR) {      // the radio left no time for it: from the start again
        step = IDLE;
        dirty = true;
    } else if (id == NRF_EVT_FLASH_OPERATION_SUCCESS) {
        if (step != ERASING) step = IDLE;
        else if (sd_flash_write((uint32_t *)PAGE, page.w, WORDS) == NRF_SUCCESS) step = WRITING;
        else { step = IDLE; dirty = true; }
    }
}

bool bonds_saving(void) { return dirty || step != IDLE; }
