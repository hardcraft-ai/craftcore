// SPDX-License-Identifier: Apache-2.0
// hello: a MAX32657EVKIT to try craftcore with. Everything craftcore gives (++id, ++ver, ++led), and a few commands of
// its own that need nothing wired to the board:
//
//   ++blink [ms]        blink the LED every ms milliseconds; 0 stops
//   ++button            the kit's button SW2: 1 while pressed
//   ++pin P0.3 [0|1|in|up|down]   set a pin high or low, or make it an input (with a pull-up or pull-down); alone: read it
//   ++flash [ADDR]      32 bytes of the flash in hex, and how many of its 16-byte units there are blank
//   ++watch [ms]        a line with the button's state every ms milliseconds, until ++watch 0
//   ++note [N [COUNT]]  an event into the log of what happened (++log), COUNT of them numbered from N
//
// Any other line is answered with "hello, " and the line.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "craft.h"
#include "log.h"
#include "max32.h"

#define BUTTON 12           // P0.12, low when pressed

static uint32_t blink_ms, watch_ms, blink_at, watch_at;
static craft_link_t watch_link;

static bool pin_read(int n) { return (MXC_GPIO0->in >> n) & 1; }

static void pin_input(int n, char pull) {
    uint32_t bit = 1u << n;
    MXC_GPIO0->outen_clr = bit;
    if (pull == 'u' || pull == 'd') MXC_GPIO0->padctrl |= bit; else MXC_GPIO0->padctrl &= ~bit;
    if (pull == 'u') MXC_GPIO0->pssel |= bit; else MXC_GPIO0->pssel &= ~bit;
    MXC_GPIO0->inen |= bit;
    MXC_GPIO0->en0_set = bit;
}

static bool pin(const char *a) {
    static const char usage[] = "error: ++pin P0.3 [0|1|in|up|down], pins P0.0..P0.13\n";
    char *end = NULL;
    long n = a && !strncmp(a, "P0.", 3) ? strtol(a + 3, &end, 10) : -1;
    if (n < 0 || n > 13 || end == a + 3) { craft_reply(usage); return true; }
    while (*end == ' ') end++;
    if ((n == CRAFT_TX_PIN || n == CRAFT_RX_PIN) && *end) {
        craft_reply("error: that pin is the serial port's; read it only\n");
        return true;
    }
    uint32_t bit = 1u << n;
    if (!strcmp(end, "1") || !strcmp(end, "0")) {
        if (end[0] == '1') MXC_GPIO0->out_set = bit; else MXC_GPIO0->out_clr = bit;
        MXC_GPIO0->inen |= bit;                                     // the input on too, to read the pin itself
        MXC_GPIO0->en0_set = bit;
        MXC_GPIO0->outen_set = bit;
    } else if (!strcmp(end, "in") || !strcmp(end, "up") || !strcmp(end, "down")) {
        pin_input((int)n, end[0]);
    } else if (*end) {
        craft_reply(usage);
        return true;
    }
    for (volatile int i = 0; i < 400; i++) {}                       // a pull takes a moment
    char b[24];
    snprintf(b, sizeof b, "P0.%ld %d\n", n, pin_read((int)n));
    craft_reply(b);
    return true;
}

static void flash(const char *a) {
    uint32_t at = a ? (uint32_t)strtoul(a, NULL, 16) : MAX32_FLASH;
    uint8_t d[32];
    char b[16 + 2 * sizeof d + 24];
    int blank = max32_flash_read(at, d, sizeof d), n;
    if (blank < 0) { craft_reply("error: not readable flash (it is 11000000..110fffff)\n"); return; }
    n = snprintf(b, sizeof b, "%08lx ", (unsigned long)at);
    for (size_t i = 0; i < sizeof d; i++) n += snprintf(b + n, sizeof b - n, "%02x", d[i]);
    snprintf(b + n, sizeof b - n, " blank %d\n", blank);
    craft_reply(b);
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
        craft_reply_int(!pin_read(BUTTON));
    } else if (craft_is_cmd(line, "pin", &a)) {
        return pin(a);
    } else if (craft_is_cmd(line, "flash", &a)) {
        flash(a);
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
        .name = "hello", .title = "Hello", .what = "Hardcraft hello, a MAX32657 to try",
        .command = command, .line = line,
        .help = "++blink [ms]  ++button  ++pin P0.3 [0|1|in|up|down]  ++flash [ADDR]  ++watch [ms]" NOTE_HELP "\n",
    };
    craft_init(&device);
#if CRAFT_LOG
    craft_log_names(events);
#endif
    pin_input(BUTTON, 'u');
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
            craft_send(watch_link, pin_read(BUTTON) ? "button 0\n" : "button 1\n");
            watch_at = now;
        }
    }
}
