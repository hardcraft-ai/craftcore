// SPDX-License-Identifier: Apache-2.0
// hello: an ST NUCLEO-WBA55CG to try craftcore with. Everything craftcore gives (++id, ++ver, ++led),
// and a few commands of its own that need nothing wired to the board:
//
//   ++blink [ms]        blink the LED every ms milliseconds; 0 stops
//   ++button            the board's button: 1 while pressed
//   ++pin PA5 [0|1|in|up|down]   set a pin high or low, or make it an input (with a pull-up or pull-down); alone: read it
//   ++adc PA5           the voltage of a pin, in millivolts
//   ++watch [ms]        a line with the button's state every ms milliseconds, until ++watch 0
//   ++note [N [COUNT]]  an event into the log of what happened (++log), COUNT of them numbered from N
//
// Any other line is answered with "hello, " and the line.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "craft.h"
#include "hal.h"
#include "log.h"

static int button = -1;
#ifdef HELLO_BUTTON_LOW
static const bool button_low = true;    // the button pulls its pin to ground
#else
static const bool button_low = false;   // the button pulls its pin high
#endif
static uint32_t blink_ms, watch_ms, blink_at, watch_at;
static craft_link_t watch_link;

// The pin named first in a command's arguments; *rest gets what follows it
static int pin_of(const char *a, const char **rest) {
    char name[8];
    size_t n = a ? strcspn(a, " ") : 0;
    if (!n || n >= sizeof name) return -1;
    memcpy(name, a, n);
    name[n] = 0;
    *rest = a + n + strspn(a + n, " ");
    return craft_pin(name);
}

static void pin(const char *a) {
    const char *how;
    const int p = pin_of(a, &how);
    if (p < 0) { craft_reply("error: ++pin PA5 [0|1|in|up|down]; not the LED, the serial port's or the debug port's pins\n"); return; }
    if (!strcmp(how, "0") || !strcmp(how, "1")) {
        craft_pin_write(p, how[0] == '1');
        craft_pin_mode(p, CRAFT_PIN_OUT);
    } else if (!strcmp(how, "in")) craft_pin_mode(p, CRAFT_PIN_IN);
    else if (!strcmp(how, "up")) craft_pin_mode(p, CRAFT_PIN_UP);
    else if (!strcmp(how, "down")) craft_pin_mode(p, CRAFT_PIN_DOWN);
    else if (*how) { craft_reply("error: ++pin PA5 [0|1|in|up|down]\n"); return; }
    craft_wait_us(50);                                              // a pull takes a moment
    craft_reply_int(craft_pin_read(p));
}

static void adc(const char *a) {
    const char *rest;
    const int p = pin_of(a, &rest);
    const int mv = p < 0 ? -1 : craft_hal_adc(p);
    char b[24];
    if (mv < 0) { craft_reply("error: ++adc PA5, a pin with an ADC input\n"); return; }
    snprintf(b, sizeof b, "%d mV\n", mv);
    craft_reply(b);
}

static bool pressed(void) { return button >= 0 && craft_pin_read(button) != button_low; }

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
    } else if (craft_is_cmd(line, "button", &a)) {
        craft_reply_int(pressed());
    } else if (craft_is_cmd(line, "pin", &a)) {
        pin(a);
    } else if (craft_is_cmd(line, "adc", &a)) {
        adc(a);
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
        .name = "hello", .title = "Hello", .what = "Hardcraft hello, an ST Nucleo to try",
        .command = command, .line = line,
        .help = "++blink [ms]  ++button  ++pin PA5 [0|1|in|up|down]  ++adc PA5  ++watch [ms]" NOTE_HELP "\n",
    };
#if CRAFT_LOG
    craft_log_names(events);
#endif
    craft_init(&device);
    button = craft_pin(HELLO_BUTTON);
    if (button >= 0) craft_pin_mode(button, button_low ? CRAFT_PIN_UP : CRAFT_PIN_DOWN);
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
            craft_send(watch_link, pressed() ? "button 1\n" : "button 0\n");
            watch_at = now;
        }
    }
}
