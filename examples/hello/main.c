// SPDX-License-Identifier: Apache-2.0
#define GREETING "Hello from the board!"     // ++hello says it: change it, press Run, and send ++hello

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "craft.h"
#include "hal.h"
#include "log.h"

static uint32_t blink_ms, watch_ms, blink_at, watch_at;
static craft_link_t watch_link;

// ---- what the board measures by itself, as text: false if it has no such thing

static bool temp_text(char *b, size_t max) {
    int t;                                      // tenths of a degree
    if (!craft_temperature(&t)) return false;
    snprintf(b, max, "%s%d.%d", t < 0 ? "-" : "", abs(t) / 10, abs(t) % 10);
    return true;
}

static bool vdd_text(char *b, size_t max) {
    const int mv = craft_supply();
    if (mv < 0) return false;
    snprintf(b, max, "%d.%03d", mv / 1000, mv % 1000);
    return true;
}

static void watch(void) {
    char v[16], b[48];
    const int button = craft_button();
    int n = 0;
    if (temp_text(v, sizeof v)) n = snprintf(b, sizeof b, "temp %s", v);
    if (button >= 0) n += snprintf(b + n, sizeof b - (size_t)n, "%sbutton %d", n ? "  " : "", button);
    if (!n && vdd_text(v, sizeof v)) n = snprintf(b, sizeof b, "vdd %s", v);
    if (!n) n = snprintf(b, sizeof b, "up %lu", (unsigned long)craft_ms());
    snprintf(b + n, sizeof b - (size_t)n, "\n");
    craft_send(watch_link, b);
}

// ---- pins

// The pin named first in a command's arguments, or -1 and an error said; *rest gets what follows the name
static int pin_of(const char *a, const char **rest) {
    static bool mine[CRAFT_PINS];               // taken already, by an earlier command
    char name[8];
    const size_t n = a ? strcspn(a, " ") : 0;
    if (n && n < sizeof name) {
        memcpy(name, a, n);
        name[n] = 0;
        const int p = craft_pin(name);
        if (p >= 0 && (mine[p] || craft_pin_take(p))) {
            mine[p] = true;
            *rest = a + n + strspn(a + n, " ");
            return p;
        }
    }
    craft_reply("error: a free pin by the chip's name for it, like GP15, PA5, P0.13, DIO7 or GPIO5\n");
    return -1;
}

static void pin(const char *a) {
    const char *how;
    const int p = pin_of(a, &how);
    if (p < 0) return;
    if (!strcmp(how, "0") || !strcmp(how, "1")) {
        craft_pin_write(p, how[0] == '1');
        craft_pin_mode(p, CRAFT_PIN_OUT);
    } else if (!strcmp(how, "in")) craft_pin_mode(p, CRAFT_PIN_IN);
    else if (!strcmp(how, "up")) craft_pin_mode(p, CRAFT_PIN_UP);
    else if (!strcmp(how, "down")) craft_pin_mode(p, CRAFT_PIN_DOWN);
    else if (*how) { craft_reply("error: ++pin PIN [0|1|in|up|down]\n"); return; }
    craft_wait_us(50);                          // a pull takes a moment
    craft_reply_int(craft_pin_read(p));
}

static void adc(const char *a) {
    const char *rest;
    char b[24];
    const int p = pin_of(a, &rest);
    if (p < 0) return;
    const int mv = craft_adc(p);
    if (mv < 0) { craft_reply("error: no analog input on that pin\n"); return; }
    snprintf(b, sizeof b, "%d mV\n", mv);
    craft_reply(b);
}

#if CRAFT_LOG
// ---- ++note: events of hello's own, one a turn of the main loop

static const char *const events[] = { "note", NULL };
static uint32_t note_at, note_left;

static void note_command(const char *a) {
    char *end = NULL;
    if (!craft_trusted()) { craft_reply("error: only over USB or a cable\n"); return; }
    note_at = a ? (uint32_t)strtoul(a, &end, 10) : 0;
    note_left = a && *end ? (uint32_t)strtoul(end, NULL, 10) : 1;
    craft_reply_int((int)note_left);
}
static void note_poll(void) {
    if (!note_left) return;
    note_left--;
    craft_log(CRAFT_LOG_OWN, note_at, ~note_at);
    note_at++;
}
#define NOTE_HELP "  ++note [N [COUNT]]"
#else
#define NOTE_HELP ""
#endif

// ---- the line protocol's side

static bool command(const char *line) {
    const char *a;
    char v[16];
    if (craft_is_cmd(line, "hello", &a)) {
        char b[160];
        snprintf(b, sizeof b, "%s (%s)\n", GREETING, craft_board());
        craft_reply(b);
    } else if (craft_is_cmd(line, "blink", &a)) {
        blink_ms = a ? (uint32_t)atoi(a) : 250;
        blink_at = craft_ms();
        if (!blink_ms) craft_led(false);
        craft_reply_int((int)blink_ms);
    } else if (craft_is_cmd(line, "temp", &a)) {
        if (!temp_text(v, sizeof v)) { craft_reply("error: no temperature sensor here\n"); return true; }
        craft_reply(v);
        craft_reply("\n");
    } else if (craft_is_cmd(line, "vdd", &a)) {
        if (!vdd_text(v, sizeof v)) { craft_reply("error: this chip does not measure its supply\n"); return true; }
        craft_reply(v);
        craft_reply("\n");
    } else if (craft_is_cmd(line, "button", &a)) {
        const int button = craft_button();
        if (button < 0) craft_reply("error: no button known on this board\n"); else craft_reply_int(button);
    } else if (craft_is_cmd(line, "pin", &a)) {
        pin(a);
    } else if (craft_is_cmd(line, "adc", &a)) {
        adc(a);
    } else if (craft_is_cmd(line, "watch", &a)) {
        watch_ms = a ? (uint32_t)atoi(a) : 1000;
        if (watch_ms && watch_ms < 50) watch_ms = 50;
        watch_link = craft_link();
        watch_at = craft_ms() - watch_ms;       // the first line at once
        craft_reply_int((int)watch_ms);
#if CRAFT_LOG
    } else if (craft_is_cmd(line, "note", &a)) {
        note_command(a);
#endif
    } else {
        return false;
    }
    return true;
}

static void line(const char *data, size_t len) {
    craft_reply(GREETING " You said: ");
    craft_out(data, len);
    craft_reply("\n");
}

CRAFT_MAIN {
    static const craft_device_t device = {
        .name = "hello", .title = "Hello", .what = "Hardcraft hello",
        .command = command, .line = line,
        .help = "++hello  ++blink [ms]  ++temp  ++vdd  ++button  ++pin PIN [0|1|in|up|down]  ++adc PIN  ++watch [ms]" NOTE_HELP "\n",
    };
#if CRAFT_LOG
    craft_log_names(events);
#endif
    craft_init(&device);
    for (;;) {
        craft_poll();
#if CRAFT_LOG
        note_poll();
#endif
        const uint32_t now = craft_ms();
        if (blink_ms && now - blink_at >= blink_ms) {
            craft_led(!craft_led_state());
            blink_at = now;
        }
        if (watch_ms && now - watch_at >= watch_ms) {
            watch();
            watch_at = now;
        }
    }
}

// ---- about
//
// hello: the first program for every board craftcore knows, the same file for all of them. Everything craftcore gives
// (++id, ++ver, ++led, ++fw where the board has it), and a few commands of its own that need nothing wired to the board:
//
//   ++hello             says GREETING, and which board it is
//   ++blink [ms]        blink the LED every ms milliseconds; 0 stops
//   ++temp              the chip's own temperature, in degrees Celsius
//   ++vdd               the supply voltage, in volts
//   ++button            the board's button: 1 while pressed
//   ++pin PIN [0|1|in|up|down]   set a pin high or low, or make it an input (with a pull-up or pull-down); alone: read it
//   ++adc PIN           the voltage of a pin, in millivolts
//   ++watch [ms]        a line of what the board measures by itself every ms milliseconds, until ++watch 0
//   ++note [N [COUNT]]  an event into the log of what happened (++log), COUNT of them numbered from N
//
// A pin goes by the chip's own name for it: GP15, PA5, P0.13, DIO7, GPIO5. What a board does not have, it says.
// Any other line is answered with GREETING and the line itself.
