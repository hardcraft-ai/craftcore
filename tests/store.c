// SPDX-License-Identifier: Apache-2.0
// common/store.c against a flash made of memory that behaves like one: bits only go to 0 without an erase, and the
// power can go at any write. Run by tests/run.sh.
#include "store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SIZE   0xC000u
#define SECTOR 0x1000u
static _Alignas(8) uint8_t mem[SIZE];
const uint8_t *const craft_flash = mem;
const uint32_t craft_flash_size = SIZE, craft_flash_sector = SECTOR;
static int left = -1;           // writes and erases until the power goes, -1: it stays

static bool power(void) { if (!left) return false; if (left > 0) left--; return true; }
bool craft_flash_erase(uint32_t at) {
    if (at % SECTOR || at >= SIZE) abort();
    if (!power()) return false;
    memset(mem + at, 0xff, SECTOR);
    return true;
}
bool craft_flash_write(uint32_t at, const uint8_t *page) {
    if (at % CRAFT_STORE_PAGE || at >= SIZE) abort();
    if (!power()) return false;
    for (uint32_t i = 0; i < CRAFT_STORE_PAGE; i++) {
        if (mem[at + i] != 0xff) { puts("written twice without an erase"); abort(); }
        mem[at + i] = page[i];
    }
    return true;
}

static int bad;
static void check(int line, bool ok) { if (!ok) { printf("line %d\n", line); bad = 1; } }
#define CHECK(x) check(__LINE__, x)

static const craft_stored_t *keep(const char *name, const char *version, const char *label, size_t n, uint8_t fill) {
    uint8_t b[7];
    memset(b, fill, sizeof b);
    if (!craft_store_begin(n)) return NULL;
    for (size_t i = 0; i < n; i += sizeof b) if (!craft_store_put(b, n - i < sizeof b ? n - i : sizeof b)) return NULL;
    return craft_store_end(name, version, label);
}
static bool holds(const craft_stored_t *f, size_t n, uint8_t fill) {
    if (!f || f->size != n) return false;
    for (size_t i = 0; i < n; i++) if (craft_store_file(f)[i] != fill) return false;
    return true;
}
static int count(void) { int n = 0; for (const craft_stored_t *f = NULL; (f = craft_store_next(f)); ) n++; return n; }

int main(void) {
    for (size_t i = 0; i < SIZE; i++) mem[i] = (uint8_t)(i * 7);      // what was there before
    CHECK(!count() && craft_store_room() == SIZE - CRAFT_STORE_PAGE);
    CHECK(holds(keep("a", "0.9.0", "0.9.0", 5000, 1), 5000, 1));
    CHECK(holds(keep("a", "0.10.0", "0.10.0", 3840, 2), 3840, 2));
    CHECK(holds(keep("a", "0.11.0", "dev", 100, 3), 100, 3));
    CHECK(holds(craft_store_find("a", NULL), 3840, 2));               // numbers before words, 0.10 above 0.9
    CHECK(holds(craft_store_find("a", "latest"), 3840, 2));
    CHECK(holds(craft_store_find("a", "dev"), 100, 3));
    CHECK(!craft_store_find("a", "factory") && !craft_store_find("b", NULL));
    CHECK(keep("b", "1", "factory", 10, 4) && keep("b", "2", "dev", 10, 5));
    CHECK(holds(craft_store_find("b", NULL), 10, 5));                 // no numbers: the newest
    CHECK(holds(keep("a", "0.12.0", "dev", 200, 6), 200, 6) && count() == 5);
    CHECK(!keep("c", "1", "1", SIZE, 7) && !keep("c", "1", "1", 40000, 7) && count() == 5);

    // The power goes at every possible moment of replacing a file: the old one or the new one is there, whole, and so
    // are the others
    for (int at = 0; at < 60; at++) {
        left = -1;
        CHECK(keep("a", "x", "dev", 4500, 8) != NULL);
        left = at;
        const craft_stored_t *f = keep("a", "x", "dev", 4600, 9);
        left = -1;
        CHECK(!f || holds(f, 4600, 9));
        f = craft_store_find("a", "dev");
        CHECK(holds(f, 4500, 8) || holds(f, 4600, 9));
        CHECK(holds(craft_store_find("a", NULL), 3840, 2) && holds(craft_store_find("b", "factory"), 10, 4));
    }
    // At random
    srand(1);
    uint8_t fill[4] = {0};
    size_t size[4] = {0};
    for (const craft_stored_t *f; (f = craft_store_next(NULL)); ) craft_store_remove(f);
    for (int i = 0; i < 20000; i++) {
        int k = rand() % 4;
        char label[2] = { (char)('w' + k), 0 };
        if (rand() % 3) {
            size_t n = 1 + (size_t)rand() % 9000;
            uint8_t c = (uint8_t)rand();
            if (keep("r", "1", label, n, c)) { size[k] = n; fill[k] = c; }
        } else if (size[k]) { CHECK(craft_store_remove(craft_store_find("r", label))); size[k] = 0; }
        for (int j = 0; j < 4; j++) {
            char l[2] = { (char)('w' + j), 0 };
            CHECK(size[j] ? holds(craft_store_find("r", l), size[j], fill[j]) : !craft_store_find("r", l));
        }
    }
    puts(bad ? "store: failed" : "store: all good");
    return bad;
}
