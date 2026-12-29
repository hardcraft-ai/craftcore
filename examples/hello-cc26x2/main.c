// SPDX-License-Identifier: Apache-2.0
// hello: a CC2652R LaunchPad to try craftcore with. Everything craftcore gives (++id, ++ver, ++led), and a few
// commands of its own that need nothing wired to the board:
//
//   ++blink [ms]        blink the LED every ms milliseconds; 0 stops
//   ++temp              the chip's own temperature, in degrees Celsius
//   ++vdd               its supply, in volts
//   ++pin DIO13 [0|1|in|up|down]   set a pin high or low, or make it an input (with a pull-up or pull-down); alone: read it
//   ++watch [ms]        a line with the temperature every ms milliseconds, until ++watch 0
//   ++note [N [COUNT]]  an event into the log of what happened (++log), COUNT of them numbered from N
//
// Any other line is answered with "hello, " and the line.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "craft.h"
#include "cc26x2.h"
#include "log.h"

static uint32_t blink_ms, watch_ms, blink_at, watch_at;
static craft_link_t watch_link;

// The battery monitor measures the die's temperature by itself: whole degrees, signed, in bits 8 to 16
static int temp_tenths(void) {
    return ((int32_t)(HWREG(AON_BATMON_BASE + AON_BATMON_O_TEMP) << 15) >> 23) * 10;
}

// ... and the supply: volts with eight fractional bits
static int vdd_mv(void) {
    return (int)((HWREG(AON_BATMON_BASE + AON_BATMON_O_BAT) & 0x7ff) * 1000 / 256);
}

static void reply_tenths(const char *prefix, int v, craft_link_t to) {
    char b[48];
    snprintf(b, sizeof b, "%s%s%d.%d\n", prefix, v < 0 ? "-" : "", abs(v) / 10, abs(v) % 10);
    if (to) craft_send(to, b); else craft_reply(b);
}

// ---- pins by name: DIO0..DIO30

static bool pin(const char *a) {
    static const char usage[] = "error: ++pin DIO13 [0|1|in|up|down], pins 0..30\n";
    char *end;
    long n = a && !strncmp(a, "DIO", 3) ? strtol(a + 3, &end, 10) : -1;
    if (n < 0 || n > 30 || end == a + 3) { craft_reply(usage); return true; }
    while (*end == ' ') end++;
    if ((n == CRAFT_TX_PIN || n == CRAFT_RX_PIN) && *end) {
        craft_reply("error: that pin is the serial port's; read it only\n");
        return true;
    }
    uint32_t bit = 1u << n, pull = IOC_IOCFG0_PULL_CTL_DIS;
    if (!strcmp(end, "1") || !strcmp(end, "0")) {
        HWREG(GPIO_BASE + (end[0] == '1' ? GPIO_O_DOUTSET31_0 : GPIO_O_DOUTCLR31_0)) = bit;
        IOCFG(n) = IOC_IOCFG0_PORT_ID_GPIO | pull | IOC_IOCFG0_IE;  // the input on too, to read the pin itself
        HWREG(GPIO_BASE + GPIO_O_DOE31_0) |= bit;
    } else if (!strcmp(end, "in") || !strcmp(end, "up") || !strcmp(end, "down")) {
        if (end[0] == 'u') pull = IOC_IOCFG0_PULL_CTL_UP;
        if (end[0] == 'd') pull = IOC_IOCFG0_PULL_CTL_DWN;
        HWREG(GPIO_BASE + GPIO_O_DOE31_0) &= ~bit;
        IOCFG(n) = IOC_IOCFG0_PORT_ID_GPIO | pull | IOC_IOCFG0_IE;
    } else if (*end) {
        craft_reply(usage);
        return true;
    } else {
        IOCFG(n) |= IOC_IOCFG0_IE;                                  // reading needs the input on
    }
    for (volatile int i = 0; i < 200; i++) {}                       // a pull takes a moment
    char b[24];
    snprintf(b, sizeof b, "DIO%ld %d\n", n, (int)((HWREG(GPIO_BASE + GPIO_O_DIN31_0) >> n) & 1));
    craft_reply(b);
    return true;
}

#if CRAFT_LOG
// ++note: events of hello's own, one a turn of the main loop
static const char *const events[] = { "note", NULL };
static uint32_t note_at, note_left;
static void note_poll(void) {
    if (!note_left) return;
    note_left--;
    craft_log(CRAFT_LOG_OWN, note_at, ~note_at);
    note_at++;
}
#endif

#if CRAFT_LOG
#define NOTE_HELP "  ++note [N [COUNT]]"
#else
#define NOTE_HELP ""
#endif

static bool command(const char *line) {
    const char *a;
    if (craft_is_cmd(line, "blink", &a)) {
        blink_ms = a ? (uint32_t)atoi(a) : 250;
        blink_at = craft_ms();
        if (!blink_ms) craft_led(false);
        craft_reply_int((int)blink_ms);
    } else if (craft_is_cmd(line, "temp", &a)) {
        reply_tenths("", temp_tenths(), 0);
    } else if (craft_is_cmd(line, "vdd", &a)) {
        char b[16];
        snprintf(b, sizeof b, "%d.%03d\n", vdd_mv() / 1000, vdd_mv() % 1000);
        craft_reply(b);
    } else if (craft_is_cmd(line, "pin", &a)) {
        return pin(a);
    } else if (craft_is_cmd(line, "watch", &a)) {
        watch_ms = a ? (uint32_t)atoi(a) : 1000;
        if (watch_ms && watch_ms < 50) watch_ms = 50;
        watch_link = craft_link();
        watch_at = craft_ms();
        craft_reply_int((int)watch_ms);
#if CRAFT_LOG
    } else if (craft_is_cmd(line, "note", &a)) {
        char *end = NULL;
        if (!craft_trusted()) { craft_reply("error: only over USB or a cable\n"); return true; }
        note_at = a ? (uint32_t)strtoul(a, &end, 10) : 0;
        note_left = a && *end ? (uint32_t)strtoul(end, NULL, 10) : 1;
        craft_reply_int((int)note_left);
#endif
    } else {
        return false;
    }
    return true;
}

static void line(const char *data, size_t len) {
    craft_reply("hello, ");
    craft_out(data, len);
    craft_reply("\n");
}

int main(void) {
    static const craft_device_t device = {
        .name = "hello", .title = "Hello", .what = "Hardcraft hello, a CC2652 to try",
        .command = command, .line = line,
        .help = "++blink [ms]  ++temp  ++vdd  ++pin DIO13 [0|1|in|up|down]  ++watch [ms]" NOTE_HELP "\n",
    };
    craft_init(&device);
#if CRAFT_LOG
    craft_log_names(events);
#endif
    for (;;) {
        craft_poll();
#if CRAFT_LOG
        note_poll();
#endif
        uint32_t now = craft_ms();
        if (blink_ms && now - blink_at >= blink_ms) {
            craft_led(!craft_led_state());
            blink_at = now;
        }
        if (watch_ms && now - watch_at >= watch_ms) {
            reply_tenths("temp ", temp_tenths(), watch_link);
            watch_at = now;
        }
    }
}
