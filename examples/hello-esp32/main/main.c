// SPDX-License-Identifier: Apache-2.0
// hello: an ESP32-S3 or ESP32 board to try craftcore with. Everything craftcore gives (++id, ++ver, ++led, ++fw), and a
// few commands of its own that need nothing wired to the board:
//
//   ++blink [ms]        blink the LED every ms milliseconds; 0 stops
//   ++temp              the chip's own temperature, in degrees Celsius (an ESP32-S3)
//   ++adc GPIO5         the voltage on a pin, in millivolts
//   ++pin GPIO5 [0|1|in|up|down]   set a pin high or low, or make it an input (with a pull-up or pull-down); alone: read it
//   ++watch [ms]        a line with the temperature every ms milliseconds, until ++watch 0
//
//   ++note [N [COUNT]]  events of its own into the log (++log): N, N + 1 …
//
// Any other line is answered with "hello, " and the line.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "craft.h"
#include "hal.h"
#include "log.h"
#include "soc/soc_caps.h"
#if SOC_TEMP_SENSOR_SUPPORTED
#include "driver/temperature_sensor.h"
#endif

static uint32_t blink_ms, watch_ms, blink_at, watch_at;
static craft_link_t watch_link;

static bool temp(float *c) {
#if SOC_TEMP_SENSOR_SUPPORTED
    static temperature_sensor_handle_t t;
    if (!t) {
        temperature_sensor_config_t k = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
        if (temperature_sensor_install(&k, &t) != ESP_OK) { t = NULL; return false; }
        temperature_sensor_enable(t);
    }
    return temperature_sensor_get_celsius(t, c) == ESP_OK;
#else
    (void)c;
    return false;
#endif
}

// The pin a command names, taken for this program the first time
static int named(const char *a, const char **rest) {
    static bool mine[CRAFT_PINS];
    char name[12];
    size_t n = a ? strcspn(a, " ") : 0;
    if (n && n < sizeof name) {
        memcpy(name, a, n);
        name[n] = 0;
        int p = craft_pin(name);
        if (p >= 0 && (mine[p] || craft_pin_take(p))) {
            mine[p] = true;
            *rest = a + n + strspn(a + n, " ");
            return p;
        }
    }
    craft_reply("error: no such pin, or the board's own\n");
    return -1;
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
    const char *a, *what;
    char b[48];
    float c;
    if (craft_is_cmd(line, "blink", &a)) {
        blink_ms = a ? (uint32_t)atoi(a) : 250;
        blink_at = craft_ms();
        if (!blink_ms) craft_led(false);
        craft_reply_int((int)blink_ms);
    } else if (craft_is_cmd(line, "temp", &a)) {
        if (temp(&c)) { snprintf(b, sizeof b, "%.1f\n", (double)c); craft_reply(b); }
        else craft_reply("error: this chip has no temperature sensor\n");
    } else if (craft_is_cmd(line, "adc", &a)) {
        int p = named(a, &what);
        if (p < 0) return true;
        int mv = craft_adc(p);
        if (mv < 0) craft_reply("error: no analog input on that pin\n"); else craft_reply_int(mv);
    } else if (craft_is_cmd(line, "pin", &a)) {
        int p = named(a, &what);
        if (p < 0) return true;
        if (!strcmp(what, "0") || !strcmp(what, "1")) { craft_pin_write(p, what[0] == '1'); craft_pin_mode(p, CRAFT_PIN_OUT); }
        else if (!strcmp(what, "in")) craft_pin_mode(p, CRAFT_PIN_IN);
        else if (!strcmp(what, "up")) craft_pin_mode(p, CRAFT_PIN_UP);
        else if (!strcmp(what, "down")) craft_pin_mode(p, CRAFT_PIN_DOWN);
        else if (*what) { craft_reply("error: ++pin GPIO5 [0|1|in|up|down]\n"); return true; }
        craft_wait_us(20);
        craft_reply_int(craft_pin_read(p));
    } else if (craft_is_cmd(line, "watch", &a)) {
        watch_ms = a ? (uint32_t)atoi(a) : 1000;
        if (watch_ms && watch_ms < 50) watch_ms = 50;
        watch_link = craft_link();
        watch_at = craft_ms();
        craft_reply_int((int)watch_ms);
#if CRAFT_LOG
    } else if (craft_is_cmd(line, "note", &a)) {
        char *end = NULL;
        if (!craft_trusted()) { craft_reply("error: only over USB or Bluetooth\n"); return true; }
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

void app_main(void) {
    static const craft_device_t device = {
        .name = "hello", .title = "Hello", .what = "Hardcraft hello, an ESP32 to try",
        .command = command, .line = line,
        .help = "++blink [ms]  ++temp  ++adc GPIO5  ++pin GPIO5 [0|1|in|up|down]  ++watch [ms]" NOTE_HELP "\n",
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
        if (blink_ms && (int32_t)(now - blink_at) >= 0) {
            craft_led(!craft_led_state());
            blink_at = now + blink_ms;
        }
        if (watch_ms && (int32_t)(now - watch_at) >= 0) {
            char b[32];
            float c = 0;
            temp(&c);
            snprintf(b, sizeof b, "temp %.1f\n", (double)c);
            craft_send(watch_link, b);
            watch_at = now + watch_ms;
        }
    }
}
