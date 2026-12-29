// SPDX-License-Identifier: Apache-2.0
// The ESP32's part of craftcore (common/platform.h): the serial link, the LED, the unique id, the watchdog. The link is
// the chip's own USB serial port where it has one (ESP32-S3), and UART0, behind the board's USB chip, on an ESP32.
#include <string.h>

#include "craft.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "driver/usb_serial_jtag.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "fw.h"
#include "line.h"
#include "log.h"
#include "platform.h"
#include "radio.h"
#include "soc/soc_caps.h"
#include "start.h"

#if SOC_USB_SERIAL_JTAG_SUPPORTED
static void link_open(void) {
    usb_serial_jtag_driver_config_t c = { .tx_buffer_size = 2048, .rx_buffer_size = 2048 };
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&c));
}
static int link_read(void *to, size_t max) { return usb_serial_jtag_read_bytes(to, max, 1); }
static void link_sink(const void *data, size_t n) {
    static bool stuck;                  // a host that does not read is waited for once, not at every line
    const char *p = data;
    while (n) {
        int k = usb_serial_jtag_write_bytes(p, n > 512 ? 512 : n, stuck ? 0 : pdMS_TO_TICKS(200));
        stuck = k <= 0;
        if (stuck) return;
        p += k;
        n -= (size_t)k;
    }
}
static void link_flush(void) { usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(100)); }
#else
static void link_open(void) {
    uart_config_t c = { .baud_rate = 115200, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
                        .stop_bits = UART_STOP_BITS_1, .flow_ctrl = UART_HW_FLOWCTRL_DISABLE, .source_clk = UART_SCLK_DEFAULT };
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_0, 2048, 2048, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(UART_NUM_0, &c));
}
static int link_read(void *to, size_t max) {        // what there is, or the first byte that comes within a tick
    size_t n = 0;
    uart_get_buffered_data_len(UART_NUM_0, &n);
    return uart_read_bytes(UART_NUM_0, to, n == 0 ? 1 : n < max ? n : max, 1);
}
static void link_sink(const void *data, size_t n) { uart_write_bytes(UART_NUM_0, data, n); }
static void link_flush(void) { uart_wait_tx_done(UART_NUM_0, pdMS_TO_TICKS(100)); }
#endif

#ifdef CRAFT_LED_PIN
static bool led_on;
void craft_led(bool on) { gpio_set_level(CRAFT_LED_PIN, led_on = on); }
bool craft_led_state(void) { return led_on; }
static void led_open(void) {
    gpio_config_t c = { .pin_bit_mask = 1ull << CRAFT_LED_PIN, .mode = GPIO_MODE_OUTPUT };
    gpio_config(&c);
    craft_led(false);
}
#else
void craft_led(bool on) { (void)on; }
bool craft_led_state(void) { return false; }
static void led_open(void) {}
#endif

size_t craft_platform_uid(uint8_t *out, size_t max) {       // the chip's MAC address
    uint8_t mac[6];
    esp_efuse_mac_get_default(mac);
    size_t n = max < sizeof mac ? max : sizeof mac;
    memcpy(out, mac, n);
    return n;
}

void craft_platform_reboot(void) {
    link_flush();
    vTaskDelay(pdMS_TO_TICKS(20));
    esp_restart();
}

uint32_t craft_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

const char craft_platform_help[] =
    "++wifi [ssid password | off]  ++last (why it started)  ++hang [fault] (stop, for the watchdog to restart it)  ";

// "++wifi off" forgets the network; otherwise the first word is the name, in quotes if it has spaces, the rest the password
bool craft_platform_command(const char *line, bool trusted) {
    const char *a;
    char b[160], ssid[33] = "", pass[65] = "";
    if (craft_is_cmd(line, "last", &a)) {
        start_say();
        return true;
    }
    if (craft_is_cmd(line, "hang", &a)) {
        if (!trusted) { craft_reply("error: only over USB or Bluetooth\n"); return true; }
        craft_reply("ok, hanging: the watchdog restarts the chip in 5 s\n");
        link_flush();
        vTaskDelay(pdMS_TO_TICKS(20));
        start_hang(a);
    }
    if (!craft_is_cmd(line, "wifi", &a)) return false;
    if (a && !trusted) {
        craft_reply("error: Wi-Fi settings can only be changed over USB or Bluetooth\n");
        return true;
    }
    if (a) {
        if (strcmp(a, "off") != 0) {
            const char *s = a + (*a == '"');
            size_t n = strcspn(s, *a == '"' ? "\"" : " ");
            const char *p = s + n + (s[n] == '"');
            if (n >= sizeof ssid) n = sizeof ssid - 1;
            memcpy(ssid, s, n);
            strncpy(pass, p + strspn(p, " "), sizeof pass - 1);
        }
        bool ok = net_set_wifi(ssid, pass);
        memset(pass, 0, sizeof pass);
        if (!ok) { craft_reply("error: could not store the network settings\n"); return true; }
    }
    net_status(b, sizeof b);
    craft_reply(b);
    return true;
}

void craft_init(const craft_device_t *device) {
    craft_set_device(device);
    led_open();
    link_open();
    start_read();
    net_init();
    ble_init();
    esp_task_wdt_add(NULL);             // this task comes to craft_poll() at least every five seconds
}

void craft_poll(void) {
    static craft_input_t in = { .sink = link_sink, .trusted = true };
    static char b[512];
    esp_task_wdt_reset();
    fw_poll();
    net_poll();
    ble_poll();
#if CRAFT_LOG
    craft_log_poll();
#endif
    int n = link_read(b, sizeof b);
    for (int i = 0; i < n; i++) craft_feed(&in, (uint8_t)b[i]);
}
