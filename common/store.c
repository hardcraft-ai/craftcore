// SPDX-License-Identifier: Apache-2.0
#include "store.h"

#include <stdlib.h>
#include <string.h>

uint32_t craft_crc32(uint32_t c, const void *data, size_t n) {
    for (const uint8_t *p = data; n--; ) {
        c ^= *p++;
        for (int i = 0; i < 8; i++) c = c >> 1 ^ (0xedb88320u & -(c & 1));
    }
    return c;
}

#if CRAFT_STORE

#define MAGIC 0x4f545343u       // "CSTO"

static struct {
    uint32_t at, size, got;     // size 0: nothing is being stored
    uint8_t page[CRAFT_STORE_PAGE];
} in;

static uint32_t sectors(uint32_t size) { return (size + CRAFT_STORE_PAGE + craft_flash_sector - 1) / craft_flash_sector; }
static uint32_t at_of(const craft_stored_t *f) { return (uint32_t)((const uint8_t *)f - craft_flash); }

static bool valid(uint32_t at) {
    const craft_stored_t *f = (const craft_stored_t *)(craft_flash + at);
    return f->magic == MAGIC && f->size && f->size <= craft_flash_size - at - CRAFT_STORE_PAGE
        && f->crc == ~craft_crc32(0xffffffffu, f, offsetof(craft_stored_t, crc));
}

const craft_stored_t *craft_store_next(const craft_stored_t *f) {
    for (uint32_t at = f ? at_of(f) + sectors(f->size) * craft_flash_sector : 0; at < craft_flash_size; at += craft_flash_sector)
        if (valid(at)) return (const craft_stored_t *)(craft_flash + at);
    return NULL;
}

static bool number(const char *label) { return *label >= '0' && *label <= '9'; }

// 0.10.1 is above 0.9
static int compare(const char *a, const char *b) {
    while (*a || *b) {
        char *ea, *eb;
        long x = strtol(a, &ea, 10), y = strtol(b, &eb, 10);
        if (x != y) return x < y ? -1 : 1;
        if (ea == a && eb == b) return strcmp(a, b);
        a = *ea == '.' ? ea + 1 : ea;
        b = *eb == '.' ? eb + 1 : eb;
    }
    return 0;
}

const craft_stored_t *craft_store_find(const char *name, const char *label) {
    const craft_stored_t *best = NULL;
    bool latest = !label || !strcmp(label, "latest");
    for (const craft_stored_t *f = NULL; (f = craft_store_next(f)); ) {
        if (strcmp(f->name, name)) continue;
        if (!latest) {
            if (!strcmp(f->label, label) && (!best || f->seq > best->seq)) best = f;
            continue;
        }
        int c = !best ? 1 : number(f->label) - number(best->label);
        if (!c && number(f->label)) c = compare(f->label, best->label);
        if (c > 0 || (!c && f->seq > best->seq)) best = f;
    }
    return best;
}

bool craft_store_remove(const craft_stored_t *f) { return craft_flash_erase(at_of(f)); }
size_t craft_store_size(void) { return craft_flash_size; }

// The smallest gap of at least `need` sectors, or with need 0 the largest there is; *n is its length
static uint32_t gap(uint32_t need, uint32_t *n) {
    uint32_t best = 0, start = 0;
    *n = 0;
    for (const craft_stored_t *f = NULL;; ) {
        f = craft_store_next(f);
        uint32_t len = ((f ? at_of(f) : craft_flash_size) - start) / craft_flash_sector;
        if (need ? len >= need && (!*n || len < *n) : len > *n) { *n = len; best = start; }
        if (!f) return best;
        start = at_of(f) + sectors(f->size) * craft_flash_sector;
    }
}

size_t craft_store_room(void) {
    uint32_t n;
    gap(0, &n);
    return n ? n * craft_flash_sector - CRAFT_STORE_PAGE : 0;
}

bool craft_store_begin(size_t size) {
    uint32_t n;
    in.size = 0;
    if (!size || size > craft_flash_size - CRAFT_STORE_PAGE) return false;
    in.at = gap(sectors(size), &n);
    if (!n || !craft_flash_erase(in.at)) return false;
    in.size = size;
    in.got = 0;
    return true;
}

bool craft_store_put(const uint8_t *data, size_t n) {
    if (n > in.size - in.got) return false;
    while (n--) {
        in.page[in.got++ % sizeof in.page] = *data++;
        if (in.got % sizeof in.page && in.got != in.size) continue;
        uint32_t used = (in.got - 1) % sizeof in.page + 1, at = in.at + (in.got - used) + CRAFT_STORE_PAGE;
        memset(in.page + used, 0xff, sizeof in.page - used);
        if ((at % craft_flash_sector == 0 && !craft_flash_erase(at)) || !craft_flash_write(at, in.page)) { in.size = 0; return false; }
    }
    return true;
}

const uint8_t *craft_store_written(void) { return craft_flash + in.at + CRAFT_STORE_PAGE; }

const craft_stored_t *craft_store_end(const char *name, const char *version, const char *label) {
    craft_stored_t f = { .magic = MAGIC, .size = in.size, .seq = 1 };
    if (!in.size || in.got != in.size) return NULL;
    in.size = 0;
    for (const craft_stored_t *o = NULL; (o = craft_store_next(o)); ) if (o->seq >= f.seq) f.seq = o->seq + 1;
    strncpy(f.name, name, sizeof f.name - 1);
    strncpy(f.version, version, sizeof f.version - 1);
    strncpy(f.label, label, sizeof f.label - 1);
    f.crc = ~craft_crc32(0xffffffffu, &f, offsetof(craft_stored_t, crc));
    memset(in.page, 0xff, sizeof in.page);
    memcpy(in.page, &f, sizeof f);
    if (!craft_flash_write(in.at, in.page) || !valid(in.at)) return NULL;
    const craft_stored_t *now = (const craft_stored_t *)(craft_flash + in.at);
    for (const craft_stored_t *o = NULL; (o = craft_store_next(o)); )
        if (o != now && !strcmp(o->name, f.name) && !strcmp(o->label, f.label)) craft_store_remove(o);
    return now;
}

#else       // a board without a store

const craft_stored_t *craft_store_next(const craft_stored_t *f) { (void)f; return NULL; }
const craft_stored_t *craft_store_find(const char *name, const char *label) { (void)name; (void)label; return NULL; }
bool craft_store_remove(const craft_stored_t *f) { (void)f; return false; }
size_t craft_store_size(void) { return 0; }
size_t craft_store_room(void) { return 0; }
bool craft_store_begin(size_t size) { (void)size; return false; }
bool craft_store_put(const uint8_t *data, size_t n) { (void)data; (void)n; return false; }
const uint8_t *craft_store_written(void) { return NULL; }
const craft_stored_t *craft_store_end(const char *n, const char *v, const char *l) { (void)n; (void)v; (void)l; return NULL; }

#endif
