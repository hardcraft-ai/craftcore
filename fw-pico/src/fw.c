// SPDX-License-Identifier: Apache-2.0
#include "fw.h"

#if CRAFT_BOOTLOADER

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hardware/flash.h"
#include "hardware/structs/watchdog.h"
#include "hardware/watchdog.h"
#include "delta.h"
#include "layout.h"
#include "pico/flash.h"
#include "pico/stdlib.h"
#include "platform.h"
#include "sha256.h"

#define DELTA_ROOM (2u * SECTOR)  // written for one line of a difference at most: a reply comes in time, whatever is copied
#define TRIAL_MS 300000u        // an unconfirmed image is given this long before the previous one comes back

static struct {
    bool receiving;
    uint32_t size, received;
    uint32_t delta_size, delta_taken;       // a difference from the running program is received: its bytes, 0 = the image itself
    craft_delta_t delta;
    uint8_t sha256[32];
    char version[24];
} rx;
static uint8_t sector[SECTOR];
static uint32_t restart_at;     // ms since boot, 0 = no restart pending

static inline const uint8_t *flash(uint32_t offset) { return (const uint8_t *)(XIP_BASE + offset); }
static inline bool flag(unsigned f) { return flash(JOURNAL + J_FLAGS)[f] != 0xff; }
// The flags mean something only under a valid header (see journal_pairs in the bootloader)
static bool journal_valid(void) {
    const journal_header_t *h = (const journal_header_t *)flash(JOURNAL + J_HEADER);
    return h->magic == JOURNAL_MAGIC && h->crc == crc32((const uint8_t *)h, offsetof(journal_header_t, crc));
}
static bool on_trial(void) { return journal_valid() && flag(F_SWAP_DONE) && flag(F_TRIAL) && !flag(F_CONFIRM) && !flag(F_REVERT_START); }
static uint32_t now_ms(void) { return to_ms_since_boot(get_absolute_time()); }

static const manifest_t *manifest(uint32_t slot) {
    const manifest_t *m = (const manifest_t *)flash(slot + MANIFEST_OFFSET);
    if (m->magic != MANIFEST_MAGIC || m->size == 0 || m->size > IMAGE_MAX) return NULL;
    if (crc32((const uint8_t *)m, offsetof(manifest_t, crc)) != m->crc) return NULL;
    return m;
}

// ---- Flash, with interrupts and the other core held off by flash_safe_execute ----

typedef struct { uint32_t offset; const uint8_t *data; size_t n; bool erase; } flash_job_t;

static void flash_job(void *param) {
    const flash_job_t *j = param;
    if (j->erase) flash_range_erase(j->offset, SECTOR);
    if (j->n) flash_range_program(j->offset, j->data, j->n);
}

static bool write_sector(uint32_t offset, const uint8_t *data) {
    if (memcmp(flash(offset), data, SECTOR) == 0) return true;      // there already, from an earlier try
    flash_job_t j = { offset, data, SECTOR, true };
    return flash_safe_execute(flash_job, &j, 1000) == PICO_OK && memcmp(flash(offset), data, SECTOR) == 0;
}

static bool erase_sector(uint32_t offset) {
    flash_job_t j = { offset, NULL, 0, true };
    return flash_safe_execute(flash_job, &j, 1000) == PICO_OK;
}

// Makes the journal header unreadable, so that nothing in a half erased journal can be taken for a running exchange
static bool spoil_journal(void) {
    static uint8_t page[FLASH_PAGE_SIZE];
    memset(page, 0, sizeof page);
    flash_job_t j = { JOURNAL + J_HEADER, page, sizeof page, false };
    return flash_safe_execute(flash_job, &j, 1000) == PICO_OK && !journal_valid();
}

static bool set_flag(unsigned f) {
    static uint8_t page[FLASH_PAGE_SIZE];
    memset(page, 0xff, sizeof page);
    page[f] = 0;
    flash_job_t j = { JOURNAL + J_FLAGS, page, sizeof page, false };
    return flash_safe_execute(flash_job, &j, 1000) == PICO_OK && flag(f);
}

// ---- Parsing ----

static int hex_digit(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

static int base64_value(char c) {
    return c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
}

// Decodes base64 (padding optional) into out, at most max bytes. Returns the length, or -1 for a malformed string.
static int base64_decode(const char *s, uint8_t *out, int max) {
    uint32_t acc = 0;
    int bits = 0, n = 0;
    for (; *s && *s != '='; s++) {
        int v = base64_value(*s);
        if (v < 0) return -1;
        acc = acc << 6 | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            if (n >= max) return -1;
            bits -= 8;
            out[n++] = (uint8_t)(acc >> bits);
        }
    }
    return n;
}

// Next word of a line, copied into buf; returns the rest of the line or NULL when there was no word
static const char *word(const char *s, char *buf, size_t size) {
    if (!s) return NULL;
    while (*s == ' ') s++;
    if (!*s) return NULL;
    size_t n = 0;
    while (*s && *s != ' ') { if (n + 1 < size) buf[n++] = *s; s++; }
    buf[n] = 0;
    return s;
}

// ---- Commands ----

static const char *state_name(void) {
    if (on_trial()) return "trial";
    if (flag(F_REJECTED)) return "rejected";
    if (!journal_valid()) return "normal";
    if (flag(F_REVERT_DONE)) return "reverted";
    if (flag(F_CONFIRM)) return "confirmed";
    return "normal";
}

static void status(void (*reply)(const char *)) {
    char b[200], boot[17] = "";
    const manifest_t *staged = manifest(SLOT_B);
    memcpy(boot, flash(BOOT_VERSION_AT), 16);
    int n = snprintf(b, sizeof b, "fw-pico " CRAFT_VERSION " (" CRAFT_TARGET "), boot %s, %s", boot[0] && (uint8_t)boot[0] != 0xff ? boot : "none", state_name());
#if CRAFT_BOOT_TEST
    n += snprintf(b + n, sizeof b - (size_t)n, ", starts %lu points %lu", (unsigned long)watchdog_hw->scratch[2], (unsigned long)watchdog_hw->scratch[3]);
#endif
    if (on_trial()) n += snprintf(b + n, sizeof b - (size_t)n, " %lu s left", (unsigned long)((TRIAL_MS - (now_ms() < TRIAL_MS ? now_ms() : TRIAL_MS)) / 1000));
    if (rx.receiving) snprintf(b + n, sizeof b - (size_t)n, ", receiving %lu/%lu\n", (unsigned long)rx.received, (unsigned long)rx.size);
    else if (staged) snprintf(b + n, sizeof b - (size_t)n, ", slot B: %.24s (%.16s)\n", staged->version, staged->target);
    else snprintf(b + n, sizeof b - (size_t)n, ", slot B: empty\n");
    reply(b);
}

static bool slot_matches(uint32_t slot, const manifest_t *m) {
    sha256_t s;
    uint8_t digest[32];
    sha256_init(&s);
    for (uint32_t at = 0; at < m->size; at += SECTOR) {
        sha256_update(&s, flash(slot + at), m->size - at < SECTOR ? m->size - at : SECTOR);
        watchdog_update();
    }
    sha256_final(&s, digest);
    return memcmp(digest, m->sha256, sizeof digest) == 0;
}

// Checks both slots against their manifests: "A ok 0.3.0, B ok 0.2.9"
static void verify(void (*reply)(const char *)) {
    char b[120];
    int n = 0;
    for (int i = 0; i < 2; i++) {
        const manifest_t *m = manifest(i ? SLOT_B : SLOT_A);
        n += snprintf(b + n, sizeof b - (size_t)n, "%s%c %s%s%.24s", i ? ", " : "", 'A' + i,
                      !m ? "no manifest" : slot_matches(i ? SLOT_B : SLOT_A, m) ? "ok" : "DAMAGED", m ? " " : "", m ? m->version : "");
    }
    snprintf(b + n, sizeof b - (size_t)n, "\n");
    reply(b);
}

static void begin(const char *a, void (*reply)(const char *)) {
    char size[12], sha[65], target[17], version[24];
    a = word(a, size, sizeof size);
    a = word(a, sha, sizeof sha);
    a = word(a, target, sizeof target);
    a = word(a, version, sizeof version);
    if (!a || strlen(sha) != 64) { reply("error: fw begin <size> <sha256> <target> <version>\n"); return; }
    if (flash(BOOT_VERSION_AT)[0] == 0xff) { reply("error: fw this board has no update bootloader, flash the full image over USB (BOOTSEL)\n"); return; }
    if (on_trial()) { reply("error: fw the running image is on trial, confirm it first\n"); return; }
    if (strcmp(target, CRAFT_TARGET) != 0) { reply("error: fw image is for another board, this is " CRAFT_TARGET "\n"); return; }
    uint32_t n = (uint32_t)strtoul(size, NULL, 10);
    if (n == 0 || n > IMAGE_MAX) { reply("error: fw image does not fit\n"); return; }
    for (int i = 0; i < 32; i++) {
        int h = hex_digit(sha[2 * i]), l = hex_digit(sha[2 * i + 1]);
        if (h < 0 || l < 0) { reply("error: fw bad sha256\n"); return; }
        rx.sha256[i] = (uint8_t)(h << 4 | l);
    }
    // Both slots are at rest here, so the journal of the previous update can go: header first, then the manifest of
    // slot B, so that a half received image is never taken for a whole one, then the journal itself.
    if (!spoil_journal() || !erase_sector(SLOT_B + MANIFEST_OFFSET) || !erase_sector(JOURNAL)) { reply("error: fw flash\n"); return; }
    rx.size = n;
    rx.received = rx.delta_size = 0;
    memset(rx.version, 0, sizeof rx.version);
    memcpy(rx.version, version, strlen(version));       // word() kept it shorter than the buffer
    rx.receiving = true;
    reply("ok 0\n");
}

// The image's next bytes: into slot B, a sector at a time
static bool take(const uint8_t *p, size_t n) {
    while (n--) {
        sector[rx.received++ % SECTOR] = *p++;
        if (rx.received % SECTOR == 0 || rx.received == rx.size) {
            uint32_t start = (rx.received - 1) / SECTOR * SECTOR, used = rx.received - start;
            memset(sector + used, 0xff, SECTOR - used);
            if (!write_sector(SLOT_B + start, sector)) return false;
        }
    }
    return true;
}

static bool running(uint32_t at, uint8_t *to, size_t n) { memcpy(to, flash(SLOT_A + at), n); return true; }

// "++fw base": the program that runs, as a difference is made from it
static void base(void (*reply)(const char *)) {
    const manifest_t *m = manifest(SLOT_A);
    char b[96];
    if (!m) { reply("error: fw no manifest\n"); return; }
    int n = snprintf(b, sizeof b, "ok %lu ", (unsigned long)m->size);
    for (int i = 0; i < 32; i++) n += snprintf(b + n, sizeof b - (size_t)n, "%02x", m->sha256[i]);
    snprintf(b + n, sizeof b - (size_t)n, "\n");
    reply(b);
}

// "++fw delta <bytes>", between begin and the first data: what comes is the difference (common/delta.h). Its offsets
// are then in the difference. What it makes is checked against begin's SHA-256 as any image is.
static void delta(const char *a, void (*reply)(const char *)) {
    char size[12];
    const manifest_t *m = manifest(SLOT_A);
    uint32_t n = word(a, size, sizeof size) ? (uint32_t)strtoul(size, NULL, 10) : 0;
    if (!n) { reply("error: fw delta <bytes>\n"); return; }
    if (!rx.receiving || rx.received || (rx.delta_size && rx.delta_taken)) { reply("error: fw begin first\n"); return; }
    if (!m) { reply("error: fw no manifest\n"); return; }
    rx.delta_size = n;
    rx.delta_taken = 0;
    rx.delta = (craft_delta_t){ .size = rx.size, .old_size = m->size, .read = running, .write = take };
    reply("ok 0\n");
}

static void data(const char *a, void (*reply)(const char *)) {
    char offset[12], b[48];
    static uint8_t chunk[384];
    a = word(a, offset, sizeof offset);
    if (!rx.receiving || !a) { reply("error: fw begin first\n"); return; }
    while (*a == ' ') a++;
    int n = base64_decode(a, chunk, sizeof chunk);
    uint32_t at = (uint32_t)strtoul(offset, NULL, 10);
    uint32_t *got = rx.delta_size ? &rx.delta_taken : &rx.received, all = rx.delta_size ? rx.delta_size : rx.size;
    if (n <= 0 || at != *got || (uint32_t)n > all - *got) {
        snprintf(b, sizeof b, "error: fw expected %lu\n", (unsigned long)*got);     // the sender continues from here
        reply(b);
        return;
    }
    if (rx.delta_size) {
        // It may take less than it was given, or nothing, while it copies: the sender goes on from what the reply says
        int taken = craft_delta_take(&rx.delta, chunk, (size_t)n, DELTA_ROOM);
        if (taken >= 0) rx.delta_taken += (uint32_t)taken;
        if (taken < 0 || (rx.received == rx.size && rx.delta_taken != rx.delta_size)) { rx.receiving = false; reply("error: fw delta does not fit\n"); return; }
    } else if (!take(chunk, (size_t)n)) { rx.receiving = false; reply("error: fw flash\n"); return; }
    snprintf(b, sizeof b, "ok %lu\n", (unsigned long)*got);
    reply(b);
}

static void end(void (*reply)(const char *)) {
    if (!rx.receiving) {        // asked again after a lost reply: the answer is the same
        const manifest_t *staged = manifest(SLOT_B);
        if (staged && rx.size && memcmp(staged->sha256, rx.sha256, sizeof rx.sha256) == 0) reply("ok staged\n");
        else reply("error: fw image incomplete\n");
        return;
    }
    if (rx.received != rx.size) { reply("error: fw image incomplete\n"); return; }
    rx.receiving = false;
    manifest_t m = { .magic = MANIFEST_MAGIC, .size = rx.size };
    memcpy(m.sha256, rx.sha256, sizeof m.sha256);
    if (!slot_matches(SLOT_B, &m)) { reply("error: fw checksum does not match\n"); return; }
    memcpy(m.version, rx.version, sizeof m.version);
    strncpy(m.target, CRAFT_TARGET, sizeof m.target - 1);
    m.crc = crc32((const uint8_t *)&m, offsetof(manifest_t, crc));
    memset(sector, 0xff, SECTOR);
    memcpy(sector, &m, sizeof m);
    if (!write_sector(SLOT_B + MANIFEST_OFFSET, sector)) { reply("error: fw flash\n"); return; }
    reply("ok staged\n");
}

void fw_command(const char *a, bool trusted, void (*reply)(const char *)) {
    char cmd[12];
    const char *rest = word(a, cmd, sizeof cmd);
    if (!rest || strcmp(cmd, "status") == 0) { status(reply); return; }
    if (strcmp(cmd, "verify") == 0) { verify(reply); return; }
    if (!trusted) { reply("error: firmware can only be changed over USB or Bluetooth\n"); return; }
    if (strcmp(cmd, "begin") == 0) begin(rest, reply);
    else if (strcmp(cmd, "base") == 0) base(reply);
    else if (strcmp(cmd, "delta") == 0) delta(rest, reply);
    else if (strcmp(cmd, "data") == 0) data(rest, reply);
    else if (strcmp(cmd, "end") == 0) end(reply);
    else if (strcmp(cmd, "install") == 0) {
        if (restart_at) { reply("ok restarting\n"); return; }      // asked again after a lost reply
        if (rx.receiving || !manifest(SLOT_B) || flag(F_REQUEST)) { reply("error: fw nothing staged\n"); return; }
#if CRAFT_BOOT_TEST
        char n[12];
        if (word(rest, n, sizeof n)) { watchdog_hw->scratch[1] = (uint32_t)strtoul(n, NULL, 10); watchdog_hw->scratch[0] = TEST_MAGIC; }
#endif
        if (!set_flag(F_REQUEST)) { reply("error: fw flash\n"); return; }
        reply("ok restarting\n");
        restart_at = now_ms() + 300;
    } else if (strcmp(cmd, "confirm") == 0) {
        if (on_trial() && !set_flag(F_CONFIRM)) { reply("error: fw flash\n"); return; }
        reply("ok confirmed\n");
#if CRAFT_BOOT_TEST
    } else if (strcmp(cmd, "peek") == 0) {      // 32 bytes of flash at an offset, in hex
        char n[12], b[80];
        if (!word(rest, n, sizeof n)) return;
        const uint8_t *p = flash((uint32_t)strtoul(n, NULL, 0));
        for (int i = 0; i < 32; i++) snprintf(b + 2 * i, 3, "%02x", p[i]);
        strcat(b, "\n");
        reply(b);
    } else if (strcmp(cmd, "revert") == 0) {    // restart without confirming, with a fault injected into the way back
        char n[12];
        if (word(rest, n, sizeof n)) { watchdog_hw->scratch[1] = (uint32_t)strtoul(n, NULL, 10); watchdog_hw->scratch[0] = TEST_MAGIC; }
        reply("ok restarting\n");
        restart_at = now_ms() + 300;
#endif
    } else reply("error: fw status | verify | base | begin | delta | data | end | install | confirm\n");
}

void fw_poll(void) {
    uint32_t t = now_ms();
    if (!restart_at && on_trial() && t > TRIAL_MS) restart_at = t;     // nobody confirmed: back to the previous image
    if (restart_at && t >= restart_at) {
        craft_platform_reboot();
    }
}

#else   // boards without the update bootloader (an RP2350 on its RISC-V cores)

void fw_command(const char *args, bool trusted, void (*reply)(const char *)) {
    reply("fw-pico " CRAFT_VERSION " (" CRAFT_TARGET "), no update path on this board yet: install the image over USB (BOOTSEL)\n");
}

void fw_poll(void) {}

#endif
