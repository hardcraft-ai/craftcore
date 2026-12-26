// SPDX-License-Identifier: Apache-2.0
// The flash of the log of events (common/log.h): the last two 4 kB sectors of the partition for data (partitions.csv),
// 510 entries, which neither an update nor an installation of hello-full.bin writes. A board whose partition table has
// no such partition runs without a log.
//
// The word that counts repeated starts is in RTC memory: the bootloader uses the rest.
#include "log.h"

#if CRAFT_LOG == CRAFT_LOG_FLASH
#include <string.h>

#include "esp_attr.h"
#include "esp_partition.h"

#define SECTOR 4096u
#define SECTORS 2u

const uint32_t craft_log_sector = SECTOR;

static const esp_partition_t *part(void) {
    static const esp_partition_t *p;
    if (!p) p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "craft");
    return p;
}
static uint32_t start(void) { return part()->size - SECTORS * SECTOR; }

uint32_t craft_log_sectors(void) { return part() && part()->size >= SECTORS * SECTOR ? SECTORS : 0; }

bool craft_log_erase(uint32_t at) { return esp_partition_erase_range(part(), start() + at, SECTOR) == ESP_OK; }

bool craft_log_read(uint32_t at, void *entry) { return esp_partition_read(part(), start() + at, entry, 16) == ESP_OK; }

bool craft_log_write(uint32_t at, const void *entry) {
    uint8_t back[16];
    return esp_partition_write(part(), start() + at, entry, 16) == ESP_OK && craft_log_read(at, back) && !memcmp(back, entry, sizeof back);
}

static RTC_NOINIT_ATTR uint32_t word;
uint32_t craft_log_word_get(void) { return word; }
void craft_log_word_set(uint32_t v) { word = v; }
#endif
