// SPDX-License-Identifier: Apache-2.0
// common/log.c over restarts, in RAM (CRAFT_LOG=1) and on a flash made of memory (2): bits only go to 0 without an
// erase, and the power can go in the middle of any write or erase, which leaves 16 bytes that may not read back.
// Run by tests/run.sh.
#include <stdlib.h>

#define CRAFT_NOINIT            // nothing clears it here but power_off()
#define CRAFT_VERSION version_now
static const char *version_now = "0.1.2";
#include "../common/log.c"

static int bad;
#define CHECK(x) do { if (!(x)) { printf("%s:%d: %s\n%s", __FILE__, __LINE__, #x, said); bad = 1; exit(1); } } while (0)

static char said[65536];
static uint32_t now;
uint32_t craft_ms(void) { return now; }
void craft_reply(const char *s) { strcat(said, s); }
static const char *ask(const char *args) { said[0] = 0; craft_log_command(args, true); return said; }
static int lines_with(const char *what) {
    int n = 0;
    for (const char *p = said; (p = strstr(p, what)); p++) n++;
    return n;
}

#if CRAFT_LOG == CRAFT_LOG_FLASH
#define SECTOR  256u            // 15 entries
#define SECTORS 3u
static uint8_t mem[SECTOR * SECTORS];
static bool torn[sizeof mem / 16];
static int left = -1;           // writes and erases until the power goes, -1: it stays
static long erases;
static bool present = true;
const uint32_t craft_log_sector = SECTOR;
uint32_t craft_log_sectors(void) { return present ? SECTORS : 0; }
static bool cut(void) { if (left > 0) left--; return !left; }
bool craft_log_erase(uint32_t at) {
    if (at % SECTOR || at >= sizeof mem) abort();
    if (!left) return false;
    erases++;
    if (cut()) {                                                    // half way: any part of it erased or not, or unreadable
        for (uint32_t i = 0; i < SECTOR / 16; i++) {
            if (rand() % 2) { memset(mem + at + 16 * i, 0xff, 16); torn[at / 16 + i] = false; }
            else if (rand() % 2) torn[at / 16 + i] = true;
        }
        return false;
    }
    memset(mem + at, 0xff, SECTOR);
    memset(torn + at / 16, 0, SECTOR / 16);
    return true;
}
bool craft_log_write(uint32_t at, const void *entry) {
    if (at % 16 || at >= sizeof mem) abort();
    if (!left) return false;
    for (int i = 0; i < 16; i++) if (mem[at + (uint32_t)i] != 0xff) { puts("written twice without an erase"); abort(); }
    if (cut()) {
        if (rand() % 3) memcpy(mem + at, entry, (size_t)(rand() % 16));
        else torn[at / 16] = true;
        return false;
    }
    memcpy(mem + at, entry, 16);
    return true;
}
bool craft_log_read(uint32_t at, void *entry) {
    if (at % 16 || at >= sizeof mem) abort();
    memcpy(entry, mem + at, 16);
    return !torn[at / 16];
}
static void forget(void) { active = seq = 0; }
static void lose_ram(void) { word = (uint32_t)rand(); }
#else
static void forget(void) {}
static void lose_ram(void) { for (size_t i = 0; i < sizeof kept; i++) ((uint8_t *)&kept)[i] = (uint8_t)rand(); }
#endif

// The chip starts: its ordinary RAM is cleared, .noinit is not
static void start(craft_log_type_t cause, uint32_t a, uint32_t b) {
    next = 0;
    ready = false;
    memset(&waiting, 0, sizeof waiting);
    forget();
    now = 0;
    if (cause == CRAFT_START_POWER) lose_ram();
    craft_log_start(cause, a, b, cause == CRAFT_START_POWER);
}
static void run(uint32_t ms) { now += ms; craft_log_poll(); }

int main(void) {
    static const char *const names[] = { "wifi lost", "door", NULL };
    craft_log_names(names);
    srand(1);

    start(CRAFT_START_POWER, 0, 0);
    run(2000);
    CHECK(!strncmp(ask(NULL), "log: in " PLACE ", next 2, 2 lines\n0  up ", 25 + strlen(PLACE)));
    CHECK(strstr(said, "start: power on\n1  up ") && strstr(said, "version 0.1.2\n"));
    craft_log(CRAFT_LOG_OWN + 1, 7, 8);
    craft_log(CRAFT_LOG_OWN + 5, 1, 2);
    craft_log(3, 0, 0);                                             // not the device's to write
    CHECK(strstr(ask("2"), "2  up 2 s  door 7 8\n3  up 2 s  event 133 1 2\n") && strstr(said, "next 4, 2 lines\n"));
    CHECK(!strcmp(ask("4"), "log: in " PLACE ", next 4, 0 lines\n") && !strcmp(ask("99"), said));

    // Each kind of start; a fault with its address
    start(CRAFT_START_FAULT, 0x08000b54, 0x08000a31);
    CHECK(strstr(ask("4"), "4  up 0 s  start: a fault at 0x08000b54, lr 0x08000a31\n"));
    // The same again and again takes no room, another one does, and the count is right
    for (int i = 0; i < 1000; i++) { start(CRAFT_START_FAULT, 0x08000b54, 0x08000a31); run(4000); }
    start(CRAFT_START_WATCHDOG, 0, 0);
    ask(NULL);
    CHECK(strstr(said, "the same start 1000 more times\n") && lines_with("same start") == 1);
    CHECK(strstr(said, "start: the watchdog\n") && lines_with("a fault") == 1);
#if CRAFT_LOG == CRAFT_LOG_FLASH
    CHECK(next < 20 && erases == 2);                                // 1, 2, 4 … 512 and 1000
#endif
    // Counted up to an event of the device's own too
    for (int i = 0; i < 5; i++) start(CRAFT_START_WATCHDOG, 0, 0);
    craft_log(CRAFT_LOG_OWN, 0, 0);
    CHECK(strstr(ask(NULL), "the same start 5 more times\n"));
    start(CRAFT_START_WATCHDOG, 0, 0);
    CHECK(strstr(ask(NULL), "wifi lost 0 0\n") && lines_with("start: the watchdog") == 2);

    // A new version is an entry, once
    version_now = "1.20.3";
    start(CRAFT_START_ASKED, 0, 0);
    start(CRAFT_START_PIN, 0, 0);
    CHECK(strstr(ask(NULL), "version 1.20.3\n") && lines_with("version 1.20.3") == 1);

    // Cleared: the numbers go on
    uint32_t before = next;
    said[0] = 0;
    craft_log_command("clear", false);
    CHECK(!strncmp(said, "error", 5) && next == before);
    CHECK(!strcmp(ask("clear"), "ok\n") && next > before);
    CHECK(strstr(ask("0"), "the log was cleared\n") && lines_with("\n") == 3 && !strstr(said, "start:"));

    // Power off: gone from RAM, not from flash
    craft_log(CRAFT_LOG_OWN + 1, 41, 0);
    start(CRAFT_START_POWER, 0, 0);
    run(1000);
    CHECK(!strstr(ask(NULL), "door 41") == (CRAFT_LOG == CRAFT_LOG_RAM) && strstr(said, "start: power on\n"));

    // Round and round: the newest are there, in order, each once
    for (uint32_t i = 0; i < 1000; i++) {
        craft_log(CRAFT_LOG_OWN + 1, i, i * 3);
        if (rand() % 7 == 0) start(rand() % 2 ? CRAFT_START_PIN : CRAFT_START_WATCHDOG, 0, 0);
        uint32_t n = first(), have = 0, want = i;
        entry_t e;
        CHECK(i < 60 || next - n >= (CRAFT_LOG == CRAFT_LOG_RAM ? CRAFT_LOG_ENTRIES : 30));
        for (uint32_t k = next; k > n;) {
            if (!entry(--k, &e)) CHECK(!"every entry is whole");
            else if (e.type == CRAFT_LOG_OWN + 1 && have < 20) { CHECK(e.a == want && e.b == want * 3); want--; have++; }
            if (want > i) break;
        }
        CHECK(have);
    }

#if CRAFT_LOG == CRAFT_LOG_FLASH
    // A supply that comes and goes within a second writes nothing
    long e0 = erases;
    before = next;
    for (int i = 0; i < 1000; i++) { start(CRAFT_START_POWER, 0, 0); run(300); }
    CHECK(erases == e0 && next == before);

    // The power goes at any write or erase: what was written before is there, nothing false is, and the log goes on
    uint32_t i = 5000, done = i - 1;
    for (int round = 0; round < 20000; round++) {
        left = 1 + rand() % 40;
        while (left) {
            craft_log(CRAFT_LOG_OWN + 1, i, i * 3);
            if (left) done = i;
            i++;
        }
        left = -1;
        start(CRAFT_START_POWER, 0, 0);
        CHECK(ready);
        bool found = done < 5000;
        uint32_t newer = 0xffffffff;
        entry_t e;
        for (uint32_t k = next, n = first(); k > n;) {
            if (!entry(--k, &e)) continue;
            if (e.type != CRAFT_LOG_OWN + 1) { CHECK(e.type <= CRAFT_LOG_CLEARED); continue; }
            if (e.b != e.a * 3 || e.a >= newer) { printf("round %d: %u after %u\n", round, e.a, newer); return 1; }
            newer = e.a;
            if (e.a == done) found = true;
        }
        CHECK(found);
    }
    // No flash to use (a program run from RAM), and one that takes nothing more
    present = false;
    start(CRAFT_START_PIN, 0, 0);
    craft_log(CRAFT_LOG_OWN, 0, 0);
    CHECK(!strcmp(ask(NULL), "log: not in use\n") && !strncmp(ask("clear"), "error", 5));
    present = true;
    start(CRAFT_START_PIN, 0, 0);
    left = 0;
    for (int k = 0; k < 100; k++) craft_log(CRAFT_LOG_OWN, 0, 0);
    left = -1;
    start(CRAFT_START_PIN, 0, 0);
    CHECK(ready);
#else
    // Whatever the RAM holds without a power on being seen, nothing false is listed for it
    for (int k = 0; k < 100000; k++) {
        lose_ram();
        start(CRAFT_START_PIN, 0, 0);
        if (next != 2) { printf("garbage taken for a log\n"); return 1; }
    }
#endif
    puts(bad ? "log: failed" : "log in " PLACE ": all good");
    return bad;
}
