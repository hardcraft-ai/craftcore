// SPDX-License-Identifier: Apache-2.0
// tilt: an application as a module. The LED is on while the board lies face up, and each turn is told on the link it was
// loaded from. It needs a module that gives accel_read().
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
    int up = v[2] > 500 ? 1 : v[2] < 300 ? 0 : was;
    if (up == was) return;
    was = up;
    craft_led(up == 1);
    craft_send(link, up == 1 ? "face up\n" : "turned\n");
}

CRAFT_MODULE(tilt, "0.1.0", .init = init, .exit = done, .poll = poll)
