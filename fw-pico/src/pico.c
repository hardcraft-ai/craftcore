// SPDX-License-Identifier: Apache-2.0
// The Pico's part of craftcore (common/platform.h): USB serial through the Pico SDK's stdio, the radio's links, the
// LED, the unique id, ++wifi, and the main loop's share of the housekeeping.
#include <stdio.h>
#include <string.h>

#include "craft.h"
#include "fw.h"
#include "hardware/watchdog.h"
#include "line.h"
#include "pico/stdlib.h"
#include "pico/unique_id.h"
#include "platform.h"
#if CRAFT_RADIO
#include "net.h"
#endif

// The board's LED: on a Pico W it sits on the radio chip, on a Pico at PICO_DEFAULT_LED_PIN.
// Some boards light it with a low pin (the green one of a Tiny 2040's three).
#if CRAFT_RADIO
void craft_led(bool on) { net_led(on); }
bool craft_led_state(void) { return net_led_state(); }
#elif defined(PICO_DEFAULT_LED_PIN)
#ifndef PICO_DEFAULT_LED_PIN_INVERTED
#define PICO_DEFAULT_LED_PIN_INVERTED 0
#endif
static bool led_on, led_ready;
void craft_led(bool on) {
    if (!led_ready) gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_put(PICO_DEFAULT_LED_PIN, on != PICO_DEFAULT_LED_PIN_INVERTED);
    if (!led_ready) { gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT); led_ready = true; }
    led_on = on;
}
bool craft_led_state(void) { return led_on; }
#else
void craft_led(bool on) { (void)on; }
bool craft_led_state(void) { return false; }
#endif

size_t craft_platform_uid(uint8_t *out, size_t max) {
    pico_unique_board_id_t id;
    pico_get_unique_board_id(&id);
    size_t n = PICO_UNIQUE_BOARD_ID_SIZE_BYTES < max ? PICO_UNIQUE_BOARD_ID_SIZE_BYTES : max;
    memcpy(out, id.id, n);
    return n;
}

// The main loop would go on feeding the watchdog, so it does not go back there; the time lets USB send what is waiting
void craft_platform_reboot(void) {
    watchdog_reboot(0, 0, 10);
    for (;;) tight_loop_contents();
}

uint32_t craft_ms(void) { return to_ms_since_boot(get_absolute_time()); }

const char craft_platform_help[] = "++wifi [ssid password | off]  ";

#if CRAFT_RADIO
static void wifi(const char *a, bool trusted) {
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

bool craft_platform_command(const char *line, bool trusted) {
    const char *a;
    if (!craft_is_cmd(line, "wifi", &a)) return false;
#if CRAFT_RADIO
    wifi(a, trusted);
#else
    (void)trusted;
    craft_reply("no radio on this board\n");
#endif
    return true;
}

static void usb_sink(const void *data, size_t n) {
    const char *p = data;
    for (size_t i = 0; i < n; i++) putchar_raw(p[i]);
    stdio_flush();
}

void craft_init(const craft_device_t *device) {
    craft_set_device(device);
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
