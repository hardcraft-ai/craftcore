// SPDX-License-Identifier: Apache-2.0
// hello: an EFR32MG22, EFR32MG24 or SiMG301 board to try craftcore with. Everything craftcore gives (++id, ++ver, ++led), and a few
// commands of its own that need nothing wired to the board:
//
//   ++blink [ms]        blink the LED every ms milliseconds; 0 stops
//   ++temp              the chip's own temperature, in degrees Celsius
//   ++pin PA4 [0|1|in|up|down]   set a pin high or low, or make it an input (with a pull-up or pull-down); alone: read it
//   ++watch [ms]        a line with the temperature every ms milliseconds, until ++watch 0
//   ++note [N [COUNT]]  an event into the log of what happened (++log), COUNT of them numbered from N (a SiMG301, an EFR32MG24)
//
// Any other line is answered with "hello, " and the line.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "craft.h"
#include "efr32.h"
#include "log.h"

static uint32_t blink_ms, watch_ms, blink_at, watch_at;
static craft_link_t watch_link;

// The energy management unit measures the die temperature by itself: kelvins with two fractional bits
static int temp_tenths(void) {
    uint32_t q = EMU->TEMP & (_EMU_TEMP_TEMP_MASK | _EMU_TEMP_TEMPLSB_MASK);     // quarter kelvins
    return (int)(q * 10 / 4) - 2732;
}

static void reply_tenths(const char *prefix, int v, craft_link_t to) {
    char b[48];
    snprintf(b, sizeof b, "%s%s%d.%d\n", prefix, v < 0 ? "-" : "", abs(v) / 10, abs(v) % 10);
    if (to) craft_send(to, b); else craft_reply(b);
}

// ---- pins by name: PA0..PD15 (the chip has fewer; the others read 0)

static bool pin(const char *a) {
    if (!a || a[0] != 'P' || a[1] < 'A' || a[1] > 'D') { craft_reply("error: ++pin PA4 [0|1|in|up|down]\n"); return true; }
    int port = a[1] - 'A';
    char *end;
    long n = strtol(a + 2, &end, 10);
    if (end == a + 2 || n < 0 || n > 15) { craft_reply("error: ++pin PA4 [0|1|in|up|down], pins 0..15\n"); return true; }
    while (*end == ' ') end++;
    if (port == 0 && n >= 1 && n <= 2 && *end) {
        craft_reply("error: that pin belongs to the debug port; read it only\n");
        return true;
    }
    volatile uint32_t *mode = n < 8 ? &GPIO->P[port].MODEL : &GPIO->P[port].MODEH;
    int sh = (int)(n % 8) * 4;
    uint32_t m = 0;
    if (!strcmp(end, "1") || !strcmp(end, "0")) {
        if (end[0] == '1') GPIO->P_SET[port].DOUT = 1u << n; else GPIO->P_CLR[port].DOUT = 1u << n;
        m = _GPIO_P_MODEL_MODE0_PUSHPULL;
    } else if (!strcmp(end, "in")) {
        m = _GPIO_P_MODEL_MODE0_INPUT;
    } else if (!strcmp(end, "up") || !strcmp(end, "down")) {
        // a pull, up or down by the pin's output bit
        if (end[0] == 'u') GPIO->P_SET[port].DOUT = 1u << n; else GPIO->P_CLR[port].DOUT = 1u << n;
        m = _GPIO_P_MODEL_MODE0_INPUTPULL;
    } else if (*end) {
        craft_reply("error: ++pin PA4 [0|1|in|up|down]\n");
        return true;
    } else {
        m = (*mode >> sh) & 0xf;
        if (!m) m = _GPIO_P_MODEL_MODE0_INPUT;                  // reading needs the input on
    }
    *mode = (*mode & ~(0xfu << sh)) | (m << sh);
    char b[24];
    snprintf(b, sizeof b, "P%c%ld %d\n", 'A' + port, n, (int)((GPIO->P[port].DIN >> n) & 1));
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
        .name = "hello", .title = "Hello", .what = "Hardcraft hello, a Silicon Labs board to try",
        .command = command, .line = line,
        .help = "++blink [ms]  ++temp  ++pin PA4 [0|1|in|up|down]  ++watch [ms]" NOTE_HELP "\n",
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
