// SPDX-License-Identifier: Apache-2.0
// i2c_gpio: an I2C bus on any two pins, about 100 kHz. Arguments: sda=PIN scl=PIN. The pins' own pull-ups are on; wires
// of some length want resistors of their own (4.7 kΩ).
//
//   ++i2c       the addresses that answer
#include <stdio.h>

#include "i2c.h"
#include "mod.h"

static int sda, scl;

static void wait(void) { craft_wait_us(5); }
static void low(int p) { craft_pin_write(p, false); craft_pin_mode(p, CRAFT_PIN_OUT); }
static void let(int p) { craft_pin_mode(p, CRAFT_PIN_UP); }

static bool clock_up(void) {                    // a device may hold the clock down while it thinks
    let(scl);
    for (int i = 0; i < 2000; i++) {
        if (craft_pin_read(scl)) return true;
        craft_wait_us(5);
    }
    return false;
}

static bool start(void) {
    let(sda);
    wait();
    bool ok = clock_up();
    wait();
    ok = ok && craft_pin_read(sda);
    low(sda);
    wait();
    low(scl);
    return ok;
}

static void stop(void) {
    low(sda);
    wait();
    clock_up();
    wait();
    let(sda);
    wait();
}

static bool bit(bool out) {
    if (out) let(sda); else low(sda);
    wait();
    clock_up();
    wait();
    bool in = craft_pin_read(sda);
    low(scl);
    return in;
}

static bool put(uint8_t b) {
    for (int i = 7; i >= 0; i--) bit(b >> i & 1);
    return !bit(true);
}

static uint8_t get(bool last) {
    uint8_t b = 0;
    for (int i = 0; i < 8; i++) b = (uint8_t)(b << 1 | bit(true));
    bit(last);
    return b;
}

bool i2c_transfer(uint8_t addr, const void *w, size_t nw, void *r, size_t nr) {
    const uint8_t *p = w;
    uint8_t *q = r;
    bool ok = true;
    if (nw || !nr) {
        ok = start() && put((uint8_t)(addr << 1));
        while (ok && nw--) ok = put(*p++);
    }
    if (ok && nr) {
        ok = start() && put((uint8_t)(addr << 1 | 1));
        while (ok && nr--) *q++ = get(!nr);
    }
    stop();
    return ok;
}

static int init(const char *args) {
    char a[8], b[8];
    if (!craft_arg(args, "sda", a, sizeof a) || !craft_arg(args, "scl", b, sizeof b)) return -1;
    sda = craft_pin(a);
    scl = craft_pin(b);
    if (sda < 0 || scl < 0 || sda == scl) return -2;
    let(sda);
    let(scl);
    for (int i = 0; i < 9 && !craft_pin_read(sda); i++) {           // a device left in the middle of a byte
        low(scl);
        wait();
        let(scl);
        wait();
    }
    stop();
    return 0;
}

static void done(void) {
    craft_pin_mode(sda, CRAFT_PIN_IN);
    craft_pin_mode(scl, CRAFT_PIN_IN);
}

static bool command(const char *line) {
    const char *a;
    char b[8];
    if (!craft_is_cmd(line, "i2c", &a)) return false;
    for (uint8_t d = 8; d < 0x78; d++) {
        if (!i2c_transfer(d, NULL, 0, NULL, 0)) continue;
        snprintf(b, sizeof b, "%02x ", d);
        craft_reply(b);
    }
    craft_reply("\n");
    return true;
}

static const craft_sym_t exports[] = { CRAFT_SYM(i2c_transfer), {0} };
CRAFT_MODULE(i2c_gpio, "0.1.0", .init = init, .exit = done, .command = command, .exports = exports,
             .help = "++i2c (the addresses that answer)\n")
