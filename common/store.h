// SPDX-License-Identifier: Apache-2.0
// Module files kept in the chip's flash, several versions of each: a file, the name and version its module gives
// itself, and the label it is asked for by ("0.2.0", "factory", "dev"). One file per name and label. A file is whole or
// not there at all: its header is written last. The platform brings the flash (the three functions at the end) and
// defines CRAFT_STORE.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CRAFT_STORE_PAGE 256u

typedef struct {
    uint32_t magic;
    uint32_t size;          // of the file, which starts one page after this
    uint32_t seq;           // counts up with every file stored: the newest has the largest; never 0
    char name[24], version[16], label[16];
    uint32_t crc;           // CRC-32 of the fields above
} craft_stored_t;

// The files one after another: NULL gives the first, NULL is returned after the last
const craft_stored_t *craft_store_next(const craft_stored_t *f);
static inline const uint8_t *craft_store_file(const craft_stored_t *f) { return (const uint8_t *)f + CRAFT_STORE_PAGE; }
// label NULL or "latest": the highest version number among those labelled by number; without any, the newest file
const craft_stored_t *craft_store_find(const char *name, const char *label);
bool craft_store_remove(const craft_stored_t *f);
// Bytes: of the whole store (0: this board has none), and of the largest file that fits now
size_t craft_store_size(void), craft_store_room(void);

// Storing: begin, the bytes in any pieces, then end with what the file is. A file of the same name and label goes once
// the new one is whole. NULL or false: no room, or the flash did not take it.
bool craft_store_begin(size_t size);
bool craft_store_put(const uint8_t *data, size_t n);
const uint8_t *craft_store_written(void);       // after the last byte: the file in flash, to check before end
const craft_stored_t *craft_store_end(const char *name, const char *version, const char *label);

uint32_t craft_crc32(uint32_t c, const void *data, size_t n);   // starts from 0xffffffff, and its result is inverted

// ---- from the platform: an area of flash, read in place
extern const uint8_t *const craft_flash;
extern const uint32_t craft_flash_size, craft_flash_sector;
bool craft_flash_erase(uint32_t at);                            // the sector at this offset
bool craft_flash_write(uint32_t at, const uint8_t *page);       // CRAFT_STORE_PAGE bytes, erased before
