// SPDX-License-Identifier: Apache-2.0
// The log of events (log.h): 16-byte entries, each with a checksum over itself and its number, so that one cut short by
// the power, or left from something else, is not taken for an entry.
//
// In flash the first 16 bytes of a sector say which in the row it is; the entries follow, written once each. When the
// sector is full, the one after it is erased and goes on: the oldest entries go, a sector at a time.
//
// A device that starts again and again would wear its flash out and push everything else out of the log. A start like
// the one before it is therefore only counted, in a word that outlives the restart, and the count is written at 1, 2,
// 4, 8 … and before the next different entry. After power on that word is gone, and the entry waits for the program to
// have run a second, so that a supply that comes and goes writes nothing.
#include "log.h"

#if CRAFT_LOG
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "craft.h"

#ifndef CRAFT_LOG_ENTRIES
#define CRAFT_LOG_ENTRIES 8
#endif
#ifndef CRAFT_NOINIT
#define CRAFT_NOINIT __attribute__((section(".noinit")))
#endif

typedef struct {
    uint32_t up;                // seconds since the start
    uint32_t type : 8, check : 24;
    uint32_t a, b;
} entry_t;
_Static_assert(sizeof(entry_t) == 16, "an entry is 16 bytes");

static const char *const *own;
void craft_log_names(const char *const *names) { own = names; }

// 24 bits: of the writes cut short by the power, one in 16 million looks whole
static uint32_t crc24(uint32_t c, const void *data, size_t n) {
    for (const uint8_t *p = data; n--; p++) {
        c ^= (uint32_t)*p << 16;
        for (int i = 0; i < 8; i++) c = c << 1 ^ (c & 0x800000 ? 0x1864cfbu : 0);
    }
    return c;
}
static uint32_t entry_check(uint32_t n, const entry_t *e) {
    entry_t t = *e;
    t.check = 0;
    return crc24(crc24(0xb704ce, &n, sizeof n), &t, sizeof t);
}

// ---- where the entries are: first() to next - 1, of which entry() gives those that are whole

static uint32_t next;
static bool ready;

#if CRAFT_LOG == CRAFT_LOG_RAM

static struct { uint32_t next, check; entry_t e[CRAFT_LOG_ENTRIES]; } kept CRAFT_NOINIT;

static void set_next(uint32_t n) { next = kept.next = n; kept.check = ~n ^ 0x6c6f6731u; }
static uint32_t first(void) { return next > CRAFT_LOG_ENTRIES ? next - CRAFT_LOG_ENTRIES : 0; }
static bool entry(uint32_t n, entry_t *e) {
    *e = kept.e[n % CRAFT_LOG_ENTRIES];
    return n < next && n >= first() && e->type && e->check == entry_check(n, e);
}
static void put_at(uint32_t n, entry_t *e) {
    e->check = entry_check(n, e);
    kept.e[n % CRAFT_LOG_ENTRIES] = *e;
}
static void put(entry_t *e) {
    put_at(next, e);
    set_next(next + 1);
}
static void open_log(bool power_on) {
    ready = true;
    if (!power_on && kept.check == (~kept.next ^ 0x6c6f6731u)) { next = kept.next; return; }
    memset(&kept, 0, sizeof kept);
    set_next(0);
}
static bool clear(void) {
    uint32_t n = next;
    memset(&kept, 0, sizeof kept);
    set_next(n);
    return true;
}
#define PLACE "RAM"

#else

#define MAGIC 0x676f6c63u       // "clog"
typedef struct { uint32_t magic, seq, not_seq, blank; } head_t;
#define SLOTS (craft_log_sector / 16 - 1)       // entries in a sector

static uint32_t active;         // the sector being filled
static uint32_t seq;            // and its place in the row; entry n is in sector n / SLOTS of it

static bool head(uint32_t s, uint32_t *out) {
    head_t h;
    if (!craft_log_read(s * craft_log_sector, &h) || h.magic != MAGIC || h.seq != ~h.not_seq) return false;
    *out = h.seq;
    return true;
}
static bool is_blank(uint32_t at) {
    uint32_t w[4];
    return craft_log_read(at, w) && (w[0] & w[1] & w[2] & w[3]) == 0xffffffffu;
}
static uint32_t at_of(uint32_t s, uint32_t slot) { return s * craft_log_sector + 16 * (slot + 1); }

static bool open_sector(uint32_t s, uint32_t q) {
    const head_t h = { MAGIC, q, ~q, 0xffffffffu };
    if (!craft_log_erase(s * craft_log_sector) || !craft_log_write(s * craft_log_sector, &h)) return false;
    active = s;
    seq = q;
    next = q * SLOTS;
    return true;
}
static uint32_t first(void) {
    uint32_t f = seq, q, n = craft_log_sectors();
    for (uint32_t i = 1; i < n && f; i++) {
        if (!head((active + n - i) % n, &q) || q != f - 1) break;
        f = q;
    }
    return f * SLOTS;
}
static bool entry(uint32_t n, entry_t *e) {
    uint32_t back = seq - n / SLOTS, count = craft_log_sectors();
    if (n >= next || back >= count) return false;
    return craft_log_read(at_of((active + count - back) % count, n % SLOTS), e) && e->type && e->check == entry_check(n, e);
}
static void put(entry_t *e) {
    if (!ready) return;
    // A place that does not take the entry is passed over; after a few the flash is left alone
    for (int tries = 0; tries < 4; tries++) {
        if (next == (seq + 1) * SLOTS && !open_sector((active + 1) % craft_log_sectors(), seq + 1)) break;
        e->check = entry_check(next, e);
        uint32_t at = at_of(active, next % SLOTS);
        next++;
        if (craft_log_write(at, e)) return;
    }
    ready = false;
}
static void open_log(bool power_on) {
    (void)power_on;
    uint32_t n = craft_log_sectors(), q;
    bool any = false;
    ready = false;
    if (n < 2) return;
    for (uint32_t s = 0; s < n; s++) {
        if (head(s, &q) && (!any || q > seq)) { any = true; active = s; seq = q; }
    }
    if (!any) { ready = open_sector(0, 0); return; }
    uint32_t used = SLOTS;                                          // from the end: a write cut short may look blank
    while (used && is_blank(at_of(active, used - 1))) used--;
    next = seq * SLOTS + used;
    ready = true;
}
static bool clear(void) {
    uint32_t n = craft_log_sectors(), s = active;
    if (!ready || !open_sector((s + 1) % n, seq + 1)) return false;
    for (uint32_t i = 0; i < n; i++) if (i != active && !craft_log_erase(i * craft_log_sector)) return false;
    return true;
}
#define PLACE "flash"

#endif

static void add(int type, uint32_t a, uint32_t b) {
    entry_t e = { .up = craft_ms() / 1000, .type = (uint8_t)type, .a = a, .b = b };
    if (ready) put(&e);
}

// ---- starts that repeat

#if CRAFT_LOG == CRAFT_LOG_FLASH

#ifndef CRAFT_LOG_WORD_ELSEWHERE     // the platform has the two functions
static uint32_t word CRAFT_NOINIT;
uint32_t craft_log_word_get(void) { return word; }
void craft_log_word_set(uint32_t v) { word = v; }
#endif
#define COUNT_MAX 0xfff0u

static uint32_t counted(void) {                                     // 0: none, or the word was lost
    uint32_t v = craft_log_word_get();
    return (v & 0xffff) == (~v >> 16 & 0xffff) ? v & 0xffff : 0;
}
static void count(uint32_t n) { craft_log_word_set(n | ~n << 16); }

#endif

static struct { bool is; int type; uint32_t a, b; } waiting;       // the start after power on, not written yet

// The start entry that the log ends in, and how many times more it is said to have come
static bool last_start(entry_t *e, uint32_t *times) {
    *times = 0;
    for (uint32_t n = next, end = first(); n > end;) {
        if (!entry(--n, e)) continue;
        if (e->type != CRAFT_LOG_AGAIN) return e->type <= CRAFT_START_OTHER;
        if (!*times) *times = e->a;
    }
    return false;
}

static uint32_t version(void) {
    char *p;
    uint32_t v = (uint32_t)strtoul(CRAFT_VERSION, &p, 10) << 16;
    if (*p == '.') v |= (strtoul(p + 1, &p, 10) & 255) << 8;
    if (*p == '.') v |= strtoul(p + 1, &p, 10) & 255;
    return v;
}

static void start_entry(int type, uint32_t a, uint32_t b) {
    entry_t e;
    uint32_t times;
    if (last_start(&e, &times) && e.type == type && e.a == a && e.b == b) {
#if CRAFT_LOG == CRAFT_LOG_RAM
        entry_t again = { .type = CRAFT_LOG_AGAIN, .a = times + 1 };
        if (times) put_at(next - 1, &again); else put(&again);
#else
        uint32_t c = counted() > times ? counted() : times;
        if (c < COUNT_MAX) c++;
        count(c);
        // Written at each doubling of what the log has; when the word was lost (power on), every time
        if (c >= 2 * times || waiting.is) add(CRAFT_LOG_AGAIN, c, 0);
#endif
    } else {
#if CRAFT_LOG == CRAFT_LOG_FLASH
        if (counted() > times && times) add(CRAFT_LOG_AGAIN, counted(), 0);
        count(0);
#endif
        add(type, a, b);
    }
    for (uint32_t n = next, end = first(); n > end;) {
        if (entry(--n, &e) && e.type == CRAFT_LOG_VERSION) {
            if (e.a == version()) return;
            break;
        }
    }
    add(CRAFT_LOG_VERSION, version(), 0);
}

static void write_waiting(void) {
    if (!waiting.is) return;
    start_entry(waiting.type, waiting.a, waiting.b);
    waiting.is = false;
}

void craft_log_start(craft_log_type_t cause, uint32_t a, uint32_t b, bool power_on) {
    open_log(power_on);
#if CRAFT_LOG == CRAFT_LOG_FLASH
    if (power_on) {
        count(0);
        waiting.is = true;
        waiting.type = cause;
        waiting.a = a;
        waiting.b = b;
        return;
    }
#endif
    start_entry(cause, a, b);
}

void craft_log_wake(void) {
    open_log(true);                                                 // the RAM was off
#if CRAFT_LOG == CRAFT_LOG_FLASH
    count(0);
#endif
}

void craft_log_poll(void) {
    if (waiting.is && craft_ms() >= 1000) write_waiting();
}

void craft_log(int type, uint32_t a, uint32_t b) {
    if (type < CRAFT_LOG_OWN || type > 254) return;
    write_waiting();
#if CRAFT_LOG == CRAFT_LOG_FLASH
    entry_t e;
    uint32_t times;
    if (last_start(&e, &times) && counted() > times) add(CRAFT_LOG_AGAIN, counted(), 0);
    count(0);
#endif
    add(type, a, b);
}

// ---- ++log

static void say(uint32_t n, const entry_t *e) {
    static const char *const starts[] = { "", "power on", "the reset pin", "asked for", "the watchdog", "a fault", "another cause" };
    char b[120];
    int k = snprintf(b, sizeof b, "%lu  up %lu s  ", (unsigned long)n, (unsigned long)e->up);
    char *p = b + k;
    size_t room = sizeof b - (size_t)k;
    if (e->type == CRAFT_START_FAULT) snprintf(p, room, "start: a fault at 0x%08lx, lr 0x%08lx\n", (unsigned long)e->a, (unsigned long)e->b);
    else if (e->type == CRAFT_START_OTHER) snprintf(p, room, "start: another cause, flags 0x%08lx\n", (unsigned long)e->a);
    else if (e->type <= CRAFT_START_OTHER) snprintf(p, room, "start: %s\n", starts[e->type]);
    else if (e->type == CRAFT_LOG_AGAIN) snprintf(p, room, "the same start %lu more time%s\n", (unsigned long)e->a, e->a == 1 ? "" : "s");
    else if (e->type == CRAFT_LOG_VERSION) snprintf(p, room, "version %lu.%lu.%lu\n", (unsigned long)(e->a >> 16), (unsigned long)(e->a >> 8 & 255), (unsigned long)(e->a & 255));
    else if (e->type == CRAFT_LOG_CLEARED) snprintf(p, room, "the log was cleared\n");
    else {
        const char *name = NULL;
        for (int i = 0; own && own[i]; i++) if (i == (int)e->type - CRAFT_LOG_OWN) { name = own[i]; break; }
        if (name) snprintf(p, room, "%.48s %lu %lu\n", name, (unsigned long)e->a, (unsigned long)e->b);
        else snprintf(p, room, "event %d %lu %lu\n", (int)e->type, (unsigned long)e->a, (unsigned long)e->b);
    }
    craft_reply(b);
}

void craft_log_command(const char *args, bool trusted) {
    char b[80];
    entry_t e, after;
    if (args && !strcmp(args, "clear")) {
        if (!trusted) { craft_reply("error: only over USB or a cable\n"); return; }
        write_waiting();
        if (!clear()) { craft_reply("error: the flash did not take it\n"); return; }
#if CRAFT_LOG == CRAFT_LOG_FLASH
        count(0);
#endif
        add(CRAFT_LOG_CLEARED, 0, 0);
        add(CRAFT_LOG_VERSION, version(), 0);
        craft_reply("ok\n");
        return;
    }
    write_waiting();
    if (!ready) { craft_reply("log: not in use\n"); return; }
    uint32_t from = first(), lines = 0;
    if (args) {
        uint32_t n = (uint32_t)strtoul(args, NULL, 10);
        if (n > from) from = n < next ? n : next;
    } else if (next - from > 20) from = next - 20;
    // A count that a larger one follows is not listed. The first line says how many lines follow
    for (int pass = 0; pass < 2; pass++) {
        for (uint32_t n = from; n < next; n++) {
            if (!entry(n, &e)) continue;
            if (e.type == CRAFT_LOG_AGAIN && n + 1 < next && entry(n + 1, &after) && after.type == CRAFT_LOG_AGAIN) continue;
            if (pass) say(n, &e); else lines++;
        }
        if (!pass) {
            snprintf(b, sizeof b, "log: in " PLACE ", next %lu, %lu lines\n", (unsigned long)next, (unsigned long)lines);
            craft_reply(b);
        }
    }
}
#endif
