// SPDX-License-Identifier: Apache-2.0
// pins: the board's pins from the line protocol, to try wiring and the parts on it before there is a driver.
//
//   ++pin PIN [0|1|in|up|down]         set it high or low, or make it an input; alone: read it
//   ++edges PIN [up|down]              count its edges from now on, with a pull-up or a pull-down; again: how many so far
//   ++pulse PIN US                     a hundred pulses of US microseconds: how many milliseconds they took
//   ++i2c SDA SCL                      the addresses that answer on those two pins
//   ++i2c SDA SCL ADDR HEX [N]         write the bytes to the device (hex), then read N
//   ++spi SCK MOSI MISO CS HEX [MODE]  send the bytes, and what came back; - for a pin that is not there
//   ++free PIN                         give a pin back
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mod.h"

#define WORDS 8
static char *word[WORDS];
static char text[128];
static volatile uint32_t count[CRAFT_PINS];
static uint8_t mine[CRAFT_PINS];

static int split(const char *a) {                       // the words of the command, the rest ""
    static char none[1];
    int n = 0;
    strncpy(text, a ? a : "", sizeof text - 1);
    for (int i = 0; i < WORDS; i++) word[i] = none;
    for (char *p = text; *p && n < WORDS; ) {
        while (*p == ' ') p++;
        if (*p) word[n++] = p;
        while (*p && *p != ' ') p++;
        if (*p) *p++ = 0;
    }
    return n;
}

static bool take(int pin) {                             // a pin to keep between commands
    if (pin >= 0 && (mine[pin] || craft_pin_take(pin))) { mine[pin] = 1; return true; }
    craft_reply("error: no such pin, or it is in use\n");
    return false;
}

static void edge(void *n) { (*(volatile uint32_t *)n)++; }

static int unhex(const char *s, uint8_t *to, int max) {
    int n = 0;
    for (; s[0] && s[1] && n < max; s += 2) {
        char b[3] = { s[0], s[1], 0 };
        to[n++] = (uint8_t)strtoul(b, NULL, 16);
    }
    return n;
}

static void hex(const uint8_t *d, int n) {
    char b[4];
    for (int i = 0; i < n; i++) { snprintf(b, sizeof b, "%02x", d[i]); craft_reply(b); }
    craft_reply("\n");
}

static void pin(void) {
    int p = craft_pin(word[0]);
    const char *w = word[1];
    if (!take(p)) return;
    if (*w == '0' || *w == '1') {
        craft_pin_write(p, *w == '1');
        craft_pin_mode(p, CRAFT_PIN_OUT);
    } else if (*w) {
        craft_pin_mode(p, !strcmp(w, "up") ? CRAFT_PIN_UP : !strcmp(w, "down") ? CRAFT_PIN_DOWN : CRAFT_PIN_IN);
    }
    craft_wait_us(20);
    craft_reply_int(craft_pin_read(p));
}

static void edges(void) {
    int p = craft_pin(word[0]);
    if (!take(p)) return;
    if (*word[1]) {
        craft_pin_mode(p, !strcmp(word[1], "up") ? CRAFT_PIN_UP : CRAFT_PIN_DOWN);
        craft_wait_us(20);
        count[p] = 0;
        if (!craft_pin_watch(p, CRAFT_RISING | CRAFT_FALLING, edge, (void *)&count[p])) {
            craft_reply("error: no interrupt left for that pin\n");
            return;
        }
    }
    craft_reply_int((int)count[p]);
}

static void pulse(void) {
    int p = craft_pin(word[0]);
    uint32_t us = (uint32_t)atoi(word[1]);
    if (!take(p)) return;
    craft_pin_write(p, false);
    craft_pin_mode(p, CRAFT_PIN_OUT);
    if (us > 100000) us = 100000;
    uint32_t t = craft_ms();
    for (int i = 0; i < 100; i++) {
        craft_pin_write(p, true);
        craft_wait_us(us);
        craft_pin_write(p, false);
        if (craft_ms() - t > 2000) break;               // not long enough to keep the watchdog waiting
    }
    craft_reply_int((int)(craft_ms() - t));             // ms for a hundred
}

static void i2c(int n) {
    uint8_t d[32];
    int b = craft_i2c_open(craft_pin(word[0]), craft_pin(word[1]), 100000);
    if (b < 0) { craft_reply("error: no such pins, or they are in use\n"); return; }
    if (n > 2) {
        int nw = unhex(word[3], d, sizeof d), nr = atoi(word[4]);
        if (nr > (int)sizeof d) nr = sizeof d;
        if (craft_i2c(b, (uint8_t)strtoul(word[2], NULL, 16), d, (size_t)nw, d, (size_t)nr)) hex(d, nr);
        else craft_reply("error: no answer\n");
    } else {
        for (uint8_t a = 8; a < 0x78; a++) if (craft_i2c(b, a, NULL, 0, NULL, 0)) {
            snprintf((char *)d, sizeof d, "%02x ", a);
            craft_reply((char *)d);
        }
        craft_reply("\n");
    }
    craft_i2c_close(b);
}

static void spi(void) {
    uint8_t d[32];
    int s = craft_spi_open(craft_pin(word[0]), craft_pin(word[1]), craft_pin(word[2]), craft_pin(word[3]), atoi(word[5]),
                           1000000);
    if (s < 0) { craft_reply("error: no such pins, or they are in use\n"); return; }
    int n = unhex(word[4], d, sizeof d);
    craft_spi(s, d, d, (size_t)n);
    craft_spi_close(s);
    hex(d, n);
}

static bool command(const char *line) {
    const char *a;
    if (craft_is_cmd(line, "pin", &a)) { split(a); pin(); }
    else if (craft_is_cmd(line, "edges", &a)) { split(a); edges(); }
    else if (craft_is_cmd(line, "pulse", &a)) { split(a); pulse(); }
    else if (craft_is_cmd(line, "i2c", &a)) i2c(split(a));
    else if (craft_is_cmd(line, "spi", &a)) { split(a); spi(); }
    else if (craft_is_cmd(line, "free", &a)) {
        int p;
        split(a);
        p = craft_pin(word[0]);
        if (p >= 0 && mine[p]) { craft_pin_give(p); mine[p] = 0; }
        craft_reply_int(p);
    } else return false;
    return true;
}

CRAFT_MODULE(pins, "0.1.0", .command = command,
             .help = "++pin PIN [0|1|in|up|down]  ++edges PIN [up|down]  ++pulse PIN US  ++i2c SDA SCL [ADDR HEX N]  "
                     "++spi SCK MOSI MISO CS HEX [MODE]  ++free PIN\n")
