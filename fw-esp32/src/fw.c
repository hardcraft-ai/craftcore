// SPDX-License-Identifier: Apache-2.0
// ++fw on an ESP32: the same conversation as on a Pico (fw-pico/src/fw.c), over ESP-IDF's own two places for the program
// and its bootloader, which takes the previous program back if the new one is not confirmed.
#include "fw.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "craft.h"
#include "esp_app_desc.h"
#include "esp_image_format.h"
#include "esp_ota_ops.h"
#include "esp_task_wdt.h"
#include "mbedtls/base64.h"
#include "mbedtls/sha256.h"
#include "platform.h"

#define TRIAL_MS 300000u        // an unconfirmed program is given this long before the previous one comes back

static struct {
    bool receiving, staged;
    uint32_t size, received;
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
    rx.received = 0;
    mbedtls_sha256_init(&rx.sha);
    mbedtls_sha256_starts(&rx.sha, 0);
    rx.receiving = true;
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
    if (!n || at != rx.received || rx.received + n > rx.size) {
        snprintf(b, sizeof b, "error: fw expected %lu\n", (unsigned long)rx.received);     // the sender continues from here
        reply(b);
        return;
    }
    if (esp_ota_write(rx.ota, chunk, n) != ESP_OK) { drop(); reply("error: fw flash\n"); return; }
    mbedtls_sha256_update(&rx.sha, chunk, n);
    rx.received += n;
    snprintf(b, sizeof b, "ok %lu\n", (unsigned long)rx.received);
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
    } else reply("error: fw status | verify | begin | data | end | install | confirm\n");
}

void fw_poll(void) {
    static bool trial = true;           // asked of the flash until it is over
    if (restart_at && (int32_t)(craft_ms() - restart_at) >= 0) craft_platform_reboot();
    if (trial && craft_ms() > TRIAL_MS) {
        trial = false;
        if (on_trial()) esp_ota_mark_app_invalid_rollback_and_reboot();
    }
}
