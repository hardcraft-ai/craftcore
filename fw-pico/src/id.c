// SPDX-License-Identifier: Apache-2.0
#include "id.h"

#include <stdio.h>

#include "craft.h"
#include "pico/unique_id.h"

int id_line(char *buf, size_t n) {
    return snprintf(buf, n, "%s, serial %s, fw-pico " CRAFT_VERSION "\n", id_name(), id_serial());
}

const char *id_serial(void) {
    static char serial[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];
    if (!serial[0]) pico_get_unique_board_id_string(serial, sizeof serial);
    return serial;
}

static unsigned digits(void) {
    pico_unique_board_id_t id;
    pico_get_unique_board_id(&id);
    uint32_t h = 2166136261u;       // FNV-1a over all eight bytes: boards of one batch differ in only a few of them
    for (int i = 0; i < PICO_UNIQUE_BOARD_ID_SIZE_BYTES; i++) h = (h ^ id.id[i]) * 16777619u;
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
