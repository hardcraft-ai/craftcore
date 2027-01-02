// SPDX-License-Identifier: Apache-2.0
// The Pico's ++fw on a flash in memory, for tests/delta.mjs: fw_pico OLD.fw B.bin has OLD.fw's program in slot A, reads
// lines on stdin and answers them as the board does; "slot B" writes what slot B holds to B.bin.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "fw.h"
#include "layout.h"
#include "sha256.h"

uint8_t board_flash[0x200000];
unsigned board_erased;
void flash_range_erase(uint32_t at, size_t n) {
    assert(at % SECTOR == 0 && n % SECTOR == 0 && at >= SLOT_B);        // never the program that runs
    memset(board_flash + at, 0xff, n);
    board_erased += n / SECTOR;
}
void flash_range_program(uint32_t at, const uint8_t *data, size_t n) {
    assert(at % FLASH_PAGE_SIZE == 0 && n % FLASH_PAGE_SIZE == 0 && at >= SLOT_B);
    while (n--) board_flash[at++] &= *data++;
}
void craft_platform_reboot(void) { exit(0); }

static void reply(const char *s) {
    assert(board_erased <= 4);          // no line keeps the sender waiting
    board_erased = 0;
    fputs(s, stdout);
    fflush(stdout);
}

int main(int argc, char **argv) {
    assert(argc == 3);
    memset(board_flash, 0xff, sizeof board_flash);
    uint8_t head[96];
    FILE *f = fopen(argv[1], "rb");
    assert(f && fread(head, 1, sizeof head, f) == sizeof head);
    manifest_t m = { .magic = MANIFEST_MAGIC };
    memcpy(&m.size, head + 8, 4);
    memcpy(m.sha256, head + 12, 32);
    memcpy(m.version, head + 44, 24);
    memcpy(m.target, head + 68, 16);
    assert(m.size <= IMAGE_MAX && fread(board_flash + SLOT_A, 1, m.size, f) == m.size);
    fclose(f);
    m.crc = crc32((const uint8_t *)&m, offsetof(manifest_t, crc));
    memcpy(board_flash + SLOT_A + MANIFEST_OFFSET, &m, sizeof m);
    board_flash[BOOT_VERSION_AT] = '1';
    static char line[1024];
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\n")] = 0;
        if (strcmp(line, "slot B") == 0) {
            f = fopen(argv[2], "wb");
            fwrite(board_flash + SLOT_B, 1, SLOT_SIZE, f);
            fclose(f);
            reply("ok\n");
        } else fw_command(strncmp(line, "++fw ", 5) == 0 ? line + 5 : line, true, reply);
    }
    return 0;
}
