// SPDX-License-Identifier: Apache-2.0
// The line protocol: input from USB, TCP and Bluetooth, the commands every adapter has, and the main loop's share
// of the housekeeping.
#include "line.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "craft.h"
#include "fw.h"
#include "hardware/watchdog.h"
#include "id.h"
#include "pico/stdlib.h"
#if CRAFT_RADIO
#include "net.h"
#endif

static const craft_device_t *dev;
static craft_sink_t sink;       // replies go to the stream whose line is being handled
static bool trusted;

// The board's LED: on a Pico W it sits on the radio chip, on a Pico at PICO_DEFAULT_LED_PIN.
#if CRAFT_RADIO
void craft_led(bool on) { net_led(on); }
bool craft_led_state(void) { return net_led_state(); }
#elif defined(PICO_DEFAULT_LED_PIN)
static bool led_on, led_ready;
void craft_led(bool on) {
    if (!led_ready) { gpio_init(PICO_DEFAULT_LED_PIN); gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT); led_ready = true; }
    gpio_put(PICO_DEFAULT_LED_PIN, on);
    led_on = on;
}
bool craft_led_state(void) { return led_on; }
#else
void craft_led(bool on) { (void)on; }
bool craft_led_state(void) { return false; }
#endif

const craft_device_t *craft_device(void) { return dev; }
void craft_out(const void *p, size_t n) { sink(p, n); }
void craft_reply(const char *s) { craft_out(s, strlen(s)); }
bool craft_trusted(void) { return trusted; }

craft_link_t craft_link(void) { return (craft_link_t)sink; }
void craft_send(craft_link_t link, const char *text) { if (link) ((craft_sink_t)link)(text, strlen(text)); }

void craft_reply_int(int v) {
    char b[16];
    snprintf(b, sizeof b, "%d\n", v);
    craft_reply(b);
}

bool craft_is_cmd(const char *line, const char *name, const char **arg) {
    size_t n = strlen(name);
    if (strncmp(line, name, n) != 0 || (line[n] != 0 && line[n] != ' ')) return false;
    const char *a = line + n;
    while (*a == ' ') a++;
    *arg = *a ? a : NULL;
    return true;
}

#if CRAFT_RADIO
static void wifi(const char *a) {
    char b[192];
    if (a && !trusted) {
        craft_reply("error: Wi-Fi settings can only be changed over USB or Bluetooth\n");
        return;
    }
    if (a) {
        // "++wifi off" forgets the network; otherwise the first word is the name, the rest the password
        char ssid[33] = "", pass[64] = "";
        if (strcmp(a, "off") != 0) {
            // ssid is the first word, or a quoted name when it contains spaces: ++wifi "My Net" password
            const char *s = a, *e;
            if (*s == '"') { s++; e = strchr(s, '"'); if (!e) e = s + strlen(s); }
            else { e = strchr(s, ' '); if (!e) e = s + strlen(s); }
            size_t n = (size_t)(e - s);
            if (n >= sizeof ssid) n = sizeof ssid - 1;
            memcpy(ssid, s, n);
            const char *p = *e == '"' ? e + 1 : e;
            while (*p == ' ') p++;
            strncpy(pass, p, sizeof pass - 1);
        }
        bool ok = net_set_wifi(ssid, pass);
        memset(pass, 0, sizeof pass);
        if (!ok) { craft_reply("error: could not store the network settings\n"); return; }
    }
    net_status(b, sizeof b);
    craft_reply(b);
}
#endif

static void command(const char *line) {
    const char *a;
    char b[96];
    if (craft_is_cmd(line, "id", &a)) {
        id_line(b, sizeof b);
        craft_reply(b);
    } else if (craft_is_cmd(line, "ver", &a)) {
        snprintf(b, sizeof b, "%s, fw-pico " CRAFT_VERSION "\n", dev->what);
        craft_reply(b);
    } else if (craft_is_cmd(line, "fw", &a)) {
        fw_command(a, trusted, craft_reply);
    } else if (craft_is_cmd(line, "rst", &a)) {
        watchdog_reboot(0, 0, 10);
#if CRAFT_RADIO
    } else if (craft_is_cmd(line, "wifi", &a)) {
        wifi(a);
#else
    } else if (craft_is_cmd(line, "wifi", &a)) {
        craft_reply("no radio on this board\n");
#endif
    } else if (craft_is_cmd(line, "led", &a)) {
        if (a) craft_led(atoi(a) != 0); else craft_reply_int(craft_led_state());
    } else if (craft_is_cmd(line, "help", &a)) {
        craft_reply("++id (name on the network, serial number)  ++ver  ++fw (firmware update state)  "
                    "++wifi [ssid password | off]  ++led [0|1]  ++rst  ++help\n");
        if (dev->help) craft_reply(dev->help);
    } else if (!dev->command || !dev->command(line)) {
        craft_reply("error: unknown command, ++help lists them\n");
    }
}

void craft_feed(craft_input_t *in, int c) {
    if (in->escape) {
        in->escape = false;
    } else if (c == 27) {
        in->escape = true;
        return;
    } else if (c == '\r' || c == '\n') {
        in->line[in->len] = 0;
        sink = in->sink;
        trusted = in->trusted;
        if (in->len >= 2 && in->line[0] == '+' && in->line[1] == '+') command(in->line + 2);
        else if (in->len && dev->line) dev->line(in->line, in->len);
        memset(in->line, 0, in->len);   // the line may have carried a password
        in->len = 0;
        return;
    }
    if (in->len < sizeof in->line - 1) in->line[in->len++] = (char)c;
}

static void usb_sink(const void *data, size_t n) {
    const char *p = data;
    for (size_t i = 0; i < n; i++) putchar_raw(p[i]);
    stdio_flush();
}

void craft_init(const craft_device_t *device) {
    dev = device;
    stdio_init_all();
#if CRAFT_RADIO
    net_init();
#endif
    watchdog_enable(5000, true);
}

void craft_poll(void) {
    static craft_input_t usb_in = { .sink = usb_sink, .trusted = true };
    watchdog_update();
#if CRAFT_RADIO
    net_poll();
#endif
    fw_poll();
    // Everything that has arrived is taken at once: a firmware update sends long lines
    for (int c = getchar_timeout_us(CRAFT_RADIO ? 1000 : 100); c != PICO_ERROR_TIMEOUT; c = getchar_timeout_us(0)) craft_feed(&usb_in, c);
}
