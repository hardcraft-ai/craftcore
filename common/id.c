// SPDX-License-Identifier: Apache-2.0
#include "id.h"

#include <stdint.h>
#include <stdio.h>

#include "craft.h"
#include "platform.h"

int id_line(char *buf, size_t n) {
    const int len = snprintf(buf, n, "%s, serial %s, " CRAFT_FW " " CRAFT_VERSION CRAFT_FOR "\n", id_name(), id_serial());
    return len < (int)n ? len : (int)n - 1;       // what is in buf: it is sent as it is
}

// The chip's unique id; at most 16 bytes are used
static size_t uid(uint8_t *b) { return craft_platform_uid(b, 16); }

const char *id_serial(void) {
    static char serial[33];
    if (!serial[0]) {
        uint8_t b[16];
        size_t n = uid(b);
        for (size_t i = 0; i < n; i++) snprintf(serial + 2 * i, 3, "%02X", b[i]);
    }
    return serial;
}

static unsigned digits(void) {
    uint8_t b[16];
    size_t n = uid(b);
    uint32_t h = 2166136261u;       // FNV-1a over all the bytes: boards of one batch differ in only a few of them
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
    return (unsigned)(h & 0xffffff);
}

const char *id_name(void) {
    static char name[32];
    if (!name[0]) snprintf(name, sizeof name, "%.20s-%06x", craft_device()->name, digits());
    return name;
}

const char *id_ble_name(void) {
    static char name[32];
    if (!name[0]) snprintf(name, sizeof name, "%.20s-%06x", craft_device()->title, digits());
    return name;
}

const char *craft_board(void) {
#ifdef CRAFT_TARGET
    return CRAFT_TARGET;
#else
    return "";
#endif
}
