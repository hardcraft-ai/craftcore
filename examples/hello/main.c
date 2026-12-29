// SPDX-License-Identifier: Apache-2.0
// hello: a Raspberry Pi Pico to try craftcore with. Everything craftcore gives (++id, ++ver, ++led, ++fw, on a
// Pico W also Wi-Fi and Bluetooth), and a few commands of its own that need nothing wired to the board:
//
//   ++blink [ms]        blink the LED every ms milliseconds; 0 stops
//   ++temp              the chip's own temperature, in degrees Celsius
//   ++adc N             the voltage on ADC input N (0..2 = GP26..GP28; a Tiny 2040 also 3 = GP29)
//   ++pin N [0|1|in|up|down]   set GPIO N high or low, or make it an input (with a pull-up or pull-down); alone: read it
//   ++watch [ms]        a line with the temperature every ms milliseconds, until ++watch 0
//   ++note [N [COUNT]]  an event into the log of what happened (++log), COUNT of them numbered from N
//   ++bootsel           restart into the Pico's own USB drive, to drop another .uf2 on it
//
// Any other line is answered with "hello, " and the line.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "craft.h"
#include "log.h"
#include "hardware/adc.h"
#include "hardware/gpio.h"
#include "pico/bootrom.h"
#include "pico/stdlib.h"

#ifdef TINY2040_NUM_ADC_PINS
#define ADC_LAST 3                      // a Tiny 2040 brings GP29 out; on a Pico it measures the supply
#define ADC_HELP "0..3"
#define BOARD_PIN(n) ((n) == 23)        // its button, which is also BOOTSEL
#define BOARD_PINS "the button"
#else
#define ADC_LAST 2
#define ADC_HELP "0..2"
#define BOARD_PIN(n) ((n) == 23 || (n) == 24 || (n) == 25 || (n) == 29)
#define BOARD_PINS "power, USB, LED"
#endif

static uint32_t blink_ms, watch_ms;
static absolute_time_t blink_at, watch_at;
static craft_link_t watch_link;

static float volts(int input) {
    adc_select_input(input);
    return adc_read() * 3.3f / 4096.0f;
}

static float chip_temp(void) {
    return 27.0f - (volts(4) - 0.706f) / 0.001721f;   // the RP2040 and RP2350 datasheets' formula for the sensor
}

static void reply_f(const char *fmt, double v) {
    char b[48];
    snprintf(b, sizeof b, fmt, v);
    craft_reply(b);
}

static bool pin(const char *a) {
    char *end;
    long n = strtol(a, &end, 10);
    if (end == a || n < 0 || n > 29) { craft_reply("error: ++pin N [0|1|in|up|down], N 0..29\n"); return true; }
    while (*end == ' ') end++;
    if (BOARD_PIN(n)) {
        // On a Pico these run the power supply, sense USB, drive the LED or measure VSYS: read only
        if (*end) { craft_reply("error: that pin belongs to the board (" BOARD_PINS "); read it only\n"); return true; }
    }
    gpio_init((uint)n);
    if (!strcmp(end, "1") || !strcmp(end, "0")) {
        gpio_set_dir((uint)n, GPIO_OUT);
        gpio_put((uint)n, end[0] == '1');
    } else if (!strcmp(end, "in") || !strcmp(end, "up") || !strcmp(end, "down")) {
        gpio_set_dir((uint)n, GPIO_IN);
        gpio_set_pulls((uint)n, end[0] == 'u', end[0] == 'd');
    } else if (*end) {
        craft_reply("error: ++pin N [0|1|in|up|down]\n");
        return true;
    }
    char b[32];
    snprintf(b, sizeof b, "GP%ld %d\n", n, gpio_get((uint)n));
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
        blink_at = get_absolute_time();
        if (!blink_ms) craft_led(false);
        craft_reply_int((int)blink_ms);
    } else if (craft_is_cmd(line, "temp", &a)) {
        reply_f("%.1f\n", chip_temp());
    } else if (craft_is_cmd(line, "adc", &a)) {
        int n = a ? atoi(a) : 0;
        if (n < 0 || n > ADC_LAST) { craft_reply("error: ++adc " ADC_HELP ", from GP26 up\n"); return true; }
        adc_gpio_init(26 + n);
        reply_f("%.3f\n", volts(n));
    } else if (craft_is_cmd(line, "pin", &a)) {
        return pin(a ? a : "");
    } else if (craft_is_cmd(line, "watch", &a)) {
        watch_ms = a ? (uint32_t)atoi(a) : 1000;
        if (watch_ms && watch_ms < 50) watch_ms = 50;
        watch_link = craft_link();
        watch_at = get_absolute_time();
        craft_reply_int((int)watch_ms);
    } else if (craft_is_cmd(line, "bootsel", &a)) {
        if (!craft_trusted()) { craft_reply("error: over USB or Bluetooth only\n"); return true; }
        craft_reply("ok, the Pico's drive comes up in a moment\n");
        sleep_ms(100);
        reset_usb_boot(0, 0);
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
        .name = "hello", .title = "Hello", .what = "Hardcraft hello, a Pico to try",
        .command = command, .line = line,
        .help = "++blink [ms]  ++temp  ++adc " ADC_HELP "  ++pin N [0|1|in|up|down]  ++watch [ms]" NOTE_HELP "  ++bootsel\n",
    };
    adc_init();
    adc_set_temp_sensor_enabled(true);
#if CRAFT_LOG
    craft_log_names(events);
#endif
    craft_init(&device);
    for (;;) {
        craft_poll();
#if CRAFT_LOG
        note_poll();
#endif
        absolute_time_t now = get_absolute_time();
        if (blink_ms && absolute_time_diff_us(blink_at, now) >= 0) {
            craft_led(!craft_led_state());
            blink_at = delayed_by_ms(now, blink_ms);
        }
        if (watch_ms && absolute_time_diff_us(watch_at, now) >= 0) {
            char b[32];
            snprintf(b, sizeof b, "temp %.1f\n", chip_temp());
            craft_send(watch_link, b);
            watch_at = delayed_by_ms(now, watch_ms);
        }
    }
}
