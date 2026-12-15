// SPDX-License-Identifier: Apache-2.0
// tilt: an application as a module. The LED lights when the board is tilted more than about 45 degrees from lying face
// up, and each change is told on the link it was loaded from. It needs a module that gives accel_read().
#include "mod.h"

bool accel_read(int mg[3]);

static craft_link_t link;
static uint32_t at;
static int was = -1;

static int init(const char *args) {
    (void)args;
    link = craft_link();
    at = craft_ms();
    return 0;
}

static void done(void) { craft_led(false); }

static void poll(void) {
    int v[3];
    if (craft_ms() - at < 100) return;
    at = craft_ms();
    if (!accel_read(v)) return;
    int tilted = v[2] < 650 ? 1 : v[2] > 750 ? 0 : was;             // cos 45° is 707; the gap keeps it from flickering
    if (tilted == was) return;
    was = tilted;
    craft_led(tilted == 1);
    craft_send(link, tilted == 1 ? "tilted\n" : "level\n");
}

CRAFT_MODULE(tilt, "0.2.0", .init = init, .exit = done, .poll = poll)
