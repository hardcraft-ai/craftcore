// SPDX-License-Identifier: Apache-2.0
// pins: the board's pins from the line protocol, to try wiring and the parts on it before there is a driver.
//
//   ++pin PIN [0|1|in|up|down]         set it high or low, or make it an input; alone: read it
//   ++edges PIN [up|down]              count its edges from now on, with a pull-up or a pull-down; again: how many so far
//   ++pulse PIN US                     a hundred pulses of US microseconds: how many milliseconds they took
//   ++i2c SDA SCL                      the addresses that answer on those two pins
//   ++i2c SDA SCL ADDR HEX [N]         write the bytes to the device (hex), then read N
//   ++spi SCK MOSI MISO CS HEX [MODE]  send the bytes, and what came back; - for a pin that is not there
//   ++adc PIN                          millivolts
//   ++pwm PIN HZ PERCENT               PWM; HZ 0 ends it
//   ++freq PIN                         edges, highs and time of what the pin does in a tenth of a second: Hz and percent high
//   ++uart TX RX BAUD TEXT             sends the text, and shows what came in meanwhile; - for a pin that is not there
//   ++ticks US                         a timer every US microseconds: how many times it came in a second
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

static void adc(void) {
    int p = craft_pin(word[0]);
    if (take(p)) craft_reply_int(craft_adc(p));
}

static void pwm(void) {
    int p = craft_pin(word[0]);
    if (!take(p)) return;
    if (!craft_pwm(p, (uint32_t)atoi(word[1]), (uint32_t)atoi(word[2]) * 65535 / 100)) craft_reply("error: no PWM there\n");
    else craft_reply_int(atoi(word[2]));
}

static void freq(void) {
    int p = craft_pin(word[0]);
    char b[32];
    if (!take(p)) return;
    uint32_t t = craft_us(), n = 0, high = 0, ups = 0;
    bool was = craft_pin_read(p);
    while (craft_us() - t < 100000) {
        bool now = craft_pin_read(p);
        ups += now && !was;
        high += now;
        was = now;
        n++;
    }
    snprintf(b, sizeof b, "%lu Hz %lu%%\n", (unsigned long)ups * 10, (unsigned long)((high * 100 + n / 2) / n));
    craft_reply(b);
}

static void uart(void) {
    char in[40];
    int u = craft_uart_open(craft_pin(word[0]), craft_pin(word[1]), (uint32_t)atoi(word[2]));
    if (u < 0) { craft_reply("error: no UART for these pins\n"); return; }
    craft_wait_us(1000);
    craft_uart_read(u, in, sizeof in);                  // what the line did while it came up
    craft_uart_write(u, word[3], strlen(word[3]));
    craft_wait_us(100000);
    size_t n = craft_uart_read(u, in, sizeof in - 1);
    in[n] = 0;
    craft_uart_close(u);
    craft_reply(in);
    craft_reply("\n");
}

static void ticks(void) {
    static volatile uint32_t n;
    n = 0;
    int t = craft_timer((uint32_t)atoi(word[0]), true, edge, (void *)&n);
    if (t < 0) { craft_reply("error: no such timer\n"); return; }
    uint32_t from = craft_ms();
    while (craft_ms() - from < 1000) {}
    craft_timer_stop(t);
    craft_reply_int((int)n);
}

static bool command(const char *line) {
    const char *a;
    if (craft_is_cmd(line, "pin", &a)) { split(a); pin(); }
    else if (craft_is_cmd(line, "edges", &a)) { split(a); edges(); }
    else if (craft_is_cmd(line, "pulse", &a)) { split(a); pulse(); }
    else if (craft_is_cmd(line, "i2c", &a)) i2c(split(a));
    else if (craft_is_cmd(line, "spi", &a)) { split(a); spi(); }
    else if (craft_is_cmd(line, "adc", &a)) { split(a); adc(); }
    else if (craft_is_cmd(line, "pwm", &a)) { split(a); pwm(); }
    else if (craft_is_cmd(line, "freq", &a)) { split(a); freq(); }
    else if (craft_is_cmd(line, "uart", &a)) { split(a); uart(); }
    else if (craft_is_cmd(line, "ticks", &a)) { split(a); ticks(); }
    else if (craft_is_cmd(line, "free", &a)) {
        int p;
        split(a);
        p = craft_pin(word[0]);
        if (p >= 0 && mine[p]) { craft_pin_give(p); mine[p] = 0; }
        craft_reply_int(p);
    } else return false;
    return true;
}

CRAFT_MODULE(pins, "0.2.0", .command = command,
             .help = "++pin PIN [0|1|in|up|down]  ++edges PIN [up|down]  ++pulse PIN US  ++i2c SDA SCL [ADDR HEX N]  "
                     "++spi SCK MOSI MISO CS HEX [MODE]  ++adc PIN  ++pwm PIN HZ PERCENT  ++freq PIN  ++uart TX RX BAUD TEXT  "
                     "++ticks US  ++free PIN\n")
