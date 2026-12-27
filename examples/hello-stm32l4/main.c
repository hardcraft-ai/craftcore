// SPDX-License-Identifier: Apache-2.0
// hello: a board with an STM32L4 to try craftcore with. Everything craftcore gives (++id, ++ver, ++led, ++dfu),
// and a few commands of its own that need nothing wired to the board:
//
//   ++blink [ms]        blink the LED every ms milliseconds; 0 stops
//   ++temp              the chip's own temperature, in degrees Celsius
//   ++vdd               the supply voltage, measured against the chip's own reference
//   ++pin PA5 [0|1|in|up|down]   set a pin high or low, or make it an input (with a pull-up or pull-down); alone: read it
//   ++adc PA5           the voltage of a pin, in millivolts
//   ++watch [ms]        a line with the temperature every ms milliseconds, until ++watch 0
//   ++sleep MS [deep]   sleep for MS milliseconds, the USB port gone meanwhile; deep: with the RAM off
//   ++note [N [COUNT]]  an event into the log of what happened (++log), COUNT of them numbered from N
//
// Any other line is answered with "hello, " and the line.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "craft.h"
#include "hal.h"
#include "log.h"
#include "sleep.h"
#include "stm32l4.h"

static uint32_t blink_ms, watch_ms, blink_at, watch_at;
static craft_link_t watch_link;
static uint32_t sleep_ms, sleep_at;
static bool sleep_deep;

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
    if (p < 0) { craft_reply("error: ++pin PA5 [0|1|in|up|down]; not the LED, the USB port's or the debug port's pins\n"); return; }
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

// "23.4": the chip's temperature, after a prefix
static void say_temp(char *b, size_t max, const char *prefix) {
    const int t = l4_temperature();
    snprintf(b, max, "%s%s%d.%d\n", prefix, t < 0 ? "-" : "", abs(t) / 10, abs(t) % 10);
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
    char b[32];
    if (craft_is_cmd(line, "blink", &a)) {
        blink_ms = a ? (uint32_t)atoi(a) : 250;
        blink_at = craft_ms();
        if (!blink_ms) craft_led(false);
        craft_reply_int((int)blink_ms);
    } else if (craft_is_cmd(line, "temp", &a)) {
        say_temp(b, sizeof b, "");
        craft_reply(b);
    } else if (craft_is_cmd(line, "vdd", &a)) {
        const int mv = l4_supply();
        snprintf(b, sizeof b, "%d.%03d\n", mv / 1000, mv % 1000);
        craft_reply(b);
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
    } else if (craft_is_cmd(line, "sleep", &a)) {
        char *end = NULL;
        const uint32_t ms = a ? (uint32_t)strtoul(a, &end, 10) : 0;
        if (!craft_trusted()) { craft_reply("error: only over USB or a cable\n"); return true; }
        if (!ms || (*end && strcmp(end, " deep"))) { craft_reply("error: ++sleep MS [deep]\n"); return true; }
        sleep_ms = ms;
        sleep_deep = *end;
        sleep_at = craft_ms();
        craft_reply_int((int)ms);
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
        .name = "hello", .title = "Hello", .what = "Hardcraft hello, an STM32L4 to try",
        .command = command, .line = line,
        .help = "++blink [ms]  ++temp  ++vdd  ++pin PA5 [0|1|in|up|down]  ++adc PA5  ++watch [ms]  ++sleep MS [deep]" NOTE_HELP "\n",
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
        uint32_t now = craft_ms();
        if (sleep_ms && now - sleep_at >= 100) {                    // the reply has gone
            const bool usb = usb_down();
            if (sleep_deep) craft_sleep_deep(sleep_ms);
            craft_sleep(sleep_ms);
            sleep_ms = 0;
            if (usb) usb_init();
            now = craft_ms();
        }
        if (blink_ms && now - blink_at >= blink_ms) {
            craft_led(!craft_led_state());
            blink_at = now;
        }
        if (watch_ms && now - watch_at >= watch_ms) {
            char b[32];
            say_temp(b, sizeof b, "temp ");
            craft_send(watch_link, b);
            watch_at = now;
        }
    }
}
