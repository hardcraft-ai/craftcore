// SPDX-License-Identifier: Apache-2.0
// The ESP32's pins for common/hal.h: "GPIO5", as in the datasheet, or "IO5", as on many boards
#include "hal.h"

#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_rom_gpio.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "modes.h"
#include "sdkconfig.h"
#include "soc/gpio_sig_map.h"

uint8_t hal_mode[CRAFT_PINS];           // as last asked: analog reading turns the pin off, and puts this back

int craft_pin(const char *name) {
    if (!name) return -1;
    const char *d = !strncmp(name, "GPIO", 4) ? name + 4 : !strncmp(name, "IO", 2) ? name + 2 : "";
    char *end;
    if (*d < '0' || *d > '9') return -1;
    long n = strtol(d, &end, 10);
    if (*end || n >= CRAFT_PINS || !GPIO_IS_VALID_GPIO(n)) return -1;
#ifdef CRAFT_LED_PIN
    if (n == CRAFT_LED_PIN) return -1;
#endif
#if CONFIG_IDF_TARGET_ESP32S3
    if (n == 19 || n == 20 || (n >= 26 && n <= 32)) return -1;      // USB, and the flash
#elif CONFIG_IDF_TARGET_ESP32C3
    if (n >= 12 && n <= 19) return -1;                              // the flash, and USB (18, 19)
#elif CONFIG_IDF_TARGET_ESP32C6
    if (n == 12 || n == 13 || (n >= 24 && n <= 30)) return -1;      // USB, and the flash
#else
    if (n == 1 || n == 3 || (n >= 6 && n <= 11)) return -1;         // the serial port, and the flash
#endif
    return (int)n;
}

void craft_pin_mode(int pin, int mode) {
    const gpio_num_t p = (gpio_num_t)pin;
    hal_mode[pin] = (uint8_t)mode;
    if (mode == CRAFT_PIN_OUT && !GPIO_IS_VALID_OUTPUT_GPIO(pin)) mode = CRAFT_PIN_IN;      // an ESP32's 34 to 39
    esp_rom_gpio_pad_select_gpio((uint32_t)pin);
    if (mode == CRAFT_PIN_OUT) {
        esp_rom_gpio_connect_out_signal((uint32_t)pin, SIG_GPIO_OUT_IDX, false, false);     // no longer a part's
        gpio_set_pull_mode(p, GPIO_FLOATING);
        gpio_set_direction(p, GPIO_MODE_INPUT_OUTPUT);
    } else {
        gpio_set_direction(p, GPIO_MODE_INPUT);
        if (GPIO_IS_VALID_OUTPUT_GPIO(pin))
            gpio_set_pull_mode(p, mode == CRAFT_PIN_UP ? GPIO_PULLUP_ONLY : mode == CRAFT_PIN_DOWN ? GPIO_PULLDOWN_ONLY : GPIO_FLOATING);
    }
}

void craft_pin_write(int pin, bool high) { gpio_set_level((gpio_num_t)pin, high); }
bool craft_pin_read(int pin) { return gpio_get_level((gpio_num_t)pin); }
void craft_wait_us(uint32_t us) { esp_rom_delay_us(us); }
uint32_t craft_us(void) { return (uint32_t)esp_timer_get_time(); }

static void edge(void *pin) { craft_hal_edge((int)(intptr_t)pin); }

bool craft_hal_edges(int pin, int edges) {
    static bool ready;
    const gpio_num_t p = (gpio_num_t)pin;
    if (!ready) ready = gpio_install_isr_service(0) == ESP_OK;
    gpio_intr_disable(p);
    gpio_isr_handler_remove(p);
    if (!edges) return true;
    gpio_set_intr_type(p, edges == (CRAFT_RISING | CRAFT_FALLING) ? GPIO_INTR_ANYEDGE
                          : edges == CRAFT_RISING ? GPIO_INTR_POSEDGE : GPIO_INTR_NEGEDGE);
    return gpio_isr_handler_add(p, edge, (void *)(intptr_t)pin) == ESP_OK;
}
