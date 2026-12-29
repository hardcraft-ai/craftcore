// SPDX-License-Identifier: Apache-2.0
#include "craft.h"
#include "hal.h"

#define PROGRAM 1           // in owner[]: 0 free, 1 the program, 2 and up the modules
#define WATCHES 8
#define BUSES   4
#define DEVICES 6
#define TIMERS  4
#ifndef CRAFT_UARTS
#define CRAFT_UARTS 1
#endif
#define RING    128         // of a UART, a power of two

uint8_t craft_hal_owner;
static uint8_t owner[CRAFT_PINS];

static struct { void (*volatile fn)(void *); void *arg; int8_t pin; } watch[WATCHES];
static struct { int8_t sda, scl; uint16_t half; uint32_t users; } bus[BUSES];          // users: a bit for each owner
static struct { int8_t sck, mosi, miso, cs; uint8_t mode, owner; uint16_t half; int8_t port;
                uint32_t hz; } dev[DEVICES];                                       // owner 0: free; port -1: by the pins

static struct { void (*fn)(void *); void *arg; uint32_t at, every; uint8_t owner; } timer[TIMERS];
static struct { int8_t tx, rx; uint8_t owner; volatile uint8_t head, tail; uint8_t ring[RING]; } uart[CRAFT_UARTS];
static uint32_t pwm[(CRAFT_PINS + 31) / 32];            // the pins that have it

static inline uint32_t lock(void) {
    uint32_t s;
#ifdef __riscv
    __asm volatile("csrrci %0, mstatus, 8" : "=r"(s));
#elif defined __XTENSA__
    __asm volatile("rsil %0, 3" : "=a"(s) :: "memory");         // this core's; what is taken here runs on one core
#else
    __asm volatile("mrs %0, primask\n cpsid i" : "=r"(s) :: "memory");
#endif
    return s;
}
static inline void unlock(uint32_t s) {
#ifdef __riscv
    __asm volatile("csrs mstatus, %0" :: "r"(s & 8));
#elif defined __XTENSA__
    __asm volatile("wsr.ps %0\n rsync" :: "a"(s) : "memory");
#else
    __asm volatile("msr primask, %0" :: "r"(s) : "memory");
#endif
}

// ---- pins

bool craft_pin_take(int pin) {
    if (pin < 0 || pin >= CRAFT_PINS || owner[pin]) return false;
    owner[pin] = (uint8_t)(craft_hal_owner + PROGRAM);
    return true;
}

void craft_pin_give(int pin) {
    if (pin < 0 || pin >= CRAFT_PINS || !owner[pin]) return;
    craft_pin_watch(pin, 0, NULL, NULL);
    craft_pwm(pin, 0, 0);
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
uint32_t craft_us(void) {
    volatile uint32_t *const systick = (volatile uint32_t *)0xe000e010u, *const icsr = (volatile uint32_t *)0xe000ed04u;
    uint32_t s = lock(), ms = craft_ms(), v = systick[2];
    if (*icsr & 1u << 26) { v = systick[2]; ms++; }     // it has started over, and its interrupt waits
    unlock(s);
    return ms * 1000 + (systick[1] - v) / ((systick[1] + 1) / 1000);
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
    if (dev[d].port >= 0 && !spi_has(dev[d].sck)) craft_hal_spi_close(dev[d].port);
    if (!spi_has(dev[d].sck)) craft_pin_give(dev[d].sck);
    if (dev[d].mosi >= 0 && !spi_has(dev[d].mosi)) craft_pin_give(dev[d].mosi);
    if (dev[d].miso >= 0 && !spi_has(dev[d].miso)) craft_pin_give(dev[d].miso);
}

int craft_spi_open(int sck, int mosi, int miso, int cs, int mode, uint32_t hz) {
    int d = -1, port = -1;
    for (int i = DEVICES - 1; i >= 0; i--) if (!dev[i].owner) d = i;
    if (d < 0 || sck < 0 || (mosi < 0 && miso < 0)) return -1;
    for (int i = 0; i < DEVICES; i++) {                 // with another device: the same three pins, or none of them
        if (!dev[i].owner || dev[i].sck != sck) continue;
        if (dev[i].mosi != mosi || dev[i].miso != miso) return -1;
        port = dev[i].port;
    }
    if (!craft_pin_take(cs)) return -1;
    const bool first = !spi_has(sck);
    if (first) {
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
    dev[d].hz = hz;
    dev[d].owner = (uint8_t)(craft_hal_owner + PROGRAM);
    craft_pin_write(cs, true);
    craft_pin_mode(cs, CRAFT_PIN_OUT);
    if (!first) { dev[d].port = (int8_t)port; return d; }
    craft_pin_write(sck, mode & 2);
    craft_pin_mode(sck, CRAFT_PIN_OUT);
    if (mosi >= 0) { craft_pin_write(mosi, false); craft_pin_mode(mosi, CRAFT_PIN_OUT); }
    if (miso >= 0) craft_pin_mode(miso, CRAFT_PIN_UP);
    dev[d].port = (int8_t)craft_hal_spi_open(sck, mosi, miso);
    return d;
}

void craft_spi(int d, const void *tx, void *rx, size_t n) {
    const uint8_t *p = tx;
    uint8_t *q = rx;
    if (d < 0 || d >= DEVICES || !dev[d].owner) return;
    const int sck = dev[d].sck, mosi = dev[d].mosi, miso = dev[d].miso;
    const bool idle = dev[d].mode & 2, late = dev[d].mode & 1;
    const uint16_t h = dev[d].half;
    if (dev[d].port >= 0) {
        craft_hal_spi_set(dev[d].port, dev[d].mode, dev[d].hz ? dev[d].hz : 100000);
        craft_pin_write(dev[d].cs, false);
        craft_hal_spi(dev[d].port, p, q, n);
        craft_pin_write(dev[d].cs, true);
        return;
    }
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

// ---- timers: the platform's one alarm, for the nearest of them. It is asked for 50 ms at most, the reach of a timer
// of 16 bits

static void arm(void) {                                 // with the interrupts held
    uint32_t now = craft_us(), next = 0;
    for (int i = 0; i < TIMERS; i++) {
        if (!timer[i].fn) continue;
        int32_t left = (int32_t)(timer[i].at - now);
        uint32_t us = left < 2 ? 2 : left > 50000 ? 50000 : (uint32_t)left;
        if (!next || us < next) next = us;
    }
    if (next) craft_hal_alarm(next);
}

void craft_hal_alarmed(void) {
    for (int i = 0; i < TIMERS; i++) {
        uint32_t s = lock(), now = craft_us();
        void (*fn)(void *) = timer[i].fn, *arg = timer[i].arg;
        if (fn && (int32_t)(now - timer[i].at) < 0) fn = NULL;
        if (fn && !timer[i].every) timer[i].fn = NULL;
        if (fn) timer[i].at += timer[i].every;
        if (fn && (int32_t)(now - timer[i].at) > 0) timer[i].at = now + timer[i].every;     // too late for the next one
        unlock(s);
        if (fn) fn(arg);
    }
    uint32_t s = lock();
    arm();
    unlock(s);
}

int craft_timer(uint32_t us, bool every, void (*fn)(void *), void *arg) {
    int t = -1;
    if (!fn || us < 50 || us > 2000000000u) return -1;
    uint32_t s = lock();
    for (int i = TIMERS - 1; i >= 0; i--) if (!timer[i].fn) t = i;
    if (t >= 0) {
        timer[t].at = craft_us() + us;
        timer[t].every = every ? us : 0;
        timer[t].arg = arg;
        timer[t].owner = craft_hal_owner;
        timer[t].fn = fn;
        arm();
    }
    unlock(s);
    return t;
}
void craft_timer_stop(int t) { if (t >= 0 && t < TIMERS) timer[t].fn = NULL; }

// ---- the UART

void craft_hal_uart_in(int u, uint8_t c) {
    uint8_t next = (uint8_t)((uart[u].head + 1) % RING);
    if (next == uart[u].tail) return;                   // full: the newest is lost
    uart[u].ring[uart[u].head] = c;
    uart[u].head = next;
}

int craft_uart_open(int tx, int rx, uint32_t baud) {
    if ((tx < 0 && rx < 0) || !baud || (tx >= 0 && !craft_pin_take(tx))) return -1;
    if (rx >= 0 && !craft_pin_take(rx)) { craft_pin_give(tx); return -1; }
    if (tx >= 0) { craft_pin_write(tx, true); craft_pin_mode(tx, CRAFT_PIN_OUT); }
    if (rx >= 0) craft_pin_mode(rx, CRAFT_PIN_UP);
    int u = craft_hal_uart_open(tx, rx, baud);
    if (u < 0) { craft_pin_give(tx); craft_pin_give(rx); return -1; }
    uart[u].tx = (int8_t)tx;
    uart[u].rx = (int8_t)rx;
    uart[u].tail = uart[u].head;
    uart[u].owner = (uint8_t)(craft_hal_owner + PROGRAM);
    return u;
}

void craft_uart_close(int u) {
    if (u < 0 || u >= CRAFT_UARTS || !uart[u].owner) return;
    craft_hal_uart_close(u);
    uart[u].owner = 0;
    craft_pin_give(uart[u].tx);
    craft_pin_give(uart[u].rx);
}

void craft_uart_write(int u, const void *data, size_t n) {
    const uint8_t *p = data;
    if (u < 0 || u >= CRAFT_UARTS || !uart[u].owner || uart[u].tx < 0) return;
    while (n--) craft_hal_uart_out(u, *p++);
}

size_t craft_uart_read(int u, void *to, size_t max) {
    uint8_t *p = to;
    size_t n = 0;
    if (u < 0 || u >= CRAFT_UARTS || !uart[u].owner) return 0;
    while (n < max && uart[u].tail != uart[u].head) {
        p[n++] = uart[u].ring[uart[u].tail];
        uart[u].tail = (uint8_t)((uart[u].tail + 1) % RING);
    }
    return n;
}

// ---- analog

int craft_adc(int pin) { return pin < 0 || pin >= CRAFT_PINS || !owner[pin] ? -1 : craft_hal_adc(pin); }

bool craft_pwm(int pin, uint32_t hz, uint32_t duty) {
    if (pin < 0 || pin >= CRAFT_PINS || !owner[pin]) return false;
    uint32_t *const w = &pwm[pin / 32], bit = 1u << pin % 32;
    if (!hz) {
        if (*w & bit) craft_hal_pwm(pin, 0, 0);
        *w &= ~bit;
        return true;
    }
    if (!craft_hal_pwm(pin, hz, duty > 65535 ? 65535 : duty)) return false;
    *w |= bit;
    return true;
}

// ---- the board's button: CRAFT_BUTTON is its pin's name, with CRAFT_BUTTON_LOW where pressing it connects it to ground

int craft_button(void) {
#ifdef CRAFT_BUTTON
#ifndef CRAFT_BUTTON_LOW
#define CRAFT_BUTTON_LOW 0
#endif
    static int pin = -2;
    if (pin == -2) {
        pin = craft_pin(CRAFT_BUTTON);
        if (pin >= 0) craft_pin_mode(pin, CRAFT_BUTTON_LOW ? CRAFT_PIN_UP : CRAFT_PIN_DOWN);
        craft_wait_us(50);                  // the pull takes a moment
    }
    return pin < 0 ? -1 : craft_pin_read(pin) != CRAFT_BUTTON_LOW;
#else
    return -1;
#endif
}

// ---- for a chip without the part

#define WEAK __attribute__((weak))
WEAK bool craft_temperature(int *tenths) { (void)tenths; return false; }
WEAK int craft_supply(void) { return -1; }
WEAK int craft_hal_adc(int pin) { (void)pin; return -1; }
WEAK bool craft_hal_pwm(int pin, uint32_t hz, uint32_t duty) { (void)pin; (void)hz; (void)duty; return false; }
WEAK int craft_hal_uart_open(int tx, int rx, uint32_t baud) { (void)tx; (void)rx; (void)baud; return -1; }
WEAK void craft_hal_uart_close(int u) { (void)u; }
WEAK void craft_hal_uart_out(int u, uint8_t c) { (void)u; (void)c; }
WEAK int craft_hal_spi_open(int sck, int mosi, int miso) { (void)sck; (void)mosi; (void)miso; return -1; }
WEAK void craft_hal_spi_close(int port) { (void)port; }
WEAK void craft_hal_spi_set(int port, int mode, uint32_t hz) { (void)port; (void)mode; (void)hz; }
WEAK void craft_hal_spi(int port, const uint8_t *tx, uint8_t *rx, size_t n) { (void)port; (void)tx; (void)rx; (void)n; }

void craft_hal_release(uint8_t who) {
    for (int i = 0; i < TIMERS; i++) if (timer[i].fn && timer[i].owner == who) timer[i].fn = NULL;
    for (int i = 0; i < CRAFT_UARTS; i++) if (uart[i].owner == who + PROGRAM) craft_uart_close(i);
    for (int i = 0; i < BUSES; i++) if (bus[i].users) i2c_leave(i, who);
    for (int i = 0; i < DEVICES; i++) if (dev[i].owner == who + PROGRAM) craft_spi_close(i);
    for (int i = 0; i < CRAFT_PINS; i++) if (owner[i] == who + PROGRAM) craft_pin_give(i);
}
