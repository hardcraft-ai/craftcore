// SPDX-License-Identifier: Apache-2.0
#include "hal.h"

#define PROGRAM 1           // in owner[]: 0 free, 1 the program, 2 and up the modules
#define WATCHES 8
#define BUSES   4
#define DEVICES 6

uint8_t craft_hal_owner;
static uint8_t owner[CRAFT_PINS];

static struct { void (*volatile fn)(void *); void *arg; int8_t pin; } watch[WATCHES];
static struct { int8_t sda, scl; uint16_t half; uint32_t users; } bus[BUSES];          // users: a bit for each owner
static struct { int8_t sck, mosi, miso, cs; uint8_t mode, owner; uint16_t half; } dev[DEVICES];    // owner 0: free

// ---- pins

bool craft_pin_take(int pin) {
    if (pin < 0 || pin >= CRAFT_PINS || owner[pin]) return false;
    owner[pin] = (uint8_t)(craft_hal_owner + PROGRAM);
    return true;
}

void craft_pin_give(int pin) {
    if (pin < 0 || pin >= CRAFT_PINS || !owner[pin]) return;
    craft_pin_watch(pin, 0, NULL, NULL);
    craft_pin_mode(pin, CRAFT_PIN_IN);
    owner[pin] = 0;
}

bool craft_pin_watch(int pin, int edges, void (*fn)(void *), void *arg) {
    int at = -1;
    if (pin < 0 || pin >= CRAFT_PINS) return false;
    for (int i = WATCHES - 1; i >= 0; i--) if (!watch[i].fn) at = i;
    for (int i = 0; i < WATCHES; i++) if (watch[i].fn && watch[i].pin == pin) at = i;
    if (at >= 0 && watch[at].fn) {
        craft_hal_edges(pin, 0);
        watch[at].fn = NULL;
    }
    if (!edges || !fn) return true;
    if (at < 0) return false;
    watch[at].pin = (int8_t)pin;
    watch[at].arg = arg;
    watch[at].fn = fn;
    if (craft_hal_edges(pin, edges)) return true;
    watch[at].fn = NULL;
    return false;
}

void craft_hal_edge(int pin) {
    for (int i = 0; i < WATCHES; i++) {
        void (*fn)(void *) = watch[i].fn;
        if (fn && watch[i].pin == pin) fn(watch[i].arg);
    }
}

#ifndef CRAFT_HAL_WAIT_US           // SysTick runs on the core's clock and starts over each millisecond
void craft_wait_us(uint32_t us) {
    volatile uint32_t *const systick = (volatile uint32_t *)0xe000e010u;        // control, reload value, value
    uint32_t all = systick[1] + 1, last = systick[2];
    uint64_t left = (uint64_t)us * all / 1000;
    while (left) {
        uint32_t now = systick[2], gone = last >= now ? last - now : last + all - now;
        last = now;
        left = gone >= left ? 0 : left - gone;
    }
}
#endif

static uint16_t half(uint32_t hz) {                     // of a clock period, in µs
    uint32_t us = hz ? 500000u / hz : 5;
    return (uint16_t)(us > 1000 ? 1000 : us);
}
static void pause(uint16_t us) { if (us) craft_wait_us(us); }

// ---- I2C: a line is pulled low or let go, never driven high

static void low(int p) { craft_pin_write(p, false); craft_pin_mode(p, CRAFT_PIN_OUT); }
static void let(int p) { craft_pin_mode(p, CRAFT_PIN_UP); }

static bool clock_up(int b) {                           // a device may hold the clock low while it thinks: 10 ms
    let(bus[b].scl);
    for (int i = 0; i < 2000; i++) {
        if (craft_pin_read(bus[b].scl)) return true;
        craft_wait_us(5);
    }
    return false;
}

static bool start(int b) {
    let(bus[b].sda);
    pause(bus[b].half);
    bool ok = clock_up(b);
    pause(bus[b].half);
    ok = ok && craft_pin_read(bus[b].sda);
    low(bus[b].sda);
    pause(bus[b].half);
    low(bus[b].scl);
    return ok;
}

static void stop(int b) {
    low(bus[b].sda);
    pause(bus[b].half);
    clock_up(b);
    pause(bus[b].half);
    let(bus[b].sda);
    pause(bus[b].half);
}

static bool bit(int b, bool out) {
    if (out) let(bus[b].sda); else low(bus[b].sda);
    pause(bus[b].half);
    clock_up(b);
    pause(bus[b].half);
    bool in = craft_pin_read(bus[b].sda);
    low(bus[b].scl);
    return in;
}

static bool put(int b, uint8_t v) {
    for (int i = 7; i >= 0; i--) bit(b, v >> i & 1);
    return !bit(b, true);
}

static uint8_t get(int b, bool last) {
    uint8_t v = 0;
    for (int i = 0; i < 8; i++) v = (uint8_t)(v << 1 | bit(b, true));
    bit(b, last);
    return v;
}

bool craft_i2c(int b, uint8_t addr, const void *w, size_t nw, void *r, size_t nr) {
    const uint8_t *p = w;
    uint8_t *q = r;
    bool ok = true;
    if (b < 0 || b >= BUSES || !bus[b].users) return false;
    if (nw || !nr) {
        ok = start(b) && put(b, (uint8_t)(addr << 1));
        while (ok && nw--) ok = put(b, *p++);
    }
    if (ok && nr) {
        ok = start(b) && put(b, (uint8_t)(addr << 1 | 1));
        while (ok && nr--) *q++ = get(b, !nr);
    }
    stop(b);
    return ok;
}

int craft_i2c_open(int sda, int scl, uint32_t hz) {
    int b = -1;
    uint32_t me = 1u << craft_hal_owner;
    for (int i = BUSES - 1; i >= 0; i--) if (!bus[i].users) b = i;
    for (int i = 0; i < BUSES; i++) {
        if (!bus[i].users || bus[i].sda != sda || bus[i].scl != scl) continue;
        if (half(hz) > bus[i].half) bus[i].half = half(hz);             // the speed of the slowest
        bus[i].users |= me;
        return i;
    }
    if (b < 0 || !craft_pin_take(sda)) return -1;
    if (!craft_pin_take(scl)) { craft_pin_give(sda); return -1; }
    bus[b].sda = (int8_t)sda;
    bus[b].scl = (int8_t)scl;
    bus[b].half = half(hz);
    bus[b].users = me;
    let(sda);
    let(scl);
    pause(20);
    for (int i = 0; i < 9 && !craft_pin_read(sda); i++) {               // a device left in the middle of a byte
        low(scl);
        pause(bus[b].half);
        let(scl);
        pause(bus[b].half);
    }
    stop(b);
    return b;
}

static void i2c_leave(int b, uint8_t who) {
    if (!(bus[b].users & 1u << who)) return;
    bus[b].users &= ~(1u << who);
    if (bus[b].users) return;
    craft_pin_give(bus[b].sda);
    craft_pin_give(bus[b].scl);
}
void craft_i2c_close(int b) { if (b >= 0 && b < BUSES) i2c_leave(b, craft_hal_owner); }

// ---- SPI

static bool spi_has(int pin) {                          // a clock or data pin of some device
    for (int i = 0; i < DEVICES; i++)
        if (dev[i].owner && (dev[i].sck == pin || dev[i].mosi == pin || dev[i].miso == pin)) return true;
    return false;
}

void craft_spi_close(int d) {
    if (d < 0 || d >= DEVICES || !dev[d].owner) return;
    dev[d].owner = 0;
    craft_pin_give(dev[d].cs);
    if (!spi_has(dev[d].sck)) craft_pin_give(dev[d].sck);
    if (dev[d].mosi >= 0 && !spi_has(dev[d].mosi)) craft_pin_give(dev[d].mosi);
    if (dev[d].miso >= 0 && !spi_has(dev[d].miso)) craft_pin_give(dev[d].miso);
}

int craft_spi_open(int sck, int mosi, int miso, int cs, int mode, uint32_t hz) {
    int d = -1;
    for (int i = DEVICES - 1; i >= 0; i--) if (!dev[i].owner) d = i;
    if (d < 0 || sck < 0 || (mosi < 0 && miso < 0)) return -1;
    for (int i = 0; i < DEVICES; i++)                   // with another device: the same three pins, or none of them
        if (dev[i].owner && dev[i].sck == sck && (dev[i].mosi != mosi || dev[i].miso != miso)) return -1;
    if (!craft_pin_take(cs)) return -1;
    if (!spi_has(sck)) {
        bool a = craft_pin_take(sck), b = a && (mosi < 0 || craft_pin_take(mosi));
        if (!b || !(miso < 0 || craft_pin_take(miso))) {
            if (b && mosi >= 0) craft_pin_give(mosi);
            if (a) craft_pin_give(sck);
            craft_pin_give(cs);
            return -1;
        }
    }
    dev[d].sck = (int8_t)sck; dev[d].mosi = (int8_t)mosi; dev[d].miso = (int8_t)miso; dev[d].cs = (int8_t)cs;
    dev[d].mode = (uint8_t)mode;
    dev[d].half = hz >= 500000 ? 0 : half(hz);          // from there on as fast as the pins turn
    dev[d].owner = (uint8_t)(craft_hal_owner + PROGRAM);
    craft_pin_write(cs, true);
    craft_pin_mode(cs, CRAFT_PIN_OUT);
    craft_pin_write(sck, mode & 2);
    craft_pin_mode(sck, CRAFT_PIN_OUT);
    if (mosi >= 0) { craft_pin_write(mosi, false); craft_pin_mode(mosi, CRAFT_PIN_OUT); }
    if (miso >= 0) craft_pin_mode(miso, CRAFT_PIN_UP);
    return d;
}

void craft_spi(int d, const void *tx, void *rx, size_t n) {
    const uint8_t *p = tx;
    uint8_t *q = rx;
    if (d < 0 || d >= DEVICES || !dev[d].owner) return;
    const int sck = dev[d].sck, mosi = dev[d].mosi, miso = dev[d].miso;
    const bool idle = dev[d].mode & 2, late = dev[d].mode & 1;
    const uint16_t h = dev[d].half;
    craft_pin_write(sck, idle);                         // another device on these pins may use another mode
    craft_pin_write(dev[d].cs, false);
    pause(h);
    while (n--) {
        uint8_t out = p ? *p++ : 0, in = 0;
        for (int i = 7; i >= 0; i--) {
            if (late) craft_pin_write(sck, !idle);
            if (mosi >= 0) craft_pin_write(mosi, out >> i & 1);
            pause(h);
            craft_pin_write(sck, late ? idle : !idle);
            if (miso >= 0) in = (uint8_t)(in << 1 | craft_pin_read(miso));
            pause(h);
            if (!late) craft_pin_write(sck, idle);
        }
        if (q) *q++ = in;
    }
    pause(h);
    craft_pin_write(dev[d].cs, true);
}

void craft_hal_release(uint8_t who) {
    for (int i = 0; i < BUSES; i++) if (bus[i].users) i2c_leave(i, who);
    for (int i = 0; i < DEVICES; i++) if (dev[i].owner == who + PROGRAM) craft_spi_close(i);
    for (int i = 0; i < CRAFT_PINS; i++) if (owner[i] == who + PROGRAM) craft_pin_give(i);
}
