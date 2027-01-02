// SPDX-License-Identifier: Apache-2.0
// ++fw on an ESP32: the same conversation as on a Pico (fw-pico/src/fw.c), over ESP-IDF's own two places for the program
// and its bootloader, which takes the previous program back if the new one is not confirmed.
#include "fw.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "craft.h"
#include "delta.h"
#include "esp_app_desc.h"
#include "esp_image_format.h"
#include "esp_ota_ops.h"
#include "esp_task_wdt.h"
#include "mbedtls/base64.h"
#include "mbedtls/sha256.h"
#include "platform.h"

#define DELTA_ROOM 8192u        // written for one line of a difference at most: a reply comes in time, whatever is copied
#define TRIAL_MS 300000u        // an unconfirmed program is given this long before the previous one comes back

static struct {
    bool receiving, staged;
    uint32_t size, received;
    uint32_t delta_size, delta_taken;       // a difference from the running program is received: its bytes, 0 = the image itself
    craft_delta_t delta;
    uint8_t made[1024];                     // what the difference made and the flash does not have yet
    uint8_t want[32];
    const esp_partition_t *to;
    esp_ota_handle_t ota;
    mbedtls_sha256_context sha;
} rx;
static uint32_t restart_at;     // craft_ms(), 0: none asked for

static bool on_trial(void) {
    esp_ota_img_states_t s;
    return esp_ota_get_state_partition(esp_ota_get_running_partition(), &s) == ESP_OK && s == ESP_OTA_IMG_PENDING_VERIFY;
}

static char slot_name(const esp_partition_t *p) { return p->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0 ? 'A' : 'B'; }

static void status(void (*reply)(const char *)) {
    char b[200];
    const esp_partition_t *now = esp_ota_get_running_partition(), *other = esp_ota_get_next_update_partition(NULL);
    esp_ota_img_states_t s = ESP_OTA_IMG_UNDEFINED;
    esp_app_desc_t d;
    esp_ota_get_state_partition(now, &s);
    const char *state = s == ESP_OTA_IMG_PENDING_VERIFY ? "trial" : esp_ota_get_last_invalid_partition() ? "reverted"
                        : s == ESP_OTA_IMG_VALID ? "confirmed" : "normal";
    int n = snprintf(b, sizeof b, CRAFT_FW " " CRAFT_VERSION " (" CRAFT_TARGET "), slot %c, %s", slot_name(now), state);
    if (s == ESP_OTA_IMG_PENDING_VERIFY)
        n += snprintf(b + n, sizeof b - (size_t)n, " %lu s left", (unsigned long)(craft_ms() < TRIAL_MS ? (TRIAL_MS - craft_ms()) / 1000 : 0));
    if (rx.receiving) snprintf(b + n, sizeof b - (size_t)n, ", receiving %lu/%lu\n", (unsigned long)rx.received, (unsigned long)rx.size);
    else if (esp_ota_get_partition_description(other, &d) == ESP_OK) snprintf(b + n, sizeof b - (size_t)n, ", slot %c: %.24s\n", slot_name(other), d.version);
    else snprintf(b + n, sizeof b - (size_t)n, ", slot %c: empty\n", slot_name(other));
    reply(b);
}

static void verify(void (*reply)(const char *)) {       // "A ok 0.3.0, B ok 0.2.9": their own checksums
    char b[120];
    int n = 0;
    for (int i = 0; i < 2; i++) {
        const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0 + i, NULL);
        const esp_partition_pos_t at = { .offset = p->address, .size = p->size };
        esp_image_metadata_t m;
        esp_app_desc_t d;
        bool there = esp_ota_get_partition_description(p, &d) == ESP_OK;
        n += snprintf(b + n, sizeof b - (size_t)n, "%s%c %s%s%.24s", i ? ", " : "", 'A' + i, !there ? "empty"
                      : esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &at, &m) == ESP_OK ? "ok" : "DAMAGED", there ? " " : "", there ? d.version : "");
        esp_task_wdt_reset();
    }
    snprintf(b + n, sizeof b - (size_t)n, "\n");
    reply(b);
}

static void drop(void) {
    if (!rx.receiving) return;
    esp_ota_abort(rx.ota);
    mbedtls_sha256_free(&rx.sha);
    rx.receiving = false;
}

static void begin(const char *a, void (*reply)(const char *)) {
    char sha[65], target[17], version[25];
    unsigned long size;
    if (sscanf(a, "%lu %64s %16s %24s", &size, sha, target, version) != 4 || strlen(sha) != 64) {
        reply("error: fw begin <size> <sha256> <target> <version>\n");
        return;
    }
    if (on_trial()) { reply("error: fw the running image is on trial, confirm it first\n"); return; }
    if (strcmp(target, CRAFT_TARGET) != 0) { reply("error: fw image is for another board, this is " CRAFT_TARGET "\n"); return; }
    uint8_t want[32];
    for (int i = 0; i < 32; i++) {
        char two[3] = { sha[2 * i], sha[2 * i + 1], 0 }, *end;
        want[i] = (uint8_t)strtoul(two, &end, 16);
        if (*end) { reply("error: fw bad sha256\n"); return; }
    }
    drop();
    rx.staged = false;
    rx.to = esp_ota_get_next_update_partition(NULL);
    if (!size || size > rx.to->size) { reply("error: fw image does not fit\n"); return; }
    if (esp_ota_begin(rx.to, OTA_WITH_SEQUENTIAL_WRITES, &rx.ota) != ESP_OK) { reply("error: fw flash\n"); return; }
    memcpy(rx.want, want, sizeof want);
    rx.size = size;
    rx.received = rx.delta_size = 0;
    mbedtls_sha256_init(&rx.sha);
    mbedtls_sha256_starts(&rx.sha, 0);
    rx.receiving = true;
    reply("ok 0\n");
}

static bool take(const uint8_t *p, size_t n) {
    if (esp_ota_write(rx.ota, p, n) != ESP_OK) return false;
    mbedtls_sha256_update(&rx.sha, p, n);
    return true;
}

// What a difference makes comes in small pieces: to the flash a kilobyte at a time
static bool made(const uint8_t *p, size_t n) {
    while (n--) {
        rx.made[rx.received++ % sizeof rx.made] = *p++;
        const size_t full = rx.received % sizeof rx.made;
        if ((!full || rx.received == rx.size) && !take(rx.made, full ? full : sizeof rx.made)) return false;
    }
    return true;
}

static bool running(uint32_t at, uint8_t *to, size_t n) {
    return esp_partition_read(esp_ota_get_running_partition(), at, to, n) == ESP_OK;
}

// Bytes of the program that runs, as its .fw file has them; 0 if that cannot be told
static uint32_t running_size(void) {
    const esp_partition_t *p = esp_ota_get_running_partition();
    const esp_partition_pos_t at = { .offset = p->address, .size = p->size };
    esp_image_metadata_t m;
    return esp_image_get_metadata(&at, &m) == ESP_OK ? m.image_len : 0;
}

// "++fw base": the program that runs, as a difference is made from it
static void base(void (*reply)(const char *)) {
    const uint32_t size = running_size();
    uint8_t part[256], sum[32];
    char b[96];
    mbedtls_sha256_context sha;
    bool ok = size != 0;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    for (uint32_t at = 0; ok && at < size; at += sizeof part) {
        const size_t n = size - at < sizeof part ? size - at : sizeof part;
        ok = running(at, part, n);
        mbedtls_sha256_update(&sha, part, n);
    }
    mbedtls_sha256_finish(&sha, sum);
    mbedtls_sha256_free(&sha);
    esp_task_wdt_reset();
    if (!ok) { reply("error: fw flash\n"); return; }
    int n = snprintf(b, sizeof b, "ok %lu ", (unsigned long)size);
    for (int i = 0; i < 32; i++) n += snprintf(b + n, sizeof b - (size_t)n, "%02x", sum[i]);
    snprintf(b + n, sizeof b - (size_t)n, "\n");
    reply(b);
}

// "++fw delta <bytes>", between begin and the first data: what comes is the difference (common/delta.h). Its offsets
// are then in the difference. What it makes is checked against begin's SHA-256 as any image is.
static void delta(const char *a, void (*reply)(const char *)) {
    const uint32_t n = (uint32_t)strtoul(a, NULL, 10), old = running_size();
    if (!n) { reply("error: fw delta <bytes>\n"); return; }
    if (!rx.receiving || rx.received || (rx.delta_size && rx.delta_taken)) { reply("error: fw begin first\n"); return; }
    if (!old) { reply("error: fw flash\n"); return; }
    rx.delta_size = n;
    rx.delta_taken = 0;
    rx.delta = (craft_delta_t){ .size = rx.size, .old_size = old, .read = running, .write = made };
    reply("ok 0\n");
}

static void data(const char *a, void (*reply)(const char *)) {
    char b[48], *text;
    static uint8_t chunk[384];
    size_t n = 0;
    if (!rx.receiving) { reply("error: fw begin first\n"); return; }
    uint32_t at = (uint32_t)strtoul(a, &text, 10);
    while (*text == ' ') text++;
    if (mbedtls_base64_decode(chunk, sizeof chunk, &n, (const uint8_t *)text, strlen(text)) != 0) n = 0;
    uint32_t *got = rx.delta_size ? &rx.delta_taken : &rx.received, all = rx.delta_size ? rx.delta_size : rx.size;
    if (!n || at != *got || n > all - *got) {
        snprintf(b, sizeof b, "error: fw expected %lu\n", (unsigned long)*got);     // the sender continues from here
        reply(b);
        return;
    }
    if (rx.delta_size) {
        // It may take less than it was given, or nothing, while it copies: the sender goes on from what the reply says
        const int taken = craft_delta_take(&rx.delta, chunk, n, DELTA_ROOM);
        if (taken >= 0) rx.delta_taken += (uint32_t)taken;
        if (taken < 0 || (rx.received == rx.size && rx.delta_taken != rx.delta_size)) { drop(); reply("error: fw delta does not fit\n"); return; }
    } else {
        if (!take(chunk, n)) { drop(); reply("error: fw flash\n"); return; }
        rx.received += n;
    }
    snprintf(b, sizeof b, "ok %lu\n", (unsigned long)*got);
    reply(b);
}

static void end(void (*reply)(const char *)) {
    uint8_t got[32];
    if (!rx.receiving) { reply(rx.staged ? "ok staged\n" : "error: fw image incomplete\n"); return; }  // asked again
    if (rx.received != rx.size) { reply("error: fw image incomplete\n"); return; }
    mbedtls_sha256_finish(&rx.sha, got);
    if (memcmp(got, rx.want, sizeof got) != 0) { drop(); reply("error: fw checksum does not match\n"); return; }
    mbedtls_sha256_free(&rx.sha);
    rx.receiving = false;
    if (esp_ota_end(rx.ota) != ESP_OK) { reply("error: fw not a program for this chip\n"); return; }
    rx.staged = true;
    reply("ok staged\n");
}

void fw_command(const char *a, bool trusted, void (*reply)(const char *)) {
    char cmd[12] = "";
    int used = 0;
    if (!a || sscanf(a, "%11s %n", cmd, &used) < 1 || strcmp(cmd, "status") == 0) { status(reply); return; }
    const char *rest = a + (used ? used : (int)strlen(a));
    if (strcmp(cmd, "verify") == 0) { verify(reply); return; }
    if (!trusted) { reply("error: firmware can only be changed over USB or Bluetooth\n"); return; }
    if (strcmp(cmd, "begin") == 0) begin(rest, reply);
    else if (strcmp(cmd, "base") == 0) base(reply);
    else if (strcmp(cmd, "delta") == 0) delta(rest, reply);
    else if (strcmp(cmd, "data") == 0) data(rest, reply);
    else if (strcmp(cmd, "end") == 0) end(reply);
    else if (strcmp(cmd, "install") == 0) {
        if (restart_at) { reply("ok restarting\n"); return; }       // asked again after a lost reply
        if (!rx.staged) { reply("error: fw nothing staged\n"); return; }
        if (esp_ota_set_boot_partition(rx.to) != ESP_OK) { reply("error: fw flash\n"); return; }
        reply("ok restarting\n");
        restart_at = craft_ms() + 300;
    } else if (strcmp(cmd, "confirm") == 0) {
        if (on_trial() && esp_ota_mark_app_valid_cancel_rollback() != ESP_OK) { reply("error: fw flash\n"); return; }
        reply("ok confirmed\n");
    } else reply("error: fw status | verify | base | begin | delta | data | end | install | confirm\n");
}

void fw_poll(void) {
    static bool trial = true;           // asked of the flash until it is over
    if (restart_at && (int32_t)(craft_ms() - restart_at) >= 0) craft_platform_reboot();
    if (trial && craft_ms() > TRIAL_MS) {
        trial = false;
        if (on_trial()) esp_ota_mark_app_invalid_rollback_and_reboot();
    }
}
